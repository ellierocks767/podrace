// SPDX-License-Identifier: GPL-2.0-or-later
//! The GameCube game's mods. Those that are part of Podrace come as files in the emulator's Sys folder, and
//! the player can add others (`mod_files`). `Launcher/gc/FORMAT.md` describes the `mod.gcm` in them and the
//! list of a run's mods that the emulator gets.

use std::path::{Path, PathBuf};

use podrace_proto::MAX_MODS;
use sha2::{Digest, Sha256};

use crate::mod_files::{self, Broken};
use crate::mods::{self, Mod};
use crate::{game, settings::Settings, shaders, RoomMode};

const HEADER: usize = 0x40;
const FORMAT: u32 = 1;
/// `MOD_INTERFACE` in `Launcher/gc/mod.h`.
const INTERFACE: u32 = 1;
/// Of the memory that the emulator has for all mods together.
const IMAGE_MAX: usize = 1 << 20;
/// Of the `Mod` structure in the image.
const MOD_SIZE: usize = 32;
const NO_API: u32 = u32::MAX;
/// The header, the image and a relocation for each 2 bytes of it.
pub const FILE_MAX: u64 = HEADER as u64 + 5 * IMAGE_MAX as u64;

/// Whether this is a `mod.gcm` that the emulator can load. It checks again, with what the mod changes.
pub fn check(code: &[u8]) -> Result<(), String> {
    const DAMAGED: &str = "Its mod.gcm is damaged. Get the file again, or ask whoever made it for another.";
    let word = |at: usize| {
        code.get(at..at + 4).map(|b| u32::from_be_bytes(b.try_into().unwrap()))
    };
    if code.len() < HEADER || !code.starts_with(b"PGCM") {
        return Err(DAMAGED.into());
    }
    let header = |at: usize| word(at).unwrap();
    if &code[0x0c..0x14] != b"GL5E4F\0\0" {
        return Err("Its mod.gcm is for another game.".into());
    }
    if header(0x04) > FORMAT || header(0x08) > INTERFACE {
        return Err("It needs a newer Podrace. Update Podrace to use it.".into());
    }
    if header(0x04) != FORMAT || header(0x08) != INTERFACE {
        return Err("It was made for an older Podrace. Ask whoever made it for a newer one.".into());
    }
    let good = || {
        let size = header(0x14) as usize;
        let relocations = header(0x18) as usize;
        let module = header(0x1c) as usize;
        let api = header(0x20);
        let whole = HEADER as u64 + size as u64 + 8 * relocations as u64;
        let sizes = size % 32 == 0
            && (MOD_SIZE..=IMAGE_MAX).contains(&size)
            && whole == code.len() as u64
            && u64::from(header(0x24)) == whole
            && code[0x28..HEADER].iter().all(|b| *b == 0);
        if !sizes
            || module % 4 != 0
            || module > size - MOD_SIZE
            || (api != NO_API && (api % 4 != 0 || api as usize > size - 4))
            || word(HEADER + module) != Some(INTERFACE)
        {
            return false;
        }
        let mut end = 0;
        code[HEADER + size..].chunks_exact(8).all(|entry| {
            let place = u32::from_be_bytes(entry[..4].try_into().unwrap());
            let target = u32::from_be_bytes(entry[4..].try_into().unwrap()) as usize;
            let (kind, at) = (place >> 24, (place & 0xff_ffff) as usize);
            let width = if kind == 1 { 4 } else { 2 };
            let fits = (1..=4).contains(&kind)
                && at >= end
                && at % width == 0
                && at + width <= size
                && target < size;
            end = at + width;
            fits
        })
    };
    if good() { Ok(()) } else { Err(DAMAGED.into()) }
}

/// The folder of the mods that are part of Podrace. It also holds the emulator's own files for them.
fn shipped_folder(settings: &Settings) -> Option<PathBuf> {
    let sys = shaders::sys_dir(&game::find_emulator(settings)?)?;
    Some(sys.join("Orca/Mods/GL5E4F"))
}

/// The mods in this Podrace, then those that the player added, and the files that can't be used.
pub fn list(settings: &Settings, data: &Path) -> (Vec<Mod>, Vec<Broken>) {
    list_from(shipped_folder(settings).as_deref(), data)
}

fn list_from(shipped: Option<&Path>, data: &Path) -> (Vec<Mod>, Vec<Broken>) {
    let game = RoomMode::GameCube;
    let (ships, mut broken) =
        shipped.map(|folder| mod_files::list_in(game, folder, true)).unwrap_or_default();
    let (added, more) = mod_files::list(game, data);
    broken.extend(more);
    (mods::join(ships, added), broken)
}

/// Writes the `mod.gcm` of each of these mods and the list of them for `ORCA_GAME_MODS`. None without mods.
pub fn stage(data: &Path, mods: &[Mod]) -> Result<Option<PathBuf>, String> {
    if mods.is_empty() {
        return Ok(None);
    }
    if mods.len() > MAX_MODS {
        return Err(format!("The game can't have more than {MAX_MODS} mods on. Turn some off on the Mods page."));
    }
    let root = mod_files::root(RoomMode::GameCube, data);
    let staged = root.join("files");
    let mut mods: Vec<&Mod> = mods.iter().collect();
    mods.sort_by(|a, b| a.id.cmp(&b.id));
    let mut list = String::new();
    for module in &mods {
        let line = stage_one(module, &staged).map_err(|why| {
            format!("Couldn't get the mod {} ready. {why} To play without it, turn it off on the Mods page.", module.name)
        })?;
        list.push_str(&line);
    }
    mod_files::tidy(&staged, &mods);
    let path = root.join("run-mods.txt");
    mod_files::write(&path, list.as_bytes())
        .map_err(|e| format!("Couldn't write {}: {e}.", path.display()))?;
    Ok(Some(path))
}

/// Writes this mod's code, and gives its line for the list.
fn stage_one(module: &Mod, staged: &Path) -> Result<String, String> {
    let code = mod_files::reread(RoomMode::GameCube, module)?.code.ok_or("There is no code in it.")?;
    let folder = staged.join(mod_files::staged_name(module));
    let file = folder.join("mod.gcm");
    if !std::fs::read(&file).is_ok_and(|there| there == code) {
        std::fs::create_dir_all(&folder)
            .and_then(|()| mod_files::write(&file, &code))
            .map_err(|e| format!("{e}."))?;
    }
    let path = std::path::absolute(&file).map_err(|e| format!("{e}."))?;
    let path = path
        .to_str()
        .filter(|p| !p.contains(['\n', '\r']))
        .ok_or("Podrace's folder has a name that can't be passed to the game.")?;
    let hash: String = Sha256::digest(&code).iter().map(|b| format!("{b:02x}")).collect();
    Ok(format!("{} {hash} {path}\n", module.id))
}

#[cfg(test)]
pub(crate) mod tests {
    use super::*;
    use crate::mod_files::tests::{code_mod, gc_mod};

    /// One that does nothing: an image of 64 bytes with its `Mod` at 32, and four relocations.
    pub(crate) fn gcm() -> Vec<u8> {
        let mut out = b"PGCM".to_vec();
        let mut word = |n: u32| out.extend(n.to_be_bytes());
        word(1);
        word(1);
        word(u32::from_be_bytes(*b"GL5E"));
        word(u32::from_be_bytes(*b"4F\0\0"));
        for n in [64, 4, 32, 0xffff_ffff, 0x40 + 64 + 32] {
            word(n);
        }
        (0..6 + 8).for_each(|_| word(0));
        word(1);
        (0..7).for_each(|_| word(0));
        for (kind, at) in [(1, 0), (2, 4), (3, 6), (4, 10)] {
            word(kind << 24 | at);
            word(63);
        }
        out
    }

    #[test]
    fn checks_the_code() {
        assert_eq!(check(&gcm()), Ok(()));
        let with = |changes: &[(usize, u32)]| {
            let mut code = gcm();
            for (at, n) in changes {
                code[*at..at + 4].copy_from_slice(&n.to_be_bytes());
            }
            check(&code)
        };
        assert_eq!(with(&[(0x20, 60)]), Ok(()), "it uses mod_api");
        let relocation = 0x40 + 64;
        for (what, changes) in [
            ("magic", &[(0x00, 0)][..]),
            ("image not a multiple of 32", &[(0x14, 60)]),
            ("no image", &[(0x14, 0)]),
            ("huge image", &[(0x14, 0xffff_ffe0)]),
            ("image that reaches into the relocations", &[(0x14, 96)]),
            ("too many relocations", &[(0x18, 5)]),
            ("relocations past any size", &[(0x18, 0x2000_0004)]),
            ("mod past the end", &[(0x1c, 36)]),
            ("mod far past the end", &[(0x1c, 0xffff_fffc)]),
            ("mod between words", &[(0x1c, 30)]),
            ("mod_api past the end", &[(0x20, 64)]),
            ("mod_api between words", &[(0x20, 2)]),
            ("another file size", &[(0x24, 0x40 + 64)]),
            ("not zero", &[(0x3c, 1)]),
            ("another interface in the mod", &[(0x40 + 32, 2)]),
            ("relocation of type 0", &[(relocation, 0)]),
            ("relocation of type 5", &[(relocation, 5 << 24)]),
            ("relocation between words", &[(relocation, 1 << 24 | 2)]),
            ("overlapping relocations", &[(relocation + 8, 2 << 24 | 2)]),
            ("relocation past the end", &[(relocation + 24, 4 << 24 | 64)]),
            ("target past the end", &[(relocation + 4, 64)]),
        ] {
            assert!(with(changes).is_err_and(|e| e.contains("damaged")), "{what}");
        }
        assert!(with(&[(0x0c, 0x4753_5745)]).unwrap_err().contains("another game"));
        assert!(with(&[(0x04, 2)]).unwrap_err().contains("newer Podrace"));
        assert!(with(&[(0x08, 2)]).unwrap_err().contains("newer Podrace"));
        assert!(with(&[(0x08, 0)]).unwrap_err().contains("older Podrace"));
        for cut in 0..gcm().len() {
            assert!(check(&gcm()[..cut]).is_err(), "{cut}");
        }
        assert!(check(&[gcm(), vec![0]].concat()).is_err());
    }

    #[test]
    fn lists_the_mods_in_podrace_and_the_added_ones() {
        let dir = tempfile::tempdir().unwrap();
        let (sys, data) = (dir.path().join("sys"), dir.path().join("data"));
        assert_eq!(list_from(Some(&sys), &data), (vec![], vec![]), "no folder is no mods");
        assert_eq!(list_from(None, &data), (vec![], vec![]));
        std::fs::create_dir(&sys).unwrap();
        std::fs::write(sys.join("timer.zip"), gc_mod("timer", true)).unwrap();
        std::fs::write(sys.join("runtime.bin"), b"PGRT").unwrap();
        std::fs::write(sys.join("cut.zip"), b"PK").unwrap();
        let picked = dir.path().join("Moon (1).zip");
        std::fs::write(&picked, gc_mod("moon", true)).unwrap();
        let (shipped, _) = list_from(Some(&sys), &data);
        let package = mod_files::open(RoomMode::GameCube, &picked, &shipped).unwrap();
        mod_files::add(RoomMode::GameCube, &data, &package).unwrap();
        std::fs::write(data.join("gc-mods/other.zip"), code_mod("other", true)).unwrap();

        let (mods, broken) = list_from(Some(&sys), &data);
        let ids: Vec<_> = mods.iter().map(|m| (m.id.as_str(), m.added())).collect();
        assert_eq!(ids, [("timer", false), ("moon", true)]);
        assert!(broken[0].ships && broken[0].why.contains("Reinstall Podrace"));
        assert!(!broken[1].ships && broken[1].why.contains("for the PC version"));
        assert_eq!(broken.len(), 2);

        std::fs::write(&picked, gc_mod("timer", true)).unwrap();
        let why = mod_files::open(RoomMode::GameCube, &picked, &mods).unwrap_err();
        assert!(why.contains("already part of Podrace"), "{why}");
    }

    #[test]
    fn gets_a_runs_mods_ready_for_the_emulator() {
        let dir = tempfile::tempdir().unwrap();
        let (sys, data) = (dir.path().join("sys"), dir.path().join("my data"));
        std::fs::create_dir(&sys).unwrap();
        for id in ["timer", "a-b", "a"] {
            std::fs::write(sys.join(format!("{id}.zip")), gc_mod(id, true)).unwrap();
        }
        let (mut mods, _) = list_from(Some(&sys), &data);
        mods.sort_by(|a, b| b.id.cmp(&a.id));
        assert_eq!(stage(&data, &[]), Ok(None));
        let list = stage(&data, &mods).unwrap().unwrap();
        let text = std::fs::read_to_string(&list).unwrap();
        assert!(text.ends_with('\n') && !text.contains('\r'));
        let hash: String = Sha256::digest(gcm()).iter().map(|b| format!("{b:02x}")).collect();
        for (line, id) in text.lines().zip(["a", "a-b", "timer"]) {
            let path = line.strip_prefix(&format!("{id} {hash} ")).unwrap();
            assert!(Path::new(path).is_absolute());
            assert_eq!(std::fs::read(path).unwrap(), gcm());
        }
        assert_eq!(text.lines().count(), 3);

        // Only the one that is on stays, and code that something changed is written again.
        let staged = data.join("gc-mods/files");
        let mine = staged.join(mod_files::staged_name(&mods[0])).join("mod.gcm");
        std::fs::write(&mine, b"PGCM").unwrap();
        stage(&data, &mods[..1]).unwrap();
        assert_eq!(std::fs::read(&mine).unwrap(), gcm());
        assert_eq!(std::fs::read_dir(&staged).unwrap().count(), 1);

        std::fs::write(sys.join("timer.zip"), gc_mod("timer", false)).unwrap();
        let why = stage(&data, &mods[..1]).unwrap_err();
        assert!(why.contains("Its file has changed") && why.contains("turn it off"), "{why}");
        std::fs::remove_file(sys.join("timer.zip")).unwrap();
        assert!(stage(&data, &mods[..1]).unwrap_err().starts_with("Couldn't get the mod Caf"));
        let many = vec![mods[1].clone(); MAX_MODS + 1];
        assert!(stage(&data, &many).unwrap_err().contains("more than 64 mods"));
    }
}
