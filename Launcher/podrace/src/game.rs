//! The emulator process for one run (linked, or solo), or one replay: started with the link's
//! settings, its signalling relayed on stdio as "lk" lines (see Source/Core/Core/Rollback/LinkMatch.h and
//! LinkReplay.h).

use std::io::{BufRead, BufReader, Write};
use std::path::{Path, PathBuf};
use std::process::{Child, ChildStdin, Command, Stdio};
use std::sync::mpsc::Sender;
use std::sync::{Arc, Mutex};
use std::time::Duration;

use crate::replays;
use crate::settings::Settings;
use crate::Event;

pub struct LinkPlan {
    /// The launcher's run generation; this game's events carry it so a late exit from an
    /// earlier run can't end a newer one.
    pub generation: u64,
    pub seat: u8,
    pub me: String,
    pub peer: String,
    pub run: String,
    pub delay: u8,
    /// Shared co-op rollback toggles for this run (host-controlled when synced).
    pub pause_rollback_on_dropout: bool,
    pub dual_core: bool,
    pub fast_loads: bool,
    /// The names over the players (the host's choice when synced).
    pub nametags: bool,
    /// The Gecko codes both players agreed on (codes.rs), if any are on.
    pub codes: Option<PathBuf>,
    /// The list of the mods that both players run (gc_mods.rs), if any are on.
    pub mods: Option<PathBuf>,
    /// The replay file to save the run in (replays.rs), with "Save replays" on.
    pub record: Option<PathBuf>,
    /// Spectator mode (ORCA_LINK_SPECTATE): seat 0 plays ports 1 and 2, seat 1 watches.
    pub spectate: bool,
}

/// A saved full-run replay to play back (replays.rs).
pub struct ReplayPlan {
    pub path: PathBuf,
    pub seat_names: [String; 2],
    pub dual_core: bool,
    pub fast_loads: bool,
    /// Whether its Fast loads are the ones runs have now (replays::Meta::quick_loads).
    pub quick_loads: bool,
    /// Whether the run was recorded with the names over the players.
    pub nametags: bool,
    /// The list of the mods it was recorded with (gc_mods.rs), if any were on.
    pub mods: Option<PathBuf>,
    /// Optional starting frame (ORCA_LINK_REPLAY_FROM).
    pub from_frame: u32,
}

/// Maps the launcher's `link_stats` setting to Orca's `ORCA_UX_STATS` value (Overlay.cpp).
fn ux_stats_env(mode: &str) -> Option<&'static str> {
    match mode {
        "ping" => Some("1"),
        "full" => Some("2"),
        _ => None,
    }
}

/// The most characters of a name the game shows, as the room servers cut them.
const NAME_CHARS: usize = 24;

/// A name as the rooms carry it: trimmed and cut to `NAME_CHARS` characters. This player's own
/// name never passes through a room, so it is cut here the same way.
fn room_name(name: &str) -> String {
    name.trim()
        .chars()
        .take(NAME_CHARS)
        .collect::<String>()
        .trim_end()
        .to_string()
}

/// The two seats' names, port 1 first, from this player's seat and name and their partner's.
pub fn seat_names(seat: u8, me: &str, partner: &str) -> [String; 2] {
    let (me, partner) = (room_name(me), room_name(partner));
    if seat == 1 {
        [partner, me]
    } else {
        [me, partner]
    }
}

/// Spectator mode: the host plays both ports, so port 2 gets no name of its own.
pub fn spectate_names(host: &str) -> [String; 2] {
    [room_name(host), String::new()]
}

pub enum Launch<'a> {
    Link(&'a LinkPlan),
    /// One player (or two on one adapter) with no link: these Gecko codes and mods, the replay file
    /// to record the run in, and whether to skip emulated disc timing.
    Solo {
        codes: Option<&'a Path>,
        mods: Option<&'a Path>,
        record: Option<&'a Path>,
        fast_loads: bool,
    },
    Replay(&'a ReplayPlan),
}

/// Which game an event comes from.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Kind {
    /// A room run, tagged with its run generation.
    Link(u64),
    Solo,
    Replay,
}

/// How the detail of a game that couldn't run its mods begins. What follows is why.
pub const MODS_FAILED: &str = "the emulator couldn't start the mods. ";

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

/// The debugging logs Settings → Debug logs turns on (Settings::debug_logs), off by default:
/// warnings and info lines (the log otherwise keeps notices and errors) from the JIT, the CPU,
/// the core and the boot, the guest's own prints until its first frame (Orca/BootLogs.h), the
/// JIT code log (Rollback/Diag.h) in a file beside the run's log, the JIT warm-up's per-frame
/// lines with what it found in RAM (Orca/JitWarm.cpp), and every ICE line of the link
/// (Orca/Session/DirectLink.cpp). Off, the variables are cleared so a shell's own can't leak in.
fn debug_logs(command: &mut Command, settings: &Settings, log: &Path) {
    const VARS: [&str; 3] = ["YG_JITCODE_LOG", "ORCA_JITWARM_LOG", "ORCA_DIRECT_ICE_LOG"];
    if !settings.debug_logs {
        for var in VARS {
            command.env_remove(var);
        }
        return;
    }
    command.arg("-C").arg("Logger.Options.Verbosity=4");
    for name in ["JIT", "PowerPC", "CORE", "BOOT", "OSREPORT", "OSREPORT_HLE"] {
        command.arg("-C").arg(format!("Logger.Logs.{name}=True"));
    }
    command
        .env(VARS[0], log.with_extension("jitcode.log"))
        .env(VARS[1], "2")
        .env(VARS[2], "1");
}

fn emulator_command(emulator: &Path, settings: &Settings, user: &Path, fullscreen: bool) -> Command {
    let mut command = Command::new(emulator);
    command
        .env("PODRACE_LAUNCHER_CONFIG", "1")
        .env_remove("ORCA_GAME_MODS")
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
            if fullscreen { "True" } else { "False" }
        ))
        .arg("-C")
        .arg(format!(
            "Dolphin.Input.BackgroundInput={}",
            if settings.background_input { "True" } else { "False" }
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
            if settings.shader_mode == "async_skip" { 3 } else { 2 }
        ))
        .arg("-C")
        .arg(format!(
            "Graphics.Settings.EnableGPUTextureDecoding={}",
            if settings.gpu_texture_decoding { "True" } else { "False" }
        ))
        .arg("-C")
        .arg(format!(
            "Graphics.Settings.CPUCull={}",
            if settings.cpu_cull { "True" } else { "False" }
        ))
        .arg("-C")
        .arg(format!(
            "Graphics.Settings.BackendMultithreading={}",
            if settings.backend_multithreading { "True" } else { "False" }
        ))
        .arg("-C")
        .arg(format!("Dolphin.DSP.Volume={}", settings.volume.min(100)))
        .arg("-C")
        .arg(format!(
            "Dolphin.Interface.OnScreenDisplayMessages={}",
            if settings.osd { "True" } else { "False" }
        ));
    command
}

/// Opens the settings window with the same launcher-owned options as a run.
pub fn open_dolphin(
    dolphin: &Path,
    settings: &Settings,
    user: &Path,
    dual_core: bool,
    fast_loads: bool,
) -> std::io::Result<Child> {
    std::fs::create_dir_all(user)?;
    emulator_command(dolphin, settings, user, settings.fullscreen)
        .arg("-C")
        .arg(format!("Dolphin.Core.CPUThread={dual_core}"))
        .arg("-C")
        .arg(format!("Dolphin.Core.FastDiscSpeed={fast_loads}"))
        .env_remove("ORCA_SESSION")
        .env_remove("PODRACE_FAST_LOADS")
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
        // 0.2.10 installed a texture pack here; Podrace no longer ships one.
        let _ = std::fs::remove_dir_all(user.join("Load/Textures/GL5E4F/podrace-ui"));
        // Synced game memory holds the switch, so a link and a replay take the run's own.
        let nametags = match &launch {
            Launch::Link(plan) => plan.nametags,
            Launch::Solo { .. } => settings.nametags,
            Launch::Replay(plan) => plan.nametags,
        };
        let kind = match launch {
            Launch::Link(plan) => Kind::Link(plan.generation),
            Launch::Solo { .. } => Kind::Solo,
            Launch::Replay(_) => Kind::Replay,
        };
        let log = logs.join(match kind {
            Kind::Link(_) => "podrace-run.log",
            Kind::Solo => "podrace-solo.log",
            Kind::Replay => "podrace-replay.log",
        });

        let mut command = emulator_command(
            emulator,
            settings,
            user,
            settings.fullscreen && kind != Kind::Replay,
        );
        command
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
            .env("ORCA_NAMEPLATES", if nametags { "on" } else { "off" })
            .env_remove("ORCA_UX_STATS")
            .env_remove("ORCA_LINK_PARK")
            .env_remove("ORCA_LINK_SPECTATE")
            .env_remove("YG_DUAL_CORE")
            .env_remove("PODRACE_FAST_LOADS")
            .env_remove("ORCA_LINK_WATCH")
            .env_remove("ORCA_LINK_WATCH_OUT")
            .env_remove("ORCA_LINK_RECORD")
            .env_remove("ORCA_LINK_REPLAY")
            .stdin(Stdio::piped())
            .stdout(Stdio::piped())
            .stderr(Stdio::piped());
        debug_logs(&mut command, settings, &log);
        let mods = match &launch {
            Launch::Link(plan) => plan.mods.as_deref(),
            Launch::Solo { mods, .. } => *mods,
            Launch::Replay(plan) => plan.mods.as_deref(),
        };
        if let Some(list) = mods {
            command.env("ORCA_GAME_MODS", list);
        }
        let mut replay_files = None;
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
                if let Some(stats) = ux_stats_env(&settings.link_stats) {
                    command.env("ORCA_UX_STATS", stats);
                }
                if plan.spectate {
                    command.env("ORCA_LINK_SPECTATE", "1");
                } else if plan.pause_rollback_on_dropout {
                    command.env("ORCA_LINK_PARK", "1");
                }
                if plan.fast_loads {
                    command.env("PODRACE_FAST_LOADS", "2");
                }
                if plan.dual_core {
                    command.env("YG_DUAL_CORE", "1");
                }
                if let Some(codes) = &plan.codes {
                    command.env("ORCA_LINK_GECKO", codes);
                }
                if let Some(path) = &plan.record {
                    command.env("ORCA_LINK_RECORD", path);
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
            Launch::Solo {
                codes,
                record,
                fast_loads,
                ..
            } => {
                command
                    .env("ORCA_SOLO", "1")
                    .env("ORCA_LINK_PERF", &settings.perf);
                if fast_loads {
                    command.env("PODRACE_FAST_LOADS", "2");
                }
                if settings.dual_core {
                    command.env("YG_DUAL_CORE", "1");
                }
                if let Some(codes) = codes {
                    command.env("ORCA_LINK_GECKO", codes);
                }
                if let Some(path) = record {
                    command.env("ORCA_LINK_RECORD", path);
                }
            }
            Launch::Replay(plan) => {
                let files = replays::PlaybackFiles::open(&plan.path)
                    .map_err(|error| format!("Couldn't open the replay: {error}"))?;
                command
                    .args(["-C", "Dolphin.Interface.CursorVisibility=1"])
                    .env("ORCA_LINK_REPLAY", &files.pads);
                if plan.from_frame > 0 {
                    command.env("ORCA_LINK_REPLAY_FROM", plan.from_frame.to_string());
                }
                if let Some(codes) = &files.codes {
                    command.env("ORCA_LINK_GECKO", codes);
                }
                if plan.fast_loads {
                    // 1 is Fast loads as they were in recordings before QUICK_LOADS_COMPAT.
                    let mode = if plan.quick_loads { "2" } else { "1" };
                    command.env("PODRACE_FAST_LOADS", mode);
                }
                if plan.dual_core {
                    command.env("YG_DUAL_CORE", "1");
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
                    let message = if let Some(json) = line.strip_prefix("lk ") {
                        let Ok(value) = serde_json::from_str::<serde_json::Value>(json) else {
                            continue;
                        };
                        if let Some(signal) = value.get("signal") {
                            // ICE descriptions and candidates carry addresses and session keys.
                            if let Kind::Link(generation) = kind {
                                let _ = events.send(Event::GameSignal(generation, signal.clone()));
                                wake();
                            }
                            continue;
                        }
                        Some(value)
                    } else {
                        None
                    };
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
                    // The emulator checks the mods before the game starts, and stops if it can't run one.
                    if let Some(why) = line.strip_prefix("orca error mods ") {
                        let detail = format!("{MODS_FAILED}{}", why.trim_end_matches('.'));
                        let _ = events.send(Event::GameStatus(kind, "ended".into(), detail));
                        wake();
                        continue;
                    }
                    let Some(value) = message else {
                        continue;
                    };
                    if let Some(status) = value.get("status").and_then(|s| s.as_str()) {
                        let detail = value
                            .get("detail")
                            .and_then(|d| d.as_str())
                            .unwrap_or_default()
                            .to_string();
                        let _ = events.send(Event::GameStatus(kind, status.to_string(), detail));
                    }
                    if let Some(replay) = value.get("replay").and_then(|r| r.as_str()) {
                        let _ = events.send(Event::GameReplay(kind, PathBuf::from(replay)));
                    }
                    wake();
                }
                // EOF can arrive before the process exits. Leave the child available to Stop
                // and Kill while waiting for it to finish.
                let code = loop {
                    let status = child.lock().unwrap().try_wait();
                    match status {
                        Ok(None) => std::thread::sleep(Duration::from_millis(100)),
                        Ok(Some(status)) => break status.code(),
                        Err(_) => break None,
                    }
                };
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
        let _ = self.child.lock().unwrap().kill();
    }

    /// Asks the game to end the match and close, telling the other game why; kills it if it
    /// hasn't closed in a few seconds (still compiling shaders, or hung).
    pub fn stop(&self, reason: &str) {
        self.stop_with_sleep(reason, std::thread::sleep);
    }

    fn stop_with_sleep(&self, reason: &str, sleep: impl Fn(Duration) + Send + 'static) {
        let line = format!("lk {}\n", serde_json::json!({ "stop": reason }));
        if let Some(stdin) = self.stdin.lock().unwrap().as_mut() {
            let _ = stdin.write_all(line.as_bytes());
            let _ = stdin.flush();
        }
        let child = self.child.clone();
        std::thread::spawn(move || {
            for _ in 0..50 {
                sleep(Duration::from_millis(100));
                if !matches!(child.lock().unwrap().try_wait(), Ok(None)) {
                    return;
                }
            }
            let _ = child.lock().unwrap().kill();
        });
    }
}

#[cfg(test)]
mod tests {
    use super::{seat_names, spectate_names, ux_stats_env};

    #[test]
    fn seat_names_put_port_one_first() {
        assert_eq!(seat_names(0, " Ada ", "Bo"), ["Ada", "Bo"]);
        assert_eq!(seat_names(1, "Ada", "Bo"), ["Bo", "Ada"]);
        assert_eq!(seat_names(0, "Ada", ""), ["Ada", ""]);
        assert_eq!(spectate_names(" Ada "), ["Ada", ""]);
        // Cut to 24 characters like the room servers, on both peers alike.
        let long = "\u{e9}".repeat(30);
        assert_eq!(seat_names(0, &long, "Bo")[0], "\u{e9}".repeat(24));
        assert_eq!(seat_names(0, &format!("{} x", "a".repeat(23)), "Bo")[0], "a".repeat(23));
    }

    #[test]
    fn ux_stats_env_maps_modes() {
        assert_eq!(ux_stats_env("off"), None);
        assert_eq!(ux_stats_env("ping"), Some("1"));
        assert_eq!(ux_stats_env("full"), Some("2"));
        assert_eq!(ux_stats_env("unknown"), None);
    }

    #[cfg(unix)]
    #[test]
    fn stop_reaps_emulator_that_closes_stdout_before_exiting() {
        use std::os::unix::fs::PermissionsExt;
        use std::sync::{mpsc, Arc};
        use std::time::Duration;

        use super::{Game, Kind, Launch};
        use crate::settings::Settings;
        use crate::Event;

        let root =
            std::env::temp_dir().join(format!("podrace-game-stop-test-{}", std::process::id()));
        std::fs::create_dir_all(&root).unwrap();
        let fake_emu = root.join("fake-emu.sh");
        std::fs::write(
            &fake_emu,
            "#!/bin/sh\nexec 1>&-\nprintf 'stdout closed\\n' >&2\nexec sleep 9\n",
        )
        .unwrap();
        std::fs::set_permissions(&fake_emu, std::fs::Permissions::from_mode(0o755)).unwrap();
        let settings = Settings {
            disc: Some(root.join("game.rvz")),
            ..Settings::default()
        };
        let (tx, rx) = mpsc::channel();
        let game = Game::start(
            &fake_emu,
            &settings,
            &root,
            Launch::Solo {
                codes: None,
                mods: None,
                record: None,
                fast_loads: false,
            },
            &["P1".into(), String::new()],
            tx,
            Arc::new(|| {}),
        )
        .unwrap();
        let start = std::time::Instant::now();
        while !std::fs::read_to_string(&game.log).unwrap().contains("stdout closed") {
            assert!(start.elapsed() < Duration::from_secs(2));
            std::thread::sleep(Duration::from_millis(10));
        }
        // Check the full grace period without making the hung child wait it out.
        let (ticks, waits) = mpsc::channel();
        game.stop_with_sleep("stopped", move |duration| ticks.send(duration).unwrap());
        let result = rx.recv_timeout(Duration::from_secs(7));
        std::fs::remove_dir_all(root).unwrap();
        assert!(matches!(result, Ok(Event::GameExited(Kind::Solo, None))));
        assert!(waits.try_iter().eq([Duration::from_millis(100); 50]));
    }

    #[cfg(unix)]
    #[test]
    fn debug_logs_turn_on_only_when_set() {
        use super::debug_logs;
        use crate::settings::Settings;
        use std::path::Path;
        use std::process::Command;
        let log = Path::new("/u/Logs/podrace-run.log");
        let env = |command: &Command, key: &str| {
            command
                .get_envs()
                .find(|(k, _)| *k == key)
                .map(|(_, v)| v.map(|v| v.to_string_lossy().into_owned()))
        };
        let mut settings = Settings::default();
        let mut off = Command::new("x");
        debug_logs(&mut off, &settings, log);
        assert_eq!(off.get_args().count(), 0);
        assert_eq!(
            env(&off, "YG_JITCODE_LOG"),
            Some(None),
            "a shell's own is cleared"
        );

        settings.debug_logs = true;
        let mut on = Command::new("x");
        debug_logs(&mut on, &settings, log);
        let args: Vec<_> = on
            .get_args()
            .map(|a| a.to_string_lossy().into_owned())
            .collect();
        assert!(args.contains(&"Logger.Options.Verbosity=4".into()));
        assert!(args.contains(&"Logger.Logs.JIT=True".into()));
        assert_eq!(
            env(&on, "YG_JITCODE_LOG"),
            Some(Some("/u/Logs/podrace-run.jitcode.log".into()))
        );
        assert_eq!(env(&on, "ORCA_JITWARM_LOG"), Some(Some("2".into())));
        assert_eq!(env(&on, "ORCA_DIRECT_ICE_LOG"), Some(Some("1".into())));
    }

    // The fake emulator is a shell script.
    #[cfg(unix)]
    #[test]
    fn game_start_passes_ux_env_and_forwards_signalling_without_logging_it() {
        use std::os::unix::fs::PermissionsExt;
        use std::sync::{mpsc, Arc};
        use std::time::{Duration, SystemTime, UNIX_EPOCH};

        use super::{open_dolphin, Game, Launch, LinkPlan, ReplayPlan};
        use crate::replays;
        use crate::settings::Settings;
        use crate::Event;

        let uniq = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap()
            .as_nanos();
        let root = std::env::temp_dir().join(format!(
            "podrace-game-env-test-{}-{uniq}",
            std::process::id()
        ));
        let user = root.join("User");
        std::fs::create_dir_all(&user).unwrap();
        let fake_emu = root.join("fake-emu.sh");
        std::fs::write(
            &fake_emu,
            "#!/bin/sh\nprintf '%s\\n' \"$PODRACE_LAUNCHER_CONFIG\" \"$@\" > \"$2/args\"\nprintf 'STATS=%s\\nPERF=%s\\nPARK=%s\\nDUAL=%s\\nSPECTATE=%s\\nFAST=%s\\nTAGS=%s\\nMODS=%s\\n' \"${ORCA_UX_STATS-unset}\" \"${ORCA_LINK_PERF-unset}\" \"${ORCA_LINK_PARK-unset}\" \"${YG_DUAL_CORE-unset}\" \"${ORCA_LINK_SPECTATE-unset}\" \"${PODRACE_FAST_LOADS-unset}\" \"${ORCA_NAMEPLATES-unset}\" \"${ORCA_GAME_MODS-unset}\"\nif [ \"$ORCA_LINK\" = 1 ]; then\nprintf '%s\\n' 'lk {\"signal\":{\"key\":\"test-key\"}}' 'lk {\"status\":\"playing\"}'\nfi\n",
        )
        .unwrap();
        std::fs::set_permissions(&fake_emu, std::fs::Permissions::from_mode(0o755)).unwrap();
        let fake_disc = root.join("game.rvz");
        std::fs::write(&fake_disc, b"").unwrap();

        let run = |settings: &Settings, launch: Launch| -> String {
            let is_link = matches!(launch, Launch::Link(_));
            let (tx, rx) = mpsc::channel();
            let game = Game::start(
                &fake_emu,
                settings,
                &user,
                launch,
                &["P1".into(), "P2".into()],
                tx,
                Arc::new(|| {}),
            )
            .unwrap();
            let mut signal = None;
            loop {
                match rx.recv_timeout(Duration::from_secs(5)).unwrap() {
                    Event::GameExited(_, _) => break,
                    Event::GameSignal(_, data) => signal = Some(data),
                    _ => {}
                }
            }
            let log = std::fs::read_to_string(&game.log).unwrap();
            if is_link {
                assert_eq!(signal, Some(serde_json::json!({"key": "test-key"})));
                assert!(log.contains(r#"lk {"status":"playing"}"#));
                assert!(!log.contains("test-key"));
            }
            log
        };

        let mut plan = LinkPlan {
            generation: 1,
            seat: 0,
            me: "p1".into(),
            peer: "p2".into(),
            run: "ABCD".into(),
            delay: 0,
            pause_rollback_on_dropout: true,
            dual_core: false,
            fast_loads: false,
            nametags: false,
            codes: None,
            mods: None,
            record: None,
            spectate: false,
        };

        let list = user.join("run mods.txt");
        let with_mods = format!("MODS={}\n", list.display());

        // Default: ping on ("1"), frame meter off ("off"), dropout parking on ("1").
        let mut settings = Settings::default();
        settings.disc = Some(fake_disc.clone());
        let out = run(&settings, Launch::Link(&plan));
        assert!(out.contains("STATS=1\n"), "got:\n{out}");
        assert!(out.contains("PERF=off\n"), "got:\n{out}");
        assert!(out.contains("PARK=1\n"), "got:\n{out}");
        assert!(out.contains("FAST=unset\n"), "got:\n{out}");
        assert!(out.contains("DUAL=unset\n"), "got:\n{out}");
        assert!(out.contains("TAGS=off\n"), "got:\n{out}");

        assert!(out.contains("MODS=unset\n"), "got:\n{out}");
        plan.mods = Some(list.clone());
        assert!(run(&settings, Launch::Link(&plan)).contains(&with_mods));
        plan.mods = None;

        // LinkPlan's room settings win over local Settings (e.g. guest running host's room settings).
        settings.link_stats = "full".into();
        settings.perf = "fps".into();
        settings.pause_rollback_on_dropout = false;
        settings.dual_core = false;
        settings.nametags = false;
        plan.pause_rollback_on_dropout = true;
        plan.nametags = true;
        plan.dual_core = true;
        plan.fast_loads = true;
        let out = run(&settings, Launch::Link(&plan));
        assert!(out.contains("STATS=2\n"), "got:\n{out}");
        assert!(out.contains("PERF=fps\n"), "got:\n{out}");
        assert!(out.contains("PARK=1\n"), "got:\n{out}");
        assert!(out.contains("FAST=2\n"), "got:\n{out}");
        assert!(out.contains("DUAL=1\n"), "got:\n{out}");
        assert!(out.contains("TAGS=on\n"), "got:\n{out}");
        plan.nametags = false;

        // Off removes ORCA_UX_STATS; LinkPlan off removes PARK and DUAL even if local Settings are on.
        settings.link_stats = "off".into();
        settings.pause_rollback_on_dropout = true;
        settings.dual_core = true;
        plan.pause_rollback_on_dropout = false;
        plan.dual_core = false;
        plan.fast_loads = false;
        let out = run(&settings, Launch::Link(&plan));
        assert!(out.contains("STATS=unset\n"), "got:\n{out}");
        assert!(out.contains("PARK=unset\n"), "got:\n{out}");
        assert!(out.contains("FAST=unset\n"), "got:\n{out}");
        assert!(out.contains("DUAL=unset\n"), "got:\n{out}");
        assert!(out.contains("SPECTATE=unset\n"), "got:\n{out}");

        // Spectator mode sets ORCA_LINK_SPECTATE and drops dropout parking, which needs a session.
        plan.spectate = true;
        plan.pause_rollback_on_dropout = true;
        let out = run(&settings, Launch::Link(&plan));
        assert!(out.contains("SPECTATE=1\n"), "got:\n{out}");
        assert!(out.contains("PARK=unset\n"), "got:\n{out}");
        plan.spectate = false;
        plan.pause_rollback_on_dropout = false;

        // Solo never sets ORCA_UX_STATS or ORCA_LINK_PARK even when both are enabled,
        // and follows settings.dual_core and the solo fast_loads toggle.
        settings.link_stats = "ping".into();
        settings.pause_rollback_on_dropout = true;
        settings.dual_core = true;
        let out = run(
            &settings,
            Launch::Solo {
                codes: None,
                mods: None,
                record: None,
                fast_loads: false,
            },
        );
        assert!(out.contains("STATS=unset\n"), "got:\n{out}");
        assert!(out.contains("PERF=fps\n"), "got:\n{out}");
        assert!(out.contains("PARK=unset\n"), "got:\n{out}");
        assert!(out.contains("FAST=unset\n"), "got:\n{out}");
        assert!(out.contains("DUAL=1\n"), "got:\n{out}");
        // Solo has no room, so this player's own switch decides.
        assert!(out.contains("TAGS=off\n"), "got:\n{out}");

        let out = run(
            &settings,
            Launch::Solo {
                codes: None,
                mods: Some(&list),
                record: None,
                fast_loads: true,
            },
        );
        assert!(out.contains("STATS=unset\n"), "got:\n{out}");
        assert!(out.contains("PERF=fps\n"), "got:\n{out}");
        assert!(out.contains("PARK=unset\n"), "got:\n{out}");
        assert!(out.contains("FAST=2\n"), "got:\n{out}");
        assert!(out.contains("DUAL=1\n"), "got:\n{out}");

        assert!(out.contains(&with_mods), "got:\n{out}");

        // Replay follows ReplayPlan::dual_core, not the user's current Settings::dual_core.
        let replay_path = replays::create(&root, &replays::Meta::default(), None).unwrap();
        let replay_sc = ReplayPlan {
            path: replay_path.clone(),
            seat_names: ["P1".into(), "P2".into()],
            dual_core: false,
            fast_loads: false,
            quick_loads: true,
            nametags: true,
            mods: Some(list.clone()),
            from_frame: 0,
        };
        let out = run(&settings, Launch::Replay(&replay_sc));
        assert!(out.contains(&with_mods), "got:\n{out}");
        assert!(out.contains("TAGS=on\n"), "got:\n{out}");
        assert!(out.contains("FAST=unset\n"), "got:\n{out}");
        assert!(out.contains("DUAL=unset\n"), "got:\n{out}");

        settings.dual_core = false;
        let replay_dc = ReplayPlan {
            dual_core: true,
            fast_loads: true,
            ..replay_sc
        };
        let out = run(&settings, Launch::Replay(&replay_dc));
        assert!(out.contains("FAST=2\n"), "got:\n{out}");
        // A recording from before quick loads keeps the load times it was made with.
        let replay_old = ReplayPlan {
            quick_loads: false,
            ..replay_dc
        };
        let out = run(&settings, Launch::Replay(&replay_old));
        assert!(out.contains("FAST=1\n"), "got:\n{out}");
        assert!(out.contains("DUAL=1\n"), "got:\n{out}");

        settings.resolution = 3;
        settings.volume = 61;
        settings.backend = "OGL".into();
        run(&settings, Launch::Link(&plan));
        let run_args = std::fs::read_to_string(user.join("args")).unwrap();
        assert!(open_dolphin(&fake_emu, &settings, &user, true, true)
            .unwrap()
            .wait()
            .unwrap()
            .success());
        let gui_args = std::fs::read_to_string(user.join("args")).unwrap();
        for args in [&run_args, &gui_args] {
            assert!(args.starts_with("1\n"), "got:\n{args}");
            assert!(args.contains("-v\nOGL\n"), "got:\n{args}");
            assert!(args.contains("Graphics.Settings.InternalResolution=3\n"), "got:\n{args}");
            assert!(args.contains("Dolphin.DSP.Volume=61\n"), "got:\n{args}");
        }
        assert!(gui_args.contains("Dolphin.Core.CPUThread=true\n"));
        assert!(gui_args.contains("Dolphin.Core.FastDiscSpeed=true\n"));
        assert!(!gui_args.contains("\n-e\n"));

        let _ = std::fs::remove_dir_all(&root);
    }
}
