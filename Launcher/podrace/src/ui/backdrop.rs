//! The banner on Play, the slim header on every other page, and the sidebar's glow.

use eframe::egui::epaint::{Mesh, Shape, Vertex, WHITE_UV};

use super::*;

/// A page-wide hero band with the scene (scene.rs) behind the Podrace Menu title and a bottom-aligned slot for small controls/links.
pub(super) fn hero(ui: &mut egui::Ui, title: &str, subtitle: &str, add: impl FnOnce(&mut egui::Ui)) {
    let width = ui.available_width();
    let compact = width < 600.0;
    let target_h = if compact { 98.0 } else { 122.0 };
    let pad_x = if compact { 20.0 } else { 24.0 };
    let pad_top = if compact { 12.0 } else { 15.0 };
    let pad_bot = if compact { 12.0 } else { 14.0 };
    let title_size = if compact { 36.0 } else { 44.0 };
    let radius = 12;

    let bg_idx = ui.painter().add(Shape::Noop);
    let inner = ui.scope(|ui| {
        ui.set_min_size(Vec2::new(width, target_h));
        egui::Frame::new()
            .inner_margin(Margin {
                left: pad_x as i8,
                right: pad_x as i8,
                top: pad_top as i8,
                bottom: pad_bot as i8,
            })
            .show(ui, |ui| {
                ui.set_width((width - pad_x * 2.0).max(120.0));
                ui.set_min_height((target_h - pad_top - pad_bot).max(60.0));
                ui.with_layout(Layout::top_down(Align::Min), |ui| {
                    ui.spacing_mut().item_spacing.y = 4.0;
                    game_text(ui, title, title_size, 0.0, TEXT);
                    if !subtitle.is_empty() {
                        ui.add_space(-5.0);
                        // Keep subtitle comfortably inside the darker left/mid region when wide.
                        let sub_w = if width > 660.0 {
                            (width * 0.62).max(360.0)
                        } else {
                            ui.available_width()
                        };
                        ui.allocate_ui_with_layout(
                            Vec2::new(sub_w, 0.0),
                            Layout::top_down(Align::Min),
                            |ui| {
                                ui.add(
                                    egui::Label::new(
                                        RichText::new(subtitle)
                                            .size(if compact { 14.0 } else { 15.0 })
                                            .color(SUBTEXT),
                                    )
                                    .wrap(),
                                );
                            },
                        );
                    }
                    ui.add_space(if compact { 4.0 } else { 8.0 });
                    ui.horizontal_wrapped(|ui| {
                        ui.spacing_mut().item_spacing = Vec2::new(8.0, 6.0);
                        add(ui);
                    });
                });
            });
    });

    let rect = inner.response.rect;
    // The whole scene from its right end, so a narrow window loses only empty sky.
    let scale = rect.height() / scene::H;
    let window = Vec2::new(rect.width() / scale, scene::H);
    ui.painter().set(bg_idx, scene_shapes(ui.ctx(), rect, radius, window, scene::H, 255));
    ui.add_space(4.0);
}

/// A slim header strip derived from the hero so every page belongs to the same family.
pub(super) fn slim_header(ui: &mut egui::Ui, title: &str, subtitle: &str) {
    let width = ui.available_width();
    let compact = width < 600.0;
    let target_h = if compact { 68.0 } else { 78.0 };
    let pad_x = if compact { 18.0 } else { 22.0 };
    let pad_top = if compact { 8.0 } else { 10.0 };
    let pad_bot = if compact { 12.0 } else { 13.0 };
    let title_size = if compact { 32.0 } else { 38.0 };
    let radius = 10;

    let bg_idx = ui.painter().add(Shape::Noop);
    let inner = ui.scope(|ui| {
        ui.set_min_size(Vec2::new(width, target_h));
        egui::Frame::new()
            .inner_margin(Margin {
                left: pad_x as i8,
                right: pad_x as i8,
                top: pad_top as i8,
                bottom: pad_bot as i8,
            })
            .show(ui, |ui| {
                ui.set_width((width - pad_x * 2.0).max(120.0));
                ui.set_min_height((target_h - pad_top - pad_bot).max(40.0));
                ui.with_layout(Layout::top_down(Align::Min), |ui| {
                    ui.spacing_mut().item_spacing.y = 2.0;
                    game_text(ui, title, title_size, 0.0, TEXT);
                    if !subtitle.is_empty() {
                        ui.add_space(-5.0);
                        ui.add(
                            egui::Label::new(
                                RichText::new(subtitle)
                                    .size(if compact { 13.5 } else { 14.5 })
                                    .color(SUBTEXT),
                            )
                            .wrap(),
                        );
                    }
                });
            });
    });

    let rect = inner.response.rect;
    // The same place as Play's banner, cropped to the horizon and quieter.
    let window = rect.size();
    ui.painter().set(bg_idx, scene_shapes(ui.ctx(), rect, radius, window, scene::H - 8.0, 200));
    ui.add_space(6.0);
}

/// A faint warm glow behind the sidebar.
pub(super) fn paint_sidebar_bg(painter: &egui::Painter, rect: Rect) {
    if rect.width() <= 1.0 || rect.height() <= 1.0 {
        return;
    }
    let p = painter.with_clip_rect(rect.intersect(painter.clip_rect()));
    let mut mesh = Mesh::default();
    add_radial_glow(
        &mut mesh,
        Pos2::new(rect.center().x - 8.0, rect.top() + 34.0),
        rect.width() * 0.72,
        78.0,
        rgba(FLARE, 0.09),
        rgba(FLARE_DEEP, 0.03),
        0.52,
        20,
    );
    p.add(Shape::mesh(mesh));
}

/// Paints the part of the scene that ends at its right edge and at `bottom`, `window` points large.
fn scene_shapes(
    ctx: &egui::Context,
    rect: Rect,
    radius: u8,
    window: Vec2,
    bottom: f32,
    light: u8,
) -> Shape {
    let fit = (scene::W / window.x).min(bottom / window.y).min(1.0);
    let window = window * fit;
    let uv = Rect::from_min_max(
        Pos2::new(1.0 - window.x / scene::W, (bottom - window.y) / scene::H),
        Pos2::new(1.0, bottom / scene::H),
    );
    let corners = CornerRadius::same(radius);
    Shape::Vec(vec![
        egui::epaint::RectShape::filled(rect, corners, Color32::from_gray(light))
            .with_texture(scene::texture(ctx), uv)
            .into(),
        Shape::rect_stroke(rect, corners, Stroke::new(1.0, EDGE), egui::StrokeKind::Inside),
    ])
}

fn add_radial_glow(
    mesh: &mut Mesh,
    center: Pos2,
    rx: f32,
    ry: f32,
    inner: Color32,
    mid: Color32,
    mid_stop: f32,
    steps: usize,
) {
    let center_idx = mesh.vertices.len() as u32;
    mesh.vertices.push(Vertex { pos: center, uv: WHITE_UV, color: inner });
    let ring1 = mesh.vertices.len() as u32;
    for i in 0..steps {
        let a = std::f32::consts::TAU * (i as f32) / (steps as f32);
        let (s, c) = a.sin_cos();
        mesh.vertices.push(Vertex {
            pos: Pos2::new(center.x + c * rx * mid_stop, center.y + s * ry * mid_stop),
            uv: WHITE_UV,
            color: mid,
        });
    }
    let ring2 = mesh.vertices.len() as u32;
    for i in 0..steps {
        let a = std::f32::consts::TAU * (i as f32) / (steps as f32);
        let (s, c) = a.sin_cos();
        mesh.vertices.push(Vertex {
            pos: Pos2::new(center.x + c * rx, center.y + s * ry),
            uv: WHITE_UV,
            color: Color32::TRANSPARENT,
        });
    }
    for i in 0..steps {
        let next = (i + 1) % steps;
        let m0 = ring1 + i as u32;
        let m1 = ring1 + next as u32;
        let o0 = ring2 + i as u32;
        let o1 = ring2 + next as u32;
        mesh.indices.extend_from_slice(&[center_idx, m0, m1]);
        mesh.indices.extend_from_slice(&[m0, o0, o1, m0, o1, m1]);
    }
}

fn rgba(c: Color32, alpha: f32) -> Color32 {
    let a = (alpha.clamp(0.0, 1.0) * 255.0).round() as u8;
    Color32::from_rgba_unmultiplied(c.r(), c.g(), c.b(), a)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn hero_fits_default_and_compact_widths_without_overflow() {
        let ctx = egui::Context::default();
        style(&ctx);
        for (width, max_h) in [(708.0_f32, 175.0_f32), (528.0_f32, 165.0_f32)] {
            let raw = egui::RawInput {
                screen_rect: Some(Rect::from_min_size(Pos2::ZERO, Vec2::new(width + 80.0, 400.0))),
                ..Default::default()
            };
            let mut hero_rect = Rect::NOTHING;
            let mut shapes = Vec::new();
            for _ in 0..2 {
                let mut out = ctx.run_ui(raw.clone(), |ui| {
                    egui::CentralPanel::default().show(ui, |ui| {
                        page_body(ui, |ui| {
                            let start = ui.cursor().top();
                            hero(
                                ui,
                                "Play GameCube",
                                "Open a room with a partner or run solo with zero added delay.",
                                |ui| {
                                    pill(ui, "Disc ready · rev 1", GOOD);
                                    let _ = ui.small_button("Controls");
                                },
                            );
                            hero_rect = Rect::from_min_max(
                                Pos2::new(40.0, start),
                                Pos2::new(40.0 + width, ui.cursor().top()),
                            );
                        });
                    });
                });
                out.textures_delta.clear();
                shapes = out.shapes;
            }
            assert!(
                hero_rect.height() >= 94.0 && hero_rect.height() <= max_h,
                "unexpected hero height at width {width}: {}",
                hero_rect.height()
            );
            fn check_text(shape: &egui::epaint::Shape, limit_x: f32) {
                match shape {
                    egui::epaint::Shape::Text(t) => {
                        let r = t.galley.rect.translate(t.pos.to_vec2());
                        assert!(r.right() <= limit_x, "hero text overflowed: {r:?} > {limit_x}");
                    }
                    egui::epaint::Shape::Vec(v) => v.iter().for_each(|s| check_text(s, limit_x)),
                    _ => {}
                }
            }
            for clipped in &shapes {
                check_text(&clipped.shape, 40.0 + width + 1.0);
            }
        }
    }
}
