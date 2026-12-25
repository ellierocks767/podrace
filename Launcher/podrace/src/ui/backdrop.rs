//! The band across the top of every page: plain stars with the game's own art on them (game_art.rs).

use eframe::egui::epaint::Shape;

use super::*;
use crate::game_art::{self, Face};

/// The space above the first thing on a page, which a band fills.
pub(super) const PAGE_TOP: f32 = 18.0;

/// The logo's place in its texture, which is squashed sideways to fit a power of two.
const LOGO_UV: Rect = Rect {
    min: Pos2::new(0.024, 0.045),
    max: Pos2::new(0.968, 0.915),
};
const LOGO_ASPECT: f32 = 2.63;
const FULL_UV: Rect = Rect { min: Pos2::ZERO, max: Pos2::new(1.0, 1.0) };

/// Stars behind `add`, from the top of the page and edge to edge. Must come first on a page.
pub(super) fn band<R>(ui: &mut egui::Ui, height: f32, add: impl FnOnce(&mut egui::Ui) -> R) -> R {
    let behind = ui.painter().add(Shape::Noop);
    let size = Vec2::new(ui.available_width(), height);
    let inner = ui.allocate_ui_with_layout(size, Layout::left_to_right(Align::Center), |ui| {
        ui.set_min_size(size);
        add(ui)
    });
    let content = inner.response.rect;
    let rect = Rect::from_x_y_ranges(
        ui.clip_rect().x_range(),
        content.top() - PAGE_TOP..=content.bottom() + PAGE_TOP,
    );
    ui.painter().set(behind, starfield(rect));
    ui.add_space(PAGE_TOP + 10.0);
    inner.inner
}

/// Play's band, with the game's logo at the right.
pub(super) fn logo_band(ui: &mut egui::Ui, title: &str, subtitle: &str) {
    let height = if ui.available_width() < 600.0 { 58.0 } else { 80.0 };
    let logo = Vec2::new(height * LOGO_ASPECT, height);
    let game = game_art::get(ui.ctx());
    band(ui, height, |ui| {
        let art = if game.is_some() { logo.x } else { 0.0 };
        titles(ui, title, subtitle, art);
        if let Some(game) = game {
            let right = ui.max_rect().right_center();
            let at = Rect::from_center_size(right - Vec2::new(logo.x / 2.0, 0.0), logo);
            ui.painter().image(game.logo.id(), at, LOGO_UV, Color32::WHITE);
        }
    });
}

/// Every other page's band, with two of the game's characters at the right.
pub(super) fn faces_band(ui: &mut egui::Ui, title: &str, subtitle: &str, players: [Face; 2]) {
    let size = 56.0;
    let gap = 10.0;
    let shown = game_art::get(ui.ctx()).is_some();
    band(ui, size, |ui| {
        titles(ui, title, subtitle, if shown { size * 2.0 + gap } else { 0.0 });
        let right = ui.max_rect().right_center();
        for (i, player) in players.into_iter().enumerate() {
            let from_right = size / 2.0 + (1 - i) as f32 * (size + gap);
            face(ui, right - Vec2::new(from_right, 0.0), size, player, SEAT[i]);
        }
    });
}

/// A character's portrait in a player's ring, as in the game's status bar. False without the art.
pub(super) fn face(ui: &egui::Ui, center: Pos2, size: f32, face: Face, color: Color32) -> bool {
    let Some(game) = game_art::get(ui.ctx()) else {
        return false;
    };
    let p = ui.painter();
    p.circle_filled(center, size / 2.0, BG.lerp_to_gamma(color, 0.25));
    let at = Rect::from_center_size(center, Vec2::splat(size - 5.0));
    p.image(game.face(face), at, FULL_UV, Color32::WHITE);
    p.circle_stroke(center, size / 2.0 - 1.0, Stroke::new(2.5, color));
    true
}

/// The page's title over one line about it, clear of `art` points at the right.
fn titles(ui: &mut egui::Ui, title: &str, subtitle: &str, art: f32) {
    let width = ui.available_width() - if art > 0.0 { art + 20.0 } else { 0.0 };
    ui.vertical(|ui| {
        ui.set_width(width);
        ui.spacing_mut().item_spacing.y = 0.0;
        // Centre the two lines on the art.
        let lines = 40.0 + if subtitle.is_empty() { 0.0 } else { 18.0 };
        ui.add_space(((ui.max_rect().height() - lines) / 2.0).max(0.0));
        game_text(ui, title, 40.0, 0.0, TEXT);
        if !subtitle.is_empty() {
            ui.add(egui::Label::new(RichText::new(subtitle).color(SUBTEXT)).wrap());
        }
    });
}

/// A plain night sky: the same stars wherever the band is and however wide.
fn starfield(rect: Rect) -> Shape {
    const CELL: f32 = 26.0;
    let mut shapes = vec![Shape::rect_filled(rect, 0, Color32::from_rgb(4, 4, 6))];
    let (cols, rows) = ((rect.width() / CELL) as i32, (rect.height() / CELL) as i32);
    for (x, y) in (0..=rows).flat_map(|y| (0..=cols).map(move |x| (x, y))) {
        let n = |k: i32| hash(x * 8 + k, y);
        let at = rect.min + Vec2::new(x as f32 + n(0), y as f32 + n(1)) * CELL;
        // Many faint, few bright.
        let bright = n(2).powi(4);
        let light = Color32::from_white_alpha((38.0 + 190.0 * bright) as u8);
        if rect.shrink(2.0).contains(at) {
            shapes.push(Shape::circle_filled(at, 0.55 + 0.45 * bright, light));
        }
    }
    Shape::Vec(shapes)
}

/// A fixed random number for a pair, 0 to 1.
fn hash(x: i32, y: i32) -> f32 {
    let mut n = (x as u32).wrapping_mul(0x9e37_79b1) ^ (y as u32).wrapping_mul(0x85eb_ca77);
    n = (n ^ (n >> 15)).wrapping_mul(0x2c1b_3c6d);
    n = (n ^ (n >> 12)).wrapping_mul(0x297a_2d39);
    (n ^ (n >> 15)) as f32 / u32::MAX as f32
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::ui::tests::shape_texts;

    #[test]
    fn band_reaches_the_edges_and_keeps_its_text_inside() {
        let ctx = egui::Context::default();
        style(&ctx);
        for width in [820.0_f32, 608.0] {
            let raw = egui::RawInput {
                screen_rect: Some(Rect::from_min_size(Pos2::ZERO, Vec2::new(width, 400.0))),
                ..Default::default()
            };
            let mut shapes = Vec::new();
            for _ in 0..2 {
                let mut out = ctx.run_ui(raw.clone(), |ui| {
                    egui::CentralPanel::no_frame().show(ui, |ui| {
                        page_body(ui, |ui| {
                            logo_band(ui, "Play", "LEGO Star Wars: The Video Game  ·  PC, Japanese 1.0")
                        });
                    });
                });
                out.textures_delta.clear();
                shapes = out.shapes;
            }
            let mut sky = Rect::NOTHING;
            for clipped in &shapes {
                if let Shape::Vec(v) = &clipped.shape {
                    if let Some(Shape::Rect(r)) = v.first() {
                        sky = r.rect;
                    }
                }
            }
            assert!(sky.left() <= 0.0 && sky.right() >= width && sky.top() <= 0.0, "{sky:?}");
            assert!(sky.height() < 130.0, "{sky:?}");
            let texts = shape_texts(&shapes);
            assert!(!texts.is_empty());
            for (text, rect) in texts {
                assert!(sky.shrink(4.0).contains_rect(rect), "{text} {rect:?} outside {sky:?}");
            }
        }
    }
}
