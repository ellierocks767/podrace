//! Updates. When Podrace opens it asks GitHub for the latest release (or, with beta releases on,
//! the newest prerelease or release that has this system's package). If that's newer, it
//! downloads this platform's package in the background and checks it against the release's
//! SHA256SUMS. The new version goes in when the player restarts Podrace from the sidebar, or
//! otherwise when Podrace closes.
//!
//! Two kinds of install update themselves:
//! - a zip unpacked anywhere the player can write: each file is swapped in place. A running
//!   program can be renamed on Windows and Linux, so the old files move aside as `*.old` and are
//!   deleted the next time Podrace opens.
//! - the Windows installer's (it leaves `installer.txt` beside podrace.exe): the new .msi runs
//!   once Podrace has closed. It installs per user, so it needs no administrator.
//!
//! Anywhere else (a dev build, a folder Podrace can't write) the sidebar only links the release.
//!
//! A zip install takes the small update zip (`podrace-X.Y.Z-<platform>-update.zip`) when it can:
//! the package without its emulator part (the emulator, Podrace Dolphin, their libraries), which
//! only changes when the emulator does. The update zip's `emulator.sha256` lists that part's files;
//! if this install's copies all match, the update zip is all it needs. Otherwise it downloads the
//! whole package too.

use std::fs;
use std::io::{Read, Write};
use std::path::{Path, PathBuf};
use std::time::Duration;

use sha2::{Digest, Sha256};

pub const REPO: &str = "ellierocks767/podrace";
const TAG_PREFIX: &str = "podrace-v";
/// Left beside podrace.exe by the Windows installer (Tools/podrace/podrace.wxs).
pub const MSI_MARKER: &str = "installer.txt";
/// The files a zip update moved aside, one path per line, for the next start to delete.
const OLD_LIST: &str = ".podrace-old";
/// A release's packages are well under this; it bounds a download from a bad response.
const MAX_DOWNLOAD: u64 = 1 << 30;
/// In each package: the emulator part's files and their SHA-256s, in `sha256sum`'s format.
const EMULATOR_SUMS: &str = "emulator.sha256";
/// In each package: LINK_COMPAT as decimal text, so compatible launcher hotfixes can apply
/// silently on close without nagging players to restart.
const LINK_COMPAT_FILE: &str = "link-compat.txt";

#[derive(Clone, Debug, PartialEq)]
pub enum Install {
    /// Unpacked from a zip into this folder, which Podrace can write.
    Zip(PathBuf),
    /// Installed by the Windows installer into this folder.
    Msi(PathBuf),
    /// Can't update itself (why, for the log).
    Manual(String),
}

/// How this copy of Podrace was installed, from where it runs.
pub fn install() -> Install {
    if cfg!(debug_assertions) {
        return Install::Manual("a development build".into());
    }
    let Some(dir) = std::env::current_exe()
        .ok()
        .and_then(|exe| exe.canonicalize().ok())
        .and_then(|exe| exe.parent().map(Path::to_path_buf))
    else {
        return Install::Manual("Podrace couldn't find its own folder".into());
    };
    let emulator = dir.join(format!("podrace-emu{}", std::env::consts::EXE_SUFFIX));
    if !emulator.is_file() || !dir.join("Sys").is_dir() {
        return Install::Manual("not a release install (no podrace-emu and Sys beside it)".into());
    }
    if cfg!(windows) && dir.join(MSI_MARKER).is_file() {
        return Install::Msi(dir);
    }
    let probe = dir.join(".podrace-write-test");
    match fs::write(&probe, b"") {
        Ok(()) => {
            let _ = fs::remove_file(&probe);
            Install::Zip(dir)
        }
        Err(e) => Install::Manual(format!("Podrace can't write its folder: {e}")),
    }
}

/// Deletes what the last update moved aside, and old downloads. Run once at start.
pub fn clean_up(install: &Install, downloads: &Path) {
    if let Install::Zip(dir) | Install::Msi(dir) = install {
        let list = dir.join(OLD_LIST);
        if let Ok(text) = fs::read_to_string(&list) {
            let mut kept = String::new();
            for line in text.lines().filter(|l| !l.is_empty()) {
                let path = dir.join(line);
                if path.exists() && fs::remove_file(&path).is_err() {
                    kept.push_str(line);
                    kept.push('\n');
                }
            }
            let _ = if kept.is_empty() {
                fs::remove_file(&list)
            } else {
                fs::write(&list, kept)
            };
        }
    }
    let _ = fs::remove_dir_all(downloads);
}

pub type Version = (u32, u32, u32);

pub fn parse_version(text: &str) -> Option<Version> {
    let mut parts = text.trim().split('.').map(|p| p.parse::<u32>().ok());
    let version = (parts.next()??, parts.next()??, parts.next()??);
    parts.next().is_none().then_some(version)
}

fn platform() -> Option<&'static str> {
    if cfg!(all(windows, target_arch = "x86_64")) {
        Some("windows-x64")
    } else if cfg!(all(target_os = "linux", target_arch = "x86_64")) {
        Some("linux-x64")
    } else {
        None
    }
}

/// The package this platform installs from a release, by name.
fn package_name(install: &Install, version: &str) -> Option<String> {
    let ext = match install {
        Install::Msi(_) => "msi",
        _ => "zip",
    };
    Some(format!("podrace-{version}-{}.{ext}", platform()?))
}

/// The update zip, the package without its emulator part, for a writable install (zip or per-user
/// Windows MSI).
fn update_name(install: &Install, version: &str) -> Option<String> {
    match install {
        Install::Zip(_) | Install::Msi(_) => {
            Some(format!("podrace-{version}-{}-update.zip", platform()?))
        }
        Install::Manual(_) => None,
    }
}

fn dir_writable(dir: &Path) -> bool {
    let probe = dir.join(".podrace-write-test");
    if fs::write(&probe, b"").is_ok() {
        let _ = fs::remove_file(&probe);
        true
    } else {
        false
    }
}

fn same_link_compat(staged: &Path) -> bool {
    fs::read_to_string(staged.join(LINK_COMPAT_FILE))
        .ok()
        .and_then(|text| text.trim().parse::<u32>().ok())
        .is_some_and(|compat| compat == podrace_proto::LINK_COMPAT)
}

#[derive(Clone, Debug)]
pub struct Release {
    pub version: String,
    /// The release's page, for a player to download it by hand.
    pub page: String,
    package: Option<(String, String)>,
    /// The update zip, when the release has one (from 0.2.3 on).
    update: Option<(String, String)>,
    sums: Option<String>,
}

#[derive(Clone, Debug)]
pub enum Status {
    /// Downloading this version.
    Downloading(String),
    /// Downloaded and checked: installs on restart or close.
    Ready(Ready),
    /// A newer release this install can't take by itself.
    Manual(Release),
    Failed(String),
}

#[derive(Clone, Debug)]
pub struct Ready {
    pub version: String,
    /// The unpacked zip (its `podrace` folder's contents), or the .msi.
    pub staged: PathBuf,
    /// Swap files directly into the install folder (true for zip updates and fast MSI hotfixes).
    pub in_place: bool,
    /// Same LINK_COMPAT and unchanged emulator: apply quietly on close with no restart prompt.
    pub silent: bool,
}

fn agent() -> ureq::Agent {
    ureq::Agent::config_builder()
        .timeout_global(Some(Duration::from_secs(30)))
        .user_agent(concat!("podrace/", env!("CARGO_PKG_VERSION")))
        .build()
        .into()
}

/// The newest release to update to, if it's newer than `current`: the latest stable release, or
/// with `beta`, the newest release or prerelease (main's builds go out as prereleases until one is
/// promoted).
pub fn check(install: &Install, current: &str, beta: bool) -> Result<Option<Release>, String> {
    if !beta {
        let json = get(&format!(
            "https://api.github.com/repos/{REPO}/releases/latest"
        ))?;
        return Ok(release_from(install, current, &json));
    }
    let json = get(&format!(
        "https://api.github.com/repos/{REPO}/releases?per_page=30"
    ))?;
    Ok(newest(
        install,
        current,
        json.as_array().map(Vec::as_slice).unwrap_or_default(),
    ))
}

fn get(url: &str) -> Result<serde_json::Value, String> {
    let text = agent()
        .get(url)
        .header("Accept", "application/vnd.github+json")
        .call()
        .map_err(|e| format!("couldn't ask GitHub for releases: {e}"))?
        .body_mut()
        .read_to_string()
        .map_err(|e| format!("couldn't read GitHub's answer: {e}"))?;
    serde_json::from_str(&text).map_err(|e| format!("GitHub's answer isn't JSON: {e}"))
}

/// The highest version in `releases` that's newer than `current` and ready for this system. One
/// still waiting for this system's package gives way to the next one down.
fn newest(install: &Install, current: &str, releases: &[serde_json::Value]) -> Option<Release> {
    let mut found: Vec<Release> = releases
        .iter()
        .filter(|json| !json["draft"].as_bool().unwrap_or(false))
        .filter_map(|json| release_from(install, current, json))
        .collect();
    found.sort_by_key(|release| parse_version(&release.version));
    found.pop()
}

/// One release from GitHub's JSON, if it's newer than `current` and has this system's package.
fn release_from(install: &Install, current: &str, json: &serde_json::Value) -> Option<Release> {
    let tag = json["tag_name"].as_str().unwrap_or_default();
    let version = tag.strip_prefix(TAG_PREFIX)?;
    match (parse_version(version), parse_version(current)) {
        (Some(latest), Some(current)) if latest > current => {}
        _ => return None,
    }
    let assets: Vec<(String, String)> = json["assets"]
        .as_array()
        .map(|assets| {
            assets
                .iter()
                .filter_map(|a| {
                    Some((
                        a["name"].as_str()?.to_string(),
                        a["browser_download_url"].as_str()?.to_string(),
                    ))
                })
                .collect()
        })
        .unwrap_or_default();
    let find = |name: &str| assets.iter().find(|(n, _)| n == name).cloned();
    let name = package_name(install, version);
    let package = name.as_deref().and_then(find);
    let update = update_name(install, version).as_deref().and_then(find);
    let sums = find("SHA256SUMS").map(|(_, url)| url);
    // A release goes out with Linux's package and gets Windows' when that build finishes (SHA256SUMS
    // first, then the package): until this system's package is up, there's nothing to update to.
    if name.is_some() && (package.is_none() || sums.is_none()) {
        return None;
    }
    Some(Release {
        version: version.to_string(),
        page: json["html_url"]
            .as_str()
            .map(str::to_string)
            .unwrap_or_else(|| format!("https://github.com/{REPO}/releases/tag/{tag}")),
        package,
        update,
        sums,
    })
}

/// Downloads what `install` needs of the release, checks it, and unpacks a zip: the update zip
/// alone when this install's emulator part matches the release's and the folder is writable,
/// otherwise calls `on_full_download` and fetches the whole package.
pub fn download(
    install: &Install,
    release: &Release,
    downloads: &Path,
    on_full_download: impl FnOnce(),
) -> Result<Ready, String> {
    let (Some((name, url)), Some(sums_url)) = (&release.package, &release.sums) else {
        return Err(format!(
            "Podrace {} has no package for this system",
            release.version
        ));
    };
    let agent = agent();
    let sums = agent
        .get(sums_url)
        .call()
        .map_err(|e| format!("couldn't download SHA256SUMS: {e}"))?
        .body_mut()
        .read_to_string()
        .map_err(|e| format!("couldn't read SHA256SUMS: {e}"))?;

    let _ = fs::remove_dir_all(downloads);
    fs::create_dir_all(downloads)
        .map_err(|e| format!("couldn't make {}: {e}", downloads.display()))?;
    let staged = downloads.join(format!("podrace-{}", release.version));

    let in_place_dir = match install {
        Install::Zip(dir) => Some(dir.as_path()),
        Install::Msi(dir) if dir_writable(dir) => Some(dir.as_path()),
        _ => None,
    };
    if let (Some(dir), Some((update, update_url))) = (in_place_dir, &release.update) {
        // Any trouble with the update zip only costs the whole package.
        let small = fetch(&agent, &sums, update, update_url, downloads).and_then(|file| {
            unpack(&file, &staged, false)?;
            let _ = fs::remove_file(&file);
            let list = fs::read_to_string(staged.join(EMULATOR_SUMS))
                .map_err(|e| format!("{update} has no {EMULATOR_SUMS}: {e}"))?;
            emulator_matches(&list, dir)
        });
        match small {
            Ok(true) => {
                let silent = same_link_compat(&staged);
                return Ok(Ready {
                    version: release.version.clone(),
                    staged,
                    in_place: true,
                    silent,
                });
            }
            Ok(false) => eprintln!(
                "podrace: Podrace {}'s emulator is new: downloading the whole package",
                release.version
            ),
            Err(e) => eprintln!("podrace: {e}; downloading the whole package"),
        }
        let _ = fs::remove_dir_all(&staged);
    }

    on_full_download();
    let file = fetch(&agent, &sums, name, url, downloads)?;
    let (staged, in_place) = match install {
        Install::Msi(_) => (file, false),
        _ => {
            unpack(&file, &staged, true)?;
            let _ = fs::remove_file(&file);
            (staged, true)
        }
    };
    Ok(Ready {
        version: release.version.clone(),
        staged,
        in_place,
        silent: false,
    })
}

/// Downloads `name` into `downloads` and checks it against its line in `sums`.
fn fetch(
    agent: &ureq::Agent,
    sums: &str,
    name: &str,
    url: &str,
    downloads: &Path,
) -> Result<PathBuf, String> {
    let expected = sums
        .lines()
        .filter_map(|line| line.split_once(char::is_whitespace))
        .find(|(_, file)| file.trim().trim_start_matches('*') == name)
        .map(|(hash, _)| hash.to_ascii_lowercase())
        .ok_or_else(|| format!("SHA256SUMS doesn't list {name}"))?;
    let file = downloads.join(name);
    let mut response = agent
        .get(url)
        .config()
        .timeout_global(Some(Duration::from_secs(30 * 60)))
        .build()
        .call()
        .map_err(|e| format!("couldn't download {name}: {e}"))?;
    let mut reader = response
        .body_mut()
        .with_config()
        .limit(MAX_DOWNLOAD)
        .reader();
    let mut out = fs::File::create(&file).map_err(|e| format!("couldn't save {name}: {e}"))?;
    let mut hasher = Sha256::new();
    let mut buffer = vec![0u8; 1 << 16];
    loop {
        let n = reader
            .read(&mut buffer)
            .map_err(|e| format!("the download of {name} broke off: {e}"))?;
        if n == 0 {
            break;
        }
        hasher.update(&buffer[..n]);
        out.write_all(&buffer[..n])
            .map_err(|e| format!("couldn't save {name}: {e}"))?;
    }
    drop(out);
    if hex(hasher.finalize().as_slice()) != expected {
        let _ = fs::remove_file(&file);
        return Err(format!("{name} doesn't match its SHA-256 in SHA256SUMS"));
    }
    Ok(file)
}

fn hex(bytes: &[u8]) -> String {
    bytes.iter().map(|b| format!("{b:02x}")).collect()
}

/// Whether each file `list` names (`sha256sum` lines, paths relative to the package) is in `dir`
/// with that SHA-256. An empty list or an unsafe path never matches.
fn emulator_matches(list: &str, dir: &Path) -> Result<bool, String> {
    let mut any = false;
    for line in list.lines().filter(|l| !l.trim().is_empty()) {
        let Some((hash, path)) = line.split_once(char::is_whitespace) else {
            return Err(format!("{EMULATOR_SUMS} has a bad line: {line}"));
        };
        let path = Path::new(path.trim().trim_start_matches('*'));
        if !path
            .components()
            .all(|c| matches!(c, std::path::Component::Normal(_)))
        {
            return Err(format!(
                "{EMULATOR_SUMS} has an unsafe path: {}",
                path.display()
            ));
        }
        let Ok(mut file) = fs::File::open(dir.join(path)) else {
            return Ok(false);
        };
        let mut hasher = Sha256::new();
        if std::io::copy(&mut file, &mut hasher).is_err() {
            return Ok(false);
        }
        if hex(hasher.finalize().as_slice()) != hash.to_ascii_lowercase() {
            return Ok(false);
        }
        any = true;
    }
    Ok(any)
}

/// Unpacks a release zip's `podrace` folder into `dir`. `whole`: the whole package, which must
/// have the emulator (an update zip has none).
fn unpack(zip: &Path, dir: &Path, whole: bool) -> Result<(), String> {
    let file = fs::File::open(zip).map_err(|e| format!("couldn't open the download: {e}"))?;
    let mut archive =
        zip::ZipArchive::new(file).map_err(|e| format!("the download isn't a zip: {e}"))?;
    let mut emulator = false;
    for i in 0..archive.len() {
        let mut entry = archive
            .by_index(i)
            .map_err(|e| format!("the zip is damaged: {e}"))?;
        // Only paths inside the zip's folder: enclosed_name refuses `..` and absolute paths.
        let Some(path) = entry.enclosed_name() else {
            return Err(format!(
                "the zip has an unsafe path: {:?}",
                entry.name_raw()
            ));
        };
        let Ok(relative) = path.strip_prefix("podrace") else {
            continue;
        };
        if relative.as_os_str().is_empty() {
            continue;
        }
        let target = dir.join(relative);
        if entry.is_dir() {
            fs::create_dir_all(&target).map_err(|e| format!("couldn't unpack: {e}"))?;
            continue;
        }
        if let Some(parent) = target.parent() {
            fs::create_dir_all(parent).map_err(|e| format!("couldn't unpack: {e}"))?;
        }
        let mut out = fs::File::create(&target).map_err(|e| format!("couldn't unpack: {e}"))?;
        std::io::copy(&mut entry, &mut out).map_err(|e| format!("couldn't unpack: {e}"))?;
        #[cfg(unix)]
        if let Some(mode) = entry.unix_mode() {
            use std::os::unix::fs::PermissionsExt;
            let _ = fs::set_permissions(&target, fs::Permissions::from_mode(mode & 0o777));
        }
        emulator |= relative == Path::new(&format!("podrace-emu{}", std::env::consts::EXE_SUFFIX));
    }
    if (whole && !emulator)
        || !dir
            .join(format!("podrace{}", std::env::consts::EXE_SUFFIX))
            .is_file()
    {
        return Err("the zip isn't a Podrace release (no podrace, or no podrace-emu)".into());
    }
    Ok(())
}

/// Puts the staged version in. `relaunch`: start Podrace again once it's in (a zip's is in when
/// this returns; the installer's runs after Podrace closes, so call this just before closing).
pub fn apply(install: &Install, ready: &Ready, exe: &Path, relaunch: bool) -> Result<(), String> {
    match install {
        Install::Zip(dir) | Install::Msi(dir) if ready.in_place => {
            swap_in(&ready.staged, dir)?;
            let _ = fs::remove_dir_all(&ready.staged);
            if relaunch {
                std::process::Command::new(exe)
                    .current_dir(dir)
                    .spawn()
                    .map_err(|e| {
                        format!("the update is in, but Podrace couldn't start again: {e}")
                    })?;
            }
            Ok(())
        }
        Install::Msi(_) => run_installer(&ready.staged, exe, relaunch),
        Install::Zip(_) => Err("zip update wasn't staged in place".into()),
        Install::Manual(why) => Err(format!("Podrace can't update itself here: {why}")),
    }
}

/// Moves each file of `staged` into `dir`, the file it replaces aside first. Undoes it all if one
/// fails.
fn swap_in(staged: &Path, dir: &Path) -> Result<(), String> {
    let mut files = Vec::new();
    collect(staged, Path::new(""), &mut files)
        .map_err(|e| format!("couldn't read the update: {e}"))?;
    let mut moved: Vec<(PathBuf, PathBuf)> = Vec::new();
    let mut added: Vec<PathBuf> = Vec::new();
    let result = (|| -> std::io::Result<()> {
        for relative in &files {
            let target = dir.join(relative);
            if let Some(parent) = target.parent() {
                fs::create_dir_all(parent)?;
            }
            if target.exists() {
                let old = old_name(&target);
                let _ = fs::remove_file(&old);
                fs::rename(&target, &old)?;
                moved.push((target.clone(), old));
            }
            // The download may be on another drive: copy, never rename.
            fs::copy(staged.join(relative), &target)?;
            added.push(target);
        }
        Ok(())
    })();
    if let Err(e) = result {
        for path in &added {
            let _ = fs::remove_file(path);
        }
        for (target, old) in moved.iter().rev() {
            let _ = fs::rename(old, target);
        }
        return Err(format!(
            "couldn't put the update in, so Podrace is unchanged: {e}"
        ));
    }
    let mut list = fs::read_to_string(dir.join(OLD_LIST)).unwrap_or_default();
    for (_, old) in &moved {
        if fs::remove_file(old).is_err() {
            // In use (this launcher): the next start deletes it.
            if let Ok(relative) = old.strip_prefix(dir) {
                list.push_str(&relative.to_string_lossy());
                list.push('\n');
            }
        }
    }
    if !list.is_empty() {
        let _ = fs::write(dir.join(OLD_LIST), list);
    }
    Ok(())
}

fn old_name(path: &Path) -> PathBuf {
    let mut name = path.file_name().unwrap_or_default().to_os_string();
    name.push(".old");
    path.with_file_name(name)
}

fn collect(root: &Path, relative: &Path, out: &mut Vec<PathBuf>) -> std::io::Result<()> {
    for entry in fs::read_dir(root.join(relative))? {
        let entry = entry?;
        let path = relative.join(entry.file_name());
        if entry.file_type()?.is_dir() {
            collect(root, &path, out)?;
        } else {
            out.push(path);
        }
    }
    Ok(())
}

#[cfg(windows)]
fn run_installer(msi: &Path, exe: &Path, relaunch: bool) -> Result<(), String> {
    use std::os::windows::process::CommandExt;
    const CREATE_NO_WINDOW: u32 = 0x0800_0000;
    // A moment for Podrace to close, then the installer (its progress bar, no questions), then
    // Podrace again. cmd keeps the quotes since the line doesn't start with one.
    let mut line = format!(
        "/d /c ping -n 3 127.0.0.1 >nul & msiexec /i \"{}\" {} /norestart",
        msi.display(),
        if relaunch { "/passive" } else { "/quiet" }
    );
    if relaunch {
        line.push_str(&format!(" && start \"\" \"{}\"", exe.display()));
    }
    std::process::Command::new("cmd")
        .raw_arg(line)
        .creation_flags(CREATE_NO_WINDOW)
        .spawn()
        .map(|_| ())
        .map_err(|e| format!("couldn't start the installer: {e}"))
}

#[cfg(not(windows))]
fn run_installer(_: &Path, _: &Path, _: bool) -> Result<(), String> {
    Err("the installer is for Windows".into())
}

#[cfg(test)]
mod tests {
    use super::*;

    fn github_release(
        version: &str,
        prerelease: bool,
        draft: bool,
        ready: bool,
    ) -> serde_json::Value {
        let platform = platform().unwrap_or("linux-x64");
        let mut assets = vec![serde_json::json!({
            "name": "SHA256SUMS",
            "browser_download_url": format!("https://example.invalid/{version}/SHA256SUMS"),
        })];
        if ready {
            assets.push(serde_json::json!({
                "name": format!("podrace-{version}-{platform}.zip"),
                "browser_download_url": format!("https://example.invalid/{version}/zip"),
            }));
        }
        serde_json::json!({
            "tag_name": format!("podrace-v{version}"),
            "prerelease": prerelease,
            "draft": draft,
            "html_url": format!("https://example.invalid/{version}"),
            "assets": assets,
        })
    }

    #[test]
    fn beta_takes_the_newest_ready_release() {
        if platform().is_none() {
            return;
        }
        let install = Install::Zip(PathBuf::from("/nowhere"));
        let releases = [
            github_release("0.7.0", false, true, true),  // a draft
            github_release("0.6.4", true, false, false), // still waiting for this system's package
            github_release("0.6.3", true, false, true),
            github_release("0.6.2", false, false, true),
        ];
        let found = newest(&install, "0.6.1", &releases).map(|r| r.version);
        assert_eq!(found.as_deref(), Some("0.6.3"));
        assert!(newest(&install, "0.6.3", &releases).is_none());
        // A stable release newer than the beta this install runs.
        let stable = [github_release("0.6.5", false, false, true)];
        let found = newest(&install, "0.6.3", &stable).map(|r| r.version);
        assert_eq!(found.as_deref(), Some("0.6.5"));
    }

    #[test]
    fn versions() {
        assert_eq!(parse_version("0.1.6"), Some((0, 1, 6)));
        assert!(parse_version("0.1.10") > parse_version("0.1.9"));
        assert_eq!(parse_version("0.1"), None);
        assert_eq!(parse_version("0.1.6.1"), None);
        assert_eq!(parse_version("0.1.x"), None);
    }

    #[test]
    fn emulator_matching() {
        let dir = std::env::temp_dir().join(format!("podrace-emu-sums-{}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(dir.join("lib")).unwrap();
        fs::write(dir.join("podrace-emu"), "emu").unwrap();
        fs::write(dir.join("lib/libQt6Core.so.6"), "qt").unwrap();
        let sum = |text: &str| hex(Sha256::digest(text.as_bytes()).as_slice());
        let list = format!(
            "{}  podrace-emu\n{}  lib/libQt6Core.so.6\n",
            sum("emu"),
            sum("qt")
        );
        assert_eq!(emulator_matches(&list, &dir), Ok(true));
        // A changed file, a missing one, an empty list.
        fs::write(dir.join("lib/libQt6Core.so.6"), "qt 6.9").unwrap();
        assert_eq!(emulator_matches(&list, &dir), Ok(false));
        let missing = format!("{}  podrace-dolphin\n", sum("emu"));
        assert_eq!(emulator_matches(&missing, &dir), Ok(false));
        assert_eq!(emulator_matches("", &dir), Ok(false));
        assert!(emulator_matches(&format!("{}  ../podrace-emu\n", sum("emu")), &dir).is_err());
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn swap_in_replaces_and_adds() {
        let root = std::env::temp_dir().join(format!("podrace-swap-{}", std::process::id()));
        let _ = fs::remove_dir_all(&root);
        let (staged, dir) = (root.join("staged"), root.join("install"));
        fs::create_dir_all(staged.join("Sys")).unwrap();
        fs::create_dir_all(dir.join("Sys")).unwrap();
        fs::write(staged.join("podrace"), "new").unwrap();
        fs::write(staged.join("Sys/new.ini"), "added").unwrap();
        fs::write(dir.join("podrace"), "old").unwrap();
        fs::write(dir.join("keep.txt"), "kept").unwrap();
        swap_in(&staged, &dir).unwrap();
        assert_eq!(fs::read_to_string(dir.join("podrace")).unwrap(), "new");
        assert_eq!(
            fs::read_to_string(dir.join("Sys/new.ini")).unwrap(),
            "added"
        );
        assert_eq!(fs::read_to_string(dir.join("keep.txt")).unwrap(), "kept");
        // Nothing held the old file open, so it's gone already.
        assert!(!dir.join("podrace.old").exists());
        let _ = fs::remove_dir_all(&root);
    }

    #[test]
    fn silent_hotfix_detects_matching_link_compat_and_preserves_msi_marker() {
        let dir = tempfile::tempdir().unwrap();
        let staged = dir.path().join("staged");
        let install = dir.path().join("install");
        fs::create_dir_all(&staged).unwrap();
        fs::create_dir_all(&install).unwrap();

        assert!(!same_link_compat(&staged));
        fs::write(
            staged.join(LINK_COMPAT_FILE),
            format!("{}\n", podrace_proto::LINK_COMPAT),
        )
        .unwrap();
        assert!(same_link_compat(&staged));
        fs::write(
            staged.join(LINK_COMPAT_FILE),
            format!("{}\n", podrace_proto::LINK_COMPAT + 1),
        )
        .unwrap();
        assert!(!same_link_compat(&staged));

        // Fast in-place MSI swap replaces podrace and keeps installer.txt intact.
        fs::write(install.join(MSI_MARKER), "Installed by Podrace").unwrap();
        fs::write(install.join("podrace"), "old").unwrap();
        fs::write(staged.join("podrace"), "new").unwrap();
        let ready = Ready {
            version: "0.4.5".into(),
            staged: staged.clone(),
            in_place: true,
            silent: true,
        };
        apply(
            &Install::Msi(install.clone()),
            &ready,
            &install.join("podrace"),
            false,
        )
        .unwrap();
        assert_eq!(fs::read_to_string(install.join("podrace")).unwrap(), "new");
        assert!(install.join(MSI_MARKER).is_file());
    }
}
