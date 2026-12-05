use std::path::PathBuf;

use serde::{Deserialize, Serialize};

#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct Settings {
    pub name: String,
    pub disc: Option<PathBuf>,
    /// The room server, ws:// or wss://.
    pub server: String,
    /// Input delay in frames when hosting.
    pub delay: u8,
    /// Dolphin's video backend name ("Vulkan", "OGL", "D3D11", "D3D12", "Metal").
    pub backend: String,
    /// Internal resolution multiplier (1 = native 640x480).
    pub resolution: u8,
    pub fullscreen: bool,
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
    /// The character for this player's portrait (crate::art::CHARACTERS), or blank for one
    /// picked from the name.
    pub character: String,
}

/// The room server Podrace uses when none is set: a free Cloudflare Worker (Launcher/cloudflare).
pub const DEFAULT_SERVER: &str = "podrace.podrace-room-server.workers.dev";

impl Default for Settings {
    fn default() -> Self {
        Self {
            name: String::new(),
            disc: None,
            server: String::new(),
            delay: 2,
            backend: default_backend().into(),
            resolution: 2,
            fullscreen: false,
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
            character: String::new(),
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
    }
}

impl Settings {
    /// This player's character: the one picked, or one chosen from the name.
    pub fn character(&self) -> &'static str {
        crate::art::character_or(&self.character, &self.name)
    }

    /// The room server to use: the setting, or Podrace's own.
    pub fn server(&self) -> &str {
        match self.server.trim() {
            "" => DEFAULT_SERVER,
            s => s,
        }
    }

    pub fn load(dirs: &Dirs) -> Self {
        std::fs::read_to_string(dirs.config.join("settings.json"))
            .ok()
            .and_then(|text| serde_json::from_str(&text).ok())
            .unwrap_or_default()
    }

    pub fn save(&self, dirs: &Dirs) {
        let _ = std::fs::create_dir_all(&dirs.config);
        if let Ok(text) = serde_json::to_string_pretty(self) {
            let _ = std::fs::write(dirs.config.join("settings.json"), text);
        }
    }
}
