//! Rules for the optional live in-game room timer (ORCA_ROOM_TIMER / RamWatch.cpp).

/// The RAM addresses watched for the live room timer, in the order the emulator reads them:
/// status (u8), gamestate (i32), level (i32), new game (u32), cutscene (u8) and the last door's
/// name (16 bytes).
pub const WATCH_SPEC: &str = "802E1CB8:1,804093B0:4,804093AC:4,80409118:4,801BB45D:1,801DC964:16";

/// Story chapters as level-table index ranges, each from its intro to its status level.
const CHAPTERS: &[(i32, i32, &str)] = &[
    (0, 6, "Negotiations"),
    (7, 13, "Invasion of Naboo"),
    (14, 22, "Escape from Naboo"),
    (23, 32, "Mos Espa Podrace"),
    (33, 43, "Retake Theed Palace"),
    (44, 50, "Darth Maul"),
    (52, 61, "Discovery on Kamino"),
    (62, 71, "Droid Factory"),
    (72, 75, "Jedi Battle"),
    (76, 78, "Gunship Cavalry"),
    (79, 83, "Count Dooku"),
    (86, 87, "Battle over Coruscant"),
    (88, 97, "Chancellor in Peril"),
    (98, 99, "General Grievous"),
    (100, 104, "Defense of Kashyyyk"),
    (105, 110, "Ruin of the Jedi"),
    (111, 115, "Darth Vader"),
    (119, 122, "Bonus"),
];

pub fn chapter_name(level: i32) -> Option<&'static str> {
    CHAPTERS.iter().find(|&&(first, last, _)| (first..=last).contains(&level))
        .map(|&(_, _, name)| name)
}

#[derive(Clone, Copy)]
enum RoomRule {
    Enter(&'static [u8]),
    Leave(&'static [u8]),
    Load(i32),
}

use RoomRule::{Enter, Leave, Load};

const ROOM_RULES: &[(i32, RoomRule)] = &[
    (0, Enter(b"door_to_hangar")),
    (7, Enter(b"door_into_ruins1")),
    (7, Enter(b"door_into_ruins2")),
    (7, Leave(b"door_into_ruins2")),
    (7, Enter(b"door_swamp")),
    (14, Enter(b"RescueA_RescueB")),
    (14, Enter(b"RescueB_RescueC")),
    (14, Enter(b"RescueC_RescueE")),
    (33, Enter(b"retakeA_retakeB")),
    (33, Enter(b"retakeB_retakeD")),
    (33, Enter(b"retakeD_retakeE")),
    (33, Enter(b"retakeE_retakeF")),
    (33, Enter(b"Palace_Hangar")),
    (52, Enter(b"door1in")),
    (52, Enter(b"door10out")),
    (52, Leave(b"door10out")),
    (52, Enter(b"door2corr")),
    (52, Enter(b"door_bossout")),
    (62, Enter(b"door_4")),
    (62, Enter(b"door_3in")),
    (62, Enter(b"door_5in")),
    (62, Enter(b"door_6in")),
    (62, Enter(b"door_8out")),
    (76, Enter(b"GunshipA_mid")),
    (76, Enter(b"GunshipA_B")),
    (79, Enter(b"door_main_in")),
    (88, Enter(b"door_grev")),
    (88, Load(89)),
    (88, Load(90)),
    (88, Load(91)),
    (88, Load(92)),
    (88, Load(93)),
    (100, Enter(b"door_to_beach")),
    (100, Enter(b"door_to_swamp")),
    (100, Enter(b"door_to_forest")),
    (105, Enter(b"door_to_inside")),
    (105, Load(109)),
    (105, Enter(b"door_to_control")),
    (111, Load(113)),
    (111, Load(114)),
    (111, Enter(b"door_fight")),
    (44, Enter(b"door_2")),
    (44, Enter(b"door_3")),
    (44, Load(48)),
    (44, Enter(b"door_8")),
];

/// Serializes the ordered room-split rules passed to the live emulator timer (ORCA_ROOM_TIMER).
pub fn rules() -> String {
    let rooms: Vec<_> = ROOM_RULES
        .iter()
        .map(|(first, rule)| {
            let last = CHAPTERS
                .iter()
                .find(|chapter| chapter.0 == *first)
                .unwrap()
                .1;
            match rule {
                Enter(door) => {
                    serde_json::json!([first, last, "in", std::str::from_utf8(door).unwrap()])
                }
                Leave(door) => {
                    serde_json::json!([first, last, "out", std::str::from_utf8(door).unwrap()])
                }
                Load(level) => serde_json::json!([first, last, "level", level]),
            }
        })
        .collect();
    serde_json::Value::Array(rooms).to_string()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn room_timer_rules_serialize_all_rules() {
        let parsed: serde_json::Value = serde_json::from_str(&rules()).unwrap();
        let array = parsed.as_array().unwrap();
        assert_eq!(array.len(), ROOM_RULES.len());
        assert_eq!(array[0], serde_json::json!([0, 6, "in", "door_to_hangar"]));
        assert_eq!(
            array.iter().find(|entry| entry[2] == "out").unwrap(),
            &serde_json::json!([7, 13, "out", "door_into_ruins2"])
        );
        assert_eq!(
            array.iter().find(|entry| entry[2] == "level").unwrap(),
            &serde_json::json!([88, 97, "level", 89])
        );
    }
}
