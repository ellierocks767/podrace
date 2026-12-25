//! Whole-window previews of every page for both games, without a window, a game or a network.
//!
//! `Tools/podrace/preview-launcher-ui.sh OUT` writes them. They hold made-up players and files only.

use super::tests::rasterize_egui;
use super::*;
use crate::{Lobby, Peer};
use podrace_proto::{PlayerInfo, RoomSettings};

/// The launcher's default and smallest window sizes.
const SIZES: [(u32, u32); 2] = [(1000, 680), (820, 560)];

/// An app over an empty folder of its own, with the slow checks already answered.
fn app(dir: &std::path::Path, ready: bool) -> App {
    let dirs = settings::Dirs {
        config: dir.join("config"),
        data: dir.join("data"),
        user: dir.join("data/User"),
    };
    let _ = controls::ensure_defaults(&dirs.user);
    let mut settings = settings::Settings::default();
    let mut disc_id = None;
    if ready {
        settings.name = "Runner".into();
        settings.disc = Some("/games/LEGO Star Wars (USA).rvz".into());
        settings.pc_game = Some("/games/LEGO Star Wars".into());
        disc_id = Some(disc::DiscId { game: disc::LSW1.into(), revision: 1 });
    }
    let mut app = App::assemble(
        dirs,
        settings,
        codes::Codes::default(),
        disc_id,
        update::Install::Zip("/nowhere".into()),
        std::sync::mpsc::channel(),
        egui::Context::default(),
    );
    app.adapter = Some(adapter::Status::Windows(adapter::Windows::default()));
    app.adapter_read_at = Some(std::time::Instant::now() + std::time::Duration::from_secs(3600));
    app.pc_linux = Some(pc_linux::Monitor::fixed(pc_linux::SetupReport {
        ready: true,
        wine_version: Some("wine-10.0".into()),
        ..Default::default()
    }));
    if ready {
        let path = std::path::PathBuf::from("/games/LEGO Star Wars");
        app.pc_check = Some((
            path.clone(),
            Ok(pc::Install { exe: path.join(pc::EXE_NAME), root: path }),
        ));
    }
    app.replays = Some(replay_list());
    app.pc_replays = Some(Vec::new());
    app
}

fn replay_list() -> Vec<replays::Replay> {
    (0..4u32)
        .map(|i| replays::Replay {
            path: format!("/replays/{i}.podrace").into(),
            meta: replays::Meta {
                version: VERSION.into(),
                link_compat: Some(podrace_proto::LINK_COMPAT),
                started: 1_790_000_000 - u64::from(i) * 90_000,
                room: if i % 2 == 0 { "KDRT".into() } else { String::new() },
                me: "Runner".into(),
                partner: if i % 2 == 0 { "Partner".into() } else { String::new() },
                solo: i % 2 == 1,
                revision: Some(1),
                ..Default::default()
            },
            frames: 60 * 60 * (41 + 7 * i),
            size: 3_400_000,
            progress: None,
        })
        .collect()
}

fn player(name: &str) -> PlayerInfo {
    PlayerInfo {
        name: name.into(),
        version: VERSION.into(),
        game: Some(disc::LSW1.into()),
        revision: Some(1),
        codes: None,
        link: Some(podrace_proto::LINK_COMPAT),
        player_ports: true,
        room_settings: true,
    }
}

fn enter_room(app: &mut App, mode: RoomMode, seat: u8, partner: bool) {
    let (tx, _) = std::sync::mpsc::channel();
    let mut them = player("Partner");
    if mode == RoomMode::Pc {
        them.game = Some(podrace_proto::PC_JP_1_0.into());
    }
    app.lobby = Some(Lobby {
        mode,
        room: crate::net::Room { tx },
        code: Some("KDRT".into()),
        seat,
        id: "me".into(),
        peer: partner.then(|| Peer { seat: 1 - seat, id: "them".into(), player: them, ready: true }),
        ready: false,
        player_ports: true,
        swapped: false,
        room_settings_sync: true,
        fast_loads_supported: true,
        room_settings: RoomSettings::default(),
        spectator: false,
        fast_loads: false,
        chat: String::new(),
        offline: false,
        urls: Vec::new(),
        resume: None,
        reconnect: None,
        held_signals: Vec::new(),
        host_gone: false,
        host_saves: None,
        _pc_lock: None,
        restart: false,
    });
    app.log = vec!["Partner joined the room.".into(), "Partner: gl hf".into()];
}

#[test]
#[ignore]
fn render_page_previews() {
    let out = std::env::var("PODRACE_UI_SNAPSHOT_DIR")
        .map(std::path::PathBuf::from)
        .unwrap_or_else(|_| std::env::temp_dir().join("podrace-ui-preview"));
    std::fs::create_dir_all(&out).unwrap();
    // One page only: PODRACE_UI_PAGE=play.
    let only = std::env::var("PODRACE_UI_PAGE").ok();
    let dir = std::env::temp_dir().join(format!("podrace-ui-pages-{}", std::process::id()));
    let shots: &[(&str, fn(&mut App, RoomMode))] = &[
        ("play", |_, _| {}),
        ("first-run", |_, _| {}),
        ("codes", |a, _| a.page = Page::Codes),
        ("replays", |a, _| a.page = Page::Replays),
        ("settings", |a, _| a.page = Page::Settings),
        ("controls", |a, _| a.page = Page::Controls),
        ("room-host", |a, mode| enter_room(a, mode, 0, true)),
        ("room-guest", |a, mode| enter_room(a, mode, 1, true)),
        ("room-alone", |a, mode| enter_room(a, mode, 0, false)),
    ];
    let mut jobs = Vec::new();
    for &(name, setup) in shots {
        if only.as_ref().is_some_and(|only| only != name) {
            continue;
        }
        for (game, mode) in [("gc", RoomMode::GameCube), ("pc", RoomMode::Pc)] {
            if (name, game) == ("codes", "pc") {
                continue;
            }
            // The tall one shows what the window scrolls to.
            for (w, h, size) in SIZES
                .map(|(w, h)| (w, h, format!("{w}x{h}")))
                .into_iter()
                .chain([(1000, 1500, "tall".to_string())])
            {
                jobs.push((name, game, mode, setup, w, h, size));
            }
        }
    }
    let next = std::sync::atomic::AtomicUsize::new(0);
    let threads = std::thread::available_parallelism().map_or(2, |n| (n.get() / 2).clamp(1, 8));
    std::thread::scope(|scope| {
        for _ in 0..threads {
            scope.spawn(|| loop {
                let i = next.fetch_add(1, std::sync::atomic::Ordering::Relaxed);
                let Some((name, game, mode, setup, w, h, size)) = jobs.get(i) else {
                    break;
                };
                let mut app = app(&dir.join(i.to_string()), *name != "first-run");
                app.settings.play_pc = *mode == RoomMode::Pc;
                setup(&mut app, *mode);
                let img = rasterize_egui(*w, *h, |ui| app.draw(ui));
                img.save(out.join(format!("page_{name}_{game}_{size}.png"))).unwrap();
            });
        }
    });
    let _ = std::fs::remove_dir_all(&dir);
}

/// Hero banner and sidebar stress preview (with badges, update button, disabled switch in a room,
/// and unchecked/checked controls) at both 1000x680 and 820x560.
#[test]
#[ignore]
fn render_hero_previews() {
    let out = std::env::var("PODRACE_UI_SNAPSHOT_DIR")
        .map(std::path::PathBuf::from)
        .unwrap_or_else(|_| std::env::temp_dir().join("podrace-ui-preview"));
    std::fs::create_dir_all(&out).unwrap();
    let dir = std::env::temp_dir().join(format!("podrace-ui-hero-{}", std::process::id()));

    for (w, h) in SIZES {
        // 1. Hero preview with badges, update button, and sample cards below.
        let mut a = app(&dir.join(format!("hero-{w}")), true);
        a.codes.add(vec![
            Code {
                name: "Nocuts Noships".into(),
                lines: "04123456 00000063".into(),
                enabled: true,
                ..Code::default()
            },
            Code {
                name: "Baby Menu".into(),
                lines: "04123458 00000063".into(),
                enabled: true,
                ..Code::default()
            },
        ]);
        a.update = Some(update::Status::Ready(update::Ready {
            version: "0.8.1".into(),
            staged: std::path::PathBuf::from("/tmp/stage"),
            in_place: true,
            silent: false,
        }));
        let mut opt_on = true;
        let mut opt_off = false;
        let mut toggle_on = true;
        let mut toggle_off = false;
        let img = rasterize_egui(w, h, |ui| {
            let nav = egui::Panel::left("nav")
                .exact_size(212.0)
                .resizable(false)
                .show_separator_line(false)
                .frame(egui::Frame::new().fill(SIDEBAR).inner_margin(Margin {
                    left: 14,
                    right: 14,
                    top: 14,
                    bottom: 12,
                }))
                .show(ui, |ui| {
                    backdrop::paint_sidebar_bg(
                        ui.painter(),
                        ui.max_rect().expand2(Vec2::new(14.0, 14.0)),
                    );
                    a.sidebar(ui);
                });
            let edge = nav.response.rect;
            ui.painter()
                .vline(edge.right() - 0.5, edge.y_range(), Stroke::new(1.0, EDGE));
            egui::CentralPanel::default()
                .frame(egui::Frame::new().fill(BG))
                .show(ui, |ui| {
                    backdrop::paint_canvas_bg(ui.painter(), ui.max_rect());
                    egui::ScrollArea::vertical()
                        .auto_shrink([false, false])
                        .show(ui, |ui| {
                            page_body(ui, |ui| {
                                backdrop::hero(
                                    ui,
                                    "Play GameCube",
                                    "Co-op rollback and solo speedruns for LEGO Star Wars.",
                                    |ui| {
                                        pill(ui, "Disc ready · rev 1", GOOD);
                                        pill(ui, "2 codes active", ACCENT);
                                        let _ = ui.small_button("Controls");
                                    },
                                );
                                banner_fixed(
                                    ui,
                                    "Example notice banner with its left accent bar and crisp contrast.",
                                    ACCENT,
                                );
                                card(ui, |ui| {
                                    ui.set_width(ui.available_width());
                                    heading(ui, "Controls check");
                                    ui.horizontal_wrapped(|ui| {
                                        let _ = ui.add_sized([150.0, 42.0], big_button("Open a room", true));
                                        let _ = ui.add_sized([110.0, 42.0], big_button("Play solo", false));
                                        let _ = ui.button("Secondary");
                                    });
                                    ui.horizontal_wrapped(|ui| {
                                        ui.checkbox(&mut opt_on, "Checked option");
                                        ui.checkbox(&mut opt_off, "Unchecked option");
                                    });
                                    ui.horizontal_wrapped(|ui| {
                                        toggle(ui, &mut toggle_on);
                                        ui.label(RichText::new("Toggle on").color(WEAK));
                                        ui.add_space(10.0);
                                        toggle(ui, &mut toggle_off);
                                        ui.label(RichText::new("Toggle off").color(WEAK));
                                    });
                                });
                            });
                        });
                });
        });
        img.save(out.join(format!("page_hero_{w}x{h}.png"))).unwrap();

        // 2. Room state with update button + disabled switch + in-room badge at 820x560 and 1000x680.
        let mut r = app(&dir.join(format!("room-{w}")), true);
        r.codes.add(vec![
            Code {
                name: "Nocuts Noships".into(),
                lines: "04123456 00000063".into(),
                enabled: true,
                ..Code::default()
            },
            Code {
                name: "Baby Menu".into(),
                lines: "04123458 00000063".into(),
                enabled: true,
                ..Code::default()
            },
        ]);
        r.update = Some(update::Status::Ready(update::Ready {
            version: "0.8.1".into(),
            staged: std::path::PathBuf::from("/tmp/stage"),
            in_place: true,
            silent: false,
        }));
        enter_room(&mut r, RoomMode::GameCube, 0, true);
        let img = rasterize_egui(w, h, |ui| r.draw(ui));
        img.save(out.join(format!("page_sidebar_room_{w}x{h}.png"))).unwrap();
    }
    let _ = std::fs::remove_dir_all(&dir);
}
