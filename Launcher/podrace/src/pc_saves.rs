// SPDX-License-Identifier: GPL-2.0-or-later
//! The PC game's saves in co-op. Both games boot from the host's saves, as in Cantina: the host
//! sends them over the room's signal relay just before Start, and each launcher runs the linked
//! game from a folder of its own (`run_dir`) holding a copy of the executable, the install's data
//! linked in and those saves.
//!
//! The host's story slots live in `<data>/pc-host-saves`, apart from solo play, seeded from the
//! install the first time. Its options (`SWLEGO.BIN`: graphics effects, sound) come from the
//! install each run and go back to it afterwards, so a setting changed in either place carries.

use std::collections::BTreeMap;
use std::path::{Path, PathBuf};

use crate::pc::Install;

/// The options file, in the game's folder.
pub const OPTIONS: &str = "SWLEGO.BIN";
const OPTIONS_SIZE: usize = 512;
/// The files in each slot folder (`lsw_0`) and their sizes.
const SLOT_FILES: [(&str, usize); 2] = [("LSW.BIN", 532), ("CODE.BIN", 4)];
/// More slot folders than the game makes; a message with more is refused.
const MAX_SLOTS: usize = 16;
/// The signal that carries them.
const MESSAGE: &str = "pc_saves";

/// Save files by name: `SWLEGO.BIN`, or `lsw_<n>/LSW.BIN` and `lsw_<n>/CODE.BIN`.
pub type Saves = BTreeMap<String, Vec<u8>>;

/// The size of the save file `name`, or None for a name that isn't one.
fn size_of(name: &str) -> Option<usize> {
    if name == OPTIONS {
        return Some(OPTIONS_SIZE);
    }
    let (slot, file) = name.split_once('/')?;
    let digits = slot.strip_prefix("lsw_")?;
    if digits.is_empty() || digits.len() > 2 || !digits.bytes().all(|b| b.is_ascii_digit()) {
        return None;
    }
    SLOT_FILES
        .iter()
        .find(|(n, _)| *n == file)
        .map(|(_, size)| *size)
}

fn slots(saves: &Saves) -> usize {
    let mut slots: Vec<&str> = saves
        .keys()
        .filter_map(|n| n.split_once('/'))
        .map(|(s, _)| s)
        .collect();
    slots.dedup();
    slots.len()
}

/// Every file is a save file of its size, in no more slots than the game makes.
pub fn valid(saves: &Saves) -> bool {
    saves
        .iter()
        .all(|(name, bytes)| size_of(name) == Some(bytes.len()))
        && slots(saves) <= MAX_SLOTS
}

fn add(saves: &mut Saves, name: String, path: &Path) {
    let Some(size) = size_of(&name) else { return };
    // A file of another size is one the game was still writing, or not the game's.
    if let Ok(bytes) = std::fs::read(path) {
        if bytes.len() == size {
            saves.insert(name, bytes);
        }
    }
}

/// The saves in the game folder `dir`, matched in any case: Wine keeps the case the game asked
/// for, and Linux is strict.
pub fn read(dir: &Path) -> Saves {
    let mut saves = Saves::new();
    let Ok(entries) = std::fs::read_dir(dir) else {
        return saves;
    };
    for entry in entries.flatten() {
        let Some(name) = entry.file_name().to_str().map(str::to_owned) else {
            continue;
        };
        let path = entry.path();
        if name.eq_ignore_ascii_case(OPTIONS) {
            add(&mut saves, OPTIONS.into(), &path);
        } else if entry.file_type().is_ok_and(|t| t.is_dir()) {
            let slot = name.to_ascii_lowercase();
            if size_of(&format!("{slot}/{}", SLOT_FILES[0].0)).is_none() {
                continue;
            }
            for file in std::fs::read_dir(&path).into_iter().flatten().flatten() {
                if let Some(file_name) = file.file_name().to_str() {
                    let name = format!("{slot}/{}", file_name.to_ascii_uppercase());
                    add(&mut saves, name, &file.path());
                }
            }
        }
    }
    saves
}

/// Writes through a temporary file, so a crash never leaves half a save.
fn write_file(path: &Path, bytes: &[u8]) -> std::io::Result<()> {
    let temp = path.with_extension("tmp");
    std::fs::write(&temp, bytes)?;
    std::fs::rename(&temp, path)
}

/// Writes `saves` into the game folder `dir`.
pub fn write(dir: &Path, saves: &Saves) -> std::io::Result<()> {
    std::fs::create_dir_all(dir)?;
    for (name, bytes) in saves {
        if size_of(name).is_none() {
            continue;
        }
        let path = dir.join(name);
        if let Some(parent) = path.parent() {
            std::fs::create_dir_all(parent)?;
        }
        write_file(&path, bytes)?;
    }
    Ok(())
}

/// The signal the host sends before Start, with its saves as hex.
pub fn to_message(saves: &Saves) -> serde_json::Value {
    let files: serde_json::Map<String, serde_json::Value> = saves
        .iter()
        .map(|(name, bytes)| {
            (
                name.clone(),
                bytes
                    .iter()
                    .map(|b| format!("{b:02x}"))
                    .collect::<String>()
                    .into(),
            )
        })
        .collect();
    serde_json::json!({ MESSAGE: files })
}

/// The saves in a signal: None when it isn't one, Some(Err) when it is and doesn't hold saves.
pub fn from_message(data: &serde_json::Value) -> Option<Result<Saves, String>> {
    let files = data.get(MESSAGE)?;
    let parse = || {
        let mut saves = Saves::new();
        for (name, hex) in files.as_object()? {
            let hex = hex.as_str()?;
            if hex.len() % 2 != 0 || !hex.is_ascii() {
                return None;
            }
            let bytes = (0..hex.len())
                .step_by(2)
                .map(|i| u8::from_str_radix(&hex[i..i + 2], 16).ok())
                .collect::<Option<Vec<u8>>>()?;
            saves.insert(name.clone(), bytes);
        }
        valid(&saves).then_some(saves)
    };
    Some(parse().ok_or_else(|| "The host's saves didn't arrive whole.".to_string()))
}

/// The host's co-op saves.
pub fn host_dir(data: &Path) -> PathBuf {
    data.join("pc-host-saves")
}

/// The saves the host's run starts from: its co-op story slots and the install's options.
pub fn host(data: &Path, install: &Path) -> Saves {
    let dir = host_dir(data);
    let mut from_install = read(install);
    let options = from_install.remove(OPTIONS);
    if !dir.exists() {
        // The first co-op run picks up where solo play is; the folder marks it done.
        let _ = write(&dir, &from_install);
    }
    let mut saves = read(&dir);
    saves.remove(OPTIONS);
    if let Some(options) = options {
        saves.insert(OPTIONS.into(), options);
    }
    saves
}

/// After the host's run: its story slots back to the co-op saves, its options to the install.
pub fn keep(run_dir: &Path, data: &Path, install: &Path) -> std::io::Result<()> {
    let mut saves = read(run_dir);
    if let Some(options) = saves.remove(OPTIONS) {
        let path = crate::pc::entry(install, OPTIONS).unwrap_or_else(|| install.join(OPTIONS));
        write_file(&path, &options)?;
    }
    write(&host_dir(data), &saves)
}

/// Where a launcher runs the linked game from.
pub fn run_dir(data: &Path) -> PathBuf {
    data.join("pc-link")
}

/// Where a launcher plays back a PC replay from, isolated from the install and co-op saves.
pub fn playback_dir(data: &Path) -> PathBuf {
    data.join("pc-replay")
}

/// Removes temporary playback files without following the data link into the install.
pub fn cleanup(dir: &Path) {
    let _ = clear(dir);
}

/// Empties `dir` without following the data link into the install.
fn clear(dir: &Path) -> std::io::Result<()> {
    let Ok(entries) = std::fs::read_dir(dir) else {
        return Ok(());
    };
    for entry in entries.flatten() {
        let path = entry.path();
        let kind = entry.file_type()?;
        if kind.is_symlink() {
            // A Unix symlink is a file; a Windows junction is a directory.
            std::fs::remove_file(&path).or_else(|_| std::fs::remove_dir(&path))?;
        } else if kind.is_dir() {
            std::fs::remove_dir_all(&path)?;
        } else {
            std::fs::remove_file(&path)?;
        }
    }
    Ok(())
}

#[cfg(unix)]
fn link_dir(target: &Path, link: &Path) -> std::io::Result<()> {
    std::os::unix::fs::symlink(target, link)
}

/// A junction, which needs no rights a symlink would.
#[cfg(windows)]
fn link_dir(target: &Path, link: &Path) -> std::io::Result<()> {
    use std::os::windows::process::CommandExt;
    const CREATE_NO_WINDOW: u32 = 0x0800_0000;
    let status = std::process::Command::new("cmd")
        .arg("/C")
        .arg("mklink")
        .arg("/J")
        .arg(link)
        .arg(target)
        .creation_flags(CREATE_NO_WINDOW)
        .stdout(std::process::Stdio::null())
        .stderr(std::process::Stdio::null())
        .status()?;
    if status.success() {
        Ok(())
    } else {
        Err(std::io::Error::other(format!(
            "mklink /J failed ({status})"
        )))
    }
}

/// Sets `dir` up to run the game with `saves`: its own executable and Bink, the install's data
/// linked in, and nothing left from the last run.
pub fn prepare(dir: &Path, install: &Install, saves: &Saves) -> Result<(), String> {
    let fail = |what: &str, e: std::io::Error| format!("Couldn't {what} in {}: {e}", dir.display());
    clear(dir).map_err(|e| fail("clear the last run", e))?;
    std::fs::create_dir_all(dir).map_err(|e| fail("make the run folder", e))?;
    let root = std::path::absolute(&install.root).unwrap_or_else(|_| install.root.clone());
    std::fs::copy(&install.exe, dir.join(crate::pc::EXE_NAME))
        .map_err(|e| fail("copy the game", e))?;
    for name in ["binkw32.dll", "lego_data"] {
        let Some(source) = crate::pc::entry(&root, name) else {
            return Err(format!("{name} is missing from {}", root.display()));
        };
        let target = dir.join(source.file_name().unwrap_or(name.as_ref()));
        if source.is_dir() {
            link_dir(&source, &target).map_err(|e| fail("link the game's data", e))?;
        } else {
            std::fs::copy(&source, &target).map_err(|e| fail("copy Bink", e))?;
        }
    }
    write(dir, saves).map_err(|e| fail("write the saves", e))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn sample() -> Saves {
        Saves::from([
            (OPTIONS.to_string(), vec![1; 512]),
            ("lsw_0/LSW.BIN".to_string(), vec![2; 532]),
            ("lsw_0/CODE.BIN".to_string(), vec![3; 4]),
            ("lsw_5/LSW.BIN".to_string(), vec![4; 532]),
        ])
    }

    #[test]
    fn only_the_games_files_at_their_sizes_are_saves() {
        assert!(valid(&sample()));
        for bad in [
            "lsw_0/../x",
            "lsw_/LSW.BIN",
            "lsw_123/LSW.BIN",
            "LSW_0/LSW.BIN",
            "x/LSW.BIN",
            "a.bin",
        ] {
            assert!(
                !valid(&Saves::from([(bad.to_string(), vec![0; 532])])),
                "{bad}"
            );
        }
        assert!(!valid(&Saves::from([(OPTIONS.to_string(), vec![0; 511])])));
        let many: Saves = (0..17)
            .map(|i| (format!("lsw_{i}/CODE.BIN"), vec![0; 4]))
            .collect();
        assert!(!valid(&many));
    }

    #[test]
    fn reads_any_case_and_skips_what_isnt_a_save() {
        let dir = tempfile::tempdir().unwrap();
        std::fs::write(dir.path().join("swlego.bin"), [1; 512]).unwrap();
        std::fs::create_dir(dir.path().join("LSW_0")).unwrap();
        std::fs::write(dir.path().join("LSW_0/lsw.bin"), [2; 532]).unwrap();
        std::fs::write(dir.path().join("LSW_0/CODE.BIN"), [3; 3]).unwrap();
        std::fs::write(dir.path().join("LSW_0/other.txt"), b"x").unwrap();
        std::fs::create_dir(dir.path().join("lego_data")).unwrap();
        std::fs::write(dir.path().join("poo.txt"), b"").unwrap();
        let saves = read(dir.path());
        assert_eq!(saves.keys().collect::<Vec<_>>(), [OPTIONS, "lsw_0/LSW.BIN"]);
    }

    #[test]
    fn writes_and_reads_back() {
        let dir = tempfile::tempdir().unwrap();
        write(dir.path(), &sample()).unwrap();
        assert_eq!(read(dir.path()), sample());
    }

    #[test]
    fn the_message_round_trips_and_refuses_bad_saves() {
        let message = to_message(&sample());
        assert_eq!(from_message(&message), Some(Ok(sample())));
        assert_eq!(
            from_message(&to_message(&Saves::new())),
            Some(Ok(Saves::new()))
        );
        assert_eq!(from_message(&serde_json::json!({"sdp": "x"})), None);
        let bad = serde_json::json!({ "pc_saves": { "lsw_0/CODE.BIN": "0102030" } });
        assert!(matches!(from_message(&bad), Some(Err(_))));
        let bad = serde_json::json!({ "pc_saves": { "../evil": "01020304" } });
        assert!(matches!(from_message(&bad), Some(Err(_))));
    }

    #[test]
    fn the_host_starts_from_its_install_then_keeps_its_own_slots() {
        let install = tempfile::tempdir().unwrap();
        let data = tempfile::tempdir().unwrap();
        write(install.path(), &sample()).unwrap();
        assert_eq!(host(data.path(), install.path()), sample());

        // A co-op run changes a slot and the options.
        let run = tempfile::tempdir().unwrap();
        let mut played = sample();
        played.insert("lsw_0/LSW.BIN".into(), vec![9; 532]);
        played.insert(OPTIONS.into(), vec![8; 512]);
        write(run.path(), &played).unwrap();
        keep(run.path(), data.path(), install.path()).unwrap();

        // Solo play goes on separately; the options are shared.
        std::fs::write(install.path().join("lsw_0/LSW.BIN"), [7; 532]).unwrap();
        let next = host(data.path(), install.path());
        assert_eq!(next["lsw_0/LSW.BIN"], vec![9; 532]);
        assert_eq!(next[OPTIONS], vec![8; 512]);
        assert_eq!(read(install.path())[OPTIONS], vec![8; 512]);
    }

    #[test]
    fn prepares_a_fresh_folder_without_touching_the_install() {
        let install_dir = tempfile::tempdir().unwrap();
        let root = install_dir.path();
        std::fs::write(root.join(crate::pc::EXE_NAME), b"exe").unwrap();
        std::fs::write(root.join("binkw32.dll"), b"bink").unwrap();
        std::fs::create_dir(root.join("LEGO_DATA")).unwrap();
        std::fs::write(root.join("LEGO_DATA/a.dat"), b"data").unwrap();
        let install = Install {
            root: root.to_path_buf(),
            exe: root.join(crate::pc::EXE_NAME),
        };
        let data = tempfile::tempdir().unwrap();
        let dir = run_dir(data.path());
        prepare(&dir, &install, &sample()).unwrap();
        assert_eq!(read(&dir), sample());
        prepare(&dir, &install, &Saves::new()).unwrap();
        assert_eq!(std::fs::read(dir.join("LEGO_DATA/a.dat")).unwrap(), b"data");
        assert_eq!(std::fs::read(dir.join("binkw32.dll")).unwrap(), b"bink");
        assert!(read(&dir).is_empty());
        assert!(root.join("LEGO_DATA/a.dat").exists());
    }
}
