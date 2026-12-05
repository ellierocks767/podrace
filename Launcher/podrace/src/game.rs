//! The emulator process for one run: started with the link's settings, its signalling relayed on
//! stdio as "lk" lines (see Source/Core/Core/Rollback/LinkMatch.h).

use std::io::{BufRead, BufReader, Write};
use std::path::{Path, PathBuf};
use std::process::{Child, ChildStdin, Command, Stdio};
use std::sync::mpsc::Sender;
use std::sync::{Arc, Mutex};

use crate::settings::Settings;
use crate::Event;

pub struct LinkPlan {
    pub seat: u8,
    pub me: String,
    pub peer: String,
    pub run: String,
    pub delay: u8,
    /// The Gecko codes both players agreed on (codes.rs), if any are on.
    pub codes: Option<PathBuf>,
}

pub struct Game {
    child: Arc<Mutex<Child>>,
    stdin: Arc<Mutex<Option<ChildStdin>>>,
    pub log: PathBuf,
}

const EMULATOR_NAMES: &[&str] = &["podrace-emu", "dolphin-emu-nogui", "DolphinNoGUI"];

/// The emulator: the setting, $PODRACE_EMU, beside the launcher (as in the release zips), or in a
/// dev build, the checkout's own emulator build.
pub fn find_emulator(settings: &Settings) -> Option<PathBuf> {
    if let Some(path) = &settings.emulator {
        if path.is_file() {
            return Some(path.clone());
        }
    }
    if let Some(path) = std::env::var_os("PODRACE_EMU").map(PathBuf::from) {
        if path.is_file() {
            return Some(path);
        }
    }
    let mut dirs = Vec::new();
    if let Some(dir) = std::env::current_exe()
        .ok()
        .and_then(|e| e.parent().map(Path::to_path_buf))
    {
        dirs.push(dir);
    }
    if cfg!(debug_assertions) {
        let root = Path::new(env!("CARGO_MANIFEST_DIR")).join("../..");
        dirs.push(root.join("build/Binaries"));
        dirs.push(root.join("build/release/x64/Binaries"));
    }
    dirs.iter().find_map(|dir| {
        EMULATOR_NAMES.iter().find_map(|name| {
            let path = dir.join(format!("{name}{}", std::env::consts::EXE_SUFFIX));
            path.is_file().then_some(path)
        })
    })
}

/// Podrace Dolphin: the emulator's full window, for its options. It ships beside the emulator.
const DOLPHIN_NAMES: &[&str] = &["podrace-dolphin", "dolphin-emu", "Dolphin"];

pub fn find_dolphin(emulator: &Path) -> Option<PathBuf> {
    let dir = emulator.parent()?;
    DOLPHIN_NAMES.iter().find_map(|name| {
        let path = dir.join(format!("{name}{}", std::env::consts::EXE_SUFFIX));
        path.is_file().then_some(path)
    })
}

/// Opens Podrace Dolphin on the runs' own emulator data, so what it changes applies to them.
pub fn open_dolphin(dolphin: &Path, user: &Path) -> std::io::Result<Child> {
    let _ = std::fs::create_dir_all(user);
    Command::new(dolphin)
        .arg("-u")
        .arg(user)
        .stdin(Stdio::null())
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .spawn()
}

impl Game {
    pub fn start(
        emulator: &Path,
        settings: &Settings,
        user: &Path,
        plan: &LinkPlan,
        events: Sender<Event>,
        wake: Arc<dyn Fn() + Send + Sync>,
    ) -> Result<Game, String> {
        let disc = settings
            .disc
            .as_ref()
            .ok_or("Choose your game disc first.")?;
        let logs = user.join("Logs");
        let _ = std::fs::create_dir_all(&logs);
        let log = logs.join("podrace-run.log");

        let mut command = Command::new(emulator);
        command
            .arg("-u")
            .arg(user)
            .arg("-v")
            .arg(&settings.backend)
            // Dolphin names GFX.ini's settings "Graphics" on its command line; it drops any
            // other system name without a word.
            .arg("-C")
            .arg(format!(
                "Graphics.Settings.InternalResolution={}",
                settings.resolution.clamp(1, 8)
            ))
            .arg("-C")
            .arg(format!(
                "Dolphin.Display.Fullscreen={}",
                if settings.fullscreen { "True" } else { "False" }
            ))
            .arg("-C")
            .arg(format!(
                "Graphics.Settings.AspectRatio={}",
                settings.aspect.min(3)
            ))
            .arg("-C")
            .arg(format!("Graphics.Settings.MSAA={}", settings.msaa.clamp(1, 8)))
            .arg("-C")
            .arg("Graphics.Settings.SSAA=False")
            .arg("-C")
            .arg(format!(
                "Graphics.Enhancements.MaxAnisotropy={}",
                settings.anisotropy.clamp(-1, 4)
            ))
            .arg("-C")
            .arg(format!("Dolphin.DSP.Volume={}", settings.volume.min(100)))
            .arg("-C")
            .arg(format!(
                "Dolphin.Interface.OnScreenDisplayMessages={}",
                if settings.osd { "True" } else { "False" }
            ))
            .arg("-C")
            .arg("Logger.Logs.ROLLBACK=True")
            .arg("-e")
            .arg(disc)
            .env("ORCA_SESSION", "1")
            .env("ORCA_LINK", "1")
            .env("ORCA_LINK_SEAT", plan.seat.to_string())
            .env("ORCA_LINK_ME", &plan.me)
            .env("ORCA_LINK_PEER", &plan.peer)
            .env("ORCA_LINK_ROOM", &plan.run)
            .env("ORCA_LINK_DELAY", plan.delay.to_string())
            .env("ORCA_LINK_PERF", &settings.perf)
            .stdin(Stdio::piped())
            .stdout(Stdio::piped())
            .stderr(Stdio::piped());
        if let Some(codes) = &plan.codes {
            command.env("ORCA_LINK_GECKO", codes);
        }
        if !settings.stun.trim().is_empty() {
            command.env("ORCA_LINK_STUN", settings.stun.trim());
        }
        if !settings.turn.trim().is_empty() {
            command
                .env("ORCA_LINK_TURN", settings.turn.trim())
                .env("ORCA_LINK_TURN_USER", &settings.turn_user)
                .env("ORCA_LINK_TURN_PASS", &settings.turn_pass);
        }
        #[cfg(windows)]
        {
            use std::os::windows::process::CommandExt;
            const CREATE_NO_WINDOW: u32 = 0x0800_0000;
            command.creation_flags(CREATE_NO_WINDOW);
        }
        let mut child = command
            .spawn()
            .map_err(|e| format!("Couldn't start the emulator {}: {e}", emulator.display()))?;
        let stdout = child.stdout.take().unwrap();
        let stderr = child.stderr.take().unwrap();
        let stdin = Arc::new(Mutex::new(child.stdin.take()));
        let child = Arc::new(Mutex::new(child));
        let log_file = Arc::new(Mutex::new(std::fs::File::create(&log).ok()));

        {
            let log_file = log_file.clone();
            std::thread::spawn(move || {
                for line in BufReader::new(stderr).lines().map_while(Result::ok) {
                    if let Some(file) = log_file.lock().unwrap().as_mut() {
                        let _ = writeln!(file, "{line}");
                    }
                }
            });
        }
        {
            let child = child.clone();
            std::thread::spawn(move || {
                for line in BufReader::new(stdout).lines().map_while(Result::ok) {
                    if let Some(file) = log_file.lock().unwrap().as_mut() {
                        let _ = writeln!(file, "{line}");
                    }
                    if let Some(progress) = line.strip_prefix("orca shaders ") {
                        let mut parts = progress.split_whitespace();
                        if let (Some(done), Some(total)) = (parts.next(), parts.next()) {
                            let _ = events.send(Event::GameStatus(
                                "preparing".into(),
                                format!("{done}/{total}"),
                            ));
                            wake();
                        }
                        continue;
                    }
                    let Some(json) = line.strip_prefix("lk ") else {
                        continue;
                    };
                    let Ok(value) = serde_json::from_str::<serde_json::Value>(json) else {
                        continue;
                    };
                    if let Some(signal) = value.get("signal") {
                        let _ = events.send(Event::GameSignal(signal.clone()));
                    } else if let Some(status) = value.get("status").and_then(|s| s.as_str()) {
                        let detail = value
                            .get("detail")
                            .and_then(|d| d.as_str())
                            .unwrap_or_default()
                            .to_string();
                        let _ = events.send(Event::GameStatus(status.to_string(), detail));
                    }
                    wake();
                }
                let code = child.lock().unwrap().wait().ok().and_then(|s| s.code());
                let _ = events.send(Event::GameExited(code));
                wake();
            });
        }
        Ok(Game { child, stdin, log })
    }

    /// Hands the game a signal from the other player's game.
    pub fn signal(&self, data: &serde_json::Value) {
        let line = format!("lk {}\n", serde_json::json!({ "signal": data }));
        if let Some(stdin) = self.stdin.lock().unwrap().as_mut() {
            let _ = stdin.write_all(line.as_bytes());
            let _ = stdin.flush();
        }
    }

    /// Asks the game to end the match and close, telling the other game why; kills it if it
    /// hasn't closed in a few seconds (still compiling shaders, or hung).
    pub fn stop(&self, reason: &str) {
        let line = format!("lk {}\n", serde_json::json!({ "stop": reason }));
        if let Some(stdin) = self.stdin.lock().unwrap().as_mut() {
            let _ = stdin.write_all(line.as_bytes());
            let _ = stdin.flush();
        }
        let child = self.child.clone();
        std::thread::spawn(move || {
            for _ in 0..50 {
                std::thread::sleep(std::time::Duration::from_millis(100));
                match child.try_lock() {
                    Ok(mut child) => {
                        if !matches!(child.try_wait(), Ok(None)) {
                            return;
                        }
                    }
                    // The exit watcher holds it while it reaps the game: it's closing.
                    Err(_) => return,
                }
            }
            let _ = child.lock().unwrap().kill();
        });
    }
}
