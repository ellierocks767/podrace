//! Pieces the pages share.

use super::*;

/// Text in the game's menu font, `height` points tall.
pub(super) fn game_text(
    ui: &mut egui::Ui,
    text: &str,
    height: f32,
    spacing: f32,
    color: Color32,
) -> egui::Response {
    let galley = art::menu_layout(ui.painter(), text, height, spacing);
    let (rect, response) = ui.allocate_exact_size(galley.size(), Sense::hover());
    art::paint_menu(ui.painter(), rect.min, galley, color);
    response
}

/// A page's content column: margins, and no wider than reads well.
pub(super) fn page_body(ui: &mut egui::Ui, add: impl FnOnce(&mut egui::Ui)) {
    page_body_from(ui, 34, add);
}

/// A page under the Play tabs, which leave the space above it.
pub(super) fn tab_body(ui: &mut egui::Ui, add: impl FnOnce(&mut egui::Ui)) {
    page_body_from(ui, 12, add);
}

pub(super) fn page_body_from(ui: &mut egui::Ui, top: i8, add: impl FnOnce(&mut egui::Ui)) {
    egui::Frame::new()
        .inner_margin(Margin {
            left: 40,
            right: 40,
            top,
            bottom: 32,
        })
        .show(ui, |ui| {
            ui.set_max_width(ui.available_width().min(1040.0));
            ui.spacing_mut().item_spacing.y = 12.0;
            add(ui);
        });
}

/// A page's title in the game's font, and what the page is for.
pub(super) fn page_header(ui: &mut egui::Ui, title: &str, subtitle: &str) {
    game_text(ui, title, 44.0, 0.0, TEXT);
    ui.add_space(-8.0);
    ui.label(RichText::new(subtitle).color(WEAK));
    ui.add_space(8.0);
}

pub(super) fn card<R>(ui: &mut egui::Ui, add: impl FnOnce(&mut egui::Ui) -> R) -> R {
    egui::Frame::new()
        .fill(SURFACE)
        .stroke(Stroke::new(1.0, EDGE))
        .corner_radius(10)
        .inner_margin(Margin::same(20))
        // Left-aligned, not the justified layout of ui.columns, which spreads wrapped text out.
        .show(ui, |ui| {
            ui.with_layout(Layout::top_down(Align::Min), add).inner
        })
        .inner
}

/// A card's heading.
pub(super) fn heading(ui: &mut egui::Ui, text: &str) {
    ui.label(RichText::new(text).font(display(21.0)).color(TEXT));
}

pub(super) fn row(ui: &mut egui::Ui, label: &str, add: impl FnOnce(&mut egui::Ui)) {
    ui.label(RichText::new(label).color(WEAK));
    ui.horizontal(add);
    ui.end_row();
}

/// A multi-line settings grid row: top-aligned so a wrapped note below a toggle stays inside its
/// row instead of shifting downward from egui::Grid's default vertical centering.
pub(super) fn row_top(ui: &mut egui::Ui, label: &str, add: impl FnOnce(&mut egui::Ui)) {
    ui.with_layout(Layout::top_down(Align::Min), |ui| {
        ui.add_space(2.0);
        ui.label(RichText::new(label).color(WEAK));
    });
    ui.with_layout(Layout::top_down(Align::Min), add);
    ui.end_row();
}

/// A row in a card's list: a hairline above, the label, then the value, wrapping if it must.
pub(super) fn list_row(ui: &mut egui::Ui, label: &str, add: impl FnOnce(&mut egui::Ui)) {
    ui.add(egui::Separator::default().spacing(10.0));
    ui.horizontal_top(|ui| {
        let (rect, _) = ui.allocate_exact_size(Vec2::new(130.0, 32.0), Sense::hover());
        ui.painter().text(
            rect.left_center() + Vec2::new(0.0, -1.0),
            Align2::LEFT_CENTER,
            label,
            FontId::proportional(15.0),
            WEAK,
        );
        ui.horizontal_wrapped(add);
    });
}

pub(super) fn combo<T: PartialEq + Clone>(
    ui: &mut egui::Ui,
    id: &str,
    value: &mut T,
    options: Vec<(T, String)>,
) -> egui::Response {
    let shown = options
        .iter()
        .find(|(v, _)| v == value)
        .map(|(_, name)| name.clone())
        .unwrap_or_else(|| "Custom".into());
    egui::ComboBox::from_id_salt(id)
        .selected_text(shown)
        .width(240.0)
        .show_ui(ui, |ui| {
            for (v, name) in options {
                ui.selectable_value(value, v, name);
            }
        })
        .response
}

pub(super) fn field(ui: &mut egui::Ui, text: &str) {
    ui.add_space(2.0);
    ui.label(RichText::new(text).small().color(WEAK));
    ui.add_space(-6.0);
}

pub(super) fn big_button(text: &str, primary: bool) -> egui::Button<'static> {
    let button = egui::Button::new(RichText::new(text).font(display(20.0)).color(if primary {
        INK
    } else {
        TEXT
    }))
    .corner_radius(6)
    .min_size(Vec2::new(0.0, 42.0));
    if primary {
        button.fill(ACCENT).stroke(Stroke::NONE)
    } else {
        button
    }
}

/// A short status on a tinted lozenge.
pub(super) fn pill(ui: &mut egui::Ui, text: &str, color: Color32) {
    egui::Frame::new()
        .fill(color.gamma_multiply(0.14))
        .corner_radius(10)
        .inner_margin(Margin::symmetric(9, 2))
        .show(ui, |ui| {
            ui.add(
                egui::Label::new(RichText::new(text).size(13.0).color(color))
                    .wrap_mode(egui::TextWrapMode::Extend),
            );
        });
}

/// A message across the page; true when dismissed.
pub(super) fn banner(ui: &mut egui::Ui, text: &str, color: Color32) -> bool {
    let mut closed = false;
    banner_frame(color).show(ui, |ui| {
        ui.set_width(ui.available_width());
        ui.horizontal(|ui| {
            ui.with_layout(Layout::right_to_left(Align::Min), |ui| {
                closed = ui
                    .add(egui::Button::new(RichText::new("×").size(20.0).color(color)).frame(false))
                    .clicked();
                ui.with_layout(
                    Layout::left_to_right(Align::Min).with_main_wrap(true),
                    |ui| {
                        ui.label(RichText::new(text).color(TEXT));
                    },
                );
            });
        });
    });
    closed
}

pub(super) fn banner_fixed(ui: &mut egui::Ui, text: &str, color: Color32) {
    banner_frame(color).show(ui, |ui| {
        ui.set_width(ui.available_width());
        ui.label(RichText::new(text).color(if color == WEAK { WEAK } else { TEXT }));
    });
}

/// Blocker and non-blocking warning banners for Linux PC setup checks. Returns true if the player
/// clicked "Check again".
pub(super) fn linux_setup_banners(ui: &mut egui::Ui, report: &pc_linux::SetupReport) -> bool {
    let mut recheck = false;
    if let Some(blocker) = &report.blocker {
        banner_frame(BAD).show(ui, |ui| {
            ui.set_width(ui.available_width());
            ui.add(egui::Label::new(RichText::new(blocker).color(TEXT)).wrap());
            ui.add_space(4.0);
            if ui.button("Check again").clicked() {
                recheck = true;
            }
        });
    }
    if !report.warnings.is_empty() {
        banner_frame(ACCENT).show(ui, |ui| {
            ui.set_width(ui.available_width());
            for (i, warning) in report.warnings.iter().enumerate() {
                if i > 0 {
                    ui.add_space(4.0);
                }
                ui.add(egui::Label::new(RichText::new(warning).color(TEXT)).wrap());
            }
            ui.add_space(4.0);
            if ui.button("Check again").clicked() {
                recheck = true;
            }
        });
    }
    recheck
}

/// A banner: a tinted panel with a bar of `color` down its left side.
pub(super) fn banner_frame(color: Color32) -> egui::Frame {
    egui::Frame::new()
        .fill(if color == WEAK {
            SURFACE
        } else {
            color.gamma_multiply(0.09)
        })
        .stroke(Stroke::new(1.0, color.gamma_multiply(0.3)))
        .corner_radius(8)
        .inner_margin(Margin::symmetric(14, 10))
}

/// An on/off switch.
pub(super) fn toggle(ui: &mut egui::Ui, on: &mut bool) -> egui::Response {
    let (rect, mut response) = ui.allocate_exact_size(Vec2::new(38.0, 22.0), Sense::click());
    if response.clicked() {
        *on = !*on;
        response.mark_changed();
    }
    let t = ui.ctx().animate_bool(response.id, *on);
    let off = if response.hovered() {
        EDGE_HOVER
    } else {
        RAISED
    };
    let fill = off.lerp_to_gamma(ACCENT, t);
    let knob = TEXT.lerp_to_gamma(INK, t);
    let (fill, knob) = if ui.is_enabled() {
        (fill, knob)
    } else {
        (fill.gamma_multiply(0.5), knob.gamma_multiply(0.5))
    };
    let p = ui.painter();
    p.rect_filled(rect, 11, fill);
    let x = egui::lerp((rect.left() + 11.0)..=(rect.right() - 11.0), t);
    p.circle_filled(Pos2::new(x, rect.center().y), 7.0, knob);
    response.on_hover_cursor(egui::CursorIcon::PointingHand)
}

/// A sidebar entry; the open page's has a gold bar.
pub(super) fn nav_item(ui: &mut egui::Ui, label: &str, selected: bool, badge: Option<&str>) -> egui::Response {
    let (rect, response) =
        ui.allocate_exact_size(Vec2::new(ui.available_width(), 38.0), Sense::click());
    let p = ui.painter();
    let hovered = response.hovered();
    if selected {
        p.rect_filled(rect, 7, SURFACE);
        p.rect_filled(
            Rect::from_min_size(rect.left_top() + Vec2::new(0.0, 10.0), Vec2::new(3.0, 18.0)),
            2,
            ACCENT,
        );
    } else if hovered {
        p.rect_filled(rect, 7, SURFACE.gamma_multiply(0.6));
    }
    let color = if selected || hovered { TEXT } else { WEAK };
    p.text(
        rect.left_center() + Vec2::new(14.0, 0.0),
        Align2::LEFT_CENTER,
        label,
        FontId::proportional(15.5),
        color,
    );
    if let Some(badge) = badge {
        let galley = p.layout_no_wrap(badge.to_string(), FontId::proportional(12.5), ACCENT);
        let size = Vec2::new((galley.size().x + 14.0).max(22.0), 20.0);
        let pill = Rect::from_min_size(
            Pos2::new(rect.right() - 10.0 - size.x, rect.center().y - size.y / 2.0),
            size,
        );
        p.rect_filled(pill, 10, ACCENT.gamma_multiply(0.14));
        p.galley(pill.center() - galley.size() / 2.0, galley, ACCENT);
    }
    response.on_hover_cursor(egui::CursorIcon::PointingHand)
}

/// One of the Play page's tabs: its label, underlined while it's open.
pub(super) fn tab_item(ui: &mut egui::Ui, label: &str, selected: bool, badge: Option<&str>) -> egui::Response {
    let font = FontId::proportional(16.5);
    let text = ui.painter().layout_no_wrap(label.to_string(), font.clone(), TEXT);
    let badge = badge.map(|b| {
        ui.painter()
            .layout_no_wrap(b.to_string(), FontId::proportional(12.0), ACCENT)
    });
    let badge_w = badge.as_ref().map_or(0.0, |g| g.size().x + 14.0 + 8.0);
    let (rect, response) = ui.allocate_exact_size(
        Vec2::new(text.size().x + badge_w + 28.0, 40.0),
        Sense::click(),
    );
    let p = ui.painter();
    let hovered = response.hovered();
    if hovered && !selected {
        p.rect_filled(rect.shrink2(Vec2::new(0.0, 4.0)), 7, SURFACE.gamma_multiply(0.6));
    }
    let color = if selected || hovered { TEXT } else { WEAK };
    let text_pos = Pos2::new(rect.left() + 14.0, rect.center().y - text.size().y / 2.0);
    p.galley_with_override_text_color(text_pos, text.clone(), color);
    if let Some(badge) = badge {
        let size = Vec2::new((badge.size().x + 14.0).max(22.0), 20.0);
        let pill = Rect::from_min_size(
            Pos2::new(text_pos.x + text.size().x + 8.0, rect.center().y - size.y / 2.0),
            size,
        );
        p.rect_filled(pill, 10, ACCENT.gamma_multiply(0.14));
        p.galley(pill.center() - badge.size() / 2.0, badge, ACCENT);
    }
    if selected {
        p.rect_filled(
            Rect::from_min_max(
                Pos2::new(rect.left() + 8.0, rect.bottom() - 3.0),
                Pos2::new(rect.right() - 8.0, rect.bottom()),
            ),
            2,
            ACCENT,
        );
    }
    response.on_hover_cursor(egui::CursorIcon::PointingHand)
}

pub(super) fn dot(ui: &mut egui::Ui, color: Color32) {
    let (rect, _) = ui.allocate_exact_size(Vec2::splat(12.0), Sense::hover());
    ui.painter()
        .circle_filled(rect.center(), 6.0, color.gamma_multiply(0.18));
    ui.painter().circle_filled(rect.center(), 3.5, color);
}

pub(super) fn status_line(ui: &mut egui::Ui, ok: bool, text: &str) {
    ui.horizontal(|ui| {
        ui.add_space(8.0);
        ui.spacing_mut().item_spacing.x = 6.0;
        dot(ui, if ok { GOOD } else { ACCENT });
        ui.label(RichText::new(text).small().color(WEAK));
    });
}
