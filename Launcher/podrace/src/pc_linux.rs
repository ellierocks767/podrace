// SPDX-License-Identifier: GPL-2.0-or-later
//! Linux setup checks and install discovery for the PC version of LEGO Star Wars.
//!
//! Runs quick, non-root, read-only checks for Wine, its version, 32-bit support and the Vulkan
//! loader/driver DXVK needs, and scans common Wine, Lutris, Bottles and Steam/Proton prefixes
//! for the Japanese 1.0 PC install.

#![cfg_attr(windows, allow(dead_code))]

use std::collections::BTreeSet;
use std::ffi::OsStr;
use std::fs::File;
use std::io::Read;
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};
use std::sync::{Arc, Mutex};

use crate::pc;

/// Minimum Wine version for the bundled DXVK 3.2.1 (`winevulkan`).
pub const MIN_DXVK_WINE: (u32, u32) = (10, 1);
/// Older Wine releases lack both DXVK support and recent controller/window fixes.
pub const OLD_WINE: (u32, u32) = (8, 0);

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Distro {
    Arch,
    Debian,
    Ubuntu,
    Fedora,
    /// Fedora with a read-only system (Bazzite, Silverblue, Kinoite), where dnf can't install.
    FedoraAtomic,
    SteamOS,
    Other,
}

/// How to play with Proton's Wine where the system has none.
const PROTON: &str = "In Steam, install Proton 11.0 or Proton - Experimental (Library, Tools), then \
    start Podrace with PODRACE_WINE set to its files/bin/wine, such as \
    ~/.local/share/Steam/steamapps/common/Proton 11.0/files/bin/wine.";

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum ElfClass {
    Bit32,
    Bit64,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum WineArch {
    /// 64-bit Unix Wine with 32-bit PE DLLs (`i386-windows` + `x86_64-unix`, no `i386-unix`).
    Wow64,
    /// Classic 32-bit or multi-arch Wine (`i386-unix` or a 32-bit `wine`/`wine32` binary).
    Classic32,
    /// Recognised 64-bit-only Wine layout with no 32-bit Windows libraries or loader.
    Missing32,
    /// Custom wrapper or unrecognised layout: do not warn or block on architecture alone.
    Unknown,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum VulkanStatus {
    Ready,
    NoLoader,
    NoDriver,
    SoftwareOnly,
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct SetupReport {
    pub ready: bool,
    pub wine_version: Option<String>,
    /// Prevents starting the game (e.g. Wine isn't installed).
    pub blocker: Option<String>,
    /// Non-blocking problems (e.g. older Wine, missing 32-bit Wine or missing Vulkan for DXVK).
    pub warnings: Vec<String>,
    /// Valid Japanese 1.0 installs found in common Linux prefixes.
    pub installs: Vec<PathBuf>,
    /// A GameCube USB adapter (`057e:0337`) is plugged in on Linux.
    pub gamecube_adapter: bool,
}

/// Runs the Linux setup check and install discovery once off the UI thread.
pub struct Monitor(Arc<Mutex<SetupReport>>);

impl Monitor {
    pub fn start(
        data_dir: PathBuf,
        find_installs: bool,
        wake: Arc<dyn Fn() + Send + Sync>,
    ) -> Self {
        let report = Arc::new(Mutex::new(SetupReport::default()));
        let shared = report.clone();
        std::thread::spawn(move || {
            let result = check_system(&data_dir, find_installs);
            *shared.lock().unwrap() = result;
            wake();
        });
        Self(report)
    }

    /// A finished check, for the page previews.
    #[cfg(test)]
    pub fn fixed(report: SetupReport) -> Self {
        Self(Arc::new(Mutex::new(report)))
    }

    pub fn report(&self) -> SetupReport {
        self.0.lock().unwrap().clone()
    }
}

/// Parses `/etc/os-release` text into a known distribution family for package suggestions.
pub fn parse_os_release(text: &str) -> Distro {
    let mut id = String::new();
    let mut id_like = String::new();
    for line in text.lines() {
        let line = line.trim();
        let unquote = |v: &str| v.trim().trim_matches('"').trim_matches('\'').to_ascii_lowercase();
        if let Some(rest) = line.strip_prefix("ID=") {
            id = unquote(rest);
        } else if let Some(rest) = line.strip_prefix("ID_LIKE=") {
            id_like = unquote(rest);
        }
    }
    match id.as_str() {
        "steamos" => return Distro::SteamOS,
        "arch" | "cachyos" | "endeavouros" | "manjaro" | "garuda" => return Distro::Arch,
        "ubuntu" | "pop" | "linuxmint" | "elementary" | "zorin" | "kubuntu" | "xubuntu" => {
            return Distro::Ubuntu
        }
        "debian" => return Distro::Debian,
        "fedora" | "nobara" | "bazzite" | "ultramarine" => return Distro::Fedora,
        _ => {}
    }
    for token in id_like.split_whitespace() {
        match token {
            "steamos" => return Distro::SteamOS,
            "arch" => return Distro::Arch,
            "ubuntu" => return Distro::Ubuntu,
            "debian" => return Distro::Debian,
            "fedora" => return Distro::Fedora,
            _ => {}
        }
    }
    Distro::Other
}

pub fn detect_distro() -> Distro {
    std::fs::read_to_string("/etc/os-release")
        .map(|s| on_ostree(parse_os_release(&s), Path::new("/run/ostree-booted").exists()))
        .unwrap_or(Distro::Other)
}

fn on_ostree(distro: Distro, ostree: bool) -> Distro {
    if ostree && distro == Distro::Fedora {
        Distro::FedoraAtomic
    } else {
        distro
    }
}

/// Parses `wine --version` output (such as `wine-11.23` or `wine-9.0 (Ubuntu 9.0~repack-4build3)`).
pub fn parse_wine_version(text: &str) -> Option<(u32, u32)> {
    let line = text.lines().next()?.trim();
    let rest = line
        .strip_prefix("wine-")
        .or_else(|| line.strip_prefix("Wine "))
        .unwrap_or(line);
    let token = rest.split_whitespace().next()?;
    let mut parts = token.split('.');
    let major: u32 = parts.next()?.parse().ok()?;
    let minor_part = parts.next()?;
    let minor_digits: String = minor_part
        .chars()
        .take_while(|c| c.is_ascii_digit())
        .collect();
    if minor_digits.is_empty() {
        return None;
    }
    let minor: u32 = minor_digits.parse().ok()?;
    Some((major, minor))
}

/// Reads a file's ELF header to tell 32-bit x86 (`Bit32`) from 64-bit x86-64 (`Bit64`).
pub fn elf_class(path: &Path) -> Option<ElfClass> {
    let mut file = File::open(path).ok()?;
    let mut hdr = [0u8; 20];
    file.read_exact(&mut hdr).ok()?;
    if &hdr[0..4] != b"\x7fELF" {
        return None;
    }
    let class = hdr[4];
    let data = hdr[5]; // 1 = little-endian
    if data != 1 {
        return None;
    }
    let machine = u16::from_le_bytes([hdr[18], hdr[19]]);
    match (class, machine) {
        (1, 3) => Some(ElfClass::Bit32),  // ELFCLASS32 + EM_386
        (2, 62) => Some(ElfClass::Bit64), // ELFCLASS64 + EM_X86_64
        _ => None,
    }
}

/// Resolves a path by canonicalising its deepest existing ancestor and re-appending the rest.
/// Works even when the leaf directory (such as a fresh `pc-wine` prefix) does not exist yet.
fn resolve_with_symlinks(path: &Path) -> PathBuf {
    let abs = std::path::absolute(path).unwrap_or_else(|_| path.to_path_buf());
    if let Ok(canon) = abs.canonicalize() {
        return canon;
    }
    let mut tail = Vec::new();
    let mut cur = abs.as_path();
    while let Some(name) = cur.file_name() {
        tail.push(name.to_os_string());
        let Some(parent) = cur.parent() else {
            break;
        };
        cur = parent;
        if let Ok(mut canon) = cur.canonicalize() {
            for part in tail.into_iter().rev() {
                canon.push(part);
            }
            return canon;
        }
    }
    abs
}

/// True when `install_root` lies inside `prefix`, following symlinks on both paths.
pub fn prefix_holds_install(prefix: &Path, install_root: &Path) -> bool {
    let prefix = resolve_with_symlinks(prefix);
    let install = resolve_with_symlinks(install_root);
    install.starts_with(&prefix)
}

fn wine_missing_message(program: &OsStr, custom: bool, distro: Distro) -> String {
    if custom {
        let fix = if distro == Distro::SteamOS {
            PROTON
        } else {
            "Check the path, or unset it to use system Wine."
        };
        return format!("PODRACE_WINE ({}) couldn't be run. {fix}", Path::new(program).display());
    }
    let hint = match distro {
        Distro::Arch => "Install wine (sudo pacman -S wine), or set PODRACE_WINE to its path.",
        Distro::Debian => {
            "Enable 32-bit packages and install Wine: sudo dpkg --add-architecture i386 && \
             sudo apt update && sudo apt install wine wine32."
        }
        Distro::Ubuntu => {
            "Enable 32-bit packages and install Wine: sudo dpkg --add-architecture i386 && \
             sudo apt update && sudo apt install wine wine32 (or install winehq-stable from \
             WineHQ for Wine 10.1+ and DXVK)."
        }
        Distro::Fedora => "Install Wine: sudo dnf install wine.",
        Distro::FedoraAtomic => {
            return format!(
                "Wine isn't installed. On Linux Podrace starts the PC game through Wine. {PROTON} \
                 Or run rpm-ostree install wine and restart the computer."
            )
        }
        Distro::SteamOS => {
            return format!(
                "SteamOS has no Wine of its own, and Podrace starts the PC game through Wine. {PROTON}"
            )
        }
        Distro::Other => {
            "Install Wine 10.1 or newer with 32-bit support, or set PODRACE_WINE to its path."
        }
    };
    format!("Wine isn't installed. On Linux Podrace starts the PC game through Wine. {hint}")
}

fn wine_old_message(version: (u32, u32), custom: bool, distro: Distro) -> String {
    let (major, minor) = version;
    let upgrade = if distro == Distro::SteamOS {
        PROTON
    } else if custom {
        "Point PODRACE_WINE at Wine 10.1 or newer, or unset it to use system Wine."
    } else {
        match distro {
            Distro::Arch => {
                "Update your system packages (sudo pacman -Syu) for a newer wine package."
            }
            Distro::Debian | Distro::Ubuntu => {
                "For DXVK, install Wine 10.1+ (such as winehq-stable from WineHQ) or point \
                 PODRACE_WINE at a newer Wine or Proton build."
            }
            Distro::Fedora => {
                "Update Wine (sudo dnf upgrade wine) or point PODRACE_WINE at Wine 10.1+."
            }
            Distro::FedoraAtomic | Distro::SteamOS => PROTON,
            Distro::Other => "Upgrade to Wine 10.1 or newer (or set PODRACE_WINE) for DXVK.",
        }
    };
    if version < OLD_WINE {
        format!(
            "Wine {major}.{minor} is old: DXVK needs Wine 10.1+, so the game will fall back to \
             slower drawing and may have input or window issues. {upgrade}"
        )
    } else {
        format!(
            "Wine {major}.{minor} is older than 10.1, which DXVK needs. The game will still run, \
             using Wine's slower built-in Direct3D. {upgrade}"
        )
    }
}

fn wine_no_32bit_message(distro: Distro) -> String {
    let hint = match distro {
        Distro::Arch => "Install the official wine package (sudo pacman -S wine).",
        Distro::Debian | Distro::Ubuntu => {
            "Run: sudo dpkg --add-architecture i386 && sudo apt update && sudo apt install wine32."
        }
        Distro::Fedora => "Run: sudo dnf install wine.",
        Distro::FedoraAtomic | Distro::SteamOS => PROTON,
        Distro::Other => "Install your distribution's 32-bit Wine package (such as wine32).",
    };
    format!(
        "This Wine installation has no 32-bit support, which the 32-bit PC game needs. {hint}"
    )
}

fn vulkan_missing_message(status: VulkanStatus, bits: ElfClass, distro: Distro) -> String {
    let arch = match bits {
        ElfClass::Bit32 => "32-bit",
        ElfClass::Bit64 => "64-bit",
    };
    let what = match status {
        VulkanStatus::NoLoader => format!("No {arch} Vulkan loader (libvulkan.so.1) was found"),
        VulkanStatus::NoDriver => format!("No {arch} Vulkan graphics driver was found"),
        VulkanStatus::SoftwareOnly => {
            format!("Only a software {arch} Vulkan driver (lavapipe) was found")
        }
        VulkanStatus::Ready => return String::new(),
    };
    let install = match (distro, bits) {
        (Distro::Arch, ElfClass::Bit32) => {
            "Enable multilib in /etc/pacman.conf and install lib32-vulkan-icd-loader with \
             lib32-vulkan-radeon (AMD), lib32-vulkan-intel (Intel) or lib32-nvidia-utils (NVIDIA)."
        }
        (Distro::Arch, ElfClass::Bit64) => {
            "Install vulkan-icd-loader with vulkan-radeon (AMD), vulkan-intel (Intel) or \
             nvidia-utils (NVIDIA)."
        }
        (Distro::Debian, ElfClass::Bit32) => {
            "Run sudo dpkg --add-architecture i386 && sudo apt update, then install \
             libvulkan1:i386 with mesa-vulkan-drivers:i386 (AMD/Intel) or \
             nvidia-vulkan-icd:i386 (NVIDIA)."
        }
        (Distro::Debian, ElfClass::Bit64) => {
            "Install libvulkan1 with mesa-vulkan-drivers (AMD/Intel) or nvidia-vulkan-icd (NVIDIA)."
        }
        (Distro::Ubuntu, ElfClass::Bit32) => {
            "Run sudo dpkg --add-architecture i386 && sudo apt update, then install \
             libvulkan1:i386 with mesa-vulkan-drivers:i386 (AMD/Intel) or \
             libnvidia-gl-<version>:i386 (NVIDIA)."
        }
        (Distro::Ubuntu, ElfClass::Bit64) => {
            "Install libvulkan1 with mesa-vulkan-drivers (AMD/Intel) or \
             libnvidia-gl-<version> (NVIDIA)."
        }
        (Distro::Fedora, ElfClass::Bit32) => {
            "Install vulkan-loader.i686 with mesa-vulkan-drivers.i686 (AMD/Intel) or \
             xorg-x11-drv-nvidia-libs.i686 (NVIDIA, from RPM Fusion)."
        }
        (Distro::FedoraAtomic, ElfClass::Bit32) => {
            "Run rpm-ostree install vulkan-loader.i686 mesa-vulkan-drivers.i686 (AMD/Intel) and \
             restart the computer. For NVIDIA, use an image that includes its drivers."
        }
        (Distro::FedoraAtomic, ElfClass::Bit64) => {
            "Update the system (rpm-ostree upgrade) and restart. For NVIDIA, use an image that \
             includes its drivers."
        }
        (Distro::Fedora, ElfClass::Bit64) => {
            "Install vulkan-loader with mesa-vulkan-drivers (AMD/Intel) or \
             xorg-x11-drv-nvidia-libs (NVIDIA, from RPM Fusion)."
        }
        (Distro::SteamOS, _) => {
            "SteamOS includes 32-bit and 64-bit Vulkan drivers; check VK_DRIVER_FILES and \
             VK_ICD_FILENAMES if you overrode them."
        }
        (Distro::Other, ElfClass::Bit32) => {
            "Install your distribution's 32-bit Vulkan loader and 32-bit GPU Vulkan driver."
        }
        (Distro::Other, ElfClass::Bit64) => {
            "Install your distribution's Vulkan loader and GPU Vulkan driver."
        }
    };
    format!(
        "{what}. DXVK won't run without it, so the game will fall back to Wine's slower \
         built-in Direct3D. {install}"
    )
}

/// Why this Linux system cannot start the PC game right now, if it can't.
/// Called by `pc::blocker` before starting a solo run, co-op room or replay.
pub fn blocker(prefix: &Path, install: &pc::Install) -> Option<String> {
    if prefix_holds_install(prefix, &install.root) {
        return Some(format!(
            "Podrace's Wine prefix {} holds the game. Set PODRACE_WINEPREFIX to a prefix of \
             Podrace's own.",
            prefix.display()
        ));
    }
    let custom = std::env::var_os("PODRACE_WINE").is_some_and(|v| !v.is_empty());
    let program = pc::wine_program();
    let wine = Command::new(&program)
        .arg("--version")
        .stdin(Stdio::null())
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .status();
    if !wine.is_ok_and(|s| s.success()) {
        return Some(wine_missing_message(&program, custom, detect_distro()));
    }
    None
}

/// Resolves `program` against `path_env` when it has no directory separator.
fn find_in_path(program: &OsStr, path_env: Option<&OsStr>) -> Option<PathBuf> {
    let p = Path::new(program);
    if p.components().count() > 1 {
        return p.is_file().then(|| p.to_path_buf());
    }
    let path_env = path_env?;
    for dir in std::env::split_paths(path_env) {
        let candidate = dir.join(program);
        if candidate.is_file() {
            return Some(candidate);
        }
    }
    None
}

/// Inspects a Wine binary and its prefix layout to classify WoW64 vs classic 32-bit vs 64-bit-only.
pub fn classify_wine_arch(exe: &Path, extra_lib_roots: &[PathBuf]) -> WineArch {
    let resolved = exe.canonicalize().unwrap_or_else(|_| exe.to_path_buf());
    let exe_class = elf_class(&resolved);
    if exe_class == Some(ElfClass::Bit32) {
        return WineArch::Classic32;
    }

    let mut lib_roots: Vec<PathBuf> = extra_lib_roots.to_vec();
    let mut bin_dirs: Vec<PathBuf> = Vec::new();
    for p in [exe, resolved.as_path()] {
        if let Some(bin) = p.parent() {
            bin_dirs.push(bin.to_path_buf());
            if let Some(prefix) = bin.parent() {
                for sub in [
                    "lib/wine",
                    "lib64/wine",
                    "lib32/wine",
                    "lib/i386-linux-gnu/wine",
                    "lib/x86_64-linux-gnu/wine",
                ] {
                    lib_roots.push(prefix.join(sub));
                }
            }
            if bin.file_name().is_some_and(|n| n == "wine") {
                lib_roots.push(bin.to_path_buf());
            }
        }
    }

    let has_elf32_sibling = bin_dirs.iter().any(|dir| {
        ["wine32", "wine"]
            .iter()
            .any(|name| elf_class(&dir.join(name)) == Some(ElfClass::Bit32))
    }) || lib_roots.iter().any(|root| {
        ["wine", "wine32"]
            .iter()
            .any(|name| elf_class(&root.join(name)) == Some(ElfClass::Bit32))
    });

    let has_i386_unix = has_elf32_sibling
        || lib_roots
            .iter()
            .any(|r| r.join("i386-unix").is_dir());
    let has_i386_windows = lib_roots.iter().any(|r| {
        r.join("i386-windows").is_dir()
            || (r.to_string_lossy().contains("i386-linux-gnu") && r.join("ntdll.dll.so").is_file())
    });
    let has_x86_64_unix = lib_roots.iter().any(|r| r.join("x86_64-unix").is_dir());
    let has_x86_64_windows = lib_roots.iter().any(|r| {
        r.join("x86_64-windows").is_dir()
            || (r.to_string_lossy().contains("x86_64-linux-gnu") && r.join("ntdll.dll.so").is_file())
    });

    if has_i386_unix {
        WineArch::Classic32
    } else if has_i386_windows && has_x86_64_unix {
        WineArch::Wow64
    } else if has_i386_windows {
        WineArch::Classic32
    } else if has_x86_64_windows || has_x86_64_unix {
        WineArch::Missing32
    } else {
        WineArch::Unknown
    }
}

fn ld_so_conf_dirs() -> Vec<PathBuf> {
    let mut dirs = Vec::new();
    let mut read_conf = |path: &Path| {
        let Ok(text) = std::fs::read_to_string(path) else {
            return;
        };
        for line in text.lines() {
            let line = line.split('#').next().unwrap_or("").trim();
            if line.is_empty() || line.starts_with("include ") {
                continue;
            }
            let p = PathBuf::from(line);
            if p.is_dir() {
                dirs.push(p);
            }
        }
    };
    read_conf(Path::new("/etc/ld.so.conf"));
    if let Ok(entries) = std::fs::read_dir("/etc/ld.so.conf.d") {
        for entry in entries.flatten() {
            let p = entry.path();
            if p.extension().is_some_and(|e| e == "conf") {
                read_conf(&p);
            }
        }
    }
    dirs
}

fn library_dirs(bits: ElfClass) -> Vec<PathBuf> {
    let mut dirs = Vec::new();
    if let Some(ld) = std::env::var_os("LD_LIBRARY_PATH") {
        dirs.extend(std::env::split_paths(&ld).filter(|p| !p.as_os_str().is_empty()));
    }
    let defaults: &[&str] = match bits {
        ElfClass::Bit32 => &[
            "/usr/lib32",
            "/usr/lib/i386-linux-gnu",
            "/usr/lib",
            "/lib32",
            "/lib/i386-linux-gnu",
            "/lib",
        ],
        ElfClass::Bit64 => &[
            "/usr/lib64",
            "/usr/lib/x86_64-linux-gnu",
            "/usr/lib",
            "/lib64",
            "/lib/x86_64-linux-gnu",
            "/lib",
        ],
    };
    dirs.extend(defaults.iter().map(PathBuf::from));
    dirs.extend(ld_so_conf_dirs());
    dirs
}

fn icd_json_paths() -> Vec<PathBuf> {
    let mut files = Vec::new();
    let push_dir = |dir: &Path, out: &mut Vec<PathBuf>| {
        if let Ok(entries) = std::fs::read_dir(dir) {
            for entry in entries.flatten() {
                let path = entry.path();
                if path.extension().is_some_and(|e| e == "json") && path.is_file() {
                    out.push(path);
                }
            }
        }
    };
    for var in ["VK_DRIVER_FILES", "VK_ICD_FILENAMES"] {
        if let Some(val) = std::env::var_os(var).filter(|v| !v.is_empty()) {
            for entry in std::env::split_paths(&val) {
                if entry.is_dir() {
                    push_dir(&entry, &mut files);
                } else if entry.is_file() {
                    files.push(entry);
                }
            }
            return files;
        }
    }
    let mut dirs = Vec::new();
    if let Some(home) = std::env::var_os("HOME").filter(|v| !v.is_empty()) {
        dirs.push(PathBuf::from(home).join(".local/share/vulkan/icd.d"));
    }
    for base in [
        "/etc/vulkan/icd.d",
        "/usr/local/share/vulkan/icd.d",
        "/usr/share/vulkan/icd.d",
        "/etc/xdg/vulkan/icd.d",
    ] {
        dirs.push(PathBuf::from(base));
    }
    if let Some(xdg) = std::env::var_os("XDG_DATA_DIRS").filter(|v| !v.is_empty()) {
        for base in std::env::split_paths(&xdg) {
            dirs.push(base.join("vulkan/icd.d"));
        }
    }
    let mut seen = BTreeSet::new();
    for dir in dirs {
        if seen.insert(dir.clone()) {
            push_dir(&dir, &mut files);
        }
    }
    files
}

fn is_software_icd(lib_path: &str, json_path: &Path) -> bool {
    let lib_lower = lib_path.to_ascii_lowercase();
    let file_lower = json_path
        .file_name()
        .and_then(|n| n.to_str())
        .unwrap_or("")
        .to_ascii_lowercase();
    lib_lower.contains("libvulkan_lvp")
        || lib_lower.contains("lavapipe")
        || file_lower.starts_with("lvp_icd")
}

/// Checks whether a Vulkan loader (`libvulkan.so.1`) and at least one hardware ICD matching `bits`
/// exist in `lib_dirs` and `icd_files`.
pub fn check_vulkan_in(
    bits: ElfClass,
    lib_dirs: &[PathBuf],
    icd_files: &[PathBuf],
) -> VulkanStatus {
    let has_loader = lib_dirs
        .iter()
        .any(|dir| elf_class(&dir.join("libvulkan.so.1")) == Some(bits));
    if !has_loader {
        return VulkanStatus::NoLoader;
    }

    let mut found_hardware = false;
    let mut found_software = false;
    for json_path in icd_files {
        let Ok(text) = std::fs::read_to_string(json_path) else {
            continue;
        };
        let Ok(val) = serde_json::from_str::<serde_json::Value>(&text) else {
            continue;
        };
        let Some(lib_path) = val
            .get("ICD")
            .and_then(|icd| icd.get("library_path"))
            .and_then(|p| p.as_str())
        else {
            continue;
        };
        let matches = if lib_path.contains('/') {
            let p = Path::new(lib_path);
            let full = if p.is_absolute() {
                p.to_path_buf()
            } else {
                json_path
                    .parent()
                    .unwrap_or_else(|| Path::new("/"))
                    .join(p)
            };
            elf_class(&full) == Some(bits)
        } else {
            lib_dirs
                .iter()
                .any(|dir| elf_class(&dir.join(lib_path)) == Some(bits))
        };
        if matches {
            if is_software_icd(lib_path, json_path) {
                found_software = true;
            } else {
                found_hardware = true;
            }
        }
    }

    if found_hardware {
        VulkanStatus::Ready
    } else if found_software {
        VulkanStatus::SoftwareOnly
    } else {
        VulkanStatus::NoDriver
    }
}

/// Fast, non-root check for a plugged-in GameCube USB adapter (`057e:0337`) via Linux sysfs.
pub fn has_gamecube_adapter() -> bool {
    let Ok(entries) = std::fs::read_dir("/sys/bus/usb/devices") else {
        return false;
    };
    for entry in entries.flatten() {
        let dir = entry.path();
        let vendor = std::fs::read_to_string(dir.join("idVendor")).unwrap_or_default();
        let product = std::fs::read_to_string(dir.join("idProduct")).unwrap_or_default();
        if vendor.trim().eq_ignore_ascii_case("057e")
            && product.trim().eq_ignore_ascii_case("0337")
        {
            return true;
        }
    }
    false
}

/// Runs all Linux PC setup checks (Wine, version, 32-bit support, Vulkan for DXVK, optional
/// install discovery and GameCube adapter check).
pub fn check_system(data_dir: &Path, scan_installs: bool) -> SetupReport {
    let distro = detect_distro();
    let custom = std::env::var_os("PODRACE_WINE").is_some_and(|v| !v.is_empty());
    let program = pc::wine_program();
    let dxvk_disabled =
        std::env::var_os("PODRACE_PC_DXVK").is_some_and(|v| v.to_string_lossy() == "0");

    let mut report = SetupReport {
        ready: true,
        gamecube_adapter: has_gamecube_adapter(),
        ..SetupReport::default()
    };

    if scan_installs {
        report.installs = find_installs_system(data_dir);
    }

    let output = Command::new(&program)
        .arg("--version")
        .stdin(Stdio::null())
        .stdout(Stdio::piped())
        .stderr(Stdio::piped())
        .output();
    let Some(output) = output.ok().filter(|o| o.status.success()) else {
        report.blocker = Some(wine_missing_message(&program, custom, distro));
        return report;
    };

    let version_text = String::from_utf8_lossy(&output.stdout).trim().to_string();
    if !version_text.is_empty() {
        report.wine_version = Some(version_text.clone());
    }
    if let Some(version) = parse_wine_version(&version_text) {
        if version < OLD_WINE || (!dxvk_disabled && version < MIN_DXVK_WINE) {
            report
                .warnings
                .push(wine_old_message(version, custom, distro));
        }
    }

    let arch = find_in_path(&program, std::env::var_os("PATH").as_deref())
        .map(|exe| {
            let system_roots = [
                "/usr/lib/wine",
                "/usr/lib64/wine",
                "/usr/lib32/wine",
                "/usr/lib/i386-linux-gnu/wine",
                "/usr/lib/x86_64-linux-gnu/wine",
            ];
            let extra: Vec<PathBuf> = if exe.starts_with("/usr") {
                system_roots.iter().map(PathBuf::from).collect()
            } else {
                Vec::new()
            };
            classify_wine_arch(&exe, &extra)
        })
        .unwrap_or(WineArch::Unknown);

    if arch == WineArch::Missing32 {
        report.warnings.push(wine_no_32bit_message(distro));
        return report;
    }

    // An unknown layout may need either kind of driver, so it gets no advice.
    let bits = match arch {
        WineArch::Wow64 => Some(ElfClass::Bit64),
        WineArch::Classic32 => Some(ElfClass::Bit32),
        WineArch::Unknown | WineArch::Missing32 => None,
    };
    if let Some(bits) = bits.filter(|_| !dxvk_disabled) {
        let status = check_vulkan_in(bits, &library_dirs(bits), &icd_json_paths());
        if status != VulkanStatus::Ready {
            report
                .warnings
                .push(vulkan_missing_message(status, bits, distro));
        }
    }

    report
}

// --- Common Linux game folder discovery ---------------------------------------------------------

/// Parses `"path"` entries from Steam's `libraryfolders.vdf`.
pub fn parse_steam_library_folders(vdf: &str) -> Vec<PathBuf> {
    let mut paths = Vec::new();
    for line in vdf.lines() {
        let mut quoted = Vec::new();
        let mut rest = line;
        while let Some(start) = rest.find('"') {
            rest = &rest[start + 1..];
            let Some(end) = rest.find('"') else { break };
            quoted.push(&rest[..end]);
            rest = &rest[end + 1..];
        }
        if quoted.len() >= 2 && quoted[0].eq_ignore_ascii_case("path") && !quoted[1].is_empty() {
            let unescaped = quoted[1].replace("\\\\", "\\");
            paths.push(PathBuf::from(unescaped));
        }
    }
    paths
}

/// Extracts `prefix:` and `exe:` paths from a Lutris game `.yml` config.
fn parse_lutris_yaml(text: &str) -> (Option<PathBuf>, Option<PathBuf>) {
    let mut prefix = None;
    let mut exe = None;
    for line in text.lines() {
        let trimmed = line.trim();
        let parse_val = |v: &str| {
            let v = v.trim().trim_matches('"').trim_matches('\'');
            (!v.is_empty()).then(|| PathBuf::from(v))
        };
        if let Some(rest) = trimmed.strip_prefix("prefix:") {
            prefix = parse_val(rest);
        } else if let Some(rest) = trimmed.strip_prefix("exe:") {
            exe = parse_val(rest);
        }
    }
    (prefix, exe)
}

/// Candidate game folders inside a single Wine prefix (`<pfx>/drive_c/...`).
fn candidates_in_prefix(prefix: &Path, out: &mut Vec<PathBuf>) {
    let Some(drive_c) = pc::entry(prefix, "drive_c") else {
        return;
    };
    for pf in ["Program Files (x86)", "Program Files"] {
        if let Some(pf_dir) = pc::entry(&drive_c, pf) {
            if let Some(giant) = pc::entry(&pf_dir, "Giant") {
                if let Some(game) = pc::entry(&giant, "LEGO Star Wars Game") {
                    out.push(game);
                }
                if let Ok(entries) = std::fs::read_dir(&giant) {
                    for entry in entries.flatten() {
                        let p = entry.path();
                        if p.is_dir() {
                            out.push(p);
                        }
                    }
                }
            }
            if let Some(game) = pc::entry(&pf_dir, "LEGO Star Wars Game") {
                out.push(game);
            }
        }
    }
    if let Some(giant) = pc::entry(&drive_c, "Giant") {
        if let Some(game) = pc::entry(&giant, "LEGO Star Wars Game") {
            out.push(game);
        }
    }
    if let Some(game) = pc::entry(&drive_c, "LEGO Star Wars Game") {
        out.push(game);
    }
}

/// Scans common Linux locations (Wine, Lutris, Bottles, Steam/Proton) for a valid PC install
/// matching `sha256`. Skips anything inside `excluded` (such as Podrace's own data/prefix dirs)
/// and deduplicates symlinked paths.
pub fn find_installs_in(
    home: &Path,
    config_home: &Path,
    data_home: &Path,
    wineprefix_env: Option<&Path>,
    excluded: &[&Path],
    sha256: &str,
) -> Vec<PathBuf> {
    let mut prefixes: Vec<PathBuf> = Vec::new();
    let mut direct: Vec<PathBuf> = Vec::new();

    if let Some(pfx) = wineprefix_env {
        prefixes.push(pfx.to_path_buf());
    }
    prefixes.push(home.join(".wine"));

    // Lutris default prefixes and direct folders under ~/Games.
    let games_dir = home.join("Games");
    if let Ok(entries) = std::fs::read_dir(&games_dir) {
        for entry in entries.flatten() {
            let p = entry.path();
            if p.is_dir() {
                prefixes.push(p.clone());
                direct.push(p);
            }
        }
    }
    // Lutris YAML game configs (~/.config/lutris/games/*.yml).
    let lutris_games = config_home.join("lutris/games");
    if let Ok(entries) = std::fs::read_dir(&lutris_games) {
        for entry in entries.flatten() {
            let p = entry.path();
            if p.extension()
                .is_some_and(|e| e == "yml" || e == "yaml")
            {
                if let Ok(text) = std::fs::read_to_string(&p) {
                    let (pfx, exe) = parse_lutris_yaml(&text);
                    if let Some(pfx) = pfx {
                        prefixes.push(pfx);
                    }
                    if let Some(exe) = exe {
                        if let Some(parent) = exe.parent() {
                            direct.push(parent.to_path_buf());
                        }
                    }
                }
            }
        }
    }

    // Bottles (native and Flatpak).
    for bottles_dir in [
        data_home.join("bottles/bottles"),
        home.join(".var/app/com.usebottles.bottles/data/bottles/bottles"),
    ] {
        if let Ok(entries) = std::fs::read_dir(&bottles_dir) {
            for entry in entries.flatten() {
                let p = entry.path();
                if p.is_dir() {
                    prefixes.push(p);
                }
            }
        }
    }

    // Steam / Proton (native, ~/.steam/steam symlink, Flatpak, and extra library folders).
    let mut steam_roots = vec![
        data_home.join("Steam"),
        home.join(".steam/steam"),
        home.join(".var/app/com.valvesoftware.Steam/.local/share/Steam"),
    ];
    let mut extra_libs = Vec::new();
    for root in &steam_roots {
        let vdf = root.join("steamapps/libraryfolders.vdf");
        if let Ok(text) = std::fs::read_to_string(&vdf) {
            extra_libs.extend(parse_steam_library_folders(&text));
        }
    }
    steam_roots.extend(extra_libs);
    for steam_root in steam_roots {
        let compat = steam_root.join("steamapps/compatdata");
        if let Ok(entries) = std::fs::read_dir(&compat) {
            for entry in entries.flatten() {
                let pfx = entry.path().join("pfx");
                if pfx.is_dir() {
                    prefixes.push(pfx);
                }
            }
        }
    }

    let mut candidates = direct;
    let mut seen_prefixes = BTreeSet::new();
    for pfx in prefixes {
        if !pfx.is_dir() {
            continue;
        }
        let canon = pfx.canonicalize().unwrap_or_else(|_| pfx.clone());
        if seen_prefixes.insert(canon) {
            candidates_in_prefix(&pfx, &mut candidates);
        }
    }

    let excluded_resolved: Vec<PathBuf> = excluded
        .iter()
        .map(|p| resolve_with_symlinks(p))
        .collect();
    let mut seen_installs = BTreeSet::new();
    let mut found = Vec::new();
    for dir in candidates {
        if !dir.is_dir() {
            continue;
        }
        let Ok(canon) = dir.canonicalize() else {
            continue;
        };
        if excluded_resolved.iter().any(|ex| canon.starts_with(ex)) {
            continue;
        }
        if !seen_installs.insert(canon) {
            continue;
        }
        // Only hash LegoStarwars.exe if it's actually present here.
        if pc::entry(&dir, pc::EXE_NAME).is_none_or(|p| !p.is_file()) {
            continue;
        }
        if let Ok(install) = pc::check_against(&dir, sha256) {
            found.push(install.root);
        }
    }
    found.sort();
    found
}

/// Scans standard Linux locations using the current user's environment.
pub fn find_installs_system(data_dir: &Path) -> Vec<PathBuf> {
    let Some(home) = std::env::var_os("HOME")
        .filter(|v| !v.is_empty())
        .map(PathBuf::from)
    else {
        return Vec::new();
    };
    let config_home = std::env::var_os("XDG_CONFIG_HOME")
        .filter(|v| !v.is_empty())
        .map(PathBuf::from)
        .unwrap_or_else(|| home.join(".config"));
    let data_home = std::env::var_os("XDG_DATA_HOME")
        .filter(|v| !v.is_empty())
        .map(PathBuf::from)
        .unwrap_or_else(|| home.join(".local/share"));
    let wineprefix_env = std::env::var_os("WINEPREFIX")
        .filter(|v| !v.is_empty())
        .map(PathBuf::from);
    let own_prefix = pc::prefix(data_dir);
    let run_dir = crate::pc_saves::run_dir(data_dir);
    let playback_dir = crate::pc_saves::playback_dir(data_dir);
    find_installs_in(
        &home,
        &config_home,
        &data_home,
        wineprefix_env.as_deref(),
        &[&own_prefix, &run_dir, &playback_dir],
        pc::JP_SHA256,
    )
}

/// Shortens `$HOME/...` to `~/...` for display in compact UI labels.
pub fn shorten_home(path: &Path) -> String {
    if let Some(home) = std::env::var_os("HOME").filter(|v| !v.is_empty()) {
        if let Ok(rel) = path.strip_prefix(&home) {
            return format!("~/{}", rel.display());
        }
    }
    path.display().to_string()
}

/// Default starting directory for the "Browse…" folder picker on Linux.
pub fn browse_start_dir(current: Option<&Path>, found: &[PathBuf]) -> Option<PathBuf> {
    if let Some(cur) = current {
        let dir = if cur.is_dir() { cur } else { cur.parent()? };
        if dir.is_dir() {
            return Some(dir.to_path_buf());
        }
    }
    if let Some(first) = found.first() {
        if let Some(parent) = first.parent() {
            if parent.is_dir() {
                return Some(parent.to_path_buf());
            }
        }
    }
    let home = PathBuf::from(std::env::var_os("HOME").filter(|v| !v.is_empty())?);
    let games = home.join("Games");
    if games.is_dir() {
        return Some(games);
    }
    home.is_dir().then_some(home)
}

#[cfg(test)]
mod tests {
    use super::*;
    #[cfg(unix)]
    use sha2::{Digest, Sha256};

    fn fake_elf(class: u8, machine: u16) -> [u8; 20] {
        let mut hdr = [0u8; 20];
        hdr[0..4].copy_from_slice(b"\x7fELF");
        hdr[4] = class;
        hdr[5] = 1; // little-endian
        hdr[18..20].copy_from_slice(&machine.to_le_bytes());
        hdr
    }

    fn write_install(dir: &Path, exe_bytes: &[u8]) {
        std::fs::create_dir_all(dir.join("LEGO_DATA")).unwrap();
        std::fs::write(dir.join("LegoStarwars.exe"), exe_bytes).unwrap();
        std::fs::write(dir.join("binkw32.dll"), b"bink").unwrap();
    }

    #[test]
    fn parses_os_release_for_supported_distros() {
        assert_eq!(parse_os_release("ID=arch\n"), Distro::Arch);
        assert_eq!(parse_os_release("ID=cachyos\nID_LIKE=arch\n"), Distro::Arch);
        assert_eq!(parse_os_release("ID=debian\n"), Distro::Debian);
        assert_eq!(parse_os_release("ID=ubuntu\nID_LIKE=debian\n"), Distro::Ubuntu);
        assert_eq!(
            parse_os_release("ID=pop\nID_LIKE=\"ubuntu debian\"\n"),
            Distro::Ubuntu
        );
        assert_eq!(parse_os_release("ID=fedora\n"), Distro::Fedora);
        assert_eq!(
            parse_os_release("ID=steamos\nID_LIKE=arch\n"),
            Distro::SteamOS
        );
        assert_eq!(parse_os_release("ID=nixos\n"), Distro::Other);
    }

    #[test]
    fn parses_wine_versions() {
        assert_eq!(parse_wine_version("wine-11.23\n"), Some((11, 23)));
        assert_eq!(
            parse_wine_version("wine-9.0 (Ubuntu 9.0~repack-4build3)"),
            Some((9, 0))
        );
        assert_eq!(parse_wine_version("wine-10.1 (Staging)"), Some((10, 1)));
        assert_eq!(parse_wine_version("wine-10.0-rc1"), Some((10, 0)));
        assert_eq!(parse_wine_version("wine-6.0.3"), Some((6, 0)));
        assert_eq!(parse_wine_version("garbage"), None);
    }

    #[test]
    fn classifies_elf_headers_and_wine_architectures() {
        let dir = tempfile::tempdir().unwrap();
        let elf32 = dir.path().join("bin32");
        let elf64 = dir.path().join("bin64");
        let script = dir.path().join("script");
        std::fs::write(&elf32, fake_elf(1, 3)).unwrap();
        std::fs::write(&elf64, fake_elf(2, 62)).unwrap();
        std::fs::write(&script, b"#!/bin/sh\n").unwrap();
        assert_eq!(elf_class(&elf32), Some(ElfClass::Bit32));
        assert_eq!(elf_class(&elf64), Some(ElfClass::Bit64));
        assert_eq!(elf_class(&script), None);

        // Pure WoW64 layout (Arch / Wine 10+).
        let wow = dir.path().join("wow64");
        std::fs::create_dir_all(wow.join("bin")).unwrap();
        std::fs::create_dir_all(wow.join("lib/wine/i386-windows")).unwrap();
        std::fs::create_dir_all(wow.join("lib/wine/x86_64-unix")).unwrap();
        std::fs::write(wow.join("bin/wine"), fake_elf(2, 62)).unwrap();
        assert_eq!(classify_wine_arch(&wow.join("bin/wine"), &[]), WineArch::Wow64);

        // Classic multi-arch layout (Debian/Ubuntu/Fedora with 32-bit Wine).
        let classic = dir.path().join("classic");
        std::fs::create_dir_all(classic.join("bin")).unwrap();
        std::fs::create_dir_all(classic.join("lib/wine/i386-unix")).unwrap();
        std::fs::create_dir_all(classic.join("lib/wine/i386-windows")).unwrap();
        std::fs::write(classic.join("bin/wine"), b"#!/bin/sh\n").unwrap();
        assert_eq!(
            classify_wine_arch(&classic.join("bin/wine"), &[]),
            WineArch::Classic32
        );

        // 64-bit-only Wine layout (missing wine32).
        let only64 = dir.path().join("only64");
        std::fs::create_dir_all(only64.join("bin")).unwrap();
        std::fs::create_dir_all(only64.join("lib/wine/x86_64-windows")).unwrap();
        std::fs::write(only64.join("bin/wine"), b"#!/bin/sh\n").unwrap();
        assert_eq!(
            classify_wine_arch(&only64.join("bin/wine"), &[]),
            WineArch::Missing32
        );

        // Unrecognised custom wrapper must not emit a false Missing32 warning.
        let custom = dir.path().join("custom");
        std::fs::create_dir_all(custom.join("bin")).unwrap();
        std::fs::write(custom.join("bin/my-wine"), b"#!/bin/sh\n").unwrap();
        assert_eq!(
            classify_wine_arch(&custom.join("bin/my-wine"), &[]),
            WineArch::Unknown
        );
    }

    #[test]
    fn detects_32bit_vulkan_loader_hardware_driver_and_software_only() {
        let dir = tempfile::tempdir().unwrap();
        let lib32 = dir.path().join("lib32");
        let lib64 = dir.path().join("lib64");
        let icd_dir = dir.path().join("icd.d");
        std::fs::create_dir_all(&lib32).unwrap();
        std::fs::create_dir_all(&lib64).unwrap();
        std::fs::create_dir_all(&icd_dir).unwrap();

        // Missing loader.
        assert_eq!(
            check_vulkan_in(ElfClass::Bit32, &[lib32.clone()], &[]),
            VulkanStatus::NoLoader
        );

        // 64-bit loader does not satisfy a 32-bit check.
        std::fs::write(lib64.join("libvulkan.so.1"), fake_elf(2, 62)).unwrap();
        assert_eq!(
            check_vulkan_in(ElfClass::Bit32, &[lib32.clone(), lib64.clone()], &[]),
            VulkanStatus::NoLoader
        );

        // 32-bit loader present, no ICD yet.
        std::fs::write(lib32.join("libvulkan.so.1"), fake_elf(1, 3)).unwrap();
        assert_eq!(
            check_vulkan_in(ElfClass::Bit32, &[lib32.clone()], &[]),
            VulkanStatus::NoDriver
        );

        // Software-only lavapipe ICD.
        std::fs::write(lib32.join("libvulkan_lvp.so"), fake_elf(1, 3)).unwrap();
        let lvp_json = icd_dir.join("lvp_icd.i686.json");
        std::fs::write(
            &lvp_json,
            r#"{"ICD":{"library_path":"libvulkan_lvp.so","api_version":"1.4.0"}}"#,
        )
        .unwrap();
        assert_eq!(
            check_vulkan_in(ElfClass::Bit32, &[lib32.clone()], &[lvp_json.clone()]),
            VulkanStatus::SoftwareOnly
        );

        // Bare hardware ICD library name resolved in lib32 (like nvidia_icd.json).
        std::fs::write(lib32.join("libvulkan_radeon.so"), fake_elf(1, 3)).unwrap();
        let radeon_json = icd_dir.join("radeon_icd.i686.json");
        std::fs::write(
            &radeon_json,
            r#"{"ICD":{"library_path":"libvulkan_radeon.so","api_version":"1.4.0"}}"#,
        )
        .unwrap();
        assert_eq!(
            check_vulkan_in(ElfClass::Bit32, &[lib32.clone()], &[lvp_json, radeon_json]),
            VulkanStatus::Ready
        );
    }

    #[cfg(unix)]
    #[test]
    fn prefix_holds_install_follows_symlinks_even_before_prefix_exists() {
        let dir = tempfile::tempdir().unwrap();
        let real_data = dir.path().join("real data");
        let game = real_data.join("pc-wine/drive_c/Giant/LEGO Star Wars Game");
        std::fs::create_dir_all(&game).unwrap();
        let data_link = dir.path().join("data-link");
        std::os::unix::fs::symlink(&real_data, &data_link).unwrap();

        assert!(prefix_holds_install(&data_link.join("pc-wine"), &game));
        assert!(!prefix_holds_install(
            &data_link.join("other-prefix"),
            &game
        ));
    }

    #[test]
    fn distro_advice_names_verified_packages() {
        assert!(vulkan_missing_message(VulkanStatus::NoDriver, ElfClass::Bit32, Distro::Arch)
            .contains("lib32-vulkan-icd-loader"));
        assert!(vulkan_missing_message(VulkanStatus::NoDriver, ElfClass::Bit32, Distro::Debian)
            .contains("mesa-vulkan-drivers:i386"));
        assert!(vulkan_missing_message(VulkanStatus::NoDriver, ElfClass::Bit32, Distro::Ubuntu)
            .contains("libvulkan1:i386"));
        assert!(vulkan_missing_message(VulkanStatus::NoDriver, ElfClass::Bit32, Distro::Fedora)
            .contains("vulkan-loader.i686"));
        // SteamOS has no system Wine, so nothing may send people back to it.
        for text in [
            wine_missing_message(OsStr::new("wine"), false, Distro::SteamOS),
            wine_missing_message(OsStr::new("/gone/wine"), true, Distro::SteamOS),
            wine_old_message((9, 0), true, Distro::SteamOS),
            wine_no_32bit_message(Distro::SteamOS),
        ] {
            assert!(text.contains("PODRACE_WINE") && text.contains("Proton 11.0"), "{text}");
            assert!(!text.contains("unset"), "{text}");
        }
        let atomic = on_ostree(parse_os_release("ID=bazzite\nID_LIKE=fedora"), true);
        assert_eq!(atomic, Distro::FedoraAtomic);
        assert_eq!(on_ostree(Distro::Fedora, false), Distro::Fedora);
        for text in [
            wine_missing_message(OsStr::new("wine"), false, atomic),
            wine_old_message((9, 0), false, atomic),
            wine_no_32bit_message(atomic),
            vulkan_missing_message(VulkanStatus::NoDriver, ElfClass::Bit32, atomic),
        ] {
            assert!(!text.contains("dnf"), "{text}");
        }
        assert!(wine_no_32bit_message(Distro::Debian).contains("wine32"));
    }

    #[test]
    fn parses_steam_library_folders_vdf() {
        let vdf = r#"
"libraryfolders"
{
    "0"
    {
        "path"		"/home/alice/.local/share/Steam"
    }
    "1"
    {
        "path"		"/mnt/My Games/SteamLibrary"
    }
}
"#;
        assert_eq!(
            parse_steam_library_folders(vdf),
            vec![
                PathBuf::from("/home/alice/.local/share/Steam"),
                PathBuf::from("/mnt/My Games/SteamLibrary"),
            ]
        );
    }

    #[cfg(unix)]
    #[test]
    fn finds_installs_across_wine_lutris_bottles_steam_spaces_and_symlinks() {
        let tmp = tempfile::tempdir().unwrap();
        let home = tmp.path().join("home user");
        let config = home.join(".config");
        let data = home.join(".local/share");
        std::fs::create_dir_all(&config).unwrap();
        std::fs::create_dir_all(&data).unwrap();

        let jp_bytes = b"jp-1.0-test-exe";
        let sha = format!("{:x}", Sha256::digest(jp_bytes));

        // 1. Lutris prefix with spaces.
        let lutris_game = home.join(
            "Games/lego-star-wars-jp/drive_c/Program Files (x86)/Giant/LEGO Star Wars Game",
        );
        write_install(&lutris_game, jp_bytes);

        // 2. Bottles prefix.
        let bottles_game =
            data.join("bottles/bottles/LSW/drive_c/Program Files/Giant/LEGO Star Wars Game");
        write_install(&bottles_game, jp_bytes);

        // 3. Steam/Proton prefix, plus ~/.steam/steam symlink pointing to the same Steam dir.
        let steam_game = data.join(
            "Steam/steamapps/compatdata/12345/pfx/drive_c/Program Files (x86)/Giant/LEGO Star Wars Game",
        );
        write_install(&steam_game, jp_bytes);
        std::fs::create_dir_all(home.join(".steam")).unwrap();
        std::os::unix::fs::symlink(data.join("Steam"), home.join(".steam/steam")).unwrap();

        // 4. Wrong build in ~/.wine must be ignored.
        let wrong_game = home.join(".wine/drive_c/Giant/LEGO Star Wars Game");
        write_install(&wrong_game, b"other-build");

        // 5. Copy inside Podrace's excluded prefix must be ignored.
        let own_prefix = data.join("podrace/pc-wine");
        let excluded_game = own_prefix.join("drive_c/Giant/LEGO Star Wars Game");
        write_install(&excluded_game, jp_bytes);

        let found = find_installs_in(&home, &config, &data, None, &[&own_prefix], &sha);
        assert_eq!(found.len(), 3, "found: {found:?}");
        assert!(found.contains(&lutris_game));
        assert!(found.contains(&bottles_game));
        assert!(found.contains(&steam_game));
    }

    #[cfg(unix)]
    #[test]
    fn replays_and_log_export_handle_linux_spaces_and_symlinks() {
        use std::io::Read;

        let tmp = tempfile::tempdir().unwrap();
        let real_data = tmp.path().join("podrace data (linux)");
        let data_link = tmp.path().join("linked data dir");
        std::fs::create_dir_all(&real_data).unwrap();
        std::os::unix::fs::symlink(&real_data, &data_link).unwrap();

        // PC logs (one real file, one symlinked log file) inside symlinked data dir with spaces.
        std::fs::write(real_data.join("pc-game.log"), "Podrace PC: solo ok\n").unwrap();
        let external_log = tmp.path().join("ext run.log");
        std::fs::write(&external_log, "Podrace PC: linked ok\n").unwrap();
        std::os::unix::fs::symlink(&external_log, real_data.join("pc-run.1.log")).unwrap();

        let dirs = crate::settings::Dirs {
            config: tmp.path().join("cfg dir"),
            user: data_link.join("User"),
            data: data_link.clone(),
        };
        let out_zip = tmp.path().join("exported logs (test)/my logs.zip");
        std::fs::create_dir_all(out_zip.parent().unwrap()).unwrap();
        let count = crate::export::write(
            &out_zip,
            &dirs,
            &crate::settings::Settings::default(),
            &["PC run ready".into()],
        )
        .unwrap();
        assert!(count >= 5, "expected about, settings, launcher + 2 PC logs, got {count}");
        let mut zip = zip::ZipArchive::new(std::fs::File::open(&out_zip).unwrap()).unwrap();
        let mut text = String::new();
        zip.by_name("Logs/pc-game.log")
            .unwrap()
            .read_to_string(&mut text)
            .unwrap();
        assert!(text.contains("solo ok"));
        text.clear();
        zip.by_name("Logs/pc-run.1.log")
            .unwrap()
            .read_to_string(&mut text)
            .unwrap();
        assert!(text.contains("linked ok"));

        // PC replay created under symlinked data dir with spaces, plus symlinked import/export.
        let replay_root = crate::pc_replays::root(&data_link);
        let meta = crate::pc_replays::PcMeta {
            game: podrace_proto::PC_JP_1_0.into(),
            version: crate::VERSION.into(),
            link_compat: Some(podrace_proto::LINK_COMPAT),
            started: 1_796_481_845,
            exe_sha256: pc::JP_SHA256.into(),
            ..Default::default()
        };
        let replay_path =
            crate::pc_replays::create(&replay_root, &meta, &[], &crate::pc_saves::Saves::new()).unwrap();
        assert!(replay_path.is_file());
        let export_dst = tmp.path().join("shared replays/my run.podrace-pc");
        std::fs::create_dir_all(export_dst.parent().unwrap()).unwrap();
        crate::pc_replays::export(&replay_path, &export_dst).unwrap();
        assert_eq!(
            std::fs::read(&replay_path).unwrap(),
            std::fs::read(&export_dst).unwrap()
        );
    }
}
