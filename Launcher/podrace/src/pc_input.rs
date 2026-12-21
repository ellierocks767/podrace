// SPDX-License-Identifier: GPL-2.0-or-later
use serde::{Deserialize, Serialize};

pub const ACTIONS: [&str; 9] = [
    "Left",
    "Right",
    "Up",
    "Down",
    "Jump / Confirm",
    "Attack",
    "Force / Special",
    "Tag",
    "Start / Pause",
];

// Local codes only. Keyboard uses Windows virtual keys, controllers use
// XInput button bit indices (16..19 are the left stick directions).
#[derive(Clone, Copy, Debug, PartialEq, Serialize, Deserialize)]
pub struct Player {
    pub controller: Option<u8>,
    pub keys: [u8; 9],
    pub buttons: [u8; 9],
}

pub fn defaults(port: usize) -> Player {
    Player {
        controller: None,
        keys: if port == 0 {
            [b'A', b'D', b'W', b'S', b'J', b'K', b'L', b'I', 27]
        } else {
            [37, 39, 38, 40, 97, 98, 99, 101, 113]
        },
        buttons: [16, 17, 18, 19, 12, 14, 13, 15, 4],
    }
}

pub fn choices(controller: bool) -> Vec<(u8, String)> {
    if controller {
        return [
            (16, "Stick left"),
            (17, "Stick right"),
            (18, "Stick up"),
            (19, "Stick down"),
            (0, "D-pad up"),
            (1, "D-pad down"),
            (2, "D-pad left"),
            (3, "D-pad right"),
            (12, "A"),
            (13, "B"),
            (14, "X"),
            (15, "Y"),
            (8, "LB"),
            (9, "RB"),
            (4, "Start"),
            (5, "Back"),
            (6, "LS"),
            (7, "RS"),
        ]
        .into_iter()
        .map(|(code, name)| (code, name.into()))
        .collect();
    }
    let mut keys: Vec<_> = [
        (13, "Enter"),
        (27, "Esc"),
        (32, "Space"),
        (9, "Tab"),
        (16, "Shift"),
        (17, "Ctrl"),
        (37, "Left"),
        (39, "Right"),
        (38, "Up"),
        (40, "Down"),
    ]
    .into_iter()
    .map(|(code, name)| (code, name.to_owned()))
    .collect();
    keys.extend(
        (b'A'..=b'Z')
            .chain(b'0'..=b'9')
            .map(|k| (k, char::from(k).to_string())),
    );
    keys.extend((0..10).map(|n| (96 + n, format!("Num {n}"))));
    keys.extend((1..=12).map(|n| (111 + n, format!("F{n}"))));
    keys
}

impl Player {
    pub fn encode(self) -> String {
        let mut output = format!("{:02x}", self.controller.unwrap_or(0));
        for code in if self.controller.is_some() {
            self.buttons
        } else {
            self.keys
        } {
            use std::fmt::Write;
            write!(output, "{code:02x}").unwrap();
        }
        output
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn bindings_survive_device_changes_and_reload() {
        let mut s: crate::settings::Settings = serde_json::from_str("{}").unwrap();
        assert_eq!(s.pc_players[0].encode(), "00414457534a4b4c491b");
        s.pc_players[1].keys[0] = b'Q';
        s.pc_players[1].controller = Some(2);
        s.pc_players[1].buttons.swap(4, 5);
        let mut loaded: crate::settings::Settings =
            serde_json::from_str(&serde_json::to_string(&s).unwrap()).unwrap();
        assert_eq!(loaded.pc_players[1].encode(), "02101112130e0c0d0f04");
        loaded.pc_players[1].controller = None;
        assert_eq!(loaded.pc_players[1].keys[0], b'Q');
        assert_eq!(loaded.pc_players[0], defaults(0));
    }
}
