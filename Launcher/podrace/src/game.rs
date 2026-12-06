//! The emulator process for one run (linked, or solo), or one replay: started with the link's
//! settings, its signalling relayed on stdio as "lk" lines (see Source/Core/Core/Rollback/LinkMatch.h and
//! LinkReplay.h).

use std::io::{BufRead, BufReader, Write};
use std::path::{Path, PathBuf};
use std::process::{Child, ChildStdin, Command, Stdio};
use std::sync::mpsc::Sender;
use std::sync::{Arc, Mutex};

use crate::replays;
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
    /// The replay folder to save the run in (replays.rs), with "Save replays" on.
    pub record: Option<PathBuf>,
}

/// A saved run to play back (replays.rs): frames before `start` run unseen and as fast as the
/// machine can, and it closes after `to`.
pub struct ReplayPlan {
    pub path: PathBuf,
    pub seat_names: [String; 2],
    pub start: u32,
    pub to: Option<u32>,
}

/// The two seats' names, port 1 first, from this player's seat and name and their partner's.
pub fn seat_names(seat: u8, me: &str, partner: &str) -> [String; 2] {
    let (me, partner) = (me.trim().to_string(), partner.trim().to_string());
    if seat == 1 {
        [partner, me]
    } else {
        [me, partner]
    }
}

pub enum Launch<'a> {
    Link(&'a LinkPlan),
    /// One player (or two on one adapter) with no link: these Gecko codes, and the replay folder
    /// to record the run in.
    Solo {
        codes: Option<&'a Path>,
        record: Option<&'a Path>,
    },
    Replay(&'a ReplayPlan),
}

/// Which game an event comes from.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Kind {
    Link,
    Solo,
    Replay,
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

/// The high-resolution UI pack (Data/Sys/Textures/GL5E4F), beside the launcher in a release
/// or in the checkout when running a debug build.
pub fn ui_pack_dir() -> Option<PathBuf> {
    let mut dirs = Vec::new();
    if let Some(dir) = std::env::current_exe()
        .ok()
        .and_then(|exe| exe.parent().map(Path::to_path_buf))
    {
        dirs.push(dir.join("Sys/Textures/GL5E4F"));
    }
    if cfg!(debug_assertions) {
        dirs.push(Path::new(env!("CARGO_MANIFEST_DIR")).join("../../Data/Sys/Textures/GL5E4F"));
    }
    dirs.into_iter().find(|dir| dir.is_dir())
}

/// Puts the UI pack where Dolphin loads custom textures, or removes it.
///
/// Dolphin searches `Load/Textures/<game id>` recursively, so the pack stays in its own folder
/// and turning it off does not touch anything else in that game's texture directory.
pub fn sync_ui_pack(enabled: bool, user: &Path) {
    if let Some(src) = ui_pack_dir() {
        let _ = sync_ui_pack_from(enabled, user, &src);
    }
}

fn sync_ui_pack_from(enabled: bool, user: &Path, src: &Path) -> std::io::Result<()> {
    let dest = user.join("Load/Textures/GL5E4F/podrace-ui");
    if !enabled {
        if dest.exists() {
            std::fs::remove_dir_all(&dest)?;
        }
        return Ok(());
    }
    let stamp = pack_stamp(src);
    let stamp_path = dest.join(".stamp");
    if stamp_path.is_file()
        && std::fs::read_to_string(&stamp_path).ok().as_deref() == Some(stamp.as_str())
    {
        return Ok(());
    }
    if dest.exists() {
        std::fs::remove_dir_all(&dest)?;
    }
    std::fs::create_dir_all(&dest)?;
    for entry in std::fs::read_dir(src)? {
        let entry = entry?;
        if entry.file_type()?.is_file() {
            std::fs::copy(entry.path(), dest.join(entry.file_name()))?;
        }
    }
    std::fs::write(stamp_path, stamp)?;
    Ok(())
}

fn pack_stamp(src: &Path) -> String {
    let mut count = 0u64;
    let mut bytes = 0u64;
    if let Ok(entries) = std::fs::read_dir(src) {
        for entry in entries.flatten() {
            if let Ok(meta) = entry.metadata() {
                if meta.is_file() {
                    count += 1;
                    bytes += meta.len();
                }
            }
        }
    }
    format!("{count}:{bytes}")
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
        launch: Launch,
        names: &[String; 2],
        events: Sender<Event>,
        wake: Arc<dyn Fn() + Send + Sync>,
    ) -> Result<Game, String> {
        let disc = settings
            .disc
            .as_ref()
            .ok_or("Choose your game disc first.")?;
        let logs = user.join("Logs");
        let _ = std::fs::create_dir_all(&logs);
        // The UI pack lives under Load/Textures, which Dolphin reads only while HiresTextures is on.
        sync_ui_pack(settings.hd_ui, user);
        let kind = match launch {
            Launch::Link(_) => Kind::Link,
            Launch::Solo { .. } => Kind::Solo,
            Launch::Replay(_) => Kind::Replay,
        };
        let log = logs.join(match kind {
            Kind::Link => "podrace-run.log",
            Kind::Solo => "podrace-solo.log",
            Kind::Replay => "podrace-replay.log",
        });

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
                if kind != Kind::Replay && settings.fullscreen {
                    "True"
                } else {
                    "False"
                }
            ))
            .arg("-C")
            .arg(format!(
                "Graphics.Settings.AspectRatio={}",
                settings.aspect.min(3)
            ))
            .arg("-C")
            .arg(format!(
                "Graphics.Settings.MSAA={}",
                settings.msaa.clamp(1, 8)
            ))
            .arg("-C")
            .arg("Graphics.Settings.SSAA=False")
            .arg("-C")
            .arg(format!(
                "Graphics.Enhancements.MaxAnisotropy={}",
                settings.anisotropy.clamp(-1, 4)
            ))
            .arg("-C")
            .arg(format!(
                "Graphics.Settings.ShaderCompilationMode={}",
                if settings.shader_mode == "async_skip" {
                    3
                } else {
                    2
                }
            ))
            .arg("-C")
            .arg(format!(
                "Graphics.Settings.HiresTextures={}",
                if settings.hd_ui { "True" } else { "False" }
            ))
            .arg("-C")
            .arg(format!(
                "Graphics.Settings.CacheHiresTextures={}",
                if settings.hd_ui { "True" } else { "False" }
            ))
            .arg("-C")
            .arg(format!(
                "Graphics.Settings.EnableGPUTextureDecoding={}",
                if settings.gpu_texture_decoding {
                    "True"
                } else {
                    "False"
                }
            ))
            .arg("-C")
            .arg(format!(
                "Graphics.Settings.CPUCull={}",
                if settings.cpu_cull { "True" } else { "False" }
            ))
            .arg("-C")
            .arg(format!(
                "Graphics.Settings.BackendMultithreading={}",
                if settings.backend_multithreading {
                    "True"
                } else {
                    "False"
                }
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
            // The link's own lines (Orca direct link: the path picked, rebuilds and why, what each
            // link carried), without addresses.
            .arg("-C")
            .arg("Logger.Logs.NETPLAY=True")
            .arg("-e")
            .arg(disc)
            .env("ORCA_SESSION", "1")
            // The names over the players in LEGO Star Wars (Games/Lsw1/Nameplates.h).
            .env("ORCA_NAME_P1", names[0].trim())
            .env("ORCA_NAME_P2", names[1].trim())
            .env(
                "ORCA_NAMEPLATES",
                if settings.nametags { "on" } else { "off" },
            )
            .stdin(Stdio::piped())
            .stdout(Stdio::piped())
            .stderr(Stdio::piped());
        let mut replay_files = None;
        if !matches!(launch, Launch::Replay(_)) {
            command.env("ORCA_LINK_WATCH", replays::WATCH_SPEC);
            if settings.room_timer {
                command.env("ORCA_ROOM_TIMER", replays::room_timer_rules());
            } else {
                command.env_remove("ORCA_ROOM_TIMER");
            }
        }
        match launch {
            Launch::Link(plan) => {
                command
                    .env("ORCA_LINK", "1")
                    .env("ORCA_LINK_SEAT", plan.seat.to_string())
                    .env("ORCA_LINK_ME", &plan.me)
                    .env("ORCA_LINK_PEER", &plan.peer)
                    .env("ORCA_LINK_ROOM", &plan.run)
                    .env("ORCA_LINK_DELAY", plan.delay.to_string())
                    .env("ORCA_LINK_PERF", &settings.perf);
                if let Some(codes) = &plan.codes {
                    command.env("ORCA_LINK_GECKO", codes);
                }
                if let Some(dir) = &plan.record {
                    command
                        .env("ORCA_LINK_RECORD", dir.join(replays::PADS))
                        .env("ORCA_LINK_WATCH_OUT", dir.join(replays::WATCH));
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
            }
            Launch::Solo { codes, record } => {
                command
                    .env("ORCA_SOLO", "1")
                    .env("ORCA_LINK_PERF", &settings.perf);
                if let Some(codes) = codes {
                    command.env("ORCA_LINK_GECKO", codes);
                }
                if let Some(dir) = record {
                    command
                        .env("ORCA_LINK_RECORD", dir.join(replays::PADS))
                        .env("ORCA_LINK_WATCH_OUT", dir.join(replays::WATCH));
                }
            }
            Launch::Replay(plan) => {
                let files = replays::PlaybackFiles::open(&plan.path)
                    .map_err(|error| format!("Couldn't open the replay: {error}"))?;
                command
                    .args(["-C", "Dolphin.Interface.CursorVisibility=1"])
                    .env("ORCA_LINK_REPLAY", &files.pads)
                    .env("ORCA_LINK_REPLAY_START", plan.start.to_string())
                    .env("ORCA_LINK_REPLAY_FROM", plan.start.to_string());
                if let Some(to) = plan.to {
                    command.env("ORCA_LINK_REPLAY_TO", to.to_string());
                }
                if let Some(codes) = &files.codes {
                    command.env("ORCA_LINK_GECKO", codes);
                }
                replay_files = Some(files);
            }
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
                                kind,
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
                    if let Some(signal) = value.get("signal").filter(|_| kind == Kind::Link) {
                        let _ = events.send(Event::GameSignal(signal.clone()));
                    } else if let Some(status) = value.get("status").and_then(|s| s.as_str()) {
                        let detail = value
                            .get("detail")
                            .and_then(|d| d.as_str())
                            .unwrap_or_default()
                            .to_string();
                        let _ = events.send(Event::GameStatus(kind, status.to_string(), detail));
                    }
                    wake();
                }
                let code = child.lock().unwrap().wait().ok().and_then(|s| s.code());
                drop(replay_files);
                let _ = events.send(Event::GameExited(kind, code));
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

    /// Closes the game now: a replay has nothing to tell anyone first.
    pub fn kill(&self) {
        if let Ok(mut child) = self.child.try_lock() {
            let _ = child.kill();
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

#[cfg(test)]
mod tests {
    use super::seat_names;

    #[test]
    fn ui_pack_installs_and_removes() {
        let root = std::env::temp_dir().join(format!("podrace-ui-pack-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        let src = root.join("src");
        let user = root.join("user");
        std::fs::create_dir_all(&src).unwrap();
        std::fs::write(src.join("tex1_32x32_abc_14.png"), b"png").unwrap();
        super::sync_ui_pack_from(true, &user, &src).unwrap();
        let installed = user.join("Load/Textures/GL5E4F/podrace-ui/tex1_32x32_abc_14.png");
        assert_eq!(std::fs::read(&installed).unwrap(), b"png");
        // A second install with the same files leaves the copy in place.
        super::sync_ui_pack_from(true, &user, &src).unwrap();
        assert!(installed.is_file());
        super::sync_ui_pack_from(false, &user, &src).unwrap();
        assert!(!installed.exists());
        let _ = std::fs::remove_dir_all(&root);
    }

    #[test]
    fn seat_names_put_port_one_first() {
        assert_eq!(seat_names(0, " Ada ", "Bo"), ["Ada", "Bo"]);
        assert_eq!(seat_names(1, "Ada", "Bo"), ["Bo", "Ada"]);
        assert_eq!(seat_names(0, "Ada", ""), ["Ada", ""]);
    }
}
