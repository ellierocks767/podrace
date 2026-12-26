use std::path::{Path, PathBuf};

use serde::{Deserialize, Serialize};

use crate::RoomMode;

#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct Settings {
    pub name: String,
    pub disc: Option<PathBuf>,
    /// The room server, ws:// or wss://.
    pub server: String,
    /// Input delay in frames when hosting: 0 is Auto (each game adapts it to the link). A new key, so
    /// the fixed 2 saved by earlier releases doesn't hold over Auto.
    #[serde(rename = "input_delay")]
    pub delay: u8,
    /// Dolphin's video backend name ("Vulkan", "OGL", "D3D11", "D3D12", "Metal").
    pub backend: String,
    /// Internal resolution multiplier (1 = native 640x480).
    pub resolution: u8,
    pub fullscreen: bool,
    /// Dolphin's BackgroundInput: the game reads the controller while its window is behind another,
    /// such as a stream or a chat. On, as runners asked.
    pub background_input: bool,
    /// The in-game connection overlay (ORCA_UX_STATS): "off", "ping" or "full".
    pub link_stats: String,
    /// The in-game frame meter: "off", "fps" or "detailed".
    pub perf: String,
    /// The emulator, when not beside the launcher.
    pub emulator: Option<PathBuf>,
    pub stun: String,
    pub turn: String,
    pub turn_user: String,
    pub turn_pass: String,
    /// Port of the room server this launcher can host itself.
    pub host_port: u16,
    /// Dolphin's AspectRatio: 0 auto, 1 16:9, 2 4:3, 3 stretch to the window.
    pub aspect: u8,
    /// Multisampling: 1 (off), 2, 4 or 8 samples.
    pub msaa: u8,
    /// Anisotropic filtering as Dolphin's MaxAnisotropy: -1 the game's, 0..=4 for 1x..16x.
    pub anisotropy: i8,
    /// 0..=100.
    pub volume: u8,
    /// Dolphin's on-screen messages (the link's status, the frame meter's notes).
    pub osd: bool,
    /// The players' names over their characters in LEGO Star Wars (ORCA_NAMEPLATES).
    pub nametags: bool,
    /// Save each co-op run, of either game, to watch again (replays.rs).
    pub save_replays: bool,
    /// Save solo GameCube runs too. Unset follows `save_replays`, which used to cover both.
    pub gc_record_solo: Option<bool>,
    /// Look for a newer release when Podrace opens, and install it (update.rs).
    pub check_updates: bool,
    /// Take beta releases too: every change as soon as it's built, before it's promoted to the
    /// stable release everyone else gets (update.rs).
    pub beta_updates: bool,
    /// Shader compilation mode: "async_uber" (Hybrid Ubershaders) or "async_skip" (Skip Drawing).
    pub shader_mode: String,
    /// Decode GameCube textures on the GPU instead of the CPU.
    pub gpu_texture_decoding: bool,
    /// Cull off-screen draws on the CPU before handing them to the graphics backend.
    pub cpu_cull: bool,
    /// Let the graphics backend record commands on a worker thread.
    pub backend_multithreading: bool,
    /// Pause rollback snapshots/stalls while one LSW1 player is dropped out (ORCA_LINK_PARK).
    pub pause_rollback_on_dropout: bool,
    /// Run the GPU thread separately during rollback (YG_DUAL_CORE=1). Both players must match.
    pub dual_core: bool,
    /// Send the shaders this player's game compiled to the shared lists (shaders.rs). None until
    /// asked, after the first run.
    pub share_shaders: Option<bool>,
    /// Turn on the emulator's debugging logs (game.rs debug_logs): more log categories at info
    /// level, the JIT code and JIT warm-up logs, and every ICE line of the link. Off by default.
    pub debug_logs: bool,
    /// The PC version's install (pc.rs): its folder, or LegoStarwars.exe itself.
    pub pc_game: Option<PathBuf>,
    pub pc_windowed: bool,
    /// Ids of the PC game's mods that are on (mods.rs), also ones this Podrace doesn't have. In a
    /// room the host's decide what changes the game.
    pub pc_mods: Vec<String>,
    /// The same for the GameCube game, where the host's decide all of them.
    pub gc_mods: Vec<String>,
    /// The Baby menu, from before `pc_mods`: `load` moves it there.
    #[serde(skip_serializing)]
    pub pc_baby_menu: bool,
    /// Save solo PC runs as replays. Off by default: the opening movies don't play while
    /// recording.
    pub pc_record_solo: bool,
    /// In a linked PC run, the game's FPS readout shows the round trip to the partner instead
    /// (PODRACE_PC_SHOW_PING). Each player's own choice.
    pub pc_show_ping: bool,
    /// The game every page is about: the PC version, not the GameCube one.
    pub play_pc: bool,
    pub pc_players: [crate::pc_input::Player; 2],
    pub pc_resolution: Option<(u16, u16)>,
    /// The PC game's refresh rate in fullscreen on Windows (pc::Display::refresh).
    pub pc_refresh: Option<u16>,
    /// Fullscreen never tears (pc::Display::vsync). On by default on Windows only. Linux had no
    /// such choice while it saved this as true, so there it has its own name.
    #[cfg_attr(not(windows), serde(rename = "pc_vsync_linux"))]
    pub pc_vsync: bool,
}

/// The room server Podrace uses when none is set: a free Cloudflare Worker (Launcher/cloudflare).
pub const DEFAULT_SERVER: &str = "podrace.podrace-room-server.workers.dev";

impl Default for Settings {
    fn default() -> Self {
        Self {
            name: String::new(),
            disc: None,
            server: String::new(),
            delay: 0,
            backend: default_backend().into(),
            resolution: 1,
            fullscreen: false,
            background_input: true,
            link_stats: "ping".into(),
            perf: "off".into(),
            emulator: None,
            stun: "stun.cloudflare.com:3478".into(),
            turn: String::new(),
            turn_user: String::new(),
            turn_pass: String::new(),
            host_port: podrace_proto::DEFAULT_PORT,
            aspect: 0,
            msaa: 1,
            anisotropy: -1,
            volume: 100,
            osd: true,
            nametags: true,
            save_replays: true,
            gc_record_solo: None,
            check_updates: true,
            beta_updates: false,
            shader_mode: "async_uber".into(),
            gpu_texture_decoding: false,
            cpu_cull: false,
            backend_multithreading: true,
            pause_rollback_on_dropout: true,
            dual_core: false,
            share_shaders: None,
            debug_logs: false,
            pc_game: None,
            pc_windowed: false,
            pc_mods: Vec::new(),
            gc_mods: Vec::new(),
            pc_baby_menu: false,
            pc_record_solo: false,
            pc_show_ping: true,
            play_pc: false,
            pc_players: std::array::from_fn(crate::pc_input::defaults),
            pc_resolution: None,
            pc_refresh: None,
            pc_vsync: !crate::pc::WINE,
        }
    }
}

pub fn default_backend() -> &'static str {
    if cfg!(target_os = "macos") {
        "Metal"
    } else if cfg!(windows) {
        "D3D11"
    } else {
        "Vulkan"
    }
}

pub fn backends() -> &'static [(&'static str, &'static str)] {
    if cfg!(target_os = "macos") {
        &[
            ("Metal", "Metal"),
            ("Vulkan", "Vulkan (MoltenVK)"),
            ("OGL", "OpenGL"),
        ]
    } else if cfg!(windows) {
        &[
            ("D3D11", "Direct3D 11"),
            ("D3D12", "Direct3D 12"),
            ("Vulkan", "Vulkan"),
            ("OGL", "OpenGL"),
        ]
    } else {
        &[("Vulkan", "Vulkan"), ("OGL", "OpenGL")]
    }
}

pub struct Dirs {
    pub config: PathBuf,
    /// Podrace's data: the emulator's user directory and the replays.
    pub data: PathBuf,
    /// The emulator's user directory (-u): its config, controller mappings and logs.
    pub user: PathBuf,
}

pub fn dirs() -> Dirs {
    let project = directories::ProjectDirs::from("", "", "Podrace");
    let (config, data) = match &project {
        Some(p) => (p.config_dir().to_path_buf(), p.data_dir().to_path_buf()),
        None => (PathBuf::from("podrace"), PathBuf::from("podrace")),
    };
    Dirs {
        config,
        user: data.join("User"),
        data,
    }
}

impl Settings {
    /// The room server to use: the setting, or Podrace's own.
    pub fn server(&self) -> &str {
        match self.server.trim() {
            "" => DEFAULT_SERVER,
            s => s,
        }
    }

    pub fn load(dirs: &Dirs) -> Self {
        std::fs::read_to_string(dirs.config.join("settings.json"))
            .map(|text| {
                let copy = std::fs::read_to_string(dirs.config.join(COPY)).unwrap_or_default();
                Self::parse(&with_dropped(&text, &copy))
            })
            .unwrap_or_default()
            .with_offered_resolution()
            .with_baby_menu_as_a_mod()
    }

    /// The saved settings. One this version can't read goes back to its default and leaves the
    /// others alone.
    fn parse(text: &str) -> Self {
        if let Ok(settings) = serde_json::from_str(text) {
            return settings;
        }
        let Ok(serde_json::Value::Object(saved)) = serde_json::from_str(text) else {
            return Self::default();
        };
        let mut good = serde_json::Map::new();
        for (key, value) in saved {
            good.insert(key.clone(), value);
            if serde_json::from_value::<Self>(good.clone().into()).is_err() {
                good.remove(&key);
            }
        }
        serde_json::from_value(good.into()).unwrap_or_default()
    }

    /// Older launchers offered sizes the game doesn't have.
    fn with_offered_resolution(mut self) -> Self {
        self.pc_resolution = self.pc_resolution.map(crate::pc::nearest_resolution);
        self
    }

    fn with_baby_menu_as_a_mod(mut self) -> Self {
        let id = crate::mods::BABY_MENU;
        if std::mem::take(&mut self.pc_baby_menu) && !self.pc_mods.iter().any(|m| m == id) {
            self.pc_mods.push(id.into());
        }
        self
    }

    /// The ids of this version's mods that are on.
    pub fn mods(&self, game: RoomMode) -> &Vec<String> {
        match game {
            RoomMode::GameCube => &self.gc_mods,
            RoomMode::Pc => &self.pc_mods,
        }
    }

    pub fn mods_mut(&mut self, game: RoomMode) -> &mut Vec<String> {
        match game {
            RoomMode::GameCube => &mut self.gc_mods,
            RoomMode::Pc => &mut self.pc_mods,
        }
    }

    pub fn gc_records_solo(&self) -> bool {
        self.gc_record_solo.unwrap_or(self.save_replays)
    }

    pub fn pc_display(&self) -> crate::pc::Display {
        crate::pc::Display {
            windowed: self.pc_windowed,
            resolution: self.pc_resolution,
            refresh: self.pc_refresh,
            vsync: self.pc_vsync,
        }
    }

    pub fn save(&self, dirs: &Dirs) {
        let _ = std::fs::create_dir_all(&dirs.config);
        if let Ok(text) = serde_json::to_string_pretty(self) {
            let _ = write_whole(&dirs.config.join("settings.json"), text.as_bytes());
            let _ = write_whole(&dirs.config.join(COPY), text.as_bytes());
        }
    }
}

/// An older Podrace, opened to watch an old replay, saves settings.json without the settings it
/// doesn't know. They come back from this copy.
const COPY: &str = "settings.copy.json";

/// `text` with the settings that only `copy` has.
fn with_dropped(text: &str, copy: &str) -> String {
    use serde_json::{Map, Value};
    let object = |text| serde_json::from_str::<Map<String, Value>>(text).ok();
    let (Some(mut saved), Some(copy)) = (object(text), object(copy)) else {
        return text.to_string();
    };
    for (key, value) in copy {
        saved.entry(key).or_insert(value);
    }
    Value::Object(saved).to_string()
}

/// Replaces a settings file in one step, so a crash never leaves half of one. A link stays a link.
/// It doesn't wait for the disk: settings are saved while a slider moves.
pub fn write_whole(path: &Path, bytes: &[u8]) -> std::io::Result<()> {
    let path = path.canonicalize().unwrap_or_else(|_| path.to_path_buf());
    let temp = path.with_extension("tmp");
    let written = std::fs::write(&temp, bytes).and_then(|()| std::fs::rename(&temp, &path));
    if written.is_err() {
        let _ = std::fs::remove_file(&temp);
    }
    written
}

#[cfg(test)]
mod tests {
    #[cfg(unix)]
    use super::write_whole;
    use super::{Dirs, Settings};

    #[test]
    fn settings_an_older_podrace_dropped_come_back() {
        let dir = tempfile::tempdir().unwrap();
        let dirs = Dirs {
            config: dir.path().to_path_buf(),
            data: dir.path().to_path_buf(),
            user: dir.path().to_path_buf(),
        };
        let mine = Settings { name: "Ada".into(), pc_game: Some("/games/lsw".into()), ..Default::default() };
        mine.save(&dirs);
        std::fs::write(dir.path().join("settings.json"), r#"{"name":"Bea"}"#).unwrap();
        assert_eq!(Settings::load(&dirs), Settings { name: "Bea".into(), ..mine });
        // Deleting the settings still resets them.
        std::fs::remove_file(dir.path().join("settings.json")).unwrap();
        assert_eq!(Settings::load(&dirs).pc_game, None);
    }

    #[test]
    fn the_baby_menu_becomes_a_mod_once() {
        let dir = tempfile::tempdir().unwrap();
        let dirs = Dirs {
            config: dir.path().to_path_buf(),
            data: dir.path().to_path_buf(),
            user: dir.path().to_path_buf(),
        };
        let old = r#"{"name":"Ada","pc_baby_menu":true}"#;
        std::fs::write(dir.path().join("settings.json"), old).unwrap();
        std::fs::write(dir.path().join("settings.copy.json"), old).unwrap();
        let mut settings = Settings::load(&dirs);
        assert_eq!(settings.pc_mods, ["baby-menu"]);
        settings.pc_mods.clear();
        settings.save(&dirs);
        assert_eq!(Settings::load(&dirs), settings, "turned off, it stays off");
    }

    #[test]
    fn one_unreadable_setting_leaves_the_others() {
        let s = Settings::parse(r#"{"name":"ellie","pc_refresh":"fast","dual_core":true,"new":[1]}"#);
        assert_eq!(s, Settings { name: "ellie".into(), dual_core: true, ..Default::default() });
        assert_eq!(Settings::parse("{\"name\":"), Settings::default());
    }

    #[cfg(unix)]
    #[test]
    fn saving_through_a_link_keeps_the_link() {
        let dir = tempfile::tempdir().unwrap();
        let (real, link) = (dir.path().join("real.json"), dir.path().join("settings.json"));
        std::fs::write(&real, "old").unwrap();
        std::os::unix::fs::symlink(&real, &link).unwrap();
        write_whole(&link, b"new").unwrap();
        assert!(link.is_symlink());
        assert_eq!(std::fs::read(&real).unwrap(), b"new");
    }

    #[test]
    fn pc_display_settings_are_independent_of_dolphin() {
        let mut s: Settings = serde_json::from_str(r#"{"resolution":3,"fullscreen":true}"#).unwrap();
        assert_eq!(s.pc_resolution, None);
        s.pc_resolution = Some((1024, 768));
        s.pc_windowed = true;
        let saved = serde_json::to_string(&s).unwrap();
        let loaded: Settings = serde_json::from_str(&saved).unwrap();
        assert_eq!(loaded, s);
        assert_eq!(loaded.resolution, 3);
        assert!(loaded.fullscreen);
    }

    #[test]
    fn a_saved_size_the_game_lacks_becomes_the_nearest_it_has() {
        for (saved, now) in [
            ((640, 480), (640, 480)),
            ((1600, 1200), (1600, 1200)),
            ((1280, 960), (1280, 1024)),
            ((1280, 720), (1024, 768)),
            ((1920, 1080), (1280, 1024)),
            ((3440, 1440), (1600, 1200)),
        ] {
            let s = Settings {
                pc_resolution: Some(saved),
                ..Settings::default()
            };
            assert_eq!(s.with_offered_resolution().pc_resolution, Some(now));
        }
        assert_eq!(
            Settings::default().with_offered_resolution().pc_resolution,
            None
        );
    }

    #[test]
    fn pc_vsync_defaults_by_system_and_a_dropped_dxvk_choice_still_loads() {
        let old: Settings =
            serde_json::from_str(r#"{"name":"ellie","pc_dxvk":true,"pc_refresh":165}"#).unwrap();
        assert_eq!(old.name, "ellie");
        assert_eq!(old.pc_refresh, Some(165));
        assert_eq!(old.pc_vsync, !crate::pc::WINE);
        assert!(!serde_json::to_string(&old).unwrap().contains("dxvk"));
        // Linux saved a choice it never offered. Only Windows keeps it.
        let saved: Settings = serde_json::from_str(r#"{"pc_vsync":true}"#).unwrap();
        assert_eq!(saved.pc_vsync, !crate::pc::WINE);
        for choice in [true, false] {
            let chosen = Settings { pc_vsync: choice, ..Settings::default() };
            let text = serde_json::to_string(&chosen).unwrap();
            assert_eq!(serde_json::from_str::<Settings>(&text).unwrap().pc_vsync, choice);
        }
    }

    #[test]
    fn gamecube_solo_recording_keeps_the_old_shared_choice() {
        for old in [true, false] {
            let text = format!(r#"{{"save_replays":{old}}}"#);
            let mut s: Settings = serde_json::from_str(&text).unwrap();
            assert_eq!(s.gc_records_solo(), old);
            s.gc_record_solo = Some(!old);
            assert_eq!((s.save_replays, s.gc_records_solo()), (old, !old));
        }
    }

    #[test]
    fn default_shows_ping_not_frame_meter() {
        let s = Settings::default();
        assert_eq!(s.link_stats, "ping");
        assert_eq!(s.perf, "off");
    }

    #[test]
    fn existing_settings_without_link_stats_default_to_ping() {
        let s: Settings = serde_json::from_str(r#"{"name":"ellie","perf":"off"}"#).unwrap();
        assert_eq!(s.link_stats, "ping");
        assert_eq!(s.perf, "off");
    }

    #[test]
    fn pause_rollback_on_dropout_defaults_on() {
        assert!(Settings::default().pause_rollback_on_dropout);
        let s: Settings = serde_json::from_str(r#"{"name":"ellie"}"#).unwrap();
        assert!(s.pause_rollback_on_dropout);
    }

    #[test]
    fn saved_dropout_pause_opt_out_is_preserved() {
        let s: Settings = serde_json::from_str(r#"{"pause_rollback_on_dropout":false}"#).unwrap();
        assert!(!s.pause_rollback_on_dropout);
    }

    #[test]
    fn dual_core_defaults_off_and_preserves_opt_in() {
        assert!(!Settings::default().dual_core);
        let old: Settings = serde_json::from_str(r#"{"name":"ellie"}"#).unwrap();
        assert!(!old.dual_core);
        let on: Settings = serde_json::from_str(r#"{"dual_core":true}"#).unwrap();
        assert!(on.dual_core);
    }
}
