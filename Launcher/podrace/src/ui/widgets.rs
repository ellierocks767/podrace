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
    egui::Frame::new()
        .inner_margin(Margin {
            left: 40,
            right: 40,
            top: backdrop::PAGE_TOP as i8,
            bottom: 24,
        })
        .show(ui, |ui| {
            ui.set_max_width(ui.available_width().min(1040.0));
            ui.spacing_mut().item_spacing.y = PANEL_GAP;
            add(ui);
        });
}

/// Two panels side by side, as far apart as stacked ones.
pub(super) fn panel_columns(ui: &mut egui::Ui, add: impl FnOnce(&mut [egui::Ui])) {
    ui.scope(|ui| {
        let inside = ui.spacing().item_spacing.x;
        ui.spacing_mut().item_spacing.x = PANEL_GAP;
        ui.columns(2, |cols| {
            for col in cols.iter_mut() {
                col.spacing_mut().item_spacing.x = inside;
            }
            add(cols);
        });
    });
}

/// A page's title in the game's font, and what the page is for.
pub(super) fn page_header(ui: &mut egui::Ui, title: &str, subtitle: &str, players: [Face; 2]) {
    backdrop::faces_band(ui, title, subtitle, players);
}

pub(super) fn card<R>(ui: &mut egui::Ui, add: impl FnOnce(&mut egui::Ui) -> R) -> R {
    egui::Frame::new()
        .fill(SURFACE)
        .corner_radius(ROUND_PANEL)
        .inner_margin(PANEL_PAD)
        // Left-aligned, not the justified layout of ui.columns, which spreads wrapped text out.
        .show(ui, |ui| {
            ui.with_layout(Layout::top_down(Align::Min), add).inner
        })
        .inner
}

/// One panel of `section`s, each ruled off from the one above.
pub(super) fn panel(ui: &mut egui::Ui, add: impl FnOnce(&mut egui::Ui)) {
    egui::Frame::new().fill(SURFACE).corner_radius(ROUND_PANEL).show(ui, |ui| {
        ui.set_width(ui.available_width());
        ui.spacing_mut().item_spacing.y = 0.0;
        add(ui);
    });
}

pub(super) fn section<R>(ui: &mut egui::Ui, add: impl FnOnce(&mut egui::Ui) -> R) -> R {
    let first = ui.min_rect().height() < 1.0;
    let shown = egui::Frame::new().inner_margin(PANEL_PAD).show(ui, |ui| {
        ui.set_width(ui.available_width());
        ui.spacing_mut().item_spacing.y = 12.0;
        ui.with_layout(Layout::top_down(Align::Min), add).inner
    });
    if !first {
        let rect = shown.response.rect;
        ui.painter().hline(rect.x_range(), rect.top(), Stroke::new(1.0, EDGE));
    }
    shown.inner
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
    .min_size(Vec2::new(0.0, 42.0));
    if primary {
        button.fill(ACCENT).stroke(Stroke::NONE)
    } else {
        button
    }
}

/// A short status in its own colour.
pub(super) fn status_text(ui: &mut egui::Ui, text: &str, color: Color32) {
    ui.add(
        egui::Label::new(RichText::new(text).color(color))
            .wrap_mode(egui::TextWrapMode::Extend),
    );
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
        ui.label(RichText::new(text).color(if color == WEAK { SUBTEXT } else { TEXT }));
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

/// A banner: a panel tinted with `color`.
pub(super) fn banner_frame(color: Color32) -> egui::Frame {
    egui::Frame::new()
        .fill(if color == WEAK { SURFACE } else { BG.lerp_to_gamma(color, 0.2) })
        .corner_radius(ROUND)
        .inner_margin(Margin::symmetric(14, 10))
}

/// Draws a crisp gold focus ring around custom interactive widgets when keyboard-focused.
pub(super) fn paint_focus_ring(ui: &egui::Ui, rect: Rect, radius: impl Into<CornerRadius>) {
    ui.painter().rect_stroke(
        rect.expand(1.0),
        radius,
        Stroke::new(2.0, ACCENT),
        egui::StrokeKind::Outside,
    );
}

/// A sidebar entry, in the heading font; the open page's is gold.
pub(super) fn nav_item(
    ui: &mut egui::Ui,
    label: &str,
    selected: bool,
    badge: Option<&str>,
) -> egui::Response {
    let (rect, response) =
        ui.allocate_exact_size(Vec2::new(ui.available_width(), 34.0), Sense::click());
    let p = ui.painter();
    if selected || response.hovered() {
        p.rect_filled(rect, ROUND, SURFACE);
    }
    p.text(
        Pos2::new(rect.left() + 10.0, rect.center().y),
        Align2::LEFT_CENTER,
        label,
        display(20.0),
        if selected {
            ACCENT
        } else if response.hovered() {
            TEXT
        } else {
            SUBTEXT
        },
    );
    if let Some(badge) = badge {
        p.text(
            Pos2::new(rect.right() - 10.0, rect.center().y),
            Align2::RIGHT_CENTER,
            badge,
            FontId::proportional(13.0),
            WEAK,
        );
    }
    if response.has_focus() {
        paint_focus_ring(ui, rect, ROUND);
    }
    response.on_hover_cursor(egui::CursorIcon::PointingHand)
}

/// A sidebar link to a page on the web.
pub(super) fn sidebar_link(ui: &mut egui::Ui, label: &str) -> egui::Response {
    let (rect, response) =
        ui.allocate_exact_size(Vec2::new(ui.available_width(), 26.0), Sense::click());
    let color = if response.hovered() { TEXT } else { WEAK };
    let p = ui.painter();
    let text = p.text(
        Pos2::new(rect.left() + 10.0, rect.center().y),
        Align2::LEFT_CENTER,
        label,
        FontId::proportional(14.0),
        color,
    );
    paint_external_arrow(p, Pos2::new(text.right() + 10.0, rect.center().y), color);
    if response.has_focus() {
        paint_focus_ring(ui, rect, ROUND);
    }
    response.on_hover_cursor(egui::CursorIcon::PointingHand)
}

fn paint_external_arrow(p: &egui::Painter, center: Pos2, color: Color32) {
    let s = Stroke::new(1.3, color);
    let tr = Pos2::new(center.x + 3.0, center.y - 3.0);
    let bl = Pos2::new(center.x - 3.0, center.y + 3.0);
    p.line_segment([bl, tr], s);
    p.line_segment([Pos2::new(tr.x - 4.5, tr.y), tr], s);
    p.line_segment([Pos2::new(tr.x, tr.y + 4.5), tr], s);
}

/// How the chosen part of any segmented control looks.
pub(super) fn segment_fill(enabled: bool) -> Color32 {
    if enabled { HOVER } else { SURFACE }
}

/// A segmented two-way switch for the sidebar (GameCube / PC). Returns true when switched.
pub(super) fn segmented_switch(
    ui: &mut egui::Ui,
    id_salt: &str,
    right_selected: &mut bool,
    left_label: &str,
    right_label: &str,
    enabled: bool,
    disabled_hover: &str,
) -> bool {
    let width = ui.available_width();
    let (rect, _) = ui.allocate_exact_size(Vec2::new(width, 34.0), Sense::hover());
    let p = ui.painter();
    p.rect_filled(rect, ROUND, SURFACE.lerp_to_gamma(SIDEBAR, 0.5));

    let pad = 3.0;
    let gap = 2.0;
    let seg_w = ((rect.width() - pad * 2.0 - gap) * 0.5).max(32.0);
    let seg_h = rect.height() - pad * 2.0;
    let mut changed = false;

    for (idx, (is_right, label)) in [(false, left_label), (true, right_label)]
        .into_iter()
        .enumerate()
    {
        let x = rect.left() + pad + (idx as f32) * (seg_w + gap);
        let seg_rect = Rect::from_min_size(Pos2::new(x, rect.top() + pad), Vec2::new(seg_w, seg_h));
        let sense = if enabled { Sense::click() } else { Sense::hover() };
        let resp = ui.interact(seg_rect, ui.scope_id().with((id_salt, idx)), sense);
        let selected = *right_selected == is_right;
        let hovered = enabled && resp.hovered();

        if selected {
            p.rect_filled(seg_rect, ROUND_SEGMENT, segment_fill(enabled));
        } else if hovered {
            p.rect_filled(seg_rect, ROUND_SEGMENT, SURFACE);
        }

        let label_color = if selected {
            if enabled { TEXT } else { WEAK }
        } else if enabled {
            if hovered { TEXT } else { WEAK }
        } else {
            FAINT
        };
        p.text(
            seg_rect.center(),
            Align2::CENTER_CENTER,
            label,
            FontId::proportional(14.0),
            label_color,
        );
        if enabled && resp.has_focus() {
            paint_focus_ring(ui, seg_rect, ROUND_SEGMENT);
        }
        let resp = if enabled {
            resp.on_hover_cursor(egui::CursorIcon::PointingHand)
        } else {
            resp.on_hover_text(disabled_hover)
        };
        if enabled && resp.clicked() && !selected {
            *right_selected = is_right;
            changed = true;
        }
    }
    changed
}

pub(super) fn dot(ui: &mut egui::Ui, color: Color32) {
    let (rect, _) = ui.allocate_exact_size(Vec2::splat(12.0), Sense::hover());
    ui.painter().circle_filled(rect.center(), 4.0, color);
}

pub(super) fn status_line(ui: &mut egui::Ui, ok: bool, text: &str) {
    ui.horizontal(|ui| {
        ui.spacing_mut().item_spacing.x = 6.0;
        // The dot's left edge lines up with the text above and below it.
        ui.add_space(8.0);
        dot(ui, if ok { GOOD } else { ACCENT });
        ui.add(egui::Label::new(RichText::new(text).small().color(WEAK)).truncate());
    });
}
