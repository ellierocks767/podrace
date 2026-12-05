//! What a Podrace launcher and the room server say to each other: one JSON object per WebSocket
//! text message, tagged by `t`.
//!
//! A room holds two players. The first in takes seat 0 (port 1) and hosts; the second takes seat 1.
//! The server only pairs players and passes messages between them: it never sees inputs, which go
//! straight between the two games over their own link.

use serde::{Deserialize, Serialize};

/// Bumped whenever a message changes shape. A server refuses launchers of another protocol.
pub const PROTOCOL: u32 = 1;

/// Largest message either side accepts, in bytes.
pub const MAX_MESSAGE: usize = 16 * 1024;

/// Room codes: four letters from an alphabet without look-alikes.
pub const CODE_ALPHABET: &[u8] = b"ABCDEFGHJKLMNPQRSTUVWXYZ";
pub const CODE_LEN: usize = 4;

/// Default port of a room server.
pub const DEFAULT_PORT: u16 = 47_800;

#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub struct PlayerInfo {
    pub name: String,
    /// The launcher's version: both players must run the same release.
    pub version: String,
    /// The game disc's ID and revision ("GL5E4F", 0), when the launcher could read them.
    pub game: Option<String>,
    pub revision: Option<u8>,
    /// The Gecko codes this player runs with: their count and a hash of the enabled codes
    /// ("2:9f…"), or none. Both players must match, or their games would differ.
    #[serde(default)]
    pub codes: Option<String>,
    /// The character whose portrait stands for this player in the lobby ("obiwan"), or none for
    /// one picked from the name. Only for show.
    #[serde(default)]
    pub character: Option<String>,
}

#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
#[serde(tag = "t", rename_all = "snake_case")]
pub enum ClientMsg {
    /// Opens a new room (`room: None`) or joins one by code.
    Hello {
        protocol: u32,
        room: Option<String>,
        player: PlayerInfo,
    },
    /// Ready to start, with this player's chosen input delay.
    Ready { ready: bool },
    /// The host starts the run (both players must be ready).
    Start { delay: u8 },
    /// The run ended on this side (the game closed).
    Ended { reason: String },
    /// For the other player's game: its link's signalling.
    Signal { data: serde_json::Value },
    /// Small talk in the lobby.
    Chat { text: String },
}

#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
#[serde(tag = "t", rename_all = "snake_case")]
pub enum ServerMsg {
    /// You are in `room` at `seat`; `id` names you to the other game's link.
    Joined {
        room: String,
        seat: u8,
        id: String,
    },
    /// The other player is here (also sent on joining a room with someone in it).
    Peer {
        seat: u8,
        id: String,
        player: PlayerInfo,
    },
    /// The other player left.
    PeerLeft,
    PeerReady {
        ready: bool,
    },
    /// Both games start now, with this input delay and a fresh run id (bound into the link keys).
    Start {
        delay: u8,
        run: String,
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
    fn tags() {
        let msg = ClientMsg::Ready { ready: true };
        assert_eq!(
            serde_json::to_string(&msg).unwrap(),
            r#"{"t":"ready","ready":true}"#
        );
        let back: ServerMsg = serde_json::from_str(r#"{"t":"peer_left"}"#).unwrap();
        assert_eq!(back, ServerMsg::PeerLeft);
    }
}
