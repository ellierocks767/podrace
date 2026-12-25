//! Colours, fonts and the egui style.

use super::*;

/// The gold accent of the launcher.
pub const ACCENT: Color32 = Color32::from_rgb(0xff, 0xc2, 0x2e);
pub const GOOD: Color32 = Color32::from_rgb(0x5c, 0xd1, 0x72);
pub const BAD: Color32 = Color32::from_rgb(0xff, 0x6b, 0x5e);
/// The page behind everything: plain dark grey, like the emulator and OBS beside it.
pub(super) const BG: Color32 = Color32::from_rgb(0x16, 0x16, 0x17);
pub(super) const SIDEBAR: Color32 = Color32::from_rgb(0x0f, 0x0f, 0x10);
/// Panels on the page.
pub(super) const SURFACE: Color32 = Color32::from_rgb(0x20, 0x20, 0x22);
/// Buttons and interactive surfaces on a card.
pub(super) const RAISED: Color32 = Color32::from_rgb(0x2f, 0x2f, 0x32);
pub(super) const HOVER: Color32 = Color32::from_rgb(0x3b, 0x3b, 0x3f);
/// Recessed wells: text inputs, segmented tracks, slider rails.
pub(super) const WELL: Color32 = Color32::from_rgb(0x11, 0x11, 0x12);
/// Lines between rows.
pub(super) const EDGE: Color32 = Color32::from_rgb(0x33, 0x33, 0x36);
/// Control borders at rest (high enough contrast for unchecked checkboxes and inputs).
pub(super) const EDGE_CTRL: Color32 = Color32::from_rgb(0x5c, 0x5c, 0x61);
pub(super) const EDGE_HOVER: Color32 = Color32::from_rgb(0x85, 0x85, 0x8b);
pub(super) const TEXT: Color32 = Color32::from_rgb(0xf2, 0xf2, 0xf2);
pub(super) const SUBTEXT: Color32 = Color32::from_rgb(0xcb, 0xcb, 0xce);
pub(super) const WEAK: Color32 = Color32::from_rgb(0xa3, 0xa3, 0xa8);
pub(super) const FAINT: Color32 = Color32::from_rgb(0x72, 0x72, 0x77);
/// Text on a gold fill.
pub(super) const INK: Color32 = Color32::from_rgb(0x19, 0x11, 0x00);
/// The game's player colors: P1 blue, P2 green.
pub(super) const SEAT: [Color32; 2] = [
    Color32::from_rgb(0x4b, 0x8d, 0xff),
    Color32::from_rgb(0x45, 0xd1, 0x58),
];

/// How far the corners of buttons, fields and other controls are rounded.
pub(super) const ROUND: u8 = 6;
/// Panels are bigger, so their corners are rounder.
pub(super) const ROUND_PANEL: u8 = 10;
/// The chosen part of a segmented control, inside its track's 3 points of padding.
pub(super) const ROUND_SEGMENT: u8 = 4;

/// Between two panels, side by side or stacked.
pub(super) const PANEL_GAP: f32 = 12.0;
/// Inside every panel.
pub(super) const PANEL_PAD: Margin = Margin { left: 18, right: 18, top: 14, bottom: 14 };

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
    v.window_corner_radius = CornerRadius::same(ROUND_PANEL);
    v.menu_corner_radius = CornerRadius::same(ROUND + 2);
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
        state.corner_radius = CornerRadius::same(ROUND);
        state.expansion = 0.0;
    }
    w.noninteractive.bg_fill = SURFACE;
    w.noninteractive.weak_bg_fill = SURFACE;
    w.noninteractive.bg_stroke = Stroke::new(1.0, EDGE);
    w.noninteractive.fg_stroke = Stroke::new(1.0, TEXT);

    // `bg_fill` paints checkboxes and slider rails; `weak_bg_fill` paints buttons and combos.
    // Keep `bg_stroke` clearly visible against `SURFACE` so unchecked checkboxes stand out.
    w.inactive.bg_fill = Color32::from_rgb(0x16, 0x16, 0x17);
    w.inactive.weak_bg_fill = RAISED;
    w.inactive.fg_stroke = Stroke::new(1.6, TEXT);
    w.inactive.bg_stroke = Stroke::new(1.0, EDGE_CTRL);

    w.hovered.bg_fill = HOVER;
    w.hovered.weak_bg_fill = HOVER;
    w.hovered.fg_stroke = Stroke::new(1.8, TEXT);
    w.hovered.bg_stroke = Stroke::new(1.0, EDGE_HOVER);

    // Active also renders keyboard focus on built-in widgets, so keep the gold border crisp.
    w.active.bg_fill = Color32::from_rgb(0x43, 0x43, 0x47);
    w.active.weak_bg_fill = Color32::from_rgb(0x43, 0x43, 0x47);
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
