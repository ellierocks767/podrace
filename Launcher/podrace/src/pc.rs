//! The PC version: the Japanese release of LEGO Star Wars: The Video Game, the one PC build
//! without SecuROM. The PC page checks the player's install and starts it. Rollback co-op for it
//! follows Cantina's runner (GGPO over the game's own frame loop), which this does not have yet.
//!
//! On Windows the runner starts natively. Elsewhere it starts through Wine in Podrace's own prefix,
//! `<data>/pc-wine` (or `$PODRACE_WINEPREFIX`), never a prefix the game is installed in, as
//! Cantina does for The Complete Saga. Nothing here writes into the install.

use std::ffi::OsString;
use std::fs::File;
use std::io::Read;
use std::path::{Path, PathBuf};
use std::process::{Child, Command, Stdio};

use sha2::{Digest, Sha256};

/// Resolutions offered by the launcher. None keeps the game's display mode.
pub const RESOLUTIONS: &[(u16, u16)] = &[
    (640, 480),
    (800, 600),
    (1024, 768),
    (1280, 960),
    (1600, 1200),
    (1280, 720),
    (1600, 900),
    (1920, 1080),
    (2560, 1440),
    (3840, 2160),
];

/// The game's executable.
pub const EXE_NAME: &str = "LegoStarwars.exe";

/// The Japanese 1.0 executable, the build lsw1-decomp maps (`pc_jp_retail`).
pub const JP_SHA256: &str = "e224197c7ca58891d8bc0f3da6a3d29ed9ff213f9b8ef52e3708ec0db2f0921b";

/// True where the game runs through Wine.
pub const WINE: bool = !cfg!(windows);

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Install {
    pub root: PathBuf,
    pub exe: PathBuf,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum InstallError {
    Missing(PathBuf),
    NotFound(PathBuf),
    /// Some other build of the executable, by its SHA-256.
    Unsupported(String),
    Incomplete(Vec<String>),
}

impl std::fmt::Display for InstallError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            Self::Missing(path) => write!(f, "{} isn't there anymore.", path.display()),
            Self::NotFound(path) => write!(
                f,
                "There's no {EXE_NAME} in {}. Choose the game's folder, or the file itself.",
                path.display()
            ),
            Self::Unsupported(sha256) => write!(
                f,
                "This {EXE_NAME} isn't the Japanese 1.0 release (its SHA-256 is {sha256}). \
                 Other PC releases carry SecuROM and aren't supported."
            ),
            Self::Incomplete(missing) => write!(
                f,
                "The game's folder is missing {}. Reinstall it from the disc.",
                missing.join(", ")
            ),
        }
    }
}

/// Lower-case SHA-256 of a file.
fn sha256_file(path: &Path) -> std::io::Result<String> {
    let mut file = File::open(path)?;
    let mut hasher = Sha256::new();
    let mut buf = [0u8; 64 * 1024];
    loop {
        let n = file.read(&mut buf)?;
        if n == 0 {
            break;
        }
        hasher.update(&buf[..n]);
    }
    Ok(format!("{:x}", hasher.finalize()))
}

fn named(path: &Path, name: &str) -> bool {
    path.file_name()
        .and_then(|n| n.to_str())
        .is_some_and(|n| n.eq_ignore_ascii_case(name))
}

/// `name` in `dir`, in any case: the disc's names are upper or mixed case, and Linux is strict.
fn entry(dir: &Path, name: &str) -> Option<PathBuf> {
    let direct = dir.join(name);
    if direct.exists() {
        return Some(direct);
    }
    std::fs::read_dir(dir)
        .ok()?
        .flatten()
        .map(|e| e.path())
        .find(|p| named(p, name))
}

/// The executable at `path`, or in the folder `path`.
fn locate_exe(path: &Path) -> Option<PathBuf> {
    if path.is_file() {
        return named(path, EXE_NAME).then(|| path.to_path_buf());
    }
    entry(path, EXE_NAME).filter(|p| p.is_file())
}

/// Checks `path` (the executable, or its folder) against the build `sha256`.
pub fn check_against(path: &Path, sha256: &str) -> Result<Install, InstallError> {
    if !path.exists() {
        return Err(InstallError::Missing(path.to_path_buf()));
    }
    let exe = locate_exe(path).ok_or_else(|| InstallError::NotFound(path.to_path_buf()))?;
    let found = sha256_file(&exe).map_err(|_| InstallError::NotFound(path.to_path_buf()))?;
    if !found.eq_ignore_ascii_case(sha256) {
        return Err(InstallError::Unsupported(found));
    }
    let root = exe.parent().unwrap_or(path).to_path_buf();
    let mut missing = Vec::new();
    if entry(&root, "lego_data").is_none_or(|p| !p.is_dir()) {
        missing.push("lego_data".to_string());
    }
    if entry(&root, "binkw32.dll").is_none_or(|p| !p.is_file()) {
        missing.push("binkw32.dll".to_string());
    }
    if !missing.is_empty() {
        return Err(InstallError::Incomplete(missing));
    }
    Ok(Install { root, exe })
}

/// Checks `path` against the Japanese 1.0 release.
pub fn check(path: &Path) -> Result<Install, InstallError> {
    check_against(path, JP_SHA256)
}

/// `$PODRACE_WINE`, else `wine`.
pub fn wine_program() -> OsString {
    std::env::var_os("PODRACE_WINE")
        .filter(|v| !v.is_empty())
        .unwrap_or_else(|| "wine".into())
}

/// Podrace's Wine prefix for the PC game: `$PODRACE_WINEPREFIX`, or `<data>/pc-wine`.
pub fn prefix(data: &Path) -> PathBuf {
    std::env::var_os("PODRACE_WINEPREFIX")
        .filter(|v| !v.is_empty())
        .map(PathBuf::from)
        .unwrap_or_else(|| data.join("pc-wine"))
}

fn wine_command(program: &Path, prefix: &Path) -> Command {
    let mut command = Command::new(wine_program());
    command.arg(program).env("WINEPREFIX", prefix);
    if std::env::var_os("WINEDEBUG").is_none() {
        command.env("WINEDEBUG", "-all");
    }
    if std::env::var_os("WINEDLLOVERRIDES").is_none() {
        // No menu entries or Mono/Gecko prompts in Podrace's prefix, and no USB driver, which
        // can hold the game's device enumeration for seconds.
        command.env(
            "WINEDLLOVERRIDES",
            "winemenubuilder.exe=d;mscoree,mshtml=;wineusb.sys=d",
        );
    }
    command
}

/// Why this computer can't start the game, if it can't: on Linux, no Wine, or a prefix that
/// holds the install.
pub fn blocker(prefix: &Path, install: &Install) -> Option<String> {
    if !WINE {
        return None;
    }
    if install.root.starts_with(prefix) {
        return Some(format!(
            "Podrace's Wine prefix {} holds the game. Set PODRACE_WINEPREFIX to a prefix of \
             Podrace's own.",
            prefix.display()
        ));
    }
    let wine = Command::new(wine_program())
        .arg("--version")
        .stdin(Stdio::null())
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .status();
    (!wine.is_ok_and(|s| s.success())).then(|| {
        "Wine isn't installed. On Linux Podrace starts the PC game through Wine: install it, \
         or set PODRACE_WINE to its path."
            .to_string()
    })
}

/// Makes the prefix on first use. It takes a while, so this runs off the UI thread.
fn ensure_prefix(prefix: &Path) -> Result<(), String> {
    let marker = prefix.join(".podrace-ready");
    if marker.is_file() {
        return Ok(());
    }
    std::fs::create_dir_all(prefix)
        .map_err(|e| format!("Couldn't create {}: {e}", prefix.display()))?;
    let status = wine_command(Path::new("wineboot"), prefix)
        .arg("--init")
        .stdin(Stdio::null())
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .status()
        .map_err(|e| format!("Couldn't start Wine: {e}"))?;
    if !status.success() {
        return Err(format!(
            "Wine couldn't set up {} ({status})",
            prefix.display()
        ));
    }
    std::fs::write(&marker, b"").map_err(|e| format!("Couldn't write {}: {e}", marker.display()))
}

/// Starts the game from its own folder, as its shortcut does. `log` gets Wine's output.
pub fn launch(
    install: &Install,
    prefix: &Path,
    log: &Path,
    windowed: bool,
    resolution: Option<(u16, u16)>,
    players: [crate::pc_input::Player; 2],
) -> Result<Child, String> {
    let runner = std::env::current_exe()
        .map_err(|e| format!("Couldn't locate Podrace: {e}"))?
        .with_file_name("podrace-pc.exe");
    if !runner.is_file() || !runner.with_extension("dll").is_file() {
        return Err("Missing PC runner or DLL. Reinstall Podrace with its PC components.".into());
    }
    check(&install.root).map_err(|e| e.to_string())?;
    let mut command = if WINE {
        ensure_prefix(prefix)?;
        wine_command(&runner, prefix)
    } else {
        Command::new(&runner)
    };
    if windowed {
        command.env("PODRACE_WINDOWED", "1");
    } else {
        command.env_remove("PODRACE_WINDOWED");
    }
    command.env_remove("PODRACE_PC_RESOLUTION");
    command.env(
        "PODRACE_PC_INPUT",
        players.map(crate::pc_input::Player::encode).concat(),
    );
    if let Some((w, h)) = resolution.filter(|size| RESOLUTIONS.contains(size)) {
        command.env("PODRACE_PC_RESOLUTION", format!("{w}x{h}"));
    }
    let out = File::create(log).map_err(|e| format!("Couldn't write {}: {e}", log.display()))?;
    let err = out
        .try_clone()
        .map_err(|e| format!("Couldn't write {}: {e}", log.display()))?;
    command
        .current_dir(&install.root)
        .stdin(Stdio::null())
        .stdout(out)
        .stderr(err)
        .spawn()
        .map_err(|e| format!("Couldn't start {EXE_NAME}: {e}"))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn fixture(exe: &[u8], data: bool) -> (tempfile::TempDir, String) {
        let dir = tempfile::tempdir().unwrap();
        std::fs::write(dir.path().join("LEGOSTARWARS.EXE"), exe).unwrap();
        if data {
            std::fs::create_dir(dir.path().join("LEGO_DATA")).unwrap();
            std::fs::write(dir.path().join("binkw32.dll"), b"").unwrap();
        }
        let sha = format!("{:x}", Sha256::digest(exe));
        (dir, sha)
    }

    #[test]
    fn finds_the_exe_in_any_case_from_the_folder_or_the_file() {
        let (dir, sha) = fixture(b"jp", true);
        let install = check_against(dir.path(), &sha).unwrap();
        assert_eq!(install.root, dir.path());
        assert!(named(&install.exe, EXE_NAME));
        assert_eq!(check_against(&install.exe, &sha).unwrap(), install);
    }

    #[test]
    fn another_build_is_unsupported() {
        let (dir, _) = fixture(b"securom", true);
        assert!(matches!(
            check_against(dir.path(), JP_SHA256),
            Err(InstallError::Unsupported(_))
        ));
    }

    #[test]
    fn missing_data_is_named() {
        let (dir, sha) = fixture(b"jp", false);
        assert_eq!(
            check_against(dir.path(), &sha),
            Err(InstallError::Incomplete(vec![
                "lego_data".into(),
                "binkw32.dll".into()
            ]))
        );
    }

    #[test]
    fn a_folder_without_the_game_is_not_found() {
        let dir = tempfile::tempdir().unwrap();
        assert!(matches!(
            check_against(dir.path(), JP_SHA256),
            Err(InstallError::NotFound(_))
        ));
    }
}
