//! Podrace: finds your co-op partner, then starts both games together over a rollback link.

#![cfg_attr(not(debug_assertions), windows_subsystem = "windows")]

mod controls;
mod disc;
mod game;
mod net;
mod settings;

use std::net::SocketAddr;
use std::sync::mpsc::{Receiver, Sender};
use std::sync::Arc;

use eframe::egui;
use podrace_proto::{normalize_code, ClientMsg, PlayerInfo, ServerMsg};

use disc::DiscId;
use game::{Game, LinkPlan};
use settings::{Dirs, Settings};

pub const VERSION: &str = env!("CARGO_PKG_VERSION");

pub enum Event {
    Server(ServerMsg),
    Disconnected(Option<String>),
    GameSignal(serde_json::Value),
    GameStatus(String, String),
    GameExited(Option<i32>),
}

struct Peer {
    seat: u8,
    id: String,
    player: PlayerInfo,
    ready: bool,
}

struct Lobby {
    room: net::Room,
    code: Option<String>,
    seat: u8,
    id: String,
    peer: Option<Peer>,
    ready: bool,
    chat: String,
    /// The room server went away mid-race: the race carries on over its own link.
    offline: bool,
}

struct Race {
    game: Game,
    status: String,
    detail: String,
    /// Podrace asked the game to stop.
    stopping: bool,
    /// Both games have exchanged inputs.
    playing: bool,
    /// The other player's game ended first.
    peer_ended: bool,
    /// How the link reaches the other player ("direct host/host 23 ms").
    path: String,
}

struct App {
    dirs: Dirs,
    settings: Settings,
    events_tx: Sender<Event>,
    events_rx: Receiver<Event>,
    wake: Arc<dyn Fn() + Send + Sync>,
    disc_id: Option<DiscId>,
    join_code: String,
    host_here: bool,
    hosted: Option<tokio::runtime::Runtime>,
    lobby: Option<Lobby>,
    race: Option<Race>,
    pending_signals: Vec<serde_json::Value>,
    log: Vec<String>,
    error: Option<String>,
    notice: Option<String>,
}

impl App {
    fn new(cc: &eframe::CreationContext<'_>) -> Self {
        style(&cc.egui_ctx);
        let dirs = settings::dirs();
        let settings = Settings::load(&dirs);
        let _ = controls::ensure_defaults(&dirs.user);
        let (events_tx, events_rx) = std::sync::mpsc::channel();
        let ctx = cc.egui_ctx.clone();
        let disc_id = settings.disc.as_deref().and_then(disc::read_id);
        Self {
            dirs,
            settings,
            events_tx,
            events_rx,
            wake: Arc::new(move || ctx.request_repaint()),
            disc_id,
            join_code: String::new(),
            host_here: false,
            hosted: None,
            lobby: None,
            race: None,
            pending_signals: Vec::new(),
            log: Vec::new(),
            error: None,
            notice: None,
        }
    }

    fn player(&self) -> PlayerInfo {
        PlayerInfo {
            name: self.settings.name.trim().to_string(),
            version: VERSION.to_string(),
            game: self.disc_id.as_ref().map(|d| d.game.clone()),
            revision: self.disc_id.as_ref().map(|d| d.revision),
        }
    }

    fn ready_to_connect(&self) -> Result<(), String> {
        if self.settings.name.trim().is_empty() {
            return Err("Enter your name.".into());
        }
        match &self.disc_id {
            None => return Err("Choose your LEGO Star Wars disc image.".into()),
            Some(id) if id.game != disc::LSW1 => {
                return Err(format!(
                    "That disc is {}, not LEGO Star Wars: The Video Game (USA, {}).",
                    id.game,
                    disc::LSW1
                ))
            }
            _ => {}
        }
        if game::find_emulator(&self.settings).is_none() {
            return Err(
                "The emulator (podrace-emu) isn't beside Podrace. Set it under Advanced.".into(),
            );
        }
        if !self.host_here && self.settings.server.trim().is_empty() {
            return Err("Enter a room server, or host the room on this computer.".into());
        }
        Ok(())
    }

    fn connect(&mut self, room: Option<String>) {
        self.error = None;
        if let Err(e) = self.ready_to_connect() {
            self.error = Some(e);
            return;
        }
        self.settings.save(&self.dirs);
        let url = if self.host_here && room.is_none() {
            if let Err(e) = self.start_hosting() {
                self.error = Some(e);
                return;
            }
            vec![format!("ws://127.0.0.1:{}", self.settings.host_port)]
        } else {
            net::server_urls(&self.settings.server)
        };
        let wake = self.wake.clone();
        let room_conn = net::connect(
            url,
            room,
            self.player(),
            self.events_tx.clone(),
            move || wake(),
        );
        self.log.clear();
        self.lobby = Some(Lobby {
            room: room_conn,
            code: None,
            seat: 0,
            id: String::new(),
            peer: None,
            ready: false,
            chat: String::new(),
            offline: false,
        });
    }

    fn start_hosting(&mut self) -> Result<(), String> {
        if self.hosted.is_some() {
            return Ok(());
        }
        let addr = SocketAddr::from(([0, 0, 0, 0], self.settings.host_port));
        let runtime = tokio::runtime::Builder::new_multi_thread()
            .worker_threads(1)
            .enable_all()
            .build()
            .map_err(|e| e.to_string())?;
        let listener = runtime
            .block_on(tokio::net::TcpListener::bind(addr))
            .map_err(|e| format!("Couldn't open port {}: {e}", self.settings.host_port))?;
        runtime.spawn(podrace_server::serve(listener));
        self.hosted = Some(runtime);
        Ok(())
    }

    fn leave(&mut self) {
        if let Some(race) = &self.race {
            race.game.stop("the other player left the room");
        }
        self.lobby = None;
        if let Some(runtime) = self.hosted.take() {
            runtime.shutdown_background();
        }
    }

    fn compatible(&self, peer: &PlayerInfo) -> Result<(), String> {
        if peer.version != VERSION {
            return Err(format!(
                "{} runs Podrace {}, you run {VERSION}: both need the same release.",
                peer.name, peer.version
            ));
        }
        let mine = self.player();
        if peer.game.as_deref() != Some(disc::LSW1) {
            return Err(format!("{}'s disc isn't LEGO Star Wars (USA).", peer.name));
        }
        if peer.revision != mine.revision {
            return Err(format!(
                "{} has disc revision {}, you have {}.",
                peer.name,
                peer.revision.unwrap_or(0),
                mine.revision.unwrap_or(0)
            ));
        }
        Ok(())
    }

    fn handle(&mut self, event: Event) {
        match event {
            Event::Server(msg) => self.on_server(msg),
            Event::Disconnected(reason) => {
                if let (Some(lobby), Some(_)) = (&mut self.lobby, &self.race) {
                    lobby.offline = true;
                    self.log.push(
                        "Lost the room server. The race carries on; you'll leave the room when it ends."
                            .into(),
                    );
                    return;
                }
                if let Some(reason) = reason {
                    self.error = Some(reason);
                }
                if self.lobby.is_some() {
                    self.leave();
                }
            }
            Event::GameSignal(data) => {
                if let Some(lobby) = &self.lobby {
                    lobby.room.send(ClientMsg::Signal { data });
                }
            }
            Event::GameStatus(status, detail) => {
                if status == "ended" {
                    let peer_ended = self.race.as_ref().is_some_and(|r| r.peer_ended);
                    if !peer_ended {
                        if let Some(lobby) = &self.lobby {
                            lobby.room.send(ClientMsg::Ended {
                                reason: detail.clone(),
                            });
                        }
                    }
                    self.log.push(if detail == "stopped" {
                        "You stopped the race.".to_string()
                    } else {
                        format!("Race over: {detail}.")
                    });
                }
                if let Some(race) = &mut self.race {
                    match status.as_str() {
                        "playing" => race.playing = true,
                        "linked" => race.path = detail.clone(),
                        _ => {}
                    }
                    // The link reports its path whenever it changes; once both games are
                    // playing, that doesn't change what the race is doing.
                    if !(race.playing && status == "linked") {
                        race.status = status;
                        race.detail = detail;
                    }
                }
            }
            Event::GameExited(code) => {
                if let Some(race) = self.race.take() {
                    if race.status != "ended" {
                        let reason = match code {
                            _ if race.stopping => "stopped".to_string(),
                            Some(0) => "the game was closed".to_string(),
                            Some(code) => format!("the emulator stopped (code {code})"),
                            None => "the emulator crashed".to_string(),
                        };
                        if !race.peer_ended {
                            if let Some(lobby) = &self.lobby {
                                lobby.room.send(ClientMsg::Ended {
                                    reason: reason.clone(),
                                });
                            }
                        }
                        self.log.push(format!(
                            "Race over: {reason}. Log: {}",
                            race.game.log.display()
                        ));
                    }
                }
                if self.lobby.as_ref().is_some_and(|l| l.offline) {
                    self.leave();
                    self.error = Some("Lost the room server.".into());
                }
            }
        }
    }

    fn on_server(&mut self, msg: ServerMsg) {
        let Some(lobby) = &mut self.lobby else { return };
        match msg {
            ServerMsg::Joined { room, seat, id } => {
                self.log.push(if seat == 0 {
                    format!("Room {room} is open. Send your partner the code.")
                } else {
                    format!("Joined room {room}.")
                });
                lobby.code = Some(room);
                lobby.seat = seat;
                lobby.id = id;
            }
            ServerMsg::Peer { seat, id, player } => {
                self.log
                    .push(format!("{} is here (port {}).", player.name, seat + 1));
                lobby.peer = Some(Peer {
                    seat,
                    id,
                    player,
                    ready: false,
                });
            }
            ServerMsg::PeerLeft => {
                if let Some(peer) = lobby.peer.take() {
                    self.log.push(format!("{} left.", peer.player.name));
                }
                lobby.ready = false;
            }
            ServerMsg::PeerReady { ready } => {
                if let Some(peer) = &mut lobby.peer {
                    peer.ready = ready;
                }
            }
            ServerMsg::Start { delay, race } => {
                lobby.ready = false;
                if let Some(peer) = &mut lobby.peer {
                    peer.ready = false;
                }
                self.start_race(delay, race);
            }
            ServerMsg::PeerEnded { reason } => {
                let name = lobby
                    .peer
                    .as_ref()
                    .map(|p| p.player.name.clone())
                    .unwrap_or_default();
                let why = if reason == "stopped" {
                    format!("{name} stopped the race")
                } else {
                    format!("{name}'s game ended: {reason}")
                };
                match &mut self.race {
                    // Ours ends too, saying why: the games can't go on apart.
                    Some(race) if race.status != "ended" && !race.stopping => {
                        race.stopping = true;
                        race.peer_ended = true;
                        race.game.stop(&why);
                    }
                    Some(_) => {}
                    None => self.log.push(format!("{why}.")),
                }
            }
            ServerMsg::Signal { data } => match &self.race {
                Some(race) => race.game.signal(&data),
                None => self.pending_signals.push(data),
            },
            ServerMsg::Chat { text } => {
                let name = lobby
                    .peer
                    .as_ref()
                    .map(|p| p.player.name.clone())
                    .unwrap_or_default();
                self.log.push(format!("{name}: {text}"));
            }
            ServerMsg::Error { message } => self.error = Some(message),
        }
    }

    fn start_race(&mut self, delay: u8, race: String) {
        let Some(lobby) = &self.lobby else { return };
        let Some(peer) = &lobby.peer else { return };
        if self.race.is_some() {
            return;
        }
        let Some(emulator) = game::find_emulator(&self.settings) else {
            self.error = Some("The emulator isn't beside Podrace.".into());
            return;
        };
        let plan = LinkPlan {
            seat: lobby.seat,
            me: lobby.id.clone(),
            peer: peer.id.clone(),
            race,
            delay,
        };
        let _ = controls::ensure_defaults(&self.dirs.user);
        match Game::start(
            &emulator,
            &self.settings,
            &self.dirs.user,
            &plan,
            self.events_tx.clone(),
            self.wake.clone(),
        ) {
            Ok(game) => {
                for data in self.pending_signals.drain(..) {
                    game.signal(&data);
                }
                self.log
                    .push(format!("Race started with input delay {delay}."));
                self.race = Some(Race {
                    game,
                    status: "starting".into(),
                    detail: String::new(),
                    stopping: false,
                    playing: false,
                    peer_ended: false,
                    path: String::new(),
                });
            }
            Err(e) => {
                lobby.room.send(ClientMsg::Ended {
                    reason: "couldn't start the emulator".into(),
                });
                self.error = Some(e);
            }
        }
        self.pending_signals.clear();
    }
}

fn style(ctx: &egui::Context) {
    ctx.set_visuals(egui::Visuals::dark());
    ctx.all_styles_mut(|style| {
        style.spacing.item_spacing = egui::vec2(8.0, 8.0);
        style.spacing.button_padding = egui::vec2(12.0, 6.0);
        for (text_style, size) in [
            (egui::TextStyle::Body, 15.0),
            (egui::TextStyle::Button, 15.0),
            (egui::TextStyle::Heading, 24.0),
            (egui::TextStyle::Small, 12.0),
        ] {
            if let Some(font) = style.text_styles.get_mut(&text_style) {
                font.size = size;
            }
        }
    });
}

const ACCENT: egui::Color32 = egui::Color32::from_rgb(0xf5, 0xa5, 0x24);
const GOOD: egui::Color32 = egui::Color32::from_rgb(0x5c, 0xd6, 0x7a);
const BAD: egui::Color32 = egui::Color32::from_rgb(0xff, 0x6b, 0x6b);

impl eframe::App for App {
    fn logic(&mut self, _ctx: &egui::Context, _frame: &mut eframe::Frame) {
        while let Ok(event) = self.events_rx.try_recv() {
            self.handle(event);
        }
    }

    fn ui(&mut self, ui: &mut egui::Ui, _frame: &mut eframe::Frame) {
        egui::Panel::top("title").show(ui, |ui| {
            ui.add_space(6.0);
            ui.horizontal(|ui| {
                ui.heading(egui::RichText::new("Podrace").color(ACCENT).strong());
                ui.label(
                    egui::RichText::new("rollback co-op for LEGO Star Wars: The Video Game").weak(),
                );
                ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                    ui.label(egui::RichText::new(format!("v{VERSION}")).weak().small());
                });
            });
            ui.add_space(4.0);
        });
        egui::CentralPanel::default().show(ui, |ui| {
            egui::ScrollArea::vertical().show(ui, |ui| {
                if let Some(error) = &self.error {
                    ui.colored_label(BAD, error);
                }
                if let Some(notice) = &self.notice {
                    ui.colored_label(GOOD, notice);
                }
                if self.lobby.is_some() {
                    self.lobby_ui(ui);
                } else {
                    self.home_ui(ui);
                }
            });
        });
    }

    fn on_exit(&mut self, _gl: Option<&eframe::glow::Context>) {
        self.settings.save(&self.dirs);
        if let Some(race) = &self.race {
            race.game.stop("the other player closed Podrace");
        }
    }
}

impl App {
    fn home_ui(&mut self, ui: &mut egui::Ui) {
        egui::Grid::new("you")
            .num_columns(2)
            .spacing([12.0, 10.0])
            .show(ui, |ui| {
                ui.label("Your name");
                ui.add(
                    egui::TextEdit::singleline(&mut self.settings.name)
                        .desired_width(240.0)
                        .char_limit(24),
                );
                ui.end_row();

                ui.label("Game disc");
                ui.horizontal(|ui| {
                    let shown = self
                        .settings
                        .disc
                        .as_ref()
                        .and_then(|p| p.file_name())
                        .map(|n| n.to_string_lossy().into_owned())
                        .unwrap_or_else(|| "none chosen".into());
                    ui.label(shown);
                    if ui.button("Browse…").clicked() {
                        if let Some(path) = rfd::FileDialog::new()
                            .add_filter("GameCube disc", &["iso", "gcm", "rvz", "wia", "ciso"])
                            .pick_file()
                        {
                            self.disc_id = disc::read_id(&path);
                            self.settings.disc = Some(path);
                            self.settings.save(&self.dirs);
                        }
                    }
                });
                ui.end_row();

                ui.label("");
                match &self.disc_id {
                    Some(id) if id.game == disc::LSW1 => ui.colored_label(
                        GOOD,
                        format!(
                            "LEGO Star Wars: The Video Game ({}, revision {})",
                            id.game, id.revision
                        ),
                    ),
                    Some(id) => ui.colored_label(
                        BAD,
                        format!("{} isn't LEGO Star Wars (USA, GL5E4F)", id.game),
                    ),
                    None if self.settings.disc.is_some() => ui.colored_label(
                        BAD,
                        "Can't read that disc image (use ISO, RVZ, WIA or CISO)",
                    ),
                    None => ui.label(""),
                };
                ui.end_row();

                ui.label("Room server");
                ui.add_enabled(
                    !self.host_here,
                    egui::TextEdit::singleline(&mut self.settings.server)
                        .hint_text("address, e.g. podrace.example.org or 203.0.113.5")
                        .desired_width(320.0),
                );
                ui.end_row();

                ui.label("");
                ui.checkbox(
                &mut self.host_here,
                format!("Host the room on this computer (port {})", self.settings.host_port),
            )
            .on_hover_text(
                "Your partner enters your address as their room server. Needs the port open to \
                 them: same network, a VPN like Tailscale, or a forwarded TCP port.",
            );
                ui.end_row();
            });

        ui.add_space(8.0);
        ui.horizontal(|ui| {
            if ui
                .add(
                    egui::Button::new(egui::RichText::new("Host a race").strong())
                        .fill(ACCENT.gamma_multiply(0.35)),
                )
                .clicked()
            {
                self.connect(None);
            }
            ui.separator();
            ui.add(
                egui::TextEdit::singleline(&mut self.join_code)
                    .hint_text("ROOM")
                    .char_limit(9)
                    .desired_width(70.0),
            );
            if ui.button("Join").clicked() {
                match normalize_code(&self.join_code) {
                    Some(code) => {
                        let host_here = std::mem::replace(&mut self.host_here, false);
                        self.connect(Some(code));
                        self.host_here = host_here;
                    }
                    None => self.error = Some("A room code is four letters.".into()),
                }
            }
        });

        ui.add_space(12.0);
        self.controls_ui(ui);
        self.advanced_ui(ui);
    }

    fn controls_ui(&mut self, ui: &mut egui::Ui) {
        egui::CollapsingHeader::new("Controls")
            .default_open(false)
            .show(ui, |ui| {
                ui.label(
                "Port 1 of the emulator is yours, from the keyboard or the first gamepad. Reset \
                 presses the console's reset button for both players on the same frame: use it on \
                 an episode's last status screen to skip the ending.",
            );
                let reset =
                    controls::reset_binding(&self.dirs.user).unwrap_or_else(|| "not bound".into());
                ui.label(format!("Reset: {reset}"));
                ui.horizontal_wrapped(|ui| {
                    for dir in controls::dolphin_config_dirs() {
                        if ui
                            .button("Copy my Dolphin controller settings")
                            .on_hover_text(dir.display().to_string())
                            .clicked()
                        {
                            match controls::import_from_dolphin(&self.dirs.user, &dir) {
                                Ok(note) => self.notice = Some(note),
                                Err(e) => self.error = Some(format!("Couldn't copy them: {e}")),
                            }
                        }
                    }
                    if ui.button("Use Podrace's defaults").clicked() {
                        match controls::reset_defaults(&self.dirs.user) {
                            Ok(()) => {
                                self.notice =
                                    Some("Controls are back to Podrace's defaults.".into())
                            }
                            Err(e) => self.error = Some(e.to_string()),
                        }
                    }
                    if ui.button("Open the config folder").clicked() {
                        open_path(&controls::config_dir(&self.dirs.user));
                    }
                });
                ui.label(
                egui::RichText::new(
                    "Mappings are Dolphin's GCPadNew.ini and Hotkeys.ini (General/Reset). Keyboard \
                     default: arrows move, X = A, Z = B, C = X, S = Y, Enter = Start, R = Reset.",
                )
                .weak()
                .small(),
            );
            });
    }

    fn advanced_ui(&mut self, ui: &mut egui::Ui) {
        egui::CollapsingHeader::new("Video").show(ui, |ui| {
            egui::Grid::new("video").num_columns(2).show(ui, |ui| {
                ui.label("Backend");
                egui::ComboBox::from_id_salt("backend")
                    .selected_text(
                        settings::backends()
                            .iter()
                            .find(|(id, _)| *id == self.settings.backend)
                            .map(|(_, name)| *name)
                            .unwrap_or(self.settings.backend.as_str()),
                    )
                    .show_ui(ui, |ui| {
                        for (id, name) in settings::backends() {
                            ui.selectable_value(&mut self.settings.backend, id.to_string(), *name);
                        }
                    });
                ui.end_row();
                ui.label("Resolution");
                egui::ComboBox::from_id_salt("resolution")
                    .selected_text(format!("{}x native", self.settings.resolution))
                    .show_ui(ui, |ui| {
                        for scale in 1..=6u8 {
                            ui.selectable_value(
                                &mut self.settings.resolution,
                                scale,
                                format!("{scale}x ({}p)", 480 * scale as u32),
                            );
                        }
                    });
                ui.end_row();
                ui.label("");
                ui.checkbox(&mut self.settings.fullscreen, "Fullscreen");
                ui.end_row();
                ui.label("Frame meter");
                const PERF: [(&str, &str); 3] = [
                    ("off", "Off"),
                    ("fps", "FPS"),
                    ("detailed", "FPS and frame times"),
                ];
                let current = PERF
                    .iter()
                    .find(|(id, _)| *id == self.settings.perf)
                    .map_or("Off", |p| p.1);
                egui::ComboBox::from_id_salt("perf")
                    .selected_text(current)
                    .show_ui(ui, |ui| {
                        for (id, name) in PERF {
                            ui.selectable_value(&mut self.settings.perf, id.to_string(), name);
                        }
                    });
                ui.end_row();
            });
        });
        egui::CollapsingHeader::new("Advanced").show(ui, |ui| {
            egui::Grid::new("advanced").num_columns(2).show(ui, |ui| {
                ui.label("STUN server");
                ui.text_edit_singleline(&mut self.settings.stun);
                ui.end_row();
                ui.label("TURN relay");
                ui.add(
                    egui::TextEdit::singleline(&mut self.settings.turn)
                        .hint_text("host:port (optional)"),
                );
                ui.end_row();
                ui.label("TURN user");
                ui.text_edit_singleline(&mut self.settings.turn_user);
                ui.end_row();
                ui.label("TURN password");
                ui.add(egui::TextEdit::singleline(&mut self.settings.turn_pass).password(true));
                ui.end_row();
                ui.label("Hosting port");
                ui.add(egui::DragValue::new(&mut self.settings.host_port).range(1024..=65535));
                ui.end_row();
                ui.label("Emulator");
                ui.horizontal(|ui| {
                    let found = game::find_emulator(&self.settings);
                    ui.label(
                        found
                            .as_ref()
                            .map(|p| p.display().to_string())
                            .unwrap_or_else(|| "not found".into()),
                    );
                    if ui.button("Choose…").clicked() {
                        if let Some(path) = rfd::FileDialog::new().pick_file() {
                            self.settings.emulator = Some(path);
                        }
                    }
                });
                ui.end_row();
            });
            if ui
                .button("Open the emulator's folder (logs, saves)")
                .clicked()
            {
                let _ = std::fs::create_dir_all(&self.dirs.user);
                open_path(&self.dirs.user);
            }
        });
    }

    fn lobby_ui(&mut self, ui: &mut egui::Ui) {
        let mut leave = false;
        let mut send = Vec::new();
        let peer_problem = {
            let lobby = self.lobby.as_ref().unwrap();
            lobby
                .peer
                .as_ref()
                .and_then(|p| self.compatible(&p.player).err())
        };
        let racing = self.race.is_some();
        let lobby = self.lobby.as_mut().unwrap();

        match &lobby.code {
            None => {
                ui.horizontal(|ui| {
                    ui.spinner();
                    ui.label("Connecting to the room server…");
                });
            }
            Some(code) => {
                let row = egui::vec2(ui.available_width(), 44.0);
                ui.allocate_ui_with_layout(
                    row,
                    egui::Layout::left_to_right(egui::Align::Center),
                    |ui| {
                        ui.label("Room");
                        ui.label(
                            egui::RichText::new(code)
                                .size(32.0)
                                .strong()
                                .color(ACCENT)
                                .monospace(),
                        );
                        if ui.button("Copy").clicked() {
                            ui.ctx().copy_text(code.clone());
                        }
                    },
                );
            }
        }
        ui.separator();

        egui::Grid::new("players")
            .num_columns(3)
            .spacing([16.0, 8.0])
            .show(ui, |ui| {
                let me = format!("{} (you)", self.settings.name.trim());
                let mine = (lobby.seat, me, lobby.ready);
                let theirs = lobby
                    .peer
                    .as_ref()
                    .map(|p| (p.seat, p.player.name.clone(), p.ready));
                let mut rows = vec![Some(mine)];
                rows.push(theirs);
                rows.sort_by_key(|r| r.as_ref().map(|r| r.0).unwrap_or(1));
                for (i, row) in rows.into_iter().enumerate() {
                    match row {
                        Some((seat, name, ready)) => {
                            ui.label(egui::RichText::new(format!("P{}", seat + 1)).strong());
                            ui.label(name);
                            if racing {
                                ui.colored_label(GOOD, "racing");
                            } else if ready {
                                ui.colored_label(GOOD, "ready");
                            } else {
                                ui.label(egui::RichText::new("not ready").weak());
                            }
                        }
                        None => {
                            ui.label(egui::RichText::new(format!("P{}", i + 1)).strong());
                            ui.label(egui::RichText::new("waiting for your partner…").weak());
                            ui.label("");
                        }
                    }
                    ui.end_row();
                }
            });
        if let Some(problem) = &peer_problem {
            ui.colored_label(BAD, problem);
        }

        ui.add_space(6.0);
        if let Some(race) = &mut self.race {
            let (color, text) = match race.status.as_str() {
                "starting" => (ACCENT, "Starting the game…".to_string()),
                "preparing" => (
                    ACCENT,
                    format!("Preparing shaders ({}), first run only…", race.detail),
                ),
                "linking" if race.playing => (BAD, "Lost the link, reconnecting…".to_string()),
                "linking" => (ACCENT, "Finding a path to your partner…".to_string()),
                "linked" => (
                    GOOD,
                    format!(
                        "{} Waiting for your partner's game…",
                        describe_path(&race.detail)
                    ),
                ),
                "playing" if race.path.is_empty() => (GOOD, "Racing!".to_string()),
                "playing" => (GOOD, format!("Racing! {}", describe_path(&race.path))),
                "ended" => (BAD, format!("Race over: {}", race.detail)),
                other => (ACCENT, other.to_string()),
            };
            ui.colored_label(color, text);
            if ui
                .add_enabled(!race.stopping, egui::Button::new("Stop the game"))
                .clicked()
            {
                race.stopping = true;
                race.game.stop("stopped");
            }
        } else {
            ui.horizontal(|ui| {
                let can_ready = lobby.peer.is_some() && peer_problem.is_none();
                let label = if lobby.ready { "Not ready" } else { "Ready" };
                if ui
                    .add_enabled(can_ready, egui::Button::new(label))
                    .clicked()
                {
                    lobby.ready = !lobby.ready;
                    send.push(ClientMsg::Ready { ready: lobby.ready });
                }
                if lobby.seat == 0 {
                    ui.separator();
                    ui.label("Input delay");
                    ui.add(egui::Slider::new(&mut self.settings.delay, 1..=6).suffix(" frames"))
                        .on_hover_text(
                            "Frames between a press and the game seeing it, the same for both of \
                             you. Lower feels sharper but rolls back more on a long link: 2 suits \
                             most connections, 3-4 for players far apart.",
                        );
                    let both_ready = lobby.ready && lobby.peer.as_ref().is_some_and(|p| p.ready);
                    if ui
                        .add_enabled(
                            both_ready,
                            egui::Button::new(egui::RichText::new("Start race").strong())
                                .fill(ACCENT.gamma_multiply(0.35)),
                        )
                        .clicked()
                    {
                        send.push(ClientMsg::Start {
                            delay: self.settings.delay,
                        });
                    }
                } else {
                    ui.label(egui::RichText::new("The host starts the race.").weak());
                }
            });
        }

        ui.separator();
        egui::ScrollArea::vertical()
            .max_height(180.0)
            .stick_to_bottom(true)
            .show(ui, |ui| {
                for line in &self.log {
                    ui.label(line);
                }
            });
        ui.horizontal(|ui| {
            let response = ui.add(
                egui::TextEdit::singleline(&mut lobby.chat)
                    .hint_text("Say something")
                    .desired_width(320.0),
            );
            let enter = response.lost_focus() && ui.input(|i| i.key_pressed(egui::Key::Enter));
            if (ui.button("Send").clicked() || enter) && !lobby.chat.trim().is_empty() {
                let text = std::mem::take(&mut lobby.chat);
                self.log
                    .push(format!("{}: {text}", self.settings.name.trim()));
                send.push(ClientMsg::Chat { text });
                response.request_focus();
            }
        });
        ui.add_space(8.0);
        if ui
            .add_enabled(!racing, egui::Button::new("Leave the room"))
            .clicked()
        {
            leave = true;
        }
        for msg in send {
            lobby.room.send(msg);
        }
        if leave {
            self.leave();
        }
    }
}

/// The link's path ("direct host/srflx 23 ms", "relay ...") in words.
fn describe_path(path: &str) -> String {
    let rtt = path
        .split_whitespace()
        .rev()
        .nth(1)
        .filter(|_| path.ends_with(" ms"))
        .and_then(|n| n.parse::<i64>().ok())
        .filter(|&ms| ms >= 0);
    let how = if path.starts_with("relay") {
        "Connected through a relay"
    } else {
        "Connected directly"
    };
    match rtt {
        Some(ms) => format!("{how}, {ms} ms round trip."),
        None => format!("{how}."),
    }
}

fn open_path(path: &std::path::Path) {
    let _ = std::fs::create_dir_all(path);
    let program = if cfg!(windows) {
        "explorer"
    } else if cfg!(target_os = "macos") {
        "open"
    } else {
        "xdg-open"
    };
    let _ = std::process::Command::new(program).arg(path).spawn();
}

fn main() -> eframe::Result<()> {
    let options = eframe::NativeOptions {
        viewport: egui::ViewportBuilder::default()
            .with_title("Podrace")
            .with_inner_size([620.0, 640.0])
            .with_min_inner_size([480.0, 420.0]),
        ..Default::default()
    };
    eframe::run_native(
        "Podrace",
        options,
        Box::new(|cc| Ok(Box::new(App::new(cc)))),
    )
}
