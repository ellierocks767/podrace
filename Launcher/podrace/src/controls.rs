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

fn bundled_pad() -> String {
    format!(
        "[GCPad1]\nDevice = {}\n{}",
        keyboard_device(),
        include_str!("../assets/GCPad1.ini")
    )
}

/// The bundled mapping names keys the way macOS's Quartz backend does. Dolphin matches key names
/// exactly, so the other platforms get their own backend's names.
fn default_pad() -> String {
    let pad = bundled_pad();
    if cfg!(target_os = "linux") {
        // XInput2 uses XKeysymToString, which names the arrows Up, Down, Left and Right.
        pad.replace(" Arrow`", "`")
    } else if cfg!(windows) {
        // DirectInput's names: RETURN, UP, DOWN, LEFT and RIGHT.
        pad.replace("`Return`", "`RETURN`")
            .replace("`Up Arrow`", "`UP`")
            .replace("`Down Arrow`", "`DOWN`")
            .replace("`Left Arrow`", "`LEFT`")
            .replace("`Right Arrow`", "`RIGHT`")
    } else {
        pad
    }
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

/// Writes missing defaults and repairs the old stock Linux arrow mappings and the old stock Reset.
pub fn ensure_defaults(user: &Path) -> std::io::Result<()> {
    let config = config_dir(user);
    std::fs::create_dir_all(&config)?;
    let pad = config.join("GCPadNew.ini");
    match std::fs::read(&pad) {
        Err(error) if error.kind() == std::io::ErrorKind::NotFound => {
            std::fs::write(&pad, default_pad())?;
        }
        // The stock mapping used macOS's key names everywhere, which left Start and the arrows
        // unbound on Linux and Windows.
        Ok(existing) if existing == bundled_pad().as_bytes() && bundled_pad() != default_pad() => {
            std::fs::write(&pad, default_pad())?;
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

/// Copies Dolphin's GameCube controller mapping (and its hotkeys, keeping Reset bound) here.
pub fn import_from_dolphin(user: &Path, from: &Path) -> std::io::Result<String> {
    let config = config_dir(user);
    std::fs::create_dir_all(&config)?;
    std::fs::copy(from.join("GCPadNew.ini"), config.join("GCPadNew.ini"))?;
    let mut note = format!(
        "Copied the GameCube controller mapping from {}.",
        from.display()
    );
    let lines = read_pad(user);
    let device = port_one(&lines)
        .and_then(|body| lines[body].iter().find_map(|l| value(l, "Device")).map(str::to_string));
    match device {
        Some(device) if is_keyboard_device(&device) => {}
        Some(device) => note.push_str(&format!(
            " Dolphin's port 1 uses {}, not the keyboard: set keys below to play on the keyboard too.",
            device.rsplit('/').next().unwrap_or(&device)
        )),
        None => note.push_str(" Dolphin's port 1 had nothing mapped: set keys below."),
    }
    if let Ok(hotkeys) = std::fs::read_to_string(from.join("Hotkeys.ini")) {
        let reset_bound = hotkeys
            .lines()
            .any(|l| l.trim_start().starts_with("General/Reset") && l.contains('='));
        if reset_bound {
            std::fs::write(config.join("Hotkeys.ini"), hotkeys)?;
            note.push_str(" Your Dolphin Reset hotkey came along too.");
        } else {
            note.push_str(" Dolphin had no Reset hotkey, so Podrace's (Ctrl+Shift+R) stays.");
        }
    }
    Ok(note)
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

/// Port 1's section of GCPadNew.ini as (line index range of its body).
fn port_one(lines: &[String]) -> Option<std::ops::Range<usize>> {
    let start = lines.iter().position(|l| l.trim() == "[GCPad1]")? + 1;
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

/// The keyboard keys bound to each of PAD_INPUTS on port 1, by its GCPadNew.ini key.
pub fn keyboard_bindings(user: &Path) -> std::collections::HashMap<&'static str, Vec<String>> {
    let lines = read_pad(user);
    let mut keys = std::collections::HashMap::new();
    let Some(body) = port_one(&lines) else {
        return keys;
    };
    let body = &lines[body];
    let keyboard_port = body
        .iter()
        .find_map(|l| value(l, "Device"))
        .is_some_and(is_keyboard_device);
    for input in PAD_INPUTS {
        let bound: Vec<String> = body
            .iter()
            .find_map(|l| value(l, input.key))
            .map(|v| {
                alternatives(v)
                    .into_iter()
                    .filter_map(|a| keyboard_key(a, keyboard_port))
                    .map(key_label)
                    .collect()
            })
            .unwrap_or_default();
        keys.insert(input.key, bound);
    }
    keys
}

/// Binds `name` (the emulator's name for a key) to one of PAD_INPUTS on port 1, in place of its
/// keyboard keys, or with None, clears them. Its gamepad buttons stay. A key bound elsewhere on
/// the port moves here.
pub fn set_key(user: &Path, input: &str, name: Option<&str>) -> std::io::Result<()> {
    let config = config_dir(user);
    std::fs::create_dir_all(&config)?;
    let mut lines = read_pad(user);
    if port_one(&lines).is_none() {
        lines.push("[GCPad1]".into());
    }
    let body = port_one(&lines).expect("port 1 was just added");
    let device_line = lines[body.clone()]
        .iter()
        .position(|l| value(l, "Device").is_some())
        .map(|n| body.start + n);
    let keyboard_port = match device_line {
        Some(n) => value(&lines[n], "Device").is_some_and(is_keyboard_device),
        None => {
            // A port with no device is a fresh one: make it the keyboard's.
            lines.insert(body.start, format!("Device = {}", keyboard_device()));
            true
        }
    };
    let body = port_one(&lines).expect("port 1 is there");
    let new = name.map(|name| {
        if keyboard_port {
            format!("`{name}`")
        } else {
            format!("`{}:{name}`", keyboard_device())
        }
    });
    let mut found = false;
    for i in body.clone() {
        let Some((k, v)) = lines[i].split_once('=') else {
            continue;
        };
        let k = k.trim().to_string();
        if !PAD_INPUTS.iter().any(|p| p.key == k) {
            continue;
        }
        let mut kept: Vec<String> = alternatives(v)
            .into_iter()
            .filter(|a| keyboard_key(a, keyboard_port).is_none_or(|key| Some(key) != name && k != input))
            .map(str::to_string)
            .collect();
        if k == input {
            kept.splice(0..0, new.clone());
            found = true;
        }
        lines[i] = format!("{k} = {}", kept.join(" | "));
    }
    if let (false, Some(new)) = (found, new) {
        lines.insert(body.end, format!("{input} = {new}"));
    }
    let mut text = lines.join("\n");
    text.push('\n');
    std::fs::write(config.join("GCPadNew.ini"), text)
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

    fn pad_line(user: &Path, key: &str) -> String {
        read_pad(user)
            .into_iter()
            .find(|l| value(l, key).is_some())
            .unwrap_or_default()
    }

    /// Dolphin matches key names exactly, so every key in the default must be one this platform's
    /// backend has.
    #[test]
    fn default_keys_use_this_platforms_names() {
        let names: Vec<&str> = KEYS.iter().map(platform_name).chain(["Shift", "Ctrl"]).collect();
        for line in default_pad().lines().skip(2) {
            let (_, v) = line.split_once('=').unwrap();
            for key in alternatives(v).into_iter().filter_map(|a| keyboard_key(a, true)) {
                if !key.contains(':') {
                    assert!(names.contains(&key), "{key} in {line}");
                }
            }
        }
    }

    #[test]
    fn the_old_stock_mapping_moves_to_this_platforms_names() {
        let user = temp_user("stock-pad");
        std::fs::write(config_dir(&user).join("GCPadNew.ini"), bundled_pad()).unwrap();
        ensure_defaults(&user).unwrap();
        let bindings = keyboard_bindings(&user);
        assert_eq!(bindings["Buttons/Start"], ["Enter"]);
        assert_eq!(bindings["Main Stick/Up"], ["Up"]);
        assert_eq!(bindings["Main Stick/Modifier"], ["Shift"]);
        std::fs::remove_dir_all(&user).unwrap();
    }

    #[test]
    fn a_new_key_keeps_the_gamepad_and_moves_from_where_it_was() {
        let user = temp_user("bind");
        reset_defaults(&user).unwrap();
        // Z is B's key: it moves to A, and B is left with only its gamepad button.
        set_key(&user, "Buttons/A", Some("Z")).unwrap();
        assert_eq!(pad_line(&user, "Buttons/A"), "Buttons/A = `Z` | `SDL/0/*:Button S`");
        assert_eq!(pad_line(&user, "Buttons/B"), "Buttons/B = `SDL/0/*:Button W`");
        assert_eq!(keyboard_bindings(&user)["Buttons/B"], Vec::<String>::new());
        set_key(&user, "Buttons/A", None).unwrap();
        assert_eq!(pad_line(&user, "Buttons/A"), "Buttons/A = `SDL/0/*:Button S`");
        // An input that wasn't in the file gets a line.
        set_key(&user, "Main Stick/Modifier", None).unwrap();
        set_key(&user, "D-Pad/Up", Some("Shift")).unwrap();
        assert_eq!(keyboard_bindings(&user)["D-Pad/Up"], ["Shift"]);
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
        assert_eq!(keyboard_bindings(&user)["Buttons/A"], Vec::<String>::new());
        set_key(&user, "Buttons/A", Some("X")).unwrap();
        assert_eq!(
            pad_line(&user, "Buttons/A"),
            format!("Buttons/A = `{}:X` | `Button A`", keyboard_device())
        );
        assert_eq!(keyboard_bindings(&user)["Buttons/A"], ["X"]);
        // Port 2 is left alone.
        assert!(read_pad(&user).iter().any(|l| l == "[GCPad2]"));
        assert_eq!(read_pad(&user).last().unwrap(), "Buttons/A = `X`");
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
        let bindings = keyboard_bindings(&user);
        assert_eq!(bindings["Buttons/Start"], ["Enter"]);
        assert_eq!(bindings["Main Stick/Up"], ["Up"]);
        // A combination isn't one key.
        assert_eq!(bindings["Buttons/A"], Vec::<String>::new());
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
