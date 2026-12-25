//! The GameCube controller adapter's polling rate (Wii U / Mayflash, USB 057E:0337), for the
//! Controls page. The adapter asks to be polled every 8 ms (125 Hz); overclocking it to 1 ms
//! (1000 Hz) gets each controller's state to the game sooner.
//!
//! - Linux: the gcadapter-oc kernel module does this well, so Podrace only reports the rate the
//!   kernel polls the adapter at, and whether the module is loaded.
//! - Windows: SweetLow's signed hidusbf filter driver (assets/hidusbf, compiled in). Podrace sets
//!   it up the way hidusbf's own Setup.exe does: the `hidusbf` kernel service, `hidusbf` in the
//!   adapter's LowerFilters, and a `bInterval` DWORD (milliseconds) in the adapter's driver key,
//!   which hidusbf reads when the adapter starts. Changing it needs administrator rights, so
//!   Podrace runs itself elevated (`podrace --hidusbf ...`, see `helper_main`) to make the change.

/// The rates offered, in Hz. 125 Hz is the adapter's own rate: choosing it takes hidusbf off.
pub const RATES: [u32; 4] = [125, 250, 500, 1000];

pub const STOCK_HZ: u32 = 125;

pub const HIDUSBF_URL: &str = "https://github.com/LordOfMice/hidusbf";
pub const KMOD_URL: &str = "https://github.com/HannesMann/gcadapter-oc-kmod";

/// The hidusbf build Podrace bundles.
pub const BUNDLED_VERSION: &str = "1.2.0.12";

/// What the launcher knows about the adapter and how it's overclocked.
#[derive(Clone, Debug, PartialEq)]
pub enum Status {
    Linux(Linux),
    Windows(Windows),
    /// macOS: nothing to show.
    Unsupported,
}

#[derive(Clone, Debug, Default, PartialEq)]
pub struct Linux {
    /// Each adapter plugged in, with the rate the kernel polls its input endpoint at.
    pub adapters: Vec<LinuxAdapter>,
    /// The gcadapter_oc module is loaded.
    pub module: bool,
    /// Whether it's installed, when it isn't loaded.
    pub installed: Installed,
    /// Its `rate` parameter (an interval in milliseconds).
    pub module_interval: Option<u32>,
}

#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub enum Installed {
    #[default]
    No,
    /// For the running kernel.
    Yes,
    /// Only for other kernels: after a kernel update, until the restart.
    OtherKernel,
}

#[derive(Clone, Debug, PartialEq)]
pub struct LinuxAdapter {
    /// Where it's plugged in ("3-2").
    pub port: String,
    pub hz: Option<u32>,
}

#[derive(Clone, Debug, Default, PartialEq)]
pub struct Windows {
    /// hidusbf.sys in System32\drivers.
    pub driver: Option<DriverFile>,
    pub service: Service,
    pub adapters: Vec<WindowsAdapter>,
}

#[derive(Clone, Debug, PartialEq)]
pub struct DriverFile {
    pub version: String,
    pub description: String,
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum Service {
    #[default]
    Missing,
    Stopped,
    Running,
}

#[derive(Clone, Debug, Default, PartialEq)]
pub struct WindowsAdapter {
    /// hidusbf is in its LowerFilters.
    pub filtered: bool,
    /// The bInterval hidusbf is set to give it, in milliseconds.
    pub interval: Option<u32>,
    /// Its driver's service ("WinUSB"); None before a driver is installed for it.
    pub driver: Option<String>,
    pub started: bool,
}

impl DriverFile {
    /// One of hidusbf's patching builds (which edit Windows' USB drivers to overclock Low Speed
    /// mice). Podrace leaves those alone. The old 1.2.0.0 files all have the same description,
    /// patching or not, so they count as not patching.
    pub fn patching(&self) -> bool {
        let d = self.description.to_ascii_lowercase();
        d.contains("khz version")
    }

    /// Older than the build Podrace bundles.
    pub fn older(&self) -> bool {
        version_key(&self.version) < version_key(BUNDLED_VERSION)
    }
}

fn version_key(v: &str) -> Vec<u32> {
    v.split('.')
        .map(|p| p.trim().parse().unwrap_or(0))
        .collect()
}

/// A polling interval in milliseconds as a rate in Hz.
pub fn hz(interval_ms: u32) -> u32 {
    1000 / interval_ms.max(1)
}

/// A rate in Hz as the interval hidusbf takes, in milliseconds.
#[cfg_attr(not(windows), allow(dead_code))]
pub fn interval(hz: u32) -> u32 {
    (1000 / hz.max(1)).clamp(1, 255)
}

impl Windows {
    /// The rate hidusbf is set to give the adapters (the first one's), or the stock rate.
    pub fn configured_hz(&self) -> u32 {
        self.adapters
            .iter()
            .find(|a| a.filtered)
            .and_then(|a| a.interval)
            .map(hz)
            .unwrap_or(STOCK_HZ)
    }

    /// hidusbf is on an adapter but isn't installed, so that adapter can't start.
    pub fn broken(&self) -> bool {
        self.service == Service::Missing && self.adapters.iter().any(|a| a.filtered)
    }
}

/// Reads the adapter's state. Cheap enough to call every few seconds, off the UI thread.
pub fn status() -> Status {
    #[cfg(target_os = "linux")]
    {
        Status::Linux(linux::status())
    }
    #[cfg(windows)]
    {
        Status::Windows(win::status())
    }
    #[cfg(not(any(target_os = "linux", windows)))]
    {
        Status::Unsupported
    }
}

/// What a change did.
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum Applied {
    Done,
    /// Windows wants a restart before the adapter picks it up.
    NeedsRestart,
}

/// What to change, for the elevated helper.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Change {
    /// Poll the adapter at this many Hz (STOCK_HZ takes hidusbf off it).
    Rate(u32),
    /// Replace an older hidusbf.sys with Podrace's.
    UpdateDriver,
    /// Install the adapter’s WinUSB function driver.
    InstallWinUsb,
}

impl Change {
    fn args(self) -> Vec<String> {
        match self {
            Change::Rate(hz) => vec!["rate".into(), hz.to_string()],
            Change::UpdateDriver => vec!["update".into()],
            Change::InstallWinUsb => vec![],
        }
    }

    fn parse(args: &[String]) -> Option<Self> {
        match args.first().map(String::as_str)? {
            "rate" => args.get(1)?.parse().ok().map(Change::Rate),
            "update" => Some(Change::UpdateDriver),
            _ => None,
        }
    }
}

/// Makes the change, asking Windows for administrator rights. Blocks until it's done.
pub fn apply(change: Change) -> Result<Applied, String> {
    #[cfg(windows)]
    {
        match change {
            Change::InstallWinUsb => win::install_winusb(),
            _ => win::apply_elevated(change),
        }
    }
    #[cfg(not(windows))]
    {
        let _ = change.args();
        Err("Only Podrace for Windows sets the adapter's rate.".into())
    }
}

/// Entry point for the optional driver setup at the end of an MSI install.
#[cfg(windows)]
pub fn installer_main() -> Option<i32> {
    let requested = std::env::args_os()
        .nth(1)
        .is_some_and(|arg| arg == "--install-adapter-driver");
    requested.then(|| match win::install_winusb() {
        Ok(Applied::Done) => 0,
        Ok(Applied::NeedsRestart) => {
            win::installer_message("Restart Windows to finish installing WinUSB.", false);
            0
        }
        Err(error) => {
            win::installer_message(
                &format!("{error} You can try again from Controls → GameCube adapter."),
                true,
            );
            1
        }
    })
}

/// `podrace --hidusbf <change...> <result file>`: the elevated half of `apply`. Returns the exit
/// code when the program was started for this, and None for a normal start.
pub fn helper_main() -> Option<i32> {
    let args: Vec<String> = std::env::args().skip(1).collect();
    if args.first().map(String::as_str) != Some("--hidusbf") {
        return None;
    }
    let (result_file, change) = match (args.last(), Change::parse(&args[1..])) {
        (Some(file), Some(change)) if args.len() >= 3 => (std::path::PathBuf::from(file), change),
        _ => return Some(2),
    };
    #[cfg(windows)]
    let result = win::apply_here(change);
    #[cfg(not(windows))]
    let result: Result<Applied, String> = {
        let _ = change;
        Err("hidusbf is Windows only.".into())
    };
    let (code, text) = match result {
        Ok(Applied::Done) => (0, "done".to_string()),
        Ok(Applied::NeedsRestart) => (1, "restart".to_string()),
        Err(e) => (3, e),
    };
    let _ = std::fs::write(&result_file, text);
    Some(code)
}

/// Reads a Windows file's FileVersion and FileDescription from its version resource, as UTF-16
/// `String` blocks: wLength, wValueLength, wType, the key, padding to 4 bytes, then the value.
#[cfg_attr(not(windows), allow(dead_code))]
pub fn version_info(image: &[u8]) -> Option<DriverFile> {
    let find = |key: &str| -> Option<String> {
        let mut needle: Vec<u8> = Vec::new();
        for unit in key.encode_utf16().chain(Some(0)) {
            needle.extend_from_slice(&unit.to_le_bytes());
        }
        let at = image
            .windows(needle.len())
            .enumerate()
            .find(|(i, w)| *w == needle.as_slice() && i % 2 == 0 && *i >= 6)
            .map(|(i, _)| i)?;
        let start = at - 6;
        let value_units = u16::from_le_bytes([image[start + 2], image[start + 3]]) as usize;
        let mut value = at + needle.len();
        value += (4 - (value - start) % 4) % 4;
        let bytes = image.get(value..value + value_units * 2)?;
        let units: Vec<u16> = bytes
            .as_chunks::<2>()
            .0
            .iter()
            .map(|&c| u16::from_le_bytes(c))
            .take_while(|&u| u != 0)
            .collect();
        Some(String::from_utf16_lossy(&units).trim().to_string())
    };
    Some(DriverFile {
        version: find("FileVersion")?,
        description: find("FileDescription").unwrap_or_default(),
    })
}

#[cfg(target_os = "linux")]
mod linux {
    use super::{Installed, Linux, LinuxAdapter};
    use std::path::Path;

    pub fn status() -> Linux {
        let module = Path::new("/sys/module/gcadapter_oc");
        Linux {
            adapters: adapters(Path::new("/sys/bus/usb/devices")),
            module: module.exists(),
            installed: installed(
                Path::new("/lib/modules"),
                std::fs::read_to_string("/proc/sys/kernel/osrelease").unwrap_or_default().trim(),
            ),
            module_interval: std::fs::read_to_string(module.join("parameters/rate"))
                .ok()
                .and_then(|r| r.trim().parse().ok()),
        }
    }

    /// Looks where DKMS and packages put modules built outside the kernel.
    pub fn installed(modules: &Path, running: &str) -> Installed {
        let has = |kernel: &Path| {
            ["updates/dkms", "updates", "extra"].iter().any(|dir| {
                std::fs::read_dir(kernel.join(dir)).is_ok_and(|files| {
                    files.flatten().any(|f| {
                        f.file_name().to_string_lossy().starts_with("gcadapter_oc.ko")
                    })
                })
            })
        };
        if !running.is_empty() && has(&modules.join(running)) {
            return Installed::Yes;
        }
        let other = std::fs::read_dir(modules)
            .is_ok_and(|kernels| kernels.flatten().any(|k| has(&k.path())));
        if other { Installed::OtherKernel } else { Installed::No }
    }

    pub fn adapters(devices: &Path) -> Vec<LinuxAdapter> {
        let read = |p: &Path| std::fs::read_to_string(p).map(|s| s.trim().to_string());
        let mut found = Vec::new();
        let Ok(entries) = std::fs::read_dir(devices) else {
            return found;
        };
        for entry in entries.flatten() {
            let dev = entry.path();
            if read(&dev.join("idVendor")).ok().as_deref() != Some("057e")
                || read(&dev.join("idProduct")).ok().as_deref() != Some("0337")
            {
                continue;
            }
            let port = entry.file_name().to_string_lossy().into_owned();
            // The controllers' input: interface 0's interrupt IN endpoint, 0x81. sysfs shows its
            // interval as "1ms" (or "8ms" stock).
            let hz = read(&dev.join(format!("{port}:1.0/ep_81/interval")))
                .ok()
                .and_then(|i| parse_interval(&i))
                .map(super::hz);
            found.push(LinuxAdapter { port, hz });
        }
        found.sort_by(|a, b| a.port.cmp(&b.port));
        found
    }

    /// "8ms" or "125us" as whole milliseconds (at least 1).
    pub fn parse_interval(text: &str) -> Option<u32> {
        if let Some(ms) = text.strip_suffix("ms") {
            ms.trim().parse().ok()
        } else if let Some(us) = text.strip_suffix("us") {
            us.trim().parse::<u32>().ok().map(|us| (us / 1000).max(1))
        } else {
            None
        }
    }
}

#[cfg(windows)]
mod win {
    use super::{Applied, Change, Service, Windows, WindowsAdapter};
    use sha2::{Digest, Sha256};
    use std::os::windows::ffi::OsStrExt;
    use std::ptr::{null, null_mut};
    use windows_sys::Win32::Devices::DeviceAndDriverInstallation::*;
    use windows_sys::Win32::Foundation::*;
    use windows_sys::Win32::System::Registry::*;
    use windows_sys::Win32::System::Services::*;
    use windows_sys::Win32::System::Threading::{
        GetExitCodeProcess, WaitForSingleObject, INFINITE,
    };
    use windows_sys::Win32::UI::Shell::*;
    use windows_sys::Win32::UI::WindowsAndMessaging::{
        MessageBoxW, MB_ICONERROR, MB_ICONINFORMATION,
    };

    const BUNDLED: &[u8] = include_bytes!("../assets/hidusbf/hidusbf.sys");
    /// hidusbf's service, which is also the filter's name in LowerFilters.
    const SERVICE: &str = "hidusbf";

    // The unmodified installer Slippi ships, built from project-slippi/libwdi (slippi-v3).
    const WINUSB_INSTALLER_URL: &str =
        "https://raw.githubusercontent.com/project-slippi/slippi-launcher/06ed66f61080ec212c0a3a4a964f6c9197d6471c/assets/gc-driver-install.exe";
    const WINUSB_INSTALLER_SHA256: &str =
        "5c316711449829a386793b17ecf680b359993fbed55e5eb8252ce4858d6f49ad";

    fn wide(s: &str) -> Vec<u16> {
        s.encode_utf16().chain(Some(0)).collect()
    }

    fn last_error() -> String {
        std::io::Error::last_os_error().to_string()
    }

    fn driver_path() -> std::path::PathBuf {
        let root = std::env::var_os("SystemRoot").unwrap_or_else(|| "C:\\Windows".into());
        std::path::Path::new(&root).join("System32\\drivers\\hidusbf.sys")
    }

    pub fn status() -> Windows {
        let driver = std::fs::read(driver_path())
            .ok()
            .and_then(|b| super::version_info(&b));
        let adapters = Devices::adapters()
            .map(|d| d.each().map(|(info, _)| d.describe(&info)).collect())
            .unwrap_or_default();
        Windows {
            driver,
            service: service_state(),
            adapters,
        }
    }

    fn service_state() -> Service {
        unsafe {
            let scm = OpenSCManagerW(null(), null(), SC_MANAGER_CONNECT);
            if scm.is_null() {
                return Service::Missing;
            }
            let name = wide(SERVICE);
            let svc = OpenServiceW(scm, name.as_ptr(), SERVICE_QUERY_STATUS);
            let state = if svc.is_null() {
                Service::Missing
            } else {
                let mut status: SERVICE_STATUS = std::mem::zeroed();
                let running = QueryServiceStatus(svc, &mut status) != 0
                    && status.dwCurrentState == SERVICE_RUNNING;
                CloseServiceHandle(svc);
                if running {
                    Service::Running
                } else {
                    Service::Stopped
                }
            };
            CloseServiceHandle(scm);
            state
        }
    }

    /// The adapters present, from SetupAPI.
    struct Devices(HDEVINFO);

    impl Drop for Devices {
        fn drop(&mut self) {
            unsafe {
                SetupDiDestroyDeviceInfoList(self.0);
            }
        }
    }

    impl Devices {
        fn adapters() -> Result<Self, String> {
            let usb = wide("USB");
            let set = unsafe {
                SetupDiGetClassDevsW(
                    null(),
                    usb.as_ptr(),
                    null_mut(),
                    DIGCF_ALLCLASSES | DIGCF_PRESENT,
                )
            };
            if set == INVALID_HANDLE_VALUE as HDEVINFO {
                return Err(format!("Couldn't list USB devices: {}", last_error()));
            }
            Ok(Devices(set))
        }

        /// Each adapter, with its device instance ID.
        fn each(&self) -> impl Iterator<Item = (SP_DEVINFO_DATA, String)> + '_ {
            (0u32..)
                .map_while(move |i| {
                    let mut info = SP_DEVINFO_DATA {
                        cbSize: std::mem::size_of::<SP_DEVINFO_DATA>() as u32,
                        ..Default::default()
                    };
                    (unsafe { SetupDiEnumDeviceInfo(self.0, i, &mut info) } != 0).then_some(info)
                })
                .filter_map(move |info| {
                    let mut buf = [0u16; 512];
                    let ok = unsafe {
                        SetupDiGetDeviceInstanceIdW(
                            self.0,
                            &info,
                            buf.as_mut_ptr(),
                            buf.len() as u32,
                            null_mut(),
                        )
                    };
                    if ok == 0 {
                        return None;
                    }
                    let len = buf.iter().position(|&u| u == 0).unwrap_or(buf.len());
                    let id = String::from_utf16_lossy(&buf[..len]);
                    // The device itself (USB\VID_057E&PID_0337\...), not an interface of it.
                    id.to_ascii_uppercase()
                        .starts_with("USB\\VID_057E&PID_0337\\")
                        .then_some((info, id))
                })
        }

        fn property(&self, info: &SP_DEVINFO_DATA, property: u32) -> Option<Vec<u16>> {
            let mut buf = vec![0u8; 1024];
            let mut kind = 0u32;
            let ok = unsafe {
                SetupDiGetDeviceRegistryPropertyW(
                    self.0,
                    info,
                    property,
                    &mut kind,
                    buf.as_mut_ptr(),
                    buf.len() as u32,
                    null_mut(),
                )
            };
            if ok == 0 {
                return None;
            }
            Some(
                buf.chunks_exact(2)
                    .map(|c| u16::from_le_bytes([c[0], c[1]]))
                    .collect(),
            )
        }

        fn lower_filters(&self, info: &SP_DEVINFO_DATA) -> Vec<String> {
            self.property(info, SPDRP_LOWERFILTERS)
                .map(|units| {
                    units
                        .split(|&u| u == 0)
                        .take_while(|s| !s.is_empty())
                        .map(String::from_utf16_lossy)
                        .collect()
                })
                .unwrap_or_default()
        }

        fn set_lower_filters(
            &self,
            info: &SP_DEVINFO_DATA,
            filters: &[String],
        ) -> Result<(), String> {
            let mut info = *info;
            let ok = if filters.is_empty() {
                unsafe {
                    SetupDiSetDeviceRegistryPropertyW(
                        self.0,
                        &mut info,
                        SPDRP_LOWERFILTERS,
                        null(),
                        0,
                    )
                }
            } else {
                let mut units: Vec<u16> = Vec::new();
                for f in filters {
                    units.extend(f.encode_utf16());
                    units.push(0);
                }
                units.push(0);
                let bytes: Vec<u8> = units.iter().flat_map(|u| u.to_le_bytes()).collect();
                unsafe {
                    SetupDiSetDeviceRegistryPropertyW(
                        self.0,
                        &mut info,
                        SPDRP_LOWERFILTERS,
                        bytes.as_ptr(),
                        bytes.len() as u32,
                    )
                }
            };
            if ok == 0 {
                return Err(format!(
                    "Couldn't set the adapter's filters: {}",
                    last_error()
                ));
            }
            Ok(())
        }

        /// The adapter's driver key (Control\Class\{GUID}\NNNN), where hidusbf reads bInterval.
        fn driver_key(&self, info: &SP_DEVINFO_DATA, access: u32) -> Option<Key> {
            let key = unsafe {
                SetupDiOpenDevRegKey(self.0, info, DICS_FLAG_GLOBAL, 0, DIREG_DRV, access)
            };
            (key != INVALID_HANDLE_VALUE as HKEY && !key.is_null()).then_some(Key(key))
        }

        fn describe(&self, info: &SP_DEVINFO_DATA) -> WindowsAdapter {
            let filtered = self
                .lower_filters(info)
                .iter()
                .any(|f| f.eq_ignore_ascii_case(SERVICE));
            let interval = self
                .driver_key(info, KEY_QUERY_VALUE)
                .and_then(|k| k.dword("bInterval"));
            let driver = self.property(info, SPDRP_SERVICE).map(|units| {
                let len = units.iter().position(|&u| u == 0).unwrap_or(units.len());
                String::from_utf16_lossy(&units[..len])
            });
            let mut status = 0u32;
            let mut problem = 0u32;
            let started =
                unsafe { CM_Get_DevNode_Status(&mut status, &mut problem, info.DevInst, 0) }
                    == CR_SUCCESS
                    && status & DN_STARTED != 0
                    && status & DN_HAS_PROBLEM == 0;
            WindowsAdapter {
                filtered,
                interval,
                driver: driver.filter(|d| !d.is_empty()),
                started,
            }
        }

        /// Restarts the adapter so its drivers load again and hidusbf reads the new rate.
        fn restart(&self, info: &SP_DEVINFO_DATA) -> Result<bool, String> {
            let params = SP_PROPCHANGE_PARAMS {
                ClassInstallHeader: SP_CLASSINSTALL_HEADER {
                    cbSize: std::mem::size_of::<SP_CLASSINSTALL_HEADER>() as u32,
                    InstallFunction: DIF_PROPERTYCHANGE,
                },
                StateChange: DICS_PROPCHANGE,
                Scope: DICS_FLAG_GLOBAL,
                HwProfile: 0,
            };
            unsafe {
                if SetupDiSetClassInstallParamsW(
                    self.0,
                    info,
                    &params.ClassInstallHeader,
                    std::mem::size_of::<SP_PROPCHANGE_PARAMS>() as u32,
                ) == 0
                    || SetupDiCallClassInstaller(DIF_PROPERTYCHANGE, self.0, info) == 0
                {
                    return Err(format!("Couldn't restart the adapter: {}", last_error()));
                }
                let mut install: SP_DEVINSTALL_PARAMS_W = std::mem::zeroed();
                install.cbSize = std::mem::size_of::<SP_DEVINSTALL_PARAMS_W>() as u32;
                let reboot = SetupDiGetDeviceInstallParamsW(self.0, info, &mut install) != 0
                    && install.Flags & (DI_NEEDREBOOT | DI_NEEDRESTART) != 0;
                Ok(reboot)
            }
        }
    }

    struct Key(HKEY);

    impl Drop for Key {
        fn drop(&mut self) {
            unsafe {
                RegCloseKey(self.0);
            }
        }
    }

    impl Key {
        fn dword(&self, name: &str) -> Option<u32> {
            let name = wide(name);
            let mut kind = 0u32;
            let mut value = 0u32;
            let mut size = 4u32;
            let err = unsafe {
                RegQueryValueExW(
                    self.0,
                    name.as_ptr(),
                    null(),
                    &mut kind,
                    (&mut value as *mut u32).cast(),
                    &mut size,
                )
            };
            (err == ERROR_SUCCESS && kind == REG_DWORD).then_some(value)
        }

        fn set_dword(&self, name: &str, value: u32) -> Result<(), String> {
            let name = wide(name);
            let err = unsafe {
                RegSetValueExW(
                    self.0,
                    name.as_ptr(),
                    0,
                    REG_DWORD,
                    (&value as *const u32).cast(),
                    4,
                )
            };
            if err != ERROR_SUCCESS {
                return Err(format!(
                    "Couldn't set the adapter's rate: {}",
                    std::io::Error::from_raw_os_error(err as i32)
                ));
            }
            Ok(())
        }

        fn delete(&self, name: &str) {
            let name = wide(name);
            unsafe {
                RegDeleteValueW(self.0, name.as_ptr());
            }
        }
    }

    /// Writes Podrace's hidusbf.sys to System32\drivers.
    fn write_driver() -> Result<(), String> {
        std::fs::write(driver_path(), BUNDLED)
            .map_err(|e| format!("Couldn't copy hidusbf.sys into Windows: {e}"))
    }

    /// Installs hidusbf's service, as its INF does: a demand-start kernel driver.
    fn ensure_service() -> Result<(), String> {
        if !driver_path().exists() {
            write_driver()?;
        }
        unsafe {
            let scm = OpenSCManagerW(null(), null(), SC_MANAGER_ALL_ACCESS);
            if scm.is_null() {
                return Err(format!("Couldn't open Windows' services: {}", last_error()));
            }
            let name = wide(SERVICE);
            let existing = OpenServiceW(scm, name.as_ptr(), SERVICE_QUERY_STATUS);
            let result = if !existing.is_null() {
                CloseServiceHandle(existing);
                Ok(())
            } else {
                let display = wide("USB Mouse Rate Adjuster Lower Filter by SweetLow");
                let binary = wide("System32\\drivers\\hidusbf.sys");
                let svc = CreateServiceW(
                    scm,
                    name.as_ptr(),
                    display.as_ptr(),
                    SERVICE_ALL_ACCESS,
                    SERVICE_KERNEL_DRIVER,
                    SERVICE_DEMAND_START,
                    SERVICE_ERROR_NORMAL,
                    binary.as_ptr(),
                    null(),
                    null_mut(),
                    null(),
                    null(),
                    null(),
                );
                if svc.is_null() {
                    Err(format!(
                        "Couldn't install hidusbf's service: {}",
                        last_error()
                    ))
                } else {
                    CloseServiceHandle(svc);
                    Ok(())
                }
            };
            CloseServiceHandle(scm);
            result
        }
    }

    /// Makes the change in this (elevated) process.
    pub fn apply_here(change: Change) -> Result<Applied, String> {
        let devices = Devices::adapters()?;
        let adapters: Vec<_> = devices.each().map(|(info, _)| info).collect();
        match change {
            Change::InstallWinUsb => unreachable!("WinUSB uses its own installer"),
            Change::UpdateDriver => {
                write_driver()?;
                ensure_service()?;
                // The new file loads when every device it filters has restarted.
                let mut restart = false;
                for info in adapters.iter().filter(|i| devices.describe(i).filtered) {
                    restart |= devices.restart(info)?;
                }
                Ok(if restart {
                    Applied::NeedsRestart
                } else {
                    Applied::Done
                })
            }
            Change::Rate(hz) => {
                if adapters.is_empty() {
                    return Err("Plug the adapter in first.".into());
                }
                let on = hz != super::STOCK_HZ;
                if on {
                    ensure_service()?;
                }
                let mut restart = false;
                for info in &adapters {
                    let key = devices
                        .driver_key(info, KEY_QUERY_VALUE | KEY_SET_VALUE)
                        .ok_or("The adapter has no driver yet. Install WinUSB from Controls, then try again.")?;
                    let mut filters = devices.lower_filters(info);
                    filters.retain(|f| !f.eq_ignore_ascii_case(SERVICE));
                    if on {
                        key.set_dword("bInterval", super::interval(hz))?;
                        filters.push(SERVICE.to_string());
                    } else {
                        key.delete("bInterval");
                    }
                    devices.set_lower_filters(info, &filters)?;
                    restart |= devices.restart(info)?;
                }
                Ok(if restart {
                    Applied::NeedsRestart
                } else {
                    Applied::Done
                })
            }
        }
    }

    /// Runs `podrace --hidusbf ...` as administrator (Windows asks) and waits for it.
    pub fn apply_elevated(change: Change) -> Result<Applied, String> {
        let exe = std::env::current_exe().map_err(|e| e.to_string())?;
        let result =
            std::env::temp_dir().join(format!("podrace-hidusbf-{}.txt", std::process::id()));
        let _ = std::fs::remove_file(&result);
        let mut args = vec!["--hidusbf".to_string()];
        args.extend(change.args());
        args.push(result.display().to_string());
        let params = args
            .iter()
            .map(|a| format!("\"{a}\""))
            .collect::<Vec<_>>()
            .join(" ");
        let code = run_installer(&exe, None, "runas", &params, 0);
        let text = std::fs::read_to_string(&result).unwrap_or_default();
        let _ = std::fs::remove_file(&result);
        match code? {
            0 => Ok(Applied::Done),
            1 => Ok(Applied::NeedsRestart),
            _ if !text.trim().is_empty() => Err(text.trim().to_string()),
            code => Err(format!("The change didn't go through (code {code}).")),
        }
    }

    pub fn install_winusb() -> Result<Applied, String> {
        let bytes = ureq::get(WINUSB_INSTALLER_URL)
            .config()
            .timeout_global(Some(std::time::Duration::from_secs(60)))
            .build()
            .call()
            .and_then(|mut response| {
                response
                    .body_mut()
                    .with_config()
                    .limit(8 * 1024 * 1024)
                    .read_to_vec()
            })
            .map_err(|e| format!("Couldn't download Slippi's WinUSB installer: {e}"))?;
        if format!("{:x}", Sha256::digest(&bytes)) != WINUSB_INSTALLER_SHA256 {
            return Err("Slippi's WinUSB installer failed its SHA-256 check.".into());
        }
        let dir = tempfile::tempdir().map_err(|e| format!("Couldn't prepare WinUSB setup: {e}"))?;
        let exe = dir.path().join("gc-driver-install.exe");
        std::fs::write(&exe, bytes).map_err(|e| format!("Couldn't save WinUSB setup: {e}"))?;
        match run_installer(&exe, Some(dir.path()), "open", "", 1)? {
            0 => Ok(Applied::Done),
            3010 => Ok(Applied::NeedsRestart),
            code => Err(format!(
                "WinUSB setup failed (code {}). Check that the adapter is in Wii U mode and approve Windows' permission prompt.",
                code as i32
            )),
        }
    }

    pub fn installer_message(message: &str, error: bool) {
        unsafe {
            MessageBoxW(
                null_mut(),
                wide(message).as_ptr(),
                wide("GameCube adapter driver").as_ptr(),
                if error {
                    MB_ICONERROR
                } else {
                    MB_ICONINFORMATION
                },
            );
        }
    }

    fn run_installer(
        exe: &std::path::Path,
        dir: Option<&std::path::Path>,
        verb: &str,
        params: &str,
        show: i32,
    ) -> Result<u32, String> {
        let path = |p: &std::path::Path| {
            p.as_os_str()
                .encode_wide()
                .chain(Some(0))
                .collect::<Vec<_>>()
        };
        let file = path(exe);
        let directory = dir.map(path);
        let verb = wide(verb);
        let params = wide(params);
        unsafe {
            let mut info: SHELLEXECUTEINFOW = std::mem::zeroed();
            info.cbSize = std::mem::size_of::<SHELLEXECUTEINFOW>() as u32;
            info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
            info.lpVerb = verb.as_ptr();
            info.lpFile = file.as_ptr();
            info.lpDirectory = directory.as_ref().map_or(null(), |d| d.as_ptr());
            info.lpParameters = params.as_ptr();
            info.nShow = show;
            if ShellExecuteExW(&mut info) == 0 {
                return Err(if GetLastError() == ERROR_CANCELLED {
                    "Windows' permission prompt was declined.".into()
                } else {
                    format!("Couldn't start the setup process: {}", last_error())
                });
            }
            if info.hProcess.is_null() {
                return Err("Couldn't get the setup process handle.".into());
            }
            let mut code = 0;
            let finished = WaitForSingleObject(info.hProcess, INFINITE) == WAIT_OBJECT_0
                && GetExitCodeProcess(info.hProcess, &mut code) != 0;
            CloseHandle(info.hProcess);
            if finished {
                Ok(code)
            } else {
                Err("Couldn't read the result of the setup process.".into())
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn bundled_driver_version() {
        let image = include_bytes!("../assets/hidusbf/hidusbf.sys");
        let info = version_info(image).expect("version resource");
        assert_eq!(info.version, BUNDLED_VERSION);
        assert!(
            info.description.contains("No Patching"),
            "{}",
            info.description
        );
        assert!(!info.patching());
        assert!(!info.older());
    }

    #[test]
    fn driver_builds() {
        let old = DriverFile {
            version: "1.2.0.0".into(),
            description: "USB Mouse Rate Adjuster Lower Filter".into(),
        };
        assert!(old.older() && !old.patching());
        let khz = DriverFile {
            version: "1.2.0.14".into(),
            description: "hidusbf Lower Filter (1KHz Version)".into(),
        };
        assert!(!khz.older() && khz.patching());
    }

    #[test]
    fn rates() {
        assert_eq!(RATES.map(interval), [8, 4, 2, 1]);
        assert_eq!(RATES.map(|r| hz(interval(r))), RATES);
        let mut w = Windows::default();
        assert_eq!(w.configured_hz(), STOCK_HZ);
        w.adapters.push(WindowsAdapter {
            filtered: true,
            interval: Some(1),
            ..Default::default()
        });
        assert_eq!(w.configured_hz(), 1000);
        assert!(w.broken());
        w.service = Service::Running;
        assert!(!w.broken());
    }

    #[test]
    fn helper_args() {
        for change in [Change::Rate(1000), Change::Rate(125), Change::UpdateDriver] {
            assert_eq!(Change::parse(&change.args()), Some(change));
        }
        assert_eq!(Change::parse(&["rate".into(), "x".into()]), None);
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn a_module_built_only_for_another_kernel_needs_a_restart() {
        let dir = tempfile::tempdir().unwrap();
        let find = || linux::installed(dir.path(), "7.3.9-1");
        std::fs::create_dir_all(dir.path().join("7.3.9-1/updates/dkms")).unwrap();
        assert_eq!(find(), Installed::No);
        for (kernel, now) in [("7.4.0-2", Installed::OtherKernel), ("7.3.9-1", Installed::Yes)] {
            let at = dir.path().join(kernel).join("updates/dkms");
            std::fs::create_dir_all(&at).unwrap();
            std::fs::write(at.join("gcadapter_oc.ko.zst"), "").unwrap();
            assert_eq!(find(), now);
        }
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn linux_sysfs() {
        assert_eq!(linux::parse_interval("8ms"), Some(8));
        assert_eq!(linux::parse_interval("1ms"), Some(1));
        assert_eq!(linux::parse_interval("125us"), Some(1));
        let dir = tempfile::tempdir().unwrap();
        let dev = dir.path().join("3-2");
        std::fs::create_dir_all(dev.join("3-2:1.0/ep_81")).unwrap();
        std::fs::write(dev.join("idVendor"), "057e\n").unwrap();
        std::fs::write(dev.join("idProduct"), "0337\n").unwrap();
        std::fs::write(dev.join("3-2:1.0/ep_81/interval"), "8ms\n").unwrap();
        let other = dir.path().join("1-1");
        std::fs::create_dir_all(&other).unwrap();
        std::fs::write(other.join("idVendor"), "046d\n").unwrap();
        let found = linux::adapters(dir.path());
        assert_eq!(
            found,
            vec![LinuxAdapter {
                port: "3-2".into(),
                hz: Some(125)
            }]
        );
    }
}
