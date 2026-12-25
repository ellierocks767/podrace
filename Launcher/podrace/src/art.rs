//! Podrace Menu for display lettering and Barlow for the rest of the launcher.

use std::sync::Arc;

use eframe::egui::{self, Color32, FontFamily, FontId, Galley, Painter, Pos2, Vec2};

const MENU: &str = "podrace-menu";

pub fn menu_layout(painter: &Painter, text: &str, height: f32, spacing: f32) -> Arc<Galley> {
    let mut job = egui::text::LayoutJob::simple_singleline(
        text.into(),
        FontId::new(height, FontFamily::Name(MENU.into())),
        Color32::WHITE,
    );
    job.sections[0].format.extra_letter_spacing = spacing;
    painter.layout_job(job)
}

pub fn paint_menu(painter: &Painter, pos: Pos2, galley: Arc<Galley>, color: Color32) {
    let radius = galley.job.sections[0].format.font_id.size * 0.034;
    // Soft drop shadow keeps display lettering legible over bright horizon art.
    painter.galley_with_override_text_color(
        pos + Vec2::new(0.0, radius * 1.6),
        galley.clone(),
        Color32::from_black_alpha(120),
    );
    for step in 0..8 {
        let angle = step as f32 * std::f32::consts::FRAC_PI_4;
        let offset = radius * Vec2::angled(angle);
        painter.galley_with_override_text_color(pos + offset, galley.clone(), Color32::BLACK);
    }
    painter.galley_with_override_text_color(pos, galley, color);
}

/// Barlow for text and Barlow Condensed for headings (SIL OFL, assets/fonts/OFL.txt), with
/// egui's own fonts behind them for the symbols Barlow lacks.
pub fn fonts(ctx: &egui::Context) {
    let mut fonts = egui::FontDefinitions::default();
    for (name, bytes) in [
        (
            MENU,
            &include_bytes!("../../../Data/Sys/Orca/Fonts/PodraceMenu-Regular.ttf")[..],
        ),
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
    let mut menu = vec![MENU.into()];
    menu.extend(
        fonts.families[&egui::FontFamily::Proportional]
            .iter()
            .cloned(),
    );
    fonts.families.insert(FontFamily::Name(MENU.into()), menu);
    ctx.set_fonts(fonts);
}

/// The heading font's family name.
pub const DISPLAY: &str = "display";
