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
    page_body_from(ui, 30, add);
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

/// A page's title in the game's font, and what the page is for, styled to match the hero.
pub(super) fn page_header(ui: &mut egui::Ui, title: &str, subtitle: &str) {
    backdrop::slim_header(ui, title, subtitle);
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
    .corner_radius(7)
    .min_size(Vec2::new(0.0, 42.0));
    if primary {
        button
            .fill(ACCENT)
            .stroke(Stroke::new(1.0, ACCENT_LIGHT.gamma_multiply(0.75)))
    } else {
        button
    }
}

/// A short status on a tinted lozenge.
pub(super) fn pill(ui: &mut egui::Ui, text: &str, color: Color32) {
    egui::Frame::new()
        .fill(color.gamma_multiply(0.14))
        .stroke(Stroke::new(1.0, color.gamma_multiply(0.36)))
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
    let res = banner_frame(color).show(ui, |ui| {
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
    paint_banner_bar(ui, res.response.rect, color);
    closed
}

pub(super) fn banner_fixed(ui: &mut egui::Ui, text: &str, color: Color32) {
    let res = banner_frame(color).show(ui, |ui| {
        ui.set_width(ui.available_width());
        ui.label(RichText::new(text).color(if color == WEAK { SUBTEXT } else { TEXT }));
    });
    paint_banner_bar(ui, res.response.rect, color);
}

/// Blocker and non-blocking warning banners for Linux PC setup checks. Returns true if the player
/// clicked "Check again".
pub(super) fn linux_setup_banners(ui: &mut egui::Ui, report: &pc_linux::SetupReport) -> bool {
    let mut recheck = false;
    if let Some(blocker) = &report.blocker {
        let res = banner_frame(BAD).show(ui, |ui| {
            ui.set_width(ui.available_width());
            ui.add(egui::Label::new(RichText::new(blocker).color(TEXT)).wrap());
            ui.add_space(4.0);
            if ui.button("Check again").clicked() {
                recheck = true;
            }
        });
        paint_banner_bar(ui, res.response.rect, BAD);
    }
    if !report.warnings.is_empty() {
        let res = banner_frame(ACCENT).show(ui, |ui| {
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
        paint_banner_bar(ui, res.response.rect, ACCENT);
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
        .stroke(Stroke::new(
            1.0,
            if color == WEAK {
                EDGE
            } else {
                color.gamma_multiply(0.32)
            },
        ))
        .corner_radius(8)
        .inner_margin(Margin {
            left: 16,
            right: 14,
            top: 10,
            bottom: 10,
        })
}

/// Paints the colored vertical accent bar down the left side of a banner.
pub(super) fn paint_banner_bar(ui: &egui::Ui, rect: Rect, color: Color32) {
    let bar_color = if color == WEAK {
        EDGE_HOVER
    } else {
        color.gamma_multiply(0.90)
    };
    let bar = Rect::from_min_max(
        Pos2::new(rect.left() + 1.0, rect.top() + 5.0),
        Pos2::new(rect.left() + 4.0, rect.bottom() - 5.0),
    );
    ui.painter().rect_filled(bar, 2, bar_color);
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

/// An on/off switch.
pub(super) fn toggle(ui: &mut egui::Ui, on: &mut bool) -> egui::Response {
    let (rect, mut response) = ui.allocate_exact_size(Vec2::new(40.0, 22.0), Sense::click());
    if response.clicked() {
        *on = !*on;
        response.mark_changed();
    }
    let t = ui.ctx().animate_bool(response.id, *on);
    let enabled = ui.is_enabled();
    let off_fill = if response.hovered() && enabled {
        HOVER
    } else {
        Color32::from_rgb(0x19, 0x1d, 0x29)
    };
    let off_stroke = if response.hovered() && enabled {
        EDGE_HOVER
    } else {
        EDGE_CTRL
    };
    let fill = off_fill.lerp_to_gamma(ACCENT, t);
    let border = off_stroke.lerp_to_gamma(ACCENT_LIGHT.gamma_multiply(0.5), t);
    let knob = (if response.hovered() && enabled { TEXT } else { SUBTEXT }).lerp_to_gamma(INK, t);
    let (fill, border, knob) = if enabled {
        (fill, border, knob)
    } else {
        (
            fill.gamma_multiply(0.5),
            border.gamma_multiply(0.5),
            knob.gamma_multiply(0.5),
        )
    };
    let p = ui.painter();
    p.rect(rect, 11, fill, Stroke::new(1.0, border), egui::StrokeKind::Inside);
    let x = egui::lerp((rect.left() + 11.0)..=(rect.right() - 11.0), t);
    p.circle_filled(Pos2::new(x, rect.center().y), 7.0, knob);
    if response.has_focus() {
        paint_focus_ring(ui, rect, 12);
    }
    response.on_hover_cursor(egui::CursorIcon::PointingHand)
}

/// Simple original line icons painted in code for sidebar navigation and links.
#[derive(Clone, Copy)]
pub(super) enum NavIcon {
    Play,
    Replays,
    Codes,
    Controls,
    Settings,
    Leaderboard,
    Guides,
}

fn paint_nav_icon(p: &egui::Painter, center: Pos2, icon: NavIcon, color: Color32, filled: bool) {
    let s = Stroke::new(1.5, color);
    let cx = center.x;
    let cy = center.y;
    match icon {
        NavIcon::Play => {
            let pts = vec![
                Pos2::new(cx - 3.5, cy - 5.0),
                Pos2::new(cx + 5.0, cy),
                Pos2::new(cx - 3.5, cy + 5.0),
            ];
            if filled {
                p.add(egui::Shape::convex_polygon(
                    pts.clone(),
                    color.gamma_multiply(0.22),
                    Stroke::NONE,
                ));
            }
            p.add(egui::Shape::closed_line(pts, s));
        }
        NavIcon::Replays => {
            // 265-degree circular arc with a crisp arrow tip at top-left.
            let r = 5.2;
            let start = -std::f32::consts::FRAC_PI_2 - 0.55;
            let span = std::f32::consts::TAU * 0.76;
            let mut arc = Vec::with_capacity(14);
            for i in 0..=12 {
                let a = start + span * (i as f32 / 12.0);
                let (sin, cos) = a.sin_cos();
                arc.push(Pos2::new(cx + cos * r, cy + sin * r));
            }
            p.add(egui::Shape::line(arc, s));
            let tip = Pos2::new(cx - 2.8, cy - 4.4);
            p.line_segment([tip, Pos2::new(tip.x - 2.6, tip.y - 0.3)], s);
            p.line_segment([tip, Pos2::new(tip.x + 0.5, tip.y - 2.7)], s);
            // Tiny center play indicator dot.
            p.circle_filled(center, 1.3, color);
        }
        NavIcon::Codes => {
            // Code brackets `< / >`.
            p.add(egui::Shape::line(
                vec![
                    Pos2::new(cx - 2.8, cy - 3.8),
                    Pos2::new(cx - 6.0, cy),
                    Pos2::new(cx - 2.8, cy + 3.8),
                ],
                s,
            ));
            p.add(egui::Shape::line(
                vec![
                    Pos2::new(cx + 2.8, cy - 3.8),
                    Pos2::new(cx + 6.0, cy),
                    Pos2::new(cx + 2.8, cy + 3.8),
                ],
                s,
            ));
            p.line_segment(
                [Pos2::new(cx + 1.2, cy - 4.4), Pos2::new(cx - 1.2, cy + 4.4)],
                Stroke::new(1.3, color),
            );
        }
        NavIcon::Controls => {
            // Minimalist geometric controller silhouette: rounded shell, D-pad, two buttons.
            let body = Rect::from_center_size(center, Vec2::new(13.0, 8.6));
            p.rect_stroke(body, 4, s, egui::StrokeKind::Middle);
            let dp = Pos2::new(cx - 3.0, cy);
            let thin = Stroke::new(1.3, color);
            p.line_segment([Pos2::new(dp.x - 1.8, dp.y), Pos2::new(dp.x + 1.8, dp.y)], thin);
            p.line_segment([Pos2::new(dp.x, dp.y - 1.8), Pos2::new(dp.x, dp.y + 1.8)], thin);
            p.circle_filled(Pos2::new(cx + 2.2, cy + 0.9), 1.0, color);
            p.circle_filled(Pos2::new(cx + 4.0, cy - 0.9), 1.0, color);
        }
        NavIcon::Settings => {
            // Dual slider bars with alternating knobs.
            let y1 = cy - 2.8;
            let y2 = cy + 2.8;
            p.line_segment([Pos2::new(cx - 5.5, y1), Pos2::new(cx + 5.5, y1)], s);
            p.line_segment([Pos2::new(cx - 5.5, y2), Pos2::new(cx + 5.5, y2)], s);
            p.circle(Pos2::new(cx - 1.6, y1), 2.0, SIDEBAR, s);
            p.circle(Pos2::new(cx + 2.0, y2), 2.0, SIDEBAR, s);
        }
        NavIcon::Leaderboard => {
            // Three-step minimalist podium bars.
            let base = cy + 4.2;
            p.rect_stroke(
                Rect::from_min_max(Pos2::new(cx - 5.4, cy + 0.2), Pos2::new(cx - 2.0, base)),
                1,
                Stroke::new(1.3, color),
                egui::StrokeKind::Middle,
            );
            p.rect_stroke(
                Rect::from_min_max(Pos2::new(cx - 1.7, cy - 4.0), Pos2::new(cx + 1.7, base)),
                1,
                Stroke::new(1.3, color),
                egui::StrokeKind::Middle,
            );
            p.rect_stroke(
                Rect::from_min_max(Pos2::new(cx + 2.0, cy + 1.6), Pos2::new(cx + 5.4, base)),
                1,
                Stroke::new(1.3, color),
                egui::StrokeKind::Middle,
            );
        }
        NavIcon::Guides => {
            // Minimalist rounded rule sheet with text lines.
            let page = Rect::from_center_size(center, Vec2::new(10.0, 11.6));
            p.rect_stroke(page, 2, Stroke::new(1.35, color), egui::StrokeKind::Middle);
            let thin = Stroke::new(1.2, color);
            p.line_segment([Pos2::new(cx - 2.8, cy - 2.4), Pos2::new(cx + 2.8, cy - 2.4)], thin);
            p.line_segment([Pos2::new(cx - 2.8, cy + 0.2), Pos2::new(cx + 2.8, cy + 0.2)], thin);
            p.line_segment([Pos2::new(cx - 2.8, cy + 2.8), Pos2::new(cx + 0.8, cy + 2.8)], thin);
        }
    }
}

fn paint_external_arrow(p: &egui::Painter, center: Pos2, color: Color32) {
    let s = Stroke::new(1.3, color);
    let tr = Pos2::new(center.x + 3.0, center.y - 3.0);
    let bl = Pos2::new(center.x - 3.0, center.y + 3.0);
    p.line_segment([bl, tr], s);
    p.line_segment([Pos2::new(tr.x - 3.6, tr.y), tr], s);
    p.line_segment([Pos2::new(tr.x, tr.y + 3.6), tr], s);
}

/// A sidebar entry; the open page's has a gold bar.
#[allow(dead_code)] // Kept for compatibility with branches that call the iconless variant.
pub(super) fn nav_item(ui: &mut egui::Ui, label: &str, selected: bool, badge: Option<&str>) -> egui::Response {
    nav_row(ui, None, label, selected, badge)
}

/// A sidebar entry with a crisp code-drawn icon.
pub(super) fn nav_item_icon(
    ui: &mut egui::Ui,
    icon: NavIcon,
    label: &str,
    selected: bool,
    badge: Option<&str>,
) -> egui::Response {
    nav_row(ui, Some(icon), label, selected, badge)
}

fn nav_row(
    ui: &mut egui::Ui,
    icon: Option<NavIcon>,
    label: &str,
    selected: bool,
    badge: Option<&str>,
) -> egui::Response {
    let (rect, response) =
        ui.allocate_exact_size(Vec2::new(ui.available_width(), 33.0), Sense::click());
    let p = ui.painter();
    let hovered = response.hovered();
    if selected {
        p.rect(
            rect,
            7,
            Color32::from_rgb(0x16, 0x19, 0x23),
            Stroke::new(1.0, EDGE),
            egui::StrokeKind::Inside,
        );
        p.rect_filled(
            Rect::from_min_size(rect.left_top() + Vec2::new(1.0, 7.0), Vec2::new(3.0, 20.0)),
            2,
            ACCENT,
        );
    } else if hovered {
        p.rect_filled(rect, 7, SURFACE.gamma_multiply(0.8));
    }
    let text_color = if selected || hovered { TEXT } else { WEAK };
    let text_x = if let Some(icon) = icon {
        let icon_color = if selected {
            ACCENT
        } else if hovered {
            TEXT
        } else {
            WEAK
        };
        paint_nav_icon(
            p,
            Pos2::new(rect.left() + 19.0, rect.center().y),
            icon,
            icon_color,
            selected,
        );
        rect.left() + 34.0
    } else {
        rect.left() + 14.0
    };
    p.text(
        Pos2::new(text_x, rect.center().y),
        Align2::LEFT_CENTER,
        label,
        FontId::proportional(14.5),
        text_color,
    );
    if let Some(badge) = badge {
        let galley = p.layout_no_wrap(badge.to_string(), FontId::proportional(11.5), ACCENT);
        let size = Vec2::new((galley.size().x + 12.0).max(20.0), 19.0);
        let pill = Rect::from_min_size(
            Pos2::new(rect.right() - 8.0 - size.x, rect.center().y - size.y / 2.0),
            size,
        );
        p.rect(
            pill,
            9,
            ACCENT.gamma_multiply(0.15),
            Stroke::new(1.0, ACCENT.gamma_multiply(0.35)),
            egui::StrokeKind::Inside,
        );
        p.galley(pill.center() - galley.size() / 2.0, galley, ACCENT);
    }
    if response.has_focus() {
        paint_focus_ring(ui, rect, 7);
    }
    response.on_hover_cursor(egui::CursorIcon::PointingHand)
}

/// A compact external link row in the sidebar's Leaderboards group.
pub(super) fn sidebar_link(ui: &mut egui::Ui, icon: NavIcon, label: &str) -> egui::Response {
    let (rect, response) =
        ui.allocate_exact_size(Vec2::new(ui.available_width(), 27.0), Sense::click());
    let p = ui.painter();
    let hovered = response.hovered();
    if hovered {
        p.rect_filled(rect, 6, SURFACE.gamma_multiply(0.8));
    }
    let icon_color = if hovered { ACCENT } else { WEAK };
    let text_color = if hovered { TEXT } else { WEAK };
    let arrow_color = if hovered { ACCENT } else { FAINT };
    paint_nav_icon(
        p,
        Pos2::new(rect.left() + 18.0, rect.center().y),
        icon,
        icon_color,
        false,
    );
    p.text(
        Pos2::new(rect.left() + 33.0, rect.center().y),
        Align2::LEFT_CENTER,
        label,
        FontId::proportional(13.5),
        text_color,
    );
    paint_external_arrow(p, Pos2::new(rect.right() - 12.0, rect.center().y), arrow_color);
    if response.has_focus() {
        paint_focus_ring(ui, rect, 6);
    }
    response.on_hover_cursor(egui::CursorIcon::PointingHand)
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
    let track_stroke = if enabled {
        EDGE_CTRL.gamma_multiply(0.75)
    } else {
        EDGE.gamma_multiply(0.85)
    };
    p.rect(
        rect,
        8,
        WELL,
        Stroke::new(1.0, track_stroke),
        egui::StrokeKind::Inside,
    );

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
            let (fill, stroke) = if enabled {
                (
                    Color32::from_rgb(0x28, 0x23, 0x1a),
                    Stroke::new(1.0, ACCENT.gamma_multiply(0.78)),
                )
            } else {
                (SURFACE, Stroke::new(1.0, EDGE_CTRL.gamma_multiply(0.55)))
            };
            p.rect(seg_rect, 6, fill, stroke, egui::StrokeKind::Inside);
        } else if hovered {
            p.rect_filled(seg_rect, 6, SURFACE.gamma_multiply(0.85));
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
            paint_focus_ring(ui, seg_rect, 6);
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

/// One of the Play page's tabs: its label, underlined while it's open.
#[allow(dead_code)] // Kept for compatibility with branches that use horizontal tabs.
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
        p.rect(
            pill,
            10,
            ACCENT.gamma_multiply(0.14),
            Stroke::new(1.0, ACCENT.gamma_multiply(0.35)),
            egui::StrokeKind::Inside,
        );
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
    if response.has_focus() {
        paint_focus_ring(ui, rect, 7);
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
        ui.spacing_mut().item_spacing.x = 6.0;
        dot(ui, if ok { GOOD } else { ACCENT });
        ui.add(egui::Label::new(RichText::new(text).small().color(WEAK)).truncate());
    });
}
