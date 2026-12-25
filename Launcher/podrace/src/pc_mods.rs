// SPDX-License-Identifier: GPL-2.0-or-later
//! The PC game's mods. They are built into `podrace-pc.dll` from `Launcher/pc/mods`, and stay off until
//! the launcher names them. `Launcher/pc/mods.py` puts the list of them in the DLL.

use std::path::Path;

use serde::{Deserialize, Serialize};

use crate::pc;

/// Comes before the list in the DLL. `mods.py` has the same line.
const MARKER: &[u8] = b"PODRACE-PC-MODS\n";

pub const BABY_MENU: &str = "baby-menu";

#[derive(Clone, Debug, Default, PartialEq, Eq, Deserialize)]
pub struct Mod {
    /// The name of its folder.
    pub id: String,
    pub name: String,
    pub author: String,
    pub version: String,
    #[allow(dead_code)] // The Mods page will show it.
    pub about: String,
    /// Off for one that only changes how the game looks.
    pub changes_game: bool,
    /// Of its source, so that two builds with the same version but different code aren't taken for
    /// the same mod.
    pub hash: String,
}

/// A mod that was on in a replay. A field missing from the file is empty.
#[derive(Clone, Debug, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(default)]
pub struct Used {
    pub id: String,
    pub name: String,
    pub author: String,
    pub version: String,
    pub hash: String,
    pub changes_game: bool,
    /// Whose game had it on: 0 the host's, 1 the guest's. A solo game is 0.
    pub seats: Vec<u8>,
}

impl Used {
    pub fn new(module: &Mod, seats: &[u8]) -> Self {
        Self {
            id: module.id.clone(),
            name: module.name.clone(),
            author: module.author.clone(),
            version: module.version.clone(),
            hash: module.hash.clone(),
            changes_game: module.changes_game,
            seats: seats.to_vec(),
        }
    }

    /// The practice menu, as replays from before the list of mods had it.
    pub fn old_baby_menu(solo: bool) -> Self {
        Self {
            id: BABY_MENU.into(),
            name: "Baby menu".into(),
            changes_game: true,
            seats: if solo { vec![0] } else { vec![0, 1] },
            ..Self::default()
        }
    }

    /// Its name, with the version if the file has it.
    pub fn label(&self) -> String {
        let name = if self.name.is_empty() { &self.id } else { &self.name };
        format!("{name} {}", self.version).trim_end().to_string()
    }
}

fn parse(dll: &[u8]) -> Option<Vec<Mod>> {
    let start = dll.windows(MARKER.len()).position(|w| w == MARKER)? + MARKER.len();
    let list = &dll[start..];
    serde_json::from_slice(&list[..list.iter().position(|b| *b == 0)?]).ok()
}

fn read(dll: &Path) -> Result<Vec<Mod>, String> {
    let bytes = std::fs::read(dll).map_err(|e| format!("Couldn't read {}: {e}", dll.display()))?;
    parse(&bytes).ok_or_else(|| {
        format!("There is no list of mods in {}. Reinstall Podrace.", dll.display())
    })
}

/// The ids of the mods a game starts with.
pub fn picked(baby_menu: bool) -> Vec<String> {
    baby_menu.then(|| BABY_MENU.into()).into_iter().collect()
}

/// Every mod in this Podrace.
pub fn all() -> Result<Vec<Mod>, String> {
    read(&pc::find_runner()?.with_extension("dll"))
}

/// The mods with these ids. Naming none needs no DLL.
pub fn named(ids: &[String]) -> Result<Vec<Mod>, String> {
    if ids.is_empty() {
        return Ok(Vec::new());
    }
    pick(&all()?, ids)
}

fn pick(all: &[Mod], ids: &[String]) -> Result<Vec<Mod>, String> {
    ids.iter()
        .map(|id| {
            all.iter()
                .find(|m| m.id == *id)
                .cloned()
                .ok_or_else(|| format!("This Podrace doesn't have the mod {id}."))
        })
        .collect()
}

/// What to turn on to play back a replay recorded in `seat`, and what to tell the player about it.
/// One that changes the game has to be here. One that doesn't can be left out.
pub fn for_playback(used: &[Used], seat: u8) -> Result<(Vec<String>, Option<String>), String> {
    let used: Vec<&Used> =
        used.iter().filter(|m| m.changes_game || m.seats.contains(&seat)).collect();
    if used.is_empty() {
        return Ok((Vec::new(), None));
    }
    match_up(&all()?, &used)
}

fn match_up(all: &[Mod], used: &[&Used]) -> Result<(Vec<String>, Option<String>), String> {
    let mut ids = Vec::new();
    let mut notes = Vec::new();
    for used in used {
        let label = used.label();
        match all.iter().find(|m| m.id == used.id) {
            Some(here) => {
                ids.push(here.id.clone());
                // Older files don't say which version it was.
                if used.changes_game && !used.hash.is_empty() && used.hash != here.hash {
                    notes.push(format!(
                        "It used the mod {label}, and this Podrace has another build of it ({}), so \
                         it may play differently.",
                        here.version
                    ));
                }
            }
            None if used.changes_game => {
                return Err(format!(
                    "This replay used the mod {label}, which this Podrace doesn't have. To watch \
                     it, use the Podrace that made it."
                ));
            }
            None => notes.push(format!(
                "This Podrace doesn't have the mod {label}, so the replay plays without it. It only \
                 changed how the game looked."
            )),
        }
    }
    Ok((ids, (!notes.is_empty()).then(|| notes.join(" "))))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn list() -> Vec<Mod> {
        let mut dll = b"MZ something PODRACE-PC-MODS".to_vec();
        dll.extend_from_slice(b"\0 more ");
        dll.extend_from_slice(MARKER);
        dll.extend_from_slice(
            br#"[{"id":"baby-menu","name":"Baby menu","author":"A","version":"1.0","about":"Text",
                "changes_game":true,"hash":"0011"},
                {"id":"caf","name":"Caf\u00e9","author":"B","version":"1.2","about":"Text",
                "changes_game":false,"hash":"2233"}]"#,
        );
        dll.extend_from_slice(b"\0 the rest");
        parse(&dll).unwrap()
    }

    #[test]
    fn reads_the_list_in_the_dll() {
        let mods = list();
        assert_eq!(mods.len(), 2);
        assert_eq!((mods[0].id.as_str(), mods[0].changes_game), (BABY_MENU, true));
        assert_eq!((mods[1].name.as_str(), mods[1].hash.as_str()), ("Café", "2233"));
        assert!(parse(b"no list here").is_none());
        assert!(parse(b"PODRACE-PC-MODS\n[]").is_none(), "cut short");
    }

    #[test]
    fn names_a_mod_it_does_not_have() {
        assert_eq!(pick(&list(), &["caf".into()]).unwrap()[0].id, "caf");
        let why = pick(&list(), &["caf".into(), "gone".into()]).unwrap_err();
        assert_eq!(why, "This Podrace doesn't have the mod gone.");
        assert_eq!(named(&[]), Ok(Vec::new()));
    }

    #[test]
    fn playback_uses_the_same_mods_or_says_which_it_cannot() {
        let all = list();
        let baby = Used::new(&all[0], &[0, 1]);
        let looks = Used::new(&all[1], &[1]);
        assert_eq!(
            match_up(&all, &[&baby, &looks]),
            Ok((vec!["baby-menu".into(), "caf".into()], None))
        );
        // From before replays had versions of mods.
        let old = Used::old_baby_menu(true);
        assert_eq!(old.label(), "Baby menu");
        assert_eq!(match_up(&all, &[&old]), Ok((vec!["baby-menu".into()], None)));

        let other = Used { hash: "ffff".into(), version: "0.9".into(), ..baby.clone() };
        let (ids, note) = match_up(&all, &[&other]).unwrap();
        assert_eq!(ids, ["baby-menu"]);
        assert!(note.unwrap().contains("Baby menu 0.9"));

        assert!(match_up(&all[1..], &[&baby]).unwrap_err().contains("Baby menu 1.0"));
        let (ids, note) = match_up(&all[..1], &[&looks]).unwrap();
        assert!(ids.is_empty());
        assert!(note.unwrap().contains("Café 1.2"));

        // The other player's own choice of looks isn't turned on, so nothing has to be here.
        assert_eq!(for_playback(&[looks], 0), Ok((Vec::new(), None)));
    }
}
