//! Layout tests and preview renders.

use super::*;

#[test]
fn network_card_wraps_dropout_caveats_inside_card() {
    let ctx = egui::Context::default();
    style(&ctx);
    let mut settings = settings::Settings::default();
    let raw = egui::RawInput {
        screen_rect: Some(Rect::from_min_size(Pos2::ZERO, Vec2::new(820.0, 700.0))),
        ..Default::default()
    };
    let mut shapes = Vec::new();
    for _ in 0..2 {
        let mut out = ctx.run_ui(raw.clone(), |ui| {
            egui::CentralPanel::default().show(ui, |ui| {
                page_body(ui, |ui| {
                    network_settings_card(ui, &mut settings);
                });
            });
        });
        out.textures_delta.clear();
        shapes = out.shapes;
    }
    let mut label_rect = None;
    let mut caveat_rect = None;
    let mut caveat_rows = 0usize;
    let mut dual_label_rect = None;
    let mut dual_note_rect = None;
    fn visit(
        shape: &egui::epaint::Shape,
        label_rect: &mut Option<Rect>,
        caveat_rect: &mut Option<Rect>,
        caveat_rows: &mut usize,
        dual_label_rect: &mut Option<Rect>,
        dual_note_rect: &mut Option<Rect>,
    ) {
        match shape {
            egui::epaint::Shape::Text(t) => {
                let text = t.galley.text();
                let rect = t.galley.rect.translate(t.pos.to_vec2());
                if text == "Pause rollback on drop-out" {
                    *label_rect = Some(rect);
                } else if text.contains("Caveats:") {
                    *caveat_rect = Some(rect);
                    *caveat_rows = t.galley.rows.len();
                } else if text == "Dual core" {
                    *dual_label_rect = Some(rect);
                } else if text.contains("Runs the GPU thread separately") {
                    *dual_note_rect = Some(rect);
                }
            }
            egui::epaint::Shape::Vec(v) => {
                for s in v {
                    visit(s, label_rect, caveat_rect, caveat_rows, dual_label_rect, dual_note_rect);
                }
            }
            _ => {}
        }
    }
    for clipped in &shapes {
        visit(
            &clipped.shape,
            &mut label_rect,
            &mut caveat_rect,
            &mut caveat_rows,
            &mut dual_label_rect,
            &mut dual_note_rect,
        );
    }
    let label = label_rect.expect("dropout label rendered");
    let caveat = caveat_rect.expect("dropout caveats rendered");
    let dual_label = dual_label_rect.expect("dual core label rendered");
    let dual_note = dual_note_rect.expect("dual core note rendered");
    assert!(
        label.width() <= 180.0,
        "label should fit in column 1: {label:?}"
    );
    assert!(
        caveat.left() > label.right(),
        "caveat should sit in column 2"
    );
    assert!(
        caveat.right() <= 820.0 - 40.0 - 20.0 + 1.0,
        "caveat overflowed card right edge: {caveat:?}"
    );
    assert!(caveat_rows >= 2, "caveat should wrap onto multiple lines");
    assert!(dual_note.left() > dual_label.right(), "dual core note should sit in column 2");
    assert!(
        dual_note.right() <= 820.0 - 40.0 - 20.0 + 1.0,
        "dual core note overflowed card right edge: {dual_note:?}"
    );
    let between_rows = dual_label.top() - caveat.bottom();
    assert!(
        between_rows >= 14.0,
        "dual core row sits too close to dropout description: {between_rows}px"
    );
}

#[test]
fn room_run_options_renders_host_and_greyed_out_guest_controls() {
    let ctx = egui::Context::default();
    style(&ctx);
    let host_codes = vec!["Nocuts Noships 3.9".to_string()];
    let run_case = |editable: bool, spectating: bool| {
        let mut spectator = spectating;
        let mut pause = true;
        let mut dual = true;
        let mut room_timer = true;
        let mut fast_loads = false;
        let raw = egui::RawInput {
            screen_rect: Some(Rect::from_min_size(Pos2::ZERO, Vec2::new(720.0, 360.0))),
            ..Default::default()
        };
        let mut shapes = Vec::new();
        for _ in 0..2 {
            let mut out = ctx.run_ui(raw.clone(), |ui| {
                egui::CentralPanel::default().show(ui, |ui| {
                    page_body(ui, |ui| {
                        card(ui, |ui| {
                            ui.set_width(ui.available_width());
                            room_run_options(
                                ui,
                                Some(&mut spectator),
                                &mut pause,
                                &mut dual,
                                &mut room_timer,
                                Some(&mut fast_loads),
                                editable,
                                true,
                                Some(&host_codes),
                            );
                        });
                    });
                });
            });
            out.textures_delta.clear();
            shapes = out.shapes;
        }
        let mut texts = Vec::new();
        fn collect(shape: &egui::epaint::Shape, texts: &mut Vec<(String, Rect)>) {
            match shape {
                egui::epaint::Shape::Text(t) => {
                    texts.push((
                        t.galley.text().to_string(),
                        t.galley.rect.translate(t.pos.to_vec2()),
                    ));
                }
                egui::epaint::Shape::Vec(v) => {
                    for s in v {
                        collect(s, texts);
                    }
                }
                _ => {}
            }
        }
        for clipped in &shapes {
            collect(&clipped.shape, &mut texts);
        }
        texts
    };

    let host_texts = run_case(true, false);
    let dropout = host_texts
        .iter()
        .find(|(t, _)| t == "Pause rollback on drop-out")
        .expect("host dropout checkbox")
        .1;
    let dual = host_texts
        .iter()
        .find(|(t, _)| t == "Dual core (experimental)")
        .expect("host dual core checkbox")
        .1;
    assert!(dual.top() >= dropout.bottom());
    let spectator = host_texts
        .iter()
        .find(|(t, _)| t == "Spectator mode")
        .expect("host spectator checkbox")
        .1;
    assert!(dropout.top() >= spectator.bottom());
    assert!(host_texts.iter().any(|(t, _)| t == "The host plays both slots while the guest watches."));
    assert!(host_texts.iter().any(|(t, _)| t == "Room timer"));
    assert!(host_texts.iter().any(|(t, _)| t == "Gecko codes: Nocuts Noships 3.9"));
    assert!(host_texts.iter().any(|(t, _)| t == "Manage"));

    let spectating = run_case(true, true);
    assert!(spectating.iter().any(|(t, _)| t == "Spectator mode has no rollback."));

    let guest_texts = run_case(false, false);
    assert!(guest_texts.iter().any(|(t, _)| t == "Spectator mode"));
    assert!(guest_texts.iter().any(|(t, _)| t == "Pauses rollback after a player drops out for 3 seconds."));
    assert!(guest_texts.iter().any(|(t, _)| t == "Room timer"));
    assert!(guest_texts
        .iter()
        .any(|(t, _)| t == "Shows an in-game timer that pauses during loads."));
    assert!(!guest_texts.iter().any(|(t, _)| t == "Manage"));
    for (_, rect) in &guest_texts {
        assert!(
            rect.right() <= 720.0 - 40.0 - 20.0 + 1.0,
            "guest room option overflowed card: {rect:?}"
        );
    }
}

#[test]
fn solo_card_renders_fast_loads_without_overflow() {
    let ctx = egui::Context::default();
    style(&ctx);
    for width in [600.0_f32, 780.0_f32] {
        let mut save_replays = true;
        let mut room_timer = false;
        let mut fast_loads = true;
        let raw = egui::RawInput {
            screen_rect: Some(Rect::from_min_size(Pos2::ZERO, Vec2::new(width, 260.0))),
            ..Default::default()
        };
        let mut shapes = Vec::new();
        for _ in 0..2 {
            let mut out = ctx.run_ui(raw.clone(), |ui| {
                egui::CentralPanel::default().show(ui, |ui| {
                    page_body(ui, |ui| {
                        let _ = solo_card_view(
                            ui,
                            None,
                            &mut save_replays,
                            &mut room_timer,
                            &mut fast_loads,
                        );
                    });
                });
            });
            out.textures_delta.clear();
            shapes = out.shapes;
        }
        let mut texts = Vec::new();
        fn collect(shape: &egui::epaint::Shape, texts: &mut Vec<(String, Rect)>) {
            match shape {
                egui::epaint::Shape::Text(t) => texts.push((
                    t.galley.text().to_string(),
                    t.galley.rect.translate(t.pos.to_vec2()),
                )),
                egui::epaint::Shape::Vec(v) => {
                    for s in v {
                        collect(s, texts);
                    }
                }
                _ => {}
            }
        }
        for clipped in &shapes {
            collect(&clipped.shape, &mut texts);
        }
        let start = texts
            .iter()
            .find(|(t, _)| t == "Start")
            .expect("Start button")
            .1;
        let fast = texts
            .iter()
            .find(|(t, _)| t == "Fast loads")
            .expect("Fast loads checkbox")
            .1;
        assert!(texts.iter().any(|(t, _)| t == "Save replays"));
        assert!(texts.iter().any(|(t, _)| t == "Room timer"));
        assert!(
            fast.right() < start.left(),
            "Fast loads overlapped Start button at width {width}: fast={fast:?} start={start:?}"
        );
        for (_, rect) in &texts {
            assert!(
                rect.right() <= width - 40.0 - 20.0 + 1.0,
                "solo card text overflowed at width {width}: {rect:?}"
            );
        }
    }
}

#[test]
fn resets_fold_between_runs() {
    let replay = |partner: &str, furthest: Option<i32>| replays::Replay {
        path: std::path::PathBuf::new(),
        meta: replays::Meta {
            partner: partner.into(),
            ..Default::default()
        },
        frames: 600,
        size: 1,
        progress: furthest.map(|furthest| replays::Progress {
            new_game: true,
            furthest,
        }),
    };
    let list = vec![
        replay("Alex", Some(2)),
        replay("Alex", Some(-1)),
        replay("Sam", Some(0)),
        replay("Sam", Some(40)),
        replay("Sam", None),
        replay("Sam", Some(5)),
    ];
    let rows: Vec<Vec<usize>> = replay_rows(&list)
        .into_iter()
        .map(|row| match row {
            ReplayRow::Run(index) => vec![index],
            ReplayRow::Resets(indices) => indices.into_iter().map(|i| i + 100).collect(),
        })
        .collect();
    assert_eq!(rows, vec![vec![100, 101], vec![102], vec![3], vec![4], vec![105]]);
}

#[test]
fn replay_card_renders_full_run_metadata_without_overflow() {
    let ctx = egui::Context::default();
    style(&ctx);
    let replay = replays::Replay {
        path: std::path::PathBuf::from("/tmp/2026-12-07_012000.podrace"),
        meta: replays::Meta {
            version: "0.5.0".into(),
            link_compat: Some(35),
            started: 1_796_606_400,
            partner: "Alex".into(),
            codes: true,
            dual_core: true,
            ..Default::default()
        },
        frames: 60 * (24 * 60 + 18),
        size: 214 * 1024,
        progress: None,
    };
    let raw = egui::RawInput {
        screen_rect: Some(Rect::from_min_size(Pos2::ZERO, Vec2::new(760.0, 260.0))),
        ..Default::default()
    };
    let mut shapes = Vec::new();
    for _ in 0..2 {
        let mut out = ctx.run_ui(raw.clone(), |ui| {
            egui::CentralPanel::default().show(ui, |ui| {
                page_body(ui, |ui| {
                    let _ = replay_card(ui, &replay, true, true, false);
                });
            });
        });
        out.textures_delta.clear();
        shapes = out.shapes;
    }
    let mut texts = Vec::new();
    fn collect(shape: &egui::epaint::Shape, texts: &mut Vec<(String, Rect)>) {
        match shape {
            egui::epaint::Shape::Text(t) => texts.push((
                t.galley.text().to_string(),
                t.galley.rect.translate(t.pos.to_vec2()),
            )),
            egui::epaint::Shape::Vec(v) => {
                for s in v {
                    collect(s, texts);
                }
            }
            _ => {}
        }
    }
    for clipped in &shapes {
        collect(&clipped.shape, &mut texts);
    }
    assert!(texts.iter().any(|(t, _)| t == "With Alex"));
    assert!(texts.iter().any(|(t, _)| t == "Watch"));
    assert!(texts
        .iter()
        .any(|(t, _)| t.contains("24:18") && t.contains("214 KB") && t.contains("Dual core")));
    for (_, rect) in &texts {
        assert!(
            rect.right() <= 760.0 - 40.0 - 20.0 + 1.0,
            "replay card text overflowed: {rect:?}"
        );
    }
}

pub(super) fn rasterize_egui(
    width: u32,
    height: u32,
    mut draw: impl FnMut(&mut egui::Ui),
) -> image::RgbaImage {
    use std::collections::HashMap;
    use egui::epaint::{ImageData, Primitive, TextureId};

    let ctx = egui::Context::default();
    style(&ctx);
    let raw = egui::RawInput {
        screen_rect: Some(Rect::from_min_size(
            Pos2::ZERO,
            Vec2::new(width as f32, height as f32),
        )),
        ..Default::default()
    };
    let mut textures: HashMap<TextureId, (usize, usize, Vec<Color32>)> = HashMap::new();
    let mut shapes = Vec::new();
    for _ in 0..3 {
        let mut out = ctx.run_ui(raw.clone(), |ui| {
            egui::CentralPanel::default()
                .frame(egui::Frame::new().fill(BG))
                .show(ui, |ui| draw(ui));
        });
        for (&id, deltas) in &out.textures_delta.set {
            for delta in deltas {
                let ImageData::Color(ref img) = delta.image;
                let [tw, th] = img.resolution();
                let src_pixels = img.pixels();
                if let Some([ox, oy]) = delta.pos {
                    if let Some((ew, _eh, pixels)) = textures.get_mut(&id) {
                        for y in 0..th {
                            let dst = (oy + y) * *ew + ox;
                            let src = y * tw;
                            pixels[dst..dst + tw].copy_from_slice(&src_pixels[src..src + tw]);
                        }
                    }
                } else {
                    textures.insert(id, (tw, th, src_pixels.to_vec()));
                }
            }
        }
        for id in &out.textures_delta.free {
            textures.remove(id);
        }
        out.textures_delta.clear();
        shapes = out.shapes;
    }
    let clipped = ctx.tessellate(shapes, 1.0);
    let mut fb = image::RgbaImage::from_pixel(
        width,
        height,
        image::Rgba([BG.r(), BG.g(), BG.b(), 255]),
    );
    let mul = |a: u8, b: u8| ((a as u32 * b as u32 + 127) / 255) as u8;
    let sample = |tex: &(usize, usize, Vec<Color32>), u: f32, v: f32| -> Color32 {
        let (tw, th, ref px) = *tex;
        if tw == 0 || th == 0 {
            return Color32::WHITE;
        }
        let x = (u * tw as f32 - 0.5).clamp(0.0, (tw - 1) as f32);
        let y = (v * th as f32 - 0.5).clamp(0.0, (th - 1) as f32);
        let x0 = x.floor() as usize;
        let y0 = y.floor() as usize;
        let x1 = (x0 + 1).min(tw - 1);
        let y1 = (y0 + 1).min(th - 1);
        let fx = x - x0 as f32;
        let fy = y - y0 as f32;
        let c00 = px[y0 * tw + x0];
        let c10 = px[y0 * tw + x1];
        let c01 = px[y1 * tw + x0];
        let c11 = px[y1 * tw + x1];
        let lerp = |a: u8, b: u8, c: u8, d: u8| {
            let top = a as f32 + (b as f32 - a as f32) * fx;
            let bot = c as f32 + (d as f32 - c as f32) * fx;
            (top + (bot - top) * fy).round().clamp(0.0, 255.0) as u8
        };
        Color32::from_rgba_premultiplied(
            lerp(c00.r(), c10.r(), c01.r(), c11.r()),
            lerp(c00.g(), c10.g(), c01.g(), c11.g()),
            lerp(c00.b(), c10.b(), c01.b(), c11.b()),
            lerp(c00.a(), c10.a(), c01.a(), c11.a()),
        )
    };
    for prim in clipped {
        let Primitive::Mesh(mesh) = prim.primitive else {
            continue;
        };
        let tex = textures.get(&mesh.texture_id);
        let clip = prim.clip_rect;
        let min_cx = (clip.min.x.floor() as i32).clamp(0, width as i32);
        let min_cy = (clip.min.y.floor() as i32).clamp(0, height as i32);
        let max_cx = (clip.max.x.ceil() as i32).clamp(0, width as i32);
        let max_cy = (clip.max.y.ceil() as i32).clamp(0, height as i32);
        for tri in mesh.indices.chunks_exact(3) {
            let v0 = mesh.vertices[tri[0] as usize];
            let v1 = mesh.vertices[tri[1] as usize];
            let v2 = mesh.vertices[tri[2] as usize];
            let min_x = (v0.pos.x.min(v1.pos.x).min(v2.pos.x).floor() as i32).max(min_cx);
            let max_x = (v0.pos.x.max(v1.pos.x).max(v2.pos.x).ceil() as i32).min(max_cx - 1);
            let min_y = (v0.pos.y.min(v1.pos.y).min(v2.pos.y).floor() as i32).max(min_cy);
            let max_y = (v0.pos.y.max(v1.pos.y).max(v2.pos.y).ceil() as i32).min(max_cy - 1);
            if min_x > max_x || min_y > max_y {
                continue;
            }
            let area = (v1.pos.x - v0.pos.x) * (v2.pos.y - v0.pos.y)
                - (v2.pos.x - v0.pos.x) * (v1.pos.y - v0.pos.y);
            if area.abs() < 1e-6 {
                continue;
            }
            let inv_area = 1.0 / area;
            for y in min_y..=max_y {
                let py = y as f32 + 0.5;
                for x in min_x..=max_x {
                    let px = x as f32 + 0.5;
                    let w0 = ((v1.pos.x - px) * (v2.pos.y - py)
                        - (v2.pos.x - px) * (v1.pos.y - py))
                        * inv_area;
                    let w1 = ((v2.pos.x - px) * (v0.pos.y - py)
                        - (v0.pos.x - px) * (v2.pos.y - py))
                        * inv_area;
                    let w2 = 1.0 - w0 - w1;
                    if w0 < -1e-4 || w1 < -1e-4 || w2 < -1e-4 {
                        continue;
                    }
                    let ch = |a: u8, b: u8, c: u8| {
                        (w0 * a as f32 + w1 * b as f32 + w2 * c as f32)
                            .round()
                            .clamp(0.0, 255.0) as u8
                    };
                    let vc = Color32::from_rgba_premultiplied(
                        ch(v0.color.r(), v1.color.r(), v2.color.r()),
                        ch(v0.color.g(), v1.color.g(), v2.color.g()),
                        ch(v0.color.b(), v1.color.b(), v2.color.b()),
                        ch(v0.color.a(), v1.color.a(), v2.color.a()),
                    );
                    let tc = match tex {
                        Some(t) => {
                            let u = w0 * v0.uv.x + w1 * v1.uv.x + w2 * v2.uv.x;
                            let v = w0 * v0.uv.y + w1 * v1.uv.y + w2 * v2.uv.y;
                            sample(t, u, v)
                        }
                        None => Color32::WHITE,
                    };
                    let sr = mul(vc.r(), tc.r());
                    let sg = mul(vc.g(), tc.g());
                    let sb = mul(vc.b(), tc.b());
                    let sa = mul(vc.a(), tc.a());
                    if sa == 0 {
                        continue;
                    }
                    let dst = fb.get_pixel_mut(x as u32, y as u32);
                    let inv_a = 255 - sa;
                    dst[0] = sr.saturating_add(mul(dst[0], inv_a));
                    dst[1] = sg.saturating_add(mul(dst[1], inv_a));
                    dst[2] = sb.saturating_add(mul(dst[2], inv_a));
                    dst[3] = 255;
                }
            }
        }
    }
    fb
}

#[test]
fn a_waiting_binding_takes_the_key_and_the_rest_of_the_window_does_not() {
    let ctx = egui::Context::default();
    let press = |key: egui::Key, modifiers: egui::Modifiers| {
        let raw = egui::RawInput {
            screen_rect: Some(Rect::from_min_size(Pos2::ZERO, Vec2::new(400.0, 200.0))),
            events: vec![egui::Event::Key {
                key,
                physical_key: Some(key),
                pressed: true,
                repeat: false,
                modifiers,
            }],
            ..Default::default()
        };
        let mut got = None;
        let mut left = true;
        ctx.run_ui(raw, |ui| {
            got = take_key_press(ui);
            left = ui.input(|i| i.events.iter().any(|e| matches!(e, egui::Event::Key { .. })));
        })
        .textures_delta
        .clear();
        assert!(!left);
        got
    };
    let none = egui::Modifiers::NONE;
    assert!(matches!(press(egui::Key::Enter, none), Some(KeyPress::Key(k)) if k == controls::key_name(egui::Key::Enter).unwrap()));
    assert!(matches!(press(egui::Key::Escape, none), Some(KeyPress::Cancel)));
    assert!(matches!(press(egui::Key::F20, none), Some(KeyPress::Unsupported)));
    // Shift alone has no key event; egui reports it as a modifier.
    let raw = egui::RawInput {
        events: vec![egui::Event::ModifiersChanged(egui::Modifiers::SHIFT)],
        ..Default::default()
    };
    let mut got = None;
    ctx.run_ui(raw, |ui| got = take_key_press(ui)).textures_delta.clear();
    assert!(matches!(got, Some(KeyPress::Key("Shift"))));
}

/// Renders headless PNG previews of key launcher views (Network settings, Room host, Room
/// guest) for quick local and agent visual checks via `Tools/podrace/preview-launcher-ui.sh`.
#[test]
#[ignore]
fn render_ui_previews() {
    let dir = std::env::var("PODRACE_UI_SNAPSHOT_DIR")
        .map(std::path::PathBuf::from)
        .unwrap_or_else(|_| std::env::temp_dir().join("podrace-ui-preview"));
    std::fs::create_dir_all(&dir).unwrap();

    let mut settings = settings::Settings::default();
    settings.dual_core = true;
    settings.room_timer = true;
    let img = rasterize_egui(900, 620, |ui| {
        page_body(ui, |ui| {
            network_settings_card(ui, &mut settings);
        });
    });
    img.save(dir.join("network_settings.png")).unwrap();

    let mut updates = settings::Settings {
        beta_updates: true,
        ..settings::Settings::default()
    };
    let img = rasterize_egui(900, 260, |ui| {
        page_body(ui, |ui| {
            updates_card(ui, &mut updates, &update::Install::Zip("/nowhere".into()));
        });
    });
    img.save(dir.join("updates_settings.png")).unwrap();

    // The PC controls: a controller found, then also one gone and an action waiting.
    let mut players = std::array::from_fn(crate::pc_input::defaults);
    players[0].controller = Some(1);
    let mut seen = crate::pc_pads::Seen {
        ready: true,
        ..Default::default()
    };
    seen.pads[0] = Some(crate::pc_pads::Pad {
        vendor: 0x045e,
        held: 1 << 14,
    });
    for (file, waiting) in [
        ("pc_controls.png", None),
        ("pc_controls_waiting.png", Some((0, 4))),
    ] {
        if waiting.is_some() {
            players[1].choose(Some(6));
            seen.pads[8] = Some(Default::default());
            seen.adapter = crate::pc_pads::Adapter::Busy;
            seen.others = vec!["USB Gamepad".into()];
        }
        let img = rasterize_egui(900, 640, |ui| {
            page_body(ui, |ui| {
                let view = PcControls {
                    port: 0,
                    players: &players,
                    seen: Some(&seen),
                    keys: Default::default(),
                    waiting,
                    linux_blocker: false,
                    linux_gc_adapter: false,
                };
                pc_controls_card(ui, &view);
            });
        });
        img.save(dir.join(file)).unwrap();
    }

    let user = std::env::temp_dir().join(format!("podrace-ui-keys-{}", std::process::id()));
    controls::reset_defaults(&user).unwrap();
    controls::set_key(&user, 1, "D-Pad/Up", None).unwrap();
    let bindings = controls::port_bindings(&user, 1);
    let img = rasterize_egui(900, 700, |ui| {
        page_body(ui, |ui| {
            controllers_card(
                ui,
                PortView {
                    port: 1,
                    bindings: &bindings,
                    other_gamepad: Some(1),
                    shared_keys: vec!["M".into(), "P".into()],
                    adapter: AdapterSeen::Missing,
                    waiting: Some("Buttons/Start"),
                },
            );
        });
    });
    img.save(dir.join("controls_keyboard.png")).unwrap();
    controls::set_gamepad(&user, 2, 0).unwrap();
    let bindings = controls::port_bindings(&user, 2);
    let img = rasterize_egui(900, 260, |ui| {
        page_body(ui, |ui| {
            controllers_card(
                ui,
                PortView {
                    port: 2,
                    bindings: &bindings,
                    other_gamepad: Some(0),
                    shared_keys: Vec::new(),
                    adapter: AdapterSeen::Found,
                    waiting: None,
                },
            );
        });
    });
    img.save(dir.join("controls_port2_adapter.png")).unwrap();
    let _ = std::fs::remove_dir_all(&user);

    // The Controls page's GameCube adapter card, in each state.
    let wa = |filtered: bool, interval: Option<u32>| adapter::WindowsAdapter {
        filtered,
        interval,
        driver: Some("WinUSB".into()),
        started: true,
    };
    let file = |version: &str, description: &str| adapter::DriverFile {
        version: version.into(),
        description: description.into(),
    };
    let cases: Vec<(&str, adapter::Status, Option<u32>, AdapterBusy)> = vec![
        (
            "adapter_win_fresh.png",
            adapter::Status::Windows(adapter::Windows {
                driver: None,
                service: adapter::Service::Missing,
                adapters: vec![adapter::WindowsAdapter {
                    driver: None,
                    started: false,
                    ..wa(false, None)
                }],
            }),
            None,
            AdapterBusy::default(),
        ),
        (
            "adapter_win_1000.png",
            adapter::Status::Windows(adapter::Windows {
                driver: Some(file(adapter::BUNDLED_VERSION, "Base Version")),
                service: adapter::Service::Running,
                adapters: vec![wa(true, Some(1))],
            }),
            None,
            AdapterBusy::default(),
        ),
        (
            "adapter_win_old.png",
            adapter::Status::Windows(adapter::Windows {
                driver: Some(file("1.2.0.0", "USB Mouse Rate Adjuster Lower Filter")),
                service: adapter::Service::Running,
                adapters: vec![wa(true, Some(2))],
            }),
            None,
            AdapterBusy {
                applying: false,
                game: true,
            },
        ),
        (
            "adapter_win_broken.png",
            adapter::Status::Windows(adapter::Windows {
                driver: None,
                service: adapter::Service::Missing,
                adapters: vec![adapter::WindowsAdapter {
                    started: false,
                    ..wa(true, Some(1))
                }],
            }),
            None,
            AdapterBusy::default(),
        ),
        (
            "adapter_win_unplugged.png",
            adapter::Status::Windows(adapter::Windows::default()),
            None,
            AdapterBusy::default(),
        ),
        (
            "adapter_linux.png",
            adapter::Status::Linux(adapter::Linux {
                adapters: vec![adapter::LinuxAdapter {
                    port: "3-2".into(),
                    hz: Some(1000),
                }],
                module: true,
                module_interval: Some(1),
            }),
            None,
            AdapterBusy::default(),
        ),
        (
            "adapter_linux_stock.png",
            adapter::Status::Linux(adapter::Linux {
                adapters: vec![adapter::LinuxAdapter {
                    port: "1-4".into(),
                    hz: Some(125),
                }],
                module: false,
                module_interval: None,
            }),
            None,
            AdapterBusy::default(),
        ),
    ];
    for (name, status, choice, busy) in cases {
        let mut choice = choice;
        let img = rasterize_egui(900, 420, |ui| {
            page_body(ui, |ui| {
                adapter_card(ui, &status, &mut choice, busy);
            });
        });
        img.save(dir.join(name)).unwrap();
    }

    let codes = vec!["Nocuts Noships 3.9".to_string(), "Baby Menu".to_string()];
    for (name, editable, spectating) in [
        ("room_host.png", true, false),
        ("room_guest.png", false, false),
        ("room_spectate_host.png", true, true),
        ("room_spectate_guest.png", false, true),
    ] {
        let mut spectator = spectating;
        let mut save_replays = true;
        let mut pause = true;
        let mut dual = true;
        let mut room_timer = true;
        let mut fast_loads = !editable;
        let mut delay = 0u8;
        let img = rasterize_egui(760, 610, |ui| {
            page_body(ui, |ui| {
                ui.checkbox(&mut save_replays, "Save replays");
                if editable && !spectating {
                    let _ = ui.button("Swap player ports");
                }
                let (host, guest) = if spectating {
                    (Ports::Both, Ports::Watching)
                } else {
                    (Ports::One(0), Ports::One(1))
                };
                ui.columns(2, |cols| {
                    player_card(&mut cols[0], host, 0, "ellie", editable, ("Not ready", false), Some("2:synced"), true);
                    player_card(&mut cols[1], guest, 1, "partner", !editable, ("Ready", true), Some("2:synced"), true);
                });
                card(ui, |ui| {
                    ui.set_width(ui.available_width());
                    room_run_options(
                        ui,
                        Some(&mut spectator),
                        &mut pause,
                        &mut dual,
                        &mut room_timer,
                        Some(&mut fast_loads),
                        editable,
                        true,
                        Some(&codes),
                    );
                    ui.add_space(8.0);
                    ui.horizontal(|ui| {
                        let _ = ui.add_sized([160.0, 44.0], big_button("I'm ready", false));
                        if editable {
                            ui.add_space(12.0);
                            ui.vertical(|ui| {
                                ui.spacing_mut().item_spacing.y = 2.0;
                                ui.label(RichText::new("Input delay").small().color(WEAK));
                                ui.add(
                                    egui::Slider::new(&mut delay, 0..=6)
                                        .custom_formatter(|_, _| "Auto".into()),
                                );
                            });
                            ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                                let _ = ui.add_enabled_ui(false, |ui| {
                                    ui.add_sized([180.0, 44.0], big_button("Start the run", true))
                                });
                            });
                        } else {
                            ui.add_space(12.0);
                            ui.label(
                                RichText::new("The host starts the run when you're both ready.")
                                    .color(WEAK),
                            );
                        }
                    });
                });
            });
        });
        img.save(dir.join(name)).unwrap();
    }
    for (name, host) in [("pc_room_host.png", true), ("pc_room_guest.png", false)] {
        let mut settings = settings::Settings::default();
        let img = rasterize_egui(760, 390, |ui| {
            page_body(ui, |ui| {
                card(ui, |ui| {
                    ui.set_width(ui.available_width());
                    pc_room_options(ui, &mut settings, host, true, true);
                });
            });
        });
        img.save(dir.join(name)).unwrap();
    }
    let mut save_replays = true;
    let sample_replays = vec![
        replays::Replay {
            path: std::path::PathBuf::from("/tmp/2026-12-07_012000.podrace"),
            meta: replays::Meta {
                version: VERSION.into(),
                link_compat: Some(podrace_proto::LINK_COMPAT),
                started: 1_796_606_400,
                partner: "Alex".into(),
                codes: true,
                dual_core: true,
                ..Default::default()
            },
            frames: 60 * (24 * 60 + 18),
            size: 214 * 1024,
            progress: Some(replays::Progress {
                new_game: true,
                furthest: 40,
            }),
        },
        replays::Replay {
            path: std::path::PathBuf::from("/tmp/2026-12-07_011900.podrace"),
            meta: replays::Meta {
                version: VERSION.into(),
                link_compat: Some(podrace_proto::LINK_COMPAT),
                started: 1796606340,
                partner: "Alex".into(),
                dual_core: true,
                ..Default::default()
            },
            frames: 3120,
            size: 430080,
            progress: Some(replays::Progress {
                new_game: true,
                furthest: 2,
            }),
        },
        replays::Replay {
            path: std::path::PathBuf::from("/tmp/2026-12-07_011730.podrace"),
            meta: replays::Meta {
                version: VERSION.into(),
                link_compat: Some(podrace_proto::LINK_COMPAT),
                started: 1796606250,
                partner: "Alex".into(),
                dual_core: true,
                ..Default::default()
            },
            frames: 4260,
            size: 446464,
            progress: Some(replays::Progress {
                new_game: true,
                furthest: 2,
            }),
        },
        replays::Replay {
            path: std::path::PathBuf::from("/tmp/2026-12-07_004500.podrace"),
            meta: replays::Meta {
                version: VERSION.into(),
                link_compat: Some(podrace_proto::LINK_COMPAT),
                started: 1_796_604_300,
                solo: true,
                ..Default::default()
            },
            frames: 60 * (63 * 60 + 5),
            size: 482 * 1024,
            progress: None,
        },
    ];
    let img = rasterize_egui(860, 900, |ui| {
        page_body(ui, |ui| {
            page_header(ui, "Replays", "Watch your saved runs.");
            ui.horizontal(|ui| {
                ui.checkbox(&mut save_replays, "Save replays");
                let _ = ui.button("Open the replays folder");
                let _ = ui.button("Refresh");
            });
            for row in replay_rows(&sample_replays) {
                match row {
                    ReplayRow::Run(index) => {
                        let _ = replay_card(ui, &sample_replays[index], true, true, false);
                    }
                    ReplayRow::Resets(indices) => {
                        let group: Vec<&replays::Replay> =
                            indices.iter().map(|&i| &sample_replays[i]).collect();
                        let _ = resets_card(ui, &group, true);
                        ui.indent("resets", |ui| {
                            for &index in &indices {
                                let _ = replay_card(ui, &sample_replays[index], true, true, false);
                            }
                        });
                    }
                }
            }
        });
    });
    img.save(dir.join("replays.png")).unwrap();

    let img = rasterize_egui(760, 260, |ui| {
        let mut save_replays = true;
        let mut room_timer = false;
        let mut fast_loads = true;
        page_body(ui, |ui| {
            let _ = solo_card_view(
                ui,
                None,
                &mut save_replays,
                &mut room_timer,
                &mut fast_loads,
            );
        });
    });
    img.save(dir.join("solo_card.png")).unwrap();

    eprintln!("Wrote previews to {}", dir.display());
}

#[test]
fn pc_replay_card_shows_incompatible_warning_and_fits_width() {
    let ctx = egui::Context::default();
    style(&ctx);
    let incompatible = pc_replays::PcReplay {
        path: std::path::PathBuf::from("/tmp/2026-12-07_010203.podrace-pc"),
        meta: pc_replays::PcMeta {
            game: podrace_proto::PC_JP_1_0.into(),
            version: "0.7.10".into(),
            link_compat: Some(podrace_proto::LINK_COMPAT - 1),
            started: 1_796_606_400,
            room: "ABCD".into(),
            seat: 0,
            me: "Ellie".into(),
            partner: "Alex".into(),
            solo: false,
            baby_menu: true,
            all_effects: true,
            delay: 2,
            exe_sha256: pc::JP_SHA256.into(),
            commit: String::new(),
        },
        frames: 60 * 95,
        hashes: 190,
        size: 24_576,
        format_version: pc_replays::FORMAT_VERSION,
        truncated: true,
        desynced: false,
        repairs: 0,
    };
    let raw = egui::RawInput {
        screen_rect: Some(Rect::from_min_size(Pos2::ZERO, Vec2::new(760.0, 320.0))),
        ..Default::default()
    };
    let mut shapes = Vec::new();
    for _ in 0..2 {
        let mut out = ctx.run_ui(raw.clone(), |ui| {
            egui::CentralPanel::default().show(ui, |ui| {
                page_body(ui, |ui| {
                    let _ = pc_replay_card(ui, &incompatible, true, true, true, false);
                });
            });
        });
        out.textures_delta.clear();
        shapes = out.shapes;
    }
    let mut texts = Vec::new();
    fn collect(shape: &egui::epaint::Shape, texts: &mut Vec<(String, Rect)>) {
        match shape {
            egui::epaint::Shape::Text(t) => {
                texts.push((
                    t.galley.text().to_string(),
                    t.galley.rect.translate(t.pos.to_vec2()),
                ));
            }
            egui::epaint::Shape::Vec(v) => {
                for s in v {
                    collect(s, texts);
                }
            }
            _ => {}
        }
    }
    for clipped in &shapes {
        collect(&clipped.shape, &mut texts);
    }
    assert!(texts.iter().any(|(t, _)| t == "Incompatible version"));
    assert!(texts.iter().any(|(t, _)| t == "Incomplete"));
    assert!(texts.iter().any(|(t, _)| t == "Watch anyway"));
    assert!(texts.iter().any(|(t, _)| t == "Export…"));
    assert!(texts.iter().any(|(t, _)| t.contains("Made by an older version")));
    for (text, rect) in &texts {
        assert!(
            rect.right() <= 760.0 - 40.0 + 1.0,
            "PC replay card text overflowed: {text:?} {rect:?}"
        );
    }
}

#[test]
fn linux_setup_banners_wrap_and_fit_width() {
    let ctx = egui::Context::default();
    style(&ctx);
    let report = pc_linux::SetupReport {
        ready: true,
        wine_version: Some("wine-9.0".into()),
        blocker: Some(
            "Wine isn't installed. Enable 32-bit packages and install wine and wine32.".into(),
        ),
        warnings: vec![
            "No 32-bit Vulkan graphics driver was found. DXVK won't run without it, so the \
             game will fall back to Wine's slower built-in Direct3D. Enable multilib and \
             install lib32-vulkan-icd-loader with lib32-vulkan-radeon (AMD), \
             lib32-vulkan-intel (Intel) or lib32-nvidia-utils (NVIDIA)."
                .into(),
        ],
        installs: Vec::new(),
        gamecube_adapter: false,
    };
    let raw = egui::RawInput {
        screen_rect: Some(Rect::from_min_size(Pos2::ZERO, Vec2::new(760.0, 400.0))),
        ..Default::default()
    };
    let mut shapes = Vec::new();
    for _ in 0..2 {
        let mut out = ctx.run_ui(raw.clone(), |ui| {
            egui::CentralPanel::default().show(ui, |ui| {
                page_body(ui, |ui| {
                    let _ = linux_setup_banners(ui, &report);
                });
            });
        });
        out.textures_delta.clear();
        shapes = out.shapes;
    }
    let mut texts = Vec::new();
    fn collect(shape: &egui::epaint::Shape, texts: &mut Vec<(String, Rect)>) {
        match shape {
            egui::epaint::Shape::Text(t) => {
                texts.push((
                    t.galley.text().to_string(),
                    t.galley.rect.translate(t.pos.to_vec2()),
                ));
            }
            egui::epaint::Shape::Vec(v) => {
                for s in v {
                    collect(s, texts);
                }
            }
            _ => {}
        }
    }
    for clipped in &shapes {
        collect(&clipped.shape, &mut texts);
    }
    assert!(texts.iter().any(|(t, _)| t.contains("Wine isn't installed")));
    assert!(texts.iter().any(|(t, _)| t.contains("32-bit Vulkan graphics driver")));
    assert!(texts.iter().any(|(t, _)| t == "Check again"));
    for (text, rect) in &texts {
        assert!(
            rect.right() <= 760.0 - 40.0 + 1.0,
            "Linux setup banner text overflowed: {text:?} {rect:?}"
        );
    }
}
