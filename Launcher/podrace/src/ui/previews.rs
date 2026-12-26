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
pub(crate) fn app(dir: &std::path::Path, ready: bool) -> App {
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
    let module = |id: &str, name: &str, about: &str, changes_game| crate::mods::Mod {
        id: id.into(),
        name: name.into(),
        author: "ellierocks".into(),
        version: "1.0".into(),
        about: about.into(),
        changes_game,
        hash: "0011223344556677".into(),
        ..Default::default()
    };
    app.gc_mods.found = Some(Ok(vec![
        module("room-timer", "Room timer", "Shows how long the room took, and the time of the room before it.", false),
        module("room-retry", "Room retry", "Press Z and Start to go back to the start of the room.", true),
    ]));
    app.pc_mods.found = Some(Ok(vec![
        module("baby-menu", "Baby menu", "Lists the developers' LEGO Options menu in the pause menu, and lets you pause during cutscenes.", true),
        module("test-hud", "Test HUD", "Draws the frame number and both players' inputs.", false),
    ]));
    app.replays = Some(replay_list());
    app.pc_replays = Some(pc_replay_list());
    app
}

/// Two mods from files, next to those that are part of Podrace.
fn add_mods(app: &mut App, game: RoomMode) {
    std::fs::create_dir_all(&app.dirs.data).unwrap();
    let Some(Ok(mods)) = &mut app.mods_mut(game).found else { return };
    for (id, name, about, changes_game) in [
        ("moon-gravity", "Moon gravity", "Everyone falls more slowly, so jumps go higher and further.", true),
        ("test-card", "Test card", "Replaces two of the floors with a checkerboard.", false),
    ] {
        mods.push(crate::mods::Mod {
            id: id.into(),
            name: name.into(),
            author: "Another runner".into(),
            version: "1.0".into(),
            about: about.into(),
            changes_game,
            hash: "8899aabbccddeeff".into(),
            file: Some(format!("/data/mods/{id}.zip").into()),
            ships: false,
            code: changes_game,
        });
    }
    *app.settings.mods_mut(game) = vec!["moon-gravity".into()];
}

/// The codes that come with Podrace, and one of the player's own that doesn't run.
fn add_codes(app: &mut App) {
    app.codes = codes::Codes::bundled();
    app.codes.list[0].enabled = true;
    app.codes.add(vec![Code {
        name: "Infinite studs".into(),
        creator: "Another runner".into(),
        notes: "Keeps your studs at max.".into(),
        lines: "04001234".into(),
        enabled: true,
    }]);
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
                fast_loads: i == 0,
                codes: i == 0,
                mods: if i < 2 {
                    let used = |id: &str, name: &str| crate::mods::Used {
                        id: id.into(),
                        name: name.into(),
                        version: "1.0".into(),
                        ..Default::default()
                    };
                    vec![used("room-timer", "Room timer"), used("room-retry", "Room retry")]
                } else {
                    Vec::new()
                },
                ..Default::default()
            },
            frames: if i == 2 { 60 * 73 } else { 60 * 60 * (41 + 7 * i) },
            size: 3_400_000,
            progress: Some(replays::Progress { new_game: true, furthest: [114, 44, 2, 39][i as usize] }),
            code_names: if i == 0 { vec!["Nocuts Noships 3.9".into()] } else { Vec::new() },
        })
        .collect()
}

fn pc_replay_list() -> Vec<pc_replays::PcReplay> {
    (0..4u32)
        .map(|i| pc_replays::PcReplay {
            path: format!("/replays/{i}.podrace-pc").into(),
            meta: pc_replays::PcMeta {
                game: podrace_proto::PC_JP_1_0.into(),
                version: VERSION.into(),
                link_compat: Some(podrace_proto::LINK_COMPAT - u32::from(i == 2)),
                started: 1_790_000_000 - u64::from(i) * 90_000,
                room: if i == 1 { String::new() } else { "KDRT".into() },
                me: "Runner".into(),
                partner: if i == 2 { "A runner with a very long display name".into() } else { "Partner".into() },
                solo: i == 1,
                ..Default::default()
            },
            mods: if i == 1 { vec![crate::mods::Used::old_baby_menu(true)] } else { Vec::new() },
            frames: 60 * 60 * (41 + 7 * i),
            hashes: 200,
            size: 1_420_000,
            format_version: pc_replays::FORMAT_VERSION,
            truncated: i == 2,
            desynced: i == 2,
            repairs: 1,
            own: i < 2,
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
        mods: None,
    }
}

pub(crate) fn enter_room(app: &mut App, mode: RoomMode, seat: u8, partner: bool) {
    let (tx, _) = std::sync::mpsc::channel();
    let mut them = player("Partner");
    them.mods = Some(crate::mods::game_keys(mode, app.mod_list(mode)));
    if mode == RoomMode::Pc {
        them.game = Some(podrace_proto::PC_JP_1_0.into());
    }
    app.lobby = Some(Lobby {
        mode,
        room: crate::net::Room { tx },
        code: Some("KDRT".into()),
        seat,
        id: "me".into(),
        peer: partner.then(|| Peer { seat: 1 - seat, id: "them".into(), player: them, ready: true, looks: Vec::new() }),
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
        starting: false,
        told_mods: None,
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
        ("play", |a, _| a.settings.emulator = std::env::current_exe().ok()),
        ("first-run", |_, _| {}),
        ("codes-edit", |a, _| {
            a.page = Page::Mods;
            add_codes(a);
            a.code_open = Some(1);
        }),
        ("codes-paste", |a, _| {
            a.page = Page::Mods;
            add_codes(a);
            a.paste = Some("$Infinite studs [someone]\n04001234 05F5E0FF".into());
        }),
        ("codes-guest", |a, mode| {
            add_codes(a);
            enter_room(a, mode, 1, true);
            a.page = Page::Mods;
            a.lobby.as_mut().unwrap().room_settings.code_names = vec!["Only Barrel".into(), "Big feet".into()];
        }),
        ("mods-empty", |a, mode| {
            a.page = Page::Mods;
            a.mods_mut(mode).found = Some(Ok(Vec::new()));
        }),
        ("mods", |a, mode| {
            a.page = Page::Mods;
            if mode == RoomMode::GameCube {
                add_codes(a);
            }
            let mut on: Vec<_> = a.mod_list(mode).iter().map(|m| m.id.clone()).collect();
            on.push("old-mod".into());
            *a.settings.mods_mut(mode) = on;
        }),
        ("mods-guest", |a, mode| {
            enter_room(a, mode, 1, true);
            a.page = Page::Mods;
            let picked = a.mod_list(mode)[0].room_mod();
            a.lobby.as_mut().unwrap().room_settings.mods = vec![picked];
        }),
        ("mods-adding", |a, mode| {
            add_mods(a, mode);
            a.page = Page::Mods;
            let file = a.dirs.data.join("moon-gravity.zip");
            let zip = match mode {
                RoomMode::GameCube => crate::mod_files::tests::gc_mod("moon-gravity", true),
                RoomMode::Pc => crate::mod_files::tests::code_mod("moon-gravity", true),
            };
            std::fs::write(&file, zip).unwrap();
            a.mods_mut(mode).adding = Some(crate::mod_files::open(mode, &file, &[]).unwrap());
        }),
        ("mods-added", |a, mode| {
            add_mods(a, mode);
            a.page = Page::Mods;
            a.notice = Some("Added Test card 1.0. It's off until you turn it on.".into());
        }),
        ("mods-removing", |a, mode| {
            add_mods(a, mode);
            enter_room(a, mode, 1, true);
            a.page = Page::Mods;
            a.lobby.as_mut().unwrap().room_settings.mods = vec![podrace_proto::RoomMod {
                id: "big-heads".into(),
                name: "Big heads".into(),
                version: "0.3".into(),
                hash: "ffff".into(),
            }];
            let removing = a.mod_list(mode)[2].file.clone();
            let list = a.mods_mut(mode);
            list.removing = removing;
            list.broken = vec![crate::mod_files::Broken {
                path: "/data/mods/old-mod.zip".into(),
                why: "The .zip is damaged. Get it again.".into(),
                ships: false,
            }];
        }),
        ("replays", |a, _| a.page = Page::Replays),
        ("replays-trust", |a, _| {
            a.page = Page::Replays;
            let runs = a.pc_replays.as_mut().unwrap();
            runs[0].own = false;
            a.confirm_states = Some(runs[0].path.clone());
        }),
        ("empty", |a, _| {
            a.page = Page::Replays;
            a.settings.save_replays = false;
            a.replays = Some(Vec::new());
            a.pc_replays = Some(Vec::new());
        }),
        ("playing", |a, _| {
            a.page = Page::Replays;
            let run = &a.pc_replays.as_ref().unwrap()[0];
            a.pc_playback = Some(crate::PcPlayback {
                states: true,
                game: None,
                path: run.path.clone(),
                title: "the PC run with Partner".into(),
                total_frames: run.frames,
                stopping: false,
                status: "playing".into(),
                detail: format!("51540/{}", run.frames),
                mismatch: None,
                corrections: Vec::new(),
            });
        }),
        ("settings", |a, _| a.page = Page::Settings),
        ("advanced", |a, _| {
            a.page = Page::Settings;
            a.settings.host_port += 1;
            a.settings.turn = "relay.example.org:3478".into();
            a.settings.emulator = Some("/games/Podrace Dolphin/emulator".into());
            a.settings.perf = "detailed".into();
            a.settings.link_stats = "full".into();
        }),
        ("controls", |a, _| a.page = Page::Controls),
        ("controls-pads", |a, _| {
            a.page = Page::Controls;
            a.adapter = Some(adapter::Status::Windows(adapter::Windows {
                adapters: vec![adapter::WindowsAdapter {
                    driver: Some("WinUSB".into()),
                    started: true,
                    ..Default::default()
                }],
                ..Default::default()
            }));
        }),
        ("room-host", |a, mode| enter_room(a, mode, 0, true)),
        ("room-guest", |a, mode| {
            enter_room(a, mode, 1, true);
            // Only Player 1's controls set up, though a guest plays with Player 2's.
            a.settings.pc_players[0].controller = Some(1);
            let settings = &mut a.lobby.as_mut().unwrap().room_settings;
            settings.nametags = false;
            settings.fast_loads = true;
            let (id, name) = match mode {
                RoomMode::GameCube => ("room-retry", "Room retry"),
                RoomMode::Pc => ("baby-menu", "Baby menu"),
            };
            settings.mods = vec![podrace_proto::RoomMod {
                id: id.into(),
                name: name.into(),
                version: "1.1".into(),
                hash: "ffff".into(),
            }];
            settings.code_names = vec!["Nocuts Noships 3.9".into()];
        }),
        ("room-ready", |a, mode| {
            enter_room(a, mode, 0, true);
            let lobby = a.lobby.as_mut().unwrap();
            lobby.ready = true;
            lobby.code = Some("WWWW".into());
            lobby.peer.as_mut().unwrap().player.name = "A really long name here!".into();
            a.settings.delay = 6;
            a.settings.pc_resolution = Some((1920, 1080));
        }),
        ("room-playing", |a, mode| {
            enter_room(a, mode, 0, true);
            let lobby = a.lobby.as_mut().unwrap();
            lobby.offline = true;
            a.run = Some(crate::Run {
                generation: 1, mode, game: None, swapped: false, spectate: false,
                status: "connecting".into(), detail: String::new(), stopping: false,
                stop_reason: None, playing: true, desync: None,
                repairs: vec!["frame 1200".into()], peer_ended: false,
                watcher_left: false, path: String::new(), replay: None,
            });
        }),
        ("room-spectate", |a, mode| {
            enter_room(a, mode, 0, true);
            let lobby = a.lobby.as_mut().unwrap();
            lobby.spectator = true;
            lobby.room_settings.spectator = true;
            lobby.room_settings.code_names = vec!["Nocuts Noships 3.9".into(), "Baby Menu".into()];
        }),
        ("room-alone", |a, mode| {
            enter_room(a, mode, 0, false);
            a.log.clear();
        }),
    ];
    let mut jobs = Vec::new();
    for &(name, setup) in shots {
        if only.as_ref().is_some_and(|only| only != name) {
            continue;
        }
        for (game, mode) in [("gc", RoomMode::GameCube), ("pc", RoomMode::Pc)] {
            if match game {
                "pc" => name.starts_with("codes") || name == "room-spectate",
                _ => name == "playing",
            } {
                continue;
            }
            // The tall one shows what the window scrolls to.
            let tall = if name == "advanced" { 2100 } else { 1500 };
            for (w, h, size) in SIZES
                .map(|(w, h)| (w, h, format!("{w}x{h}")))
                .into_iter()
                .chain([(if name == "advanced" { 820 } else { 1000 }, tall, "tall".to_string())])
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
                let img = rasterize_egui(*w, *h, |ui| {
                    if *name == "advanced" {
                        egui::collapsing_header::CollapsingState::load_with_default_open(
                            ui.ctx(), advanced_id(app.settings.play_pc), true,
                        ).store(ui.ctx());
                    }
                    app.draw(ui);
                });
                img.save(out.join(format!("page_{name}_{game}_{size}.png"))).unwrap();
            });
        }
    });
    let _ = std::fs::remove_dir_all(&dir);
}

/// The sidebar in a room, with a badge, an update button and the game switch off.
#[test]
#[ignore]
fn render_sidebar_previews() {
    let out = std::env::var("PODRACE_UI_SNAPSHOT_DIR")
        .map(std::path::PathBuf::from)
        .unwrap_or_else(|_| std::env::temp_dir().join("podrace-ui-preview"));
    std::fs::create_dir_all(&out).unwrap();
    let dir = std::env::temp_dir().join(format!("podrace-ui-sidebar-{}", std::process::id()));

    for (w, h) in SIZES {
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
