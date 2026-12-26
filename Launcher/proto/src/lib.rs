//! What a Podrace launcher and the room server say to each other: one JSON object per WebSocket
//! text message, tagged by `t`.
//!
//! A room holds two players. The first in takes seat 0 and hosts; the second takes seat 1.
//! Either can play on either port.
//! The server only pairs players and passes messages between them: it never sees inputs, which go
//! straight between the two games over their own link.

use serde::{Deserialize, Serialize};

/// Bumped for incompatible protocol changes. A server refuses launchers of another protocol.
pub const PROTOCOL: u32 = 1;

/// What the two games run in co-op: the emulator, its game data (Data/Sys), what the launcher
/// tells it (podrace/src/game.rs) and the code it puts in the PC game (pc). Two launchers that
/// send the same number can run together whatever their versions, so a release that leaves co-op
/// as it was keeps playing with the one before it. Bump it with any change to those; the release
/// workflow checks (Tools/podrace/check-link-compat.sh).
pub const LINK_COMPAT: u32 = 109;

/// How long a room server holds the seat of a player whose connection dropped mid-run.
pub const SEAT_HOLD_SECS: u64 = 120;

/// Largest message either side accepts, in bytes.
pub const MAX_MESSAGE: usize = 64 * 1024;

/// Maximum serialized Gecko codes INI size accepted in `RoomSettings`.
pub const MAX_CODES_INI: usize = 48 * 1024;
pub const MAX_CODE_NAMES: usize = 64;
pub const MAX_CODE_NAME_CHARS: usize = 80;

/// Most mods a player or a room lists, and the longest text in one's entry.
pub const MAX_MODS: usize = 64;
pub const MAX_MOD_CHARS: usize = 80;
/// Longest `RoomMod::key`, as the room servers pass it on.
pub const MAX_MOD_KEY: usize = 64;

/// Room codes: four letters from an alphabet without look-alikes.
pub const CODE_ALPHABET: &[u8] = b"ABCDEFGHJKLMNPQRSTUVWXYZ";
pub const CODE_LEN: usize = 4;

/// `PlayerInfo.game` for the Japanese 1.0 PC release of LEGO Star Wars.
pub const PC_JP_1_0: &str = "pc-jp-1.0";

/// Default port of a room server.
pub const DEFAULT_PORT: u16 = 47_800;

#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub struct PlayerInfo {
    pub name: String,
    /// The launcher's version, shown to the other player. Launchers before 0.1.5 send no `link` and
    /// need the same version as their partner's.
    pub version: String,
    /// The game this player runs: a GameCube disc ID ("GL5E4F") when read, or `"pc-jp-1.0"` from
    /// the PC page. Older launchers that couldn't read a disc send `None`.
    pub game: Option<String>,
    pub revision: Option<u8>,
    /// The Gecko codes this player runs with: their count and a hash of the enabled codes
    /// ("2:9f…"), or none. Both players must match, or their games would differ.
    #[serde(default)]
    pub codes: Option<String>,
    /// LINK_COMPAT: both players must send the same. None from launchers before 0.1.5.
    #[serde(default)]
    pub link: Option<u32>,
    #[serde(default)]
    pub player_ports: bool,
    #[serde(default)]
    pub room_settings: bool,
    /// Every mod this player's Podrace has that both players of a room run (`RoomMod::key`), on or
    /// not, so a room can say which one is missing. None from launchers before 0.9.0, and through a
    /// room server that drops it.
    #[serde(default)]
    pub mods: Option<Vec<String>>,
}

/// A mod the host picked for the room.
#[derive(Clone, Debug, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(default)]
pub struct RoomMod {
    pub id: String,
    pub name: String,
    pub version: String,
    /// Of its source or file: two builds that say the same version can still differ.
    pub hash: String,
}

impl RoomMod {
    /// Names this build of the mod in `PlayerInfo::mods`.
    pub fn key(&self) -> String {
        format!("{}:{}", self.id, self.hash)
    }
}

/// A `RoomMod::key` a room server passes on.
pub fn valid_mod_key(key: &str) -> bool {
    (1..=MAX_MOD_KEY).contains(&key.len())
        && key.bytes().all(|b| b.is_ascii_lowercase() || b.is_ascii_digit() || b"-:".contains(&b))
}

/// Host-controlled settings shared by both players in a room.
#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
#[serde(default)]
pub struct RoomSettings {
    /// Pause rollback snapshots/stalls while one LSW1 player is dropped out (ORCA_LINK_PARK).
    pub pause_rollback_on_dropout: bool,
    /// Run next-gen deterministic dual core (YG_DUAL_CORE=1).
    pub dual_core: bool,
    /// Skip disc timing for this room (off by default).
    pub fast_loads: bool,
    /// Host's active Gecko codes in Dolphin INI format (`[Gecko]...[Gecko_Enabled]...`), or None.
    pub codes_ini: Option<String>,
    /// Names of the host's active Gecko codes (shown in the room UI).
    pub code_names: Vec<String>,
    /// Spectator mode: the host plays ports 1 and 2 and the guest watches (ORCA_LINK_SPECTATE).
    pub spectator: bool,
    /// The players' names over their characters in LEGO Star Wars (ORCA_NAMEPLATES). The game
    /// draws them from synced memory, so both players need the host's choice.
    pub nametags: bool,
    /// PC: the mod baby-menu is on. `mods` lists it too: this is for launchers and room servers
    /// before 0.9.0, which know no other mod.
    pub baby_menu: bool,
    /// The mods that both games run, as the host picked them: every one in a GameCube room, and those
    /// that change the game in a PC room.
    pub mods: Vec<RoomMod>,
}

impl Default for RoomSettings {
    fn default() -> Self {
        Self {
            pause_rollback_on_dropout: true,
            dual_core: false,
            fast_loads: false,
            codes_ini: None,
            code_names: Vec::new(),
            spectator: false,
            nametags: true,
            baby_menu: false,
            mods: Vec::new(),
        }
    }
}

impl PlayerInfo {
    /// The two launchers run the same co-op: the same LINK_COMPAT, or the same version when either
    /// is older than LINK_COMPAT.
    pub fn same_co_op(&self, other: &PlayerInfo) -> bool {
        match (self.link, other.link) {
            (Some(a), Some(b)) => a == b,
            _ => self.version == other.version,
        }
    }

    /// True when this player is in a PC room rather than a GameCube room.
    pub fn is_pc(&self) -> bool {
        self.game.as_deref().is_some_and(|g| g.starts_with("pc-"))
    }

    /// The two players run the same game. Launchers that send no `game` are older GameCube
    /// launchers, so they still match another GameCube player, never a PC player.
    pub fn same_game(&self, other: &PlayerInfo) -> bool {
        match (self.game.as_deref(), other.game.as_deref()) {
            (Some(a), Some(b)) => a == b,
            (None, None) => true,
            (Some(_), None) | (None, Some(_)) => !self.is_pc() && !other.is_pc(),
        }
    }
}

#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
#[serde(tag = "t", rename_all = "snake_case")]
pub enum ClientMsg {
    /// Opens a new room (`room: None`) or joins one by code.
    Hello {
        protocol: u32,
        room: Option<String>,
        player: PlayerInfo,
        /// Back after a dropped connection: the token `Joined` gave, to take the same seat and id
        /// again while the server holds them (SEAT_HOLD_SECS).
        #[serde(default, skip_serializing_if = "Option::is_none")]
        resume: Option<String>,
    },
    /// Ready to start with the port assignment shown in the lobby.
    Ready {
        ready: bool,
        #[serde(default)]
        swapped: bool,
    },
    SetPlayerPorts {
        swapped: bool,
    },
    /// The host updates the room's shared co-op settings (dropout pause, dual core, Gecko codes).
    SetRoomSettings {
        settings: RoomSettings,
    },
    /// The host starts the run (both players must be ready). Delay 0 lets each game adapt its delay to
    /// the link; 1-6 holds it there.
    Start {
        delay: u8,
        #[serde(default)]
        swapped: bool,
    },
    /// The run ended on this side (the game closed).
    Ended {
        reason: String,
    },
    /// For the other player's game: its link's signalling.
    Signal {
        data: serde_json::Value,
    },
    /// Small talk in the lobby.
    Chat {
        text: String,
    },
}

#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
#[serde(tag = "t", rename_all = "snake_case")]
pub enum ServerMsg {
    /// You are in `room` at `seat`; `id` names you to the other game's link.
    Joined {
        room: String,
        seat: u8,
        id: String,
        #[serde(default)]
        player_ports: bool,
        #[serde(default)]
        room_settings: bool,
        #[serde(default)]
        fast_loads_supported: bool,
        /// Kept by the launcher to take this seat back after a dropped connection (`Hello::resume`).
        /// None from servers before Podrace 0.7.
        #[serde(default, skip_serializing_if = "Option::is_none")]
        resume: Option<String>,
    },
    /// The other player is here (also sent on joining a room with someone in it).
    Peer {
        seat: u8,
        id: String,
        player: PlayerInfo,
    },
    /// The other player left.
    PeerLeft,
    /// The other player's connection dropped mid-run; the server holds their seat for
    /// SEAT_HOLD_SECS, then sends `PeerLeft` unless they're back (`PeerBack`).
    PeerAway,
    PeerBack,
    /// A new port assignment; both players must ready up again.
    PlayerPorts {
        swapped: bool,
    },
    /// The host's shared room settings; both players must ready up again when they change.
    RoomSettings {
        settings: RoomSettings,
    },
    PeerReady {
        ready: bool,
    },
    /// Both games start now, with this input delay (0: adaptive) and a fresh run id (bound into the
    /// link keys).
    Start {
        delay: u8,
        run: String,
        #[serde(default)]
        swapped: bool,
        #[serde(default)]
        fast_loads: bool,
    },
    PeerEnded {
        reason: String,
    },
    Signal {
        data: serde_json::Value,
    },
    Chat {
        text: String,
    },
    Error {
        message: String,
    },
}

/// A room code as typed: upper case, spaces and dashes dropped; None unless it is a valid code.
pub fn normalize_code(text: &str) -> Option<String> {
    let code: String = text
        .chars()
        .filter(|c| !c.is_whitespace() && *c != '-')
        .map(|c| c.to_ascii_uppercase())
        .collect();
    (code.len() == CODE_LEN && code.bytes().all(|b| CODE_ALPHABET.contains(&b))).then_some(code)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn codes() {
        assert_eq!(normalize_code(" ab-cd ").as_deref(), Some("ABCD"));
        assert_eq!(normalize_code("ABC"), None);
        assert_eq!(normalize_code("AB0D"), None);
        assert_eq!(normalize_code("ABID"), None);
    }

    #[test]
    fn co_op() {
        let player = |version: &str, link| PlayerInfo {
            name: "x".into(),
            version: version.into(),
            game: None,
            revision: None,
            codes: None,
            link,
            player_ports: false,
            room_settings: false,
            mods: None,
        };
        // Releases with one LINK_COMPAT play together; another number doesn't.
        assert!(player("0.1.5", Some(1)).same_co_op(&player("0.1.6", Some(1))));
        assert!(!player("0.1.5", Some(1)).same_co_op(&player("0.1.6", Some(2))));
        // A launcher before LINK_COMPAT needs the same version.
        assert!(!player("0.1.5", Some(1)).same_co_op(&player("0.1.4", None)));
        assert!(player("0.1.4", None).same_co_op(&player("0.1.4", None)));
        // Sent as `link`, and read as None when an old launcher or room server left it out.
        let json = serde_json::to_string(&player("0.1.5", Some(1))).unwrap();
        assert!(json.contains(r#""link":1"#));
        let old: PlayerInfo = serde_json::from_str(
            r#"{"name":"x","version":"0.1.4","game":null,"revision":null,"codes":null}"#,
        )
        .unwrap();
        assert_eq!(old.link, None);
        assert_eq!(old.mods, None);
    }

    #[test]
    fn room_mods() {
        let module = RoomMod { id: "baby-menu".into(), hash: "0011223344556677".into(), ..Default::default() };
        assert_eq!(module.key(), "baby-menu:0011223344556677");
        assert!(valid_mod_key(&module.key()));
        for bad in ["", "Baby", "caf\u{e9}:00", &"a".repeat(MAX_MOD_KEY + 1)] {
            assert!(!valid_mod_key(bad), "{bad}");
        }
        // A host from before the list still has its Baby menu.
        let old: RoomSettings = serde_json::from_str(r#"{"baby_menu":true}"#).unwrap();
        assert!(old.baby_menu && old.mods.is_empty());
    }

    #[test]
    fn games() {
        let player = |game: Option<&str>| PlayerInfo {
            name: "x".into(),
            version: "0.7.0".into(),
            game: game.map(str::to_string),
            revision: None,
            codes: None,
            link: Some(LINK_COMPAT),
            player_ports: false,
            room_settings: false,
            mods: None,
        };
        let gc = player(Some("GL5E4F"));
        let gc_pal = player(Some("GL5P4F"));
        let pc = player(Some(PC_JP_1_0));
        let old_gc = player(None);

        assert!(!gc.is_pc());
        assert!(!old_gc.is_pc());
        assert!(pc.is_pc());

        assert!(gc.same_game(&gc));
        assert!(pc.same_game(&pc));
        assert!(!gc.same_game(&pc));
        assert!(!pc.same_game(&gc));
        assert!(!gc.same_game(&gc_pal));
        // Older launchers without `game` are GameCube launchers: compatible with GC, never PC.
        assert!(gc.same_game(&old_gc));
        assert!(old_gc.same_game(&gc));
        assert!(old_gc.same_game(&old_gc));
        assert!(!pc.same_game(&old_gc));
        assert!(!old_gc.same_game(&pc));
    }

    #[test]
    fn tags() {
        let old_ready = r#"{"t":"ready","ready":true}"#;
        let msg = ClientMsg::Ready {
            ready: true,
            swapped: false,
        };
        assert_eq!(serde_json::from_str::<ClientMsg>(old_ready).unwrap(), msg);
        assert_eq!(
            serde_json::to_string(&msg).unwrap(),
            r#"{"t":"ready","ready":true,"swapped":false}"#
        );
        let back: ServerMsg = serde_json::from_str(r#"{"t":"peer_left"}"#).unwrap();
        assert_eq!(back, ServerMsg::PeerLeft);
        // A hello without a token reads as before, and doesn't send one.
        let hello = r#"{"t":"hello","protocol":1,"room":null,"player":{"name":"x","version":"0.7.0","game":null,"revision":null}}"#;
        let ClientMsg::Hello { resume, .. } = serde_json::from_str::<ClientMsg>(hello).unwrap()
        else {
            panic!("not a hello");
        };
        assert_eq!(resume, None);
        let joined: ServerMsg = serde_json::from_str(
            r#"{"t":"joined","room":"ABCD","seat":1,"id":"0","resume":"tok"}"#,
        )
        .unwrap();
        assert!(matches!(joined, ServerMsg::Joined { resume: Some(t), .. } if t == "tok"));
        assert_eq!(
            serde_json::from_str::<ServerMsg>(r#"{"t":"peer_away"}"#).unwrap(),
            ServerMsg::PeerAway
        );
    }
}
