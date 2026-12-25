//! Controller and hotkey mappings in the emulator's user directory. The emulator has no settings
//! window, so the launcher writes a default mapping (the keyboard plus the first gamepad), or copies
//! the player's own from an installed Dolphin.

use std::path::{Path, PathBuf};

fn keyboard_device() -> &'static str {
    if cfg!(target_os = "macos") {
        "Quartz/0/Keyboard & Mouse"
    } else if cfg!(windows) {
        "DInput/0/Keyboard Mouse"
    } else {
        "XInput2/0/Virtual core pointer"
    }
}

/// The old stock mapping: port 1 only, with macOS's key names everywhere.
fn bundled_pad() -> String {
    format!(
        "[GCPad1]\nDevice = {}\n{}",
        keyboard_device(),
        include_str!("../assets/GCPad1.ini")
    )
}

/// The bundled mapping names keys the way macOS's Quartz backend does. Dolphin matches key names
/// exactly, so the other platforms get their own backend's names.
fn platform_keys(text: &str) -> String {
    if cfg!(target_os = "linux") {
        // XInput2 uses XKeysymToString, which names the arrows Up, Down, Left and Right.
        text.replace(" Arrow`", "`")
    } else if cfg!(windows) {
        // DirectInput's names: RETURN, UP, DOWN, LEFT and RIGHT.
        text.replace("`Return`", "`RETURN`")
            .replace("`Up Arrow`", "`UP`")
            .replace("`Down Arrow`", "`DOWN`")
            .replace("`Left Arrow`", "`LEFT`")
            .replace("`Right Arrow`", "`RIGHT`")
    } else {
        text.to_string()
    }
}

/// Podrace's gamepad buttons, on a gamepad (0 is the first), without the keyboard.
fn gamepad_layout(gamepad: u8) -> String {
    let mut layout = String::new();
    for line in include_str!("../assets/GCPad1.ini").lines() {
        let Some((k, v)) = line.split_once('=') else {
            continue;
        };
        let pad: Vec<&str> = alternatives(v).into_iter().filter(|a| a.starts_with("`SDL/0/")).collect();
        if !pad.is_empty() {
            let pad = pad.join(" | ").replace("`SDL/0/", &format!("`SDL/{gamepad}/"));
            layout.push_str(&format!("{} = {pad}\n", k.trim()));
        }
    }
    layout
}

/// A port's default body. Port 1 is the keyboard and the first gamepad. Port 2 is the second
/// gamepad, plugged in only while it's connected.
fn default_port(port: u8) -> String {
    if port == 1 {
        format!(
            "Device = {}\n{}",
            keyboard_device(),
            platform_keys(include_str!("../assets/GCPad1.ini"))
        )
    } else {
        let gamepad = port - 1;
        format!("Device = SDL/{gamepad}/*\n{}", gamepad_layout(gamepad))
    }
}

fn default_pad() -> String {
    format!("[GCPad1]\n{}[GCPad2]\n{}", default_port(1), default_port(2))
}

/// Ctrl+Shift+R, written the way Dolphin writes its own modifier hotkeys. A chord and no gamepad
/// button, so nobody resets a run by accident.
fn default_hotkeys() -> String {
    format!(
        "[Hotkeys]\nDevice = {}\nGeneral/Reset = @(Ctrl+Shift+R)\n",
        keyboard_device()
    )
}

/// The old default, R or a gamepad's Back: too easy to press mid-run.
fn old_default_hotkeys() -> String {
    format!(
        "[Hotkeys]\nDevice = {}\nGeneral/Reset = `R` | `SDL/0/*:Back`\n",
        keyboard_device()
    )
}

pub fn config_dir(user: &Path) -> PathBuf {
    user.join("Config")
}

/// Writes missing defaults, adds port 2 to a mapping without it, and repairs the old stock key
/// names and the old stock Reset.
pub fn ensure_defaults(user: &Path) -> std::io::Result<()> {
    let config = config_dir(user);
    std::fs::create_dir_all(&config)?;
    let pad = config.join("GCPadNew.ini");
    match std::fs::read(&pad) {
        Err(error) if error.kind() == std::io::ErrorKind::NotFound => {
            std::fs::write(&pad, default_pad())?;
        }
        // The stock mapping used macOS's key names everywhere, which left Start and the arrows
        // unbound on Linux and Windows, and had no port 2.
        Ok(existing) if existing == bundled_pad().as_bytes() => {
            std::fs::write(&pad, default_pad())?;
        }
        // Before port 2 could be set up, a mapping had port 1 only.
        Ok(existing) if section(&read_pad(user), 2).is_none() => {
            let mut text = String::from_utf8_lossy(&existing).into_owned();
            if !text.is_empty() && !text.ends_with('\n') {
                text.push('\n');
            }
            text.push_str(&format!("[GCPad2]\n{}", default_port(2)));
            std::fs::write(&pad, text)?;
        }
        _ => {}
    }
    let hotkeys = config.join("Hotkeys.ini");
    match std::fs::read(&hotkeys) {
        Err(error) if error.kind() == std::io::ErrorKind::NotFound => {
            std::fs::write(&hotkeys, default_hotkeys())?;
        }
        Ok(existing) if existing == old_default_hotkeys().as_bytes() => {
            std::fs::write(&hotkeys, default_hotkeys())?;
        }
        _ => {}
    }
    Ok(())
}

/// Puts the defaults back.
pub fn reset_defaults(user: &Path) -> std::io::Result<()> {
    let config = config_dir(user);
    std::fs::create_dir_all(&config)?;
    std::fs::write(config.join("GCPadNew.ini"), default_pad())?;
    std::fs::write(config.join("Hotkeys.ini"), default_hotkeys())
}

/// Where an installed Dolphin keeps its Config folder, newest mapping first.
pub fn dolphin_config_dirs() -> Vec<PathBuf> {
    let mut dirs = Vec::new();
    if let Some(base) = directories::BaseDirs::new() {
        if cfg!(windows) {
            dirs.push(base.config_dir().join("Dolphin Emulator").join("Config"));
            if let Some(user) = directories::UserDirs::new() {
                if let Some(docs) = user.document_dir() {
                    dirs.push(docs.join("Dolphin Emulator").join("Config"));
                }
            }
        } else if cfg!(target_os = "macos") {
            dirs.push(base.config_dir().join("Dolphin").join("Config"));
        } else {
            dirs.push(base.config_dir().join("dolphin-emu"));
            dirs.push(
                base.home_dir()
                    .join(".var/app/org.DolphinEmu.dolphin-emu/config/dolphin-emu"),
            );
            dirs.push(base.home_dir().join(".dolphin-emu").join("Config"));
        }
    }
    // Newest first: an old Dolphin's leftover folder shouldn't win over the one in use.
    let mut dirs: Vec<(std::time::SystemTime, PathBuf)> = dirs
        .into_iter()
        .filter_map(|d| {
            let modified = std::fs::metadata(d.join("GCPadNew.ini")).ok()?.modified().ok()?;
            Some((modified, d))
        })
        .collect();
    dirs.sort_by_key(|d| std::cmp::Reverse(d.0));
    dirs.into_iter().map(|(_, d)| d).collect()
}

/// Dolphin.ini's numbers for what's plugged into a port (SI_Device.h).
const SIDEVICE_GC_CONTROLLER: &str = "6";
const SIDEVICE_WIIU_ADAPTER: &str = "12";

/// What a Dolphin plugs into a port, by Dolphin.ini's number, with Dolphin's defaults (a
/// controller in port 1, nothing in the others). None when there's no Dolphin.ini to say.
fn dolphin_si_device(from: &Path, port: u8) -> Option<String> {
    let ini = std::fs::read_to_string(from.join("Dolphin.ini")).ok()?;
    let key = format!("SIDevice{}", port - 1);
    let default = if port == 1 { SIDEVICE_GC_CONTROLLER } else { "0" };
    Some(ini.lines().find_map(|l| value(l, &key)).unwrap_or(default).to_string())
}

/// An SDL gamepad named by its number alone: `` `SDL/0/Xbox Controller:Button S` `` is
/// `` `SDL/0/*:Button S` ``, so another make of gamepad plays it too and the Gamepad picker moves it.
fn any_sdl_gamepad(alternative: &str) -> String {
    let named = alternative
        .strip_prefix('`')
        .and_then(|a| a.strip_suffix('`'))
        .filter(|inner| !inner.contains('`'))
        .and_then(|inner| inner.rsplit_once(':'))
        .and_then(|(device, control)| Some((sdl_index(device)?, control)));
    match named {
        Some((n, control)) => format!("`SDL/{n}/*:{control}`"),
        None => alternative.to_string(),
    }
}

/// Swaps a port's device, naming its bare alternatives for the old one so they keep their meaning.
fn change_device(body: &mut Vec<String>, new: Option<String>) {
    if let Some(old) = device(body).map(str::to_string) {
        for line in body.iter_mut() {
            let Some((k, v)) = line.split_once('=') else {
                continue;
            };
            if k.trim() == "Device" {
                continue;
            }
            let alts: Vec<String> = alternatives(v).into_iter().map(|a| qualify(a, &old)).collect();
            *line = format!("{} = {}", k.trim(), alts.join(" | "));
        }
    }
    body.retain(|l| value(l, "Device").is_none());
    if let Some(new) = new {
        body.insert(0, format!("Device = {new}"));
    }
}

/// Podrace's default keys on a port that has none, so the keyboard plays it too.
fn add_default_keys(body: &mut Vec<String>) {
    for line in platform_keys(include_str!("../assets/GCPad1.ini")).lines() {
        let Some((k, v)) = line.split_once('=') else {
            continue;
        };
        let keys: Vec<&str> = alternatives(v).into_iter().filter(|a| keyboard_key(a, true).is_some()).collect();
        if !keys.is_empty() {
            rewrite_inputs(body, k.trim(), |_, _| true, Some(keys.join(" | ")), true);
        }
    }
}

/// How a port came over from Dolphin, for the note.
fn adopt_port(body: &mut Vec<String>, port: u8) -> String {
    for line in body.iter_mut() {
        let Some((k, v)) = line.split_once('=') else {
            continue;
        };
        let k = k.trim().to_string();
        if k == "Device" {
            if let Some(n) = sdl_index(v.trim()) {
                *line = format!("Device = SDL/{n}/*");
            }
        } else if PAD_INPUTS.iter().any(|p| p.key == k) {
            let alts: Vec<String> = alternatives(v).into_iter().map(any_sdl_gamepad).collect();
            *line = format!("{k} = {}", alts.join(" | "));
        }
    }
    let before = body_bindings(body, port);
    let has_keys = before.keys.values().any(|k| !k.is_empty());
    let has_buttons = before.buttons.values().any(|b| !b.is_empty());
    let mut what = match (&before.device, has_keys, has_buttons) {
        (PortDevice::Other(name), _, _) => format!("Dolphin's {name}"),
        (_, true, true) => format!("Dolphin's keys and gamepad {}", before.gamepad + 1),
        (_, true, false) => "Dolphin's keys".to_string(),
        (_, false, true) => format!("Dolphin's gamepad {}", before.gamepad + 1),
        (_, false, false) => "Dolphin's mapping".to_string(),
    };
    // Port 1 is always the keyboard, so it's always plugged in.
    if port == 1 && before.device != PortDevice::Keyboard {
        change_device(body, Some(keyboard_device().to_string()));
    }
    if port == 1 && !has_keys {
        add_default_keys(body);
        what.push_str(", with Podrace's keys so the keyboard plays it too");
    }
    what
}

/// Copies Dolphin's GameCube controller mapping for ports 1 and 2 (and its hotkeys, keeping Reset
/// bound) into the Controls page's setup. A port Dolphin doesn't play (unplugged, on the GameCube
/// adapter, or with nothing mapped) keeps what it had here.
pub fn import_from_dolphin(user: &Path, from: &Path) -> std::io::Result<String> {
    let text = std::fs::read_to_string(from.join("GCPadNew.ini"))?;
    let dolphin: Vec<String> = text.lines().map(str::to_string).collect();
    ensure_defaults(user)?;
    let mut note = format!("Copied from {}.", from.display());
    for port in 1..=2u8 {
        let mut body = section(&dolphin, port).map(|r| dolphin[r].to_vec()).unwrap_or_default();
        let kept = match dolphin_si_device(from, port).as_deref() {
            Some(SIDEVICE_WIIU_ADAPTER) => Some("Dolphin plays it on the GameCube adapter, which Podrace uses on its own"),
            Some(d) if d != SIDEVICE_GC_CONTROLLER => Some("Dolphin's isn't plugged in"),
            _ if device(&body).is_none() => Some("Dolphin's has nothing mapped"),
            _ => None,
        };
        match kept {
            Some(why) => note.push_str(&format!(" Port {port} stays as it was: {why}.")),
            None => {
                let what = adopt_port(&mut body, port);
                edit_port(user, port, |b| *b = body)?;
                note.push_str(&format!(" Port {port}: {what}."));
            }
        }
    }
    let shared = shared_keys(user, 1);
    if !shared.is_empty() {
        note.push_str(&format!(
            " Both ports use {}: give each port its own keys below.",
            shared.join(", ")
        ));
    }
    if let Ok(hotkeys) = std::fs::read_to_string(from.join("Hotkeys.ini")) {
        let reset_bound = hotkeys
            .lines()
            .any(|l| l.trim_start().starts_with("General/Reset") && l.contains('='));
        if reset_bound {
            std::fs::write(config_dir(user).join("Hotkeys.ini"), hotkeys)?;
            note.push_str(" Your Dolphin Reset hotkey came along too.");
        } else {
            note.push_str(" Dolphin had no Reset hotkey, so Podrace's (Ctrl+Shift+R) stays.");
        }
    }
    Ok(note)
}

/// Keys a port shares with the other one while both are plugged in, so one press moves both
/// players.
pub fn shared_keys(user: &Path, port: u8) -> Vec<String> {
    let (this, other) = (port_bindings(user, port), port_bindings(user, 3 - port));
    if this.device == PortDevice::Unplugged || other.device == PortDevice::Unplugged {
        return Vec::new();
    }
    let mut shared: Vec<String> = this
        .keys
        .values()
        .flatten()
        .filter(|key| other.keys.values().flatten().any(|k| k == *key))
        .cloned()
        .collect();
    shared.sort();
    shared.dedup();
    shared
}

/// The Reset hotkey's binding as written in Hotkeys.ini, for display: `@(Ctrl+Shift+R)` reads as
/// Ctrl+Shift+R.
pub fn reset_binding(user: &Path) -> Option<String> {
    let text = std::fs::read_to_string(config_dir(user).join("Hotkeys.ini")).ok()?;
    text.lines()
        .find_map(|l| l.trim().strip_prefix("General/Reset"))
        .and_then(|rest| rest.trim_start().strip_prefix('='))
        .map(|binding| {
            binding
                .replace('`', "")
                .split('|')
                .map(|k| {
                    let k = k.trim();
                    k.strip_prefix("@(").and_then(|k| k.strip_suffix(')')).unwrap_or(k)
                })
                .collect::<Vec<_>>()
                .join("|")
        })
        .filter(|binding| !binding.is_empty())
}

/// A GameCube input the Controls page lets you bind a key to.
pub struct PadInput {
    pub group: &'static str,
    pub label: &'static str,
    /// Its line in GCPadNew.ini.
    pub key: &'static str,
}

const fn input(group: &'static str, label: &'static str, key: &'static str) -> PadInput {
    PadInput { group, label, key }
}

pub const PAD_INPUTS: &[PadInput] = &[
    input("Buttons", "A", "Buttons/A"),
    input("Buttons", "B", "Buttons/B"),
    input("Buttons", "X", "Buttons/X"),
    input("Buttons", "Y", "Buttons/Y"),
    input("Buttons", "Z", "Buttons/Z"),
    input("Buttons", "Start", "Buttons/Start"),
    input("Buttons", "L", "Triggers/L"),
    input("Buttons", "R", "Triggers/R"),
    input("Control stick", "Up", "Main Stick/Up"),
    input("Control stick", "Down", "Main Stick/Down"),
    input("Control stick", "Left", "Main Stick/Left"),
    input("Control stick", "Right", "Main Stick/Right"),
    input("Control stick", "Walk", "Main Stick/Modifier"),
    input("C-stick", "Up", "C-Stick/Up"),
    input("C-stick", "Down", "C-Stick/Down"),
    input("C-stick", "Left", "C-Stick/Left"),
    input("C-stick", "Right", "C-Stick/Right"),
    input("D-pad", "Up", "D-Pad/Up"),
    input("D-pad", "Down", "D-Pad/Down"),
    input("D-pad", "Left", "D-Pad/Left"),
    input("D-pad", "Right", "D-Pad/Right"),
];

use eframe::egui::Key;

/// A key as the launcher shows it, and as each emulator backend names it: DirectInput on
/// Windows, XInput2 or Wayland keysyms on Linux (letters upper case), Quartz on macOS.
const KEYS: &[(Key, &str, &str, &str, &str)] = &[
    (Key::ArrowUp, "Up", "UP", "Up", "Up Arrow"),
    (Key::ArrowDown, "Down", "DOWN", "Down", "Down Arrow"),
    (Key::ArrowLeft, "Left", "LEFT", "Left", "Left Arrow"),
    (Key::ArrowRight, "Right", "RIGHT", "Right", "Right Arrow"),
    (Key::Enter, "Enter", "RETURN", "Return", "Return"),
    (Key::Space, "Space", "SPACE", "space", "Space"),
    (Key::Tab, "Tab", "TAB", "Tab", "Tab"),
    (Key::Backspace, "Backspace", "BACK", "BackSpace", "Backspace"),
    (Key::Insert, "Insert", "INSERT", "Insert", "Insert"),
    (Key::Delete, "Delete", "DELETE", "Delete", "Delete"),
    (Key::Home, "Home", "HOME", "Home", "Home"),
    (Key::End, "End", "END", "End", "End"),
    (Key::PageUp, "Page Up", "PRIOR", "Prior", "Page Up"),
    (Key::PageDown, "Page Down", "NEXT", "Next", "Page Down"),
    (Key::Minus, "-", "MINUS", "minus", "-"),
    (Key::Equals, "=", "EQUALS", "equal", "="),
    (Key::Comma, ",", "COMMA", "comma", ","),
    (Key::Period, ".", "PERIOD", "period", "."),
    (Key::Semicolon, ";", "SEMICOLON", "semicolon", ";"),
    (Key::Quote, "'", "APOSTROPHE", "apostrophe", "'"),
    (Key::Slash, "/", "SLASH", "slash", "/"),
    (Key::Backslash, "\\", "BACKSLASH", "backslash", "\\"),
    (Key::OpenBracket, "[", "LBRACKET", "bracketleft", "["),
    (Key::CloseBracket, "]", "RBRACKET", "bracketright", "]"),
    (Key::Backtick, "`", "GRAVE", "grave", "Tilde"),
    (Key::Num0, "0", "0", "0", "0"),
    (Key::Num1, "1", "1", "1", "1"),
    (Key::Num2, "2", "2", "2", "2"),
    (Key::Num3, "3", "3", "3", "3"),
    (Key::Num4, "4", "4", "4", "4"),
    (Key::Num5, "5", "5", "5", "5"),
    (Key::Num6, "6", "6", "6", "6"),
    (Key::Num7, "7", "7", "7", "7"),
    (Key::Num8, "8", "8", "8", "8"),
    (Key::Num9, "9", "9", "9", "9"),
    (Key::A, "A", "A", "A", "A"),
    (Key::B, "B", "B", "B", "B"),
    (Key::C, "C", "C", "C", "C"),
    (Key::D, "D", "D", "D", "D"),
    (Key::E, "E", "E", "E", "E"),
    (Key::F, "F", "F", "F", "F"),
    (Key::G, "G", "G", "G", "G"),
    (Key::H, "H", "H", "H", "H"),
    (Key::I, "I", "I", "I", "I"),
    (Key::J, "J", "J", "J", "J"),
    (Key::K, "K", "K", "K", "K"),
    (Key::L, "L", "L", "L", "L"),
    (Key::M, "M", "M", "M", "M"),
    (Key::N, "N", "N", "N", "N"),
    (Key::O, "O", "O", "O", "O"),
    (Key::P, "P", "P", "P", "P"),
    (Key::Q, "Q", "Q", "Q", "Q"),
    (Key::R, "R", "R", "R", "R"),
    (Key::S, "S", "S", "S", "S"),
    (Key::T, "T", "T", "T", "T"),
    (Key::U, "U", "U", "U", "U"),
    (Key::V, "V", "V", "V", "V"),
    (Key::W, "W", "W", "W", "W"),
    (Key::X, "X", "X", "X", "X"),
    (Key::Y, "Y", "Y", "Y", "Y"),
    (Key::Z, "Z", "Z", "Z", "Z"),
    (Key::F1, "F1", "F1", "F1", "F1"),
    (Key::F2, "F2", "F2", "F2", "F2"),
    (Key::F3, "F3", "F3", "F3", "F3"),
    (Key::F4, "F4", "F4", "F4", "F4"),
    (Key::F5, "F5", "F5", "F5", "F5"),
    (Key::F6, "F6", "F6", "F6", "F6"),
    (Key::F7, "F7", "F7", "F7", "F7"),
    (Key::F8, "F8", "F8", "F8", "F8"),
    (Key::F9, "F9", "F9", "F9", "F9"),
    (Key::F10, "F10", "F10", "F10", "F10"),
    (Key::F11, "F11", "F11", "F11", "F11"),
    (Key::F12, "F12", "F12", "F12", "F12"),
];

fn platform_name(row: &(Key, &'static str, &'static str, &'static str, &'static str)) -> &'static str {
    if cfg!(windows) {
        row.2
    } else if cfg!(target_os = "macos") {
        row.4
    } else {
        row.3
    }
}

/// What the emulator calls this key here, or None for one Podrace doesn't bind.
pub fn key_name(key: Key) -> Option<&'static str> {
    KEYS.iter().find(|row| row.0 == key).map(platform_name)
}

/// A binding's key for people: "RETURN" or "Return" reads as Enter.
pub fn key_label(name: &str) -> String {
    KEYS.iter()
        .find(|row| row.2 == name || row.3 == name || row.4 == name)
        .map(|row| row.1.to_string())
        .unwrap_or_else(|| name.to_string())
}

/// True for the keyboard and mouse device of any backend: `DInput/0/Keyboard Mouse`,
/// `XInput2/0/Virtual core pointer`, `Wayland/0/Keyboard Mouse`, `Quartz/0/Keyboard & Mouse`.
fn is_keyboard_device(device: &str) -> bool {
    let device = device.trim();
    ["DInput/", "XInput2/", "Wayland/", "Quartz/"]
        .iter()
        .any(|source| device.starts_with(source))
        && (device.contains("Keyboard") || device.ends_with("Virtual core pointer"))
}

/// A binding's alternatives, split at the top-level `|` (not inside backticks or brackets).
fn alternatives(expression: &str) -> Vec<&str> {
    let mut parts = Vec::new();
    let (mut depth, mut quoted, mut start) = (0i32, false, 0);
    for (i, c) in expression.char_indices() {
        match c {
            '`' => quoted = !quoted,
            '(' if !quoted => depth += 1,
            ')' if !quoted => depth -= 1,
            '|' if !quoted && depth == 0 => {
                parts.push(expression[start..i].trim());
                start = i + 1;
            }
            _ => {}
        }
    }
    parts.push(expression[start..].trim());
    parts.retain(|p| !p.is_empty());
    parts
}

/// The key an alternative names, when it's one keyboard key: `` `X` `` on a keyboard port, or
/// `` `DInput/0/Keyboard Mouse:X` `` on any port.
fn keyboard_key(alternative: &str, keyboard_port: bool) -> Option<&str> {
    let inner = match alternative.strip_prefix('`').and_then(|a| a.strip_suffix('`')) {
        Some(inner) if !inner.contains('`') => inner,
        Some(_) => return None,
        // Old configs write plain names bare.
        None if alternative.chars().all(|c| c.is_ascii_alphanumeric() || c == '_') => alternative,
        None => return None,
    };
    match inner.rsplit_once(':') {
        Some((device, key)) if device.contains('/') => is_keyboard_device(device).then_some(key),
        _ => keyboard_port.then_some(inner),
    }
}

/// The section of GCPadNew.ini for a port (1 to 4), as the line range of its body.
fn section(lines: &[String], port: u8) -> Option<std::ops::Range<usize>> {
    let header = format!("[GCPad{port}]");
    let start = lines.iter().position(|l| l.trim() == header)? + 1;
    let end = lines[start..]
        .iter()
        .position(|l| l.trim_start().starts_with('['))
        .map_or(lines.len(), |n| start + n);
    Some(start..end)
}

fn value<'a>(line: &'a str, key: &str) -> Option<&'a str> {
    let (k, v) = line.split_once('=')?;
    (k.trim() == key).then(|| v.trim())
}

fn read_pad(user: &Path) -> Vec<String> {
    std::fs::read_to_string(config_dir(user).join("GCPadNew.ini"))
        .unwrap_or_default()
        .lines()
        .map(str::to_string)
        .collect()
}

fn write_pad(user: &Path, lines: &[String]) -> std::io::Result<()> {
    let config = config_dir(user);
    std::fs::create_dir_all(&config)?;
    let mut text = lines.join("\n");
    text.push('\n');
    crate::settings::write_whole(&config.join("GCPadNew.ini"), text.as_bytes())
}

/// Edits a port's section in place, adding it when it's missing.
fn edit_port(user: &Path, port: u8, edit: impl FnOnce(&mut Vec<String>)) -> std::io::Result<()> {
    let mut lines = read_pad(user);
    let range = match section(&lines, port) {
        Some(range) => range,
        None => {
            lines.push(format!("[GCPad{port}]"));
            lines.len()..lines.len()
        }
    };
    let mut body = lines[range.clone()].to_vec();
    edit(&mut body);
    lines.splice(range, body);
    write_pad(user, &lines)
}

/// A port's Device, None when it has none (the port is unplugged).
fn device(body: &[String]) -> Option<&str> {
    body.iter()
        .find_map(|l| value(l, "Device"))
        .filter(|d| !d.is_empty())
}

/// The gamepad a device names: `SDL/1/*` is the second (1).
fn sdl_index(device: &str) -> Option<u8> {
    device.strip_prefix("SDL/")?.split('/').next()?.parse().ok()
}

/// The gamepad control an alternative names, with its gamepad: `` `SDL/0/*:Button S` `` on any
/// port, or `` `Button S` `` on a port whose device is a gamepad.
fn gamepad_control<'a>(alternative: &'a str, port_device: Option<&'a str>) -> Option<(u8, &'a str)> {
    let (device, control) = device_control(alternative, port_device)?;
    Some((sdl_index(device)?, control))
}

/// The one control an alternative names on any device but the keyboard, with that device. A Dolphin
/// profile can name a gamepad through XInput or evdev instead of SDL.
fn device_control<'a>(alternative: &'a str, port_device: Option<&'a str>) -> Option<(&'a str, &'a str)> {
    let inner = alternative.strip_prefix('`')?.strip_suffix('`')?;
    if inner.contains('`') {
        return None;
    }
    let (device, control) = match inner.rsplit_once(':') {
        Some((device, control)) if device.contains('/') => (device, control),
        _ => (port_device?, inner),
    };
    (!is_keyboard_device(device)).then_some((device, control))
}

/// The control an alternative names on the port's gamepad: SDL's `gamepad`, or one from Dolphin's
/// own setup. Another SDL gamepad's is None.
fn port_control<'a>(alternative: &'a str, port_device: Option<&'a str>, gamepad: u8) -> Option<&'a str> {
    let (device, control) = device_control(alternative, port_device)?;
    sdl_index(device).is_none_or(|n| n == gamepad).then_some(control)
}

/// An XInput control by SDL's name for it. Only the face buttons differ.
fn sdl_name(control: &str) -> &str {
    match control {
        "Button A" => "Button S",
        "Button B" => "Button E",
        "Button X" => "Button W",
        "Button Y" => "Button N",
        _ => control,
    }
}

/// What plays a port.
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum PortDevice {
    /// The keyboard: always plugged in.
    Keyboard,
    /// A gamepad (0 is the first): plugged in while it's connected.
    Gamepad(u8),
    /// A device from Dolphin's own setup, by its name.
    Other(String),
    /// Nothing: the port is unplugged.
    Unplugged,
}

fn port_device(device: Option<&str>) -> PortDevice {
    match device {
        None => PortDevice::Unplugged,
        Some(d) if is_keyboard_device(d) => PortDevice::Keyboard,
        Some(d) => match sdl_index(d) {
            Some(n) => PortDevice::Gamepad(n),
            None => PortDevice::Other(d.rsplit('/').next().unwrap_or(d).to_string()),
        },
    }
}

/// A port's mapping as the Controls page shows it.
pub struct PortBindings {
    pub device: PortDevice,
    /// The gamepad its gamepad buttons are on (0 is the first).
    pub gamepad: u8,
    /// Each of PAD_INPUTS' keyboard keys, as people read them, by its GCPadNew.ini key.
    pub keys: std::collections::HashMap<&'static str, Vec<String>>,
    /// Each of PAD_INPUTS' gamepad controls, by SDL's names ("Button S").
    pub buttons: std::collections::HashMap<&'static str, Vec<String>>,
}

/// The gamepad a port's buttons are on: the one they name, else its device's, else the port's own
/// (port 1 the first gamepad, port 2 the second).
fn body_gamepad(body: &[String], port: u8) -> u8 {
    let device = device(body);
    body.iter()
        .filter(|l| value(l, "Device").is_none())
        .filter_map(|l| l.split_once('=').map(|(_, v)| v))
        .flat_map(alternatives)
        .find_map(|a| gamepad_control(a, device).map(|(n, _)| n))
        .or_else(|| device.and_then(sdl_index))
        .unwrap_or(port.saturating_sub(1))
}

fn body_bindings(body: &[String], port: u8) -> PortBindings {
    let dev = device(body);
    let keyboard_port = dev.is_some_and(is_keyboard_device);
    let gamepad = body_gamepad(body, port);
    let mut keys = std::collections::HashMap::new();
    let mut buttons = std::collections::HashMap::new();
    for input in PAD_INPUTS {
        let alts: Vec<&str> = body
            .iter()
            .find_map(|l| value(l, input.key))
            .map(alternatives)
            .unwrap_or_default();
        keys.insert(
            input.key,
            alts.iter()
                .filter_map(|a| keyboard_key(a, keyboard_port))
                .map(key_label)
                .collect(),
        );
        buttons.insert(
            input.key,
            alts.iter()
                .filter(|a| keyboard_key(a, keyboard_port).is_none())
                .filter_map(|a| port_control(a, dev, gamepad))
                .map(str::to_string)
                .collect(),
        );
    }
    PortBindings { device: port_device(dev), gamepad, keys, buttons }
}

/// Port 1's or port 2's mapping.
pub fn port_bindings(user: &Path, port: u8) -> PortBindings {
    let lines = read_pad(user);
    let body = section(&lines, port).map(|r| lines[r].to_vec()).unwrap_or_default();
    body_bindings(&body, port)
}

/// Rewrites one of PAD_INPUTS' lines, keeping the alternatives `keep` allows, then adding `new`
/// (first, or last); a line the port didn't have yet is added.
fn rewrite_inputs(
    body: &mut Vec<String>,
    input: &str,
    keep: impl Fn(&str, &str) -> bool,
    new: Option<String>,
    first: bool,
) {
    let mut found = false;
    for line in body.iter_mut() {
        let Some((k, v)) = line.split_once('=') else {
            continue;
        };
        let k = k.trim().to_string();
        if !PAD_INPUTS.iter().any(|p| p.key == k) {
            continue;
        }
        let mut kept: Vec<String> = alternatives(v)
            .into_iter()
            .filter(|a| keep(&k, a))
            .map(str::to_string)
            .collect();
        if k == input {
            found = true;
            if let Some(new) = &new {
                if first {
                    kept.insert(0, new.clone());
                } else {
                    kept.push(new.clone());
                }
            }
        }
        *line = format!("{k} = {}", kept.join(" | "));
    }
    if let (false, Some(new)) = (found, new) {
        let end = body
            .iter()
            .rposition(|l| !l.trim().is_empty())
            .map_or(body.len(), |n| n + 1);
        body.insert(end, format!("{input} = {new}"));
    }
}

/// A bare alternative (`` `X` ``) named for `device` (`` `DInput/0/Keyboard Mouse:X` ``), so it
/// keeps its meaning when the port's device changes. Anything else stays as written.
fn qualify(alternative: &str, device: &str) -> String {
    match alternative.strip_prefix('`').and_then(|a| a.strip_suffix('`')) {
        Some(inner) if !inner.contains('`') && !inner.contains(':') => format!("`{device}:{inner}`"),
        None if alternative.chars().all(|c| c.is_ascii_alphanumeric() || c == '_') => {
            format!("`{device}:{alternative}`")
        }
        _ => alternative.to_string(),
    }
}

/// Picks a port's device from what it's bound to. Port 1 is always the keyboard, so it's always
/// plugged in. Port 2 is the keyboard when it has keys, else its gamepad, plugged in while that's
/// connected, else nothing. A device from Dolphin's own setup stays.
fn settle_device(body: &mut Vec<String>, port: u8) {
    let old = device(body).map(str::to_string);
    if let PortDevice::Other(_) = port_device(old.as_deref()) {
        return;
    }
    let bindings = body_bindings(body, port);
    let has_keys = bindings.keys.values().any(|k| !k.is_empty());
    let controls: Vec<&str> = body
        .iter()
        .filter(|l| value(l, "Device").is_none())
        .filter_map(|l| l.split_once('=').map(|(_, v)| v))
        .flat_map(alternatives)
        .filter_map(|a| device_control(a, old.as_deref()).map(|(device, _)| device))
        .collect();
    let new = if port == 1 || has_keys {
        Some(keyboard_device().to_string())
    } else if controls.iter().any(|d| sdl_index(d).is_some()) {
        Some(format!("SDL/{}/*", bindings.gamepad))
    } else {
        controls.first().map(|d| d.to_string())
    };
    // Any backend's keyboard (Dolphin's own, from another session type) is still the keyboard.
    let same_keyboard = new.as_deref().is_some_and(is_keyboard_device) && old.as_deref().is_some_and(is_keyboard_device);
    if new == old || same_keyboard {
        return;
    }
    change_device(body, new);
}

/// Binds `name` (the emulator's name for a key) to one of PAD_INPUTS on a port, in place of its
/// keyboard keys, or with None, clears them. Its gamepad buttons stay. A key bound elsewhere on
/// the port moves here.
pub fn set_key(user: &Path, port: u8, input: &str, name: Option<&str>) -> std::io::Result<()> {
    edit_port(user, port, |body| {
        if name.is_some() && device(body).is_none() {
            // A key plugs the port in as the keyboard's.
            body.retain(|l| value(l, "Device").is_none());
            body.insert(0, format!("Device = {}", keyboard_device()));
        }
        let keyboard_port = device(body).is_some_and(is_keyboard_device);
        let new = name.map(|name| {
            if keyboard_port {
                format!("`{name}`")
            } else {
                format!("`{}:{name}`", keyboard_device())
            }
        });
        rewrite_inputs(
            body,
            input,
            |k, a| keyboard_key(a, keyboard_port).is_none_or(|key| Some(key) != name && k != input),
            new,
            true,
        );
        settle_device(body, port);
    })
}

/// Binds a gamepad control (SDL's name, "Button S") to one of PAD_INPUTS on a port, on the port's
/// gamepad, in place of its gamepad controls, or with None, clears them. Its keys stay. A control
/// bound elsewhere on the port moves here.
pub fn set_button(user: &Path, port: u8, input: &str, control: Option<&str>) -> std::io::Result<()> {
    edit_port(user, port, |body| {
        let dev = device(body).map(str::to_string);
        let keyboard_port = dev.as_deref().is_some_and(is_keyboard_device);
        let gamepad = body_gamepad(body, port);
        let new = control.map(|c| format!("`SDL/{gamepad}/*:{c}`"));
        rewrite_inputs(
            body,
            input,
            |k, a| {
                if keyboard_key(a, keyboard_port).is_some() {
                    return true;
                }
                match port_control(a, dev.as_deref(), gamepad) {
                    Some(c) => k != input && Some(c) != control,
                    None => true,
                }
            },
            new,
            false,
        );
        settle_device(body, port);
    })
}

/// Moves a port's gamepad buttons to another gamepad (0 is the first). A port with none gets
/// Podrace's gamepad layout on it. Buttons a Dolphin profile put on XInput come along; those on
/// another kind of device, whose names SDL doesn't share, make way for the layout.
pub fn set_gamepad(user: &Path, port: u8, gamepad: u8) -> std::io::Result<()> {
    edit_port(user, port, |body| {
        let dev = device(body).map(str::to_string);
        for line in body.iter_mut() {
            let Some((k, v)) = line.split_once('=') else {
                continue;
            };
            let k = k.trim();
            if !PAD_INPUTS.iter().any(|p| p.key == k) {
                continue;
            }
            let moved: Vec<String> = alternatives(v)
                .into_iter()
                .filter_map(|a| match device_control(a, dev.as_deref()) {
                    Some((d, _)) if sdl_index(d).is_some() => Some(a.to_string()),
                    Some((d, c)) if d.starts_with("XInput/") => {
                        Some(format!("`SDL/{gamepad}/*:{}`", sdl_name(c)))
                    }
                    Some(_) => None,
                    None => Some(a.to_string()),
                })
                .collect();
            *line = format!("{k} = {}", moved.join(" | "));
        }
        let has_buttons = body
            .iter()
            .filter(|l| value(l, "Device").is_none())
            .filter_map(|l| l.split_once('=').map(|(_, v)| v))
            .flat_map(alternatives)
            .any(|a| gamepad_control(a, dev.as_deref()).is_some() && keyboard_key(a, false).is_none());
        if has_buttons {
            let old = format!("SDL/{}/", body_gamepad(body, port));
            let new = format!("SDL/{gamepad}/");
            for line in body.iter_mut() {
                *line = line.replace(&old, &new);
            }
        } else {
            for line in gamepad_layout(gamepad).lines() {
                let (k, v) = line.split_once(" = ").expect("the layout's lines are keys");
                match body.iter_mut().find(|l| value(l, k).is_some()) {
                    Some(l) if value(l, k).is_some_and(str::is_empty) => *l = line.to_string(),
                    Some(l) => l.push_str(&format!(" | {v}")),
                    None => body.push(line.to_string()),
                }
            }
        }
        settle_device(body, port);
    })
}

/// Puts one port back to Podrace's default.
pub fn reset_port(user: &Path, port: u8) -> std::io::Result<()> {
    edit_port(user, port, |body| {
        *body = default_port(port).lines().map(str::to_string).collect();
    })
}

/// A gamepad control the Controls page offers: SDL's name, a short label and a long one.
pub const GAMEPAD_CONTROLS: &[(&str, &str, &str)] = &[
    ("Button S", "South", "South face button (Xbox A, PlayStation Cross)"),
    ("Button E", "East", "East face button (Xbox B, PlayStation Circle)"),
    ("Button W", "West", "West face button (Xbox X, PlayStation Square)"),
    ("Button N", "North", "North face button (Xbox Y, PlayStation Triangle)"),
    ("Shoulder L", "LB", "Left bumper (LB, L1)"),
    ("Shoulder R", "RB", "Right bumper (RB, R1)"),
    ("Trigger L", "LT", "Left trigger (LT, L2)"),
    ("Trigger R", "RT", "Right trigger (RT, R2)"),
    ("Start", "Start", "Start (Menu, Options)"),
    ("Back", "Back", "Back (View, Share, Select)"),
    ("Guide", "Guide", "Guide (Xbox, PS button)"),
    ("Thumb L", "L3", "Left stick press (L3)"),
    ("Thumb R", "R3", "Right stick press (R3)"),
    ("Pad N", "D-pad Up", "D-pad up"),
    ("Pad S", "D-pad Down", "D-pad down"),
    ("Pad W", "D-pad Left", "D-pad left"),
    ("Pad E", "D-pad Right", "D-pad right"),
    ("Left Y+", "LS Up", "Left stick up"),
    ("Left Y-", "LS Down", "Left stick down"),
    ("Left X-", "LS Left", "Left stick left"),
    ("Left X+", "LS Right", "Left stick right"),
    ("Right Y+", "RS Up", "Right stick up"),
    ("Right Y-", "RS Down", "Right stick down"),
    ("Right X-", "RS Left", "Right stick left"),
    ("Right X+", "RS Right", "Right stick right"),
    ("Paddle 1", "Paddle 1", "Paddle 1 (upper right)"),
    ("Paddle 2", "Paddle 2", "Paddle 2 (upper left)"),
    ("Paddle 3", "Paddle 3", "Paddle 3 (lower right)"),
    ("Paddle 4", "Paddle 4", "Paddle 4 (lower left)"),
    ("Misc 1", "Misc", "Share or capture button"),
    ("Touchpad", "Touchpad", "Touchpad press"),
];

/// A gamepad control for people: "Button S" reads as South.
pub fn gamepad_label(control: &str) -> String {
    GAMEPAD_CONTROLS
        .iter()
        .find(|c| c.0 == control)
        .map_or_else(|| control.to_string(), |c| c.1.to_string())
}

#[cfg(test)]
mod tests {
    use super::*;

    fn temp_user(name: &str) -> PathBuf {
        let user = std::env::temp_dir().join(format!("podrace-{name}-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&user);
        std::fs::create_dir_all(config_dir(&user)).unwrap();
        user
    }

    /// Port 1's line for `key`.
    fn pad_line(user: &Path, key: &str) -> String {
        pad_line_in(user, 1, key)
    }

    fn pad_line_in(user: &Path, port: u8, key: &str) -> String {
        let lines = read_pad(user);
        section(&lines, port)
            .and_then(|r| lines[r].iter().find(|l| value(l, key).is_some()).cloned())
            .unwrap_or_default()
    }

    fn keys(user: &Path, port: u8, input: &str) -> Vec<String> {
        port_bindings(user, port).keys[input].clone()
    }

    fn buttons(user: &Path, port: u8, input: &str) -> Vec<String> {
        port_bindings(user, port).buttons[input].clone()
    }

    /// Dolphin matches key names exactly, so every key in the default must be one this platform's
    /// backend has.
    #[test]
    fn default_keys_use_this_platforms_names() {
        let names: Vec<&str> = KEYS.iter().map(platform_name).chain(["Shift", "Ctrl"]).collect();
        for line in default_pad().lines().filter(|l| !l.starts_with('[') && value(l, "Device").is_none()) {
            let (_, v) = line.split_once('=').unwrap();
            for key in alternatives(v).into_iter().filter_map(|a| keyboard_key(a, true)) {
                if !key.contains(':') {
                    assert!(names.contains(&key), "{key} in {line}");
                }
            }
        }
    }

    #[test]
    fn port_two_is_the_second_gamepad_and_has_no_keys() {
        let user = temp_user("port-two");
        reset_defaults(&user).unwrap();
        let two = port_bindings(&user, 2);
        assert_eq!(two.device, PortDevice::Gamepad(1));
        assert_eq!(two.gamepad, 1);
        assert!(two.keys.values().all(Vec::is_empty));
        assert_eq!(two.buttons["Buttons/A"], ["Button S"]);
        assert_eq!(two.buttons["Main Stick/Modifier"], Vec::<String>::new());
        let one = port_bindings(&user, 1);
        assert_eq!(one.device, PortDevice::Keyboard);
        assert_eq!(one.gamepad, 0);
        assert_eq!(one.buttons["Buttons/A"], ["Button S"]);
        std::fs::remove_dir_all(&user).unwrap();
    }

    #[test]
    fn the_old_stock_mapping_moves_to_this_platforms_names() {
        let user = temp_user("stock-pad");
        std::fs::write(config_dir(&user).join("GCPadNew.ini"), bundled_pad()).unwrap();
        ensure_defaults(&user).unwrap();
        assert_eq!(keys(&user, 1, "Buttons/Start"), ["Enter"]);
        assert_eq!(keys(&user, 1, "Main Stick/Up"), ["Up"]);
        assert_eq!(keys(&user, 1, "Main Stick/Modifier"), ["Shift"]);
        assert_eq!(port_bindings(&user, 2).device, PortDevice::Gamepad(1));
        std::fs::remove_dir_all(&user).unwrap();
    }

    #[test]
    fn a_mapping_without_port_two_gets_it_and_keeps_port_one() {
        let user = temp_user("add-port-two");
        let own = "[GCPad1]\nDevice = DInput/0/Keyboard Mouse\nButtons/A = `M`";
        std::fs::write(config_dir(&user).join("GCPadNew.ini"), own).unwrap();
        ensure_defaults(&user).unwrap();
        let text = std::fs::read_to_string(config_dir(&user).join("GCPadNew.ini")).unwrap();
        assert!(text.starts_with(&format!("{own}\n[GCPad2]\nDevice = SDL/1/*\n")), "{text}");
        // Once is enough.
        ensure_defaults(&user).unwrap();
        assert_eq!(std::fs::read_to_string(config_dir(&user).join("GCPadNew.ini")).unwrap(), text);
        std::fs::remove_dir_all(&user).unwrap();
    }

    #[test]
    fn a_new_key_keeps_the_gamepad_and_moves_from_where_it_was() {
        let user = temp_user("bind");
        reset_defaults(&user).unwrap();
        // Z is B's key: it moves to A, and B is left with only its gamepad button.
        set_key(&user, 1, "Buttons/A", Some("Z")).unwrap();
        assert_eq!(pad_line(&user, "Buttons/A"), "Buttons/A = `Z` | `SDL/0/*:Button S`");
        assert_eq!(pad_line(&user, "Buttons/B"), "Buttons/B = `SDL/0/*:Button W`");
        assert_eq!(keys(&user, 1, "Buttons/B"), Vec::<String>::new());
        set_key(&user, 1, "Buttons/A", None).unwrap();
        assert_eq!(pad_line(&user, "Buttons/A"), "Buttons/A = `SDL/0/*:Button S`");
        // An input that wasn't in the file gets a line.
        set_key(&user, 1, "Main Stick/Modifier", None).unwrap();
        set_key(&user, 1, "D-Pad/Up", Some("Shift")).unwrap();
        assert_eq!(keys(&user, 1, "D-Pad/Up"), ["Shift"]);
        // Port 2 is left alone.
        assert_eq!(std::fs::read_to_string(config_dir(&user).join("GCPadNew.ini")).unwrap().split("[GCPad2]\n").nth(1).unwrap(), default_port(2));
        std::fs::remove_dir_all(&user).unwrap();
    }

    #[test]
    fn a_gamepad_button_keeps_the_keys_and_moves_from_where_it_was() {
        let user = temp_user("button");
        reset_defaults(&user).unwrap();
        // Button W is B's: it moves to A, after A's key.
        set_button(&user, 1, "Buttons/A", Some("Button W")).unwrap();
        assert_eq!(pad_line(&user, "Buttons/A"), "Buttons/A = `X` | `SDL/0/*:Button W`");
        assert_eq!(pad_line(&user, "Buttons/B"), "Buttons/B = `Z`");
        set_button(&user, 1, "Main Stick/Modifier", Some("Thumb L")).unwrap();
        assert_eq!(buttons(&user, 1, "Main Stick/Modifier"), ["Thumb L"]);
        set_button(&user, 1, "Buttons/A", None).unwrap();
        assert_eq!(pad_line(&user, "Buttons/A"), "Buttons/A = `X`");
        std::fs::remove_dir_all(&user).unwrap();
    }

    #[test]
    fn port_two_plugs_in_by_what_it_is_bound_to() {
        let user = temp_user("port-two-device");
        reset_defaults(&user).unwrap();
        // A key makes it the keyboard's, always plugged in; its gamepad buttons stay on gamepad 2.
        set_key(&user, 2, "Buttons/Start", Some("P")).unwrap();
        let two = port_bindings(&user, 2);
        assert_eq!(two.device, PortDevice::Keyboard);
        assert_eq!(two.keys["Buttons/Start"], ["P"]);
        assert_eq!(two.buttons["Buttons/Start"], ["Start"]);
        assert_eq!(two.gamepad, 1);
        // Without keys it's the gamepad's again.
        set_key(&user, 2, "Buttons/Start", None).unwrap();
        assert_eq!(port_bindings(&user, 2).device, PortDevice::Gamepad(1));
        // Another gamepad moves every button, and the device with them.
        set_gamepad(&user, 2, 2).unwrap();
        let two = port_bindings(&user, 2);
        assert_eq!(two.device, PortDevice::Gamepad(2));
        assert_eq!(two.buttons["Buttons/A"], ["Button S"]);
        assert_eq!(pad_line_in(&user, 2, "Triggers/L-Analog"), "Triggers/L-Analog = `SDL/2/*:Trigger L`");
        // With nothing bound it's unplugged.
        for input in PAD_INPUTS {
            set_button(&user, 2, input.key, None).unwrap();
        }
        let lines = read_pad(&user);
        let body = &lines[section(&lines, 2).unwrap()];
        assert_eq!(device(body), Some("SDL/2/*"), "the analog triggers still name it");
        std::fs::remove_dir_all(&user).unwrap();
    }

    #[test]
    fn a_gamepad_for_a_port_without_one_brings_the_layout() {
        let user = temp_user("layout");
        std::fs::write(
            config_dir(&user).join("GCPadNew.ini"),
            "[GCPad1]\nDevice = DInput/0/Keyboard Mouse\nButtons/A = `X`\n[GCPad2]\n",
        )
        .unwrap();
        assert_eq!(port_bindings(&user, 2).device, PortDevice::Unplugged);
        set_gamepad(&user, 1, 3).unwrap();
        assert_eq!(pad_line(&user, "Buttons/A"), "Buttons/A = `X` | `SDL/3/*:Button S`");
        assert_eq!(buttons(&user, 1, "C-Stick/Up"), ["Right Y+"]);
        assert_eq!(port_bindings(&user, 1).device, PortDevice::Keyboard);
        assert_eq!(port_bindings(&user, 2).device, PortDevice::Unplugged);
        std::fs::remove_dir_all(&user).unwrap();
    }

    #[test]
    fn keys_on_a_gamepad_port_name_the_keyboard() {
        let user = temp_user("gamepad-port");
        std::fs::write(
            config_dir(&user).join("GCPadNew.ini"),
            "[GCPad1]\nDevice = XInput/0/Gamepad\nButtons/A = `Button A`\n[GCPad2]\nDevice = DInput/0/Keyboard Mouse\nButtons/A = `X`\n",
        )
        .unwrap();
        assert_eq!(keys(&user, 1, "Buttons/A"), Vec::<String>::new());
        assert_eq!(port_bindings(&user, 1).device, PortDevice::Other("Gamepad".into()));
        set_key(&user, 1, "Buttons/A", Some("X")).unwrap();
        assert_eq!(
            pad_line(&user, "Buttons/A"),
            format!("Buttons/A = `{}:X` | `Button A`", keyboard_device())
        );
        assert_eq!(keys(&user, 1, "Buttons/A"), ["X"]);
        // Dolphin's device stays, and port 2 is left alone.
        assert_eq!(port_bindings(&user, 1).device, PortDevice::Other("Gamepad".into()));
        assert_eq!(read_pad(&user).last().unwrap(), "Buttons/A = `X`");
        std::fs::remove_dir_all(&user).unwrap();
    }

    #[test]
    fn buttons_dolphin_put_on_xinput_show_change_clear_and_move() {
        let user = temp_user("xinput");
        let write = || {
            std::fs::write(
                config_dir(&user).join("GCPadNew.ini"),
                "[GCPad1]\nDevice = DInput/0/Keyboard Mouse\n\
                 Buttons/A = `X` | `XInput/0/Gamepad:Button A`\n\
                 Buttons/B = `XInput/0/Gamepad:Button B`\n\
                 Buttons/X = `XInput/0/Gamepad:Button X` & `XInput/0/Gamepad:Back`\n",
            )
            .unwrap();
        };
        write();
        assert_eq!(buttons(&user, 1, "Buttons/A"), ["Button A"]);
        assert_eq!(keys(&user, 1, "Buttons/A"), ["X"]);
        set_button(&user, 1, "Buttons/A", Some("Button E")).unwrap();
        assert_eq!(pad_line(&user, "Buttons/A"), "Buttons/A = `X` | `SDL/0/*:Button E`");
        set_button(&user, 1, "Buttons/B", None).unwrap();
        assert_eq!(pad_line(&user, "Buttons/B"), "Buttons/B = ");
        // A combination isn't one button, so it stays as Dolphin wrote it.
        let combined = "Buttons/X = `XInput/0/Gamepad:Button X` & `XInput/0/Gamepad:Back`";
        assert_eq!(pad_line(&user, "Buttons/X"), combined);

        write();
        set_gamepad(&user, 1, 1).unwrap();
        assert_eq!(pad_line(&user, "Buttons/A"), "Buttons/A = `X` | `SDL/1/*:Button S`");
        assert_eq!(pad_line(&user, "Buttons/B"), "Buttons/B = `SDL/1/*:Button E`");
        assert_eq!(pad_line(&user, "Buttons/X"), combined);

        // Port 2 stays plugged in on it once its keys go.
        std::fs::write(
            config_dir(&user).join("GCPadNew.ini"),
            "[GCPad2]\nDevice = DInput/0/Keyboard Mouse\nButtons/A = `X` | `XInput/0/Gamepad:Button A`\n",
        )
        .unwrap();
        set_key(&user, 2, "Buttons/A", None).unwrap();
        assert_eq!(port_bindings(&user, 2).device, PortDevice::Other("Gamepad".into()));
        std::fs::remove_dir_all(&user).unwrap();
    }

    #[test]
    fn a_bare_gamepad_button_keeps_its_gamepad_when_port_two_takes_keys() {
        let user = temp_user("qualify");
        std::fs::write(
            config_dir(&user).join("GCPadNew.ini"),
            "[GCPad1]\nDevice = DInput/0/Keyboard Mouse\n[GCPad2]\nDevice = SDL/1/*\nButtons/A = `Button S`\n",
        )
        .unwrap();
        assert_eq!(buttons(&user, 2, "Buttons/A"), ["Button S"]);
        set_key(&user, 2, "Buttons/B", Some("M")).unwrap();
        assert_eq!(pad_line_in(&user, 2, "Buttons/A"), "Buttons/A = `SDL/1/*:Button S`");
        assert_eq!(buttons(&user, 2, "Buttons/A"), ["Button S"]);
        std::fs::remove_dir_all(&user).unwrap();
    }

    #[test]
    fn port_two_comes_from_dolphin_only_when_dolphin_plugs_it_in() {
        let user = temp_user("import-port-two");
        let dolphin = temp_user("import-port-two-dolphin");
        let from = config_dir(&dolphin);
        std::fs::write(
            from.join("GCPadNew.ini"),
            "[GCPad1]\nDevice = DInput/0/Keyboard Mouse\nButtons/A = `X`\n[GCPad2]\nDevice = DInput/0/Keyboard Mouse\nButtons/A = `M`\n",
        )
        .unwrap();
        std::fs::write(from.join("Dolphin.ini"), "[Core]\nSIDevice0 = 6\nSIDevice1 = 0\n").unwrap();
        let note = import_from_dolphin(&user, &from).unwrap();
        assert!(note.contains("Port 2 stays as it was"), "{note}");
        assert_eq!(keys(&user, 1, "Buttons/A"), ["X"]);
        assert_eq!(port_bindings(&user, 2).device, PortDevice::Gamepad(1));
        // Players reported a keyboard on Dolphin's port 2 that never reached the game.
        std::fs::write(from.join("Dolphin.ini"), "[Core]\nSIDevice1 = 6\n").unwrap();
        let note = import_from_dolphin(&user, &from).unwrap();
        assert!(note.contains("Port 2: Dolphin's keys."), "{note}");
        assert_eq!(port_bindings(&user, 2).device, PortDevice::Keyboard);
        assert_eq!(keys(&user, 2, "Buttons/A"), ["M"]);
        // A GCPadNew.ini on its own keeps port 2 too.
        std::fs::remove_file(from.join("Dolphin.ini")).unwrap();
        reset_defaults(&user).unwrap();
        import_from_dolphin(&user, &from).unwrap();
        assert_eq!(keys(&user, 2, "Buttons/A"), ["M"]);
        // A port 2 with no device stays as it was.
        reset_defaults(&user).unwrap();
        std::fs::write(from.join("GCPadNew.ini"), "[GCPad1]\nDevice = DInput/0/Keyboard Mouse\n[GCPad2]\nDevice = \n").unwrap();
        import_from_dolphin(&user, &from).unwrap();
        assert_eq!(port_bindings(&user, 2).device, PortDevice::Gamepad(1));
        std::fs::remove_dir_all(&user).unwrap();
        std::fs::remove_dir_all(&dolphin).unwrap();
    }

    #[test]
    fn a_dolphin_gamepad_comes_over_as_the_pages_gamepad_with_keys_on_port_one() {
        let user = temp_user("import-gamepad");
        let dolphin = temp_user("import-gamepad-dolphin");
        let from = config_dir(&dolphin);
        std::fs::write(
            from.join("GCPadNew.ini"),
            "[GCPad1]\nDevice = SDL/0/Xbox Series X Controller\nButtons/A = `Button E`\nMain Stick/Dead Zone = 12.0\n\
             [GCPad2]\nDevice = SDL/1/DualSense Wireless Controller\nButtons/A = `Button S`\n\
             [GCPad3]\nDevice = DInput/0/Keyboard Mouse\n",
        )
        .unwrap();
        std::fs::write(from.join("Dolphin.ini"), "[Core]\nSIDevice0 = 6\nSIDevice1 = 6\n").unwrap();
        let note = import_from_dolphin(&user, &from).unwrap();
        assert!(note.contains("Port 1: Dolphin's gamepad 1, with Podrace's keys"), "{note}");
        assert!(note.contains("Port 2: Dolphin's gamepad 2."), "{note}");
        let one = port_bindings(&user, 1);
        assert_eq!(one.device, PortDevice::Keyboard);
        assert_eq!(one.buttons["Buttons/A"], ["Button E"]);
        assert_eq!(one.keys["Buttons/A"], ["X"]);
        assert_eq!(pad_line_in(&user, 1, "Buttons/A"), "Buttons/A = `X` | `SDL/0/*:Button E`");
        assert_eq!(pad_line_in(&user, 1, "Main Stick/Dead Zone"), "Main Stick/Dead Zone = 12.0");
        let two = port_bindings(&user, 2);
        assert_eq!(two.device, PortDevice::Gamepad(1));
        assert_eq!(two.buttons["Buttons/A"], ["Button S"]);
        // Only ports 1 and 2 come over.
        assert!(section(&read_pad(&user), 3).is_none());
        // A port Dolphin plays on the adapter keeps Podrace's, and keys on both ports are named.
        reset_defaults(&user).unwrap();
        set_key(&user, 2, "Buttons/A", Some("X")).unwrap();
        std::fs::write(from.join("Dolphin.ini"), "[Core]\nSIDevice0 = 12\nSIDevice1 = 0\n").unwrap();
        let note = import_from_dolphin(&user, &from).unwrap();
        assert!(note.contains("Port 1 stays as it was: Dolphin plays it on the GameCube adapter"), "{note}");
        assert!(note.contains("Both ports use X"), "{note}");
        assert_eq!(keys(&user, 1, "Buttons/A"), ["X"]);
        std::fs::remove_dir_all(&user).unwrap();
        std::fs::remove_dir_all(&dolphin).unwrap();
    }

    /// A mapping copied from Dolphin before port 2 could be set up keeps its port 2, which the
    /// emulator now plays.
    #[test]
    fn an_earlier_copy_keeps_its_keyboard_port_two() {
        let user = temp_user("earlier-copy");
        let copied = "[GCPad1]\nDevice = DInput/0/Keyboard Mouse\nButtons/A = `X`\n[GCPad2]\nDevice = DInput/0/Keyboard Mouse\nButtons/A = `M`\n";
        std::fs::write(config_dir(&user).join("GCPadNew.ini"), copied).unwrap();
        ensure_defaults(&user).unwrap();
        assert_eq!(std::fs::read_to_string(config_dir(&user).join("GCPadNew.ini")).unwrap(), copied);
        assert_eq!(port_bindings(&user, 2).device, PortDevice::Keyboard);
        std::fs::remove_dir_all(&user).unwrap();
    }

    #[test]
    fn dolphins_own_names_read_plainly() {
        let user = temp_user("dolphin-names");
        std::fs::write(
            config_dir(&user).join("GCPadNew.ini"),
            "[GCPad1]\nDevice = DInput/0/Keyboard Mouse\nButtons/Start = `RETURN`\nMain Stick/Up = UP\nButtons/A = `X` & `Z`\n",
        )
        .unwrap();
        assert_eq!(keys(&user, 1, "Buttons/Start"), ["Enter"]);
        assert_eq!(keys(&user, 1, "Main Stick/Up"), ["Up"]);
        // A combination isn't one key.
        assert_eq!(keys(&user, 1, "Buttons/A"), Vec::<String>::new());
        std::fs::remove_dir_all(&user).unwrap();
    }

    #[test]
    fn old_default_reset_moves_to_the_chord_and_reads_plainly() {
        let user = std::env::temp_dir().join(format!("podrace-controls-{}", std::process::id()));
        let config = config_dir(&user);
        std::fs::create_dir_all(&config).unwrap();
        std::fs::write(config.join("Hotkeys.ini"), old_default_hotkeys()).unwrap();
        ensure_defaults(&user).unwrap();
        assert_eq!(reset_binding(&user).as_deref(), Some("Ctrl+Shift+R"));

        // A player's own binding stays.
        std::fs::write(config.join("Hotkeys.ini"), "[Hotkeys]\nGeneral/Reset = `R` | @(Ctrl+F)\n").unwrap();
        ensure_defaults(&user).unwrap();
        assert_eq!(reset_binding(&user).as_deref(), Some("R|Ctrl+F"));
        std::fs::remove_dir_all(&user).unwrap();
    }
}
