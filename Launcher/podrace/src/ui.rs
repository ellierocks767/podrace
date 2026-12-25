//! Barlow for body text and Podrace Menu for titles, headings, seat badges and room codes.

use eframe::egui::{
    self, Align, Align2, Color32, CornerRadius, FontFamily, FontId, Layout, Margin, Pos2, Rect,
    RichText, Sense, Stroke, Vec2,
};
use podrace_proto::{normalize_code, ClientMsg};

use crate::art;
use crate::codes::{self, Code};
use crate::settings::{self, DEFAULT_SERVER};
use crate::{
    adapter, controls, describe_path, disc, game, open_path, open_url, pc, pc_linux, pc_replays,
    replays, update, App, Page, RoomMode, VERSION,
};

/// The gold of the game's studs and menus.
pub const ACCENT: Color32 = Color32::from_rgb(0xff, 0xc2, 0x2e);
pub const GOOD: Color32 = Color32::from_rgb(0x5c, 0xd1, 0x72);
pub const BAD: Color32 = Color32::from_rgb(0xff, 0x6b, 0x5e);
const BG: Color32 = Color32::from_rgb(0x12, 0x11, 0x10);
const SIDEBAR: Color32 = Color32::from_rgb(0x0b, 0x0a, 0x09);
/// Cards.
const SURFACE: Color32 = Color32::from_rgb(0x1a, 0x19, 0x17);
/// Buttons and other things on a card.
const RAISED: Color32 = Color32::from_rgb(0x26, 0x24, 0x21);
const HOVER: Color32 = Color32::from_rgb(0x30, 0x2d, 0x29);
/// Text fields.
const WELL: Color32 = Color32::from_rgb(0x0d, 0x0c, 0x0b);
const EDGE: Color32 = Color32::from_rgb(0x2b, 0x29, 0x25);
const EDGE_HOVER: Color32 = Color32::from_rgb(0x4a, 0x46, 0x3f);
const TEXT: Color32 = Color32::from_rgb(0xf2, 0xee, 0xe6);
const WEAK: Color32 = Color32::from_rgb(0x9c, 0x96, 0x8b);
const FAINT: Color32 = Color32::from_rgb(0x5e, 0x5a, 0x53);
/// Text on a gold fill.
const INK: Color32 = Color32::from_rgb(0x1c, 0x13, 0x00);
/// The game's player colors: P1 blue, P2 green.
const SEAT: [Color32; 2] = [
    Color32::from_rgb(0x4b, 0x8d, 0xff),
    Color32::from_rgb(0x45, 0xd1, 0x58),
];
/// A lobby seat: seat number, name, ready, codes.
type Seat = (u8, String, bool, Option<String>);

/// The heading font, Barlow Condensed Bold.
fn display(size: f32) -> FontId {
    FontId::new(size, FontFamily::Name(art::DISPLAY.into()))
}

pub fn style(ctx: &egui::Context) {
    art::fonts(ctx);
    ctx.set_theme(egui::ThemePreference::Dark);
    let mut v = egui::Visuals::dark();
    v.panel_fill = BG;
    v.window_fill = SURFACE;
    v.window_stroke = Stroke::new(1.0, EDGE);
    v.extreme_bg_color = WELL;
    v.text_edit_bg_color = Some(WELL);
    v.faint_bg_color = SURFACE;
    v.hyperlink_color = ACCENT;
    v.selection.bg_fill = ACCENT.gamma_multiply(0.35);
    v.selection.stroke = Stroke::new(1.0, ACCENT);
    v.window_corner_radius = CornerRadius::same(8);
    v.menu_corner_radius = CornerRadius::same(8);
    v.window_shadow = egui::epaint::Shadow::NONE;
    v.popup_shadow = egui::epaint::Shadow {
        offset: [0, 6],
        blur: 18,
        spread: 0,
        color: Color32::from_black_alpha(120),
    };
    let w = &mut v.widgets;
    for state in [
        &mut w.noninteractive,
        &mut w.inactive,
        &mut w.hovered,
        &mut w.active,
        &mut w.open,
    ] {
        state.corner_radius = CornerRadius::same(6);
        state.expansion = 0.0;
    }
    w.noninteractive.bg_stroke = Stroke::new(1.0, EDGE);
    w.noninteractive.fg_stroke = Stroke::new(1.0, TEXT);
    w.inactive.bg_fill = RAISED;
    w.inactive.weak_bg_fill = RAISED;
    w.inactive.fg_stroke = Stroke::new(1.0, TEXT);
    w.inactive.bg_stroke = Stroke::new(1.0, EDGE);
    w.hovered.bg_fill = HOVER;
    w.hovered.weak_bg_fill = HOVER;
    w.hovered.fg_stroke = Stroke::new(1.0, TEXT);
    w.hovered.bg_stroke = Stroke::new(1.0, EDGE_HOVER);
    w.active.bg_fill = EDGE_HOVER;
    w.active.weak_bg_fill = EDGE_HOVER;
    w.active.fg_stroke = Stroke::new(1.0, TEXT);
    w.active.bg_stroke = Stroke::new(1.0, EDGE_HOVER);
    w.open.weak_bg_fill = RAISED;
    w.open.bg_stroke = Stroke::new(1.0, EDGE_HOVER);
    ctx.set_visuals(v);
    ctx.all_styles_mut(|style| {
        style.spacing.item_spacing = egui::vec2(10.0, 10.0);
        style.spacing.button_padding = egui::vec2(14.0, 7.0);
        style.spacing.interact_size.y = 32.0;
        for (text_style, size) in [
            (egui::TextStyle::Body, 15.0),
            (egui::TextStyle::Button, 15.0),
            (egui::TextStyle::Heading, 24.0),
            (egui::TextStyle::Small, 12.5),
            (egui::TextStyle::Monospace, 14.0),
        ] {
            if let Some(font) = style.text_styles.get_mut(&text_style) {
                font.size = size;
            }
        }
    });
}

impl eframe::App for App {
    fn logic(&mut self, ctx: &egui::Context, _frame: &mut eframe::Frame) {
        while let Ok(event) = self.events_rx.try_recv() {
            self.handle(event);
        }
        self.reconnect_room(ctx);
    }

    fn ui(&mut self, ui: &mut egui::Ui, _frame: &mut eframe::Frame) {
        let nav = egui::Panel::left("nav")
            .exact_size(212.0)
            .resizable(false)
            .show_separator_line(false)
            .frame(egui::Frame::new().fill(SIDEBAR).inner_margin(Margin {
                left: 14,
                right: 14,
                top: 26,
                bottom: 18,
            }))
            .show(ui, |ui| self.sidebar(ui));
        let edge = nav.response.rect;
        ui.painter()
            .vline(edge.right() - 0.5, edge.y_range(), Stroke::new(1.0, EDGE));
        self.pc_controls_shown = false;
        egui::CentralPanel::default()
            .frame(egui::Frame::new().fill(BG))
            .show(ui, |ui| match self.page {
                Page::Play => self.play_page(ui),
                Page::Codes => self.codes_page(ui),
                Page::Replays => self.replays_page(ui),
                Page::Settings => self.settings_page(ui),
                Page::Controls => self.controls_page(ui),
            });
        if !self.pc_controls_shown {
            self.pc_pads = None;
            self.pc_binding = None;
        }
        if self.settings != self.saved {
            self.settings.save(&self.dirs);
            self.saved = self.settings.clone();
            self.sync_host_room_settings();
        }
    }

    fn on_exit(&mut self, _gl: Option<&eframe::glow::Context>) {
        self.settings.save(&self.dirs);
        self.codes.save(&self.dirs);
        if let Some(run) = &mut self.run {
            run.stop("the other player closed Podrace");
        }
        if let Some(playback) = &self.playback {
            playback.game.kill();
        }
        if let Some(playback) = &mut self.pc_playback {
            playback.stopping = true;
            if let Some(game) = &playback.game {
                game.stop("closed");
            }
        }
        if let Some(solo) = &self.solo {
            solo.game.kill();
        }
        self.update_on_exit();
    }
}

// --- Pages ---------------------------------------------------------------------------------------

impl App {
    fn sidebar(&mut self, ui: &mut egui::Ui) {
        ui.horizontal(|ui| {
            ui.add_space(10.0);
            game_text(ui, "Podrace", 46.0, 0.0, ACCENT);
        });
        ui.add_space(22.0);
        let active = self.codes.active().len();
        let play = if self.pc_starting || self.pc_game.is_some() || self.run.is_some() {
            Some("playing".to_string())
        } else if self.lobby.is_some() {
            Some("in room".to_string())
        } else {
            None
        };
        let pages = [
            (Page::Play, "Play", play),
            (
                Page::Codes,
                "Gecko codes",
                (active > 0).then(|| active.to_string()),
            ),
            (
                Page::Replays,
                "Replays",
                (self.playback.is_some() || self.pc_playback.is_some()).then(|| "playing".to_string()),
            ),
            (Page::Settings, "Settings", None),
            (Page::Controls, "Controls", None),
        ];
        ui.spacing_mut().item_spacing.y = 2.0;
        for (page, label, badge) in pages {
            if nav_item(ui, label, self.page == page, badge.as_deref()).clicked() {
                self.page = page;
            }
        }

        ui.with_layout(Layout::bottom_up(Align::Min), |ui| {
            ui.spacing_mut().item_spacing.y = 4.0;
            ui.spacing_mut().interact_size.y = 18.0;
            ui.horizontal(|ui| {
                ui.add_space(10.0);
                ui.label(
                    RichText::new(format!("Podrace {VERSION}"))
                        .small()
                        .color(FAINT),
                );
            });
            self.update_line(ui);
            ui.add_space(4.0);
            let (room_ok, room_text) = match &self.lobby {
                Some(l) if l.offline && l.reconnect.is_some() => {
                    (false, "Reconnecting to the room…".to_string())
                }
                Some(l) if l.offline => (false, "Room server lost".to_string()),
                Some(l) => match &l.code {
                    Some(code) => (true, format!("In room {code}")),
                    None => (false, "Connecting…".to_string()),
                },
                None => (true, "Not in a room".to_string()),
            };
            status_line(ui, room_ok, &room_text);
            let (disc_ok, disc_text) = match &self.disc_id {
                Some(id) if id.game == disc::LSW1 => {
                    (true, format!("Disc ready, rev {}", id.revision))
                }
                Some(_) => (false, "Wrong disc".to_string()),
                None => (false, "No disc chosen".to_string()),
            };
            status_line(ui, disc_ok, &disc_text);
        });
    }

    /// A newer release, above the version: its download, or a button to put it in. Compatible
    /// launcher-only hotfixes (`ready.silent`) stay quiet here and apply automatically on close.
    fn update_line(&mut self, ui: &mut egui::Ui) {
        let Some(status) = self.update.clone() else {
            return;
        };
        if matches!(&status, update::Status::Ready(ready) if ready.silent) {
            return;
        }
        ui.add_space(2.0);
        match status {
            update::Status::Downloading(version) => {
                ui.horizontal(|ui| {
                    ui.add_space(10.0);
                    ui.spinner();
                    ui.label(
                        RichText::new(format!("Downloading Podrace {version}"))
                            .small()
                            .color(WEAK),
                    );
                });
            }
            update::Status::Ready(ready) => {
                let busy = self.busy_for_update();
                let clicked = ui
                    .add_enabled(!busy, egui::Button::new(format!("Restart for {}", ready.version)))
                    .on_hover_text(format!("Install Podrace {} and open it again.", ready.version))
                    .on_disabled_hover_text(format!(
                        "Podrace {} installs when you close Podrace, or here once the game is closed.",
                        ready.version
                    ))
                    .clicked();
                if clicked {
                    self.restart_to_update(ui.ctx());
                }
            }
            update::Status::Manual(release) => {
                let clicked = ui
                    .button(format!("Get Podrace {}", release.version))
                    .on_hover_text("Open the release's page to download it.")
                    .clicked();
                if clicked {
                    open_url(&release.page);
                }
            }
            update::Status::Failed(error) => {
                ui.horizontal(|ui| {
                    ui.add_space(10.0);
                    ui.label(RichText::new("Update failed").small().color(BAD))
                        .on_hover_text(error);
                });
            }
        }
    }

    /// The error and notice above a page's content, each dismissible.
    fn banners(&mut self, ui: &mut egui::Ui) {
        if let Some(error) = &self.error {
            if banner(ui, error, BAD) {
                self.error = None;
            }
        }
        if let Some(notice) = &self.notice {
            if banner(ui, notice, GOOD) {
                self.notice = None;
            }
        }
        if self.ask_share_shaders && self.settings.share_shaders.is_none() {
            let mut choice = None;
            banner_frame(ACCENT).show(ui, |ui| {
                ui.set_width(ui.available_width());
                ui.add(
                    egui::Label::new(RichText::new("Share your shaders?").strong().color(TEXT)).wrap(),
                );
                ui.add(
                    egui::Label::new(
                        RichText::new(
                            "Podrace can send the list of shaders your game compiled, so other \
                             runners' games compile them before a run instead of stuttering \
                             mid-run. It holds no names, saves or inputs. You can change this in \
                             Settings.",
                        )
                        .color(WEAK),
                    )
                    .wrap(),
                );
                ui.add_space(4.0);
                ui.horizontal(|ui| {
                    let share = egui::Button::new(RichText::new("Share").color(INK))
                        .fill(ACCENT)
                        .stroke(Stroke::NONE);
                    if ui.add(share).clicked() {
                        choice = Some(true);
                    }
                    if ui.button("Don't share").clicked() {
                        choice = Some(false);
                    }
                });
            });
            if let Some(share) = choice {
                self.settings.share_shaders = Some(share);
                self.ask_share_shaders = false;
                if share {
                    self.share_shaders_now();
                }
            }
        }
    }

    fn play_page(&mut self, ui: &mut egui::Ui) {
        let room = self.lobby.as_ref().map(|l| l.mode);
        egui::Frame::new()
            .inner_margin(Margin {
                left: 40,
                right: 40,
                top: 22,
                bottom: 0,
            })
            .show(ui, |ui| {
                ui.set_max_width(ui.available_width().min(1040.0));
                ui.horizontal(|ui| {
                    ui.spacing_mut().item_spacing.x = 4.0;
                    for (pc, label, hover) in [
                        (false, "YG Dolphin", "The GameCube release, played through Podrace Dolphin."),
                        (true, "GGPO", "The Japanese PC release, linked with GGPO rollback."),
                    ] {
                        let mode = if pc { RoomMode::Pc } else { RoomMode::GameCube };
                        let badge = (room == Some(mode)).then_some("in room");
                        if tab_item(ui, label, self.settings.play_pc == pc, badge)
                            .on_hover_text(hover)
                            .clicked()
                        {
                            self.settings.play_pc = pc;
                        }
                    }
                });
                let tabs = ui.min_rect();
                ui.painter().hline(
                    tabs.left()..=tabs.left() + ui.max_rect().width(),
                    tabs.bottom() + 0.5,
                    Stroke::new(1.0, EDGE),
                );
            });
        if self.settings.play_pc {
            self.pc_page(ui);
        } else if room == Some(RoomMode::GameCube) {
            self.lobby_view(ui);
        } else {
            self.home_view(ui);
        }
    }

    fn home_view(&mut self, ui: &mut egui::Ui) {
        let mut go_pc = false;
        egui::ScrollArea::vertical()
            .auto_shrink([false, false])
            .show(ui, |ui| {
                tab_body(ui, |ui| {
                    self.banners(ui);
                    if self.lobby.as_ref().is_some_and(|l| l.mode == RoomMode::Pc) {
                        banner_frame(ACCENT).show(ui, |ui| {
                            ui.set_width(ui.available_width());
                            ui.horizontal(|ui| {
                                ui.label(
                                    RichText::new(
                                        "You're currently in a PC room. Leave it before starting a GameCube room.",
                                    )
                                    .color(TEXT),
                                );
                                ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                                    if ui.button("Go to PC room").clicked() {
                                        go_pc = true;
                                    }
                                });
                            });
                        });
                    }
                    ui.columns(2, |cols| {
                        self.host_card(&mut cols[0], RoomMode::GameCube);
                        self.join_card(&mut cols[1], RoomMode::GameCube);
                    });
                    ui.add_space(4.0);
                    self.solo_card(ui);
                    ui.add_space(4.0);
                    self.setup_card(ui);
                });
            });
        if go_pc {
            self.settings.play_pc = true;
        }
    }

    fn host_card(&mut self, ui: &mut egui::Ui, mode: RoomMode) {
        card(ui, |ui| {
            ui.set_min_height(190.0);
            game_text(ui, "Host a room", 36.0, 0.0, TEXT);
            ui.label(RichText::new("Open a room and send your partner its code.").color(WEAK));
            ui.add_space(8.0);
            if ui
                .add_sized(
                    [ui.available_width(), 44.0],
                    big_button("Open a room", true),
                )
                .clicked()
            {
                self.connect(mode, None);
            }
            ui.add_space(2.0);
            ui.horizontal(|ui| {
                toggle(ui, &mut self.host_here);
                ui.add(
                    egui::Label::new(
                        RichText::new(format!(
                            "Host the room on this computer (port {})",
                            self.settings.host_port
                        ))
                        .color(WEAK),
                    )
                    .wrap(),
                )
                .on_hover_text(
                    "Instead of the room server. Your partner enters your address as their \
                         room server, so the port must be open to them: same network, a VPN like \
                         Tailscale, or a forwarded TCP port.",
                );
            });
        });
    }

    fn join_card(&mut self, ui: &mut egui::Ui, mode: RoomMode) {
        card(ui, |ui| {
            ui.set_min_height(190.0);
            game_text(ui, "Join a room", 36.0, 0.0, TEXT);
            ui.label(RichText::new("Enter the code your partner sent you.").color(WEAK));
            ui.add_space(8.0);
            let mut join = false;
            ui.horizontal(|ui| {
                let width = (ui.available_width() - 108.0).max(80.0);
                let edit = ui.add(
                    egui::TextEdit::singleline(&mut self.join_code)
                        .hint_text("ABCD")
                        .char_limit(9)
                        .font(display(26.0))
                        .align(Align2::CENTER_CENTER)
                        .margin(Margin::symmetric(12, 6))
                        .desired_width(width),
                );
                if edit.changed() {
                    self.join_code = self.join_code.to_uppercase();
                }
                let enter = edit.lost_focus() && ui.input(|i| i.key_pressed(egui::Key::Enter));
                let button = ui.add_sized([98.0, 44.0], big_button("Join", false));
                join = button.clicked() || enter;
            });
            if join {
                match normalize_code(&self.join_code) {
                    Some(code) => {
                        let host_here = std::mem::replace(&mut self.host_here, false);
                        self.connect(mode, Some(code));
                        self.host_here = host_here;
                    }
                    None => self.error = Some("A room code is four letters.".into()),
                }
            }
        });
    }

    fn solo_card(&mut self, ui: &mut egui::Ui) {
        let running = self.solo.as_ref().map(solo_status);
        match solo_card_view(
            ui,
            running.as_deref(),
            &mut self.settings.save_replays,
            &mut self.settings.room_timer,
            &mut self.solo_fast_loads,
        ) {
            SoloAction::None => {}
            SoloAction::Start => self.start_solo(),
            SoloAction::Stop => self.stop_solo(),
        }
    }

    fn setup_card(&mut self, ui: &mut egui::Ui) {
        card(ui, |ui| {
            ui.set_width(ui.available_width());
            heading(ui, "Your setup");
            ui.spacing_mut().item_spacing.y = 6.0;
            list_row(ui, "Your name", |ui| {
                ui.add(
                    egui::TextEdit::singleline(&mut self.settings.name)
                        .hint_text("What your partner sees")
                        .desired_width(ui.available_width().min(260.0))
                        .char_limit(24),
                );
            });
            list_row(ui, "Game disc", |ui| {
                let shown = self
                    .settings
                    .disc
                    .as_ref()
                    .and_then(|p| p.file_name())
                    .map(|n| n.to_string_lossy().into_owned());
                ui.vertical(|ui| {
                    ui.spacing_mut().item_spacing.y = 6.0;
                    // Level with the row's label.
                    ui.add_space(6.0);
                    match shown {
                        Some(name) => {
                            ui.add(egui::Label::new(RichText::new(name).color(TEXT)).wrap())
                        }
                        None => ui.label(RichText::new("None chosen").color(WEAK)),
                    };
                    ui.horizontal(|ui| {
                        match &self.disc_id {
                            Some(id) if id.game == disc::LSW1 => {
                                pill(ui, &format!("{} · rev {}", id.game, id.revision), GOOD)
                            }
                            Some(id) => pill(ui, &format!("{} isn't LSW1 (USA)", id.game), BAD),
                            None if self.settings.disc.is_some() => pill(ui, "Can't read it", BAD),
                            None => {}
                        }
                        if ui.button("Browse…").clicked() {
                            if let Some(path) = rfd::FileDialog::new()
                                .add_filter("GameCube disc", &["iso", "gcm", "rvz", "wia", "ciso"])
                                .pick_file()
                            {
                                self.disc_id = disc::read_id(&path);
                                self.settings.disc = Some(path);
                            }
                        }
                    });
                });
            });
            list_row(ui, "Room server", |ui| {
                let server = if self.host_here {
                    format!("This computer, port {}", self.settings.host_port)
                } else if self.settings.server.trim().is_empty() {
                    "Podrace's own server".to_string()
                } else {
                    self.settings.server().to_string()
                };
                ui.label(RichText::new(server).color(TEXT))
                    .on_hover_text(self.settings.server());
                if ui.link("Change").clicked() {
                    self.page = Page::Settings;
                }
            });
            list_row(ui, "Gecko codes", |ui| {
                let n = self.codes.active().len();
                ui.label(
                    RichText::new(match n {
                        0 => "None on".to_string(),
                        1 => "1 on".to_string(),
                        n => format!("{n} on"),
                    })
                    .color(TEXT),
                );
                if ui.link("Manage").clicked() {
                    self.page = Page::Codes;
                }
            });
        });
    }

    fn lobby_view(&mut self, ui: &mut egui::Ui) {
        let mut leave = false;
        let mut open_codes = false;
        let is_pc = self.lobby.as_ref().is_some_and(|l| l.mode == RoomMode::Pc);
        let options_before = self.lobby.as_ref().map(|lobby| (lobby.spectator, lobby.fast_loads));
        let mut send = Vec::new();
        let mut start_run = false;
        let dolphin_open = !is_pc && self.dolphin_open(ui.ctx());
        let peer_problem = {
            let lobby = self.lobby.as_ref().unwrap();
            lobby
                .peer
                .as_ref()
                .and_then(|p| self.compatible(&p.player).err())
        }
        .or_else(|| {
            dolphin_open.then(|| "Close Podrace Dolphin before you get ready: your run uses the same emulator data.".to_string())
        });
        let in_run = self.run.is_some();
        let my_codes = self.codes.hash();
        let (code, my_seat) = {
            let lobby = self.lobby.as_ref().unwrap();
            (lobby.code.clone(), lobby.seat)
        };

        egui::ScrollArea::vertical()
            .auto_shrink([false, false])
            .show(ui, |ui| {
            tab_body(ui, |ui| {
                // The room code, and the way out.
                ui.horizontal_top(|ui| {
                    ui.vertical(|ui| {
                        match &code {
                            None => {
                                ui.label(RichText::new("Connecting").color(ACCENT));
                                ui.label(RichText::new("Reaching the room server…").size(24.0).color(TEXT));
                            }
                            Some(code) => {
                                ui.label(
                                    RichText::new(match (is_pc, my_seat == 0) {
                                        (true, true) => "Your PC room code",
                                        (true, false) => "PC room",
                                        (false, true) => "Your room code",
                                        (false, false) => "Room",
                                    })
                                    .color(WEAK),
                                );
                                ui.add_space(-6.0);
                                ui.horizontal(|ui| {
                                    game_text(ui, code, 88.0, 10.0, ACCENT);
                                    ui.add_space(6.0);
                                    if ui
                                        .button("Copy")
                                        .on_hover_text("Copy the code to send it to your partner.")
                                        .clicked()
                                    {
                                        ui.ctx().copy_text(code.clone());
                                        self.notice = Some(format!("Copied {code}."));
                                    }
                                });
                            }
                        }
                    });
                    ui.with_layout(Layout::right_to_left(Align::Min), |ui| {
                        if ui
                            .add_enabled(!in_run, egui::Button::new("Leave the room"))
                            .on_disabled_hover_text("Stop the game first.")
                            .clicked()
                        {
                            leave = true;
                        }
                    });
                });
                ui.add_space(8.0);

                self.banners(ui);
                if !in_run {
                    ui.horizontal(|ui| {
                        ui.checkbox(&mut self.settings.save_replays, "Save replays")
                            .on_hover_text("Save each run as a single replay file.");
                    });
                }
                if let Some(problem) = &peer_problem {
                    banner_fixed(ui, problem, BAD);
                }
                let synced_settings = self.uses_synced_room_settings();
                let lobby = self.lobby.as_mut().unwrap();
                // Spectator mode: the host plays ports 1 and 2 and the guest watches, so the ports
                // don't swap.
                let spectate = !is_pc
                    && self
                        .run
                        .as_ref()
                        .map_or(synced_settings && lobby.room_settings.spectator, |run| run.spectate);
                let watcher_left = self.run.as_ref().is_some_and(|run| run.watcher_left);
                let swapped =
                    !is_pc && !spectate && self.run.as_ref().map_or(lobby.swapped, |run| run.swapped);

                if !in_run && !is_pc && lobby.player_ports && lobby.seat == 0 && !spectate {
                    let peer_supports_ports = lobby.peer.as_ref().is_some_and(|p| p.player.player_ports);
                    if ui
                        .add_enabled(peer_supports_ports, egui::Button::new("Swap player ports"))
                        .on_hover_text("Swap Player 1 and Player 2. Both players will need to ready up again.")
                        .on_disabled_hover_text(if lobby.peer.is_none() {
                            "Available once your partner joins."
                        } else {
                            "Your partner needs a newer version of Podrace."
                        })
                        .clicked()
                    {
                        send.push(ClientMsg::SetPlayerPorts { swapped: !lobby.swapped });
                    }
                }

                // Draw in controller port order, with each player's room role on their card.
                let synced_codes_badge = if synced_settings {
                    let n = lobby.room_settings.code_names.len();
                    (n > 0).then(|| format!("{n}:synced"))
                } else {
                    None
                };
                let me = (
                    lobby.seat,
                    self.settings.name.trim().to_string(),
                    lobby.ready,
                    if synced_settings {
                        synced_codes_badge.clone()
                    } else {
                        my_codes.clone()
                    },
                );
                let theirs = lobby.peer.as_ref().map(|p| {
                    (
                        p.seat,
                        p.player.name.clone(),
                        p.ready,
                        if synced_settings {
                            synced_codes_badge.clone()
                        } else {
                            p.player.codes.clone()
                        },
                    )
                });
                let mut seats: [Option<(bool, Seat)>; 2] = [None, None];
                let mine = usize::from(me.0.min(1) ^ u8::from(swapped));
                seats[mine] = Some((true, me));
                if let Some(t) = theirs {
                    let i = usize::from(t.0.min(1) ^ u8::from(swapped));
                    seats[i] = Some((false, t));
                }
                let draw = |ui: &mut egui::Ui, i: usize, seat: Option<(bool, Seat)>| match seat {
                    Some((you, (seat, name, ready, codes))) => {
                        let watching = spectate && i == 1;
                        let status = if in_run && watching && watcher_left {
                            ("Stopped watching", false)
                        } else if in_run {
                            (if watching { "Watching" } else { "Playing" }, true)
                        } else if ready {
                            ("Ready", true)
                        } else {
                            ("Not ready", false)
                        };
                        let ports = match (spectate, i) {
                            (true, 0) => Ports::Both,
                            (true, _) => Ports::Watching,
                            (false, i) => Ports::One(i as u8),
                        };
                        player_card(ui, ports, seat, &name, you, status, codes.as_deref(), !is_pc);
                    }
                    None => empty_seat_card(
                        ui,
                        if spectate { Ports::Watching } else { Ports::One(i as u8) },
                        i as u8 ^ u8::from(swapped),
                    ),
                };
                // Side by side when both cards fit, else one above the other.
                if ui.available_width() < 640.0 {
                    for (i, seat) in seats.into_iter().enumerate() {
                        draw(ui, i, seat);
                    }
                } else {
                    ui.columns(2, |cols| {
                        for ((i, seat), ui) in seats.into_iter().enumerate().zip(cols) {
                            draw(ui, i, seat);
                        }
                    });
                }

                // What happens next.
                card(ui, |ui| {
                    ui.set_width(ui.available_width());
                    if let Some(run) = &mut self.run {
                        let (color, text) = match run.status.as_str() {
                            "starting" => (ACCENT, "Starting the game…".to_string()),
                            "preparing" => (
                                ACCENT,
                                format!("Preparing shaders ({}), first time only…", run.detail),
                            ),
                            "connecting" if run.playing => {
                                (BAD, "Lost the link, reconnecting…".to_string())
                            }
                            "connecting" if !run.detail.is_empty() => {
                                (ACCENT, format!("Connecting… {}", run.detail))
                            }
                            "connecting" => (ACCENT, "Connecting to your partner…".to_string()),
                            // The spectate host plays on without its watcher.
                            "linking" | "playing" if run.spectate && lobby.seat == 0 && run.watcher_left => {
                                (GOOD, "Playing! Your watcher left.".to_string())
                            }
                            "linking" if run.spectate && lobby.seat == 0 && run.playing => {
                                (ACCENT, "Playing! Lost the link to your watcher.".to_string())
                            }
                            "linking" if run.playing => (BAD, "Lost the link, reconnecting…".to_string()),
                            "linking" => (ACCENT, "Finding a path to your partner…".to_string()),
                            "linked" => (
                                GOOD,
                                format!("{} Waiting for your partner's game…", describe_path(&run.detail)),
                            ),
                            "playing" if run.spectate && lobby.seat != 0 && run.path.is_empty() => {
                                (GOOD, "Watching!".to_string())
                            }
                            "playing" if run.spectate && lobby.seat != 0 => {
                                (GOOD, format!("Watching! {}", describe_path(&run.path)))
                            }
                            "playing" if run.path.is_empty() && !run.detail.is_empty() => {
                                (GOOD, format!("Playing! {}", run.detail))
                            }
                            "playing" if run.path.is_empty() => (GOOD, "Playing!".to_string()),
                            "playing" => (GOOD, format!("Playing! {}", describe_path(&run.path))),
                            "ended" if run.detail.is_empty() => (BAD, "Run over.".to_string()),
                            "ended" => (BAD, format!("Run over: {}", run.detail)),
                            other => (ACCENT, other.to_string()),
                        };
                        ui.horizontal(|ui| {
                            dot(ui, color);
                            ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                                if ui
                                    .add_enabled(!run.stopping, egui::Button::new("Stop the game"))
                                    .clicked()
                                {
                                    run.stop("stopped");
                                }
                                ui.with_layout(Layout::left_to_right(Align::Center), |ui| {
                                    ui.add(egui::Label::new(RichText::new(text).size(17.0).color(TEXT)).wrap());
                                });
                            });
                        });
                        if run.status != "ended" {
                            if let Some(detail) = &run.desync {
                                ui.add_space(8.0);
                                banner_fixed(ui, &crate::desync_notice(detail), BAD);
                            } else if !run.repairs.is_empty() {
                                ui.add_space(8.0);
                                banner_fixed(ui, &crate::repair_notice(&run.repairs), BAD);
                            }
                        }
                    } else {
                        if !is_pc {
                            if lobby.seat == 0 || !synced_settings {
                                let manage_codes = room_run_options(
                                    ui,
                                    (lobby.seat == 0 && synced_settings).then_some(&mut lobby.spectator),
                                    &mut self.settings.pause_rollback_on_dropout,
                                    &mut self.settings.dual_core,
                                    &mut self.settings.room_timer,
                                    (lobby.seat == 0 && lobby.fast_loads_supported && synced_settings)
                                        .then_some(&mut lobby.fast_loads),
                                    true,
                                    synced_settings,
                                    if synced_settings {
                                        Some(lobby.room_settings.code_names.as_slice())
                                    } else {
                                        None
                                    },
                                );
                                if manage_codes {
                                    open_codes = true;
                                }
                            } else {
                                let mut pause = lobby.room_settings.pause_rollback_on_dropout;
                                let mut dual = lobby.room_settings.dual_core;
                                let mut room_timer = lobby.room_settings.room_timer;
                                let mut fast_loads = lobby.room_settings.fast_loads;
                                let mut spectator = lobby.room_settings.spectator;
                                room_run_options(
                                    ui,
                                    Some(&mut spectator),
                                    &mut pause,
                                    &mut dual,
                                    &mut room_timer,
                                    lobby.fast_loads_supported.then_some(&mut fast_loads),
                                    false,
                                    true,
                                    Some(lobby.room_settings.code_names.as_slice()),
                                );
                            }
                            ui.add_space(8.0);
                        } else {
                            // The partner's launcher has to carry the host's choice to its game.
                            let synced = lobby.room_settings_sync
                                && lobby.peer.as_ref().is_none_or(|peer| peer.player.room_settings);
                            pc_room_options(
                                ui,
                                &mut self.settings,
                                lobby.seat == 0,
                                synced,
                                lobby.room_settings.baby_menu,
                            );
                            ui.add_space(8.0);
                        }
                        let fast_loads_changed = !is_pc
                            && lobby.seat == 0
                            && lobby.fast_loads != lobby.room_settings.fast_loads;
                        let can_ready = !fast_loads_changed && lobby.peer.is_some() && peer_problem.is_none();
                        let both_ready = !fast_loads_changed && lobby.ready && lobby.peer.as_ref().is_some_and(|p| p.ready);
                        // Too narrow for Ready, the delay and Start side by side: Start gets a line.
                        let narrow = ui.available_width() < 580.0;
                        let mut start = false;
                        ui.horizontal(|ui| {
                            let ready_button = if lobby.ready {
                                big_button("Ready!", false)
                                    .fill(GOOD.gamma_multiply(0.16))
                                    .stroke(Stroke::new(1.0, GOOD.gamma_multiply(0.7)))
                            } else {
                                big_button("I'm ready", false)
                            };
                            if ui
                                .add_enabled_ui(can_ready, |ui| ui.add_sized([160.0, 44.0], ready_button))
                                .inner
                                .on_hover_text(if lobby.ready { "Click to take it back." } else { "" })
                                .clicked()
                            {
                                lobby.ready = !lobby.ready;
                                send.push(ClientMsg::Ready {
                                    ready: lobby.ready,
                                    swapped: if is_pc { false } else { lobby.swapped },
                                });
                            }
                            if lobby.seat == 0 && !spectate {
                                ui.add_space(12.0);
                                ui.vertical(|ui| {
                                    ui.spacing_mut().item_spacing.y = 2.0;
                                    ui.label(RichText::new("Input delay").small().color(WEAK));
                                    ui.add(
                                        egui::Slider::new(&mut self.settings.delay, 0..=6).custom_formatter(
                                            |n, _| match n as u8 {
                                                0 => "Auto".into(),
                                                1 => "1 frame".into(),
                                                n => format!("{n} frames"),
                                            },
                                        ),
                                    )
                                    .on_hover_text(if is_pc {
                                        "Frames between a press and the game seeing it. Auto adapts to the link; pick 1–6 to hold it there for both of you."
                                    } else {
                                        "Frames between a press and the game seeing it. Lower feels sharper \
                                         but rolls back more on a long link. Auto starts at 2 and each game \
                                         adjusts it to the link as you play, up to 6. Pick a number to \
                                         hold it there for both of you."
                                    });
                                });
                            }
                            if lobby.seat == 0 {
                                if !narrow {
                                    ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                                        start |= ui
                                            .add_enabled_ui(both_ready, |ui| {
                                                ui.add_sized([180.0, 44.0], big_button("Start the run", true))
                                            })
                                            .inner
                                            .clicked();
                                    });
                                }
                            } else {
                                ui.add(
                                    egui::Label::new(
                                        RichText::new("The host starts the run when you're both ready.").color(WEAK),
                                    )
                                    .wrap(),
                                );
                            }
                        });
                        if narrow && lobby.seat == 0 {
                            ui.add_space(2.0);
                            start |= ui
                                .add_enabled_ui(both_ready, |ui| {
                                    ui.add_sized([ui.available_width(), 44.0], big_button("Start the run", true))
                                })
                                .inner
                                .clicked();
                        }
                        start_run |= start;
                    }
                });

                // Chat and what happened.
                card(ui, |ui| {
                    ui.set_width(ui.available_width());
                    heading(ui, "Room chat");
                    egui::Frame::new()
                        .fill(WELL)
                        .corner_radius(6)
                        .inner_margin(Margin::symmetric(12, 10))
                        .show(ui, |ui| {
                            ui.set_width(ui.available_width());
                            ui.spacing_mut().item_spacing.y = 4.0;
                            egui::ScrollArea::vertical()
                                .max_height(170.0)
                                .min_scrolled_height(110.0)
                                .stick_to_bottom(true)
                                .auto_shrink([false, true])
                                .show(ui, |ui| {
                                    if self.log.is_empty() {
                                        ui.label(RichText::new("Nothing yet.").color(FAINT));
                                    }
                                    for line in &self.log {
                                        ui.add(egui::Label::new(line).wrap());
                                    }
                                });
                        });
                    ui.horizontal(|ui| {
                        let response = ui.add(
                            egui::TextEdit::singleline(&mut lobby.chat)
                                .hint_text("Say something")
                                .margin(Margin::symmetric(10, 7))
                                .desired_width(ui.available_width() - 90.0),
                        );
                        let enter = response.lost_focus() && ui.input(|i| i.key_pressed(egui::Key::Enter));
                        if (ui.add_sized([80.0, 34.0], egui::Button::new("Send")).clicked() || enter)
                            && !lobby.chat.trim().is_empty()
                        {
                            let text = std::mem::take(&mut lobby.chat);
                            self.log.push(format!("{}: {text}", self.settings.name.trim()));
                            send.push(ClientMsg::Chat { text });
                            response.request_focus();
                        }
                    });
                });
            });
        });

        if let Some(lobby) = &self.lobby {
            for msg in send {
                lobby.room.send(msg);
            }
        }
        if start_run {
            self.start_room_run();
        }
        if leave {
            self.leave();
        }
        if open_codes {
            self.page = Page::Codes;
        }
        if self.lobby.as_ref().map(|lobby| (lobby.spectator, lobby.fast_loads)) != options_before {
            self.sync_host_room_settings();
        }
    }

    fn codes_page(&mut self, ui: &mut egui::Ui) {
        let before = self.codes.list.clone();
        egui::ScrollArea::vertical()
            .auto_shrink([false, false])
            .show(ui, |ui| {
            page_body(ui, |ui| {
                page_header(
                    ui,
                    "Gecko codes",
                    "The codes you turn on run in every game Podrace starts.",
                );
                self.banners(ui);
                banner_fixed(
                    ui,
                    "In a room, the host's enabled codes apply automatically to both players. Codes \
                     that set values (studs, characters, unlocks) are the safe kind; a code that \
                     rewrites the game's own code while you play can desync a run.",
                    WEAK,
                );
                let in_gc_run = self
                    .run
                    .as_ref()
                    .is_some_and(|r| r.mode == RoomMode::GameCube);
                let gc_lobby = self
                    .lobby
                    .as_ref()
                    .filter(|l| l.mode == RoomMode::GameCube);
                let (locked, lock_note) = match gc_lobby {
                    None => (false, None),
                    Some(_) if in_gc_run => {
                        (true, Some("Stop the game first to change your codes."))
                    }
                    Some(lobby) if lobby.seat == 0 && lobby.room_settings_sync => (false, None),
                    Some(lobby) if lobby.seat != 0 && lobby.room_settings_sync => (
                        true,
                        Some(
                            "You're a guest in a room: the host's Gecko codes apply automatically \
                             for this room.",
                        ),
                    ),
                    Some(_) => (true, Some("You're in a room: leave it to change your codes.")),
                };
                if let Some(note) = lock_note {
                    banner_fixed(ui, note, ACCENT);
                }
                ui.add_enabled_ui(!locked, |ui| self.codes_editor(ui));
            });
        });
        if self.codes.list != before {
            self.codes.save(&self.dirs);
            self.sync_host_room_settings();
        }
    }

    fn codes_editor(&mut self, ui: &mut egui::Ui) {
        ui.horizontal_wrapped(|ui| {
            if ui
                .add(big_button("New code", true).min_size(Vec2::new(0.0, 34.0)))
                .clicked()
            {
                self.codes.add(vec![Code {
                    name: "New code".into(),
                    ..Code::default()
                }]);
                self.code_open = Some(self.codes.list.len() - 1);
            }
            if ui.button("Paste codes…").clicked() {
                self.paste = Some(String::new());
            }
            if ui.button("Import a file…").clicked() {
                if let Some(path) = rfd::FileDialog::new()
                    .add_filter("Codes", &["ini", "txt"])
                    .pick_file()
                {
                    match std::fs::read_to_string(&path) {
                        Ok(text) => self.import_codes(&text, &path.display().to_string()),
                        Err(e) => {
                            self.error = Some(format!("Couldn't read {}: {e}", path.display()))
                        }
                    }
                }
            }
            for ini in codes::dolphin_game_inis() {
                if ui
                    .button("Import from Dolphin")
                    .on_hover_text(ini.display().to_string())
                    .clicked()
                {
                    match std::fs::read_to_string(&ini) {
                        Ok(text) => self.import_codes(&text, "Dolphin"),
                        Err(e) => {
                            self.error = Some(format!("Couldn't read {}: {e}", ini.display()))
                        }
                    }
                }
            }
        });

        if let Some(text) = &mut self.paste {
            let mut done = None;
            card(ui, |ui| {
                ui.set_width(ui.available_width());
                heading(ui, "Paste codes");
                ui.label(
                    RichText::new("Dolphin's format: a $Name line, then the code's lines. Several codes at once are fine.")
                        .color(WEAK),
                );
                ui.add(
                    egui::TextEdit::multiline(text)
                        .code_editor()
                        .desired_rows(8)
                        .desired_width(f32::INFINITY)
                        .hint_text("$Infinite studs [author]\n04xxxxxx xxxxxxxx"),
                );
                ui.horizontal(|ui| {
                    if ui
                        .add(big_button("Add these codes", true).min_size(Vec2::new(0.0, 34.0)))
                        .clicked()
                    {
                        done = Some(true);
                    }
                    if ui.button("Cancel").clicked() {
                        done = Some(false);
                    }
                });
            });
            match done {
                Some(true) => {
                    let text = self.paste.take().unwrap_or_default();
                    self.import_codes(&text, "the pasted text");
                }
                Some(false) => self.paste = None,
                None => {}
            }
        }

        ui.add_space(4.0);
        if self.codes.list.is_empty() {
            card(ui, |ui| {
                ui.set_width(ui.available_width());
                ui.vertical_centered(|ui| {
                    ui.add_space(22.0);
                    ui.label(
                        RichText::new("No codes yet")
                            .font(display(22.0))
                            .color(TEXT),
                    );
                    ui.label(
                        RichText::new("Add one, paste a few, or bring yours over from Dolphin.")
                            .color(WEAK),
                    );
                    ui.add_space(22.0);
                });
            });
            return;
        }

        let problems: Vec<Option<String>> = self
            .codes
            .list
            .iter()
            .map(|c| c.problem(&self.codes.list))
            .collect();
        let mut delete = None;
        let list_width = (ui.available_width() * 0.42).clamp(220.0, 300.0);
        ui.horizontal_top(|ui| {
            // The list.
            ui.vertical(|ui| {
                ui.set_width(list_width);
                ui.spacing_mut().item_spacing.y = 6.0;
                for (i, code) in self.codes.list.iter_mut().enumerate() {
                    let open = self.code_open == Some(i);
                    egui::Frame::new()
                        .fill(if open { RAISED } else { SURFACE })
                        .stroke(Stroke::new(
                            1.0,
                            if open {
                                ACCENT.gamma_multiply(0.6)
                            } else {
                                EDGE
                            },
                        ))
                        .corner_radius(8)
                        .inner_margin(Margin::symmetric(12, 10))
                        .show(ui, |ui| {
                            ui.set_width(ui.available_width());
                            ui.horizontal(|ui| {
                                toggle(ui, &mut code.enabled);
                                let text = ui.vertical(|ui| {
                                    ui.set_width(ui.available_width());
                                    ui.spacing_mut().item_spacing.y = 0.0;
                                    ui.add(
                                        egui::Label::new(
                                            RichText::new(code.name.trim()).color(TEXT),
                                        )
                                        .truncate(),
                                    );
                                    let lines =
                                        code.lines.lines().filter(|l| !l.trim().is_empty()).count();
                                    let mut sub = format!(
                                        "{lines} line{}",
                                        if lines == 1 { "" } else { "s" }
                                    );
                                    if !code.creator.trim().is_empty() {
                                        sub.push_str(&format!(" · {}", code.creator.trim()));
                                    }
                                    match &problems[i] {
                                        Some(_) => ui.label(
                                            RichText::new("Needs fixing").small().color(BAD),
                                        ),
                                        None => ui.label(RichText::new(sub).small().color(WEAK)),
                                    };
                                });
                                let hit = ui.interact(
                                    text.response.rect,
                                    ui.scope_id().with(("code", i)),
                                    Sense::click(),
                                );
                                if hit.clicked() {
                                    self.code_open = Some(i);
                                }
                                hit.on_hover_cursor(egui::CursorIcon::PointingHand);
                            });
                        });
                }
            });

            // The editor.
            ui.vertical(|ui| {
                let Some(i) = self.code_open.filter(|&i| i < self.codes.list.len()) else {
                    card(ui, |ui| {
                        ui.set_width(ui.available_width());
                        ui.add_space(30.0);
                        ui.vertical_centered(|ui| {
                            ui.label(RichText::new("Pick a code to edit it.").color(WEAK));
                        });
                        ui.add_space(30.0);
                    });
                    return;
                };
                let code = &mut self.codes.list[i];
                card(ui, |ui| {
                    ui.set_width(ui.available_width());
                    field(ui, "Name");
                    ui.add(egui::TextEdit::singleline(&mut code.name).desired_width(f32::INFINITY));
                    field(ui, "Creator");
                    ui.add(
                        egui::TextEdit::singleline(&mut code.creator)
                            .hint_text("Optional")
                            .desired_width(f32::INFINITY),
                    );
                    field(ui, "Code");
                    ui.add(
                        egui::TextEdit::multiline(&mut code.lines)
                            .code_editor()
                            .desired_rows(7)
                            .desired_width(f32::INFINITY)
                            .hint_text("04123456 00000063"),
                    );
                    field(ui, "Notes");
                    ui.add(
                        egui::TextEdit::multiline(&mut code.notes)
                            .desired_rows(2)
                            .desired_width(f32::INFINITY)
                            .hint_text("Optional"),
                    );
                    if let Some(problem) = &problems[i] {
                        ui.label(RichText::new(problem).color(BAD));
                    }
                    ui.add_space(2.0);
                    ui.horizontal(|ui| {
                        toggle(ui, &mut code.enabled);
                        ui.label(if code.enabled {
                            "On for your runs"
                        } else {
                            "Off"
                        });
                        ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                            if ui
                                .add(egui::Button::new(RichText::new("Delete").color(BAD)))
                                .clicked()
                            {
                                delete = Some(i);
                            }
                        });
                    });
                });
            });
        });
        if let Some(i) = delete {
            self.codes.list.remove(i);
            self.code_open = None;
        }
    }

    fn import_codes(&mut self, text: &str, from: &str) {
        let found = codes::parse(text);
        if found.is_empty() {
            self.error = Some(format!("No Gecko codes in {from}."));
            return;
        }
        let n = self.codes.add(found);
        self.code_open = Some(self.codes.list.len() - 1);
        self.notice = Some(format!(
            "Added {n} code{} from {from}.",
            if n == 1 { "" } else { "s" }
        ));
    }

    fn settings_page(&mut self, ui: &mut egui::Ui) {
        let dolphin_open = self.dolphin_open(ui.ctx());
        // Not while a GameCube run uses the emulator data, or once you're ready for one.
        let busy = self
            .run
            .as_ref()
            .is_some_and(|r| r.mode == RoomMode::GameCube)
            || self.solo.is_some()
            || self.playback.is_some()
            || self
                .lobby
                .as_ref()
                .is_some_and(|l| l.mode == RoomMode::GameCube && l.ready);
        let mut open_dolphin = false;
        egui::ScrollArea::vertical()
            .auto_shrink([false, false])
            .show(ui, |ui| {
            page_body(ui, |ui| {
                page_header(ui, "Settings", "Changes apply from the next run.");
                self.banners(ui);
                let s = &mut self.settings;
                settings_card(ui, "Video", "video", |ui| {
                    row(ui, "Graphics backend", |ui| {
                        combo(ui, "backend", &mut s.backend, settings::backends().iter().map(|(id, name)| (id.to_string(), name.to_string())).collect());
                    });
                    row(ui, "Internal resolution", |ui| {
                        combo(ui, "resolution", &mut s.resolution, (1..=6u8).map(|n| (n, format!("{n}x  ({}p)", 480 * u32::from(n)))).collect());
                    });
                    row(ui, "Aspect ratio", |ui| {
                        combo(ui, "aspect", &mut s.aspect, vec![
                            (0, "Auto".to_string()),
                            (1, "Force 16:9".to_string()),
                            (2, "Force 4:3".to_string()),
                            (3, "Stretch to window".to_string()),
                        ]);
                    });
                    row(ui, "Anti-aliasing", |ui| {
                        combo(ui, "msaa", &mut s.msaa, vec![
                            (1, "Off".to_string()),
                            (2, "2x MSAA".to_string()),
                            (4, "4x MSAA".to_string()),
                            (8, "8x MSAA".to_string()),
                        ]);
                    });
                    row(ui, "Texture filtering", |ui| {
                        combo(ui, "aniso", &mut s.anisotropy, vec![
                            (-1, "The game's own".to_string()),
                            (1, "2x anisotropic".to_string()),
                            (2, "4x anisotropic".to_string()),
                            (3, "8x anisotropic".to_string()),
                            (4, "16x anisotropic".to_string()),
                        ]);
                    });
                    row(ui, "Shaders", |ui| {
                        combo(ui, "shader_mode", &mut s.shader_mode, vec![
                            ("async_uber".to_string(), "Hybrid ubershaders (recommended)".to_string()),
                            ("async_skip".to_string(), "Skip drawing (lighter on slow GPUs)".to_string()),
                        ]);
                    });
                    row(ui, "GPU texture decoding", |ui| {
                        toggle(ui, &mut s.gpu_texture_decoding)
                            .on_hover_text("Decodes GameCube textures on the graphics card instead of the CPU.");
                    });
                    row(ui, "CPU culling", |ui| {
                        toggle(ui, &mut s.cpu_cull)
                            .on_hover_text("Skips off-screen draws on the CPU before sending them to the graphics card.");
                    });
                    row(ui, "Backend multithreading", |ui| {
                        toggle(ui, &mut s.backend_multithreading)
                            .on_hover_text("Records graphics commands on a worker thread (Vulkan and Direct3D 12).");
                    });
                    row(ui, "Fullscreen", |ui| {
                        toggle(ui, &mut s.fullscreen).on_hover_text(if cfg!(windows) {
                            "Starts the game full screen. Alt+Enter or F11 switches while it runs."
                        } else {
                            "Starts the game full screen. Alt+Enter switches while it runs."
                        });
                    });
                    row(ui, "Background input", |ui| {
                        toggle(ui, &mut s.background_input).on_hover_text(
                            "The game keeps reading your controller while another window is in front, such as your stream or chat.",
                        );
                    });
                    row(ui, "Connection stats", |ui| {
                        combo(ui, "link_stats", &mut s.link_stats, vec![
                            ("off".to_string(), "Off".to_string()),
                            ("ping".to_string(), "Ping".to_string()),
                            ("full".to_string(), "Ping, delay and rollbacks".to_string()),
                        ])
                        .on_hover_text(
                            "Shown in the top left during co-op runs: round-trip ping to your partner, or ping with direct/TURN path, input delay and rollbacks per second.",
                        );
                    });
                    row(ui, "Frame meter", |ui| {
                        combo(ui, "perf", &mut s.perf, vec![
                            ("off".to_string(), "Off".to_string()),
                            ("fps".to_string(), "FPS and frame time".to_string()),
                            ("detailed".to_string(), "FPS, frame time and graph".to_string()),
                        ])
                        .on_hover_text(
                            "Shown in the top left: frame rate and longest frame time in ms per frame (not ping), optionally with a 2-second frame-time graph.",
                        );
                    });
                    row(ui, "On-screen messages", |ui| {
                        toggle(ui, &mut s.osd).on_hover_text("The emulator's notes over the game, like the link's status.");
                    });
                    row(ui, "Player names", |ui| {
                        toggle(ui, &mut s.nametags)
                            .on_hover_text(
                                "Each player's name over their character in LEGO Star Wars, in their seat's colour. In a room, the host's choice applies to both players.",
                            );
                    });
                });
                settings_card(ui, "Audio", "audio", |ui| {
                    row(ui, "Volume", |ui| {
                        ui.spacing_mut().slider_width = 240.0;
                        ui.add(egui::Slider::new(&mut s.volume, 0..=100).suffix("%"));
                    });
                });
                network_settings_card(ui, s);
                let mut open_user = false;
                let mut open_logs = false;
                let mut export_logs = false;
                settings_card(ui, "Emulator", "emulator", |ui| {
                    row(ui, "Emulator", |ui| {
                        let found = game::find_emulator(s);
                        ui.add(
                            egui::Label::new(
                                RichText::new(
                                    found
                                        .as_ref()
                                        .map(|p| p.display().to_string())
                                        .unwrap_or_else(|| "Not found".into()),
                                )
                                .color(if found.is_some() { TEXT } else { BAD }),
                            )
                            .wrap(),
                        );
                    });
                    row(ui, "", |ui| {
                        if ui.button("Choose…").clicked() {
                            if let Some(path) = rfd::FileDialog::new().pick_file() {
                                s.emulator = Some(path);
                            }
                        }
                        if s.emulator.is_some() && ui.button("Find it automatically").clicked() {
                            s.emulator = None;
                        }
                    });
                    row(ui, "Folders", |ui| {
                        open_user = ui.button("Emulator data (saves)").clicked();
                        open_logs = ui.button("Logs").clicked();
                    });
                    row(ui, "After a bad run", |ui| {
                        export_logs = ui
                            .button("Export logs…")
                            .on_hover_text(
                                "Saves one zip to send with a bug report: the last runs' logs (with \
                                 the link's packets each way), your settings without the TURN \
                                 login, and the versions.",
                            )
                            .clicked();
                    });
                    row(ui, "Debug logs", |ui| {
                        toggle(ui, &mut s.debug_logs).on_hover_text(
                            "Writes much more to the logs from the next game on: the JIT, the CPU, \
                             the link's connection and the JIT warm-up. For tracking down a bug; \
                             leave it off for runs.",
                        );
                    });
                    row(ui, "All options", |ui| {
                        ui.vertical(|ui| {
                            let label = if dolphin_open { "Podrace Dolphin is open" } else { "Open Podrace Dolphin" };
                            open_dolphin = ui
                                .add_enabled(!dolphin_open && !busy, egui::Button::new(label))
                                .clicked();
                            ui.add_space(4.0);
                            ui.add(
                                egui::Label::new(
                                    RichText::new(
                                        "Opens Dolphin with your launcher settings and Podrace’s emulator data. \
                                         Use the launcher to change options it controls.",
                                    )
                                    .small()
                                    .color(WEAK),
                                )
                                .wrap(),
                            );
                        });
                    });
                });
                let mut open_replays = false;
                settings_card(ui, "Replays", "replays", |ui| {
                    row(ui, "Save replays", |ui| {
                        toggle(ui, &mut s.save_replays)
                            .on_hover_text("Each run is saved to watch again on the Replays page.");
                    });
                    row(ui, "Folder", |ui| {
                        open_replays = ui.button("Replays").clicked();
                    });
                });
                settings_card(ui, "Shaders", "shaders", |ui| {
                    row(ui, "Share shaders", |ui| {
                        let mut on = s.share_shaders == Some(true);
                        if toggle(ui, &mut on)
                            .on_hover_text(
                                "After each run, Podrace sends the list of shaders your game \
                                 compiled (no names, saves or inputs). Shaders runners share are \
                                 added to everyone's game before it starts, either way.",
                            )
                            .changed()
                        {
                            s.share_shaders = Some(on);
                        }
                    });
                });
                updates_card(ui, s, &self.install);
                if open_replays {
                    open_path(&replays::root(&self.dirs.data));
                }
                if open_user {
                    open_path(&self.dirs.user);
                }
                if open_logs {
                    open_path(&self.dirs.user.join("Logs"));
                }
                if export_logs {
                    self.export_logs();
                }
                if open_dolphin {
                    self.open_dolphin();
                }
            });
        });
    }

    fn export_logs(&mut self) {
        let Some(path) = rfd::FileDialog::new()
            .set_file_name("podrace-logs.zip")
            .add_filter("Zip", &["zip"])
            .save_file()
        else {
            return;
        };
        match crate::export::write(&path, &self.dirs, &self.settings, &self.log) {
            Ok(_) => {
                self.error = None;
                self.notice = Some(format!("Saved the logs to {}.", path.display()));
            }
            Err(e) => self.error = Some(format!("Couldn't export the logs: {e}")),
        }
    }

    fn replays_page(&mut self, ui: &mut egui::Ui) {
        egui::Frame::new()
            .inner_margin(Margin {
                left: 40,
                right: 40,
                top: 22,
                bottom: 0,
            })
            .show(ui, |ui| {
                ui.set_max_width(ui.available_width().min(1040.0));
                ui.horizontal(|ui| {
                    ui.spacing_mut().item_spacing.x = 4.0;
                    for (pc, label, hover, playing) in [
                        (
                            false,
                            "YG Dolphin",
                            "Saved runs from the GameCube release, played through Podrace Dolphin.",
                            self.playback.is_some(),
                        ),
                        (
                            true,
                            "GGPO (PC)",
                            "Saved runs from the Japanese PC release.",
                            self.pc_playback.is_some(),
                        ),
                    ] {
                        let badge = playing.then_some("playing");
                        if tab_item(ui, label, self.settings.replays_pc == pc, badge)
                            .on_hover_text(hover)
                            .clicked()
                        {
                            self.settings.replays_pc = pc;
                            self.confirm_delete = None;
                        }
                    }
                });
                let tabs = ui.min_rect();
                ui.painter().hline(
                    tabs.left()..=tabs.left() + ui.max_rect().width(),
                    tabs.bottom() + 0.5,
                    Stroke::new(1.0, EDGE),
                );
            });
        ui.add_space(-22.0);
        if self.settings.replays_pc {
            self.pc_replays_view(ui);
        } else {
            self.gc_replays_view(ui);
        }
    }

    fn gc_replays_view(&mut self, ui: &mut egui::Ui) {
        self.load_replays();
        let mut play: Option<(usize, String)> = None;
        let mut stop = false;
        let mut refresh = false;
        let mut open_folder: Option<std::path::PathBuf> = None;
        let mut delete: Option<std::path::PathBuf> = None;
        let mut confirm: Option<Option<std::path::PathBuf>> = None;
        egui::ScrollArea::vertical()
            .auto_shrink([false, false])
            .show(ui, |ui| {
                page_body(ui, |ui| {
                    page_header(ui, "Replays", "Watch your saved GameCube runs.");
                    self.banners(ui);
                    if let Some(playback) = &self.playback {
                        card(ui, |ui| {
                            ui.set_width(ui.available_width());
                            ui.horizontal(|ui| {
                                let stop_width = 60.0;
                                let text_width = (ui.available_width()
                                    - stop_width
                                    - ui.spacing().item_spacing.x)
                                    .max(0.0);
                                ui.vertical(|ui| {
                                    ui.set_width(text_width);
                                    let title = format!("Watching {}", playback.title);
                                    ui.label(RichText::new(title).font(display(21.0)).color(TEXT));
                                    ui.label(RichText::new(playback_status(playback)).color(WEAK));
                                });
                                stop = ui
                                    .add_sized(
                                        [stop_width, ui.spacing().interact_size.y],
                                        egui::Button::new("Stop"),
                                    )
                                    .clicked();
                            });
                            if playback.status == "seeking" {
                                let fraction = seek_progress(&playback.detail)
                                    .map(|(begin, at, target)| {
                                        at.saturating_sub(begin) as f32
                                            / target.saturating_sub(begin).max(1) as f32
                                    })
                                    .unwrap_or(0.0);
                                ui.add(
                                    egui::ProgressBar::new(fraction)
                                        .fill(ACCENT)
                                        .desired_height(8.0),
                                );
                            }
                        });
                    }
                    ui.horizontal(|ui| {
                        ui.checkbox(&mut self.settings.save_replays, "Save replays");
                        if ui.button("Open the replays folder").clicked() {
                            open_folder = Some(replays::root(&self.dirs.data));
                        }
                        refresh = ui.button("Refresh").clicked();
                    });
                    let can_watch = self.lobby.is_none()
                        && self.solo.is_none()
                        && self.playback.is_none()
                        && self.pc_playback.is_none();
                    let list = self.replays.as_deref().unwrap_or(&[]);
                    if self.replays.is_none() {
                        ui.spinner();
                    } else if list.is_empty() {
                        card(ui, |ui| {
                            ui.set_width(ui.available_width());
                            heading(ui, "No replays yet");
                            ui.label(
                                RichText::new("Runs you play from now on are saved here.")
                                    .color(WEAK),
                            );
                        });
                    }
                    let mut show = |ui: &mut egui::Ui, index: usize| {
                        let replay = &list[index];
                        let can_delete = self
                            .playback
                            .as_ref()
                            .is_none_or(|playback| playback.plan.path != replay.path);
                        let confirming =
                            can_delete && self.confirm_delete.as_ref() == Some(&replay.path);
                        match replay_card(ui, replay, can_watch, can_delete, confirming) {
                            ReplayAction::None => {}
                            ReplayAction::Watch(title) => play = Some((index, title)),
                            ReplayAction::Folder => open_folder = Some(replay.folder().to_path_buf()),
                            ReplayAction::ConfirmDelete => confirm = Some(Some(replay.path.clone())),
                            ReplayAction::Keep => confirm = Some(None),
                            ReplayAction::Delete => delete = Some(replay.path.clone()),
                        }
                    };
                    for row in replay_rows(list) {
                        match row {
                            ReplayRow::Run(index) => show(ui, index),
                            ReplayRow::Resets(indices) => {
                                let key = list[indices[0]].path.clone();
                                let open = self.open_resets.contains(&key);
                                let group: Vec<&replays::Replay> =
                                    indices.iter().map(|&i| &list[i]).collect();
                                if resets_card(ui, &group, open) {
                                    if open {
                                        self.open_resets.remove(&key);
                                    } else {
                                        self.open_resets.insert(key);
                                    }
                                }
                                if open {
                                    ui.indent(("resets", indices[0]), |ui| {
                                        for &index in &indices {
                                            show(ui, index);
                                        }
                                    });
                                }
                            }
                        }
                    }
                });
            });
        if stop {
            if let Some(playback) = &mut self.playback {
                playback.stopping = true;
                playback.game.kill();
            }
        }
        if let Some(confirm) = confirm {
            self.confirm_delete = confirm;
        }
        if let Some(path) = delete {
            if let Err(e) = replays::delete(&path) {
                self.error = Some(format!("Couldn't delete the replay: {e}"));
            }
            self.confirm_delete = None;
            refresh = true;
        }
        if let Some(path) = open_folder {
            open_path(&path);
        }
        if refresh {
            self.invalidate_replays();
            self.load_replays();
        }
        if let Some((index, title)) = play {
            self.play_replay(index, title);
        }
    }

    fn pc_replays_view(&mut self, ui: &mut egui::Ui) {
        self.load_pc_replays();
        let has_pc_install = matches!(self.pc_install(), Some(Ok(_)));
        let mut play: Option<(usize, String)> = None;
        let mut stop = false;
        let mut refresh = false;
        let mut do_import = false;
        let mut export_path: Option<std::path::PathBuf> = None;
        let mut open_folder: Option<std::path::PathBuf> = None;
        let mut delete: Option<std::path::PathBuf> = None;
        let mut confirm: Option<Option<std::path::PathBuf>> = None;
        egui::ScrollArea::vertical()
            .auto_shrink([false, false])
            .show(ui, |ui| {
                page_body(ui, |ui| {
                    page_header(
                        ui,
                        "PC Replays",
                        "Watch your saved PC runs. Playback uses each replay's recorded saves and never touches yours.",
                    );
                    self.banners(ui);
                    if !has_pc_install {
                        banner_fixed(
                            ui,
                            "Choose your Japanese 1.0 PC game folder on the Play → GGPO tab to watch PC replays.",
                            ACCENT,
                        );
                    }
                    if let Some(playback) = &self.pc_playback {
                        card(ui, |ui| {
                            ui.set_width(ui.available_width());
                            ui.horizontal(|ui| {
                                let stop_width = 60.0;
                                let text_width = (ui.available_width()
                                    - stop_width
                                    - ui.spacing().item_spacing.x)
                                    .max(0.0);
                                ui.vertical(|ui| {
                                    ui.set_width(text_width);
                                    let title = format!("Watching {}", playback.title);
                                    ui.label(RichText::new(title).font(display(21.0)).color(TEXT));
                                    ui.label(
                                        RichText::new(pc_playback_status(playback)).color(WEAK),
                                    );
                                });
                                stop = ui
                                    .add_sized(
                                        [stop_width, ui.spacing().interact_size.y],
                                        egui::Button::new("Stop"),
                                    )
                                    .clicked();
                            });
                            if let Some((at, total)) = pc_play_progress(&playback.detail) {
                                let fraction =
                                    (at as f32 / total.max(1) as f32).clamp(0.0, 1.0);
                                ui.add(
                                    egui::ProgressBar::new(fraction)
                                        .fill(if playback.mismatch.is_some() {
                                            BAD
                                        } else {
                                            ACCENT
                                        })
                                        .desired_height(8.0),
                                );
                            }
                            if let Some(mismatch) = &playback.mismatch {
                                ui.add(
                                    egui::Label::new(
                                        RichText::new(format!("Not as recorded: {mismatch}"))
                                            .color(BAD),
                                    )
                                    .wrap(),
                                );
                            }
                            if let Some(last) = playback.corrections.last() {
                                let n = playback.corrections.len();
                                let times = if n == 1 { "once".into() } else { format!("{n} times") };
                                ui.add(
                                    egui::Label::new(
                                        RichText::new(format!(
                                            "Put back to the recording {times}, last at {}.",
                                            crate::correction_time(last)
                                        ))
                                        .color(ACCENT),
                                    )
                                    .wrap(),
                                );
                            }
                        });
                    }
                    ui.horizontal_wrapped(|ui| {
                        ui.checkbox(&mut self.settings.save_replays, "Save co-op replays")
                            .on_hover_text("Save each linked PC co-op run to watch again.");
                        record_solo_checkbox(ui, &mut self.settings.pc_record_solo);
                        if ui.button("Import…").clicked() {
                            do_import = true;
                        }
                        if ui.button("Open the replays folder").clicked() {
                            open_folder = Some(pc_replays::root(&self.dirs.data));
                        }
                        refresh = ui.button("Refresh").clicked();
                    });
                    let can_watch = has_pc_install
                        && self.lobby.is_none()
                        && self.solo.is_none()
                        && self.playback.is_none()
                        && self.pc_playback.is_none()
                        && !self.pc_starting
                        && self.pc_game.is_none();
                    let list = self.pc_replays.as_deref().unwrap_or(&[]);
                    if self.pc_replays.is_none() {
                        ui.spinner();
                    } else if list.is_empty() {
                        card(ui, |ui| {
                            ui.set_width(ui.available_width());
                            heading(ui, "No PC replays yet");
                            ui.label(
                                RichText::new(
                                    "Linked PC co-op runs you play from now on are saved here, and solo runs when you turn that on. You can also import a .podrace-pc file.",
                                )
                                .color(WEAK),
                            );
                        });
                    }
                    for (index, replay) in list.iter().enumerate() {
                        let can_delete = self
                            .pc_playback
                            .as_ref()
                            .is_none_or(|playback| playback.path != replay.path);
                        let confirming =
                            can_delete && self.confirm_delete.as_ref() == Some(&replay.path);
                        match pc_replay_card(
                            ui,
                            replay,
                            can_watch,
                            has_pc_install,
                            can_delete,
                            confirming,
                        ) {
                            PcReplayAction::None => {}
                            PcReplayAction::Watch(title) => play = Some((index, title)),
                            PcReplayAction::Export => export_path = Some(replay.path.clone()),
                            PcReplayAction::Folder => {
                                open_folder = Some(replay.folder().to_path_buf())
                            }
                            PcReplayAction::ConfirmDelete => {
                                confirm = Some(Some(replay.path.clone()))
                            }
                            PcReplayAction::Keep => confirm = Some(None),
                            PcReplayAction::Delete => delete = Some(replay.path.clone()),
                        }
                    }
                });
            });
        if stop {
            self.stop_pc_replay();
        }
        if do_import {
            if let Some(src) = rfd::FileDialog::new()
                .set_title("Import a PC replay")
                .add_filter("Podrace PC replay", &[pc_replays::EXTENSION])
                .pick_file()
            {
                self.import_pc_replay(&src);
            }
        }
        if let Some(src) = export_path {
            let default_name = src
                .file_name()
                .and_then(|n| n.to_str())
                .unwrap_or("replay.podrace-pc");
            if let Some(dst) = rfd::FileDialog::new()
                .set_title("Export PC replay")
                .set_file_name(default_name)
                .add_filter("Podrace PC replay", &[pc_replays::EXTENSION])
                .save_file()
            {
                self.export_pc_replay(&src, &dst);
            }
        }
        if let Some(confirm) = confirm {
            self.confirm_delete = confirm;
        }
        if let Some(path) = delete {
            if let Err(e) = pc_replays::delete(&path) {
                self.error = Some(format!("Couldn't delete the replay: {e}"));
            }
            self.confirm_delete = None;
            refresh = true;
        }
        if let Some(path) = open_folder {
            open_path(&path);
        }
        if refresh {
            self.invalidate_pc_replays();
            self.load_pc_replays();
        }
        if let Some((index, title)) = play {
            self.play_pc_replay(index, title);
        }
    }

    fn pc_page(&mut self, ui: &mut egui::Ui) {
        if self.lobby.as_ref().is_some_and(|l| l.mode == RoomMode::Pc) {
            self.lobby_view(ui);
            return;
        }
        let running = self.pc_running(ui.ctx());
        let starting = self.pc_starting;
        let checked = self.pc_install().cloned();
        if pc::WINE && self.pc_linux.is_none() {
            self.pc_linux = Some(pc_linux::Monitor::start(
                self.dirs.data.clone(),
                self.settings.pc_game.is_none(),
                self.wake.clone(),
            ));
        }
        let linux_report = self.pc_linux.as_ref().map(|m| m.report());
        let in_gc_room = self
            .lobby
            .as_ref()
            .is_some_and(|l| l.mode == RoomMode::GameCube);
        let mut go_play = false;
        let mut go_settings = false;
        let mut start = false;
        let mut recheck_linux = false;
        egui::ScrollArea::vertical()
            .auto_shrink([false, false])
            .show(ui, |ui| {
                tab_body(ui, |ui| {
                    ui.label(
                        RichText::new(
                            "The Japanese PC release, the one without SecuROM. Open a room for co-op, or play locally.",
                        )
                        .color(WEAK),
                    );
                    self.banners(ui);
                    if let Some(report) = linux_report.as_ref().filter(|r| pc::WINE && r.ready) {
                        if linux_setup_banners(ui, report) {
                            recheck_linux = true;
                        }
                    }
                    if in_gc_room {
                        banner_frame(ACCENT).show(ui, |ui| {
                            ui.set_width(ui.available_width());
                            ui.horizontal(|ui| {
                                ui.label(
                                    RichText::new(
                                        "You're currently in a GameCube room. Leave it before starting a PC room.",
                                    )
                                    .color(TEXT),
                                );
                                ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                                    if ui.button("Go to GameCube room").clicked() {
                                        go_play = true;
                                    }
                                });
                            });
                        });
                    }
                    ui.columns(2, |cols| {
                        self.host_card(&mut cols[0], RoomMode::Pc);
                        self.join_card(&mut cols[1], RoomMode::Pc);
                    });
                    ui.add_space(4.0);
                    card(ui, |ui| {
                        ui.set_width(ui.available_width());
                        heading(ui, "Your PC game");
                        ui.spacing_mut().item_spacing.y = 6.0;
                        list_row(ui, "Your name", |ui| {
                            ui.add(
                                egui::TextEdit::singleline(&mut self.settings.name)
                                    .hint_text("What your partner sees")
                                    .desired_width(ui.available_width().min(260.0))
                                    .char_limit(24),
                            );
                        });
                        list_row(ui, "Game folder", |ui| {
                            ui.vertical(|ui| {
                                ui.spacing_mut().item_spacing.y = 6.0;
                                ui.add_space(6.0);
                                match &self.settings.pc_game {
                                    Some(path) => ui.add(
                                        egui::Label::new(
                                            RichText::new(path.display().to_string()).color(TEXT),
                                        )
                                        .wrap(),
                                    ),
                                    None => ui.label(RichText::new("None chosen").color(WEAK)),
                                };
                                ui.horizontal(|ui| {
                                    match &checked {
                                        Some(Ok(_)) => pill(ui, "Japanese 1.0", GOOD),
                                        Some(Err(pc::InstallError::Unsupported(_))) => {
                                            pill(ui, "Not the Japanese release", BAD)
                                        }
                                        Some(Err(_)) => pill(ui, "Can't use it", BAD),
                                        None => {}
                                    }
                                    if ui.button("Browse…").clicked() {
                                        let mut dialog = rfd::FileDialog::new()
                                            .set_title(format!("The folder with {}", pc::EXE_NAME));
                                        if pc::WINE {
                                            let found = linux_report
                                                .as_ref()
                                                .map(|r| r.installs.as_slice())
                                                .unwrap_or(&[]);
                                            if let Some(dir) = pc_linux::browse_start_dir(
                                                self.settings.pc_game.as_deref(),
                                                found,
                                            ) {
                                                dialog = dialog.set_directory(dir);
                                            }
                                        }
                                        if let Some(dir) = dialog.pick_folder() {
                                            self.settings.pc_game = Some(dir);
                                        }
                                    }
                                });
                                if self.settings.pc_game.is_none() {
                                    if let Some(report) = linux_report.as_ref().filter(|r| pc::WINE && !r.installs.is_empty()) {
                                        for path in &report.installs {
                                            ui.horizontal_wrapped(|ui| {
                                                let label = if report.installs.len() == 1 {
                                                    "Use found install"
                                                } else {
                                                    "Use"
                                                };
                                                if ui.button(label).clicked() {
                                                    self.settings.pc_game = Some(path.clone());
                                                }
                                                ui.label(
                                                    RichText::new(pc_linux::shorten_home(path))
                                                        .small()
                                                        .color(WEAK),
                                                );
                                            });
                                        }
                                    }
                                }
                                if let Some(Err(why)) = &checked {
                                    ui.add(
                                        egui::Label::new(
                                            RichText::new(why.to_string()).small().color(WEAK),
                                        )
                                        .wrap(),
                                    );
                                }
                            });
                        });
                        list_row(ui, "Room server", |ui| {
                            let server = if self.host_here {
                                format!("This computer, port {}", self.settings.host_port)
                            } else if self.settings.server.trim().is_empty() {
                                "Podrace's own server".to_string()
                            } else {
                                self.settings.server().to_string()
                            };
                            ui.label(RichText::new(server).color(TEXT))
                                .on_hover_text(self.settings.server());
                            if ui.link("Change").clicked() {
                                go_settings = true;
                            }
                        });
                        ui.add(egui::Separator::default().spacing(10.0));
                        ui.add_enabled_ui(!starting && !running, |ui| {
                            pc_display_options(ui, &mut self.settings, "Game default");
                            ui.horizontal_wrapped(|ui| {
                                ui.checkbox(&mut self.settings.pc_baby_menu, "Baby menu").on_hover_text(
                                    "The developers' LEGO Options debug menu, listed in Extras, \
                                     and pausing in cutscenes, for practice. In a room the host picks it.",
                                );
                                record_solo_checkbox(ui, &mut self.settings.pc_record_solo);
                            });
                        });
                        ui.horizontal(|ui| {
                            let ready = matches!(checked, Some(Ok(_)));
                            let label = if starting {
                                "Starting…"
                            } else if running {
                                "Playing"
                            } else {
                                "Play locally"
                            };
                            start = ui
                                .add_enabled(
                                    ready && !starting && !running && !in_gc_room,
                                    big_button(label, true).min_size(Vec2::new(180.0, 42.0)),
                                )
                                .clicked();
                            if starting {
                                ui.spinner();
                            }
                        });
                        ui.add(
                            egui::Label::new(
                                RichText::new(
                                    "Ctrl+Shift+R in the game restarts it quickly. In a room both \
                                     games restart, linked again, from the host's saves.",
                                )
                                .small()
                                .color(WEAK),
                            )
                            .wrap(),
                        );
                        if pc::WINE {
                            let note = match linux_report.as_ref().and_then(|r| r.wine_version.as_deref()) {
                                Some(ver) if pc::prefix_ready(&pc::prefix(&self.dirs.data)) => format!(
                                    "On Linux the game runs through Wine ({ver}), in a prefix of Podrace's own."
                                ),
                                _ => "On Linux the game runs through Wine, in a prefix of \
                                     Podrace's own. The first start sets it up."
                                    .to_string(),
                            };
                            ui.add(
                                egui::Label::new(RichText::new(note).small().color(WEAK)).wrap(),
                            );
                        }
                    });
                    let busy = starting || running;
                    let linux_blocker =
                        pc::WINE && linux_report.as_ref().is_some_and(|r| r.blocker.is_some());
                    let linux_gc_adapter =
                        pc::WINE && linux_report.as_ref().is_some_and(|r| r.gamecube_adapter);
                    ui.add_enabled_ui(!busy, |ui| {
                        self.pc_controls(ui, busy, linux_blocker, linux_gc_adapter)
                    });
                });
            });
        if recheck_linux {
            self.pc_linux = Some(pc_linux::Monitor::start(
                self.dirs.data.clone(),
                self.settings.pc_game.is_none(),
                self.wake.clone(),
            ));
        }
        if start {
            self.start_pc();
        }
        if go_play {
            self.settings.play_pc = false;
        }
        if go_settings {
            self.page = Page::Settings;
        }
    }

    /// The PC game's controls. `busy` while the game is open: it reads the controllers then.
    fn pc_controls(
        &mut self,
        ui: &mut egui::Ui,
        busy: bool,
        linux_blocker: bool,
        linux_gc_adapter: bool,
    ) {
        use crate::pc_input::{defaults, keys_held, ACTIONS};
        const ESC: u8 = 27;
        const START: usize = ACTIONS.len() - 1;
        self.pc_controls_shown = true;
        if busy {
            self.pc_pads = None;
            self.pc_binding = None;
        } else if !linux_blocker
            && self.pc_pads.is_none()
            && pc::prefix_ready(&pc::prefix(&self.dirs.data))
        {
            self.look_for_pads();
        }
        let seen = self.pc_pads.as_ref().map(|w| w.seen());
        let players = self.settings.pc_players;
        let view = PcControls {
            players: &players,
            seen: seen.as_ref(),
            keys: keys_held(ui.ctx()),
            waiting: self.pc_binding.map(|b| (b.player, b.action)),
            linux_blocker,
            linux_gc_adapter,
        };
        if let Some(mut waiting) = self.pc_binding {
            // Keep Tab, Enter and Space from working the page.
            ui.input_mut(|i| {
                i.events
                    .retain(|e| !matches!(e, egui::Event::Key { .. } | egui::Event::Text(_)))
            });
            let player = &mut self.settings.pc_players[waiting.player];
            let held = view.held(waiting.player);
            // Esc cancels, except where it's the keyboard's own default.
            let binds_esc = player.controller.is_none() && waiting.action == START;
            let pressed = waiting.before.pressed(&held);
            self.pc_binding = if view.keys.has(ESC) && !binds_esc {
                None
            } else if let Some(code) = pressed {
                player.bind(waiting.action, code);
                (waiting.all && waiting.action < START).then_some(PcBinding {
                    action: waiting.action + 1,
                    before: held,
                    ..waiting
                })
            } else {
                Some(waiting)
            };
            ui.ctx()
                .request_repaint_after(std::time::Duration::from_millis(15));
        }
        match pc_controls_card(ui, &view) {
            Some(PcControl::Device(player, device)) => {
                self.settings.pc_players[player].choose(device);
                self.pc_binding = None;
            }
            Some(PcControl::Wait(player, action, all)) => {
                self.pc_binding = Some(PcBinding {
                    player,
                    action,
                    all,
                    before: view.held(player),
                });
            }
            Some(PcControl::Stop) => self.pc_binding = None,
            Some(PcControl::Bind(player, action, code)) => {
                self.settings.pc_players[player].bind(action, code);
                self.pc_binding = None;
            }
            Some(PcControl::Reset(player)) => {
                let mut default = defaults(player);
                let player = &mut self.settings.pc_players[player];
                default.controller = player.controller;
                default.buttons = crate::pc_input::default_buttons(player.kind());
                *player.codes_mut() = *default.codes();
                self.pc_binding = None;
            }
            Some(PcControl::Look) => self.look_for_pads(),
            None => {}
        }
    }

    fn look_for_pads(&mut self) {
        let prefix = pc::prefix(&self.dirs.data);
        let log = self.dirs.data.join("pc-game.log");
        self.pc_pads = Some(crate::pc_pads::Watcher::start(
            move || pc::pads_command(&prefix, &log),
            self.wake.clone(),
        ));
    }

    fn controls_page(&mut self, ui: &mut egui::Ui) {
        egui::ScrollArea::vertical()
            .auto_shrink([false, false])
            .show(ui, |ui| {
            page_body(ui, |ui| {
                page_header(
                    ui,
                    "Controls",
                    "A GameCube controller on the adapter plays without setup. Without one, set up the keyboard or a gamepad.",
                );
                self.banners(ui);
                card(ui, |ui| {
                    ui.set_width(ui.available_width());
                    heading(ui, "Hotkeys");
                    let reset = controls::reset_binding(&self.dirs.user).unwrap_or_else(|| "Not bound".into());
                    egui::Grid::new("keys").num_columns(2).min_col_width(150.0).spacing([16.0, 10.0]).show(ui, |ui| {
                        // Dolphin writes alternatives as "R|SDL/0/*:Back": a key, or a gamepad's button.
                        let reset: Vec<String> = reset
                            .split('|')
                            .map(|k| match k.rsplit_once(':') {
                                Some((device, button)) if device.contains('/') => format!("{button} on a gamepad"),
                                _ => k.to_string(),
                            })
                            .collect();
                        let reset: Vec<&str> = reset.iter().map(String::as_str).collect();
                        for (what, keys, between) in [
                            ("Reset", reset, "or"),
                            (
                                "Fullscreen",
                                if cfg!(windows) { vec!["Alt+Enter", "F11"] } else { vec!["Alt+Enter"] },
                                "or",
                            ),
                        ] {
                            ui.label(RichText::new(what).color(WEAK));
                            ui.horizontal(|ui| {
                                ui.spacing_mut().item_spacing.x = 6.0;
                                for (i, k) in keys.into_iter().enumerate() {
                                    if i > 0 {
                                        ui.label(RichText::new(between).color(FAINT));
                                    }
                                    keycap(ui, k);
                                }
                            });
                            ui.end_row();
                        }
                    });
                    ui.add_space(4.0);
                    ui.label(
                        RichText::new("Reset presses the console's reset button for both players on the same frame: \
                             use it on an episode's last status screen to skip the ending.")
                            .color(WEAK),
                    );
                });
                self.controllers_section(ui);
                card(ui, |ui| {
                    ui.set_width(ui.available_width());
                    heading(ui, "Copy or reset");
                    ui.label(
                        RichText::new("Copying brings Dolphin's ports 1 and 2 into the setup above. A port Dolphin \
                             doesn't play keeps what it has here, and port 1 always keeps keys.")
                            .color(WEAK),
                    );
                    ui.add_space(4.0);
                    ui.horizontal_wrapped(|ui| {
                        if let Some(dir) = controls::dolphin_config_dirs().into_iter().next() {
                            if ui
                                .button("Copy my Dolphin controls")
                                .on_hover_text(dir.display().to_string())
                                .clicked()
                            {
                                self.import_controls(&dir);
                            }
                        }
                        if ui
                            .button("Copy from another Dolphin…")
                            .on_hover_text("Pick the GCPadNew.ini in a Dolphin's Config folder, such as a portable Dolphin's User/Config.")
                            .clicked()
                        {
                            if let Some(dir) = rfd::FileDialog::new()
                                .set_title("Dolphin's GCPadNew.ini")
                                .add_filter("GCPadNew.ini", &["ini"])
                                .pick_file()
                                .and_then(|file| file.parent().map(std::path::Path::to_path_buf))
                            {
                                self.import_controls(&dir);
                            }
                        }
                        if ui.button("Use Podrace's defaults").clicked() {
                            self.binding = None;
                            match controls::reset_defaults(&self.dirs.user) {
                                Ok(()) => self.notice = Some(self.controls_saved("Controls are back to Podrace's defaults.")),
                                Err(e) => self.error = Some(e.to_string()),
                            }
                        }
                        if ui.button("Open the config folder").clicked() {
                            open_path(&controls::config_dir(&self.dirs.user));
                        }
                    });
                    ui.label(
                        RichText::new("For analog triggers, dead zones or anything else, use Podrace Dolphin \
                             (Settings, then All options): Controllers, then Configure for port 1 or 2. Mappings are in \
                             Dolphin's GCPadNew.ini and Hotkeys.ini (General/Reset).")
                            .small()
                            .color(FAINT),
                    );
                });
                self.adapter_section(ui);
            });
        });
    }

    /// A notice for a controls change: a running game keeps the mapping it started with.
    fn controls_saved(&self, done: &str) -> String {
        if self.busy_for_update() {
            format!("{done} The game that's running keeps its controls until it next starts.")
        } else {
            done.to_string()
        }
    }

    fn import_controls(&mut self, dir: &std::path::Path) {
        self.binding = None;
        self.controls_port = 1;
        match controls::import_from_dolphin(&self.dirs.user, dir) {
            Ok(note) => self.notice = Some(self.controls_saved(&note)),
            Err(e) => self.error = Some(format!("Couldn't copy them: {e}")),
        }
    }

    /// Ports 1 and 2: a key rebound by clicking it and pressing a key, a gamepad button by
    /// picking it.
    fn controllers_section(&mut self, ui: &mut egui::Ui) {
        let port = self.controls_port;
        let user = self.dirs.user.clone();
        let saved = |app: &mut Self, result: std::io::Result<()>, what: &str| match result {
            Ok(()) if app.busy_for_update() => app.notice = Some(app.controls_saved("Saved.")),
            Ok(()) => {}
            Err(e) => app.error = Some(format!("Couldn't save {what}: {e}")),
        };
        if let Some(input) = self.binding {
            match take_key_press(ui) {
                Some(KeyPress::Cancel) => self.binding = None,
                Some(KeyPress::Key(name)) => {
                    self.binding = None;
                    saved(self, controls::set_key(&user, port, input, Some(name)), "the key");
                }
                Some(KeyPress::Unsupported) => {
                    self.error = Some("Podrace can't bind that key. Pick another, or press Esc.".into());
                }
                None => {}
            }
        }
        self.read_adapter();
        let bindings = controls::port_bindings(&user, port);
        let other = controls::port_bindings(&user, 3 - port);
        let other_gamepad = other
            .buttons
            .values()
            .any(|b| !b.is_empty())
            .then_some(other.gamepad)
            .filter(|_| other.device != controls::PortDevice::Unplugged);
        let shared_keys = controls::shared_keys(&user, port);
        let view = PortView {
            port,
            bindings: &bindings,
            other_gamepad,
            shared_keys,
            adapter: AdapterSeen::of(self.adapter.as_ref()),
            waiting: self.binding,
        };
        match controllers_card(ui, view) {
            Some(PortAction::Port(p)) => {
                self.controls_port = p;
                self.binding = None;
            }
            Some(PortAction::Bind(input)) => {
                self.binding = (self.binding != Some(input)).then_some(input);
                self.error = None;
            }
            Some(PortAction::Clear(input)) => {
                self.binding = None;
                saved(self, controls::set_key(&user, port, input, None), "the key");
            }
            Some(PortAction::Button(input, control)) => {
                self.binding = None;
                saved(self, controls::set_button(&user, port, input, control), "the button");
            }
            Some(PortAction::Gamepad(n)) => {
                self.binding = None;
                saved(self, controls::set_gamepad(&user, port, n), "the gamepad");
            }
            Some(PortAction::Reset) => {
                self.binding = None;
                match controls::reset_port(&user, port) {
                    Ok(()) => self.notice = Some(self.controls_saved(&format!("Port {port} is back to Podrace's defaults."))),
                    Err(e) => self.error = Some(e.to_string()),
                }
            }
            None => {}
        }
        if self.binding.is_some() {
            ui.ctx().request_repaint();
        }
    }

    /// The GameCube adapter's card, once its state has been read (not on macOS).
    fn adapter_section(&mut self, ui: &mut egui::Ui) {
        self.read_adapter();
        ui.ctx()
            .request_repaint_after(std::time::Duration::from_secs(3));
        let Some(status) = self.adapter.clone() else {
            return;
        };
        let busy = AdapterBusy {
            applying: self.adapter_applying,
            game: self.busy_for_update(),
        };
        let beside = self
            .exe
            .as_deref()
            .and_then(|exe| exe.parent())
            .map(|dir| dir.join("hidusbf"))
            .filter(|dir| dir.exists());
        match adapter_card(ui, &status, &mut self.adapter_choice, busy) {
            Some(AdapterAction::Apply(change)) => self.apply_adapter(change),
            Some(AdapterAction::Open(url)) => open_url(url),
            Some(AdapterAction::Credits) => match beside {
                Some(dir) => open_path(&dir),
                None => open_url(adapter::HIDUSBF_URL),
            },
            None => {}
        }
    }
}

/// What's keeping the adapter's rate from changing right now.
#[derive(Clone, Copy, Default)]
struct AdapterBusy {
    /// A change is waiting on Windows.
    applying: bool,
    /// A game is open: restarting the adapter would drop its controllers.
    game: bool,
}

enum AdapterAction {
    Apply(adapter::Change),
    Open(&'static str),
    /// hidusbf's readme and Podrace's notice, beside the program.
    Credits,
}

/// The rate the adapter runs at, as a pill: gold when overclocked.
fn rate_pill(ui: &mut egui::Ui, hz: Option<u32>) {
    match hz {
        Some(hz) if hz > adapter::STOCK_HZ => pill(ui, &format!("{hz} Hz"), ACCENT),
        Some(hz) => pill(ui, &format!("{hz} Hz"), WEAK),
        None => pill(ui, "Not plugged in", WEAK),
    }
}

/// The card's heading, with the adapter's rate on the right.
fn adapter_heading(ui: &mut egui::Ui, hz: Option<u32>) {
    ui.horizontal(|ui| {
        heading(ui, "GameCube adapter");
        ui.with_layout(Layout::right_to_left(Align::Center), |ui| rate_pill(ui, hz));
    });
}

/// Rates as a row of joined buttons; true when one was clicked.
fn rate_picker(ui: &mut egui::Ui, value: &mut u32, enabled: bool) -> bool {
    let cell = Vec2::new(92.0, 36.0);
    let (rect, _) = ui.allocate_exact_size(
        Vec2::new(cell.x * adapter::RATES.len() as f32, cell.y),
        Sense::hover(),
    );
    let p = ui.painter();
    p.rect_filled(rect, 8, WELL);
    p.rect_stroke(rect, 8, Stroke::new(1.0, EDGE), egui::StrokeKind::Inside);
    let mut clicked = false;
    for (i, hz) in adapter::RATES.into_iter().enumerate() {
        let r = Rect::from_min_size(rect.min + Vec2::new(cell.x * i as f32, 0.0), cell);
        let id = ui.scope_id().with(("adapter-rate", hz));
        let sense = if enabled {
            Sense::click()
        } else {
            Sense::hover()
        };
        let response = ui.interact(r, id, sense);
        let selected = *value == hz;
        let inner = r.shrink(3.0);
        let p = ui.painter();
        if selected {
            p.rect_filled(
                inner,
                6,
                if enabled {
                    ACCENT
                } else {
                    ACCENT.gamma_multiply(0.5)
                },
            );
        } else if response.hovered() && enabled {
            p.rect_filled(inner, 6, HOVER);
        }
        let color = match (selected, enabled) {
            (true, _) => INK,
            (false, true) => TEXT,
            (false, false) => FAINT,
        };
        p.text(
            inner.center(),
            Align2::CENTER_CENTER,
            format!("{hz} Hz"),
            FontId::proportional(15.0),
            color,
        );
        if response.clicked() {
            *value = hz;
            clicked = true;
        }
        if enabled {
            response.on_hover_cursor(egui::CursorIcon::PointingHand);
        }
    }
    clicked
}

/// The Controls page's GameCube adapter card: the rate the adapter is polled at, and on Windows,
/// hidusbf to change it.
fn adapter_card(
    ui: &mut egui::Ui,
    status: &adapter::Status,
    choice: &mut Option<u32>,
    busy: AdapterBusy,
) -> Option<AdapterAction> {
    match status {
        adapter::Status::Unsupported => None,
        adapter::Status::Linux(linux) => card(ui, |ui| {
            ui.set_width(ui.available_width());
            adapter_linux(ui, linux)
        }),
        adapter::Status::Windows(win) => card(ui, |ui| {
            ui.set_width(ui.available_width());
            adapter_windows(ui, win, choice, busy)
        }),
    }
}

fn adapter_linux(ui: &mut egui::Ui, linux: &adapter::Linux) -> Option<AdapterAction> {
    let mut action = None;
    let first = linux.adapters.first();
    adapter_heading(ui, first.map(|a| a.hz.unwrap_or(adapter::STOCK_HZ)));
    ui.label(
        RichText::new(
            "On Linux, the gcadapter-oc kernel module overclocks the adapter. Podrace shows the rate \
             the kernel polls it at.",
        )
        .color(WEAK),
    );
    list_row(ui, "Adapter", |ui| match &linux.adapters[..] {
        [] => {
            ui.label(RichText::new("Not plugged in").color(WEAK));
        }
        adapters => {
            for (i, a) in adapters.iter().enumerate() {
                if i > 0 {
                    ui.label(RichText::new("·").color(FAINT));
                }
                let rate =
                    a.hz.map_or("rate unknown".to_string(), |hz| format!("{hz} Hz"));
                ui.label(format!("USB {}, {rate}", a.port));
            }
        }
    });
    list_row(ui, "Kernel module", |ui| {
        if linux.module {
            dot(ui, GOOD);
            let rate = linux
                .module_interval
                .map(|ms| format!(", set to {} Hz", adapter::hz(ms)))
                .unwrap_or_default();
            ui.label(format!("gcadapter_oc is loaded{rate}"));
        } else {
            ui.label(RichText::new("gcadapter_oc isn't loaded").color(WEAK));
            if ui.link("Get gcadapter-oc-kmod").clicked() {
                action = Some(AdapterAction::Open(adapter::KMOD_URL));
            }
        }
    });
    action
}

fn adapter_windows(
    ui: &mut egui::Ui,
    win: &adapter::Windows,
    choice: &mut Option<u32>,
    busy: AdapterBusy,
) -> Option<AdapterAction> {
    let mut action = None;
    let plugged = !win.adapters.is_empty();
    let configured = win.configured_hz();
    // What the adapter runs at now: the set rate once hidusbf is running under it.
    let live = win
        .adapters
        .first()
        .map(|a| match (a.filtered, a.started, win.service) {
            (true, true, adapter::Service::Running) => configured,
            _ => adapter::STOCK_HZ,
        });
    adapter_heading(ui, live);
    if win.broken() {
        banner_fixed(
            ui,
            "hidusbf is set on the adapter but isn't installed, so the adapter can't start. Apply \
             a rate to install it, or choose 125 Hz to take it off.",
            BAD,
        );
    }
    let mut picked = choice.unwrap_or(configured);
    ui.add_space(2.0);
    ui.label(RichText::new("Polling rate").small().color(WEAK));
    let can_change = plugged && !busy.applying && !busy.game;
    ui.horizontal(|ui| {
        if rate_picker(ui, &mut picked, can_change) {
            *choice = (picked != configured || win.broken()).then_some(picked);
        }
        ui.add_space(6.0);
        // A broken setup reinstalls at the rate it's already set to.
        let changed = choice.is_some_and(|c| c != configured) || win.broken();
        let label = if busy.applying {
            "Applying…"
        } else {
            "Apply"
        };
        let apply = ui.add_enabled(
            can_change && changed,
            egui::Button::new(RichText::new(label).color(if changed { INK } else { WEAK }))
                .fill(if changed { ACCENT } else { RAISED })
                .min_size(Vec2::new(96.0, 36.0)),
        );
        if apply.clicked() {
            action = Some(AdapterAction::Apply(adapter::Change::Rate(picked)));
        }
    });
    let note = if !plugged {
        "Plug in the adapter (Wii U or Mayflash, in Wii U mode) to change its rate.".to_string()
    } else if busy.game {
        "Close the game first: the adapter restarts to change its rate.".to_string()
    } else if busy.applying {
        "Waiting for Windows setup to finish…".to_string()
    } else {
        "125 Hz is the adapter's own rate. Applying asks Windows for permission, then restarts \
         the adapter, which takes a second."
            .to_string()
    };
    ui.label(RichText::new(note).small().color(WEAK));

    list_row(ui, "Adapter", |ui| match win.adapters.first() {
        None => {
            ui.label(RichText::new("Not plugged in").color(WEAK));
        }
        Some(a) => {
            dot(ui, if a.started { GOOD } else { BAD });
            let driver = a.driver.as_deref().unwrap_or("no driver");
            let state = if a.started {
                "Connected"
            } else {
                "Not started"
            };
            ui.label(format!("{state}, {driver}"));
            if a.filtered {
                ui.label(RichText::new("· hidusbf on").color(WEAK));
            }
            if win.adapters.len() > 1 {
                ui.label(RichText::new(format!("· {} adapters", win.adapters.len())).color(WEAK));
            }
            let label = if win.adapters.iter().all(|a| {
                a.driver
                    .as_deref()
                    .is_some_and(|driver| driver.eq_ignore_ascii_case("WinUSB"))
            }) {
                "Reinstall WinUSB"
            } else {
                "Install WinUSB"
            };
            if ui
                .add_enabled(can_change, egui::Button::new(label))
                .on_hover_text("Downloads Slippi’s WinUSB installer for the GameCube adapter. Windows may ask for administrator permission.")
                .on_disabled_hover_text("Close the game before installing WinUSB.")
                .clicked()
            {
                action = Some(AdapterAction::Apply(adapter::Change::InstallWinUsb));
            }
        }
    });
    list_row(ui, "hidusbf", |ui| match (&win.driver, win.service) {
        (None, _) | (_, adapter::Service::Missing) => {
            ui.label(
                RichText::new("Not installed. Podrace installs it when you apply a faster rate.")
                    .color(WEAK),
            );
        }
        (Some(file), service) => {
            dot(
                ui,
                if service == adapter::Service::Running {
                    GOOD
                } else {
                    WEAK
                },
            );
            let state = if service == adapter::Service::Running {
                "running"
            } else {
                "installed"
            };
            ui.label(format!("{} {state}", file.version));
            if file.patching() {
                ui.label(RichText::new("· patching build, kept as is").color(WEAK));
            } else if file.older() {
                let update = ui.add_enabled(
                    !busy.applying && !busy.game,
                    egui::Button::new(format!("Update to {}", adapter::BUNDLED_VERSION)),
                );
                if update
                    .on_hover_text(
                        "Replaces hidusbf.sys with the signed build Podrace ships, which works with \
                         Memory Integrity on. If you overclock a low-speed mouse with hidusbf, get \
                         SweetLow's newest patching build instead.",
                    )
                    .clicked()
                {
                    action = Some(AdapterAction::Apply(adapter::Change::UpdateDriver));
                }
            }
        }
    });
    ui.add(egui::Separator::default().spacing(10.0));
    ui.horizontal_wrapped(|ui| {
        ui.spacing_mut().item_spacing.x = 4.0;
        ui.label(
            RichText::new(
                "Overclocking uses hidusbf by SweetLow, signed with Battle Beaver Customs' help.",
            )
            .small()
            .color(FAINT),
        );
        if ui.link(RichText::new("hidusbf").small()).clicked() {
            action = Some(AdapterAction::Open(adapter::HIDUSBF_URL));
        }
        ui.label(RichText::new("·").small().color(FAINT));
        if ui
            .link(RichText::new("Credits and readme").small())
            .clicked()
        {
            action = Some(AdapterAction::Credits);
        }
    });
    action
}

// --- Pieces --------------------------------------------------------------------------------------

/// What a replay's game is doing, in words.
enum SoloAction {
    None,
    Start,
    Stop,
}

fn solo_run_options(
    ui: &mut egui::Ui,
    save_replays: &mut bool,
    room_timer: &mut bool,
    fast_loads: &mut bool,
) {
    ui.horizontal_wrapped(|ui| {
        ui.checkbox(save_replays, "Save replays")
            .on_hover_text("Save each run as a single replay file.");
        ui.checkbox(room_timer, "Room timer")
            .on_hover_text("Show an in-game timer that freezes during room loads.");
        ui.checkbox(fast_loads, "Fast loads").on_hover_text(
            "Turns off Emulate Disc Speed and the game's wait after each file it loads, and runs \
             loading screens at full speed. Unlocks load times for NoCuts runs that allow it.",
        );
    });
}

fn solo_card_view(
    ui: &mut egui::Ui,
    running_status: Option<&str>,
    save_replays: &mut bool,
    room_timer: &mut bool,
    fast_loads: &mut bool,
) -> SoloAction {
    let mut action = SoloAction::None;
    card(ui, |ui| {
        ui.set_width(ui.available_width());
        ui.horizontal(|ui| {
            // Leave the button its column, so the text wraps beside it.
            let text_width = (ui.available_width() - 120.0 - 24.0).max(160.0);
            ui.vertical(|ui| {
                ui.set_max_width(text_width);
                game_text(ui, "Play solo", 36.0, 0.0, TEXT);
                let text = match running_status {
                    Some(status) => status.to_string(),
                    None if *save_replays => {
                        "Run the game with no added input delay, saved to Replays. A second \
                         player can join on port 2 (Controls)."
                            .to_string()
                    }
                    None => {
                        "Run the game with no added input delay. A second player can join on \
                         port 2 (Controls)."
                            .to_string()
                    }
                };
                ui.add(egui::Label::new(RichText::new(text).color(WEAK)).wrap());
                if running_status.is_none() {
                    solo_run_options(ui, save_replays, room_timer, fast_loads);
                }
            });
            ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                if running_status.is_some() {
                    if ui
                        .add_sized([120.0, 44.0], big_button("Stop", false))
                        .clicked()
                    {
                        action = SoloAction::Stop;
                    }
                } else if ui
                    .add_sized([120.0, 44.0], big_button("Start", false))
                    .clicked()
                {
                    action = SoloAction::Start;
                }
            });
        });
    });
    action
}

fn solo_status(solo: &crate::Solo) -> String {
    match solo.status.as_str() {
        "preparing" => format!("Preparing shaders {}", solo.detail),
        _ => "The game is running. Close its window or press Stop to end the run.".to_string(),
    }
}

fn seek_progress(detail: &str) -> Option<(u32, u32, u32)> {
    let (begin, rest) = detail.split_once('/')?;
    let (at, target) = rest.split_once('/')?;
    Some((begin.parse().ok()?, at.parse().ok()?, target.parse().ok()?))
}

enum ReplayAction {
    None,
    Watch(String),
    Folder,
    ConfirmDelete,
    Keep,
    Delete,
}

enum ReplayRow {
    Run(usize),
    /// Back-to-back resets with the same partner (or solo), newest first.
    Resets(Vec<usize>),
}

/// The Replays page's rows: each run on its own, and each stretch of resets folded into one row.
fn replay_rows(list: &[replays::Replay]) -> Vec<ReplayRow> {
    let mut rows = Vec::new();
    for (index, replay) in list.iter().enumerate() {
        if !replay.is_reset() {
            rows.push(ReplayRow::Run(index));
            continue;
        }
        if let Some(ReplayRow::Resets(group)) = rows.last_mut() {
            let last = &list[*group.last().unwrap()].meta;
            if last.solo == replay.meta.solo && last.partner == replay.meta.partner {
                group.push(index);
                continue;
            }
        }
        rows.push(ReplayRow::Resets(vec![index]));
    }
    rows
}

/// A folded stretch of resets. True when Show or Hide was clicked.
fn resets_card(ui: &mut egui::Ui, group: &[&replays::Replay], open: bool) -> bool {
    let mut toggle = false;
    let newest = group[0];
    let oldest = group[group.len() - 1];
    let frames: u32 = group.iter().map(|r| r.frames).sum();
    let size: u64 = group.iter().map(|r| r.size).sum();
    let count = if group.len() == 1 {
        "1 reset".to_string()
    } else {
        format!("{} resets", group.len())
    };
    let who = if newest.meta.solo {
        "Solo".to_string()
    } else if newest.meta.partner.is_empty() {
        "With your partner".to_string()
    } else {
        format!("With {}", newest.meta.partner)
    };
    let mut about = replays::date(oldest.meta.started);
    if group.len() > 1 {
        let (y0, m0, d0, ..) = replays::civil(oldest.meta.started);
        let (y1, m1, d1, h, mi, _) = replays::civil(newest.meta.started);
        if (y0, m0, d0) == (y1, m1, d1) {
            // "7 Dec 2026, 23:47 to 23:58 UTC"
            about.truncate(about.len() - " UTC".len());
            about.push_str(&format!(" to {h:02}:{mi:02} UTC"));
        } else {
            about.push_str(&format!(" to {}", replays::date(newest.meta.started)));
        }
    }
    about.push_str(&format!(
        "  ·  {} in all  ·  {}  ·  None got past the first level",
        replays::duration(frames),
        replays::format_size(size)
    ));
    card(ui, |ui| {
        ui.set_width(ui.available_width());
        ui.horizontal(|ui| {
            heading(ui, &format!("{who}: {count}"));
            ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                toggle = ui.button(if open { "Hide" } else { "Show" }).clicked();
            });
        });
        ui.add(egui::Label::new(RichText::new(about).small().color(WEAK)).wrap());
    });
    toggle
}

fn replay_card(
    ui: &mut egui::Ui,
    replay: &replays::Replay,
    can_watch: bool,
    can_delete: bool,
    confirming: bool,
) -> ReplayAction {
    let mut action = ReplayAction::None;
    let meta = &replay.meta;
    let partner = if meta.partner.is_empty() {
        "your partner"
    } else {
        &meta.partner
    };
    let date = replays::date(meta.started);
    card(ui, |ui| {
        ui.set_width(ui.available_width());
        let mut about = format!("{date}  ·  {}", replays::duration(replay.frames));
        if replay.is_reset() {
            about.push_str("  ·  Reset");
        }
        if replay.size > 0 {
            about.push_str(&format!("  ·  {}", replays::format_size(replay.size)));
        }
        if !meta.version.is_empty() {
            about.push_str(&format!("  ·  Podrace {}", meta.version));
        }
        if meta.spectator {
            about.push_str("  ·  Spectator");
        }
        if meta.dual_core {
            about.push_str("  ·  Dual core");
        }
        if meta.fast_loads {
            about.push_str("  ·  Fast loads");
        }
        if meta.codes {
            about.push_str("  ·  Gecko codes on");
        }
        ui.horizontal(|ui| {
            if meta.solo {
                heading(ui, "Solo");
            } else {
                heading(ui, &format!("With {partner}"));
            }
            ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                if confirming {
                    if ui.button(RichText::new("Delete it").color(BAD)).clicked() {
                        action = ReplayAction::Delete;
                    }
                    if ui.button("Keep").clicked() {
                        action = ReplayAction::Keep;
                    }
                } else if ui
                    .add_enabled(can_delete, egui::Button::new("Delete"))
                    .clicked()
                {
                    action = ReplayAction::ConfirmDelete;
                }
                if ui.button("Folder").clicked() {
                    action = ReplayAction::Folder;
                }
                if ui
                    .add_enabled(can_watch, egui::Button::new("Watch"))
                    .clicked()
                {
                    let title = if meta.solo {
                        "your solo run".to_string()
                    } else {
                        format!("the run with {partner}")
                    };
                    action = ReplayAction::Watch(title);
                }
            });
        });
        ui.add(egui::Label::new(RichText::new(about).small().color(WEAK)).wrap());
    });
    action
}

fn playback_status(playback: &crate::Playback) -> String {
    match playback.status.as_str() {
        "preparing" => format!("Preparing shaders {}", playback.detail),
        "seeking" => seek_progress(&playback.detail)
            .map(|(_, _, target)| format!("Seeking to {}", replays::duration(target)))
            .unwrap_or_else(|| "Seeking in the recording".to_string()),
        "playing" => "Playing in the game window.".to_string(),
        "paused" => "Paused in the game window.".to_string(),
        "ended" => playback.detail.clone(),
        _ => "Starting the game".to_string(),
    }
}

fn pc_play_progress(detail: &str) -> Option<(u32, u32)> {
    let (at, total) = detail.split_once('/')?;
    Some((at.parse().ok()?, total.parse().ok()?))
}

/// How this player's PC game is shown. `saved` names the size from the game's own options.
fn pc_display_options(ui: &mut egui::Ui, s: &mut settings::Settings, saved: &str) {
    row(ui, "Resolution", |ui| {
        let mut modes = vec![(None, saved.to_owned())];
        modes.extend(
            pc::RESOLUTIONS
                .iter()
                .map(|&(w, h)| (Some((w, h)), format!("{w} × {h}"))),
        );
        combo(ui, "pc_resolution", &mut s.pc_resolution, modes).on_hover_text(
            "How sharply the game draws. 640 × 480 is softer, like GameCube, and can look smoother \
             in motion. The picture is always 4:3, with black bars on a wider screen instead of \
             stretching.",
        );
    });
    if !pc::WINE && !s.pc_windowed {
        row(ui, "Refresh rate", |ui| {
            let mut rates = vec![(None, "Automatic (best)".to_owned())];
            rates.extend([60, 120, 144, 165, 240].map(|hz| {
                // 60 fps can't be even on the others without variable refresh.
                let note = if hz % 60 == 0 { "" } else { " (G-Sync/FreeSync only)" };
                (Some(hz), format!("{hz} Hz{note}"))
            }));
            combo(ui, "pc_refresh", &mut s.pc_refresh, rates).on_hover_text(
                "The game runs at 60 fps. Automatic picks a rate that shows it evenly, and uses \
                 G-Sync or FreeSync when it's on. Without them, 144 and 165 Hz stutter.",
            );
        });
    }
    ui.horizontal_wrapped(|ui| {
        if !s.pc_windowed {
            ui.checkbox(&mut s.pc_vsync, "VSync")
                .on_hover_text("Never tears. Off, it can feel a little quicker but may tear.");
        }
        ui.checkbox(&mut s.pc_windowed, "Windowed");
    });
}

/// A PC room's settings: the host's for both games, then this player's own. `synced` when both
/// launchers can share the host's.
fn pc_room_options(
    ui: &mut egui::Ui,
    s: &mut settings::Settings,
    host: bool,
    synced: bool,
    host_baby_menu: bool,
) {
    let hover = "The developers' LEGO Options debug menu, listed in Extras, and pausing in \
                 cutscenes, for practice. Both games get the host's choice.";
    let section = |ui: &mut egui::Ui, title: &str, note: &str| {
        ui.horizontal_wrapped(|ui| {
            ui.label(RichText::new(title).strong().color(TEXT));
            ui.label(RichText::new(note).color(WEAK));
        });
    };
    section(ui, "Both games", if host { "You pick these." } else { "The host picks these." });
    if host {
        ui.add_enabled(synced, egui::Checkbox::new(&mut s.pc_baby_menu, "Baby menu"))
            .on_hover_text(hover)
            .on_disabled_hover_text("Your partner's Podrace is too old to share it.");
    } else {
        let mut baby_menu = synced && host_baby_menu;
        ui.add_enabled(false, egui::Checkbox::new(&mut baby_menu, "Baby menu"))
            .on_disabled_hover_text(hover);
    }
    ui.add_space(8.0);
    section(ui, "Your game only", "Your partner picks their own, and they don't have to match.");
    // The guest's game starts from the host's options file.
    pc_display_options(ui, s, if host { "Game default" } else { "Same as the host's game" });
    ui.checkbox(&mut s.pc_show_ping, "Show ping").on_hover_text(
        "The game shows the round trip to your partner in the bottom-right corner, where its \
         frame counter would go.",
    );
}

fn record_solo_checkbox(ui: &mut egui::Ui, on: &mut bool) {
    ui.checkbox(on, "Record solo runs").on_hover_text(
        "Save each run you play locally as a replay. Level music and the opening movies are off \
         while recording, so it plays back the same every time.",
    );
}

fn pc_playback_status(playback: &crate::PcPlayback) -> String {
    match playback.status.as_str() {
        "playing" => match pc_play_progress(&playback.detail) {
            Some((at, total)) => format!(
                "Playing in the game window ({} / {}).",
                replays::duration(at),
                replays::duration(total)
            ),
            None => format!(
                "Playing in the game window ({}).",
                replays::duration(playback.total_frames)
            ),
        },
        "ended" => playback.detail.clone(),
        _ => "Starting the PC game…".to_string(),
    }
}

enum PcReplayAction {
    None,
    Watch(String),
    Export,
    Folder,
    ConfirmDelete,
    Keep,
    Delete,
}

fn pc_replay_card(
    ui: &mut egui::Ui,
    replay: &pc_replays::PcReplay,
    can_watch: bool,
    has_pc_install: bool,
    can_delete: bool,
    confirming: bool,
) -> PcReplayAction {
    let mut action = PcReplayAction::None;
    let meta = &replay.meta;
    let compat = replay.compatibility();
    let partner = if meta.partner.is_empty() {
        "your partner"
    } else {
        &meta.partner
    };
    let date = replays::date(meta.started);
    card(ui, |ui| {
        ui.set_width(ui.available_width());
        let mut about = format!("{date}  ·  {}", replays::duration(replay.frames));
        if replay.size > 0 {
            about.push_str(&format!("  ·  {}", replays::format_size(replay.size)));
        }
        if !meta.version.is_empty() {
            about.push_str(&format!("  ·  Podrace {}", meta.version));
        }
        if !meta.solo {
            about.push_str(&format!("  ·  P{}", meta.seat.min(1) + 1));
            if meta.delay == 0 {
                about.push_str("  ·  Auto delay");
            } else {
                about.push_str(&format!("  ·  Delay {}", meta.delay));
            }
        }
        if meta.baby_menu {
            about.push_str("  ·  Baby menu");
        }
        ui.horizontal(|ui| {
            if meta.solo {
                heading(ui, "Solo");
            } else {
                heading(ui, &format!("With {partner}"));
            }
            if !compat.is_compatible() {
                pill(ui, "Incompatible version", BAD);
            }
            if let Some(label) = replay.desync_label() {
                pill(ui, &label, BAD);
            }
            if replay.truncated {
                pill(ui, "Incomplete", ACCENT);
            }
            ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                if confirming {
                    if ui.button(RichText::new("Delete it").color(BAD)).clicked() {
                        action = PcReplayAction::Delete;
                    }
                    if ui.button("Keep").clicked() {
                        action = PcReplayAction::Keep;
                    }
                } else if ui
                    .add_enabled(can_delete, egui::Button::new("Delete"))
                    .clicked()
                {
                    action = PcReplayAction::ConfirmDelete;
                }
                if ui.button("Folder").clicked() {
                    action = PcReplayAction::Folder;
                }
                if ui
                    .button("Export…")
                    .on_hover_text("Save a copy of this .podrace-pc replay file.")
                    .clicked()
                {
                    action = PcReplayAction::Export;
                }
                let watch_label = if compat.is_compatible() {
                    "Watch"
                } else {
                    "Watch anyway"
                };
                let playable = can_watch && replay.can_play();
                let watch = ui.add_enabled(playable, egui::Button::new(watch_label));
                let watch = if !replay.can_play() {
                    watch.on_disabled_hover_text(
                        compat
                            .message()
                            .unwrap_or_else(|| "This replay cannot be played.".to_string()),
                    )
                } else if !has_pc_install {
                    watch.on_disabled_hover_text(
                        "Choose your PC game folder on the Play → GGPO tab first.",
                    )
                } else if !compat.is_compatible() {
                    watch.on_hover_text(
                        compat
                            .message()
                            .unwrap_or_else(|| "Recorded by a different Podrace version.".into()),
                    )
                } else {
                    watch
                };
                if watch.clicked() {
                    let title = if meta.solo {
                        "your PC solo run".to_string()
                    } else {
                        format!("the PC run with {partner}")
                    };
                    action = PcReplayAction::Watch(title);
                }
            });
        });
        ui.add(egui::Label::new(RichText::new(about).small().color(WEAK)).wrap());
        if let Some(warning) = compat.message() {
            ui.add(egui::Label::new(RichText::new(warning).small().color(BAD)).wrap());
        }
    });
    action
}

/// Text in the game's menu font, `height` points tall.
fn game_text(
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
fn page_body(ui: &mut egui::Ui, add: impl FnOnce(&mut egui::Ui)) {
    page_body_from(ui, 34, add);
}

/// A page under the Play tabs, which leave the space above it.
fn tab_body(ui: &mut egui::Ui, add: impl FnOnce(&mut egui::Ui)) {
    page_body_from(ui, 12, add);
}

fn page_body_from(ui: &mut egui::Ui, top: i8, add: impl FnOnce(&mut egui::Ui)) {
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
fn page_header(ui: &mut egui::Ui, title: &str, subtitle: &str) {
    game_text(ui, title, 44.0, 0.0, TEXT);
    ui.add_space(-8.0);
    ui.label(RichText::new(subtitle).color(WEAK));
    ui.add_space(8.0);
}

fn card<R>(ui: &mut egui::Ui, add: impl FnOnce(&mut egui::Ui) -> R) -> R {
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
fn heading(ui: &mut egui::Ui, text: &str) {
    ui.label(RichText::new(text).font(display(21.0)).color(TEXT));
}

/// Settings → Updates.
fn updates_card(ui: &mut egui::Ui, s: &mut settings::Settings, install: &update::Install) {
    settings_card(ui, "Updates", "updates", |ui| {
        row(ui, "Check for updates", |ui| {
            toggle(ui, &mut s.check_updates).on_hover_text(
                "When Podrace opens, it looks for a newer release on GitHub, downloads \
                 it, and installs it when you restart or close Podrace.",
            );
        });
        row(ui, "Beta releases", |ui| {
            ui.add_enabled(s.check_updates, |ui: &mut egui::Ui| {
                toggle(ui, &mut s.beta_updates)
            })
            .on_hover_text(
                "Get every change as soon as it's built, before it becomes the stable \
                 release. Both players need the same co-op version to play together. \
                 Turning this off keeps a beta until a newer stable release is out.",
            );
        });
        if let update::Install::Manual(why) = install {
            row(ui, "", |ui| {
                ui.add(
                    egui::Label::new(
                        RichText::new(format!("This copy only links new releases: {why}."))
                            .small()
                            .color(WEAK),
                    )
                    .wrap(),
                );
            });
        }
    });
}

fn settings_card(ui: &mut egui::Ui, title: &str, id: &str, add: impl FnOnce(&mut egui::Ui)) {
    card(ui, |ui| {
        ui.set_width(ui.available_width());
        heading(ui, title);
        ui.add_space(2.0);
        egui::Grid::new(id)
            .num_columns(2)
            .min_col_width(180.0)
            .spacing([16.0, 12.0])
            .show(ui, add);
    });
}

fn network_settings_card(ui: &mut egui::Ui, s: &mut settings::Settings) {
    settings_card(ui, "Network", "network", |ui| {
        row(ui, "Room server", |ui| {
            ui.add(
                egui::TextEdit::singleline(&mut s.server)
                    .hint_text(format!("{DEFAULT_SERVER} (Podrace's own)"))
                    .desired_width(ui.available_width().min(360.0)),
            )
            .on_hover_text("Blank uses Podrace's own free server. Or an address, e.g. podrace.example.org or 203.0.113.5.");
        });
        row(ui, "Hosting port", |ui| {
            ui.add(egui::DragValue::new(&mut s.host_port).range(1024..=65535));
        });
        row(ui, "STUN server", |ui| {
            ui.add(
                egui::TextEdit::singleline(&mut s.stun)
                    .desired_width(ui.available_width().min(360.0)),
            );
        });
        row(ui, "TURN relay", |ui| {
            ui.add(
                egui::TextEdit::singleline(&mut s.turn)
                    .hint_text("host:port (optional)")
                    .desired_width(ui.available_width().min(360.0)),
            );
        });
        row(ui, "TURN user", |ui| {
            ui.add(
                egui::TextEdit::singleline(&mut s.turn_user)
                    .desired_width(ui.available_width().min(360.0)),
            );
        });
        row(ui, "TURN password", |ui| {
            ui.add(
                egui::TextEdit::singleline(&mut s.turn_pass)
                    .password(true)
                    .desired_width(ui.available_width().min(360.0)),
            );
        });
        row_top(ui, "Pause rollback on drop-out", |ui| {
            ui.spacing_mut().item_spacing.y = 6.0;
            toggle(ui, &mut s.pause_rollback_on_dropout);
            ui.add(
                egui::Label::new(
                    RichText::new(
                        "Host-controlled in rooms (applied to both players). After 3 s dropped \
                         out in LEGO Star Wars, pauses rollback while the dropped-out player \
                         watches live. Caveats: adds ~1 round-trip ping of latency when \
                         pressing Start to drop back in, and can hitch briefly on strats where \
                         the game auto-drops a player out for >3 s and back in.",
                    )
                    .small()
                    .color(WEAK),
                )
                .wrap(),
            );
            ui.add_space(4.0);
        });
        row_top(ui, "Dual core", |ui| {
            ui.spacing_mut().item_spacing.y = 6.0;
            toggle(ui, &mut s.dual_core);
            ui.add(
                egui::Label::new(
                    RichText::new(
                        "Experimental. Host-controlled in rooms (applied to both players). \
                         Runs the GPU thread separately during rollback to cut deep-rollback \
                         latency. Windows frame pacing is still being tested.",
                    )
                    .small()
                    .color(WEAK),
                )
                .wrap(),
            );
        });
    });
}

/// Shared room settings shown in the room action card. When `synced`, only the host can change
/// them (guest sees them greyed out with the host's live values) and the host's Gecko codes apply
/// automatically to both players. Returns true if the host clicked "Manage" on Gecko codes.
#[allow(clippy::too_many_arguments)]
fn room_run_options(
    ui: &mut egui::Ui,
    spectator: Option<&mut bool>,
    pause_rollback_on_dropout: &mut bool,
    dual_core: &mut bool,
    room_timer: &mut bool,
    fast_loads: Option<&mut bool>,
    editable: bool,
    synced: bool,
    host_codes: Option<&[String]>,
) -> bool {
    let mut manage_codes = false;
    if !synced {
        ui.label(RichText::new("Match these settings with your partner.").color(WEAK));
    }
    let spectating = spectator.as_deref().copied().unwrap_or(false);
    if let Some(spectator) = spectator {
        ui.horizontal_wrapped(|ui| {
            ui.add_enabled(editable, egui::Checkbox::new(spectator, "Spectator mode"))
                .on_hover_text(
                    "The host plays Player 1 and Player 2 (port 2 from a GameCube adapter) and the \
                     guest watches, a few frames behind, with no rollback.",
                );
            ui.label(RichText::new("The host plays both slots while the guest watches.").color(WEAK));
        });
    }
    ui.horizontal_wrapped(|ui| {
        ui.add_enabled(
            editable && !spectating,
            egui::Checkbox::new(pause_rollback_on_dropout, "Pause rollback on drop-out"),
        );
        let description = if spectating {
            "Spectator mode has no rollback."
        } else {
            "Pauses rollback after a player drops out for 3 seconds."
        };
        ui.label(RichText::new(description).color(WEAK));
    });
    ui.horizontal_wrapped(|ui| {
        ui.add_enabled(
            editable,
            egui::Checkbox::new(dual_core, "Dual core (experimental)"),
        );
        ui.label(RichText::new("Runs graphics emulation on a separate thread.").color(WEAK));
    });
    ui.horizontal_wrapped(|ui| {
        ui.add_enabled(editable, egui::Checkbox::new(room_timer, "Room timer"));
        ui.label(RichText::new("Shows an in-game timer that pauses during loads.").color(WEAK));
    });
    if let Some(fast_loads) = fast_loads {
        ui.horizontal_wrapped(|ui| {
            ui.add_enabled(editable, egui::Checkbox::new(fast_loads, "Fast loads"))
                .on_hover_text("Unlocks load times for NoCuts runs that allow it.");
            ui.label(
                RichText::new("Turns off Emulate Disc Speed and the wait after each file loads")
                    .color(WEAK),
            );
        });
    }
    if let Some(names) = host_codes {
        ui.horizontal_wrapped(|ui| {
            let summary = if names.is_empty() {
                "Gecko codes: None".to_string()
            } else {
                format!("Gecko codes: {}", names.join(", "))
            };
            ui.label(RichText::new(summary).color(if editable { TEXT } else { WEAK }));
            if editable {
                if ui.link("Manage").clicked() {
                    manage_codes = true;
                }
            }
        });
    }
    manage_codes
}

fn row(ui: &mut egui::Ui, label: &str, add: impl FnOnce(&mut egui::Ui)) {
    ui.label(RichText::new(label).color(WEAK));
    ui.horizontal(add);
    ui.end_row();
}

/// A multi-line settings grid row: top-aligned so a wrapped note below a toggle stays inside its
/// row instead of shifting downward from egui::Grid's default vertical centering.
fn row_top(ui: &mut egui::Ui, label: &str, add: impl FnOnce(&mut egui::Ui)) {
    ui.with_layout(Layout::top_down(Align::Min), |ui| {
        ui.add_space(2.0);
        ui.label(RichText::new(label).color(WEAK));
    });
    ui.with_layout(Layout::top_down(Align::Min), add);
    ui.end_row();
}

/// A row in a card's list: a hairline above, the label, then the value, wrapping if it must.
fn list_row(ui: &mut egui::Ui, label: &str, add: impl FnOnce(&mut egui::Ui)) {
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

/// A PC action waiting for a key or button.
#[derive(Clone, Copy)]
pub struct PcBinding {
    player: usize,
    action: usize,
    /// Go on to the next action after this one.
    all: bool,
    /// What was held already, which doesn't count.
    before: crate::pc_input::Held,
}

enum PcControl {
    Device(usize, Option<u8>),
    /// Wait for this action's key or button (and then the rest).
    Wait(usize, usize, bool),
    Stop,
    Bind(usize, usize, u8),
    Reset(usize),
    Look,
}

/// What the PC controls card shows.
struct PcControls<'a> {
    players: &'a [crate::pc_input::Player; 2],
    /// None before anything has looked for controllers (on Linux, that starts Wine).
    seen: Option<&'a crate::pc_pads::Seen>,
    keys: crate::pc_input::Held,
    /// The player and action waiting.
    waiting: Option<(usize, usize)>,
    /// True on Linux when Wine is missing, so looking for controllers would fail.
    linux_blocker: bool,
    /// True on Linux when a GameCube USB adapter is plugged in.
    linux_gc_adapter: bool,
}

impl PcControls<'_> {
    fn pad(&self, n: u8) -> Option<crate::pc_pads::Pad> {
        *self.seen?.pads.get(usize::from(n).checked_sub(1)?)?
    }

    fn held(&self, player: usize) -> crate::pc_input::Held {
        match self.players[player].controller {
            None => self.keys,
            Some(n) => crate::pc_input::Held::pad(self.pad(n).map_or(0, |p| p.held)),
        }
    }
}

fn pc_controls_card(ui: &mut egui::Ui, view: &PcControls) -> Option<PcControl> {
    use crate::pc_pads::Adapter;
    let small = |ui: &mut egui::Ui, text: &str, color| {
        ui.add(egui::Label::new(RichText::new(text).size(13.0).color(color)).wrap());
    };
    let mut action = None;
    card(ui, |ui| {
        ui.set_width(ui.available_width());
        heading(ui, "PC controls");
        small(
            ui,
            "Click an action, then press the key or button for it. Right-click picks from a list. \
             In a room, the host plays with Player 1's controls and the guest with Player 2's.",
            WEAK,
        );
        match view.seen {
            None => {
                if view.linux_blocker {
                    small(ui, "Install Wine above before looking for controllers.", WEAK);
                } else if pc::WINE {
                    small(
                        ui,
                        "Looking for controllers starts Wine and sets up Podrace's prefix on the first run.",
                        WEAK,
                    );
                }
                if ui
                    .add_enabled(!view.linux_blocker, egui::Button::new("Look for controllers"))
                    .clicked()
                {
                    action = Some(PcControl::Look);
                }
            }
            Some(seen) => {
                if let Some(why) = &seen.error {
                    small(ui, &format!("Couldn't look for controllers: {why}"), BAD);
                    if ui.button("Try again").clicked() {
                        action = Some(PcControl::Look);
                    }
                } else if !seen.ready {
                    small(ui, "Looking for controllers…", WEAK);
                } else if seen.pads.iter().all(Option::is_none) {
                    small(ui, "No controller found. Plug one in and it shows up here.", WEAK);
                } else {
                    small(ui, "Press a button on a controller and it lights up here.", WEAK);
                }
                match seen.adapter {
                    Adapter::NoDriver => small(
                        ui,
                        "Found a GameCube adapter without its WinUSB driver. The Controls page can \
                         set that up.",
                        BAD,
                    ),
                    Adapter::Busy => small(
                        ui,
                        "Found a GameCube adapter that another program is using. Close Dolphin or \
                         pause gc2sdl to play with it here.",
                        BAD,
                    ),
                    Adapter::None | Adapter::Ready => {}
                }
                if pc::WINE
                    && view.linux_gc_adapter
                    && seen.ready
                    && seen.pads.iter().all(Option::is_none)
                {
                    small(
                        ui,
                        "GameCube adapter detected. On Linux, start gc2sdl so the PC game can \
                         read it as an Xbox controller.",
                        WEAK,
                    );
                }
                if !seen.others.is_empty() {
                    small(
                        ui,
                        &format!(
                            "Found {}, which Podrace can't read here. Steam Input or a tool like it \
                             can present it as an Xbox controller.",
                            seen.others.join(", ")
                        ),
                        BAD,
                    );
                }
            }
        }
        for port in 0..view.players.len() {
            ui.push_id(port, |ui| {
                if let Some(chosen) = pc_player_controls(ui, view, port) {
                    action = Some(chosen);
                }
            });
        }
        let [one, two] = view.players;
        if one.controller.is_some() && one.controller == two.controller {
            small(
                ui,
                "Both players use the same controller. That's fine in a room, but not on one computer.",
                BAD,
            );
        }
    });
    action
}

fn pc_player_controls(ui: &mut egui::Ui, view: &PcControls, port: usize) -> Option<PcControl> {
    use crate::pc_input::{choices, device as kind_of, name, Kind, ACTIONS, DEVICES};
    let player = &view.players[port];
    let kind = player.kind();
    let held = view.held(port);
    let mut action = None;
    list_row(ui, &format!("Player {}", port + 1), |ui| {
        let mut device = |value: Option<u8>, text: String, lit: bool, color| {
            let chosen = player.controller == value;
            let text = RichText::new(text).color(if chosen { INK } else { color });
            let mut button = egui::Button::new(text);
            if chosen {
                button = button.fill(ACCENT);
            }
            if lit {
                button = button.stroke(Stroke::new(2.0, GOOD));
            }
            if ui.add(button).clicked() && !chosen {
                action = Some(PcControl::Device(port, value));
            }
        };
        device(None, "Keyboard".into(), false, TEXT);
        for n in 1..=DEVICES {
            let (kind, number) = kind_of(Some(n));
            let label = |pad: Option<crate::pc_pads::Pad>| match kind {
                Kind::GameCube => format!("GameCube port {number}"),
                Kind::PlayStation => format!("PlayStation controller {number}"),
                _ => format!("{} {number}", pad.map_or("Controller", |p| p.maker())),
            };
            if let Some(pad) = view.pad(n) {
                device(Some(n), label(Some(pad)), pad.held != 0, TEXT);
            } else if player.controller == Some(n) {
                let gone = view.seen.is_some_and(|s| s.ready);
                let state = if gone { " (not connected)" } else { "" };
                device(Some(n), label(None) + state, false, WEAK);
            }
        }
    });
    ui.add_space(4.0);
    let columns = ((ui.available_width() / 272.0) as usize).clamp(1, 3);
    let rows = ACTIONS.len().div_ceil(columns);
    egui::Grid::new("actions").spacing([18.0, 6.0]).show(ui, |ui| {
        for row in 0..rows {
            for i in (row..ACTIONS.len()).step_by(rows) {
                ui.horizontal(|ui| {
                    let (rect, _) = ui.allocate_exact_size(Vec2::new(104.0, 28.0), Sense::hover());
                    ui.painter().text(
                        rect.left_center(),
                        Align2::LEFT_CENTER,
                        ACTIONS[i],
                        FontId::proportional(14.0),
                        WEAK,
                    );
                    let code = player.codes()[i];
                    let waiting = view.waiting == Some((port, i));
                    let text = match (waiting, kind != Kind::Keyboard) {
                        (true, true) => RichText::new("Press a button…").color(INK),
                        (true, false) => RichText::new("Press a key…").color(INK),
                        _ => RichText::new(name(kind, code)).color(TEXT),
                    };
                    let mut button =
                        egui::Button::new(text.size(14.0)).min_size(Vec2::new(136.0, 28.0));
                    if waiting {
                        button = button.fill(ACCENT);
                    } else if held.has(code) {
                        button = button.stroke(Stroke::new(2.0, GOOD));
                    }
                    let response = ui.add(button);
                    if response.clicked() {
                        action = Some(if waiting {
                            PcControl::Stop
                        } else {
                            PcControl::Wait(port, i, false)
                        });
                        // Leave Enter and Space to the binding, not this button.
                        response.surrender_focus();
                    }
                    response.context_menu(|ui| {
                        egui::ScrollArea::vertical().max_height(320.0).show(ui, |ui| {
                            for (code, name) in choices(kind) {
                                if ui.button(name).clicked() {
                                    action = Some(PcControl::Bind(port, i, code));
                                    ui.close();
                                }
                            }
                        });
                    });
                });
            }
            ui.end_row();
        }
    });
    ui.add_space(4.0);
    ui.horizontal(|ui| {
        let waiting = view.waiting.is_some_and(|(p, _)| p == port);
        let response = ui.button(if waiting { "Stop" } else { "Set all in order" });
        if response.clicked() {
            action = Some(if waiting {
                PcControl::Stop
            } else {
                PcControl::Wait(port, 0, true)
            });
            response.surrender_focus();
        }
        if ui.button("Reset").clicked() {
            action = Some(PcControl::Reset(port));
        }
    });
    action
}

fn combo<T: PartialEq + Clone>(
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

fn field(ui: &mut egui::Ui, text: &str) {
    ui.add_space(2.0);
    ui.label(RichText::new(text).small().color(WEAK));
    ui.add_space(-6.0);
}

fn big_button(text: &str, primary: bool) -> egui::Button<'static> {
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
fn pill(ui: &mut egui::Ui, text: &str, color: Color32) {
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

enum PortAction {
    /// Show this port.
    Port(u8),
    /// Wait for a key for this input (or stop waiting, if it already was).
    Bind(&'static str),
    Clear(&'static str),
    /// Bind this gamepad control (SDL's name) to the input, or with None, clear its controls.
    Button(&'static str, Option<&'static str>),
    /// Move the port's gamepad buttons to this gamepad (0 is the first).
    Gamepad(u8),
    Reset,
}

/// Whether the launcher saw a GameCube adapter plugged in.
#[derive(Clone, Copy, PartialEq, Eq)]
enum AdapterSeen {
    Found,
    Missing,
    /// Not read yet, or not something this platform reads (macOS).
    Unknown,
}

impl AdapterSeen {
    fn of(status: Option<&adapter::Status>) -> Self {
        match status {
            Some(adapter::Status::Linux(linux)) if !linux.adapters.is_empty() => Self::Found,
            Some(adapter::Status::Windows(windows)) if !windows.adapters.is_empty() => Self::Found,
            Some(adapter::Status::Linux(_) | adapter::Status::Windows(_)) => Self::Missing,
            Some(adapter::Status::Unsupported) | None => Self::Unknown,
        }
    }
}

/// The Controllers card for one port.
struct PortView<'a> {
    port: u8,
    bindings: &'a controls::PortBindings,
    /// The other port's gamepad, when it has gamepad buttons.
    other_gamepad: Option<u8>,
    /// Keys the other port has too, so one press moves both players.
    shared_keys: Vec<String>,
    adapter: AdapterSeen,
    /// The input listening for a key.
    waiting: Option<&'static str>,
}

/// The Controllers card: ports 1 and 2, each played by a GameCube controller on the adapter when
/// one is in that port, else by the keys and gamepad buttons set here.
fn controllers_card(ui: &mut egui::Ui, view: PortView) -> Option<PortAction> {
    let PortView { port, bindings, other_gamepad, shared_keys, adapter, waiting } = view;
    let mut action = None;
    card(ui, |ui| {
        ui.set_width(ui.available_width());
        ui.horizontal(|ui| {
            heading(ui, "Controllers");
            ui.add_space(12.0);
            for p in [1u8, 2] {
                if ui.selectable_label(port == p, format!("Port {p}")).clicked() && port != p {
                    action = Some(PortAction::Port(p));
                }
            }
        });
        let who = if port == 1 { "You play port 1" } else { "Port 2 is a second player at this computer, in solo games" };
        let adapter_text = match adapter {
            AdapterSeen::Found => format!(
                "GameCube adapter found: a controller in its port {port} plays port {port}, with nothing to set up. \
                 With nothing in that port, port {port} plays on the keys and gamepad below."
            ),
            AdapterSeen::Missing => format!(
                "No GameCube adapter found, so port {port} plays on the keys and gamepad below. \
                 Plug one in and a controller in its port {port} plays instead."
            ),
            AdapterSeen::Unknown => format!(
                "A GameCube controller in an adapter's port {port} plays port {port}. \
                 Without one, port {port} plays on the keys and gamepad below."
            ),
        };
        ui.label(RichText::new(format!("{who}. {adapter_text}")).color(WEAK));
        ui.add_space(6.0);
        let gamepad = bindings.gamepad;
        let plugged = match &bindings.device {
            controls::PortDevice::Keyboard if port == 1 => {
                format!("Always plugged in: the keyboard and gamepad {} both play it.", gamepad + 1)
            }
            controls::PortDevice::Keyboard => {
                "Always plugged in, because it has keys. Clear them to plug it in only while its gamepad is connected.".into()
            }
            controls::PortDevice::Gamepad(n) => format!("Plugged in while gamepad {} is connected.", n + 1),
            controls::PortDevice::Other(device) => {
                format!("Plays on {device}, from Dolphin's own setup. Keys and gamepad buttons set here work too.")
            }
            controls::PortDevice::Unplugged => "Unplugged. Set a key or a gamepad button to plug it in.".into(),
        };
        ui.horizontal_wrapped(|ui| {
            ui.label(RichText::new(plugged).color(TEXT));
        });
        ui.add_space(6.0);
        let mut body = |ui: &mut egui::Ui| {
            ui.horizontal(|ui| {
                ui.label(RichText::new("Gamepad").color(WEAK));
                egui::ComboBox::from_id_salt(("port gamepad", port))
                    .selected_text(format!("Gamepad {}", gamepad + 1))
                    .width(110.0)
                    .show_ui(ui, |ui| {
                        for n in 0..4u8 {
                            if ui.selectable_label(n == gamepad, format!("Gamepad {}", n + 1)).clicked() && n != gamepad {
                                action = Some(PortAction::Gamepad(n));
                            }
                        }
                    });
                ui.label(RichText::new("Gamepads count in the order they were connected.").small().color(FAINT));
            });
            if other_gamepad == Some(gamepad) {
                ui.label(
                    RichText::new(format!(
                        "Port {} uses gamepad {} too: pick another so each player has their own.",
                        3 - port,
                        gamepad + 1
                    ))
                    .color(BAD),
                );
            }
            if !shared_keys.is_empty() {
                ui.label(
                    RichText::new(format!(
                        "Port {} uses {} too: one press moves both players. Give each port its own keys.",
                        3 - port,
                        shared_keys.join(", ")
                    ))
                    .color(BAD),
                );
            }
            ui.add_space(4.0);
            ui.label(
                RichText::new(
                    "Click a key, then press its new key: Esc cancels, right-click clears. Click a gamepad \
                     button to pick it. The game window needs focus for the keyboard to reach it.",
                )
                .color(WEAK),
            );
            ui.add_space(8.0);
            // Four groups to a row when they fit, else two, so a row never holds one alone.
            const GROUP: f32 = 268.0;
            const GAP: f32 = 28.0;
            let room = ui.available_width();
            let per_row = if room >= 4.0 * GROUP + 3.0 * GAP {
                4
            } else if room >= 2.0 * GROUP + GAP {
                2
            } else {
                1
            };
            for row in ["Buttons", "Control stick", "C-stick", "D-pad"].chunks(per_row) {
                ui.horizontal_top(|ui| {
                    ui.spacing_mut().item_spacing = Vec2::new(GAP, 14.0);
                    for &group in row {
                        ui.vertical(|ui| {
                            ui.set_width(GROUP);
                            ui.spacing_mut().item_spacing.y = 6.0;
                            ui.horizontal(|ui| {
                                ui.spacing_mut().item_spacing.x = 6.0;
                                let name = if group == "Control stick" { "Stick" } else { group };
                                for (text, width) in [(name, 44.0), ("Key", 106.0), ("Gamepad", 106.0)] {
                                    let (rect, _) = ui.allocate_exact_size(Vec2::new(width, 14.0), Sense::hover());
                                    ui.painter().text(
                                        rect.left_center(),
                                        Align2::LEFT_CENTER,
                                        text,
                                        FontId::proportional(12.0),
                                        FAINT,
                                    );
                                }
                            });
                            for input in controls::PAD_INPUTS.iter().filter(|p| p.group == group) {
                                ui.horizontal(|ui| {
                                    ui.spacing_mut().item_spacing.x = 6.0;
                                    let (rect, _) = ui.allocate_exact_size(Vec2::new(44.0, 22.0), Sense::hover());
                                    ui.painter().text(
                                        rect.left_center(),
                                        Align2::LEFT_CENTER,
                                        input.label,
                                        FontId::proportional(14.0),
                                        WEAK,
                                    );
                                    let listening = waiting == Some(input.key);
                                    let keys = bindings.keys.get(input.key).map(|k| k.join(" / ")).unwrap_or_default();
                                    let text = if listening {
                                        RichText::new("Press key…").color(INK)
                                    } else if keys.is_empty() {
                                        RichText::new("None").color(FAINT)
                                    } else {
                                        RichText::new(keys).color(TEXT)
                                    };
                                    let mut button = egui::Button::new(text).min_size(Vec2::new(106.0, 22.0));
                                    if listening {
                                        button = button.fill(ACCENT);
                                    }
                                    let response = ui.add(button);
                                    if response.clicked() {
                                        action = Some(PortAction::Bind(input.key));
                                        // Leave Enter and Space to the binding, not this button.
                                        response.surrender_focus();
                                    }
                                    if response.secondary_clicked() {
                                        action = Some(PortAction::Clear(input.key));
                                    }
                                    let buttons: Vec<String> = bindings
                                        .buttons
                                        .get(input.key)
                                        .map(|b| b.iter().map(|c| controls::gamepad_label(c)).collect())
                                        .unwrap_or_default();
                                    let text = if buttons.is_empty() {
                                        RichText::new("None").color(FAINT)
                                    } else {
                                        RichText::new(buttons.join(" / ")).color(TEXT)
                                    };
                                    let (response, _) = egui::containers::menu::MenuButton::from_button(
                                        egui::Button::new(text).min_size(Vec2::new(106.0, 22.0)),
                                    )
                                    .ui(ui, |ui| {
                                        egui::ScrollArea::vertical().max_height(320.0).show(ui, |ui| {
                                            if ui.button("None").clicked() {
                                                action = Some(PortAction::Button(input.key, None));
                                            }
                                            for (control, _, long) in controls::GAMEPAD_CONTROLS {
                                                if ui.button(*long).clicked() {
                                                    action = Some(PortAction::Button(input.key, Some(control)));
                                                }
                                            }
                                        });
                                    });
                                    if response.secondary_clicked() {
                                        action = Some(PortAction::Button(input.key, None));
                                    }
                                });
                            }
                        });
                    }
                });
            }
            ui.add_space(8.0);
            if ui.button(format!("Reset port {port}")).clicked() {
                action = Some(PortAction::Reset);
            }
        };
        if adapter == AdapterSeen::Found {
            egui::CollapsingHeader::new(format!("Keys and gamepad for port {port}"))
                .id_salt(("port setup", port))
                .default_open(waiting.is_some())
                .show(ui, body);
        } else {
            body(ui);
        }
    });
    action
}

enum KeyPress {
    Key(&'static str),
    Unsupported,
    Cancel,
}

/// The key pressed this frame while a binding waits, taking it from the rest of the window. Shift,
/// Ctrl and Alt bind on their own (egui reports them only as modifiers). Windows and macOS name
/// keys by position, Linux by the layout's symbol.
fn take_key_press(ui: &mut egui::Ui) -> Option<KeyPress> {
    ui.input_mut(|i| {
        let mut press = None;
        for event in &i.events {
            if let egui::Event::Key { key, physical_key, pressed: true, repeat: false, .. } = event {
                let key = if cfg!(target_os = "linux") { *key } else { physical_key.unwrap_or(*key) };
                press = Some(if key == egui::Key::Escape {
                    KeyPress::Cancel
                } else {
                    controls::key_name(key).map_or(KeyPress::Unsupported, KeyPress::Key)
                });
            }
        }
        if press.is_none() {
            press = if i.modifiers.shift {
                Some(KeyPress::Key("Shift"))
            } else if i.modifiers.ctrl {
                Some(KeyPress::Key("Ctrl"))
            } else if i.modifiers.alt {
                Some(KeyPress::Key("Alt"))
            } else {
                None
            };
        }
        i.events.retain(|e| !matches!(e, egui::Event::Key { .. } | egui::Event::Text(_)));
        press
    })
}

/// A key, drawn as a keycap.
fn keycap(ui: &mut egui::Ui, key: &str) {
    egui::Frame::new()
        .fill(RAISED)
        .stroke(Stroke::new(1.0, EDGE_HOVER))
        .corner_radius(5)
        .inner_margin(Margin::symmetric(8, 2))
        .show(ui, |ui| {
            ui.label(RichText::new(key).size(14.0).color(TEXT));
        });
}

/// A message across the page; true when dismissed.
fn banner(ui: &mut egui::Ui, text: &str, color: Color32) -> bool {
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

fn banner_fixed(ui: &mut egui::Ui, text: &str, color: Color32) {
    banner_frame(color).show(ui, |ui| {
        ui.set_width(ui.available_width());
        ui.label(RichText::new(text).color(if color == WEAK { WEAK } else { TEXT }));
    });
}

/// Blocker and non-blocking warning banners for Linux PC setup checks. Returns true if the player
/// clicked "Check again".
fn linux_setup_banners(ui: &mut egui::Ui, report: &pc_linux::SetupReport) -> bool {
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
fn banner_frame(color: Color32) -> egui::Frame {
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
fn toggle(ui: &mut egui::Ui, on: &mut bool) -> egui::Response {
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
fn nav_item(ui: &mut egui::Ui, label: &str, selected: bool, badge: Option<&str>) -> egui::Response {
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
fn tab_item(ui: &mut egui::Ui, label: &str, selected: bool, badge: Option<&str>) -> egui::Response {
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

fn dot(ui: &mut egui::Ui, color: Color32) {
    let (rect, _) = ui.allocate_exact_size(Vec2::splat(12.0), Sense::hover());
    ui.painter()
        .circle_filled(rect.center(), 6.0, color.gamma_multiply(0.18));
    ui.painter().circle_filled(rect.center(), 3.5, color);
}

fn status_line(ui: &mut egui::Ui, ok: bool, text: &str) {
    ui.horizontal(|ui| {
        ui.add_space(8.0);
        ui.spacing_mut().item_spacing.x = 6.0;
        dot(ui, if ok { GOOD } else { ACCENT });
        ui.label(RichText::new(text).small().color(WEAK));
    });
}

/// A seat's number in the game's font on a disc of its player color, as the game marks P1 and P2;
/// dimmed for an empty seat.
/// The controller ports a room card's player plays.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
enum Ports {
    /// One port, from 0.
    One(u8),
    /// Spectator mode's host: ports 1 and 2.
    Both,
    /// Spectator mode's guest: none.
    Watching,
}

fn seat_badge(ui: &mut egui::Ui, ports: Ports, taken: bool) {
    let (rect, _) = ui.allocate_exact_size(Vec2::splat(58.0), Sense::hover());
    let p = ui.painter();
    let center = rect.center();
    let fill = |color: Color32| if taken { color.gamma_multiply(0.16) } else { Color32::TRANSPARENT };
    let ring = |color: Color32| if taken { color } else { EDGE_HOVER };
    let digit = |color: Color32| if taken { color } else { FAINT };
    match ports {
        Ports::One(port) => {
            let color = SEAT[usize::from(port.min(1))];
            p.circle_filled(center, 28.0, fill(color));
            p.circle_stroke(center, 27.0, Stroke::new(2.0, ring(color)));
            let galley = art::menu_layout(p, &(port + 1).to_string(), 40.0, 0.0);
            art::paint_menu(p, center - galley.size() / 2.0, galley, digit(color));
        }
        Ports::Both => {
            // Each half of the ring in its port's colour, a digit in each.
            let (left, right) = (SEAT[0], SEAT[1]);
            p.circle_filled(center, 28.0, fill(left));
            let half = |from: f32, color: Color32| {
                let points: Vec<Pos2> = (0..=24)
                    .map(|i| {
                        let a = from + std::f32::consts::PI * i as f32 / 24.0;
                        center + Vec2::new(a.cos(), a.sin()) * 27.0
                    })
                    .collect();
                p.add(egui::Shape::line(points, Stroke::new(2.0, ring(color))));
            };
            half(std::f32::consts::FRAC_PI_2, left);
            half(-std::f32::consts::FRAC_PI_2, right);
            for (text, color, dx) in [("1", left, -10.0), ("2", right, 10.0)] {
                let galley = art::menu_layout(p, text, 30.0, 0.0);
                let at = center + Vec2::new(dx, 0.0) - galley.size() / 2.0;
                art::paint_menu(p, at, galley, digit(color));
            }
        }
        Ports::Watching => {
            p.circle_stroke(center, 27.0, Stroke::new(2.0, if taken { WEAK } else { EDGE_HOVER }));
            // An eye: two arcs and a pupil.
            let color = if taken { WEAK } else { FAINT };
            let arc = |sign: f32| {
                let points: Vec<Pos2> = (0..=20)
                    .map(|i| {
                        let t = i as f32 / 20.0;
                        let x = -14.0 + 28.0 * t;
                        let y = sign * 9.0 * (std::f32::consts::PI * t).sin();
                        center + Vec2::new(x, y)
                    })
                    .collect();
                p.add(egui::Shape::line(points, Stroke::new(2.0, color)));
            };
            arc(1.0);
            arc(-1.0);
            p.circle_filled(center, 4.0, color);
        }
    }
}

#[allow(clippy::too_many_arguments)]
fn player_card(
    ui: &mut egui::Ui,
    ports: Ports,
    seat: u8,
    name: &str,
    you: bool,
    status: (&str, bool),
    codes: Option<&str>,
    show_codes: bool,
) {
    card(ui, |ui| {
        ui.set_width(ui.available_width());
        ui.horizontal(|ui| {
            seat_badge(ui, ports, true);
            ui.add_space(4.0);
            ui.vertical(|ui| {
                ui.spacing_mut().item_spacing.y = 0.0;
                ui.label(
                    RichText::new(format!(
                        "{}{}{}",
                        if seat == 0 { "Host" } else { "Guest" },
                        if you { " · You" } else { "" },
                        match ports {
                            Ports::Both => " · Player 1 and 2",
                            Ports::Watching => " · Watching",
                            Ports::One(_) => "",
                        }
                    ))
                    .small()
                    .color(WEAK),
                );
                ui.add(
                    egui::Label::new(RichText::new(name).font(display(28.0)).color(TEXT))
                        .truncate(),
                );
                ui.horizontal(|ui| {
                    ui.spacing_mut().item_spacing.x = 6.0;
                    let (text, ok) = status;
                    dot(ui, if ok { GOOD } else { FAINT });
                    ui.label(RichText::new(text).color(if ok { GOOD } else { WEAK }));
                    if show_codes {
                        let codes = match codes.and_then(|c| c.split(':').next()) {
                            None => "no codes".to_string(),
                            Some("1") => "1 code".to_string(),
                            Some(n) => format!("{n} codes"),
                        };
                        ui.label(RichText::new(format!("·  {codes}")).color(WEAK));
                    }
                });
            });
        });
    });
}

fn empty_seat_card(ui: &mut egui::Ui, ports: Ports, seat: u8) {
    egui::Frame::new()
        .stroke(Stroke::new(1.0, EDGE))
        .corner_radius(10)
        .inner_margin(Margin::same(20))
        .show(ui, |ui| {
            ui.set_width(ui.available_width());
            ui.horizontal(|ui| {
                seat_badge(ui, ports, false);
                ui.add_space(4.0);
                ui.vertical(|ui| {
                    ui.spacing_mut().item_spacing.y = 0.0;
                    ui.label(
                        RichText::new(if seat == 0 { "Host" } else { "Guest" })
                            .small()
                            .color(FAINT),
                    );
                    ui.label(RichText::new("Open seat").font(display(28.0)).color(WEAK));
                    ui.horizontal(|ui| {
                        ui.spacing_mut().item_spacing.x = 8.0;
                        ui.add(egui::Spinner::new().size(14.0).color(WEAK));
                        ui.add(
                            egui::Label::new(
                                RichText::new("Waiting for your partner…").color(WEAK),
                            )
                            .wrap(),
                        );
                    });
                });
            });
        });
}

#[cfg(test)]
mod tests {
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

    fn rasterize_egui(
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
}
