//! Colours, fonts and the egui style.

use super::*;

/// The gold accent of the launcher.
pub const ACCENT: Color32 = Color32::from_rgb(0xff, 0xc2, 0x2e);
pub const GOOD: Color32 = Color32::from_rgb(0x5c, 0xd1, 0x72);
pub const BAD: Color32 = Color32::from_rgb(0xff, 0x6b, 0x5e);
/// Warm solar-orange flare paired with `ACCENT` in backdrops and horizons.
pub(super) const FLARE: Color32 = Color32::from_rgb(0xff, 0x7a, 0x1a);
pub(super) const FLARE_DEEP: Color32 = Color32::from_rgb(0xb8, 0x3c, 0x0c);
pub(super) const ACCENT_LIGHT: Color32 = Color32::from_rgb(0xff, 0xe0, 0x82);
/// Deep space canvas.
pub(super) const BG: Color32 = Color32::from_rgb(0x0a, 0x0b, 0x10);
pub(super) const SIDEBAR: Color32 = Color32::from_rgb(0x07, 0x08, 0x0c);
/// Quiet elevated cards over the space canvas.
pub(super) const SURFACE: Color32 = Color32::from_rgb(0x13, 0x15, 0x1d);
/// Buttons and interactive surfaces on a card.
pub(super) const RAISED: Color32 = Color32::from_rgb(0x1d, 0x21, 0x2d);
pub(super) const HOVER: Color32 = Color32::from_rgb(0x27, 0x2c, 0x3c);
/// Recessed wells: text inputs, segmented tracks, slider rails.
pub(super) const WELL: Color32 = Color32::from_rgb(0x09, 0x0a, 0x0f);
/// Card outlines and quiet hairlines.
pub(super) const EDGE: Color32 = Color32::from_rgb(0x24, 0x28, 0x36);
/// Control borders at rest (high enough contrast for unchecked checkboxes and inputs).
pub(super) const EDGE_CTRL: Color32 = Color32::from_rgb(0x4a, 0x51, 0x69);
pub(super) const EDGE_HOVER: Color32 = Color32::from_rgb(0x70, 0x79, 0x99);
pub(super) const TEXT: Color32 = Color32::from_rgb(0xf4, 0xf1, 0xea);
pub(super) const SUBTEXT: Color32 = Color32::from_rgb(0xc6, 0xc9, 0xd4);
pub(super) const WEAK: Color32 = Color32::from_rgb(0x9a, 0x9e, 0xab);
pub(super) const FAINT: Color32 = Color32::from_rgb(0x63, 0x67, 0x76);
/// Text on a gold fill.
pub(super) const INK: Color32 = Color32::from_rgb(0x19, 0x11, 0x00);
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
    v.window_stroke = Stroke::new(1.0, EDGE_CTRL);
    v.extreme_bg_color = WELL;
    v.text_edit_bg_color = Some(WELL);
    v.faint_bg_color = SURFACE;
    v.weak_text_color = Some(WEAK);
    v.hyperlink_color = ACCENT;
    v.warn_fg_color = ACCENT;
    v.error_fg_color = BAD;
    v.selection.bg_fill = ACCENT.gamma_multiply(0.28);
    v.selection.stroke = Stroke::new(1.5, ACCENT);
    v.text_cursor.stroke = Stroke::new(2.0, ACCENT);
    v.slider_trailing_fill = true;
    v.handle_shape = egui::style::HandleShape::Circle;
    v.interact_cursor = Some(egui::CursorIcon::PointingHand);
    v.window_corner_radius = CornerRadius::same(8);
    v.menu_corner_radius = CornerRadius::same(8);
    v.window_shadow = egui::epaint::Shadow::NONE;
    v.popup_shadow = egui::epaint::Shadow {
        offset: [0, 8],
        blur: 22,
        spread: 0,
        color: Color32::from_black_alpha(150),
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
    w.noninteractive.bg_fill = SURFACE;
    w.noninteractive.weak_bg_fill = SURFACE;
    w.noninteractive.bg_stroke = Stroke::new(1.0, EDGE);
    w.noninteractive.fg_stroke = Stroke::new(1.0, TEXT);

    // `bg_fill` paints checkboxes and slider rails; `weak_bg_fill` paints buttons and combos.
    // Keep `bg_stroke` clearly visible against `SURFACE` so unchecked checkboxes stand out.
    w.inactive.bg_fill = Color32::from_rgb(0x1f, 0x24, 0x33);
    w.inactive.weak_bg_fill = RAISED;
    w.inactive.fg_stroke = Stroke::new(1.6, TEXT);
    w.inactive.bg_stroke = Stroke::new(1.0, EDGE_CTRL);

    w.hovered.bg_fill = HOVER;
    w.hovered.weak_bg_fill = HOVER;
    w.hovered.fg_stroke = Stroke::new(1.8, TEXT);
    w.hovered.bg_stroke = Stroke::new(1.0, EDGE_HOVER);

    // Active also renders keyboard focus on built-in widgets, so keep the gold border crisp.
    w.active.bg_fill = Color32::from_rgb(0x2d, 0x33, 0x46);
    w.active.weak_bg_fill = Color32::from_rgb(0x2d, 0x33, 0x46);
    w.active.fg_stroke = Stroke::new(2.0, TEXT);
    w.active.bg_stroke = Stroke::new(1.5, ACCENT);

    w.open.bg_fill = HOVER;
    w.open.weak_bg_fill = HOVER;
    w.open.fg_stroke = Stroke::new(1.6, TEXT);
    w.open.bg_stroke = Stroke::new(1.0, ACCENT.gamma_multiply(0.75));
    ctx.set_visuals(v);
    ctx.all_styles_mut(|style| {
        style.spacing.item_spacing = egui::vec2(10.0, 10.0);
        style.spacing.button_padding = egui::vec2(14.0, 7.0);
        style.spacing.interact_size.y = 32.0;
        style.spacing.icon_width = 17.0;
        style.spacing.icon_width_inner = 10.0;
        style.spacing.icon_spacing = 8.0;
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
