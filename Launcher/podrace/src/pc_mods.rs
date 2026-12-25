// SPDX-License-Identifier: GPL-2.0-or-later
//! The PC game's mods. They are built into `podrace-pc.dll` from `Launcher/pc/mods`, and stay off until
//! the launcher names them. `Launcher/pc/mods.py` puts the list of them in the DLL.

use std::path::Path;

use podrace_proto::{PlayerInfo, RoomMod, RoomSettings, MAX_MODS, MAX_MOD_CHARS};
use serde::{Deserialize, Serialize};
use serde_json::{json, Value};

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
    pub about: String,
    /// Off for one that only changes how the game looks.
    pub changes_game: bool,
    /// Of its source, so that two builds with the same version but different code aren't taken for
    /// the same mod.
    pub hash: String,
}

impl Mod {
    pub fn room_mod(&self) -> RoomMod {
        RoomMod {
            id: self.id.clone(),
            name: self.name.clone(),
            version: self.version.clone(),
            hash: self.hash.clone(),
        }
    }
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

    /// Its label, and who had it on if that was only one of two players.
    pub fn label_in(&self, solo: bool) -> String {
        match self.seats[..] {
            [seat] if !solo => format!("{} (Player {})", self.label(), seat.min(1) + 1),
            _ => self.label(),
        }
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

/// Every mod in this Podrace.
pub fn all() -> Result<Vec<Mod>, String> {
    read(&pc::find_runner()?.with_extension("dll"))
}

/// The mods in `all` with these ids.
pub fn pick(all: &[Mod], ids: &[String]) -> Result<Vec<Mod>, String> {
    ids.iter()
        .map(|id| {
            all.iter()
                .find(|m| m.id == *id)
                .cloned()
                .ok_or_else(|| {
                    format!("This Podrace doesn't have the mod {id}. Turn it off on the Mods page.")
                })
        })
        .collect()
}

/// The mods that change the game in a room, or why its two players can't run them. Each player's own
/// Podrace checks this, before it is ready and again when the run starts.
pub fn for_room(
    all: &[Mod],
    settings: &RoomSettings,
    peer: &PlayerInfo,
) -> Result<Vec<Mod>, String> {
    let mut wanted = settings.mods.clone();
    if wanted.is_empty() && settings.baby_menu {
        // All that a Podrace or room server from before 0.9.0 passes on.
        wanted = pick(all, &[BABY_MENU.into()])?.iter().map(Mod::room_mod).collect();
    }
    let mut mods = Vec::new();
    for wanted in wanted {
        let label = format!("{} {}", wanted.name, wanted.version);
        let other_build = |who: &str| {
            format!("{who} another build of the mod {label}. Both players need the same one: update Podrace, or the host turns it off.")
        };
        let Some(here) = all.iter().find(|m| m.id == wanted.id) else {
            return Err(format!(
                "The host picked the mod {label}, which your Podrace doesn't have. Update Podrace, or ask the host to turn it off."
            ));
        };
        if here.hash != wanted.hash || !here.changes_game {
            return Err(other_build("You have"));
        }
        let start = format!("{}:", wanted.id);
        match &peer.mods {
            Some(theirs) if theirs.contains(&wanted.key()) => {}
            Some(theirs) if theirs.iter().any(|m| m.starts_with(&start)) => {
                return Err(other_build(&format!("{} has", peer.name)));
            }
            Some(_) => {
                return Err(format!(
                    "{}'s Podrace doesn't have the mod {label}. They need to update Podrace, or the host turns it off.",
                    peer.name
                ));
            }
            None if wanted.id == BABY_MENU => {}
            None => {
                return Err(format!(
                    "The mod {label} needs a newer Podrace for {} or a newer room server. Turn it off to play here.",
                    peer.name
                ));
            }
        }
        mods.push(here.clone());
    }
    Ok(mods)
}

/// Every mod in a run, for its replay: `shared` runs in both games, and `mine` and `theirs` only
/// change what one player sees.
pub fn used_in_room(shared: &[Mod], mine: &[Mod], seat: u8, theirs: &[Used]) -> Vec<Used> {
    let mut used: Vec<Used> = shared.iter().map(|m| Used::new(m, &[0, 1])).collect();
    used.extend(mine.iter().map(|m| Used::new(m, &[seat])));
    for m in theirs {
        match used.iter_mut().find(|u| u.id == m.id && u.hash == m.hash) {
            Some(same) => same.seats = vec![0, 1],
            None => used.push(Used { seats: vec![1 - seat.min(1)], ..m.clone() }),
        }
    }
    used
}

const MESSAGE: &str = "pc_mods";

/// Tells the partner which mods change only what this player sees, for the replay.
pub fn to_message(looks: &[Mod]) -> Value {
    json!({ MESSAGE: looks.iter().map(|m| Used::new(m, &[])).collect::<Vec<_>>() })
}

/// The partner's `to_message`, if this is one.
pub fn from_message(data: &Value) -> Option<Vec<Used>> {
    let list = Vec::<Used>::deserialize(data.get(MESSAGE)?).unwrap_or_default();
    let cut = |text: String| text.chars().take(MAX_MOD_CHARS).collect();
    let mods = list.into_iter().take(MAX_MODS).map(|m| Used {
        id: cut(m.id),
        name: cut(m.name),
        author: cut(m.author),
        version: cut(m.version),
        hash: cut(m.hash),
        changes_game: false,
        seats: Vec::new(),
    });
    Some(mods.collect())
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
        assert_eq!(why, "This Podrace doesn't have the mod gone. Turn it off on the Mods page.");
    }

    fn partner(mods: Option<&[&str]>) -> PlayerInfo {
        serde_json::from_value(json!({
            "name": "Bea", "version": "0.9.0", "game": null, "revision": null, "codes": null,
            "mods": mods,
        }))
        .unwrap()
    }

    #[test]
    fn a_room_runs_a_mod_only_when_both_have_the_same_one() {
        let all = list();
        let room = RoomSettings { mods: vec![all[0].room_mod()], ..Default::default() };
        let both = partner(Some(&["baby-menu:0011"]));
        assert_eq!(for_room(&all, &room, &both), Ok(vec![all[0].clone()]));
        assert_eq!(for_room(&all, &RoomSettings::default(), &partner(Some(&[]))), Ok(vec![]));

        for (mods, why) in [
            (&["baby-menu:ffff"][..], "Bea has another build of the mod Baby menu 1.0."),
            (&["baby-menus:0011"], "Bea's Podrace doesn't have the mod Baby menu 1.0."),
        ] {
            let error = for_room(&all, &room, &partner(Some(mods))).unwrap_err();
            assert!(error.starts_with(why), "{error}");
        }
        let error = for_room(&all[1..], &room, &both).unwrap_err();
        assert!(error.contains("Baby menu 1.0, which your Podrace doesn't have"), "{error}");
        let mut other = all.clone();
        other[0].hash = "ffff".into();
        assert!(for_room(&other, &room, &both).unwrap_err().starts_with("You have another build"));
    }

    #[test]
    fn only_the_baby_menu_works_with_a_podrace_or_server_from_before_the_list() {
        let mut all = list();
        let old = RoomSettings { baby_menu: true, ..Default::default() };
        assert_eq!(for_room(&all, &old, &partner(None)), Ok(vec![all[0].clone()]));
        all[1].changes_game = true;
        let room = RoomSettings { mods: vec![all[1].room_mod()], ..Default::default() };
        let error = for_room(&all, &room, &partner(None)).unwrap_err();
        assert!(error.starts_with("The mod Café 1.2 needs a newer Podrace for Bea"), "{error}");
    }

    #[test]
    fn a_room_replay_lists_the_mods_of_both_players() {
        let all = list();
        let theirs = from_message(&to_message(&all[1..])).unwrap();
        assert!(from_message(&json!({"ice": 1})).is_none());
        let seats = |used: &[Used]| used.iter().map(|m| m.seats.clone()).collect::<Vec<_>>();
        let used = used_in_room(&all[..1], &[], 0, &theirs);
        assert_eq!(seats(&used), [vec![0, 1], vec![1]]);
        assert_eq!((used[1].name.as_str(), used[1].changes_game), ("Café", false));
        assert_eq!(seats(&used_in_room(&[], &all[1..], 1, &theirs)), [vec![0, 1]]);
        assert_eq!(seats(&used_in_room(&[], &all[1..], 1, &[])), [vec![1]]);
        // The partner can't make a mod look like one that changes the game.
        let lie = json!({"pc_mods": [{"id": "x", "changes_game": true, "seats": [0, 1]}]});
        let lie = from_message(&lie).unwrap();
        assert!(!lie[0].changes_game && lie[0].seats.is_empty());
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
        let guests = Used { version: "1.0".into(), seats: vec![1], ..old.clone() };
        assert_eq!(guests.label_in(false), "Baby menu 1.0 (Player 2)");
        assert_eq!(Used::old_baby_menu(true).label_in(true), "Baby menu");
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
