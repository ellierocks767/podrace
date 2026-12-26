//! The PC version: the Japanese release of LEGO Star Wars: The Video Game, the one PC build
//! without SecuROM. The PC page checks the player's install, plays it solo, or runs it linked in
//! a Podrace room over the `lk` stdin/stdout protocol (docs/pc-release-plan.md).
//!
//! On Windows the runner starts natively. Elsewhere it starts through Wine in Podrace's own prefix,
//! `<data>/pc-wine` (or `$PODRACE_WINEPREFIX`), never a prefix the game is installed in, as
//! Cantina does for The Complete Saga. Nothing here writes into the install.

use std::ffi::OsString;
use std::fs::File;
use std::io::{BufRead, BufReader, Read, Write};
use std::path::{Path, PathBuf};
use std::process::{Child, ChildStdin, Command, ExitStatus, Stdio};
use std::sync::mpsc::{self, Receiver, Sender};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

use sha2::{Digest, Sha256};

use crate::mods::Mod;
use crate::{game, mod_files, Event};

/// Cap per-run PC logs on disk so repeated Wine/Xlib/trace errors cannot fill the drive.
const MAX_LOG_BYTES: usize = 4 * 1024 * 1024;
/// Cap any single piped line so a huge line without a newline cannot exhaust memory.
const MAX_LINE_BYTES: usize = 64 * 1024;
/// How long to wait after the child exits for stderr/stdout readers to finish flushing.
const DRAIN_GRACE: Duration = Duration::from_millis(500);

/// The PC game's logs in the data folder: solo, linked and replay runs.
pub const LOG_FILES: [&str; 3] = ["pc-game.log", "pc-run.log", "pc-replay.log"];
/// How many earlier runs each keeps. Above five, because a quick restart also starts a new log.
const KEPT_LOGS: usize = 10;

/// The number in an earlier run's file name (`pc-game.12.log`, or its `.dmp`) for `stem`.
fn log_number(name: &str, stem: &str) -> Option<u32> {
    let rest = name.strip_prefix(stem)?.strip_prefix('.')?;
    let number = rest.strip_suffix(".log").or_else(|| rest.strip_suffix(".dmp"))?;
    number.bytes().all(|b| b.is_ascii_digit()).then(|| number.parse().ok())?
}

/// Every file of these logs in `data`: this run's, earlier runs' and the game's minidumps.
pub fn log_files(data: &Path) -> Vec<PathBuf> {
    let mut files: Vec<PathBuf> = std::fs::read_dir(data)
        .into_iter()
        .flatten()
        .filter_map(Result::ok)
        .map(|entry| entry.path())
        .filter(|path| {
            let name = path.file_name().and_then(|n| n.to_str()).unwrap_or_default();
            if WINE && name == "pc-wineboot.log" {
                return path.is_file();
            }
            LOG_FILES.iter().any(|log| {
                let stem = log.trim_end_matches(".log");
                name == *log || name == format!("{stem}.dmp") || log_number(name, stem).is_some()
            }) && path.is_file()
        })
        .collect();
    files.sort();
    files
}

/// Moves the last run's log and minidump aside as `pc-game.N.log`, with N going up, and deletes the
/// oldest. Returns where this run logs: `log`, or a numbered file if something holds `log` open.
fn rotate_log(log: &Path) -> PathBuf {
    let (Some(data), Some(stem)) = (log.parent(), log.file_stem().and_then(|s| s.to_str())) else {
        return log.to_path_buf();
    };
    let mut old: Vec<(u32, PathBuf)> = std::fs::read_dir(data)
        .into_iter()
        .flatten()
        .filter_map(Result::ok)
        .filter_map(|e| Some((log_number(e.file_name().to_str()?, stem)?, e.path())))
        .collect();
    let next = old.iter().map(|(n, _)| *n).max().unwrap_or(0).saturating_add(1);
    let mut this_run = log.to_path_buf();
    let mut newest = next;
    for ext in ["log", "dmp"] {
        let from = log.with_extension(ext);
        if !from.is_file() {
            continue;
        }
        let to = data.join(format!("{stem}.{next}.{ext}"));
        // An editor can hold a file so it can't be renamed, but can still be copied.
        if std::fs::rename(&from, &to).is_err() {
            let copied = std::fs::copy(&from, &to).is_ok();
            let writable = std::fs::OpenOptions::new().write(true).open(&from).is_ok();
            if ext == "log" && !(copied && writable) {
                newest = next.saturating_add(1);
                this_run = data.join(format!("{stem}.{newest}.log"));
            }
        }
        old.push((next, to));
    }
    let mut numbers: Vec<u32> = old.iter().map(|(n, _)| *n).collect();
    numbers.sort_unstable();
    numbers.dedup();
    let drop = numbers.len().saturating_sub(KEPT_LOGS);
    for (n, path) in &old {
        // One that's still open goes next time.
        if numbers[..drop].contains(n) && *n != newest {
            let _ = std::fs::remove_file(path);
        }
    }
    this_run
}

/// The sizes the game itself has, offered by the launcher. None keeps the one saved in its options.
pub const RESOLUTIONS: &[(u16, u16)] = &[
    (640, 480),
    (800, 600),
    (1024, 768),
    (1280, 1024),
    (1600, 1200),
];

/// The nearest offered size to one an older launcher saved.
pub fn nearest_resolution((_, height): (u16, u16)) -> (u16, u16) {
    *RESOLUTIONS.iter().min_by_key(|(_, h)| h.abs_diff(height)).unwrap()
}

/// How the game shows itself.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Display {
    pub windowed: bool,
    pub resolution: Option<(u16, u16)>,
    /// The refresh rate in fullscreen on Windows. None lets the game pick one that suits 60 fps.
    pub refresh: Option<u16>,
    /// Never tear in fullscreen. Off, a frame goes to the screen as soon as it's drawn.
    pub vsync: bool,
}

/// The game's executable.
pub const EXE_NAME: &str = "LegoStarwars.exe";

/// The Japanese 1.0 executable, the build lsw1-decomp maps (`pc_jp_retail`).
pub const JP_SHA256: &str = "e224197c7ca58891d8bc0f3da6a3d29ed9ff213f9b8ef52e3708ec0db2f0921b";

/// The exit code of the game's fast reset (Ctrl+Shift+R in hooks.c) when solo.
pub const RESET_CODE: i32 = 4;

/// Wine's runner maps Windows exceptions to this code (see runner.c).
pub const CRASH_CODE: i32 = 125;
pub const START_FAILED: i32 = 126;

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
pub fn sha256_file(path: &Path) -> std::io::Result<String> {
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
pub(crate) fn entry(dir: &Path, name: &str) -> Option<PathBuf> {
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
        // Keep Wine's err: channel (missing DLLs, X11/D3D failures, crashes) while silencing
        // noisy fixme/warn/trace output.
        command.env("WINEDEBUG", "-all,err+all");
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

struct BoundedLog {
    file: File,
    written: usize,
    limit: usize,
    truncated: bool,
    /// Written after that.
    reported: usize,
    previous: Option<String>,
    repeats: u64,
}

/// The runner's lines on how a run ended or hung (Launcher/pc/watch.c).
const REPORTS: [&str; 4] = [
    "Podrace PC: crash: ",
    "Podrace PC: freeze: ",
    "Podrace PC: last exception",
    "Podrace PC: game exited ",
];

impl BoundedLog {
    fn create(path: &Path) -> std::io::Result<Self> {
        if let Some(parent) = path.parent() {
            let _ = std::fs::create_dir_all(parent);
        }
        Ok(Self::with_limit(File::create(path)?, MAX_LOG_BYTES))
    }

    fn with_limit(file: File, limit: usize) -> Self {
        Self {
            file,
            written: 0,
            limit,
            truncated: false,
            reported: 0,
            previous: None,
            repeats: 0,
        }
    }

    fn write_line(&mut self, line: &str) {
        if WINE {
            if self.previous.as_deref() == Some(line) {
                self.repeats += 1;
                return;
            }
            self.flush_repeats();
            self.previous = Some(line.to_owned());
        }
        self.write_body(line);
    }

    fn flush_repeats(&mut self) {
        let count = std::mem::take(&mut self.repeats);
        if count != 0 {
            let plural = if count == 1 { "" } else { "s" };
            self.write_body(&format!("[Podrace] repeated {count} more time{plural}"));
        }
    }

    fn write_body(&mut self, line: &str) {
        let needed = line.len().saturating_add(1);
        if !self.truncated && self.written.saturating_add(needed) > self.limit {
            self.truncated = true;
            let _ = writeln!(
                self.file,
                "[Podrace] log limit reached ({} bytes); further output suppressed",
                self.limit
            );
            if !WINE {
                return;
            }
        }
        if self.truncated {
            // How the run went wrong still goes in, up to another tenth.
            let report = REPORTS.iter().any(|start| line.starts_with(start))
                || (WINE && line.starts_with("Podrace PC: summary "));
            if report && self.reported < self.limit / 10 {
                self.reported += line.len() + 1;
                let _ = writeln!(self.file, "{line}");
            }
            return;
        }
        if writeln!(self.file, "{line}").is_ok() {
            self.written += needed;
        }
    }

    /// Always writes a short closing line (such as the exit code) even if the log hit its cap.
    fn write_footer(&mut self, line: &str) {
        self.flush_repeats();
        let _ = writeln!(self.file, "{line}");
        let _ = self.file.flush();
    }
}

/// Reads one line up to `MAX_LINE_BYTES` (discarding any overflow until `\n`) and decodes UTF-8
/// lossily so non-UTF-8 bytes from Wine, Xlib or Windows never terminate pipe reading.
fn read_lossy_line(reader: &mut impl BufRead, buf: &mut Vec<u8>) -> std::io::Result<Option<String>> {
    buf.clear();
    let mut saw_any = false;
    loop {
        let available = match reader.fill_buf() {
            Ok([]) => {
                if !saw_any {
                    return Ok(None);
                }
                break;
            }
            Ok(bytes) => bytes,
            Err(err) if err.kind() == std::io::ErrorKind::Interrupted => continue,
            Err(err) => return Err(err),
        };
        saw_any = true;
        let (consume, done) = match available.iter().position(|&b| b == b'\n') {
            Some(pos) => (pos + 1, true),
            None => (available.len(), false),
        };
        let keep = available[..consume].len().min(MAX_LINE_BYTES.saturating_sub(buf.len()));
        buf.extend_from_slice(&available[..keep]);
        reader.consume(consume);
        if done {
            break;
        }
    }
    if buf.last() == Some(&b'\n') {
        buf.pop();
    }
    if buf.last() == Some(&b'\r') {
        buf.pop();
    }
    Ok(Some(String::from_utf8_lossy(buf).into_owned()))
}

fn format_exit(status: &ExitStatus) -> String {
    if let Some(code) = status.code() {
        if code < 0 {
            format!("[Podrace] process exited with code {code} (0x{:08x})", code as u32)
        } else {
            format!("[Podrace] process exited with code {code}")
        }
    } else {
        #[cfg(unix)]
        {
            use std::os::unix::process::ExitStatusExt;
            if let Some(sig) = status.signal() {
                return format!("[Podrace] process terminated by signal {sig}");
            }
        }
        "[Podrace] process exited without an exit code".to_string()
    }
}

// Wine services can hold stderr open past the runner's exit. Retire the
// file after the grace period so a late line can't overwrite the next run.
fn finish_log(log: &Mutex<Option<BoundedLog>>, status: Option<&ExitStatus>) {
    if let (Some(mut file), Some(status)) = (log.lock().unwrap().take(), status) {
        file.write_footer(&format_exit(status));
    }
}

/// Why the game ended, if this line of its output says so.
fn ended_because(line: &str) -> Option<String> {
    let status: serde_json::Value = serde_json::from_str(line.strip_prefix("lk ")?).ok()?;
    if status.get("status")? != "ended" {
        return None;
    }
    Some(status.get("detail")?.as_str()?.to_string())
}

fn drain_pipe(
    reader: impl Read + Send + 'static,
    log_file: Arc<Mutex<Option<BoundedLog>>>,
) -> Receiver<()> {
    drain_lines(reader, log_file, |_| {})
}

fn drain_lines(
    reader: impl Read + Send + 'static,
    log_file: Arc<Mutex<Option<BoundedLog>>>,
    on_line: impl Fn(&str) + Send + 'static,
) -> Receiver<()> {
    let (done_tx, done_rx) = mpsc::channel();
    std::thread::spawn(move || {
        let mut reader = BufReader::new(reader);
        let mut buf = Vec::new();
        while let Ok(Some(line)) = read_lossy_line(&mut reader, &mut buf) {
            // Never log signalling payloads if any ever appear on a stream.
            if line.starts_with("lk ")
                && serde_json::from_str::<serde_json::Value>(&line[3..])
                    .map_or(true, |v| v.get("signal").is_some())
            {
                continue;
            }
            on_line(&line);
            if let Some(file) = log_file.lock().unwrap().as_mut() {
                file.write_line(&line);
            }
        }
        let _ = done_tx.send(());
    });
    done_rx
}

/// A solo PC game process whose stdout/stderr and exit status go to a bounded per-run log.
pub struct SoloGame {
    child: Arc<Mutex<Child>>,
    pub log: PathBuf,
    /// The replay file it's writing, for the launcher to finish once it closes.
    pub replay: Option<PathBuf>,
    log_file: Arc<Mutex<Option<BoundedLog>>>,
    pipes_done: Vec<Receiver<()>>,
    logged_exit: bool,
    ended: Arc<Mutex<Option<String>>>,
}

impl SoloGame {
    /// What the game gave as its reason to end, such as a mod that doesn't fit.
    pub fn ended(&self) -> Option<String> {
        self.ended.lock().unwrap().clone()
    }

    /// Finish the replay even when the user has left the PC page.
    pub fn notify_on_exit(&self, events: Sender<Event>, wake: Arc<dyn Fn() + Send + Sync>) {
        let child = self.child.clone();
        std::thread::spawn(move || {
            wait_for_runner(&child);
            let _ = events.send(Event::PcSoloExited);
            wake();
        });
    }

    pub fn try_wait(&mut self) -> std::io::Result<Option<ExitStatus>> {
        let status = self.child.lock().unwrap().try_wait()?;
        if let Some(status) = status {
            if !self.logged_exit {
                drain_until_exit(&self.pipes_done);
                finish_log(&self.log_file, Some(&status));
                self.logged_exit = true;
            }
        }
        Ok(status)
    }
}

/// Co-op link settings passed to `podrace-pc.exe` on room Start (docs/pc-release-plan.md).
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct LinkPlan {
    pub seat: u8,
    pub run: String,
    pub me: String,
    pub peer: String,
    pub delay: u8,
    /// What a mod can call the players, Player 1 first (game::seat_names).
    pub names: [String; 2],
    /// The mods to turn on.
    pub mods: Vec<Mod>,
    /// Settings::pc_show_ping: this player's own choice.
    pub show_ping: bool,
    /// The `.podrace-pc` file to record this run in, when saving that kind of run is on.
    pub record: Option<PathBuf>,
}

/// Settings for playing back a saved PC replay.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct ReplayPlan {
    pub path: PathBuf,
    /// As in LinkPlan, from when it was recorded.
    pub names: [String; 2],
    /// The mods to turn on.
    pub mods: Vec<Mod>,
    /// Let the game load the states saved in the file. They write to its memory, so only for a file
    /// the player trusts.
    pub states: bool,
    /// Optional starting frame (`PODRACE_PC_REPLAY_FROM`, 0 = start from frame 1).
    pub from_frame: u32,
}

/// Both use the same command pipe, bounded log and exit handling.
pub type ReplayGame = LinkedGame;

/// A linked PC game process: relays `lk` signalling and status lines on stdin/stdout as
/// `game::Game` does for the emulator.
pub struct LinkedGame {
    child: Arc<Mutex<Child>>,
    stdin: Mutex<Option<ChildStdin>>,
    exited: Receiver<()>,
    pub log: PathBuf,
}

impl LinkedGame {
    /// Hands the PC runner a signal from the other player's game.
    pub fn signal(&self, data: &serde_json::Value) {
        let line = format!("lk {}\n", serde_json::json!({ "signal": data }));
        if let Some(stdin) = self.stdin.lock().unwrap().as_mut() {
            let _ = stdin.write_all(line.as_bytes());
            let _ = stdin.flush();
        }
    }

    /// Leave the child available to the exit reporter throughout Stop.
    pub fn stop(&self, reason: &str) {
        self.stop_with_sleep(reason, std::thread::sleep);
    }

    fn stop_with_sleep(&self, reason: &str, sleep: impl Fn(Duration) + Send + 'static) {
        let line = format!("lk {}\n", serde_json::json!({ "stop": reason }));
        let mut input = self.stdin.lock().unwrap();
        if let Some(stdin) = input.as_mut() {
            let _ = stdin.write_all(line.as_bytes());
            let _ = stdin.flush();
        }
        if WINE {
            input.take(); // EOF backs up Stop even if the command wasn't delivered.
        }
        let child = self.child.clone();
        std::thread::spawn(move || wait_for_stop(&child, sleep));
    }

    /// At launcher shutdown the background threads are about to go away.
    pub fn wait_for_exit(&self) -> bool {
        self.exited.recv_timeout(Duration::from_secs(6)).is_ok()
    }
}

fn wait_for_runner(child: &Mutex<Child>) -> Option<ExitStatus> {
    loop {
        match child.lock().unwrap().try_wait() {
            Ok(None) => {}
            Ok(Some(status)) => return Some(status),
            Err(_) => return None,
        }
        std::thread::sleep(Duration::from_millis(100));
    }
}

fn wait_for_stop(child: &Mutex<Child>, sleep: impl Fn(Duration)) {
    for _ in 0..50 {
        if !matches!(child.lock().unwrap().try_wait(), Ok(None)) {
            return;
        }
        sleep(Duration::from_millis(100));
    }
    let mut child = child.lock().unwrap();
    let _ = child.kill();
    let _ = child.wait();
}

const LINK_VARS: [&str; 12] = [
    "PODRACE_PC_LINK",
    "PODRACE_PC_SEAT",
    "PODRACE_PC_RUN",
    "PODRACE_PC_ME",
    "PODRACE_PC_PEER",
    "PODRACE_PC_DELAY",
    "PODRACE_PC_NAME_P1",
    "PODRACE_PC_NAME_P2",
    "PODRACE_PC_SHOW_PING",
    "PODRACE_PC_RECORD",
    "PODRACE_PC_REPLAY",
    "PODRACE_PC_REPLAY_STATES",
];

/// Switches that only `Launcher/pc/pair.py` uses, for scripted runs and faults made on purpose. One
/// left set on a player's PC must not reach their game.
fn test_only(var: &str) -> bool {
    var.starts_with("PODRACE_PC_TEST_")
        || matches!(
            var,
            "PODRACE_PC_SCRIPT"
                | "PODRACE_PC_TOUR"
                | "PODRACE_PC_ROOMS"
                | "PODRACE_PC_ROOM_FRAMES"
                | "PODRACE_PC_SYNCTEST"
        )
}

fn env_path(path: &Path, wine: bool) -> OsString {
    let abs = std::path::absolute(path).unwrap_or_else(|_| path.to_path_buf());
    if wine {
        if let Some(text) = abs.to_str() {
            if text.starts_with('/') {
                return OsString::from(format!("Z:{}", text.replace('/', "\\")));
            }
        }
    }
    abs.into_os_string()
}

/// The PC runner executable: `$PODRACE_PC_RUNNER`, or `podrace-pc.exe` beside the launcher.
pub fn find_runner() -> Result<PathBuf, String> {
    if let Some(path) = std::env::var_os("PODRACE_PC_RUNNER").filter(|v| !v.is_empty()) {
        let path = PathBuf::from(path);
        if path.is_file() {
            return Ok(path);
        }
        return Err(format!("PC runner {} doesn't exist.", path.display()));
    }
    let runner = std::env::current_exe()
        .map_err(|e| format!("Couldn't locate Podrace: {e}"))?
        .with_file_name("podrace-pc.exe");
    if !runner.is_file() || !runner.with_extension("dll").is_file() {
        return Err("Missing PC runner or DLL. Reinstall Podrace with its PC components.".into());
    }
    Ok(runner)
}

fn needs_wine(runner: &Path) -> bool {
    WINE && runner
        .extension()
        .and_then(|e| e.to_str())
        .is_some_and(|e| e.eq_ignore_ascii_case("exe"))
}

/// Why this computer can't start the game, if it can't: on Linux, no Wine, or a prefix that
/// holds the install.
pub fn blocker(prefix: &Path, install: &Install) -> Option<String> {
    if !WINE {
        return None;
    }
    if let Ok(runner) = find_runner() {
        if !needs_wine(&runner) {
            return None;
        }
    }
    crate::pc_linux::blocker(prefix, install)
}

/// Even a failed exec should leave a useful log for this attempt.
fn launch_error(log: &Path, why: String) -> String {
    if !WINE {
        return why;
    }
    match BoundedLog::create(log) {
        Ok(mut file) => {
            file.write_footer(&format!("[Podrace] {why}"));
            format!("{why} Log: {}", log.display())
        }
        Err(e) => format!("{why} Couldn't write the log at {}: {e}", log.display()),
    }
}

pub fn launch_blocker(prefix: &Path, install: &Install, log: &Path) -> Option<String> {
    blocker(prefix, install)
        .or_else(|| WINE.then(find_runner).and_then(Result::err))
        .map(|why| launch_error(&rotate_log(log), why))
}

/// Makes the prefix on first use. It takes a while, so this runs off the UI thread.
fn ensure_prefix(prefix: &Path, log: &Path) -> Result<(), String> {
    // The controls page and the game can both be the first to need it.
    static SETUP: Mutex<()> = Mutex::new(());
    let _setup = SETUP.lock().unwrap_or_else(|e| e.into_inner());
    if prefix_ready(prefix) {
        return Ok(());
    }
    std::fs::create_dir_all(prefix).map_err(|e| {
        launch_error(log, format!("Couldn't create the Wine folder {}: {e}", prefix.display()))
    })?;
    let mut command = wine_command(Path::new("wineboot"), prefix);
    command.arg("--init");
    init_wine(command, log, WINEBOOT_LIMIT).inspect_err(|_| {
        // A prefix the player named may be running something else.
        if std::env::var_os("PODRACE_WINEPREFIX").is_none_or(|v| v.is_empty()) {
            stop_wine(prefix);
        }
    })?;
    std::fs::write(prefix.join(".podrace-ready"), b"").map_err(|e| {
        launch_error(log, format!("Couldn't finish setting up Wine in {}: {e}", prefix.display()))
    })
}

/// A first setup takes seconds, or a minute or two on a slow disk. Past this it's stuck.
const WINEBOOT_LIMIT: Duration = Duration::from_secs(5 * 60);

/// Ends whatever a failed setup left running in Podrace's prefix, so the next try starts fresh.
fn stop_wine(prefix: &Path) {
    let beside = Path::new(&wine_program()).with_file_name("wineserver");
    let server = if beside.is_file() { beside } else { "wineserver".into() };
    let _ = Command::new(server)
        .arg("-k")
        .env("WINEPREFIX", prefix)
        .stdin(Stdio::null())
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .status();
}

fn init_wine(mut command: Command, log: &Path, limit: Duration) -> Result<(), String> {
    let mut file = BoundedLog::create(log)
        .map_err(|e| format!("Couldn't write {}: {e}", log.display()))?;
    file.write_line("[Podrace] wineboot --init");
    let file = Arc::new(Mutex::new(Some(file)));
    let mut boot = command
        .stdin(Stdio::null())
        .stdout(Stdio::piped())
        .stderr(Stdio::piped())
        .spawn()
        .map_err(|e| launch_error(log, format!("Couldn't start Wine: {e}")))?;
    // output() would wait for inherited pipe handles in Wine services
    // and buffer an unlimited amount of diagnostics in the meantime.
    let stdout = drain_pipe(boot.stdout.take().unwrap(), file.clone());
    let stderr = drain_pipe(boot.stderr.take().unwrap(), file.clone());
    let deadline = Instant::now() + limit;
    let status = loop {
        match boot.try_wait() {
            Ok(Some(status)) => break status,
            Ok(None) if Instant::now() < deadline => std::thread::sleep(Duration::from_millis(50)),
            Ok(None) => {
                let _ = boot.kill();
                let _ = boot.wait();
                finish_log(&file, None);
                return Err(format!(
                    "Wine took too long to set up the PC game, so Podrace stopped it. Try again. Log: {}",
                    log.display()
                ));
            }
            Err(e) => return Err(launch_error(log, format!("Couldn't wait for Wine: {e}"))),
        }
    };
    drain_until_exit(&[stdout, stderr]);
    finish_log(&file, Some(&status));
    if !status.success() {
        return Err(format!("Wine couldn't set up the PC game. Log: {}", log.display()));
    }
    Ok(())
}

fn drain_until_exit(pipes: &[Receiver<()>]) {
    let deadline = Instant::now() + DRAIN_GRACE;
    for done in pipes {
        let _ = done.recv_timeout(deadline.saturating_duration_since(Instant::now()));
    }
}

#[allow(clippy::too_many_arguments)]
fn configure_env(
    command: &mut Command,
    wine: bool,
    display: Display,
    players: Option<[crate::pc_input::Player; 2]>,
    mods: &[Mod],
    // What mod_files::stage made for those that the player added.
    mod_files: Option<&Path>,
    link: Option<&LinkPlan>,
    replay: Option<&ReplayPlan>,
) {
    if display.windowed || replay.is_some() {
        command.env("PODRACE_WINDOWED", "1");
    } else {
        command.env_remove("PODRACE_WINDOWED");
    }
    command.env_remove("PODRACE_PC_RESOLUTION");
    if let Some(players) = players {
        command.env(
            "PODRACE_PC_INPUT",
            players.map(crate::pc_input::Player::encode).concat(),
        );
    } else {
        command.env_remove("PODRACE_PC_INPUT");
    }
    if !WINE {
        // Left alone otherwise, so either variable still works from a command prompt.
        if let Some(hz) = display.refresh {
            command.env("PODRACE_PC_REFRESH", hz.to_string());
        }
        if !display.vsync {
            command.env("PODRACE_PC_VSYNC", "0");
        }
    } else {
        command.env("PODRACE_PC_VSYNC", if display.vsync { "1" } else { "0" });
    }
    if let Some((w, h)) = display.resolution.filter(|size| RESOLUTIONS.contains(size)) {
        command.env("PODRACE_PC_RESOLUTION", format!("{w}x{h}"));
    }
    if mods.is_empty() {
        command.env_remove("PODRACE_PC_MODS");
    } else {
        let name = |m: &Mod| if m.added() { mod_files::staged_name(m) } else { m.id.clone() };
        command.env("PODRACE_PC_MODS", mods.iter().map(name).collect::<Vec<_>>().join(","));
    }
    match mod_files {
        Some(folder) => command.env("PODRACE_PC_MOD_FILES", env_path(folder, wine)),
        None => command.env_remove("PODRACE_PC_MOD_FILES"),
    };
    for var in LINK_VARS {
        command.env_remove(var);
    }
    for (var, _) in std::env::vars_os() {
        if var.to_str().is_some_and(test_only) {
            command.env_remove(var);
        }
    }
    if let Some(names) = link.map(|p| &p.names).or(replay.map(|p| &p.names)) {
        command
            .env("PODRACE_PC_NAME_P1", &names[0])
            .env("PODRACE_PC_NAME_P2", &names[1]);
    }
    if let Some(plan) = link {
        command
            .env("PODRACE_PC_LINK", "1")
            .env("PODRACE_PC_SEAT", plan.seat.to_string())
            .env("PODRACE_PC_RUN", &plan.run)
            .env("PODRACE_PC_ME", &plan.me)
            .env("PODRACE_PC_PEER", &plan.peer)
            .env("PODRACE_PC_DELAY", plan.delay.to_string());
        if plan.show_ping {
            command.env("PODRACE_PC_SHOW_PING", "1");
        }
        if let Some(record) = &plan.record {
            command.env("PODRACE_PC_RECORD", env_path(record, wine));
        }
    } else if let Some(plan) = replay {
        command.env("PODRACE_PC_REPLAY", env_path(&plan.path, wine));
        if plan.states {
            command.env("PODRACE_PC_REPLAY_STATES", "1");
        }
        if plan.from_frame > 0 {
            command.env("PODRACE_PC_REPLAY_FROM", plan.from_frame.to_string());
        } else {
            command.env_remove("PODRACE_PC_REPLAY_FROM");
        }
    }
}

/// Whether the runner can start at once: on Linux, Wine's first setup is done.
pub fn prefix_ready(prefix: &Path) -> bool {
    !WINE || prefix.join(".podrace-ready").is_file()
}

/// The runner, reporting the controllers the game can read (crate::pc_pads).
pub fn pads_command(prefix: &Path, log: &Path) -> Result<Command, String> {
    let runner = find_runner()?;
    let mut command = if needs_wine(&runner) {
        // Looking for pads must not overwrite a previous game log.
        ensure_prefix(prefix, &log.with_file_name("pc-wineboot.log"))?;
        wine_command(&runner, prefix)
    } else {
        Command::new(&runner)
    };
    command.arg("--pads");
    Ok(command)
}

#[allow(clippy::too_many_arguments)]
fn prepare_command(
    install: &Install,
    dir: &Path,
    prefix: &Path,
    log: &Path,
    display: Display,
    players: Option<[crate::pc_input::Player; 2]>,
    mods: &[Mod],
    link: Option<&LinkPlan>,
    replay: Option<&ReplayPlan>,
) -> Result<Command, String> {
    let runner = find_runner().map_err(|why| launch_error(log, why))?;
    check(&install.root).map_err(|e| launch_error(log, e.to_string()))?;
    let wine = needs_wine(&runner);
    let mut command = if wine {
        ensure_prefix(prefix, log)?;
        wine_command(&runner, prefix)
    } else {
        Command::new(&runner)
    };
    let added: Vec<&Mod> = mods.iter().filter(|m| m.added()).collect();
    let mod_files = mod_files::stage(&added).map_err(|why| launch_error(log, why))?;
    configure_env(
        &mut command,
        wine,
        display,
        players,
        mods,
        mod_files.as_deref(),
        link,
        replay,
    );
    if wine && replay.is_some() {
        command.env("PODRACE_PC_LOCAL_PIPE", "1");
    } else {
        command.env_remove("PODRACE_PC_LOCAL_PIPE");
    }
    // The runner writes the end of the run here itself if Podrace has closed by then. On Windows it
    // also puts a small minidump beside it when the game crashes or freezes.
    command.env("PODRACE_PC_LOG", env_path(log, wine));
    command.current_dir(dir);
    Ok(command)
}

/// Starts the game solo from its own folder, as its shortcut does. `log` gets bounded output and
/// the process exit status. `record` is a replay file already holding its META and SAVES.
#[allow(clippy::too_many_arguments)]
pub fn launch(
    install: &Install,
    prefix: &Path,
    log: &Path,
    display: Display,
    players: [crate::pc_input::Player; 2],
    mods: &[Mod],
    record: Option<PathBuf>,
) -> Result<SoloGame, String> {
    let log = &rotate_log(log);
    let mut command = prepare_command(
        install,
        &install.root,
        prefix,
        log,
        display,
        Some(players),
        mods,
        None,
        None,
    )?;
    if let Some(record) = &record {
        let wine = needs_wine(&find_runner().map_err(|why| launch_error(log, why))?);
        command.env("PODRACE_PC_RECORD", env_path(record, wine));
    }
    let mut game = spawn_solo(command, log)?;
    game.replay = record;
    Ok(game)
}

fn spawn_runner(command: &mut Command, log: &Path) -> Result<Child, String> {
    command.spawn().map_err(|e| {
        if !WINE {
            return format!("Couldn't start {EXE_NAME}: {e}");
        }
        let program = command.get_program().to_string_lossy();
        launch_error(log, format!("Couldn't start the PC runner with {program}: {e}"))
    })
}

fn spawn_solo(mut command: Command, log: &Path) -> Result<SoloGame, String> {
    let log_file = BoundedLog::create(log)
        .map_err(|e| format!("Couldn't write {}: {e}", log.display()))?;
    let log_file = Arc::new(Mutex::new(Some(log_file)));
    #[cfg(windows)]
    {
        use std::os::windows::process::CommandExt;
        const CREATE_NO_WINDOW: u32 = 0x0800_0000;
        command.creation_flags(CREATE_NO_WINDOW);
    }
    command
        .stdin(Stdio::null())
        .stdout(Stdio::piped())
        .stderr(Stdio::piped());
    let mut child = spawn_runner(&mut command, log)?;
    let mut pipes_done = Vec::new();
    let ended = Arc::new(Mutex::new(None));
    if let Some(stdout) = child.stdout.take() {
        pipes_done.push(drain_lines(stdout, log_file.clone(), {
            let ended = ended.clone();
            move |line| {
                if let Some(why) = ended_because(line) {
                    *ended.lock().unwrap() = Some(why);
                }
            }
        }));
    }
    if let Some(stderr) = child.stderr.take() {
        pipes_done.push(drain_pipe(stderr, log_file.clone()));
    }
    Ok(SoloGame {
        child: Arc::new(Mutex::new(child)),
        log: log.to_path_buf(),
        replay: None,
        log_file,
        pipes_done,
        logged_exit: false,
        ended,
    })
}

/// Starts the game in link mode for a room run from `run_dir` with `saves`, the host's
/// (crate::pc_saves), piping stdin/stdout to relay `lk` lines.
#[allow(clippy::too_many_arguments)]
pub fn launch_link(
    install: &Install,
    run_dir: &Path,
    saves: &crate::pc_saves::Saves,
    prefix: &Path,
    log: &Path,
    display: Display,
    players: [crate::pc_input::Player; 2],
    plan: &LinkPlan,
    generation: u64,
    events: Sender<Event>,
    wake: Arc<dyn Fn() + Send + Sync>,
) -> Result<LinkedGame, String> {
    crate::pc_saves::prepare(run_dir, install, saves)?;
    let log = &rotate_log(log);
    let command = prepare_command(
        install,
        run_dir,
        prefix,
        log,
        display,
        Some(players),
        &plan.mods,
        Some(plan),
        None,
    )?;
    if plan.seat == 0 {
        crate::pc_saves::mark_host(run_dir)
            .map_err(|e| format!("Couldn't mark your co-op saves for recovery: {e}"))?;
    }
    spawn_link(command, log, generation, events, wake)
}

/// Starts the PC game in replay playback mode from an isolated `playback_dir` holding only the
/// replay's recorded saves, never touching the player's install or co-op saves.
#[allow(clippy::too_many_arguments)]
pub fn launch_replay(
    install: &Install,
    playback_dir: &Path,
    saves: &crate::pc_saves::Saves,
    prefix: &Path,
    log: &Path,
    display: Display,
    plan: &ReplayPlan,
    events: Sender<Event>,
    wake: Arc<dyn Fn() + Send + Sync>,
) -> Result<ReplayGame, String> {
    crate::pc_saves::prepare(playback_dir, install, saves)?;
    let log = &rotate_log(log);
    prepare_command(
        install,
        playback_dir,
        prefix,
        log,
        display,
        None,
        &plan.mods,
        None,
        Some(plan),
    )
    .and_then(|command| spawn_replay(command, log, events, wake))
    .inspect_err(|_| crate::pc_saves::cleanup(playback_dir))
}

fn spawn_replay(
    command: Command,
    log: &Path,
    events: Sender<Event>,
    wake: Arc<dyn Fn() + Send + Sync>,
) -> Result<ReplayGame, String> {
    spawn_protocol(command, log, None, events, wake)
}

fn spawn_link(
    command: Command,
    log: &Path,
    generation: u64,
    events: Sender<Event>,
    wake: Arc<dyn Fn() + Send + Sync>,
) -> Result<LinkedGame, String> {
    spawn_protocol(command, log, Some(generation), events, wake)
}

/// Only room signals carry a generation. Replay and room statuses use separate events.
fn spawn_protocol(
    mut command: Command,
    log: &Path,
    generation: Option<u64>,
    events: Sender<Event>,
    wake: Arc<dyn Fn() + Send + Sync>,
) -> Result<LinkedGame, String> {
    command
        .stdin(Stdio::piped())
        .stdout(Stdio::piped())
        .stderr(Stdio::piped());
    #[cfg(windows)]
    {
        use std::os::windows::process::CommandExt;
        const CREATE_NO_WINDOW: u32 = 0x0800_0000;
        command.creation_flags(CREATE_NO_WINDOW);
    }
    let file = match BoundedLog::create(log) {
        Ok(file) => Some(file),
        Err(e) if WINE => return Err(format!("Couldn't write {}: {e}", log.display())),
        Err(_) => None,
    };
    let log_file = Arc::new(Mutex::new(file));
    let mut child = spawn_runner(&mut command, log)?;
    let stdout = child.stdout.take().unwrap();
    let stderr = child.stderr.take().unwrap();
    let stdin = Mutex::new(child.stdin.take());
    let child = Arc::new(Mutex::new(child));
    let stderr_done = drain_pipe(stderr, log_file.clone());
    let (done, stdout_done) = mpsc::channel();
    let (finished, exited) = mpsc::channel();
    {
        let events = events.clone();
        let wake = wake.clone();
        let log_file = log_file.clone();
        std::thread::spawn(move || {
            let mut reader = BufReader::new(stdout);
            let mut buf = Vec::new();
            while let Ok(Some(line)) = read_lossy_line(&mut reader, &mut buf) {
                let message = line.strip_prefix("lk ").map(serde_json::from_str::<serde_json::Value>);
                let mut log = log_file.lock().unwrap();
                // Never forward a late status from a retired replay to a newer one.
                if WINE && log.is_none() {
                    break;
                }
                let value = match message {
                    Some(Ok(value)) => value,
                    Some(Err(_)) if generation.is_some() => continue,
                    _ => serde_json::Value::Null,
                };
                if let (Some(id), Some(signal)) = (generation, value.get("signal")) {
                    // Signalling can carry addresses and session keys; keep it out of logs.
                    let _ = events.send(Event::GameSignal(id, signal.clone()));
                    drop(log);
                    wake();
                    continue;
                }
                if let Some(file) = log.as_mut() {
                    file.write_line(&line);
                }
                if let Some(status) = value.get("status").and_then(|s| s.as_str()) {
                    let detail = value
                        .get("detail")
                        .and_then(|d| d.as_str())
                        .unwrap_or_default()
                        .to_string();
                    let event = match generation {
                        Some(id) => Event::GameStatus(game::Kind::Link(id), status.to_string(), detail),
                        None => Event::PcReplayStatus(status.to_string(), detail),
                    };
                    let _ = events.send(event);
                    drop(log);
                    wake();
                }
            }
            let _ = done.send(());
        });
    }
    {
        let child = child.clone();
        std::thread::spawn(move || {
            // EOF can precede exit, or Wine services can hold both pipes open
            // long after exit. Wait on the child independently of either pipe.
            let status = wait_for_runner(&child);
            if WINE {
                drain_until_exit(&[stdout_done, stderr_done]);
            } else {
                let _ = stdout_done.recv();
                let _ = stderr_done.recv_timeout(DRAIN_GRACE);
            }
            finish_log(&log_file, status.as_ref());
            let _ = finished.send(());
            let code = status.and_then(|s| s.code());
            let event = match generation {
                Some(id) => Event::GameExited(game::Kind::Link(id), code),
                None => Event::PcReplayExited(code),
            };
            let _ = events.send(event);
            wake();
        });
    }
    Ok(LinkedGame {
        child,
        stdin,
        exited,
        log: log.to_path_buf(),
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    const WINDOWED_768P: Display = Display {
        windowed: true,
        resolution: Some((1024, 768)),
        refresh: None,
        vsync: true,
    };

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

    fn shipped(id: &str) -> Mod {
        Mod { id: id.into(), ..Default::default() }
    }

    #[test]
    fn solo_env_clears_link_vars_and_keeps_display_and_input() {
        let players = std::array::from_fn(crate::pc_input::defaults);
        let mut command = Command::new("podrace-pc.exe");
        let mut mods = [shipped("baby-menu"), shipped("moon")];
        mods[1].file = Some("moon.zip".into());
        mods[1].hash = "0011223344556677".into();
        configure_env(&mut command, false, WINDOWED_768P, Some(players), &mods, Some(Path::new("staged")), None, None);
        let env = |command: &Command, key: &str| {
            command
                .get_envs()
                .find(|(k, _)| *k == key)
                .map(|(_, v)| v.map(|v| v.to_string_lossy().into_owned()))
        };
        assert_eq!(env(&command, "PODRACE_WINDOWED"), Some(Some("1".into())));
        assert_eq!(env(&command, "PODRACE_PC_RESOLUTION"), Some(Some("1024x768".into())));
        assert_eq!(
            env(&command, "PODRACE_PC_INPUT"),
            Some(Some(players.map(crate::pc_input::Player::encode).concat()))
        );
        assert_eq!(
            env(&command, "PODRACE_PC_MODS"),
            Some(Some("baby-menu,moon@0011223344556677".into()))
        );
        let files = env(&command, "PODRACE_PC_MOD_FILES").flatten().unwrap();
        assert!(Path::new(&files).is_absolute() && files.ends_with("staged"), "{files}");
        for var in LINK_VARS {
            assert_eq!(env(&command, var), Some(None), "{var} should be cleared for solo");
        }
        assert!(test_only("PODRACE_PC_TEST_DESYNC") && test_only("PODRACE_PC_SCRIPT"));
        assert!(!test_only("PODRACE_PC_STOCK") && !test_only("PODRACE_PC_REFRESH"));
        configure_env(&mut command, false, Display::default(), Some(players), &[], None, None, None);
        assert_eq!(env(&command, "PODRACE_PC_MODS"), Some(None));
        assert_eq!(env(&command, "PODRACE_PC_MOD_FILES"), Some(None));
    }

    // The fake PC runner is a shell script.
    #[cfg(unix)]
    #[test]
    fn link_runner_receives_env_relays_lk_lines_without_logging_signals_and_stops() {
        use std::sync::mpsc;

        let dir = tempfile::tempdir().unwrap();
        let fake_runner = dir.path().join("fake-pc-runner.sh");
        let inbox_file = dir.path().join("stdin.txt");
        let log = dir.path().join("pc-run.log");
        std::fs::write(
            &fake_runner,
            format!(
                "#!/bin/sh\n\
                 printf 'LINK=%s SEAT=%s RUN=%s ME=%s PEER=%s DELAY=%s WIN=%s RES=%s IN=%s MODS=%s PING=%s NAMES=%s,%s\\n' \\\n\
                   \"$PODRACE_PC_LINK\" \"$PODRACE_PC_SEAT\" \"$PODRACE_PC_RUN\" \\\n\
                   \"$PODRACE_PC_ME\" \"$PODRACE_PC_PEER\" \"$PODRACE_PC_DELAY\" \\\n\
                   \"$PODRACE_WINDOWED\" \"$PODRACE_PC_RESOLUTION\" \"$PODRACE_PC_INPUT\" \\\n\
                   \"$PODRACE_PC_MODS\" \"$PODRACE_PC_SHOW_PING\" \"$PODRACE_PC_NAME_P1\" \"$PODRACE_PC_NAME_P2\"\n\
                 printf 'lk {{\"status\":\"connecting\",\"detail\":\"udp\"}}\\n'\n\
                 printf 'lk {{\"signal\":{{\"addr\":\"198.51.100.1:5000\",\"secret\":\"top-secret\"}}}}\\n'\n\
                 printf 'lk {{\"status\":\"playing\"}}\\n'\n\
                 while IFS= read -r line; do\n\
                   printf '%s\\n' \"$line\" >> \"{}\"\n\
                   case \"$line\" in\n\
                     *'\"stop\"'*) printf 'lk {{\"status\":\"ended\",\"detail\":\"stopped\"}}\\n'; exit 0 ;;\n\
                   esac\n\
                 done\n",
                inbox_file.display()
            ),
        )
        .unwrap();

        let players = std::array::from_fn(crate::pc_input::defaults);
        let plan = LinkPlan {
            seat: 1,
            run: "run-42".into(),
            me: "me-1111".into(),
            peer: "peer-2222".into(),
            delay: 3,
            names: ["Ada".into(), "Bo".into()],
            mods: vec![shipped("baby-menu"), shipped("other")],
            show_ping: true,
            record: None,
        };
        let mut command = Command::new("/bin/sh");
        command.arg(&fake_runner);
        configure_env(
            &mut command,
            false,
            WINDOWED_768P,
            Some(players),
            &plan.mods,
            None,
            Some(&plan),
            None,
        );

        let (tx, rx) = mpsc::channel();
        let game = spawn_link(command, &log, 7, tx, Arc::new(|| {})).unwrap();

        let mut statuses = Vec::new();
        let mut signals = Vec::new();
        let mut sent_peer_signal = false;
        let mut exited = None;
        let deadline = std::time::Instant::now() + Duration::from_secs(5);
        while exited.is_none() {
            let left = deadline.saturating_duration_since(std::time::Instant::now());
            match rx.recv_timeout(left).unwrap() {
                Event::GameSignal(7, data) => signals.push(data),
                Event::GameStatus(game::Kind::Link(7), status, detail) => {
                    if status == "playing" && !sent_peer_signal {
                        sent_peer_signal = true;
                        game.signal(&serde_json::json!({"addr": "203.0.113.2:6000"}));
                        game.stop("stopped");
                    }
                    statuses.push((status, detail));
                }
                Event::GameExited(game::Kind::Link(7), code) => exited = Some(code),
                _ => {}
            }
        }

        assert_eq!(exited, Some(Some(0)));
        assert_eq!(
            signals,
            vec![serde_json::json!({"addr": "198.51.100.1:5000", "secret": "top-secret"})]
        );
        assert_eq!(
            statuses,
            vec![
                ("connecting".into(), "udp".into()),
                ("playing".into(), String::new()),
                ("ended".into(), "stopped".into()),
            ]
        );

        let log_text = std::fs::read_to_string(&log).unwrap();
        let expected_in = players.map(crate::pc_input::Player::encode).concat();
        assert!(
            log_text.contains(&format!(
                "LINK=1 SEAT=1 RUN=run-42 ME=me-1111 PEER=peer-2222 DELAY=3 WIN=1 RES=1024x768 IN={expected_in} MODS=baby-menu,other PING=1 NAMES=Ada,Bo\n"
            )),
            "unexpected log:\n{log_text}"
        );
        assert!(log_text.contains(r#"lk {"status":"playing"}"#));
        assert!(
            !log_text.contains("top-secret") && !log_text.contains("198.51.100.1"),
            "signal leaked into log:\n{log_text}"
        );

        let received = std::fs::read_to_string(&inbox_file).unwrap();
        let lines: Vec<&str> = received.lines().collect();
        assert_eq!(lines.len(), 2, "expected signal and stop lines: {received:?}");
        assert_eq!(
            serde_json::from_str::<serde_json::Value>(lines[0].strip_prefix("lk ").unwrap())
                .unwrap(),
            serde_json::json!({"signal": {"addr": "203.0.113.2:6000"}})
        );
        assert_eq!(
            serde_json::from_str::<serde_json::Value>(lines[1].strip_prefix("lk ").unwrap())
                .unwrap(),
            serde_json::json!({"stop": "stopped"})
        );
    }

    #[cfg(unix)]
    #[test]
    fn stop_kills_pc_runner_that_closes_stdout_before_exiting() {
        use std::sync::mpsc;

        let dir = tempfile::tempdir().unwrap();
        let fake_runner = dir.path().join("hang-runner.sh");
        let log = dir.path().join("pc-hang.log");
        std::fs::write(
            &fake_runner,
            "#!/bin/sh\nexec 1>&-\nprintf 'stdout closed\\n' >&2\nexec sleep 9\n",
        )
        .unwrap();

        let (tx, rx) = mpsc::channel();
        let mut command = Command::new("/bin/sh");
        command.arg(&fake_runner);
        let game = spawn_link(command, &log, 3, tx, Arc::new(|| {})).unwrap();
        let start = std::time::Instant::now();
        while !std::fs::read_to_string(&game.log)
            .unwrap_or_default()
            .contains("stdout closed")
        {
            assert!(start.elapsed() < Duration::from_secs(2));
            std::thread::sleep(Duration::from_millis(10));
        }
        // Check the full grace period without making the hung child wait it out.
        let (ticks, waits) = mpsc::channel();
        game.stop_with_sleep("stopped", move |duration| ticks.send(duration).unwrap());
        let result = rx.recv_timeout(Duration::from_secs(7));
        assert!(matches!(result, Ok(Event::GameExited(game::Kind::Link(3), None))));
        assert!(waits.try_iter().eq([Duration::from_millis(100); 50]));
    }

    // The path is one only Linux has.
    #[cfg(unix)]
    #[test]
    fn replay_env_sets_podrace_pc_replay_clears_link_and_input_and_maps_wine_paths() {
        let mut command = Command::new("podrace-pc.exe");
        let mut plan = ReplayPlan {
            path: PathBuf::from("/tmp/example.podrace-pc"),
            names: ["Ada".into(), "Bo".into()],
            mods: vec![shipped("baby-menu"), shipped("other")],
            states: false,
            from_frame: 0,
        };
        let configure = |command: &mut Command, plan: &ReplayPlan| {
            configure_env(command, true, WINDOWED_768P, None, &plan.mods, None, None, Some(plan));
        };
        configure(&mut command, &plan);
        let env = |command: &Command, key: &str| {
            command
                .get_envs()
                .find(|(k, _)| *k == key)
                .map(|(_, v)| v.map(|v| v.to_string_lossy().into_owned()))
        };
        assert_eq!(
            env(&command, "PODRACE_PC_REPLAY"),
            Some(Some("Z:\\tmp\\example.podrace-pc".into()))
        );
        assert_eq!(
            env(&command, "PODRACE_PC_MODS"),
            Some(Some("baby-menu,other".into()))
        );
        assert_eq!(env(&command, "PODRACE_PC_NAME_P1"), Some(Some("Ada".into())));
        assert_eq!(env(&command, "PODRACE_PC_NAME_P2"), Some(Some("Bo".into())));
        assert_eq!(env(&command, "PODRACE_PC_INPUT"), Some(None));
        assert_eq!(env(&command, "PODRACE_PC_LINK"), Some(None));
        assert_eq!(env(&command, "PODRACE_PC_RECORD"), Some(None));
        assert_eq!(env(&command, "PODRACE_PC_REPLAY_STATES"), Some(None));
        plan.states = true;
        plan.from_frame = 1800;
        configure(&mut command, &plan);
        assert_eq!(env(&command, "PODRACE_PC_REPLAY_STATES"), Some(Some("1".into())));
        assert_eq!(env(&command, "PODRACE_PC_REPLAY_FROM"), Some(Some("1800".into())));
    }

    #[cfg(unix)]
    #[test]
    fn replay_runner_relays_progress_mismatch_and_end_events() {
        use std::sync::mpsc;

        let dir = tempfile::tempdir().unwrap();
        let fake_runner = dir.path().join("fake-replay.sh");
        let log = dir.path().join("pc-replay.log");
        std::fs::write(
            &fake_runner,
            "#!/bin/sh\n\
             printf 'lk {\"status\":\"playing\",\"detail\":\"60/120\"}\\n'\n\
             printf 'lk {\"status\":\"mismatch\",\"detail\":\"Frame 90 differed (expected 11111111, got 22222222)\"}\\n'\n\
             printf 'lk {\"status\":\"ended\",\"detail\":\"hash mismatch at frame 90\"}\\n'\n\
             exit 5\n",
        )
        .unwrap();

        let (tx, rx) = mpsc::channel();
        let mut command = Command::new("/bin/sh");
        command.arg(&fake_runner);
        let _game = spawn_replay(command, &log, tx, Arc::new(|| {})).unwrap();
        let mut statuses = Vec::new();
        let mut exit_code = None;
        let deadline = std::time::Instant::now() + Duration::from_secs(5);
        while exit_code.is_none() {
            let left = deadline.saturating_duration_since(std::time::Instant::now());
            match rx.recv_timeout(left).unwrap() {
                Event::PcReplayStatus(status, detail) => statuses.push((status, detail)),
                Event::PcReplayExited(code) => exit_code = Some(code),
                _ => {}
            }
        }
        assert_eq!(exit_code, Some(Some(5)));
        assert_eq!(
            statuses,
            vec![
                ("playing".into(), "60/120".into()),
                (
                    "mismatch".into(),
                    "Frame 90 differed (expected 11111111, got 22222222)".into()
                ),
                ("ended".into(), "hash mismatch at frame 90".into()),
            ]
        );
    }

    #[cfg(unix)]
    #[test]
    fn wine_log_counts_repeats_before_the_next_line_and_exit() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("pc-game.log");
        let mut log = BoundedLog::with_limit(File::create(&path).unwrap(), 240);
        for _ in 0..5000 {
            log.write_line("err:   Presenter: VK_ERROR_SURFACE_LOST_KHR");
        }
        log.write_line("useful detail");
        log.write_line("useful detail");
        log.write_footer("exit");
        assert_eq!(
            std::fs::read_to_string(path).unwrap(),
            "err:   Presenter: VK_ERROR_SURFACE_LOST_KHR\n[Podrace] repeated 4999 more times\n\
             useful detail\n[Podrace] repeated 1 more time\nexit\n"
        );
    }

    #[cfg(unix)]
    #[test]
    fn wineboot_failure_and_unwritable_prefix_leave_a_log() {
        let dir = tempfile::tempdir().unwrap();
        let log = dir.path().join("pc-game.log");
        let mut command = Command::new("/bin/sh");
        command.args(["-c", "echo missing-component >&2; exit 1"]);
        let why = init_wine(command, &log, WINEBOOT_LIMIT).unwrap_err();
        assert!(why.contains(log.to_str().unwrap()));
        let text = std::fs::read_to_string(&log).unwrap();
        assert!(text.contains("missing-component") && text.contains("exited with code 1"));
        let mut command = Command::new("/bin/sh");
        command.args(["-c", "echo stuck >&2; exec sleep 30"]);
        let started = Instant::now();
        let why = init_wine(command, &log, Duration::from_millis(300)).unwrap_err();
        assert!(why.contains("too long") && why.contains(log.to_str().unwrap()));
        assert!(started.elapsed() < Duration::from_secs(10));
        let prefix = dir.path().join("not-a-folder");
        std::fs::write(&prefix, "").unwrap();
        let why = ensure_prefix(&prefix, &log).unwrap_err();
        assert!(why.contains(log.to_str().unwrap()));
        assert!(std::fs::read_to_string(&log).unwrap().contains("Couldn't create the Wine folder"));
    }

    #[cfg(unix)]
    #[test]
    fn solo_exit_is_reported_and_finishes_the_log() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("pc-game.log");
        let mut command = Command::new("/bin/sh");
        command.args(["-c", "echo finished >&2"]);
        let mut game = spawn_solo(command, &path).unwrap();
        let (tx, rx) = mpsc::channel();
        game.notify_on_exit(tx, Arc::new(|| {}));
        assert!(matches!(rx.recv_timeout(Duration::from_secs(2)), Ok(Event::PcSoloExited)));
        assert!(game.try_wait().unwrap().unwrap().success());
        let text = std::fs::read_to_string(&path).unwrap();
        assert!(text.contains("finished\n[Podrace] process exited with code 0"));
    }

    #[cfg(unix)]
    #[test]
    fn wine_spawn_error_has_a_log() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("pc-game.log");
        let error = spawn_solo(Command::new(dir.path().join("missing-wine")), &path)
            .err()
            .unwrap();
        assert!(error.contains(path.to_str().unwrap()), "{error}");
        assert!(std::fs::read_to_string(path).unwrap().contains("missing-wine"));
    }

    #[cfg(unix)]
    #[test]
    fn wine_replay_stop_also_closes_the_pipe() {
        let dir = tempfile::tempdir().unwrap();
        let log = dir.path().join("pc-replay.log");
        let mut command = Command::new("/bin/sh");
        command.args(["-c", "read -r line && ! read -r more && echo finished >&2"]);
        let (tx, rx) = mpsc::channel();
        let game = spawn_replay(command, &log, tx, Arc::new(|| {})).unwrap();
        game.stop("closed");
        assert!(matches!(
            rx.recv_timeout(Duration::from_secs(2)),
            Ok(Event::PcReplayExited(Some(0)))
        ));
        assert!(std::fs::read_to_string(log).unwrap().contains("finished"));
    }

    #[cfg(unix)]
    #[test]
    fn wine_service_holding_stdout_does_not_delay_exiting() {
        let dir = tempfile::tempdir().unwrap();
        let log = dir.path().join("pc-run.log");
        let mut command = Command::new("/bin/sh");
        command.args(["-c", "sleep 3 & exit 7"]);
        let (tx, rx) = mpsc::channel();
        let game = spawn_link(command, &log, 9, tx, Arc::new(|| {})).unwrap();
        assert!(matches!(
            rx.recv_timeout(Duration::from_secs(2)),
            Ok(Event::GameExited(game::Kind::Link(9), Some(7)))
        ));
        assert!(game.wait_for_exit());
    }

    #[test]
    fn bounded_log_caps_body_and_keeps_exit_footer() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("bounded.log");
        let mut log = BoundedLog::with_limit(File::create(&path).unwrap(), 40);
        log.write_line("first line");
        log.write_line("second line");
        log.write_line("this line pushes past the cap and must be suppressed");
        log.write_line("also suppressed");
        log.write_footer("[Podrace] process exited with code 42");
        drop(log);

        let text = std::fs::read_to_string(&path).unwrap();
        assert!(text.contains("first line\nsecond line\n"));
        assert!(!text.contains("also suppressed"));
        assert!(text.contains("log limit reached (40 bytes)"));
        assert!(text.ends_with("[Podrace] process exited with code 42\n"));
    }

    #[test]
    fn a_full_log_still_says_how_the_game_crashed() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("bounded.log");
        let mut log = BoundedLog::with_limit(File::create(&path).unwrap(), 1000);
        log.write_line(&"x".repeat(2000));
        log.write_line("Podrace PC: stats");
        for _ in 0..100 {
            log.write_line("Podrace PC: crash: access violation");
        }
        log.write_line("Podrace PC: summary (window closed)");
        drop(log);
        let text = std::fs::read_to_string(&path).unwrap();
        assert_eq!(text.contains("summary"), WINE);
        assert!(!text.contains("stats"));
        assert_eq!(text.matches("crash: access violation").count(), if WINE { 1 } else { 3 });
    }

    #[test]
    fn keeps_the_logs_of_earlier_runs_and_prunes_the_oldest() {
        let dir = tempfile::tempdir().unwrap();
        let log = dir.path().join("pc-game.log");
        std::fs::write(dir.path().join("pc-game.notes.log"), "mine").unwrap();
        std::fs::write(dir.path().join("pc-run.1.log"), "co-op").unwrap();
        for run in 1..=14 {
            assert_eq!(rotate_log(&log), log);
            assert!(!log.exists() && !log.with_extension("dmp").exists());
            std::fs::write(&log, format!("run {run}")).unwrap();
            if run % 2 == 1 {
                std::fs::write(log.with_extension("dmp"), "dump").unwrap();
            }
        }
        let read = |name: &str| std::fs::read_to_string(dir.path().join(name)).ok();
        assert_eq!(read("pc-game.log").as_deref(), Some("run 14"));
        assert_eq!(read("pc-game.13.log").as_deref(), Some("run 13"));
        assert_eq!(read("pc-game.13.dmp").as_deref(), Some("dump"));
        assert_eq!(read("pc-game.4.log").as_deref(), Some("run 4"));
        assert_eq!(read("pc-game.3.log"), None);
        assert_eq!(read("pc-game.3.dmp"), None);
        assert_eq!(read("pc-game.notes.log").as_deref(), Some("mine"));
        assert_eq!(read("pc-run.1.log").as_deref(), Some("co-op"));
        // This run's, ten earlier, their five dumps and the co-op one.
        assert_eq!(log_files(dir.path()).len(), 17);
    }

    #[cfg(windows)]
    #[test]
    fn a_log_held_open_costs_nothing() {
        use std::os::windows::fs::OpenOptionsExt;
        let dir = tempfile::tempdir().unwrap();
        let log = dir.path().join("pc-game.log");
        std::fs::write(&log, "run 1").unwrap();
        // Shared for reading only: it can be copied, not renamed or written.
        let held = std::fs::OpenOptions::new().read(true).share_mode(1).open(&log).unwrap();
        let this_run = rotate_log(&log);
        assert_eq!(this_run, dir.path().join("pc-game.2.log"));
        drop(BoundedLog::create(&this_run).unwrap());
        assert_eq!(std::fs::read_to_string(dir.path().join("pc-game.1.log")).unwrap(), "run 1");
        assert_eq!(std::fs::read_to_string(&log).unwrap(), "run 1");
        drop(held);
        // Podrace's own handles let it move.
        let live = BoundedLog::create(&log).unwrap();
        assert_eq!(rotate_log(&log), log);
        assert!(dir.path().join("pc-game.3.log").is_file());
        drop(live);
    }

    #[cfg(windows)]
    #[test]
    fn display_env_only_says_what_differs_from_the_default() {
        let env = |display: Display, key: &str| {
            let mut command = Command::new("podrace-pc.exe");
            configure_env(&mut command, false, display, None, &[], None, None, None);
            let value = command.get_envs().find(|(k, _)| *k == key);
            value.and_then(|(_, v)| v.map(|v| v.to_string_lossy().into_owned()))
        };
        let automatic = crate::settings::Settings::default().pc_display();
        assert_eq!(env(automatic, "PODRACE_PC_VSYNC"), None);
        assert_eq!(env(automatic, "PODRACE_PC_REFRESH"), None);
        assert_eq!(env(automatic, "PODRACE_PC_DXVK"), None);
        let chosen = Display { vsync: false, refresh: Some(120), ..automatic };
        assert_eq!(env(chosen, "PODRACE_PC_VSYNC").as_deref(), Some("0"));
        assert_eq!(env(chosen, "PODRACE_PC_REFRESH").as_deref(), Some("120"));
    }

    #[test]
    fn replay_always_opens_windowed() {
        let mut command = Command::new("podrace-pc.exe");
        let fullscreen = Display {
            windowed: false,
            resolution: Some((1280, 720)),
            refresh: None,
            vsync: true,
        };
        let plan = ReplayPlan {
            path: PathBuf::from("run.podrace-pc"),
            names: Default::default(),
            mods: Vec::new(),
            states: false,
            from_frame: 0,
        };
        configure_env(&mut command, false, fullscreen, None, &[], None, None, Some(&plan));
        let windowed = command
            .get_envs()
            .find(|(k, _)| *k == "PODRACE_WINDOWED")
            .and_then(|(_, v)| v.map(|v| v.to_string_lossy().into_owned()));
        assert_eq!(windowed.as_deref(), Some("1"));
    }

    #[cfg(unix)]
    #[test]
    fn wine_is_told_whether_to_sync() {
        let env = |display: Display| {
            let mut command = Command::new("podrace-pc.exe");
            configure_env(&mut command, true, display, None, &[], None, None, None);
            let value = command.get_envs().find(|(k, _)| *k == "PODRACE_PC_VSYNC");
            value.and_then(|(_, v)| v.map(|v| v.to_string_lossy().into_owned()))
        };
        let automatic = crate::settings::Settings::default().pc_display();
        assert_eq!(env(automatic).as_deref(), Some("0"));
        assert_eq!(env(Display { vsync: true, ..automatic }).as_deref(), Some("1"));
    }

    #[cfg(unix)]
    #[test]
    fn a_solo_game_that_refuses_to_start_says_why() {
        let dir = tempfile::tempdir().unwrap();
        let mut command = Command::new("sh");
        command.args(["-c", r#"echo 'lk {"status":"linked"}'; echo 'lk {"status":"ended","detail":"The mods A and B change the same place"}'; exit 2"#]);
        let mut game = spawn_solo(command, &dir.path().join("pc-game.log")).unwrap();
        while game.try_wait().unwrap().is_none() {
            std::thread::sleep(Duration::from_millis(5));
        }
        assert_eq!(game.ended().as_deref(), Some("The mods A and B change the same place"));
    }

    #[cfg(unix)]
    #[test]
    fn inherited_stderr_cannot_overwrite_the_next_run() {
        use std::os::unix::net::UnixStream;
        use std::os::unix::process::ExitStatusExt;

        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("pc-run.log");
        let file = Arc::new(Mutex::new(Some(BoundedLog::create(&path).unwrap())));
        let (reader, mut service) = UnixStream::pair().unwrap();
        let done = drain_pipe(reader, file.clone());
        finish_log(&file, Some(&ExitStatus::from_raw(0)));
        std::fs::write(&path, b"second run").unwrap();
        writeln!(service, "late output").unwrap();
        drop(service);
        done.recv_timeout(Duration::from_secs(2)).unwrap();
        assert_eq!(std::fs::read(&path).unwrap(), b"second run");
    }

    #[cfg(unix)]
    #[test]
    fn link_runner_keeps_stderr_non_utf8_and_exit_code_in_log() {
        let dir = tempfile::tempdir().unwrap();
        let log = dir.path().join("pc-crash.log");
        // Emit invalid UTF-8 (Shift-JIS bytes) on both stdout and stderr, followed by valid lines
        // and a non-zero exit code.
        let mut command = Command::new("/bin/sh");
        command.args([
            "-c",
            "printf '\\202\\240 bad stdout\\n'; \
             printf 'lk {\"status\":\"desync\",\"detail\":\"frame 99\"}\\n'; \
             printf '\\202\\240 Xlib: BadWindow\\n' >&2; \
             printf 'err:winediag:nodrv_CreateWindow no display\\n' >&2; \
             exit 7",
        ]);

        let (tx, rx) = mpsc::channel();
        let _game = spawn_link(command, &log, 9, tx, Arc::new(|| {})).unwrap();

        let mut statuses = Vec::new();
        let mut exited = None;
        let deadline = Instant::now() + Duration::from_secs(5);
        while exited.is_none() {
            let left = deadline.saturating_duration_since(Instant::now());
            match rx.recv_timeout(left).unwrap() {
                Event::GameStatus(game::Kind::Link(9), s, d) => statuses.push((s, d)),
                Event::GameExited(game::Kind::Link(9), code) => exited = Some(code),
                _ => {}
            }
        }
        assert_eq!(exited, Some(Some(7)));
        assert_eq!(statuses, vec![("desync".into(), "frame 99".into())]);

        let text = std::fs::read_to_string(&log).unwrap();
        assert!(text.contains("bad stdout"), "missing lossy stdout:\n{text}");
        assert!(text.contains("Xlib: BadWindow"), "missing lossy stderr:\n{text}");
        assert!(
            text.contains("err:winediag:nodrv_CreateWindow no display"),
            "missing stderr after non-UTF-8:\n{text}"
        );
        assert!(
            text.contains("[Podrace] process exited with code 7"),
            "missing exit code footer:\n{text}"
        );
    }

    #[cfg(unix)]
    #[test]
    fn solo_runner_captures_stderr_and_exit_code_in_log() {
        let dir = tempfile::tempdir().unwrap();
        let log = dir.path().join("pc-game.log");
        let mut command = Command::new("/bin/sh");
        command.args(["-c", "printf 'err:d3d:device failed\\n' >&2; exit 2"]);

        let mut game = spawn_solo(command, &log).unwrap();
        let start = Instant::now();
        let status = loop {
            if let Some(status) = game.try_wait().unwrap() {
                break status;
            }
            assert!(start.elapsed() < Duration::from_secs(5));
            std::thread::sleep(Duration::from_millis(10));
        };
        assert_eq!(status.code(), Some(2));
        let text = std::fs::read_to_string(&log).unwrap();
        assert!(text.contains("err:d3d:device failed"), "got:\n{text}");
        assert!(
            text.contains("[Podrace] process exited with code 2"),
            "got:\n{text}"
        );
    }

    #[test]
    fn wine_command_keeps_err_channel_by_default() {
        if std::env::var_os("WINEDEBUG").is_some() {
            return;
        }
        let command = wine_command(Path::new("podrace-pc.exe"), Path::new("/tmp/prefix"));
        let debug = command
            .get_envs()
            .find(|(k, _)| *k == "WINEDEBUG")
            .and_then(|(_, v)| v.and_then(|s| s.to_str()));
        assert_eq!(debug, Some("-all,err+all"));
    }
}
