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
// XInput button bit indices, then the sticks and triggers (Launcher/pc/pads.h).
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
            (20, "LT"),
            (21, "RT"),
            (22, "Right stick left"),
            (23, "Right stick right"),
            (24, "Right stick up"),
            (25, "Right stick down"),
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
        (8, "Backspace"),
        (20, "Caps Lock"),
        (33, "Page Up"),
        (34, "Page Down"),
        (35, "End"),
        (36, "Home"),
        (45, "Insert"),
        (46, "Delete"),
        (106, "Num *"),
        (107, "Num +"),
        (109, "Num -"),
        (110, "Num ."),
        (111, "Num /"),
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
    keys.extend(SYMBOLS.map(|(code, us)| (code, symbol(code, us).to_string())));
    keys
}

/// Keys whose symbol depends on the keyboard layout, with a US keyboard's.
const SYMBOLS: [(u8, char); 11] = [
    (0xba, ';'),
    (0xbb, '='),
    (0xbc, ','),
    (0xbd, '-'),
    (0xbe, '.'),
    (0xbf, '/'),
    (0xc0, '`'),
    (0xdb, '['),
    (0xdc, '\\'),
    (0xdd, ']'),
    (0xde, '\''),
];

#[cfg(windows)]
fn symbol(code: u8, us: char) -> char {
    use windows_sys::Win32::UI::Input::KeyboardAndMouse::{MapVirtualKeyW, MAPVK_VK_TO_CHAR};
    // The high bit marks a dead key.
    let found = unsafe { MapVirtualKeyW(code.into(), MAPVK_VK_TO_CHAR) } & 0x7fff_ffff;
    char::from_u32(found)
        .filter(|c| !c.is_control())
        .unwrap_or(us)
}

#[cfg(not(windows))]
fn symbol(_code: u8, us: char) -> char {
    us
}

pub fn name(controller: bool, code: u8) -> String {
    choices(controller)
        .into_iter()
        .find(|(c, _)| *c == code)
        .map_or_else(|| format!("Key {code}"), |(_, name)| name)
}

/// The keys or buttons held, a bit for each code.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Held([u64; 4]);

impl Held {
    pub fn pad(bits: u32) -> Self {
        Self([bits.into(), 0, 0, 0])
    }

    pub fn add(&mut self, code: u8) {
        self.0[usize::from(code / 64)] |= 1 << (code % 64);
    }

    pub fn has(&self, code: u8) -> bool {
        self.0[usize::from(code / 64)] & 1 << (code % 64) != 0
    }

    /// The first code pressed since `self`, which forgets codes as they're let go. So a button
    /// that was already down has to be let go and pressed again.
    pub fn pressed(&mut self, now: &Held) -> Option<u8> {
        let new = (0..=255).find(|&code| now.has(code) && !self.has(code));
        for (before, now) in self.0.iter_mut().zip(now.0) {
            *before &= now;
        }
        new
    }
}

/// The bindable keys held now, by the codes the game reads them with.
#[cfg(windows)]
pub fn keys_held(ctx: &eframe::egui::Context) -> Held {
    use windows_sys::Win32::UI::Input::KeyboardAndMouse::GetAsyncKeyState;
    let mut held = Held::default();
    // egui can't tell the numpad's digits from the others.
    if ctx.input(|i| i.focused) {
        for (code, _) in choices(false) {
            if unsafe { GetAsyncKeyState(code.into()) } < 0 {
                held.add(code);
            }
        }
    }
    held
}

#[cfg(not(windows))]
pub fn keys_held(ctx: &eframe::egui::Context) -> Held {
    use eframe::egui::Event;
    ctx.input(|i| {
        let mut held = Held::default();
        // A tap can start and end within one frame.
        let taps = i.events.iter().filter_map(|e| match e {
            Event::Key {
                key, pressed: true, ..
            } => Some(*key),
            _ => None,
        });
        for code in i.keys_down.iter().copied().chain(taps).filter_map(key_code) {
            held.add(code);
        }
        if i.modifiers.shift {
            held.add(16);
        }
        if i.modifiers.ctrl {
            held.add(17);
        }
        held
    })
}

#[cfg(any(test, not(windows)))]
fn key_code(key: eframe::egui::Key) -> Option<u8> {
    use eframe::egui::Key;
    let name = match key {
        Key::ArrowLeft => "Left",
        Key::ArrowRight => "Right",
        Key::ArrowUp => "Up",
        Key::ArrowDown => "Down",
        Key::Escape => "Esc",
        Key::PageUp => "Page Up",
        Key::PageDown => "Page Down",
        Key::Semicolon => ";",
        Key::Equals => "=",
        Key::Comma => ",",
        Key::Minus => "-",
        Key::Period => ".",
        Key::Slash => "/",
        Key::Backtick => "`",
        Key::OpenBracket => "[",
        Key::Backslash => "\\",
        Key::CloseBracket => "]",
        Key::Quote => "'",
        // Letters, digits, F keys, Enter, Space and the rest share their names.
        _ => key.name(),
    };
    choices(false)
        .into_iter()
        .find(|(_, n)| n == name)
        .map(|(code, _)| code)
}

impl Player {
    /// The bindings for the device in use.
    pub fn codes(&self) -> &[u8; 9] {
        if self.controller.is_some() {
            &self.buttons
        } else {
            &self.keys
        }
    }

    pub fn codes_mut(&mut self) -> &mut [u8; 9] {
        if self.controller.is_some() {
            &mut self.buttons
        } else {
            &mut self.keys
        }
    }

    /// Binds an action. An action that had the code takes this one's old code, so every action
    /// stays bound.
    pub fn bind(&mut self, action: usize, code: u8) {
        let codes = self.codes_mut();
        if let Some(other) = codes.iter().position(|c| *c == code) {
            codes.swap(action, other);
        } else {
            codes[action] = code;
        }
    }

    pub fn encode(self) -> String {
        let mut output = format!("{:02x}", self.controller.unwrap_or(0));
        for code in self.codes() {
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

    #[test]
    fn binding_takes_new_presses_and_keeps_every_action_bound() {
        let mut before = Held::pad(1 << 12);
        assert_eq!(before.pressed(&Held::pad(1 << 12)), None);
        assert_eq!(before.pressed(&Held::default()), None);
        assert_eq!(before.pressed(&Held::pad(1 << 12 | 1 << 21)), Some(12));
        let mut quote = Held::default();
        quote.add(222);
        assert_eq!(Held::default().pressed(&quote), Some(222));

        let mut player = defaults(0);
        player.controller = Some(1);
        player.bind(4, 21);
        assert_eq!(player.buttons[4], 21);
        player.bind(4, 14);
        assert_eq!((player.buttons[4], player.buttons[5]), (14, 21));
        assert_eq!(player.keys, defaults(0).keys);
    }

    #[test]
    fn every_code_has_one_name() {
        for controller in [false, true] {
            let mut codes: Vec<u8> = choices(controller).into_iter().map(|(c, _)| c).collect();
            let count = codes.len();
            codes.sort();
            codes.dedup();
            assert_eq!(codes.len(), count);
        }
        use eframe::egui::Key;
        assert_eq!(key_code(Key::A), Some(b'A'));
        assert_eq!(key_code(Key::Num7), Some(b'7'));
        assert_eq!(key_code(Key::F12), Some(123));
        assert_eq!(key_code(Key::Enter), Some(13));
        assert_eq!(key_code(Key::ArrowUp), Some(38));
        for key in [
            Key::Backspace,
            Key::Delete,
            Key::Home,
            Key::End,
            Key::Insert,
            Key::Tab,
            Key::Space,
        ] {
            assert!(key_code(key).is_some(), "{key:?}");
        }
    }
}
