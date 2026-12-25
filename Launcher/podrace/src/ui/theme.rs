//! Colours, fonts and the egui style.

use super::*;

/// The gold of the game's studs and menus.
pub const ACCENT: Color32 = Color32::from_rgb(0xff, 0xc2, 0x2e);
pub const GOOD: Color32 = Color32::from_rgb(0x5c, 0xd1, 0x72);
pub const BAD: Color32 = Color32::from_rgb(0xff, 0x6b, 0x5e);
pub(super) const BG: Color32 = Color32::from_rgb(0x12, 0x11, 0x10);
pub(super) const SIDEBAR: Color32 = Color32::from_rgb(0x0b, 0x0a, 0x09);
/// Cards.
pub(super) const SURFACE: Color32 = Color32::from_rgb(0x1a, 0x19, 0x17);
/// Buttons and other things on a card.
pub(super) const RAISED: Color32 = Color32::from_rgb(0x26, 0x24, 0x21);
pub(super) const HOVER: Color32 = Color32::from_rgb(0x30, 0x2d, 0x29);
/// Text fields.
pub(super) const WELL: Color32 = Color32::from_rgb(0x0d, 0x0c, 0x0b);
pub(super) const EDGE: Color32 = Color32::from_rgb(0x2b, 0x29, 0x25);
pub(super) const EDGE_HOVER: Color32 = Color32::from_rgb(0x4a, 0x46, 0x3f);
pub(super) const TEXT: Color32 = Color32::from_rgb(0xf2, 0xee, 0xe6);
pub(super) const WEAK: Color32 = Color32::from_rgb(0x9c, 0x96, 0x8b);
pub(super) const FAINT: Color32 = Color32::from_rgb(0x5e, 0x5a, 0x53);
/// Text on a gold fill.
pub(super) const INK: Color32 = Color32::from_rgb(0x1c, 0x13, 0x00);
/// The game's player colors: P1 blue, P2 green.
pub(super) const SEAT: [Color32; 2] = [
    Color32::from_rgb(0x4b, 0x8d, 0xff),
    Color32::from_rgb(0x45, 0xd1, 0x58),
];

/// The heading font, Barlow Condensed Bold.
pub(super) fn display(size: f32) -> FontId {
    FontId::new(size, FontFamily::Name(art::DISPLAY.into()))
}

pub fn style(ctx: &egui::Context) {
    art::fonts(ctx);
    ctx.set_theme(egui::ThemePreference::Dark);
    let mut v = egui::Visuals::dark();
    v.panel_fill = BG;
    v.window_fill = SURFACE;
    v.window_stroke = Stroke::new(1.0, EDGE);
    v.extreme_bg_color = WELL;
    v.text_edit_bg_color = Some(WELL);
    v.faint_bg_color = SURFACE;
    v.hyperlink_color = ACCENT;
    v.selection.bg_fill = ACCENT.gamma_multiply(0.35);
    v.selection.stroke = Stroke::new(1.0, ACCENT);
    v.window_corner_radius = CornerRadius::same(8);
    v.menu_corner_radius = CornerRadius::same(8);
    v.window_shadow = egui::epaint::Shadow::NONE;
    v.popup_shadow = egui::epaint::Shadow {
        offset: [0, 6],
        blur: 18,
        spread: 0,
        color: Color32::from_black_alpha(120),
    };
    let w = &mut v.widgets;
    for state in [
        &mut w.noninteractive,
        &mut w.inactive,
        &mut w.hovered,
        &mut w.active,
        &mut w.open,
    ] {
        state.corner_radius = CornerRadius::same(6);
        state.expansion = 0.0;
    }
    w.noninteractive.bg_stroke = Stroke::new(1.0, EDGE);
    w.noninteractive.fg_stroke = Stroke::new(1.0, TEXT);
    w.inactive.bg_fill = RAISED;
    w.inactive.weak_bg_fill = RAISED;
    w.inactive.fg_stroke = Stroke::new(1.0, TEXT);
    w.inactive.bg_stroke = Stroke::new(1.0, EDGE);
    w.hovered.bg_fill = HOVER;
    w.hovered.weak_bg_fill = HOVER;
    w.hovered.fg_stroke = Stroke::new(1.0, TEXT);
    w.hovered.bg_stroke = Stroke::new(1.0, EDGE_HOVER);
    w.active.bg_fill = EDGE_HOVER;
    w.active.weak_bg_fill = EDGE_HOVER;
    w.active.fg_stroke = Stroke::new(1.0, TEXT);
    w.active.bg_stroke = Stroke::new(1.0, EDGE_HOVER);
    w.open.weak_bg_fill = RAISED;
    w.open.bg_stroke = Stroke::new(1.0, EDGE_HOVER);
    ctx.set_visuals(v);
    ctx.all_styles_mut(|style| {
        style.spacing.item_spacing = egui::vec2(10.0, 10.0);
        style.spacing.button_padding = egui::vec2(14.0, 7.0);
        style.spacing.interact_size.y = 32.0;
        for (text_style, size) in [
            (egui::TextStyle::Body, 15.0),
            (egui::TextStyle::Button, 15.0),
            (egui::TextStyle::Heading, 24.0),
            (egui::TextStyle::Small, 12.5),
            (egui::TextStyle::Monospace, 14.0),
        ] {
            if let Some(font) = style.text_styles.get_mut(&text_style) {
                font.size = size;
            }
        }
    });
}
