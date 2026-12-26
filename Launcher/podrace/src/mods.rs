// SPDX-License-Identifier: GPL-2.0-or-later
//! Mods for both versions of the game. The PC's that are part of Podrace are built into `podrace-pc.dll`
//! from `Launcher/pc/mods`, and `Launcher/pc/mods.py` puts the list of them in the DLL. The GameCube's
//! come as files in the emulator's Sys folder (`gc_mods`). The player can add others from files
//! (`mod_files`). All stay off until the launcher names them to the game.

use std::path::{Path, PathBuf};

use podrace_proto::{valid_mod_key, PlayerInfo, RoomMod, RoomSettings, MAX_MODS, MAX_MOD_CHARS};
use serde::{Deserialize, Serialize};
use serde_json::{json, Value};

use crate::pc;
use crate::RoomMode;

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
    /// Of its source, or of its file, so that two builds with the same version but different code aren't
    /// taken for the same mod.
    pub hash: String,
    /// The file it came from. None for one that is built into Podrace's DLL.
    #[serde(skip)]
    pub file: Option<PathBuf>,
    /// The file came with Podrace.
    #[serde(skip)]
    pub ships: bool,
    /// It has code. Not known for one that is part of Podrace.
    #[serde(skip)]
    pub code: bool,
}

impl Mod {
    pub fn added(&self) -> bool {
        self.file.is_some() && !self.ships
    }

    /// Whether both players of a room need it, so the host picks it. The GameCube game compares all of
    /// its memory between the two, where each mod has its code.
    pub fn shared(&self, game: RoomMode) -> bool {
        needed(game, self.changes_game)
    }

    pub fn room_mod(&self) -> RoomMod {
        RoomMod {
            id: self.id.clone(),
            name: self.name.clone(),
            version: self.version.clone(),
            hash: self.hash.clone(),
        }
    }
}

fn needed(game: RoomMode, changes_game: bool) -> bool {
    game == RoomMode::GameCube || changes_game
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
    /// The player added it from a file, so it isn't one that Podrace's authors have looked at.
    pub added: bool,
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
            added: module.added(),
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

    /// Its label, whether it was one that a player added, and who had it on if that was only one of two
    /// players.
    pub fn label_in(&self, solo: bool) -> String {
        let mut notes = Vec::new();
        if self.added {
            notes.push(format!("added from a file, {}", self.hash));
        }
        match self.seats[..] {
            [seat] if !solo => notes.push(format!("Player {}", seat.min(1) + 1)),
            _ => {}
        }
        if notes.is_empty() {
            return self.label();
        }
        format!("{} ({})", self.label(), notes.join(", "))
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

/// The PC mods in this Podrace, then those in `added`. One that has become part of Podrace since it was
/// added is only listed as that.
pub fn all(added: Vec<Mod>) -> Result<Vec<Mod>, String> {
    Ok(join(read(&pc::find_runner()?.with_extension("dll"))?, added))
}

pub fn join(mut mods: Vec<Mod>, added: Vec<Mod>) -> Vec<Mod> {
    let ships = mods.len();
    for module in added {
        if !mods[..ships].iter().any(|m| m.id == module.id) {
            mods.push(module);
        }
    }
    mods
}

/// The mods in `all` with these ids.
pub fn pick(all: &[Mod], ids: &[String]) -> Result<Vec<Mod>, String> {
    ids.iter()
        .map(|id| {
            all.iter()
                .find(|m| m.id == *id)
                .cloned()
                .ok_or_else(|| {
                    format!("You don't have the mod {id}. Turn it off on the Mods page.")
                })
        })
        .collect()
}

/// The mods that both players of a room run, or why its two players can't run them. Each player's own
/// Podrace checks this, before it is ready and again when the run starts.
pub fn for_room(
    game: RoomMode,
    all: &[Mod],
    settings: &RoomSettings,
    peer: &PlayerInfo,
) -> Result<Vec<Mod>, String> {
    let mut wanted = settings.mods.clone();
    if game == RoomMode::Pc && wanted.is_empty() && settings.baby_menu {
        // All that a Podrace or room server from before 0.9.0 passes on.
        wanted = pick(all, &[BABY_MENU.into()])?.iter().map(Mod::room_mod).collect();
    }
    let mut mods = Vec::new();
    for wanted in wanted {
        let label = format!("{} {}", wanted.name, wanted.version);
        let Some(here) = all.iter().find(|m| m.id == wanted.id) else {
            return Err(format!(
                "The host picked the mod {label}, which you don't have. Ask {} for its file and add it on the Mods page. If it's part of Podrace, update Podrace instead.",
                peer.name
            ));
        };
        let other_build = |who: &str| {
            let fix = if here.added() {
                "one of you sends their file, and the other adds it on the Mods page"
            } else {
                "update Podrace, or the host turns it off"
            };
            format!("{who} another build of the mod {label}. Both players need the same one: {fix}.")
        };
        if here.hash != wanted.hash || !here.shared(game) {
            return Err(other_build("You have"));
        }
        let start = format!("{}:", wanted.id);
        match &peer.mods {
            Some(theirs) if theirs.contains(&wanted.key()) => {}
            Some(theirs) if theirs.iter().any(|m| m.starts_with(&start)) => {
                return Err(other_build(&format!("{} has", peer.name)));
            }
            Some(_) => {
                let fix = if here.added() {
                    "Send them its file to add on their Mods page"
                } else {
                    "They need to update Podrace"
                };
                return Err(format!(
                    "{} doesn't have the mod {label}. {fix}, or the host turns it off.",
                    peer.name
                ));
            }
            None if game == RoomMode::Pc && wanted.id == BABY_MENU => {}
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
const GAME: &str = "pc_mods_game";

/// What the partner said about their mods.
#[derive(Debug, PartialEq, Eq)]
pub struct Told {
    /// Those that change only what they see, for the replay.
    pub looks: Vec<Used>,
    /// The keys of those they have that a room can run, if they have changed since they joined. None
    /// from a Podrace that couldn't add mods.
    pub have: Option<Vec<String>>,
}

/// The keys of the mods in `all` that a room can run.
pub fn game_keys(game: RoomMode, all: &[Mod]) -> Vec<String> {
    all.iter().filter(|m| m.shared(game)).map(|m| m.room_mod().key()).collect()
}

/// Tells the partner which mods change only what this player sees, and which ones for both players this
/// player has now: one can be added while in a room.
pub fn to_message(game: RoomMode, looks: &[Mod], all: &[Mod]) -> Value {
    json!({
        MESSAGE: looks.iter().map(|m| Used::new(m, &[])).collect::<Vec<_>>(),
        GAME: game_keys(game, all),
    })
}

/// The partner's `to_message`, if this is one.
pub fn from_message(data: &Value) -> Option<Told> {
    let list = Vec::<Used>::deserialize(data.get(MESSAGE)?).unwrap_or_default();
    let cut = |text: String| text.chars().take(MAX_MOD_CHARS).collect();
    let mods = list.into_iter().take(MAX_MODS).map(|m| Used {
        id: cut(m.id),
        name: cut(m.name),
        author: cut(m.author),
        version: cut(m.version),
        hash: cut(m.hash),
        changes_game: false,
        added: m.added,
        seats: Vec::new(),
    });
    let have = data.get(GAME).and_then(|keys| Vec::<String>::deserialize(keys).ok());
    Some(Told {
        looks: mods.collect(),
        have: have.map(|keys| keys.into_iter().filter(|k| valid_mod_key(k)).take(MAX_MODS).collect()),
    })
}

/// What to turn on to play back a replay recorded in `seat`, and what to tell the player about it.
/// One that both players needed has to be in `all`. One that didn't change the PC game can be left out.
pub fn for_playback(
    game: RoomMode,
    all: Result<&[Mod], String>,
    used: &[Used],
    seat: u8,
) -> Result<(Vec<Mod>, Option<String>), String> {
    let used: Vec<&Used> =
        used.iter().filter(|m| needed(game, m.changes_game) || m.seats.contains(&seat)).collect();
    if used.is_empty() {
        return Ok((Vec::new(), None));
    }
    match_up(game, all?, &used)
}

fn match_up(game: RoomMode, all: &[Mod], used: &[&Used]) -> Result<(Vec<Mod>, Option<String>), String> {
    let mut mods = Vec::new();
    let mut notes = Vec::new();
    for used in used {
        let needed = needed(game, used.changes_game);
        let label = used.label();
        let added = if used.added { format!(", which a player added from a file ({})", used.hash) } else { String::new() };
        let here = all.iter().find(|m| m.id == used.id);
        // Older files don't say which version it was.
        let other = here.filter(|here| !used.hash.is_empty() && used.hash != here.hash);
        match here {
            Some(here) if here.shared(game) && !needed => notes.push(format!(
                "It used the mod {label}, which only changed how the game looked. Your {} changes the \
                 game, so the replay plays without it.",
                here.version
            )),
            Some(here) if other.is_some() && needed && used.added && here.added() => {
                return Err(format!(
                    "This replay used the mod {label}{added}, and you have another build of it ({}). To \
                     watch it, ask for that file and add it on the Mods page.",
                    here.version
                ));
            }
            Some(here) => {
                mods.push(here.clone());
                if other.is_some() && needed {
                    notes.push(format!(
                        "It used the mod {label}{added}, and you have another build of it ({}), so it \
                         may play differently.",
                        here.version
                    ));
                }
            }
            None if needed && used.added => {
                return Err(format!(
                    "This replay used the mod {label}{added}. To watch it, ask for that file and add \
                     it on the Mods page."
                ));
            }
            None if needed => {
                return Err(format!(
                    "This replay used the mod {label}, which this Podrace doesn't have. To watch \
                     it, use the Podrace that made it."
                ));
            }
            None => notes.push(format!(
                "You don't have the mod {label}, so the replay plays without it. It only \
                 changed how the game looked."
            )),
        }
    }
    Ok((mods, (!notes.is_empty()).then(|| notes.join(" "))))
}

#[cfg(test)]
mod tests {
    use super::*;

    const GC: RoomMode = RoomMode::GameCube;
    const PC: RoomMode = RoomMode::Pc;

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
        assert_eq!(why, "You don't have the mod gone. Turn it off on the Mods page.");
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
        assert_eq!(for_room(PC, &all, &room, &both), Ok(vec![all[0].clone()]));
        assert_eq!(for_room(PC, &all, &RoomSettings::default(), &partner(Some(&[]))), Ok(vec![]));

        for (mods, why) in [
            (&["baby-menu:ffff"][..], "Bea has another build of the mod Baby menu 1.0."),
            (&["baby-menus:0011"], "Bea doesn't have the mod Baby menu 1.0. They need to update"),
        ] {
            let error = for_room(PC, &all, &room, &partner(Some(mods))).unwrap_err();
            assert!(error.starts_with(why), "{error}");
        }
        let error = for_room(PC, &all[1..], &room, &both).unwrap_err();
        assert!(error.contains("Baby menu 1.0, which you don't have. Ask Bea"), "{error}");
        let mut other = all.clone();
        other[0].hash = "ffff".into();
        assert!(for_room(PC, &other, &room, &both).unwrap_err().starts_with("You have another build"));

        // One that a player added.
        other[0].file = Some("baby-menu.zip".into());
        let error = for_room(PC, &other, &room, &both).unwrap_err();
        assert!(error.contains("one of you sends their file"), "{error}");
        let room = RoomSettings { mods: vec![other[0].room_mod()], ..Default::default() };
        let error = for_room(PC, &other, &room, &partner(Some(&[]))).unwrap_err();
        assert!(error.contains("Send them its file"), "{error}");
        assert_eq!(for_room(PC, &other, &room, &partner(Some(&["baby-menu:ffff"]))), Ok(vec![other[0].clone()]));
    }

    #[test]
    fn a_mod_that_became_part_of_podrace_takes_over_from_the_added_one() {
        let all = list();
        let added = |id: &str| Mod { id: id.into(), file: Some(format!("{id}.zip").into()), ..all[1].clone() };
        let mods = join(all.clone(), vec![added("caf"), added("moon")]);
        let ids: Vec<_> = mods.iter().map(|m| (m.id.as_str(), m.added())).collect();
        assert_eq!(ids, [("baby-menu", false), ("caf", false), ("moon", true)]);
    }

    #[test]
    fn only_the_baby_menu_works_with_a_podrace_or_server_from_before_the_list() {
        let mut all = list();
        let old = RoomSettings { baby_menu: true, ..Default::default() };
        assert_eq!(for_room(PC, &all, &old, &partner(None)), Ok(vec![all[0].clone()]));
        all[1].changes_game = true;
        let room = RoomSettings { mods: vec![all[1].room_mod()], ..Default::default() };
        let error = for_room(PC, &all, &room, &partner(None)).unwrap_err();
        assert!(error.starts_with("The mod Café 1.2 needs a newer Podrace for Bea"), "{error}");
    }

    #[test]
    fn a_room_replay_lists_the_mods_of_both_players() {
        let all = list();
        let told = from_message(&to_message(PC, &all[1..], &all)).unwrap();
        assert_eq!(told.have, Some(vec!["baby-menu:0011".to_string()]));
        let theirs = told.looks;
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
        assert!(!lie.looks[0].changes_game && lie.looks[0].seats.is_empty());
        assert_eq!(lie.have, None);
        let odd = json!({"pc_mods": [], "pc_mods_game": ["moon:0011", "Not a key"]});
        assert_eq!(from_message(&odd).unwrap().have, Some(vec!["moon:0011".to_string()]));
    }

    #[test]
    fn playback_uses_the_same_mods_or_says_which_it_cannot() {
        let all = list();
        let baby = Used::new(&all[0], &[0, 1]);
        let looks = Used::new(&all[1], &[1]);
        assert_eq!(
            match_up(PC, &all, &[&baby, &looks]),
            Ok((all.clone(), None))
        );
        // From before replays had versions of mods.
        let old = Used::old_baby_menu(true);
        assert_eq!(old.label(), "Baby menu");
        let guests = Used { version: "1.0".into(), seats: vec![1], ..old.clone() };
        assert_eq!(guests.label_in(false), "Baby menu 1.0 (Player 2)");
        assert_eq!(Used::old_baby_menu(true).label_in(true), "Baby menu");
        assert_eq!(match_up(PC, &all, &[&old]), Ok((vec![all[0].clone()], None)));

        let other = Used { hash: "ffff".into(), version: "0.9".into(), ..baby.clone() };
        let (mods, note) = match_up(PC, &all, &[&other]).unwrap();
        assert_eq!(mods, all[..1]);
        assert!(note.unwrap().contains("Baby menu 0.9"));

        assert!(match_up(PC, &all[1..], &[&baby]).unwrap_err().contains("Baby menu 1.0"));
        let added = Used { added: true, ..baby.clone() };
        let error = match_up(PC, &all[1..], &[&added]).unwrap_err();
        assert!(error.contains("added from a file (0011). To watch it, ask for that file"), "{error}");
        assert_eq!(added.label_in(true), "Baby menu 1.0 (added from a file, 0011)");
        assert_eq!(
            Used { seats: vec![0], ..added }.label_in(false),
            "Baby menu 1.0 (added from a file, 0011, Player 1)"
        );
        // Both have it from a file, so the right one can be added.
        let mut mine = all[0].clone();
        mine.file = Some("baby-menu.zip".into());
        assert_eq!(match_up(PC, &[mine.clone()], &[&Used { added: true, ..baby.clone() }]), Ok((vec![mine.clone()], None)));
        let error = match_up(PC, &[mine], &[&Used { added: true, ..other.clone() }]).unwrap_err();
        assert!(error.contains("another build of it (1.0)") && error.contains("ask for that file"), "{error}");
        // It has become part of Podrace since.
        assert_eq!(match_up(PC, &all, &[&Used { added: true, ..other }]).unwrap().0, all[..1]);
        // A later version changes the game, and the one in the replay didn't.
        let mut later = all[1].clone();
        (later.changes_game, later.version) = (true, "2.0".into());
        let (mods, note) = match_up(PC, &[later], &[&looks]).unwrap();
        assert!(mods.is_empty() && note.unwrap().contains("Your 2.0 changes the game"));

        let (mods, note) = match_up(PC, &all[..1], &[&looks]).unwrap();
        assert!(mods.is_empty());
        assert!(note.unwrap().contains("Café 1.2"));

        // The other player's own choice of looks isn't turned on, so nothing has to be here.
        assert_eq!(for_playback(PC, Err("not read".into()), &[looks], 0), Ok((Vec::new(), None)));
    }

    #[test]
    fn both_gamecube_players_need_every_mod() {
        let all = list();
        let looks = RoomSettings { mods: vec![all[1].room_mod()], ..Default::default() };
        let both = partner(Some(&["baby-menu:0011", "caf:2233"]));
        assert_eq!(game_keys(GC, &all), ["baby-menu:0011", "caf:2233"]);
        assert_eq!(for_room(GC, &all, &looks, &both), Ok(vec![all[1].clone()]));
        assert!(for_room(PC, &all, &looks, &both).is_err());
        let error = for_room(GC, &all, &looks, &partner(Some(&[]))).unwrap_err();
        assert!(error.starts_with("Bea doesn't have the mod Caf\u{e9} 1.2."), "{error}");
        // The Baby menu is a mod for the PC game, so nothing older knew it here.
        let old = RoomSettings { baby_menu: true, ..Default::default() };
        assert_eq!(for_room(GC, &all, &old, &partner(None)), Ok(vec![]));
        let room = RoomSettings { mods: vec![all[0].room_mod()], ..Default::default() };
        assert!(for_room(GC, &all, &room, &partner(None)).unwrap_err().contains("newer room server"));

        let told = from_message(&to_message(GC, &[], &all)).unwrap();
        assert_eq!((told.looks, told.have), (vec![], Some(game_keys(GC, &all))));

        let used = Used::new(&all[1], &[0, 1]);
        let replay = |all: &[Mod], used: &Used| for_playback(GC, Ok(all), &[used.clone()], 0);
        assert_eq!(replay(&all, &used), Ok((vec![all[1].clone()], None)));
        let error = replay(&all[..1], &used).unwrap_err();
        assert!(error.contains("which this Podrace doesn't have"), "{error}");
        let error = replay(&all[..1], &Used { added: true, ..used.clone() }).unwrap_err();
        assert!(error.contains("ask for that file and add it"), "{error}");
        let (mods, note) = replay(&all, &Used { hash: "ffff".into(), ..used }).unwrap();
        assert_eq!(mods, all[1..]);
        assert!(note.unwrap().contains("it may play differently"));
    }
}
