//! The game's own art: textures from LEGO Star Wars: The Video Game (the HUD's portraits, player
//! rings and studs, and its font for the Podrace title) and its key art. © LEGO and Lucasfilm; see
//! the Launcher README.

use eframe::egui::{self, ColorImage, TextureHandle, TextureOptions};

/// The characters a player can stand as: id (sent to the partner), name, portrait.
pub const CHARACTERS: &[(&str, &str, &[u8])] = &[
    (
        "obiwan",
        "Obi-Wan Kenobi",
        include_bytes!("../assets/faces/obiwan.png"),
    ),
    (
        "quigon",
        "Qui-Gon Jinn",
        include_bytes!("../assets/faces/quigon.png"),
    ),
    (
        "anakin",
        "Anakin Skywalker",
        include_bytes!("../assets/faces/anakin.png"),
    ),
    (
        "amidala",
        "Queen Amidala",
        include_bytes!("../assets/faces/amidala.png"),
    ),
    (
        "panaka",
        "Captain Panaka",
        include_bytes!("../assets/faces/panaka.png"),
    ),
    (
        "jarjar",
        "Jar Jar Binks",
        include_bytes!("../assets/faces/jarjar.png"),
    ),
    ("r2d2", "R2-D2", include_bytes!("../assets/faces/r2d2.png")),
    ("c3po", "C-3PO", include_bytes!("../assets/faces/c3po.png")),
    ("yoda", "Yoda", include_bytes!("../assets/faces/yoda.png")),
    (
        "mace",
        "Mace Windu",
        include_bytes!("../assets/faces/mace.png"),
    ),
    (
        "kitfisto",
        "Kit Fisto",
        include_bytes!("../assets/faces/kitfisto.png"),
    ),
    (
        "kiadimundi",
        "Ki-Adi-Mundi",
        include_bytes!("../assets/faces/kiadimundi.png"),
    ),
    (
        "shaakti",
        "Shaak Ti",
        include_bytes!("../assets/faces/shaakti.png"),
    ),
    (
        "clone",
        "Clone",
        include_bytes!("../assets/faces/clone.png"),
    ),
    (
        "battledroid",
        "Battle Droid",
        include_bytes!("../assets/faces/battledroid.png"),
    ),
    (
        "superbattledroid",
        "Super Battle Droid",
        include_bytes!("../assets/faces/superbattledroid.png"),
    ),
    (
        "droideka",
        "Droideka",
        include_bytes!("../assets/faces/droideka.png"),
    ),
    (
        "maul",
        "Darth Maul",
        include_bytes!("../assets/faces/maul.png"),
    ),
    (
        "dooku",
        "Count Dooku",
        include_bytes!("../assets/faces/dooku.png"),
    ),
    (
        "grievous",
        "General Grievous",
        include_bytes!("../assets/faces/grievous.png"),
    ),
    (
        "jango",
        "Jango Fett",
        include_bytes!("../assets/faces/jango.png"),
    ),
    (
        "sidious",
        "Darth Sidious",
        include_bytes!("../assets/faces/sidious.png"),
    ),
    (
        "vader",
        "Darth Vader",
        include_bytes!("../assets/faces/vader.png"),
    ),
    (
        "stormtrooper",
        "Stormtrooper",
        include_bytes!("../assets/faces/stormtrooper.png"),
    ),
    (
        "chewbacca",
        "Chewbacca",
        include_bytes!("../assets/faces/chewbacca.png"),
    ),
    (
        "leia",
        "Princess Leia",
        include_bytes!("../assets/faces/leia.png"),
    ),
];

/// The character's index in CHARACTERS: `id` when it's one, else one picked from `name` (the
/// same on both machines, so a partner's portrait matches theirs even without an id).
pub fn character_index(id: &str, name: &str) -> usize {
    CHARACTERS
        .iter()
        .position(|(c, _, _)| *c == id)
        .unwrap_or_else(|| {
            let hash = name
                .trim()
                .bytes()
                .fold(7u32, |h, b| h.wrapping_mul(31).wrapping_add(u32::from(b)));
            hash as usize % CHARACTERS.len()
        })
}

pub fn character_or(id: &str, name: &str) -> &'static str {
    CHARACTERS[character_index(id, name)].0
}

pub struct Art {
    pub keyart: TextureHandle,
    /// "Podrace" in the game's menu font (lego_font_06), its white fill tinted gold.
    pub title: TextureHandle,
    /// The HUD's player rings: P1 blue, P2 green.
    pub rings: [TextureHandle; 2],
    /// The HUD's "?" for an empty seat.
    pub unknown: TextureHandle,
    pub stud_gold: TextureHandle,
    pub stud_silver: TextureHandle,
    pub faces: Vec<TextureHandle>,
}

impl Art {
    pub fn load(ctx: &egui::Context) -> Self {
        let tex = |name: &str, bytes: &[u8]| {
            let image = image::load_from_memory(bytes)
                .expect("bundled art decodes")
                .to_rgba8();
            let size = [image.width() as usize, image.height() as usize];
            ctx.load_texture(
                name,
                ColorImage::from_rgba_unmultiplied(size, image.as_raw()),
                TextureOptions::LINEAR,
            )
        };
        Self {
            keyart: tex("keyart", include_bytes!("../assets/keyart.jpg")),
            title: tex("title", include_bytes!("../assets/title.png")),
            rings: [
                tex("ring-p1", include_bytes!("../assets/ring-p1.png")),
                tex("ring-p2", include_bytes!("../assets/ring-p2.png")),
            ],
            unknown: tex("unknown", include_bytes!("../assets/unknown.png")),
            stud_gold: tex("stud-gold", include_bytes!("../assets/stud-gold.png")),
            stud_silver: tex("stud-silver", include_bytes!("../assets/stud-silver.png")),
            faces: CHARACTERS
                .iter()
                .map(|(id, _, bytes)| tex(id, bytes))
                .collect(),
        }
    }
}

/// Barlow for text and Barlow Condensed for headings (SIL OFL, assets/fonts/OFL.txt), with
/// egui's own fonts behind them for the symbols Barlow lacks.
pub fn fonts(ctx: &egui::Context) {
    let mut fonts = egui::FontDefinitions::default();
    for (name, bytes) in [
        (
            "barlow",
            &include_bytes!("../assets/fonts/Barlow-Medium.ttf")[..],
        ),
        (
            "barlow-condensed",
            &include_bytes!("../assets/fonts/BarlowCondensed-Bold.ttf")[..],
        ),
    ] {
        fonts
            .font_data
            .insert(name.into(), egui::FontData::from_static(bytes).into());
    }
    fonts
        .families
        .get_mut(&egui::FontFamily::Proportional)
        .unwrap()
        .insert(0, "barlow".into());
    let mut display = vec!["barlow-condensed".to_string()];
    display.extend(
        fonts.families[&egui::FontFamily::Proportional]
            .iter()
            .skip(1)
            .cloned(),
    );
    fonts
        .families
        .insert(egui::FontFamily::Name(DISPLAY.into()), display);
    ctx.set_fonts(fonts);
}

/// The heading font's family name.
pub const DISPLAY: &str = "display";

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn characters_resolve() {
        assert_eq!(character_or("vader", "x"), "vader");
        // Unknown ids fall back to the name's pick, the same each time.
        assert_eq!(character_or("nobody", "Ellie"), character_or("", "Ellie"));
        let ids: std::collections::HashSet<_> = CHARACTERS.iter().map(|c| c.0).collect();
        assert_eq!(ids.len(), CHARACTERS.len());
    }
}
