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

fn default_pad() -> String {
    let pad = bundled_pad();
    if cfg!(target_os = "linux") {
        // XInput2 uses XKeysymToString, which names the arrows Up, Down, Left and Right.
        pad.replace(" Arrow`", "`")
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
        Ok(existing) if cfg!(target_os = "linux") && existing == bundled_pad().as_bytes() => {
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

/// Where an installed Dolphin keeps its Config folder.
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
    dirs.retain(|d| d.join("GCPadNew.ini").exists());
    dirs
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
                    k.strip_prefix("@(")
                        .and_then(|k| k.strip_suffix(')'))
                        .unwrap_or(k)
                })
                .collect::<Vec<_>>()
                .join("|")
        })
        .filter(|binding| !binding.is_empty())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn old_default_reset_moves_to_the_chord_and_reads_plainly() {
        let user = std::env::temp_dir().join(format!("podrace-controls-{}", std::process::id()));
        let config = config_dir(&user);
        std::fs::create_dir_all(&config).unwrap();
        std::fs::write(config.join("Hotkeys.ini"), old_default_hotkeys()).unwrap();
        ensure_defaults(&user).unwrap();
        assert_eq!(reset_binding(&user).as_deref(), Some("Ctrl+Shift+R"));

        // A player's own binding stays.
        std::fs::write(
            config.join("Hotkeys.ini"),
            "[Hotkeys]\nGeneral/Reset = `R` | @(Ctrl+F)\n",
        )
        .unwrap();
        ensure_defaults(&user).unwrap();
        assert_eq!(reset_binding(&user).as_deref(), Some("R|Ctrl+F"));
        std::fs::remove_dir_all(&user).unwrap();
    }
}
