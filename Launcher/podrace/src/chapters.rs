//! LEGO Star Wars' story chapters, for naming how far a replay got.

/// Each chapter as a level-table index range, from its intro to its status level.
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

pub fn name(level: i32) -> Option<&'static str> {
    CHAPTERS
        .iter()
        .find(|&&(first, last, _)| (first..=last).contains(&level))
        .map(|&(_, _, name)| name)
}

/// Human-readable label for any game level index, including hubs, title, endings and credits.
pub fn level_label(level: i32) -> Option<&'static str> {
    if let Some(chapter) = name(level) {
        return Some(chapter);
    }
    match level {
        51 => Some("Episode I Ending"),
        84 | 85 => Some("Episode II Ending"),
        116..=118 => Some("Episode III Ending"),
        123 => Some("Dexter's Diner"),
        124 => Some("Title"),
        125 => Some("Credits"),
        _ => None,
    }
}
