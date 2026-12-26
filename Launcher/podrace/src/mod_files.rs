// SPDX-License-Identifier: GPL-2.0-or-later
//! Mods that the player added from a file. `modkit.py pack` makes one: a .zip that holds the mod's folder.
//! A PC mod's code can do anything that the player can on their PC, and a GameCube mod's runs in a room with
//! someone else, so nothing here gets a file by itself: the player picks each one on the Mods page.
//!
//! The .zip stays as it was in `pc-mods/<id>.zip` or `gc-mods/<id>.zip`. Before a game starts, `stage` writes
//! what the PC game reads from it (`Launcher/pc/added.c`), under names made here rather than the ones in the
//! .zip. `gc_mods::stage` does that for the GameCube game.

use std::collections::HashSet;
use std::io::{Cursor, Read, Write};
use std::path::{Path, PathBuf};

use image::codecs::png::{CompressionType, FilterType, PngEncoder};
use serde::Deserialize;
use sha2::{Digest, Sha256};
use zip::ZipArchive;

use crate::mods::Mod;
use crate::{gc_mods, RoomMode};

const FILE_MAX: u64 = 32 << 20;
const ENTRIES_MAX: usize = 10_000;
const TEXT_MAX: u64 = 64 << 10;
const CODE_MAX: u64 = 8 << 20;
// `mods.py` has these too, and `added.c` the number, which is more than all of the game's textures.
const TEXTURES_MAX: u64 = 16 << 20;
const TEXTURE_COUNT_MAX: usize = 4096;
const TEXTURE_SIDE_MAX: u32 = 2048;
/// Of all a mod's textures together: a small file can hold huge pictures.
const PIXELS_MAX: u64 = 64 << 20;
/// All of them as `clean_png` writes them. The game, a 32-bit program, keeps that in memory.
const CLEAN_MAX: usize = 64 << 20;

const NOT_A_MOD: &str =
    "It isn't a mod for the game: it has to be a .zip that holds one folder with a mod.json.";
const DAMAGED: &str = "The .zip is damaged. Get it again.";

/// A mod's file that has been read and checked, but not added yet.
#[derive(Debug)]
pub struct Package {
    pub info: Mod,
    zip: Vec<u8>,
    /// `mod.dll` or `mod.gcm`.
    pub code: Option<Vec<u8>>,
    /// By name, as in `256x256-0123456789abcdef.png`.
    textures: Vec<(String, Vec<u8>)>,
}

/// A file among the mods that can't be used.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Broken {
    pub path: PathBuf,
    /// It came with Podrace.
    pub ships: bool,
    pub why: String,
}

/// `mod.json`. `mods.py` checks it the same way.
#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Manifest {
    name: String,
    author: String,
    version: String,
    about: String,
    changes_game: bool,
}

pub fn root(game: RoomMode, data: &Path) -> PathBuf {
    data.join(match game {
        RoomMode::GameCube => "gc-mods",
        RoomMode::Pc => "pc-mods",
    })
}

fn valid_id(id: &str) -> bool {
    id.len() <= 40
        && id.split('-').all(|part| {
            !part.is_empty() && part.bytes().all(|b| b.is_ascii_lowercase() || b.is_ascii_digit())
        })
        // Windows takes a file with one of these names for a device, whatever its extension.
        && !matches!(id, "con" | "prn" | "aux" | "nul")
        && !(id.len() == 4 && (id.starts_with("com") || id.starts_with("lpt")) && id.as_bytes()[3].is_ascii_digit())
}

/// Shows as nothing, or changes how the text around it reads.
fn hidden(c: char) -> bool {
    c.is_control()
        || (c.is_whitespace() && c != ' ')
        || matches!(c, '\u{ad}' | '\u{61c}' | '\u{180e}' | '\u{200b}'..='\u{200f}' | '\u{202a}'..='\u{202e}'
            | '\u{2060}'..='\u{206f}' | '\u{feff}' | '\u{fff0}'..='\u{fffb}'
            // Between these two are the variants of characters that some Japanese names have.
            | '\u{e0000}'..='\u{e00ff}' | '\u{e01f0}'..='\u{e0fff}')
}

/// Text from a mod's file, for a message about it.
fn printable(text: &str, longest: usize) -> String {
    text.chars().filter(|c| !hidden(*c)).take(longest).collect()
}

fn check_manifest(text: &[u8]) -> Result<Manifest, String> {
    let manifest: Manifest = serde_json::from_slice(text)
        .map_err(|e| format!("Its mod.json isn't right ({}).", printable(&e.to_string(), 150)))?;
    for (field, value, longest) in [
        ("name", &manifest.name, 40),
        ("author", &manifest.author, 60),
        ("version", &manifest.version, 12),
        ("about", &manifest.about, 200),
    ] {
        if value.trim().is_empty()
            || value.trim() != value
            || value.chars().count() > longest
            || value.chars().any(|c| hidden(c) || c == '"' || c == '\\')
        {
            return Err(format!("The \"{field}\" in its mod.json isn't right."));
        }
    }
    let numbers: Vec<&str> = manifest.version.split('.').collect();
    if !(2..=3).contains(&numbers.len())
        || numbers.iter().any(|n| n.is_empty() || !n.bytes().all(|b| b.is_ascii_digit()))
    {
        return Err("The \"version\" in its mod.json isn't like 1.0 or 1.0.2.".into());
    }
    Ok(manifest)
}

/// Whether this is a DLL that the game, a 32-bit program, can load.
fn is_dll(code: &[u8]) -> bool {
    let header = || {
        let at = u32::from_le_bytes(code.get(0x3c..0x40)?.try_into().ok()?) as usize;
        code.get(at..at.checked_add(24)?)
    };
    code.starts_with(b"MZ")
        && header().is_some_and(|h| {
            h.starts_with(b"PE\0\0") && h[4..6] == [0x4c, 0x01] && h[23] & 0x20 != 0
        })
}

/// The width and height of a texture that the game can load.
fn check_png(png: &[u8]) -> Option<(u32, u32)> {
    if png.len() < 33 || !png.starts_with(b"\x89PNG\r\n\x1a\n\0\0\0\rIHDR") || png[24] != 8 {
        return None;
    }
    let side = |at: usize| u32::from_be_bytes(png[at..at + 4].try_into().unwrap());
    let good = |n: u32| n.is_power_of_two() && n <= TEXTURE_SIDE_MAX;
    Some((side(16), side(20))).filter(|(w, h)| good(*w) && good(*h))
}

/// `256x256-0123456789abcdef.png`: the size and hash of the game's own texture.
fn is_texture_name(name: &str) -> bool {
    let number = |n: &str| {
        (1..=4).contains(&n.len()) && !n.starts_with('0') && n.bytes().all(|b| b.is_ascii_digit())
    };
    name.strip_suffix(".png").and_then(|n| n.split_once('-')).is_some_and(|(size, hash)| {
        size.split_once('x').is_some_and(|(w, h)| number(w) && number(h))
            && hash.len() == 16
            && hash.bytes().all(|b| b.is_ascii_digit() || (b'a'..=b'f').contains(&b))
    })
}

/// The picture written again by Podrace, so that the game's old PNG reader never gets a stranger's file.
fn clean_png(name: &str, png: &[u8]) -> Result<Vec<u8>, String> {
    let bad = |_| format!("Its texture {name} is damaged.");
    let picture = image::load_from_memory_with_format(png, image::ImageFormat::Png).map_err(bad)?;
    let picture = if picture.color().has_alpha() {
        image::DynamicImage::from(picture.into_rgba8())
    } else {
        image::DynamicImage::from(picture.into_rgb8())
    };
    let mut out = Vec::new();
    // The default hardly compresses.
    let encoder = PngEncoder::new_with_quality(&mut out, CompressionType::Default, FilterType::Adaptive);
    picture.write_with_encoder(encoder).map_err(bad)?;
    Ok(out)
}

fn clean_pngs(textures: &[(String, Vec<u8>)]) -> Result<Vec<Vec<u8>>, String> {
    let mut room = CLEAN_MAX;
    let mut clean = Vec::new();
    for (name, png) in textures {
        let png = clean_png(name, png)?;
        room = room.checked_sub(png.len()).ok_or("Its textures are too large for the game.")?;
        clean.push(png);
    }
    Ok(clean)
}

fn read_file(path: &Path) -> Result<Vec<u8>, String> {
    let mut data = Vec::new();
    std::fs::File::open(path)
        .and_then(|file| file.take(FILE_MAX + 1).read_to_end(&mut data))
        .map_err(|e| format!("Couldn't read it: {e}."))?;
    if data.len() as u64 > FILE_MAX {
        return Err(format!("It's larger than {} MB, the most a mod can be.", FILE_MAX >> 20));
    }
    Ok(data)
}

/// Reads a mod's file. The textures are only decoded by `clean_pngs`.
fn read(game: RoomMode, zip: Vec<u8>) -> Result<Package, String> {
    let mut archive = ZipArchive::new(Cursor::new(&zip)).map_err(|_| NOT_A_MOD)?;
    if archive.len() > ENTRIES_MAX {
        return Err("There are too many files in it.".into());
    }
    // Every file in it, as the names of the folders it is in and its own.
    let mut names: Vec<(usize, Vec<String>)> = Vec::new();
    for i in 0..archive.len() {
        let entry = archive.by_index_raw(i).map_err(|_| DAMAGED)?;
        // Some programs for Windows write backslashes.
        let name = entry.name().map_err(|_| DAMAGED)?.replace('\\', "/");
        let parts: Vec<String> = name.split('/').map(String::from).collect();
        // Folders, and what macOS and Windows leave behind.
        let clutter = |p: &String| {
            p.is_empty()
                || p.starts_with('.')
                || p == "__MACOSX"
                || ["thumbs.db", "ehthumbs.db", "desktop.ini"].contains(&p.to_ascii_lowercase().as_str())
        };
        if !parts.iter().any(clutter) {
            names.push((i, parts));
        }
    }
    if names.iter().any(|(_, p)| p[..] == ["mod.json"]) {
        return Err("The .zip holds the mod's files without their folder. Zip the folder itself.".into());
    }
    // One further down is the author's own, such as an older version that they kept.
    let mut mods = names.iter().filter(|(_, p)| p.len() == 2 && p[1] == "mod.json");
    let id = match (mods.next(), mods.next()) {
        (Some((_, parts)), None) => parts[0].clone(),
        (Some(_), Some(_)) => {
            return Err("It holds more than one mod. Add them one at a time.".into());
        }
        _ => return Err(NOT_A_MOD.into()),
    };
    if !valid_id(&id) {
        return Err("The mod's folder in the .zip needs a short name of lowercase letters, digits and hyphens.".into());
    }

    let mut take = |index: usize, most: u64| -> Result<Vec<u8>, String> {
        let mut data = Vec::new();
        let entry = archive.by_index(index).map_err(|_| DAMAGED)?;
        entry.take(most + 1).read_to_end(&mut data).map_err(|_| DAMAGED)?;
        if data.len() as u64 > most {
            return Err(format!("{} in it is too large.", names.iter().find(|n| n.0 == index).unwrap().1.join("/")));
        }
        Ok(data)
    };
    let (mut manifest, mut code, mut textures) = (None, None, Vec::new());
    let (mut has_source, mut for_other_game) = (false, false);
    let (mut room, mut pixels) = (TEXTURES_MAX, 0);
    let (code_name, code_max) = match game {
        RoomMode::GameCube => ("mod.gcm", gc_mods::FILE_MAX),
        RoomMode::Pc => ("mod.dll", CODE_MAX),
    };
    let mut seen = HashSet::new();
    for (index, parts) in &names {
        if parts[0] != id {
            continue;
        }
        let rest: Vec<&str> = parts[1..].iter().map(String::as_str).collect();
        match rest[..] {
            ["mod.json"] => manifest = Some(check_manifest(&take(*index, TEXT_MAX)?)?),
            ["mod.c"] => has_source = true,
            [name] if name == code_name && code.is_none() => code = Some(take(*index, code_max)?),
            [name] if name == code_name => return Err(DAMAGED.into()),
            ["mod.dll" | "mod.gcm"] => for_other_game = true,
            ["textures", _] if game == RoomMode::GameCube => for_other_game = true,
            ["textures", name] => {
                if !is_texture_name(name) {
                    return Err(format!(
                        "{} in it isn't the name of one of the game's textures.",
                        printable(name, 60)
                    ));
                }
                if textures.len() == TEXTURE_COUNT_MAX || !seen.insert(name) {
                    return Err("It has too many textures, or one twice.".into());
                }
                let png = take(*index, room)
                    .map_err(|_| format!("Its textures are more than {} MB, or damaged.", TEXTURES_MAX >> 20))?;
                room -= png.len() as u64;
                let Some((width, height)) = check_png(&png) else {
                    return Err(format!(
                        "Its texture {name} has to be a PNG with 8 bits for each colour, and sides of 1, 2, 4 and so on up to {TEXTURE_SIDE_MAX}."
                    ));
                };
                pixels += u64::from(width) * u64::from(height);
                if pixels > PIXELS_MAX {
                    return Err(format!(
                        "Its textures have more than {} million pixels in all.", PIXELS_MAX / 1_000_000
                    ));
                }
                textures.push((name.to_string(), png));
            }
            _ => {}
        }
    }
    let manifest = manifest.ok_or(NOT_A_MOD)?;
    match &code {
        None if for_other_game && textures.is_empty() => {
            let other = match game {
                RoomMode::GameCube => "PC",
                RoomMode::Pc => "GameCube",
            };
            return Err(format!(
                "It's a mod for the {other} version of the game. Add it on the Mods page of that version."
            ));
        }
        Some(code) if game == RoomMode::GameCube => gc_mods::check(code)?,
        Some(code) if !is_dll(code) => {
            return Err("Its mod.dll isn't code for this game. Whoever made it can pack it again with modkit.py.".into());
        }
        None if has_source => {
            return Err("It only has the mod's source. Whoever made it can turn that into a file to add with \"modkit.py pack\".".into());
        }
        None if game == RoomMode::GameCube => return Err("There is no code in it.".into()),
        None if manifest.changes_game => {
            return Err("Its mod.json says that it changes the game, but there is no code in it.".into());
        }
        None if textures.is_empty() => {
            return Err("There is nothing in it: a mod has code or textures.".into());
        }
        _ => {}
    }
    let hash = Sha256::digest(&zip).iter().take(8).map(|b| format!("{b:02x}")).collect();
    let info = Mod {
        id,
        name: manifest.name,
        author: manifest.author,
        version: manifest.version,
        about: manifest.about,
        changes_game: manifest.changes_game,
        hash,
        file: Some(PathBuf::new()),
        ships: false,
        code: code.is_some(),
    };
    Ok(Package { info, zip, code, textures })
}

/// Reads and checks the file that the player picked. `shipped` are the mods that are part of Podrace.
pub fn open(game: RoomMode, path: &Path, shipped: &[Mod]) -> Result<Package, String> {
    let read = || {
        let package = read(game, read_file(path)?)?;
        clean_pngs(&package.textures)?;
        if let Some(own) = shipped.iter().find(|m| m.id == package.info.id && !m.added()) {
            return Err(format!(
                "{} is already part of Podrace. If this is a changed one, give its folder another name.",
                own.name
            ));
        }
        Ok(package)
    };
    let name = path.file_name().unwrap_or_default().to_string_lossy();
    read().map_err(|why| format!("Couldn't add {name}. {why}"))
}

/// Writes `data` so that `path` is either as it was or complete.
pub fn write(path: &Path, data: &[u8]) -> std::io::Result<()> {
    let mut file = tempfile::NamedTempFile::new_in(path.parent().unwrap())?;
    file.write_all(data)?;
    file.as_file().sync_all()?;
    file.persist(path)?;
    Ok(())
}

/// Adds a mod, in place of one with the same id.
pub fn add(game: RoomMode, data: &Path, package: &Package) -> Result<(), String> {
    let root = root(game, data);
    std::fs::create_dir_all(&root)
        .and_then(|()| write(&root.join(format!("{}.zip", package.info.id)), &package.zip))
        .map_err(|e| format!("Couldn't add {}: {e}.", package.info.name))?;
    unstage(&root, &package.info.id);
    Ok(())
}

pub fn remove(file: &Path) -> Result<(), String> {
    std::fs::remove_file(file).map_err(|e| format!("Couldn't remove {}: {e}.", file.display()))?;
    unstage(file.parent().unwrap(), &file.file_stem().unwrap_or_default().to_string_lossy());
    Ok(())
}

/// Deletes what `stage` wrote for any file of this mod. If that fails, nothing uses it and `stage` tries again.
fn unstage(root: &Path, id: &str) {
    for entry in std::fs::read_dir(root.join("files")).into_iter().flatten().flatten() {
        if entry.file_name().to_string_lossy().split_once('@').is_some_and(|(of, _)| of == id) {
            let _ = std::fs::remove_dir_all(entry.path());
        }
    }
}

/// The mods that the player added, by name, and the files there that can't be used.
pub fn list(game: RoomMode, data: &Path) -> (Vec<Mod>, Vec<Broken>) {
    list_in(game, &root(game, data), false)
}

/// The mods in this folder, which are part of Podrace if it `ships`.
pub fn list_in(game: RoomMode, folder: &Path, ships: bool) -> (Vec<Mod>, Vec<Broken>) {
    let (mut mods, mut broken) = (Vec::new(), Vec::new());
    for entry in std::fs::read_dir(folder).into_iter().flatten().flatten() {
        let path = entry.path();
        if !path.extension().is_some_and(|e| e == "zip") {
            continue;
        }
        let why = match read_file(&path).and_then(|zip| read(game, zip)) {
            Ok(package) if path.file_stem().is_some_and(|name| *name == *package.info.id) => {
                mods.push(Mod { file: Some(path), ships, ..package.info });
                continue;
            }
            _ if ships => "It came with Podrace and is damaged. Reinstall Podrace.".into(),
            // Somebody put it there without the Mods page.
            Ok(_) => "Add it with the button on this page.".into(),
            Err(why) => why,
        };
        broken.push(Broken { path, ships, why });
    }
    mods.sort_by(|a: &Mod, b: &Mod| a.name.to_lowercase().cmp(&b.name.to_lowercase()).then(a.id.cmp(&b.id)));
    broken.sort_by(|a, b| a.path.cmp(&b.path));
    (mods, broken)
}

/// How the game is told about this one: which mod, and the folder that `stage` makes for it.
pub fn staged_name(module: &Mod) -> String {
    format!("{}@{}", module.id, module.hash)
}

/// Reads this mod's file again, which has to be the one that was listed.
pub fn reread(game: RoomMode, module: &Mod) -> Result<Package, String> {
    let package = read(game, read_file(module.file.as_deref().ok_or("It isn't an added one.")?)?)?;
    if (&package.info.id, &package.info.hash) != (&module.id, &module.hash) {
        return Err("Its file has changed. Open the Mods page and try again.".into());
    }
    Ok(package)
}

/// Deletes what is in `staged` of mods that have been removed, or replaced by another file.
pub fn tidy(staged: &Path, mods: &[&Mod]) {
    for entry in std::fs::read_dir(staged).into_iter().flatten().flatten() {
        if !mods.iter().any(|m| *entry.file_name() == *staged_name(m)) {
            let _ = std::fs::remove_dir_all(entry.path());
        }
    }
}

/// Writes what the PC game reads of these added mods, and gives the folder that holds one for each.
pub fn stage(mods: &[&Mod]) -> Result<Option<PathBuf>, String> {
    let Some(first) = mods.first().and_then(|m| m.file.as_deref()) else { return Ok(None) };
    let staged = first.parent().unwrap().join("files");
    for module in mods {
        stage_one(module, &staged)
            .map_err(|why| format!("Couldn't get the mod {} ready. {why}", module.name))?;
    }
    tidy(&staged, mods);
    Ok(Some(staged))
}

fn stage_one(module: &Mod, staged: &Path) -> Result<(), String> {
    let package = reread(RoomMode::Pc, module)?;
    let folder = staged.join(staged_name(module));
    let note = format!("{}\n{}\n", u8::from(module.changes_game), module.name);
    let same = |name: &str, data: &[u8]| std::fs::read(folder.join(name)).is_ok_and(|d| d == data);
    let there = same("mod.txt", note.as_bytes())
        && package.code.as_ref().is_none_or(|code| same("mod.dll", code))
        && package.textures.iter().all(|(name, _)| folder.join("textures").join(name).is_file());
    if there {
        return Ok(());
    }
    let pictures = clean_pngs(&package.textures)?;
    // mod.txt goes last, because without it none of this counts. Windows can't rename a folder while an
    // antivirus looks at the new code in it, so this doesn't write to another folder first.
    let write = || -> std::io::Result<()> {
        std::fs::create_dir_all(folder.join("textures"))?;
        if folder.join("mod.txt").exists() {
            std::fs::remove_file(folder.join("mod.txt"))?;
        }
        if let Some(code) = &package.code {
            std::fs::write(folder.join("mod.dll"), code)?;
        }
        for ((name, _), png) in package.textures.iter().zip(&pictures) {
            std::fs::write(folder.join("textures").join(name), png)?;
        }
        std::fs::write(folder.join("mod.txt"), &note)
    };
    write().map_err(|e| format!("{e}."))
}

#[cfg(test)]
pub(crate) mod tests {
    use super::*;
    use zip::write::SimpleFileOptions;

    const GC: RoomMode = RoomMode::GameCube;
    const PC: RoomMode = RoomMode::Pc;
    const TEXTURE: &str = "4x4-0123456789abcdef.png";

    fn manifest(changes_game: bool) -> String {
        format!(
            r#"{{"name":"Caf\u00e9 mod","author":"Ada","version":"1.0","about":"Text.","changes_game":{changes_game}}}"#
        )
    }

    fn png(side: u32) -> Vec<u8> {
        let mut out = Cursor::new(Vec::new());
        let picture = image::RgbaImage::from_pixel(side, side, image::Rgba([9, 8, 7, 128]));
        picture.write_to(&mut out, image::ImageFormat::Png).unwrap();
        out.into_inner()
    }

    fn dll() -> Vec<u8> {
        let mut code = vec![0; 0x60];
        code[..2].copy_from_slice(b"MZ");
        code[0x3c] = 0x40;
        code[0x40..0x46].copy_from_slice(b"PE\0\0\x4c\x01");
        code[0x57] = 0x21;
        code
    }

    fn zip(files: &[(&str, &[u8])]) -> Vec<u8> {
        let mut out = zip::ZipWriter::new(Cursor::new(Vec::new()));
        for (name, data) in files {
            out.start_file(*name, SimpleFileOptions::default()).unwrap();
            out.write_all(data).unwrap();
        }
        out.finish().unwrap().into_inner()
    }

    /// A mod with code, as `modkit.py pack` makes it.
    pub(crate) fn code_mod(id: &str, changes_game: bool) -> Vec<u8> {
        let json = manifest(changes_game);
        zip(&[
            (&format!("{id}/mod.json"), json.as_bytes()),
            (&format!("{id}/mod.c"), b"int x;"),
            (&format!("{id}/mod.dll"), &dll()),
        ])
    }

    /// The same for the GameCube game.
    pub(crate) fn gc_mod(id: &str, changes_game: bool) -> Vec<u8> {
        gc_mod_with(id, changes_game, &gc_mods::tests::gcm())
    }

    pub(crate) fn gc_mod_with(id: &str, changes_game: bool, gcm: &[u8]) -> Vec<u8> {
        zip(&[
            (&format!("{id}/mod.json"), manifest(changes_game).as_bytes()),
            (&format!("{id}/mod.c"), b"int x;"),
            (&format!("{id}/README.md"), b"# Text"),
            (&format!("{id}/mod.gcm"), gcm),
        ])
    }

    pub(crate) fn texture_mod(id: &str) -> Vec<u8> {
        zip(&[
            (&format!("{id}/mod.json"), manifest(false).as_bytes()),
            (&format!("{id}/textures/{TEXTURE}"), &png(4)),
        ])
    }

    fn added(data: &Path, name: &str, zip: &[u8]) -> Result<Mod, String> {
        let file = data.join(name);
        std::fs::write(&file, zip).unwrap();
        let package = open(PC, &file, &[])?;
        add(PC, data, &package)?;
        let (mods, broken) = list(PC, data);
        assert_eq!(broken, []);
        Ok(mods.into_iter().find(|m| m.id == package.info.id).unwrap())
    }

    #[test]
    fn adds_a_mod_and_gets_it_ready_for_the_game() {
        let dir = tempfile::tempdir().unwrap();
        let data = dir.path();
        assert_eq!(list(PC, data), (vec![], vec![]));
        let code = added(data, "Downloaded (1).zip", &code_mod("moon", true)).unwrap();
        assert_eq!((code.id.as_str(), code.name.as_str()), ("moon", "Café mod"));
        assert!(code.changes_game && code.code && code.hash.len() == 16);
        let looks = added(data, "looks.zip", &texture_mod("looks")).unwrap();
        assert!(!looks.changes_game && !looks.code);

        let staged = stage(&[&code, &looks]).unwrap().unwrap();
        let folder = staged.join(staged_name(&code));
        assert_eq!(std::fs::read_to_string(folder.join("mod.txt")).unwrap(), "1\nCafé mod\n");
        assert_eq!(std::fs::read(folder.join("mod.dll")).unwrap(), dll());
        let folder = staged.join(staged_name(&looks));
        assert_eq!(std::fs::read_to_string(folder.join("mod.txt")).unwrap(), "0\nCafé mod\n");
        let picture = image::open(folder.join("textures").join(TEXTURE)).unwrap().into_rgba8();
        assert_eq!(picture.get_pixel(3, 3).0, [9, 8, 7, 128]);

        // An antivirus took the code away, and the other isn't on this time.
        let dll = staged.join(staged_name(&code)).join("mod.dll");
        std::fs::remove_file(&dll).unwrap();
        stage(&[&code]).unwrap();
        assert!(dll.is_file() && !folder.exists());
        assert_eq!(std::fs::read_dir(&staged).unwrap().count(), 1);

        // One that was cut short is written again.
        std::fs::remove_file(staged.join(staged_name(&code)).join("mod.txt")).unwrap();
        std::fs::write(&dll, b"MZ").unwrap();
        stage(&[&code]).unwrap();
        assert_eq!(std::fs::read(&dll).unwrap(), self::dll());

        // Another file for the same mod replaces it, and a game can't start with the old one.
        let newer = added(data, "again.zip", &code_mod("moon", false)).unwrap();
        assert_ne!(newer.hash, code.hash);
        assert_eq!(list(PC, data).0.len(), 2);
        assert!(!dll.exists());
        assert!(stage(&[&code]).unwrap_err().contains("has changed"));
        stage(&[&newer, &looks]).unwrap();
        remove(newer.file.as_deref().unwrap()).unwrap();
        assert_eq!(list(PC, data).0, [looks.clone()]);
        let left: Vec<_> = std::fs::read_dir(&staged).unwrap().map(|e| e.unwrap().file_name()).collect();
        assert_eq!(left, [staged_name(&looks).as_str()], "Podrace keeps no copy of the code");
        assert_eq!(stage(&[]), Ok(None));
    }

    #[test]
    fn takes_zips_the_way_people_make_them() {
        let dir = tempfile::tempdir().unwrap();
        let json = manifest(false);
        let made = zip(&[
            ("looks\\mod.json", json.as_bytes()),
            ("looks\\textures\\4x4-0123456789abcdef.png", &png(8)),
            ("looks\\textures\\Thumbs.txt/", b""),
            ("looks/textures/.DS_Store", b"x"),
            ("looks/textures/Thumbs.db", b"x"),
            ("looks/textures/Desktop.ini", b"x"),
            ("looks/notes/anything.exe", b"x"),
            ("looks/old/mod.json", b"x"),
            ("__MACOSX/looks/._mod.json", b"x"),
            ("__MACOSX/looks/mod.json", b"x"),
        ]);
        assert_eq!(added(dir.path(), "a.zip", &made).unwrap().id, "looks");
        let json = json.replace("Ada", "\u{845b}\u{e0100}");
        let made = zip(&[("name/mod.json", json.as_bytes()), (&format!("name/textures/{TEXTURE}"), &png(4))]);
        assert_eq!(added(dir.path(), "a.zip", &made).unwrap().author, "\u{845b}\u{e0100}");
    }

    #[test]
    fn a_small_file_cannot_hold_more_than_the_game_can() {
        let dir = tempfile::tempdir().unwrap();
        let json = manifest(false);
        let big = png(2048);
        let names: Vec<_> = (0..17).map(|i| format!("a/textures/4x4-{i:016x}.png")).collect();
        let mut files = vec![("a/mod.json", json.as_bytes())];
        files.extend(names.iter().map(|name| (name.as_str(), big.as_slice())));
        let error = added(dir.path(), "x.zip", &zip(&files)).unwrap_err();
        assert!(error.contains("million pixels"), "{error}");

        // Tiles that repeat, which take next to nothing in the .zip and nearly everything with a poor encoder.
        let tile = |x: u32, y: u32| Sha256::digest([(x % 16) as u8, (y % 3) as u8]);
        let picture = image::RgbaImage::from_fn(1024, 1024, |x, y| image::Rgba(tile(x, y)[..4].try_into().unwrap()));
        let mut tiles = Cursor::new(Vec::new());
        picture.write_to(&mut tiles, image::ImageFormat::Png).unwrap();
        let clean = clean_png("x", tiles.get_ref()).unwrap();
        assert!(clean.len() < 100_000, "{}", clean.len());
        assert_eq!(image::load_from_memory(&clean).unwrap().into_rgba8(), picture);
    }

    #[test]
    fn says_what_is_wrong_with_a_file() {
        let dir = tempfile::tempdir().unwrap();
        let json = manifest(false);
        let (good, game) = (json.as_bytes(), manifest(true));
        let wide = png(4096);
        let long_side = png(4).into_iter().take(40).collect::<Vec<_>>();
        let texture = "a/textures/4x4-0123456789abcdef.png";
        let cases: &[(&[(&str, &[u8])], &str)] = &[
            (&[("readme.txt", b"hi")], "isn't a mod for the game"),
            (&[("mod.json", good)], "Zip the folder itself"),
            (&[("mod.json", good), ("old/mod.json", good)], "Zip the folder itself"),
            (&[("x/a/mod.json", good)], "isn't a mod for the game"),
            (&[("a/mod.json", good), ("b/mod.json", good)], "more than one mod"),
            (&[("../mod.json", good)], "isn't a mod for the game"),
            (&[("Big Mod/mod.json", good)], "lowercase letters"),
            (&[("a--b/mod.json", good)], "lowercase letters"),
            (&[("nul/mod.json", good)], "lowercase letters"),
            (&[("com1/mod.json", good)], "lowercase letters"),
            (&[("a/mod.json", b"{}")], "mod.json isn't right"),
            (&[("a/mod.json", good)], "nothing in it"),
            (&[("a/mod.json", good), ("a/mod.c", b"x")], "only has the mod's source"),
            (&[("a/mod.json", good), ("a/mod.dll", b"MZ")], "isn't code for this game"),
            (&[("a/mod.json", game.as_bytes()), (texture, &png(4))], "no code in it"),
            (&[("a/mod.json", good), ("a/textures/../../x.png", b"x")], "isn't a mod|nothing in it"),
            (&[("a/mod.json", good), ("a/textures/wall.png", &png(4))], "wall.png in it isn't the name"),
            (&[("a/mod.json", good), (texture, b"GIF")], "has to be a PNG"),
            (&[("a/mod.json", good), (texture, &wide)], "has to be a PNG"),
            (&[("a/mod.json", good), (texture, &long_side)], "is damaged"),
            (&[("a/mod.json", &[b' '; 70_000])], "too large"),
            (&[("a/mod.json", good), ("a/mod.dll", &vec![0; 9 << 20])], "too large"),
        ];
        for (files, why) in cases {
            let error = added(dir.path(), "x.zip", &zip(files)).unwrap_err();
            assert!(error.starts_with("Couldn't add x.zip. "), "{error}");
            assert!(why.split('|').any(|why| error.contains(why)), "{error} instead of {why}");
        }
        for (from, to, why) in [
            ("1.0", "one", "like 1.0"),
            ("Ada", "A\\u202ed", "\"author\""),
            ("Ada", " Ada", "\"author\""),
            ("Text.", "a\\nb", "\"about\""),
            ("Text.", &"a".repeat(201), "\"about\""),
            ("\"name\"", "\"id\":1,\"name\"", "mod.json isn't right"),
        ] {
            let made = zip(&[("a/mod.json", json.replace(from, to).as_bytes()), (texture, &png(4))]);
            let error = added(dir.path(), "x.zip", &made).unwrap_err();
            assert!(error.contains(why), "{error} instead of {why}");
        }
        let odd = json.replace("\"name\"", &format!("\"x\\n\\u202e{}\":1,\"name\"", "y".repeat(9000)));
        let error = added(dir.path(), "x.zip", &zip(&[("a/mod.json", odd.as_bytes())])).unwrap_err();
        assert!(error.len() < 250 && !error.contains(hidden), "{error}");
        let error = added(dir.path(), "x.zip", b"not a zip").unwrap_err();
        assert!(error.contains("isn't a mod for the game"), "{error}");
        let mut cut = texture_mod("looks");
        let middle = cut.len() / 3;
        cut[middle..middle + 40].fill(0xaa);
        assert!(added(dir.path(), "x.zip", &cut).is_err());
        assert_eq!(list(PC, dir.path()), (vec![], vec![]));
    }

    #[test]
    fn lists_what_it_cannot_use_and_refuses_the_id_of_a_mod_that_ships() {
        let dir = tempfile::tempdir().unwrap();
        let root = root(PC, dir.path());
        std::fs::create_dir_all(&root).unwrap();
        std::fs::write(root.join("bad.zip"), b"x").unwrap();
        std::fs::write(root.join("other.zip"), code_mod("moon", true)).unwrap();
        std::fs::write(root.join("notes.txt"), b"x").unwrap();
        let (mods, broken) = list(PC, dir.path());
        assert_eq!(mods, []);
        assert_eq!(broken.len(), 2);
        assert!(broken[0].why.contains("isn't a mod") && broken[1].why.contains("button"));

        let ships = Mod { id: "moon".into(), name: "Moon".into(), ..Default::default() };
        let error = open(PC, &root.join("other.zip"), &[ships]).unwrap_err();
        assert!(error.contains("Moon is already part of Podrace"), "{error}");
    }

    #[test]
    fn each_version_refuses_the_other_ones_mods() {
        let dir = tempfile::tempdir().unwrap();
        let file = dir.path().join("x.zip");
        let open = |game, zip: &[u8]| {
            std::fs::write(&file, zip).unwrap();
            open(game, &file, &[]).map(|p| p.info.id)
        };
        assert_eq!(open(GC, &gc_mod("moon", false)), Ok("moon".into()));
        assert_eq!(open(PC, &code_mod("moon", false)), Ok("moon".into()));
        for (game, zip, whose) in [
            (PC, gc_mod("moon", true), "GameCube"),
            (GC, code_mod("moon", true), "PC"),
            (GC, texture_mod("moon"), "PC"),
        ] {
            let why = format!(
                "Couldn't add x.zip. It's a mod for the {whose} version of the game. Add it on the Mods page of that version."
            );
            assert_eq!(open(game, &zip), Err(why));
        }
        let json = manifest(true);
        let source = zip(&[("a/mod.json", json.as_bytes()), ("a/mod.c", b"x")]);
        assert!(open(GC, &source).unwrap_err().contains("only has the mod's source"));
        assert!(open(GC, &zip(&[("a/mod.json", json.as_bytes())])).unwrap_err().contains("no code in it"));
        let bad = zip(&[("a/mod.json", json.as_bytes()), ("a/mod.gcm", b"PGCM")]);
        assert!(open(GC, &bad).unwrap_err().contains("mod.gcm"));
    }
}
