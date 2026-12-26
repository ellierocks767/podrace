//! Gecko codes: kept in Podrace's config, handed to the emulator as an INI for each run
//! (ORCA_LINK_GECKO, see Source/Core/Core/Orca/Profile.h LinkCodesFile). Both players must run the
//! same enabled codes, so the lobby compares `hash()`.

use std::path::{Path, PathBuf};

use serde::{Deserialize, Serialize};
use sha2::{Digest, Sha256};

use crate::disc::LSW1;
use crate::settings::{write_whole, Dirs};

#[derive(Clone, Debug, Default, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct Code {
    pub name: String,
    pub creator: String,
    pub notes: String,
    /// The code itself, one "XXXXXXXX YYYYYYYY" pair per line.
    pub lines: String,
    pub enabled: bool,
}

impl Code {
    /// The code's words, normalized ("04001234 00000063"), or why it can't run.
    pub fn words(&self) -> Result<Vec<String>, String> {
        let mut out = Vec::new();
        for (i, line) in self.lines.lines().enumerate() {
            let line = line.trim();
            if line.is_empty() {
                continue;
            }
            let parts: Vec<&str> = line.split_whitespace().collect();
            let ok = parts.len() == 2
                && parts
                    .iter()
                    .all(|p| p.len() == 8 && p.chars().all(|c| c.is_ascii_hexdigit()));
            if !ok {
                return Err(format!(
                    "Line {} isn't two 8-digit hex words: {line}",
                    i + 1
                ));
            }
            out.push(format!(
                "{} {}",
                parts[0].to_ascii_uppercase(),
                parts[1].to_ascii_uppercase()
            ));
        }
        if out.is_empty() {
            return Err("The code has no lines.".into());
        }
        Ok(out)
    }

    pub fn problem(&self, all: &[Code]) -> Option<String> {
        let name = self.name.trim();
        if name.is_empty() {
            return Some("Give the code a name.".into());
        }
        if name.contains(['[', ']']) {
            return Some("A name can't contain [ or ].".into());
        }
        if all.iter().filter(|c| c.name.trim() == name).count() > 1 {
            return Some(format!("Two codes are called {name}."));
        }
        self.words().err()
    }
}

/// Codes bundled with Podrace, in Dolphin's GameSettings format.
const BUNDLED: &str = include_str!("../assets/codes.ini");

#[derive(Clone, Debug, Default, Serialize, Deserialize)]
#[serde(default)]
pub struct Codes {
    pub list: Vec<Code>,
    /// Bundled codes from `ADDED_LATER` this list has already been given, so one a player deleted
    /// stays deleted.
    pub offered: Vec<String>,
}

/// Bundled codes that came after players already had a saved list. Each is added once, turned off.
const ADDED_LATER: [&str; 4] = ["No Title Movie", "Room Timer", "Room Retry", "Input Display"];

impl Codes {
    /// The saved codes, or on first launch (no codes.json yet) the bundled ones, all off.
    pub fn load(dirs: &Dirs) -> Self {
        match std::fs::read_to_string(dirs.config.join("codes.json")) {
            Ok(text) => {
                let mut saved: Self = serde_json::from_str(&text).unwrap_or_default();
                saved.upgrade_nocuts();
                saved.add_new_bundled();
                saved
            }
            Err(_) => Self::bundled(),
        }
    }

    /// Adds each bundled code in `ADDED_LATER` this list hasn't been given yet, turned off. One the
    /// player already has (by name) is left as it is.
    fn add_new_bundled(&mut self) {
        let bundled = Self::bundled();
        for name in ADDED_LATER {
            if self.offered.iter().any(|n| n == name) {
                continue;
            }
            self.offered.push(name.to_string());
            if self.list.iter().any(|c| c.name.trim() == name) {
                continue;
            }
            if let Some(code) = bundled.list.iter().find(|c| c.name == name) {
                self.list.push(code.clone());
            }
        }
    }

    /// Replaces an unmodified copy of an older Nocuts Noships (coolestto's original 2.2, the
    /// compact C0 of 2.2 Podrace shipped before, 3.0 to 3.7) with the bundled one,
    /// keeping the user's enabled toggle and notes intact.
    fn upgrade_nocuts(&mut self) {
        const OLD_SHA256: [&str; 11] = [
            // coolestto's original 2.2
            "fbec5fdb357e67afd48e599f757688a428c7eb8317c39a28a2168e2c9f09a220",
            // Podrace's compact C0 of 2.2
            "5ea8ebb2029e6177f63e37f1dddddc73a7d285807e9d9dfedeec814535d8605a",
            // 3.0, whose skip left the pause menu blocked after scenes with their own music
            "316b56347f4518f867d8a258dc6a214833d350e49b329965480d3ac8038fad67",
            // 3.1, with 2.2's level redirects and Kashyyyk_A Free Play flag still in
            "785dba3c243bad02bed048e696b1dc9c018e30e919b483d5147006aae83e72b0",
            // 3.2, before the status screen speed-up and the endings going to the Diner
            "e15d62fc49a5d8d5dc3cae53eb00e253148f9f0bab9b31b38b61ca1d2bac2a0a",
            // 3.3, which still loaded Gungan_Intro2 and Rescue_Intro4 before their A levels
            "d89e618d047226bd6db18c9e278264e227e79e9d93243592b18b88fc49332bbf",
            // 3.4, which still loaded Story's status screens
            "45f568a21b010f6ee7b432e2069a7c79d66bd7009318891c09ea1828ca870440",
            // 3.5, whose skipped status screens could fire again in the next chapter
            "d58fe59c0c41496db9faf9a954a8b5c686a5824bb5f154b5a0fab945b301d32a",
            // 3.6, which still loaded the outro levels before the skipped status screens
            "c04ed3bce2dd0f798011ddc8f140aa152390705d094331c1858bc9e678931c34",
            // 3.7, which still loaded a level of each vehicle chapter
            "84d635a11cf859fd5cabe0b57f2a59b1df4b3278bf01ebaaf3984776e03f073a",
            // 3.8, which still loaded Kamino_F twice
            "f38ab97d11374c675c99a985aebeddf86282c7b8faa9746df05412ce6bc1bc3d",
        ];
        self.upgrade_nocuts_matching(&OLD_SHA256);
    }

    fn upgrade_nocuts_matching(&mut self, old_sha256: &[&str]) {
        const OLD_NAMES: [&str; 10] = [
            "Nocuts Noships 2.2",
            "Nocuts Noships 3.0",
            "Nocuts Noships 3.1",
            "Nocuts Noships 3.2",
            "Nocuts Noships 3.3",
            "Nocuts Noships 3.4",
            "Nocuts Noships 3.5",
            "Nocuts Noships 3.6",
            "Nocuts Noships 3.7",
            "Nocuts Noships 3.8",
        ];
        const CREATOR: &str = "coolestto";
        let bundled = Self::bundled();
        let Some(replacement) = bundled
            .list
            .iter()
            .find(|code| code.name.starts_with("Nocuts Noships") && code.creator == CREATOR)
        else {
            return;
        };
        if self.list.iter().any(|code| code.name == replacement.name) {
            return;
        }
        for saved in &mut self.list {
            if OLD_NAMES.contains(&saved.name.as_str())
                && saved.creator == CREATOR
                && saved.words().is_ok_and(|words| {
                    let hash = format!("{:x}", Sha256::digest(words.join("\n")));
                    old_sha256.contains(&hash.as_str())
                })
            {
                saved.name.clone_from(&replacement.name);
                saved.lines.clone_from(&replacement.lines);
            }
        }
    }

    /// The codes Podrace ships with (assets/codes.ini), none turned on.
    pub fn bundled() -> Self {
        let mut list = parse(BUNDLED);
        for code in &mut list {
            code.enabled = false;
        }
        Self {
            list,
            offered: ADDED_LATER.iter().map(|n| n.to_string()).collect(),
        }
    }

    pub fn save(&self, dirs: &Dirs) {
        let _ = std::fs::create_dir_all(&dirs.config);
        if let Ok(text) = serde_json::to_string_pretty(self) {
            let _ = write_whole(&dirs.config.join("codes.json"), text.as_bytes());
        }
    }

    /// The enabled codes that can run. An enabled code with a problem is left out (and shown as
    /// such), so what both players compare is exactly what the games run.
    pub fn active(&self) -> Vec<(&Code, Vec<String>)> {
        self.list
            .iter()
            .filter(|c| c.enabled && c.problem(&self.list).is_none())
            .filter_map(|c| c.words().ok().map(|w| (c, w)))
            .collect()
    }

    /// "count:hash" of the active codes' words in order, or None when no code is on. Names and
    /// notes don't change what the game runs, so they aren't in it.
    pub fn hash(&self) -> Option<String> {
        let active = self.active();
        if active.is_empty() {
            return None;
        }
        // FNV-1a, 64-bit: stable across releases and platforms.
        let mut h: u64 = 0xcbf2_9ce4_8422_2325;
        for (_, words) in &active {
            for byte in words.join("\n").bytes().chain(*b"\n$") {
                h ^= u64::from(byte);
                h = h.wrapping_mul(0x0100_0000_01b3);
            }
        }
        Some(format!("{}:{h:016x}", active.len()))
    }

    /// Formats the active codes in Dolphin's INI format (`[Gecko]` + `[Gecko_Enabled]`); None when
    /// no code is on.
    pub fn active_ini(&self) -> Option<String> {
        let active = self.active();
        if active.is_empty() {
            return None;
        }
        let mut gecko = String::from("[Gecko]\n");
        let mut enabled = String::from("[Gecko_Enabled]\n");
        for (code, words) in &active {
            let name = code.name.trim();
            gecko.push('$');
            gecko.push_str(name);
            if !code.creator.trim().is_empty() {
                gecko.push_str(&format!(
                    " [{}]",
                    code.creator.trim().replace(['[', ']'], "")
                ));
            }
            gecko.push('\n');
            for word in words {
                gecko.push_str(word);
                gecko.push('\n');
            }
            enabled.push('$');
            enabled.push_str(name);
            enabled.push('\n');
        }
        Some(format!("{gecko}{enabled}"))
    }

    /// Names of the active codes, in order.
    pub fn active_names(&self) -> Vec<String> {
        self.active()
            .into_iter()
            .map(|(code, _)| code.name.trim().to_string())
            .collect()
    }

    /// Writes the active codes for the emulator; None when no code is on.
    pub fn write_run_file(&self, user: &Path) -> Result<Option<PathBuf>, String> {
        let Some(ini) = self.active_ini() else {
            return Ok(None);
        };
        let dir = user.join("Podrace");
        std::fs::create_dir_all(&dir).map_err(|e| e.to_string())?;
        let path = dir.join(format!("{LSW1}-run-codes.ini"));
        std::fs::write(&path, ini).map_err(|e| e.to_string())?;
        Ok(Some(path))
    }

    /// Parses and sanitizes a remote host's Gecko INI (keeping only valid `[Gecko]` /
    /// `[Gecko_Enabled]` codes) and writes it for the emulator without touching local `codes.json`.
    pub fn write_sanitized_ini(ini: &str, user: &Path) -> Result<Option<PathBuf>, String> {
        let parsed = Self {
            list: parse(ini),
            ..Self::default()
        };
        parsed.write_run_file(user)
    }

    /// Adds codes, renaming any whose name is taken. Returns how many were added.
    pub fn add(&mut self, codes: Vec<Code>) -> usize {
        let n = codes.len();
        for mut code in codes {
            let base = code.name.trim().to_string();
            let mut k = 2;
            while self.list.iter().any(|c| c.name.trim() == code.name.trim()) {
                code.name = format!("{base} ({k})");
                k += 1;
            }
            self.list.push(code);
        }
        n
    }
}

/// Codes in Dolphin's format: a GameSettings INI ([Gecko] and [Gecko_Enabled]) or pasted text
/// ("$Name [creator]", "*notes", code lines). Pasted codes, with no [Gecko_Enabled] to say,
/// come in turned on.
pub fn parse(text: &str) -> Vec<Code> {
    let has_sections = text.lines().any(|l| l.trim_start().starts_with('['));
    let mut section = if has_sections { "" } else { "gecko" }.to_string();
    let mut codes: Vec<Code> = Vec::new();
    let mut enabled_names: Vec<String> = Vec::new();
    for raw in text.lines() {
        let line = raw.trim();
        if line.is_empty() || line.starts_with('#') {
            continue;
        }
        if line.starts_with('[') && line.ends_with(']') {
            section = line[1..line.len() - 1].to_ascii_lowercase();
            continue;
        }
        match section.as_str() {
            "gecko" => {
                if let Some(head) = line.strip_prefix('$') {
                    let (name, creator) = match head.split_once('[') {
                        Some((n, rest)) => (n, rest.split(']').next().unwrap_or("")),
                        None => (head, ""),
                    };
                    codes.push(Code {
                        name: name.trim().to_string(),
                        creator: creator.trim().to_string(),
                        enabled: !has_sections,
                        ..Code::default()
                    });
                } else if let Some(note) = line.strip_prefix('*') {
                    if let Some(code) = codes.last_mut() {
                        if !code.notes.is_empty() {
                            code.notes.push('\n');
                        }
                        code.notes.push_str(note.trim());
                    }
                } else if let Some(code) = codes.last_mut() {
                    code.lines.push_str(line);
                    code.lines.push('\n');
                }
            }
            "gecko_enabled" => {
                if let Some(name) = line.strip_prefix('$') {
                    enabled_names.push(name.trim().to_string());
                }
            }
            _ => {}
        }
    }
    for code in &mut codes {
        if enabled_names.contains(&code.name) {
            code.enabled = true;
        }
        code.lines = code.lines.trim_end().to_string();
    }
    codes.retain(|c| !c.name.is_empty());
    codes
}

/// Dolphin's own codes for the game, where a Dolphin install keeps them.
pub fn dolphin_game_inis() -> Vec<PathBuf> {
    let mut dirs = Vec::new();
    if let Some(base) = directories::BaseDirs::new() {
        if cfg!(windows) {
            dirs.push(base.config_dir().join("Dolphin Emulator"));
            if let Some(user) = directories::UserDirs::new() {
                if let Some(docs) = user.document_dir() {
                    dirs.push(docs.join("Dolphin Emulator"));
                }
            }
        } else if cfg!(target_os = "macos") {
            dirs.push(base.config_dir().join("Dolphin"));
        } else {
            dirs.push(base.data_dir().join("dolphin-emu"));
            dirs.push(
                base.home_dir()
                    .join(".var/app/org.DolphinEmu.dolphin-emu/data/dolphin-emu"),
            );
            dirs.push(base.home_dir().join(".dolphin-emu"));
        }
    }
    dirs.into_iter()
        .map(|d| d.join("GameSettings").join(format!("{LSW1}.ini")))
        .filter(|p| p.is_file())
        .collect()
}

#[cfg(test)]
mod tests {
    use super::*;

    const INI: &str = "[Gecko]\n$Infinite studs [someone]\n*Keeps your studs at max.\n\
                       04001234 05F5E0FF\n$Off code\n04005678 00000001\n\
                       [Gecko_Enabled]\n$Infinite studs\n";

    #[test]
    fn parses_dolphin_ini() {
        let codes = parse(INI);
        assert_eq!(codes.len(), 2);
        assert_eq!(codes[0].name, "Infinite studs");
        assert_eq!(codes[0].creator, "someone");
        assert_eq!(codes[0].notes, "Keeps your studs at max.");
        assert_eq!(codes[0].lines, "04001234 05F5E0FF");
        assert!(codes[0].enabled);
        assert!(!codes[1].enabled);
    }

    #[test]
    fn bundled_codes_are_valid_and_off() {
        let codes = Codes::bundled();
        let names: Vec<&str> = codes.list.iter().map(|c| c.name.as_str()).collect();
        assert_eq!(
            names,
            [
                "Baby Menu",
                "Cutscene Pausing",
                "No Title Movie",
                "Nocuts Noships 3.9",
                "Only Barrel",
                "Room Timer",
                "Room Retry",
                "Input Display",
            ]
        );
        for code in &codes.list {
            assert!(!code.enabled);
            assert_eq!(code.problem(&codes.list), None);
        }
        assert_eq!(codes.hash(), None);
    }

    #[test]
    fn bundled_codes_fit_together() {
        // Reserve the full codehandler.bin and both eight-byte list markers.
        let codes = Codes::bundled();
        let total_bytes: usize = codes
            .list
            .iter()
            .map(|c| c.words().unwrap().len() * 8)
            .sum();
        assert!(
            total_bytes + 16 <= 0x3000 - 0x1800 - 2880,
            "bundled codes grew to {total_bytes} bytes"
        );
    }

    fn saved_nocuts(lines: &str) -> Codes {
        Codes {
            list: vec![Code {
                name: "Nocuts Noships 2.2".into(),
                creator: "coolestto".into(),
                notes: "keep me".into(),
                lines: lines.into(),
                enabled: true,
            }],
            ..Codes::default()
        }
    }

    #[test]
    fn saved_lists_get_new_bundled_codes_once() {
        let mut codes = saved_nocuts("0440911B 00000000");
        codes.add_new_bundled();
        let bundled = Codes::bundled();
        let expected: Vec<_> = bundled
            .list
            .iter()
            .filter(|c| ADDED_LATER.contains(&c.name.as_str()))
            .cloned()
            .collect();
        assert_eq!(expected.len(), ADDED_LATER.len());
        assert_eq!(codes.list[1..], expected);
        // Anything the player deletes stays deleted.
        codes.list.truncate(1);
        codes.add_new_bundled();
        assert_eq!(codes.list.len(), 1);
        let mut fresh = Codes::bundled();
        fresh.add_new_bundled();
        assert_eq!(fresh.list, bundled.list);
    }

    #[test]
    fn upgrade_nocuts_replaces_matching_and_preserves_state() {
        let old_hash = format!(
            "{:x}",
            Sha256::digest("0040911B 00000000\n044093B0 0000007B")
        );
        let mut codes = saved_nocuts("0040911b 00000000\n044093b0 0000007b");
        codes.upgrade_nocuts_matching(&[old_hash.as_str()]);
        let bundled = Codes::bundled();
        let expected = bundled
            .list
            .iter()
            .find(|c| c.name == "Nocuts Noships 3.9")
            .unwrap();
        assert_eq!(codes.list[0].name, "Nocuts Noships 3.9");
        assert_eq!(codes.list[0].lines, expected.lines);
        assert!(codes.list[0].enabled);
        assert_eq!(codes.list[0].notes, "keep me");
    }

    #[test]
    fn upgrade_nocuts_takes_the_compact_2_2() {
        // The compact C0 of 2.2 that Podrace shipped before 3.0.
        let mut codes = saved_nocuts(include_str!("testdata/nocuts-2.2-compact.txt"));
        codes.upgrade_nocuts();
        assert_eq!(codes.list[0].name, "Nocuts Noships 3.9");
        assert!(codes.list[0].lines.contains("C211DE34"));
        assert_eq!(codes.list[0].notes, "keep me");
    }

    #[test]
    fn upgrade_nocuts_takes_3_0() {
        let mut codes = saved_nocuts(include_str!("testdata/nocuts-3.0.txt"));
        codes.list[0].name = "Nocuts Noships 3.0".into();
        codes.upgrade_nocuts();
        let bundled = Codes::bundled();
        let expected = bundled
            .list
            .iter()
            .find(|c| c.name == "Nocuts Noships 3.9")
            .unwrap();
        assert_eq!(codes.list[0].name, "Nocuts Noships 3.9");
        assert_eq!(codes.list[0].lines, expected.lines);
        assert!(codes.list[0].enabled);
        assert_eq!(codes.list[0].notes, "keep me");
    }

    #[test]
    fn upgrade_nocuts_waits_if_3_9_is_already_saved() {
        let mut codes = saved_nocuts(include_str!("testdata/nocuts-2.2-compact.txt"));
        codes.list.push(Code {
            name: "Nocuts Noships 3.9".into(),
            ..Code::default()
        });
        codes.upgrade_nocuts();
        assert_eq!(codes.list[0].name, "Nocuts Noships 2.2");
    }

    #[test]
    fn upgrade_nocuts_takes_3_8() {
        let mut codes = saved_nocuts(include_str!("testdata/nocuts-3.8.txt"));
        codes.list[0].name = "Nocuts Noships 3.8".into();
        codes.upgrade_nocuts();
        let bundled = Codes::bundled();
        let expected = bundled
            .list
            .iter()
            .find(|c| c.name == "Nocuts Noships 3.9")
            .unwrap();
        assert_eq!(codes.list[0].name, "Nocuts Noships 3.9");
        assert_eq!(codes.list[0].lines, expected.lines);
        assert!(codes.list[0].enabled);
        assert_eq!(codes.list[0].notes, "keep me");
    }

    #[test]
    fn upgrade_nocuts_takes_3_7() {
        let mut codes = saved_nocuts(include_str!("testdata/nocuts-3.7.txt"));
        codes.list[0].name = "Nocuts Noships 3.7".into();
        codes.upgrade_nocuts();
        let bundled = Codes::bundled();
        let expected = bundled
            .list
            .iter()
            .find(|c| c.name == "Nocuts Noships 3.9")
            .unwrap();
        assert_eq!(codes.list[0].name, "Nocuts Noships 3.9");
        assert_eq!(codes.list[0].lines, expected.lines);
        assert!(codes.list[0].enabled);
        assert_eq!(codes.list[0].notes, "keep me");
    }

    #[test]
    fn upgrade_nocuts_takes_3_6() {
        let mut codes = saved_nocuts(include_str!("testdata/nocuts-3.6.txt"));
        codes.list[0].name = "Nocuts Noships 3.6".into();
        codes.upgrade_nocuts();
        let bundled = Codes::bundled();
        let expected = bundled
            .list
            .iter()
            .find(|c| c.name == "Nocuts Noships 3.9")
            .unwrap();
        assert_eq!(codes.list[0].name, "Nocuts Noships 3.9");
        assert_eq!(codes.list[0].lines, expected.lines);
        assert!(codes.list[0].enabled);
        assert_eq!(codes.list[0].notes, "keep me");
    }

    #[test]
    fn upgrade_nocuts_takes_3_5() {
        let mut codes = saved_nocuts(include_str!("testdata/nocuts-3.5.txt"));
        codes.list[0].name = "Nocuts Noships 3.5".into();
        codes.upgrade_nocuts();
        let bundled = Codes::bundled();
        let expected = bundled
            .list
            .iter()
            .find(|c| c.name == "Nocuts Noships 3.9")
            .unwrap();
        assert_eq!(codes.list[0].name, "Nocuts Noships 3.9");
        assert_eq!(codes.list[0].lines, expected.lines);
        assert!(codes.list[0].enabled);
        assert_eq!(codes.list[0].notes, "keep me");
    }

    #[test]
    fn upgrade_nocuts_takes_3_4() {
        let mut codes = saved_nocuts(include_str!("testdata/nocuts-3.4.txt"));
        codes.list[0].name = "Nocuts Noships 3.4".into();
        codes.upgrade_nocuts();
        let bundled = Codes::bundled();
        let expected = bundled
            .list
            .iter()
            .find(|c| c.name == "Nocuts Noships 3.9")
            .unwrap();
        assert_eq!(codes.list[0].name, "Nocuts Noships 3.9");
        assert_eq!(codes.list[0].lines, expected.lines);
        assert!(codes.list[0].enabled);
        assert_eq!(codes.list[0].notes, "keep me");
    }

    #[test]
    fn upgrade_nocuts_takes_3_3() {
        let mut codes = saved_nocuts(include_str!("testdata/nocuts-3.3.txt"));
        codes.list[0].name = "Nocuts Noships 3.3".into();
        codes.upgrade_nocuts();
        let bundled = Codes::bundled();
        let expected = bundled
            .list
            .iter()
            .find(|c| c.name == "Nocuts Noships 3.9")
            .unwrap();
        assert_eq!(codes.list[0].name, "Nocuts Noships 3.9");
        assert_eq!(codes.list[0].lines, expected.lines);
        assert!(codes.list[0].enabled);
        assert_eq!(codes.list[0].notes, "keep me");
    }

    #[test]
    fn upgrade_nocuts_takes_3_2() {
        let mut codes = saved_nocuts(include_str!("testdata/nocuts-3.2.txt"));
        codes.list[0].name = "Nocuts Noships 3.2".into();
        codes.upgrade_nocuts();
        let bundled = Codes::bundled();
        let expected = bundled
            .list
            .iter()
            .find(|c| c.name == "Nocuts Noships 3.9")
            .unwrap();
        assert_eq!(codes.list[0].name, "Nocuts Noships 3.9");
        assert_eq!(codes.list[0].lines, expected.lines);
        assert!(codes.list[0].enabled);
        assert_eq!(codes.list[0].notes, "keep me");
    }

    #[test]
    fn upgrade_nocuts_takes_3_1() {
        let mut codes = saved_nocuts(include_str!("testdata/nocuts-3.1.txt"));
        codes.list[0].name = "Nocuts Noships 3.1".into();
        codes.upgrade_nocuts();
        let bundled = Codes::bundled();
        let expected = bundled
            .list
            .iter()
            .find(|c| c.name == "Nocuts Noships 3.9")
            .unwrap();
        assert_eq!(codes.list[0].name, "Nocuts Noships 3.9");
        assert_eq!(codes.list[0].lines, expected.lines);
        assert!(codes.list[0].enabled);
        assert_eq!(codes.list[0].notes, "keep me");
    }

    #[test]
    fn upgrade_nocuts_leaves_modified_copy_alone() {
        let mut codes = saved_nocuts("0440911B 00000000");
        codes.upgrade_nocuts();
        assert_eq!(codes.list[0].name, "Nocuts Noships 2.2");
        assert_eq!(codes.list[0].lines, "0440911B 00000000");
        assert!(codes.list[0].enabled);
        assert_eq!(codes.list[0].notes, "keep me");
    }

    #[test]
    fn pasted_codes_are_on() {
        let codes = parse("$A\n04001234 00000001\n04001238 00000002\n");
        assert_eq!(codes.len(), 1);
        assert!(codes[0].enabled);
        assert_eq!(codes[0].words().unwrap().len(), 2);
    }

    #[test]
    fn hash_follows_enabled_words_only() {
        let mut a = Codes {
            list: parse(INI),
            ..Codes::default()
        };
        let b = Codes {
            list: parse(INI),
            ..Codes::default()
        };
        assert_eq!(a.hash(), b.hash());
        assert!(a.hash().unwrap().starts_with("1:"));
        a.list[0].name = "Renamed".into();
        a.list[0].lines = "04001234 05f5e0ff".into();
        assert_eq!(a.hash(), b.hash());
        a.list[1].enabled = true;
        assert_ne!(a.hash(), b.hash());
        a.list[0].enabled = false;
        a.list[1].enabled = false;
        assert_eq!(a.hash(), None);
    }

    #[test]
    fn rejects_bad_lines() {
        let code = Code {
            name: "x".into(),
            lines: "0400123 1".into(),
            enabled: true,
            ..Code::default()
        };
        assert!(code.words().is_err());
        let codes = Codes {
            list: vec![code],
            ..Codes::default()
        };
        assert_eq!(codes.hash(), None);
    }

    #[test]
    fn run_file_round_trips() {
        let dir = std::env::temp_dir().join(format!("podrace-codes-{}", std::process::id()));
        let codes = Codes {
            list: parse(INI),
            ..Codes::default()
        };
        let path = codes.write_run_file(&dir).unwrap().unwrap();
        let back = parse(&std::fs::read_to_string(&path).unwrap());
        assert_eq!(back.len(), 1);
        assert_eq!(back[0].name, "Infinite studs");
        assert!(back[0].enabled);
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn write_sanitized_ini_strips_non_gecko_sections() {
        let dir = tempfile::tempdir().unwrap();
        let hostile = "[Core]\nCPUThread = True\n[Gecko]\n$Safe [host]\n04001234 00000001\n\
                       [Gecko_Enabled]\n$Safe\n";
        let path = Codes::write_sanitized_ini(hostile, dir.path())
            .unwrap()
            .unwrap();
        let written = std::fs::read_to_string(path).unwrap();
        assert!(!written.contains("[Core]"));
        assert!(!written.contains("CPUThread"));
        assert!(written.contains("$Safe [host]\n04001234 00000001\n"));
        assert!(written.contains("[Gecko_Enabled]\n$Safe\n"));
    }
}
