//! Original procedural space backdrops, hero banners, and slim page headers.

use eframe::egui::epaint::{Mesh, Shape, Vertex, WHITE_UV};

use super::*;

/// A page-wide hero band with original starfield, orange-to-gold horizon limb and twin engine
/// light trails behind the Podrace Menu title and a bottom-aligned slot for small controls/links.
#[allow(dead_code)] // Called by play/pc_page/room once merged; exercised by previews now.
pub(super) fn hero(ui: &mut egui::Ui, title: &str, subtitle: &str, add: impl FnOnce(&mut egui::Ui)) {
    let width = ui.available_width();
    let compact = width < 600.0;
    let target_h = if compact { 122.0 } else { 144.0 };
    let pad_x = if compact { 20.0 } else { 24.0 };
    let pad_top = if compact { 12.0 } else { 15.0 };
    let pad_bot = if compact { 12.0 } else { 14.0 };
    let title_size = if compact { 36.0 } else { 44.0 };
    let flush = (ui.cursor().left() - ui.clip_rect().left()).abs() < 2.0;
    let radius = if flush { 0.0 } else { 12.0 };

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
    let shapes = build_hero_shapes(rect, radius, flush);
    ui.painter().set(bg_idx, Shape::Vec(shapes));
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
    let radius = 10.0;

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
    let shapes = build_slim_shapes(rect, radius);
    ui.painter().set(bg_idx, Shape::Vec(shapes));
    ui.add_space(6.0);
}

/// Quiet deep-space starfield and faint warm top glow behind the sidebar.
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

    for i in 0..26u32 {
        let u = halton(i + 7, 2);
        let v = frac((i as f32 + 1.0) * 0.618_034 + hash01(i ^ 0x51a7) * 0.17);
        let x = rect.left() + 8.0 + u * (rect.width() - 16.0);
        let y = rect.top() + 8.0 + v * (rect.height() - 16.0);
        let size_r = hash01(i * 19 + 3);
        let radius = 0.55 + size_r * 0.65;
        let alpha = 0.08 + hash01(i * 31 + 11) * 0.18;
        let tint = star_tint(hash01(i * 43 + 5));
        p.circle_filled(Pos2::new(x, y), radius, rgba(tint, alpha));
    }
}

/// Very subtle starfield peeking out behind cards on the main space canvas.
pub(super) fn paint_canvas_bg(painter: &egui::Painter, rect: Rect) {
    if rect.width() <= 1.0 || rect.height() <= 1.0 {
        return;
    }
    let p = painter.with_clip_rect(rect.intersect(painter.clip_rect()));
    for i in 0..38u32 {
        let u = halton(i + 13, 3);
        let v = frac((i as f32 + 1.0) * 0.754_877 + hash01(i ^ 0x2c9b) * 0.21);
        let x = rect.left() + 10.0 + u * (rect.width() - 20.0);
        let y = rect.top() + 10.0 + v * (rect.height() - 20.0);
        let radius = 0.55 + hash01(i * 23 + 7) * 0.75;
        let alpha = 0.07 + hash01(i * 37 + 17) * 0.14;
        let tint = star_tint(hash01(i * 53 + 2));
        p.circle_filled(Pos2::new(x, y), radius, rgba(tint, alpha));
    }
}

fn build_hero_shapes(rect: Rect, radius: f32, flush: bool) -> Vec<Shape> {
    let mut shapes = Vec::with_capacity(128);
    let w = rect.width();
    let h = rect.height();
    if w <= 2.0 || h <= 2.0 {
        return shapes;
    }
    let pt = |u: f32, v: f32| Pos2::new(rect.left() + u * w, rect.top() + v * h);

    // 1. Deep space sky gradient mesh (3x3 grid: obsidian left, warm dusk bottom-right).
    let mut mesh = Mesh::default();
    let cols_u = [0.0, 0.50, 1.0];
    let rows_v = [0.0, 0.56, 1.0];
    let sky = [
        [
            Color32::from_rgb(0x04, 0x05, 0x09),
            Color32::from_rgb(0x07, 0x09, 0x12),
            Color32::from_rgb(0x0c, 0x0e, 0x18),
        ],
        [
            Color32::from_rgb(0x06, 0x07, 0x0d),
            Color32::from_rgb(0x13, 0x0d, 0x12),
            Color32::from_rgb(0x21, 0x12, 0x0e),
        ],
        [
            Color32::from_rgb(0x0a, 0x08, 0x0d),
            Color32::from_rgb(0x36, 0x15, 0x08),
            Color32::from_rgb(0x24, 0x10, 0x0a),
        ],
    ];
    add_grid_gradient(&mut mesh, rect, &cols_u, &rows_v, &sky);

    // Planet horizon curve peaking at u = 0.77, v = 0.83 and sweeping smoothly to the edges.
    let limb_v = |u: f32| 0.83 + 0.44 * (u - 0.77).powi(2);

    // 2. Solar horizon bloom behind the planet limb.
    let sun = pt(0.77, 0.83);
    add_radial_glow(
        &mut mesh,
        sun,
        w * 0.44,
        h * 1.18,
        rgba(Color32::from_rgb(0xd4, 0x45, 0x0c), 0.36),
        rgba(Color32::from_rgb(0x8a, 0x24, 0x06), 0.14),
        0.48,
        28,
    );
    add_radial_glow(
        &mut mesh,
        sun,
        w * 0.24,
        h * 0.68,
        rgba(FLARE, 0.64),
        rgba(Color32::from_rgb(0xe8, 0x51, 0x0c), 0.26),
        0.48,
        26,
    );
    add_radial_glow(
        &mut mesh,
        sun,
        w * 0.11,
        h * 0.30,
        rgba(Color32::from_rgb(0xff, 0xf4, 0xc8), 0.92),
        rgba(ACCENT, 0.50),
        0.46,
        24,
    );
    clip_mesh_to_rect(&mut mesh, rect);
    shapes.push(Shape::mesh(mesh));

    // 3. Deterministic multi-depth starfield above the planet limb.
    for i in 0..86u32 {
        let u = halton(i + 1, 2);
        let v = frac((i as f32 + 1.0) * 0.618_034 + hash01(i * 17 + 9) * 0.19);
        if u < 0.015 || u > 0.985 || v < 0.04 || v > limb_v(u) - 0.03 {
            continue;
        }
        let pos = pt(u, v);
        let dx = (u - 0.77) * (w / h.max(1.0));
        let dy = v - 0.83;
        let sun_dist = (dx * dx + dy * dy).sqrt();
        let glare_dim = ((sun_dist - 0.16) / 0.32).clamp(0.18, 1.0);
        let tier = hash01(i * 29 + 5);
        let tint = star_tint(hash01(i * 47 + 13));

        if tier > 0.91 && u > 0.32 && v < 0.62 {
            // Hero sparkle star with delicate halo and 4-point glint.
            let r = 1.45 + (tier - 0.91) * 4.5;
            let a = (0.86 * glare_dim).clamp(0.2, 0.95);
            shapes.push(Shape::circle_filled(pos, r * 2.8, rgba(tint, a * 0.14)));
            let arm_h = r * 4.0;
            let arm_v = r * 3.0;
            let cross = Stroke::new(0.8, rgba(tint, a * 0.42));
            shapes.push(Shape::line_segment(
                [Pos2::new(pos.x - arm_h, pos.y), Pos2::new(pos.x + arm_h, pos.y)],
                cross,
            ));
            shapes.push(Shape::line_segment(
                [Pos2::new(pos.x, pos.y - arm_v), Pos2::new(pos.x, pos.y + arm_v)],
                cross,
            ));
            shapes.push(Shape::circle_filled(pos, r, rgba(Color32::WHITE, a)));
        } else if tier > 0.64 {
            let r = 0.95 + (tier - 0.64) * 1.55;
            let a = (0.48 + hash01(i * 59 + 3) * 0.34) * glare_dim;
            shapes.push(Shape::circle_filled(pos, r, rgba(tint, a)));
        } else {
            let r = 0.58 + tier * 0.52;
            let a = (0.20 + hash01(i * 71 + 1) * 0.28) * glare_dim;
            shapes.push(Shape::circle_filled(pos, r, rgba(tint, a)));
        }
    }

    // 4. Planet body silhouette, atmospheric halo, incandescent rim, anamorphic streak, and racing
    //    twin engine light trails in one compact mesh.
    let mut fg = Mesh::default();

    // Soft orange atmospheric band clinging just above the limb.
    add_limb_band(
        &mut fg,
        rect,
        limb_v,
        40,
        -16.0,
        0.5,
        |_| Color32::TRANSPARENT,
        |u| {
            let k = limb_heat(u);
            rgba(lerp_rgb(FLARE_DEEP, FLARE, k), 0.08 + 0.54 * k)
        },
    );

    // Dark planetary silhouette below the limb so the solar flare rises from behind it.
    add_limb_body(&mut fg, rect, limb_v, 40);

    // Feathered illuminated gold-white crescent along the planet horizon (zero jagged edges).
    add_limb_band(
        &mut fg,
        rect,
        limb_v,
        44,
        -3.2,
        0.0,
        |_| Color32::TRANSPARENT,
        |u| {
            let k = limb_heat(u);
            rgba(lerp_rgb(FLARE, Color32::from_rgb(0xff, 0xf7, 0xd4), k), 0.12 + 0.86 * k)
        },
    );
    add_limb_band(
        &mut fg,
        rect,
        limb_v,
        44,
        0.0,
        2.2,
        |u| {
            let k = limb_heat(u);
            rgba(lerp_rgb(FLARE, Color32::from_rgb(0xff, 0xf7, 0xd4), k), 0.12 + 0.86 * k)
        },
        |_| Color32::TRANSPARENT,
    );

    // Sleek horizontal anamorphic lens flare right on the solar crest.
    add_flare_streak(
        &mut fg,
        Pos2::new(sun.x, sun.y - 0.5),
        w * 0.24,
        w * 0.20,
        3.2,
        rgba(Color32::from_rgb(0xff, 0xf6, 0xd4), 0.74),
        rgba(ACCENT, 0.28),
    );

    // 5. Original racing motif: silky feathered twin engine light trails arcing cleanly from the
    //    horizon sweep up across the right sky (no craft hull or logo).
    let trail_a = [
        pt(0.54, 0.86),
        pt(0.71, 0.72),
        pt(0.86, 0.51),
        pt(0.958, 0.24),
    ];
    let trail_b = [
        pt(0.575, 0.88),
        pt(0.745, 0.76),
        pt(0.885, 0.58),
        pt(0.974, 0.355),
    ];
    for (curve, scale) in [(trail_a, 1.0_f32), (trail_b, 0.90_f32)] {
        // Soft wide amber-orange plasma wake, feathered smoothly to transparent at both edges.
        add_feathered_bezier_ribbon(
            &mut fg,
            curve,
            30,
            |t| (2.5 + 11.5 * t.powf(1.3)) * scale,
            |t| {
                let fade_in = (t / 0.20).min(1.0);
                let fade_tip = (1.0 - ((t - 0.94) / 0.06).max(0.0)).clamp(0.0, 1.0);
                let col = lerp_rgb(FLARE_DEEP, FLARE, t.powf(0.8));
                rgba(col, 0.46 * fade_in * (0.30 + 0.70 * t) * (0.35 + 0.65 * fade_tip))
            },
        );
        // Luminous gold-white core beam, also edge-feathered so diagonal curves stay silky-smooth.
        add_feathered_bezier_ribbon(
            &mut fg,
            curve,
            30,
            |t| (1.1 + 3.1 * t.powf(1.1)) * scale,
            |t| {
                let fade_in = (t / 0.14).min(1.0);
                let col = lerp_rgb(FLARE, Color32::from_rgb(0xff, 0xf6, 0xd0), t.powf(1.3));
                rgba(col, 0.96 * fade_in * (0.25 + 0.75 * t))
            },
        );
        // Leading engine point-flare at the forward tip of each trail.
        let tip = curve[3];
        add_radial_glow(
            &mut fg,
            tip,
            15.0 * scale,
            9.5 * scale,
            rgba(Color32::from_rgb(0xff, 0xf8, 0xdd), 0.94),
            rgba(ACCENT, 0.38),
            0.40,
            18,
        );
    }

    // Subtle faint third speed-echo line higher in the right sky for depth.
    let echo = [
        pt(0.64, 0.77),
        pt(0.77, 0.62),
        pt(0.88, 0.42),
        pt(0.94, 0.16),
    ];
    add_feathered_bezier_ribbon(
        &mut fg,
        echo,
        22,
        |t| 0.9 + 1.8 * t,
        |t| {
            let env = (t / 0.25).min(1.0) * (1.0 - t).powf(0.7);
            rgba(ACCENT_LIGHT, 0.24 * env)
        },
    );

    // 6. Left readability scrim so title & subtitle stay razor-sharp even on narrow windows.
    let scrim_w = (w * 0.58).min(440.0);
    add_horizontal_gradient(
        &mut fg,
        Rect::from_min_max(rect.min, Pos2::new(rect.left() + scrim_w, rect.bottom())),
        rgba(Color32::from_rgb(0x05, 0x06, 0x0b), 0.58),
        Color32::TRANSPARENT,
    );

    // 7. Clip foreground geometry strictly to the banner rect, then mask rounded corners.
    clip_mesh_to_rect(&mut fg, rect);
    if radius > 0.0 {
        add_rounded_corner_masks(&mut fg, rect, radius, BG);
    }
    shapes.push(Shape::mesh(fg));

    // Crisp outer border (or bottom hairline when flush).
    if flush {
        shapes.push(Shape::hline(rect.x_range(), rect.bottom() - 0.5, Stroke::new(1.0, EDGE)));
    } else {
        shapes.push(Shape::rect_stroke(
            rect,
            CornerRadius::same(radius as u8),
            Stroke::new(1.0, EDGE),
            egui::StrokeKind::Inside,
        ));
    }

    shapes
}

fn build_slim_shapes(rect: Rect, radius: f32) -> Vec<Shape> {
    let mut shapes = Vec::with_capacity(48);
    let w = rect.width();
    let h = rect.height();
    if w <= 2.0 || h <= 2.0 {
        return shapes;
    }
    let pt = |u: f32, v: f32| Pos2::new(rect.left() + u * w, rect.top() + v * h);

    let mut mesh = Mesh::default();
    let cols_u = [0.0, 0.58, 1.0];
    let rows_v = [0.0, 1.0];
    let sky = [
        [
            Color32::from_rgb(0x08, 0x09, 0x0f),
            Color32::from_rgb(0x0c, 0x0e, 0x17),
            Color32::from_rgb(0x16, 0x10, 0x14),
        ],
        [
            Color32::from_rgb(0x0d, 0x0f, 0x17),
            Color32::from_rgb(0x16, 0x12, 0x17),
            Color32::from_rgb(0x2a, 0x15, 0x0d),
        ],
    ];
    add_grid_gradient(&mut mesh, rect, &cols_u, &rows_v, &sky);

    // Restrained warm solar horizon glow tucked into the lower-right corner.
    let flare = pt(0.88, 1.04);
    add_radial_glow(
        &mut mesh,
        flare,
        w * 0.36,
        h * 1.15,
        rgba(FLARE, 0.36),
        rgba(FLARE_DEEP, 0.12),
        0.50,
        24,
    );
    add_radial_glow(
        &mut mesh,
        flare,
        w * 0.15,
        h * 0.52,
        rgba(ACCENT, 0.52),
        rgba(FLARE, 0.18),
        0.48,
        20,
    );
    clip_mesh_to_rect(&mut mesh, rect);
    shapes.push(Shape::mesh(mesh));

    // Quiet starfield mostly on the right half so text stays spotless.
    for i in 0..32u32 {
        let u = halton(i + 5, 2);
        let v = frac((i as f32 + 1.0) * 0.618_034 + hash01(i * 13 + 7) * 0.23);
        if u < 0.04 || u > 0.97 || v < 0.10 || v > 0.88 {
            continue;
        }
        let left_fade = ((u - 0.18) / 0.35).clamp(0.25, 1.0);
        let r = 0.55 + hash01(i * 29 + 1) * 0.85;
        let a = (0.18 + hash01(i * 41 + 9) * 0.38) * left_fade;
        let tint = star_tint(hash01(i * 53 + 3));
        shapes.push(Shape::circle_filled(pt(u, v), r, rgba(tint, a)));
    }

    // Sleek gold-to-orange horizon hairline accent tapering smoothly before the rounded corners.
    let mut accent = Mesh::default();
    let y_top = rect.bottom() - 2.0;
    let y_bot = rect.bottom();
    let stops = [
        (0.0, Color32::TRANSPARENT),
        (0.32, rgba(FLARE_DEEP, 0.14)),
        (0.68, rgba(FLARE, 0.52)),
        (0.86, rgba(ACCENT, 0.88)),
        (0.96, rgba(FLARE, 0.34)),
        (1.0, rgba(FLARE_DEEP, 0.06)),
    ];
    add_horizontal_stops(&mut accent, rect.left(), w, y_top, y_bot, &stops);
    // Gentle left readability veil so multi-line subtitles remain spotless.
    add_horizontal_gradient(
        &mut accent,
        Rect::from_min_max(rect.min, Pos2::new(rect.left() + (w * 0.52).min(360.0), rect.bottom())),
        rgba(Color32::from_rgb(0x06, 0x07, 0x0c), 0.34),
        Color32::TRANSPARENT,
    );
    clip_mesh_to_rect(&mut accent, rect);
    add_rounded_corner_masks(&mut accent, rect, radius, BG);
    shapes.push(Shape::mesh(accent));

    shapes.push(Shape::rect_stroke(
        rect,
        CornerRadius::same(radius as u8),
        Stroke::new(1.0, EDGE),
        egui::StrokeKind::Inside,
    ));

    shapes
}

fn limb_heat(u: f32) -> f32 {
    let d = (u - 0.77) / 0.29;
    (-d * d).exp()
}

fn add_grid_gradient<const R: usize, const C: usize>(
    mesh: &mut Mesh,
    rect: Rect,
    cols_u: &[f32; C],
    rows_v: &[f32; R],
    colors: &[[Color32; C]; R],
) {
    let base = mesh.vertices.len() as u32;
    for r in 0..R {
        let y = rect.top() + rows_v[r] * rect.height();
        for c in 0..C {
            let x = rect.left() + cols_u[c] * rect.width();
            mesh.vertices.push(Vertex {
                pos: Pos2::new(x, y),
                uv: WHITE_UV,
                color: colors[r][c],
            });
        }
    }
    for r in 0..(R - 1) {
        for c in 0..(C - 1) {
            let i00 = base + (r * C + c) as u32;
            let i10 = i00 + 1;
            let i01 = base + ((r + 1) * C + c) as u32;
            let i11 = i01 + 1;
            mesh.indices.extend_from_slice(&[i00, i10, i11, i00, i11, i01]);
        }
    }
}

fn add_horizontal_gradient(mesh: &mut Mesh, rect: Rect, left: Color32, right: Color32) {
    let base = mesh.vertices.len() as u32;
    mesh.vertices.extend_from_slice(&[
        Vertex { pos: rect.left_top(), uv: WHITE_UV, color: left },
        Vertex { pos: rect.right_top(), uv: WHITE_UV, color: right },
        Vertex { pos: rect.right_bottom(), uv: WHITE_UV, color: right },
        Vertex { pos: rect.left_bottom(), uv: WHITE_UV, color: left },
    ]);
    mesh.indices
        .extend_from_slice(&[base, base + 1, base + 2, base, base + 2, base + 3]);
}

fn add_horizontal_stops(
    mesh: &mut Mesh,
    x0: f32,
    w: f32,
    y_top: f32,
    y_bot: f32,
    stops: &[(f32, Color32)],
) {
    let base = mesh.vertices.len() as u32;
    for &(u, color) in stops {
        let x = x0 + u * w;
        mesh.vertices.push(Vertex { pos: Pos2::new(x, y_top), uv: WHITE_UV, color });
        mesh.vertices.push(Vertex { pos: Pos2::new(x, y_bot), uv: WHITE_UV, color });
    }
    for i in 0..stops.len().saturating_sub(1) {
        let a = base + (i * 2) as u32;
        mesh.indices
            .extend_from_slice(&[a, a + 2, a + 3, a, a + 3, a + 1]);
    }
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

fn add_flare_streak(
    mesh: &mut Mesh,
    center: Pos2,
    left_len: f32,
    right_len: f32,
    half_h: f32,
    core: Color32,
    mid: Color32,
) {
    let base = mesh.vertices.len() as u32;
    let xs = [
        (center.x - left_len, 0.2, Color32::TRANSPARENT),
        (center.x - left_len * 0.35, half_h * 0.55, mid),
        (center.x, half_h, core),
        (center.x + right_len * 0.35, half_h * 0.55, mid),
        (center.x + right_len, 0.2, Color32::TRANSPARENT),
    ];
    for (x, hh, c) in xs {
        mesh.vertices.push(Vertex {
            pos: Pos2::new(x, center.y - hh),
            uv: WHITE_UV,
            color: Color32::TRANSPARENT,
        });
        mesh.vertices.push(Vertex {
            pos: Pos2::new(x, center.y),
            uv: WHITE_UV,
            color: c,
        });
        mesh.vertices.push(Vertex {
            pos: Pos2::new(x, center.y + hh),
            uv: WHITE_UV,
            color: Color32::TRANSPARENT,
        });
    }
    for i in 0..4u32 {
        let a = base + i * 3;
        let b = a + 3;
        mesh.indices.extend_from_slice(&[
            a, b, b + 1, a, b + 1, a + 1,
            a + 1, b + 1, b + 2, a + 1, b + 2, a + 2,
        ]);
    }
}

fn add_limb_body(mesh: &mut Mesh, rect: Rect, limb_v: impl Fn(f32) -> f32, steps: usize) {
    let base = mesh.vertices.len() as u32;
    let w = rect.width();
    let h = rect.height();
    for i in 0..=steps {
        let u = i as f32 / steps as f32;
        let x = rect.left() + u * w;
        let y_limb = (rect.top() + limb_v(u) * h).min(rect.bottom() + 2.0);
        let heat = limb_heat(u);
        let top_col = lerp_rgb(
            Color32::from_rgb(0x07, 0x07, 0x0c),
            Color32::from_rgb(0x21, 0x0f, 0x08),
            heat,
        );
        mesh.vertices.push(Vertex {
            pos: Pos2::new(x, y_limb),
            uv: WHITE_UV,
            color: top_col,
        });
        mesh.vertices.push(Vertex {
            pos: Pos2::new(x, rect.bottom() + 1.0),
            uv: WHITE_UV,
            color: Color32::from_rgb(0x06, 0x06, 0x0a),
        });
    }
    for i in 0..steps {
        let a = base + (i * 2) as u32;
        mesh.indices
            .extend_from_slice(&[a, a + 2, a + 3, a, a + 3, a + 1]);
    }
}

fn add_limb_band(
    mesh: &mut Mesh,
    rect: Rect,
    limb_v: impl Fn(f32) -> f32,
    steps: usize,
    offset_top: f32,
    offset_bot: f32,
    color_top: impl Fn(f32) -> Color32,
    color_bot: impl Fn(f32) -> Color32,
) {
    let base = mesh.vertices.len() as u32;
    let w = rect.width();
    let h = rect.height();
    for i in 0..=steps {
        let u = i as f32 / steps as f32;
        let x = rect.left() + u * w;
        let y = rect.top() + limb_v(u) * h;
        mesh.vertices.push(Vertex {
            pos: Pos2::new(x, y + offset_top),
            uv: WHITE_UV,
            color: color_top(u),
        });
        mesh.vertices.push(Vertex {
            pos: Pos2::new(x, y + offset_bot),
            uv: WHITE_UV,
            color: color_bot(u),
        });
    }
    for i in 0..steps {
        let a = base + (i * 2) as u32;
        mesh.indices
            .extend_from_slice(&[a, a + 2, a + 3, a, a + 3, a + 1]);
    }
}

/// A 3-column Bezier ribbon (transparent outer edges, luminous spine) so diagonal light trails
/// anti-alias smoothly at any scale without stair-stepping.
fn add_feathered_bezier_ribbon(
    mesh: &mut Mesh,
    p: [Pos2; 4],
    steps: usize,
    half_width: impl Fn(f32) -> f32,
    color: impl Fn(f32) -> Color32,
) {
    let base = mesh.vertices.len() as u32;
    for i in 0..=steps {
        let t = i as f32 / steps as f32;
        let pos = cubic_bezier(p, t);
        let tan = cubic_bezier_tangent(p, t);
        let len = tan.length().max(1e-4);
        let normal = Vec2::new(-tan.y / len, tan.x / len);
        let hw = half_width(t);
        let c = color(t);
        mesh.vertices.push(Vertex {
            pos: pos - normal * hw,
            uv: WHITE_UV,
            color: Color32::TRANSPARENT,
        });
        mesh.vertices.push(Vertex { pos, uv: WHITE_UV, color: c });
        mesh.vertices.push(Vertex {
            pos: pos + normal * hw,
            uv: WHITE_UV,
            color: Color32::TRANSPARENT,
        });
    }
    for i in 0..steps {
        let a = base + (i * 3) as u32;
        let b = a + 3;
        mesh.indices.extend_from_slice(&[
            a, b, b + 1, a, b + 1, a + 1,
            a + 1, b + 1, b + 2, a + 1, b + 2, a + 2,
        ]);
    }
}

/// Clips every triangle in `mesh` to `rect` with linear color interpolation so radial glows and
/// curved strips stay strictly inside the banner even when placed in a shared painter slot.
fn clip_mesh_to_rect(mesh: &mut Mesh, rect: Rect) {
    let old_v = std::mem::take(&mut mesh.vertices);
    let old_i = std::mem::take(&mut mesh.indices);
    let mut poly = Vec::with_capacity(8);
    let mut next = Vec::with_capacity(8);
    for tri in old_i.chunks_exact(3) {
        poly.clear();
        poly.push(old_v[tri[0] as usize]);
        poly.push(old_v[tri[1] as usize]);
        poly.push(old_v[tri[2] as usize]);
        for edge in 0..4 {
            next.clear();
            if poly.is_empty() {
                break;
            }
            let n = poly.len();
            for j in 0..n {
                let a = poly[j];
                let b = poly[(j + 1) % n];
                let da = signed_dist(a.pos, rect, edge);
                let db = signed_dist(b.pos, rect, edge);
                if da >= 0.0 {
                    next.push(a);
                }
                if (da >= 0.0) != (db >= 0.0) {
                    let t = da / (da - db);
                    next.push(lerp_vertex(a, b, t));
                }
            }
            std::mem::swap(&mut poly, &mut next);
        }
        if poly.len() < 3 {
            continue;
        }
        let base = mesh.vertices.len() as u32;
        mesh.vertices.extend_from_slice(&poly);
        for k in 1..(poly.len() - 1) as u32 {
            mesh.indices.extend_from_slice(&[base, base + k, base + k + 1]);
        }
    }
}

fn signed_dist(p: Pos2, rect: Rect, edge: u8) -> f32 {
    match edge {
        0 => p.x - rect.left(),
        1 => rect.right() - p.x,
        2 => p.y - rect.top(),
        _ => rect.bottom() - p.y,
    }
}

fn lerp_vertex(a: Vertex, b: Vertex, t: f32) -> Vertex {
    let t = t.clamp(0.0, 1.0);
    let ch = |x: u8, y: u8| (x as f32 + (y as f32 - x as f32) * t).round().clamp(0.0, 255.0) as u8;
    Vertex {
        pos: Pos2::new(a.pos.x + (b.pos.x - a.pos.x) * t, a.pos.y + (b.pos.y - a.pos.y) * t),
        uv: WHITE_UV,
        color: Color32::from_rgba_premultiplied(
            ch(a.color.r(), b.color.r()),
            ch(a.color.g(), b.color.g()),
            ch(a.color.b(), b.color.b()),
            ch(a.color.a(), b.color.a()),
        ),
    }
}

/// Covers the 4 tiny triangular regions outside the rounded rectangle corners with `bg` so vertex
/// meshes stay inside the banner's rounded outline cleanly.
fn add_rounded_corner_masks(mesh: &mut Mesh, rect: Rect, radius: f32, bg: Color32) {
    let r = radius.min(rect.width() * 0.5).min(rect.height() * 0.5);
    let segs = 6usize;
    let corners = [
        (rect.left_top(), Pos2::new(rect.left() + r, rect.top() + r), std::f32::consts::PI, std::f32::consts::FRAC_PI_2 * 3.0),
        (rect.right_top(), Pos2::new(rect.right() - r, rect.top() + r), std::f32::consts::FRAC_PI_2 * 3.0, std::f32::consts::TAU),
        (rect.right_bottom(), Pos2::new(rect.right() - r, rect.bottom() - r), 0.0, std::f32::consts::FRAC_PI_2),
        (rect.left_bottom(), Pos2::new(rect.left() + r, rect.bottom() - r), std::f32::consts::FRAC_PI_2, std::f32::consts::PI),
    ];
    for (outer, center, a0, a1) in corners {
        let outer_idx = mesh.vertices.len() as u32;
        mesh.vertices.push(Vertex { pos: outer, uv: WHITE_UV, color: bg });
        let first_arc = mesh.vertices.len() as u32;
        for i in 0..=segs {
            let t = i as f32 / segs as f32;
            let a = a0 + (a1 - a0) * t;
            let (s, c) = a.sin_cos();
            mesh.vertices.push(Vertex {
                pos: Pos2::new(center.x + c * r, center.y + s * r),
                uv: WHITE_UV,
                color: bg,
            });
        }
        for i in 0..segs as u32 {
            mesh.indices
                .extend_from_slice(&[outer_idx, first_arc + i, first_arc + i + 1]);
        }
    }
}

fn cubic_bezier(p: [Pos2; 4], t: f32) -> Pos2 {
    let u = 1.0 - t;
    let u2 = u * u;
    let t2 = t * t;
    let x = u2 * u * p[0].x
        + 3.0 * u2 * t * p[1].x
        + 3.0 * u * t2 * p[2].x
        + t2 * t * p[3].x;
    let y = u2 * u * p[0].y
        + 3.0 * u2 * t * p[1].y
        + 3.0 * u * t2 * p[2].y
        + t2 * t * p[3].y;
    Pos2::new(x, y)
}

fn cubic_bezier_tangent(p: [Pos2; 4], t: f32) -> Vec2 {
    let u = 1.0 - t;
    let dx = 3.0 * u * u * (p[1].x - p[0].x)
        + 6.0 * u * t * (p[2].x - p[1].x)
        + 3.0 * t * t * (p[3].x - p[2].x);
    let dy = 3.0 * u * u * (p[1].y - p[0].y)
        + 6.0 * u * t * (p[2].y - p[1].y)
        + 3.0 * t * t * (p[3].y - p[2].y);
    Vec2::new(dx, dy)
}

fn star_tint(t: f32) -> Color32 {
    if t < 0.50 {
        Color32::from_rgb(0xdc, 0xe7, 0xff)
    } else if t < 0.82 {
        Color32::from_rgb(0xff, 0xf2, 0xd8)
    } else {
        Color32::from_rgb(0xff, 0xd8, 0x9c)
    }
}

fn rgba(c: Color32, alpha: f32) -> Color32 {
    let a = (alpha.clamp(0.0, 1.0) * 255.0).round() as u8;
    Color32::from_rgba_unmultiplied(c.r(), c.g(), c.b(), a)
}

fn lerp_rgb(a: Color32, b: Color32, t: f32) -> Color32 {
    let t = t.clamp(0.0, 1.0);
    let ch = |x: u8, y: u8| (x as f32 + (y as f32 - x as f32) * t).round().clamp(0.0, 255.0) as u8;
    Color32::from_rgb(ch(a.r(), b.r()), ch(a.g(), b.g()), ch(a.b(), b.b()))
}

fn hash01(mut x: u32) -> f32 {
    x ^= x >> 16;
    x = x.wrapping_mul(0x7feb_352d);
    x ^= x >> 15;
    x = x.wrapping_mul(0x846c_a68b);
    x ^= x >> 16;
    (x as f32) / (u32::MAX as f32)
}

fn halton(mut index: u32, base: u32) -> f32 {
    let mut f = 1.0;
    let mut r = 0.0;
    while index > 0 {
        f /= base as f32;
        r += f * (index % base) as f32;
        index /= base;
    }
    r
}

fn frac(x: f32) -> f32 {
    x - x.floor()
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
                hero_rect.height() >= 118.0 && hero_rect.height() <= max_h,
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
