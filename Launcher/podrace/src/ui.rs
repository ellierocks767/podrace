//! The launcher's look, built on the game's own art (crate::art): its key art behind the pages,
//! its menu font, and the HUD's portraits, player rings and studs.

use eframe::egui::{
    self, Align, Align2, Color32, CornerRadius, FontFamily, FontId, Layout, Margin, Painter, Pos2,
    Rect, RichText, Sense, Stroke, TextureHandle, Vec2,
};
use podrace_proto::{normalize_code, ClientMsg};

use crate::art::{self, Art, CHARACTERS};
use crate::codes::{self, Code};
use crate::settings::{self, DEFAULT_SERVER};
use crate::{controls, describe_path, disc, game, open_path, App, Page, VERSION};

/// The gold of the game's logo and its gold studs.
pub const ACCENT: Color32 = Color32::from_rgb(0xff, 0xc2, 0x2e);
pub const GOOD: Color32 = Color32::from_rgb(0x4f, 0xd1, 0x6a);
pub const BAD: Color32 = Color32::from_rgb(0xff, 0x5c, 0x5c);
const BG: Color32 = Color32::from_rgb(0x06, 0x08, 0x0d);
const SIDEBAR: Color32 = Color32::from_rgb(0x09, 0x0b, 0x11);
/// Panels: near-black, letting a little of the art through.
const CARD: Color32 = Color32::from_rgba_premultiplied(10, 12, 18, 226);
const EDGE: Color32 = Color32::from_rgba_premultiplied(26, 28, 34, 34);
const TEXT: Color32 = Color32::from_rgb(0xef, 0xf1, 0xf5);
const WEAK: Color32 = Color32::from_rgb(0x8d, 0x95, 0xa7);
/// Text on a gold fill.
const INK: Color32 = Color32::from_rgb(0x1c, 0x13, 0x00);
/// The HUD's player colors, from its P1 and P2 rings.
const SEAT: [Color32; 2] = [
    Color32::from_rgb(0x3a, 0x84, 0xff),
    Color32::from_rgb(0x3c, 0xd6, 0x4a),
];
/// A lobby seat: seat number, name, ready, codes, character.
type Seat = (u8, String, bool, Option<String>, String);

const BUTTON: Color32 = Color32::from_rgb(0x1b, 0x20, 0x2b);

/// The heading font, Barlow Condensed Bold.
fn display(size: f32) -> FontId {
    FontId::new(size, FontFamily::Name(art::DISPLAY.into()))
}

/// A heading in the condensed display face.
fn title(text: &str, size: f32) -> RichText {
    RichText::new(text).font(display(size)).color(TEXT)
}

pub fn style(ctx: &egui::Context) {
    art::fonts(ctx);
    ctx.set_theme(egui::ThemePreference::Dark);
    let mut v = egui::Visuals::dark();
    v.panel_fill = BG;
    v.window_fill = CARD;
    v.window_stroke = Stroke::new(1.0, EDGE);
    v.extreme_bg_color = Color32::from_rgb(0x04, 0x05, 0x08);
    v.faint_bg_color = Color32::from_rgb(0x10, 0x13, 0x1b);
    v.hyperlink_color = ACCENT;
    v.selection.bg_fill = ACCENT.gamma_multiply(0.45);
    v.selection.stroke = Stroke::new(1.0, ACCENT);
    v.window_corner_radius = CornerRadius::same(6);
    v.menu_corner_radius = CornerRadius::same(6);
    let w = &mut v.widgets;
    for state in [
        &mut w.noninteractive,
        &mut w.inactive,
        &mut w.hovered,
        &mut w.active,
        &mut w.open,
    ] {
        state.corner_radius = CornerRadius::same(4);
    }
    w.noninteractive.bg_stroke = Stroke::new(1.0, EDGE);
    w.noninteractive.fg_stroke = Stroke::new(1.0, TEXT);
    w.inactive.bg_fill = BUTTON;
    w.inactive.weak_bg_fill = BUTTON;
    w.inactive.fg_stroke = Stroke::new(1.0, TEXT);
    w.inactive.bg_stroke = Stroke::new(1.0, EDGE);
    w.hovered.bg_fill = Color32::from_rgb(0x26, 0x2d, 0x3c);
    w.hovered.weak_bg_fill = Color32::from_rgb(0x26, 0x2d, 0x3c);
    w.hovered.bg_stroke = Stroke::new(1.0, ACCENT.gamma_multiply(0.7));
    w.active.bg_fill = Color32::from_rgb(0x30, 0x38, 0x4a);
    w.active.weak_bg_fill = Color32::from_rgb(0x30, 0x38, 0x4a);
    w.open.weak_bg_fill = BUTTON;
    ctx.set_visuals(v);
    ctx.all_styles_mut(|style| {
        style.spacing.item_spacing = egui::vec2(10.0, 10.0);
        style.spacing.button_padding = egui::vec2(14.0, 7.0);
        style.spacing.interact_size.y = 30.0;
        for (text_style, size) in [
            (egui::TextStyle::Body, 15.0),
            (egui::TextStyle::Button, 15.0),
            (egui::TextStyle::Heading, 26.0),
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
    fn logic(&mut self, _ctx: &egui::Context, _frame: &mut eframe::Frame) {
        while let Ok(event) = self.events_rx.try_recv() {
            self.handle(event);
        }
    }

    fn ui(&mut self, ui: &mut egui::Ui, _frame: &mut eframe::Frame) {
        egui::Panel::left("nav")
            .exact_size(216.0)
            .resizable(false)
            .show_separator_line(false)
            .frame(egui::Frame::new().fill(SIDEBAR).inner_margin(Margin {
                left: 14,
                right: 14,
                top: 22,
                bottom: 16,
            }))
            .show(ui, |ui| self.sidebar(ui));
        egui::CentralPanel::default()
            .frame(egui::Frame::new().fill(BG))
            .show(ui, |ui| match self.page {
                Page::Play => self.play_page(ui),
                Page::Codes => self.codes_page(ui),
                Page::Settings => self.settings_page(ui),
                Page::Controls => self.controls_page(ui),
            });
        if self.settings != self.saved {
            self.settings.save(&self.dirs);
            self.saved = self.settings.clone();
        }
    }

    fn on_exit(&mut self, _gl: Option<&eframe::glow::Context>) {
        self.settings.save(&self.dirs);
        self.codes.save(&self.dirs);
        if let Some(run) = &self.run {
            run.game.stop("the other player closed Podrace");
        }
    }
}

// --- Pages ---------------------------------------------------------------------------------------

impl App {
    fn sidebar(&mut self, ui: &mut egui::Ui) {
        let size = self.art.title.resolution_vec2();
        let w = ui.available_width().min(size.x);
        ui.add_space(14.0);
        ui.vertical_centered(|ui| {
            ui.add(
                egui::Image::new(&self.art.title)
                    .fit_to_exact_size(Vec2::new(w, w * size.y / size.x)),
            );
        });
        ui.add_space(30.0);
        let active = self.codes.active().len();
        let pages = [
            (Page::Play, "Play", None),
            (
                Page::Codes,
                "Gecko codes",
                (active > 0).then(|| active.to_string()),
            ),
            (Page::Settings, "Settings", None),
            (Page::Controls, "Controls", None),
        ];
        for (page, label, badge) in pages {
            if nav_item(ui, &self.art, label, self.page == page, badge.as_deref()).clicked() {
                self.page = page;
            }
            ui.add_space(-6.0);
        }

        ui.with_layout(Layout::bottom_up(Align::Min), |ui| {
            ui.label(
                RichText::new(format!("Podrace v{VERSION}"))
                    .small()
                    .color(WEAK),
            );
            ui.add_space(2.0);
            let (disc_ok, disc_text) = match &self.disc_id {
                Some(id) if id.game == disc::LSW1 => {
                    (true, format!("Disc ready, rev {}", id.revision))
                }
                Some(_) => (false, "Wrong disc".to_string()),
                None => (false, "No disc chosen".to_string()),
            };
            status_dot(ui, disc_ok, &disc_text);
            let (room_ok, room_text) = match &self.lobby {
                Some(l) if l.offline => (false, "Room server lost".to_string()),
                Some(l) => match &l.code {
                    Some(code) => (true, format!("In room {code}")),
                    None => (false, "Connecting…".to_string()),
                },
                None => (true, "Not in a room".to_string()),
            };
            status_dot(ui, room_ok, &room_text);
        });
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
    }

    fn play_page(&mut self, ui: &mut egui::Ui) {
        if self.lobby.is_some() {
            self.lobby_view(ui);
        } else {
            self.home_view(ui);
        }
    }

    fn home_view(&mut self, ui: &mut egui::Ui) {
        // The key art across the top; the cards ride up over its fade.
        let height = (ui.available_height() * 0.5).clamp(230.0, 420.0);
        let (rect, _) =
            ui.allocate_exact_size(Vec2::new(ui.available_width(), height), Sense::hover());
        keyart(&ui.painter_at(rect), &self.art, rect, 0.0);
        ui.add_space(-96.0);

        egui::ScrollArea::vertical()
            .auto_shrink([false, false])
            .show(ui, |ui| {
                page_body(ui, |ui| {
                    self.banners(ui);
                    ui.columns(2, |cols| {
                        self.host_card(&mut cols[0]);
                        self.join_card(&mut cols[1]);
                    });
                    ui.add_space(6.0);
                    self.setup_card(ui);
                });
            });
    }

    fn host_card(&mut self, ui: &mut egui::Ui) {
        card(ui, |ui| {
            ui.set_min_height(176.0);
            ui.label(title("Host a room", 30.0));
            ui.add_space(-6.0);
            ui.label(RichText::new("Open a room and send your partner its code.").color(WEAK));
            ui.add_space(4.0);
            if ui
                .add_sized(
                    [ui.available_width(), 44.0],
                    big_button("Open a room", true),
                )
                .clicked()
            {
                self.connect(None);
            }
            ui.horizontal(|ui| {
                toggle(ui, &mut self.host_here);
                ui.add(
                    egui::Label::new(format!(
                        "Host the room on this computer (port {})",
                        self.settings.host_port
                    ))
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

    fn join_card(&mut self, ui: &mut egui::Ui) {
        card(ui, |ui| {
            ui.set_min_height(176.0);
            ui.label(title("Join a room", 30.0));
            ui.add_space(-6.0);
            ui.label(RichText::new("Enter the code your partner sent you.").color(WEAK));
            ui.add_space(4.0);
            let mut join = false;
            ui.horizontal(|ui| {
                let width = (ui.available_width() - 110.0).max(80.0);
                let edit = ui.add(
                    egui::TextEdit::singleline(&mut self.join_code)
                        .hint_text("ABCD")
                        .char_limit(9)
                        .font(FontId::monospace(22.0))
                        .align(Align2::CENTER_CENTER)
                        .margin(Margin::symmetric(12, 7))
                        .desired_width(width),
                );
                if edit.changed() {
                    self.join_code = self.join_code.to_uppercase();
                }
                let enter = edit.lost_focus() && ui.input(|i| i.key_pressed(egui::Key::Enter));
                let button = ui.add_sized([100.0, 44.0], big_button("Join", false));
                join = button.clicked() || enter;
            });
            if join {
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
    }

    fn setup_card(&mut self, ui: &mut egui::Ui) {
        card(ui, |ui| {
            ui.set_width(ui.available_width());
            eyebrow(ui, "Your setup");
            ui.add_space(2.0);
            // The character row and its picker sit outside the grid: a wrapping row in a grid cell
            // overlaps the rows below it.
            egui::Grid::new("setup-character")
                .num_columns(2)
                .min_col_width(130.0)
                .spacing([16.0, 12.0])
                .show(ui, |ui| {
                    ui.label(RichText::new("Character").color(WEAK));
                    ui.horizontal(|ui| {
                        let face =
                            art::character_index(&self.settings.character, &self.settings.name);
                        if portrait(ui, &self.art, face, None, 44.0)
                            .on_hover_text("Your partner sees this portrait in the room.")
                            .clicked()
                        {
                            self.picking = !self.picking;
                        }
                        ui.label(RichText::new(CHARACTERS[face].1).color(TEXT));
                        if ui
                            .link(if self.picking { "Done" } else { "Change" })
                            .clicked()
                        {
                            self.picking = !self.picking;
                        }
                    });
                    ui.end_row();
                });
            if self.picking {
                ui.horizontal(|ui| {
                    ui.add_space(146.0);
                    ui.horizontal_wrapped(|ui| {
                        ui.spacing_mut().item_spacing = Vec2::splat(6.0);
                        let current = self.settings.character();
                        for (i, (id, name, _)) in CHARACTERS.iter().enumerate() {
                            let response = portrait(ui, &self.art, i, None, 52.0);
                            if *id == current {
                                ui.painter().circle_stroke(
                                    response.rect.center(),
                                    27.0,
                                    Stroke::new(2.0, ACCENT),
                                );
                            }
                            if response.on_hover_text(*name).clicked() {
                                self.settings.character = id.to_string();
                                self.picking = false;
                            }
                        }
                    });
                });
            }
            ui.add_space(4.0);
            egui::Grid::new("setup")
                .num_columns(2)
                .min_col_width(130.0)
                .spacing([16.0, 12.0])
                .show(ui, |ui| {
                    ui.label(RichText::new("Your name").color(WEAK));
                    ui.add(
                        egui::TextEdit::singleline(&mut self.settings.name)
                            .hint_text("What your partner sees")
                            .desired_width(260.0)
                            .char_limit(24),
                    );
                    ui.end_row();

                    ui.label(RichText::new("Game disc").color(WEAK));
                    ui.horizontal_wrapped(|ui| {
                        let shown = self
                            .settings
                            .disc
                            .as_ref()
                            .and_then(|p| p.file_name())
                            .map(|n| n.to_string_lossy().into_owned())
                            .unwrap_or_else(|| "none chosen".into());
                        ui.label(RichText::new(shown).color(TEXT));
                        if ui.button("Browse…").clicked() {
                            if let Some(path) = rfd::FileDialog::new()
                                .add_filter("GameCube disc", &["iso", "gcm", "rvz", "wia", "ciso"])
                                .pick_file()
                            {
                                self.disc_id = disc::read_id(&path);
                                self.settings.disc = Some(path);
                            }
                        }
                        match &self.disc_id {
                            Some(id) if id.game == disc::LSW1 => {
                                pill(ui, &format!("{} · rev {}", id.game, id.revision), GOOD)
                            }
                            Some(id) => pill(ui, &format!("{} isn't LSW1 (USA)", id.game), BAD),
                            None if self.settings.disc.is_some() => pill(ui, "Can't read it", BAD),
                            None => {}
                        }
                    });
                    ui.end_row();

                    ui.label(RichText::new("Room server").color(WEAK));
                    ui.horizontal(|ui| {
                        let server = if self.host_here {
                            format!("this computer, port {}", self.settings.host_port)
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
                    ui.end_row();

                    ui.label(RichText::new("Gecko codes").color(WEAK));
                    ui.horizontal(|ui| {
                        let n = self.codes.active().len();
                        ui.label(
                            RichText::new(match n {
                                0 => "none on".to_string(),
                                1 => "1 on".to_string(),
                                n => format!("{n} on"),
                            })
                            .color(TEXT),
                        );
                        if ui.link("Manage").clicked() {
                            self.page = Page::Codes;
                        }
                    });
                    ui.end_row();
                });
        });
    }

    fn lobby_view(&mut self, ui: &mut egui::Ui) {
        let mut leave = false;
        let mut send = Vec::new();
        let peer_problem = {
            let lobby = self.lobby.as_ref().unwrap();
            lobby
                .peer
                .as_ref()
                .and_then(|p| self.compatible(&p.player).err())
        };
        let in_run = self.run.is_some();
        let my_codes = self.codes.hash();

        // The room banner.
        let (rect, _) =
            ui.allocate_exact_size(Vec2::new(ui.available_width(), 196.0), Sense::hover());
        let p = ui.painter_at(rect);
        keyart(&p, &self.art, rect, 0.35);
        let left = rect.left() + 36.0;
        {
            let lobby = self.lobby.as_ref().unwrap();
            match &lobby.code {
                None => {
                    p.text(
                        Pos2::new(left, rect.top() + 40.0),
                        Align2::LEFT_TOP,
                        "Connecting",
                        display(18.0),
                        ACCENT,
                    );
                    p.text(
                        Pos2::new(left, rect.top() + 62.0),
                        Align2::LEFT_TOP,
                        "Reaching the room server…",
                        FontId::proportional(26.0),
                        TEXT,
                    );
                }
                Some(code) => {
                    p.text(
                        Pos2::new(left, rect.top() + 34.0),
                        Align2::LEFT_TOP,
                        if lobby.seat == 0 {
                            "Your room code"
                        } else {
                            "Room"
                        },
                        display(18.0),
                        ACCENT,
                    );
                    let galley = p.layout_no_wrap(spaced(code), display(76.0), TEXT);
                    let code_rect = Rect::from_min_size(
                        Pos2::new(left - 3.0, rect.top() + 50.0),
                        galley.size(),
                    );
                    p.galley(code_rect.min, galley, TEXT);
                    let copy = Rect::from_min_size(
                        Pos2::new(code_rect.right() + 18.0, code_rect.center().y - 17.0),
                        Vec2::new(78.0, 34.0),
                    );
                    if overlay(ui, copy, egui::Button::new("Copy")).clicked() {
                        ui.ctx().copy_text(code.clone());
                        self.notice = Some(format!("Copied {code}."));
                    }
                }
            }
        }
        let leave_rect = Rect::from_min_size(
            Pos2::new(rect.right() - 36.0 - 150.0, rect.top() + 30.0),
            Vec2::new(150.0, 36.0),
        );
        let mut over = ui.new_child(egui::UiBuilder::new().max_rect(leave_rect));
        if over
            .add_enabled(
                !in_run,
                egui::Button::new("Leave the room").min_size(leave_rect.size()),
            )
            .on_disabled_hover_text("Stop the game first.")
            .clicked()
        {
            leave = true;
        }

        egui::ScrollArea::vertical()
            .auto_shrink([false, false])
            .show(ui, |ui| {
            page_body(ui, |ui| {
                self.banners(ui);
                if let Some(problem) = &peer_problem {
                    banner_fixed(ui, problem, BAD);
                }
                let lobby = self.lobby.as_mut().unwrap();

                // The two players.
                let me = (
                    lobby.seat,
                    self.settings.name.trim().to_string(),
                    lobby.ready,
                    my_codes.clone(),
                    self.settings.character().to_string(),
                );
                let theirs = lobby.peer.as_ref().map(|p| {
                    (
                        p.seat,
                        p.player.name.clone(),
                        p.ready,
                        p.player.codes.clone(),
                        p.player.character.clone().unwrap_or_default(),
                    )
                });
                let mut seats: [Option<(bool, Seat)>; 2] = [None, None];
                seats[usize::from(me.0.min(1))] = Some((true, me.clone()));
                if let Some(t) = theirs {
                    let i = usize::from(t.0.min(1));
                    seats[i] = Some((false, t));
                }
                let art = &self.art;
                let draw = |ui: &mut egui::Ui, i: usize, seat: Option<(bool, Seat)>| match seat {
                    Some((you, (seat, name, ready, codes, character))) => {
                        let status = if in_run {
                            ("Playing", GOOD)
                        } else if ready {
                            ("Ready", GOOD)
                        } else {
                            ("Not ready", WEAK)
                        };
                        let face = art::character_index(&character, &name);
                        player_card(ui, art, seat, &name, face, you, status, codes.as_deref());
                    }
                    None => empty_seat_card(ui, art, i as u8),
                };
                // Side by side when both cards fit, else one above the other.
                if ui.available_width() < 700.0 {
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
                            "linking" if run.playing => (BAD, "Lost the link, reconnecting…".to_string()),
                            "linking" => (ACCENT, "Finding a path to your partner…".to_string()),
                            "linked" => (
                                GOOD,
                                format!("{} Waiting for your partner's game…", describe_path(&run.detail)),
                            ),
                            "playing" if run.path.is_empty() => (GOOD, "Playing!".to_string()),
                            "playing" => (GOOD, format!("Playing! {}", describe_path(&run.path))),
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
                                    run.stopping = true;
                                    run.game.stop("stopped");
                                }
                                ui.with_layout(Layout::left_to_right(Align::Center), |ui| {
                                    ui.add(egui::Label::new(RichText::new(text).size(17.0).color(TEXT)).wrap());
                                });
                            });
                        });
                    } else {
                        let can_ready = lobby.peer.is_some() && peer_problem.is_none();
                        let both_ready = lobby.ready && lobby.peer.as_ref().is_some_and(|p| p.ready);
                        // Too narrow for Ready, the delay and Start side by side: Start gets a line.
                        let narrow = ui.available_width() < 580.0;
                        let mut start = false;
                        ui.horizontal(|ui| {
                            let label = if lobby.ready { "Ready!" } else { "I'm ready" };
                            let ready_button = big_button(label, false)
                                .fill(if lobby.ready { GOOD.gamma_multiply(0.35) } else { BUTTON });
                            if ui
                                .add_enabled_ui(can_ready, |ui| ui.add_sized([160.0, 44.0], ready_button))
                                .inner
                                .clicked()
                            {
                                lobby.ready = !lobby.ready;
                                send.push(ClientMsg::Ready { ready: lobby.ready });
                            }
                            if lobby.seat == 0 {
                                ui.add_space(12.0);
                                ui.vertical(|ui| {
                                    ui.label(RichText::new("Input delay").font(display(17.0)).color(WEAK));
                                    ui.add(egui::Slider::new(&mut self.settings.delay, 1..=6).suffix(" frames"))
                                        .on_hover_text(
                                            "Frames between a press and the game seeing it, the same for \
                                             both of you. Lower feels sharper but rolls back more on a long \
                                             link: 2 suits most connections, 3-4 for players far apart.",
                                        );
                                });
                                if !narrow {
                                    ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                                        start |= ui
                                            .add_enabled_ui(both_ready, |ui| {
                                                ui.add_sized([190.0, 44.0], big_button("Start the run", true))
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
                            ui.add_space(4.0);
                            start |= ui
                                .add_enabled_ui(both_ready, |ui| {
                                    ui.add_sized([ui.available_width(), 44.0], big_button("Start the run", true))
                                })
                                .inner
                                .clicked();
                        }
                        if start {
                            send.push(ClientMsg::Start { delay: self.settings.delay });
                        }
                    }
                });

                // Chat and what happened.
                card(ui, |ui| {
                    ui.set_width(ui.available_width());
                    eyebrow(ui, "Room chat");
                    egui::ScrollArea::vertical()
                        .max_height(170.0)
                        .min_scrolled_height(120.0)
                        .stick_to_bottom(true)
                        .auto_shrink([false, true])
                        .show(ui, |ui| {
                            if self.log.is_empty() {
                                ui.label(RichText::new("Nothing yet.").color(WEAK));
                            }
                            for line in &self.log {
                                ui.add(egui::Label::new(line).wrap());
                            }
                        });
                    ui.horizontal(|ui| {
                        let response = ui.add(
                            egui::TextEdit::singleline(&mut lobby.chat)
                                .hint_text("Say something")
                                .margin(Margin::symmetric(10, 6))
                                .desired_width(ui.available_width() - 90.0),
                        );
                        let enter = response.lost_focus() && ui.input(|i| i.key_pressed(egui::Key::Enter));
                        if (ui.add_sized([80.0, 32.0], egui::Button::new("Send")).clicked() || enter)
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
        if leave {
            self.leave();
        }
    }

    fn codes_page(&mut self, ui: &mut egui::Ui) {
        page_header(
            ui,
            &self.art,
            "Gecko codes",
            "The codes you turn on run in every game Podrace starts.",
        );
        let before = self.codes.list.clone();
        egui::ScrollArea::vertical()
            .auto_shrink([false, false])
            .show(ui, |ui| {
            page_body(ui, |ui| {
                self.banners(ui);
                banner_fixed(
                    ui,
                    "Both players need exactly the same codes turned on: the room checks before you can \
                     ready up. Codes that set values (studs, characters, unlocks) are the safe kind; a \
                     code that rewrites the game's own code while you play can desync a run.",
                    ACCENT,
                );
                let locked = self.lobby.is_some();
                if locked {
                    banner_fixed(ui, "You're in a room: leave it to change your codes.", WEAK);
                }
                ui.add_enabled_ui(!locked, |ui| self.codes_editor(ui));
            });
        });
        if self.codes.list != before {
            self.codes.save(&self.dirs);
        }
    }

    fn codes_editor(&mut self, ui: &mut egui::Ui) {
        ui.horizontal_wrapped(|ui| {
            if ui
                .add(big_button("+ New code", true).min_size(Vec2::new(0.0, 36.0)))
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
                eyebrow(ui, "Paste codes");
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
                    ui.add_space(18.0);
                    ui.label(
                        RichText::new("No codes yet")
                            .size(18.0)
                            .strong()
                            .color(TEXT),
                    );
                    ui.label(
                        RichText::new("Add one, paste a few, or bring yours over from Dolphin.")
                            .color(WEAK),
                    );
                    ui.add_space(18.0);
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
        ui.horizontal_top(|ui| {
            // The list.
            ui.vertical(|ui| {
                ui.set_width(310.0);
                for (i, code) in self.codes.list.iter_mut().enumerate() {
                    let open = self.code_open == Some(i);
                    egui::Frame::new()
                        .fill(if open {
                            Color32::from_rgb(0x1e, 0x25, 0x34)
                        } else {
                            CARD
                        })
                        .stroke(Stroke::new(
                            1.0,
                            if open {
                                ACCENT.gamma_multiply(0.7)
                            } else {
                                EDGE
                            },
                        ))
                        .corner_radius(10)
                        .inner_margin(Margin::symmetric(12, 10))
                        .show(ui, |ui| {
                            ui.set_width(ui.available_width());
                            ui.horizontal(|ui| {
                                toggle(ui, &mut code.enabled);
                                let text = ui.vertical(|ui| {
                                    ui.set_width(ui.available_width());
                                    ui.label(RichText::new(code.name.trim()).strong().color(TEXT));
                                    ui.add_space(-6.0);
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
                    ui.add_space(-4.0);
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
                            .hint_text("optional")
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
                            .hint_text("optional"),
                    );
                    if let Some(problem) = &problems[i] {
                        ui.label(RichText::new(problem).color(BAD));
                    }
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
        page_header(
            ui,
            &self.art,
            "Settings",
            "Changes apply from the next run.",
        );
        egui::ScrollArea::vertical()
            .auto_shrink([false, false])
            .show(ui, |ui| {
            page_body(ui, |ui| {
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
                    row(ui, "Fullscreen", |ui| {
                        toggle(ui, &mut s.fullscreen);
                    });
                    row(ui, "Frame meter", |ui| {
                        combo(ui, "perf", &mut s.perf, vec![
                            ("off".to_string(), "Off".to_string()),
                            ("fps".to_string(), "FPS".to_string()),
                            ("detailed".to_string(), "FPS and frame times".to_string()),
                        ]);
                    });
                    row(ui, "On-screen messages", |ui| {
                        toggle(ui, &mut s.osd).on_hover_text("The emulator's notes over the game, like the link's status.");
                    });
                });
                settings_card(ui, "Audio", "audio", |ui| {
                    row(ui, "Volume", |ui| {
                        ui.spacing_mut().slider_width = 240.0;
                        ui.add(egui::Slider::new(&mut s.volume, 0..=100).suffix("%"));
                    });
                });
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
                        ui.add(egui::TextEdit::singleline(&mut s.stun).desired_width(ui.available_width().min(360.0)));
                    });
                    row(ui, "TURN relay", |ui| {
                        ui.add(egui::TextEdit::singleline(&mut s.turn).hint_text("host:port (optional)").desired_width(ui.available_width().min(360.0)));
                    });
                    row(ui, "TURN user", |ui| {
                        ui.add(egui::TextEdit::singleline(&mut s.turn_user).desired_width(ui.available_width().min(360.0)));
                    });
                    row(ui, "TURN password", |ui| {
                        ui.add(egui::TextEdit::singleline(&mut s.turn_pass).password(true).desired_width(ui.available_width().min(360.0)));
                    });
                });
                let mut open_user = false;
                let mut open_logs = false;
                settings_card(ui, "Emulator", "emulator", |ui| {
                    row(ui, "Emulator", |ui| {
                        let found = game::find_emulator(s);
                        ui.add(
                            egui::Label::new(
                                RichText::new(
                                    found
                                        .as_ref()
                                        .map(|p| p.display().to_string())
                                        .unwrap_or_else(|| "not found".into()),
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
                });
                if open_user {
                    open_path(&self.dirs.user);
                }
                if open_logs {
                    open_path(&self.dirs.user.join("Logs"));
                }
            });
        });
    }

    fn controls_page(&mut self, ui: &mut egui::Ui) {
        page_header(
            ui,
            &self.art,
            "Controls",
            "Port 1 is yours: the keyboard or the first gamepad.",
        );
        egui::ScrollArea::vertical()
            .auto_shrink([false, false])
            .show(ui, |ui| {
            page_body(ui, |ui| {
                self.banners(ui);
                card(ui, |ui| {
                    ui.set_width(ui.available_width());
                    eyebrow(ui, "Mapping");
                    let reset = controls::reset_binding(&self.dirs.user).unwrap_or_else(|| "not bound".into());
                    egui::Grid::new("keys").num_columns(2).min_col_width(160.0).spacing([16.0, 8.0]).show(ui, |ui| {
                        for (what, key) in [
                            ("Move", "Arrow keys"),
                            ("A / B", "X / Z"),
                            ("X / Y", "C / S"),
                            ("Start", "Enter"),
                        ] {
                            ui.label(RichText::new(what).color(WEAK));
                            ui.label(RichText::new(key).color(TEXT));
                            ui.end_row();
                        }
                        ui.label(RichText::new("Reset").color(WEAK));
                        ui.label(RichText::new(reset).color(TEXT));
                        ui.end_row();
                    });
                    ui.label(
                        RichText::new("Keyboard defaults shown; a gamepad maps like Dolphin's. Reset presses the console's \
                             reset button for both players on the same frame: use it on an episode's last \
                             status screen to skip the ending.")
                            .color(WEAK),
                    );
                });
                card(ui, |ui| {
                    ui.set_width(ui.available_width());
                    eyebrow(ui, "Your Dolphin setup");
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
                                Ok(()) => self.notice = Some("Controls are back to Podrace's defaults.".into()),
                                Err(e) => self.error = Some(e.to_string()),
                            }
                        }
                        if ui.button("Open the config folder").clicked() {
                            open_path(&controls::config_dir(&self.dirs.user));
                        }
                    });
                    ui.label(
                        RichText::new("Mappings are Dolphin's GCPadNew.ini and Hotkeys.ini (General/Reset).")
                            .small()
                            .color(WEAK),
                    );
                });
            });
        });
    }
}

// --- Pieces --------------------------------------------------------------------------------------

/// A widget at a fixed spot over painted art, without moving the layout on.
fn overlay(ui: &mut egui::Ui, rect: Rect, widget: impl egui::Widget) -> egui::Response {
    ui.new_child(egui::UiBuilder::new().max_rect(rect))
        .add_sized(rect.size(), widget)
}

/// A page's content column: margins, and no wider than reads well.
fn page_body(ui: &mut egui::Ui, add: impl FnOnce(&mut egui::Ui)) {
    egui::Frame::new()
        .inner_margin(Margin {
            left: 32,
            right: 32,
            top: 4,
            bottom: 28,
        })
        .show(ui, |ui| {
            ui.set_max_width(ui.available_width().min(1100.0));
            add(ui);
        });
}

fn page_header(ui: &mut egui::Ui, art: &Art, title_text: &str, subtitle: &str) {
    let (rect, _) = ui.allocate_exact_size(Vec2::new(ui.available_width(), 132.0), Sense::hover());
    let p = ui.painter_at(rect);
    keyart(&p, art, rect, 0.72);
    let left = rect.left() + 32.0;
    p.text(
        Pos2::new(left, rect.top() + 36.0),
        Align2::LEFT_TOP,
        title_text,
        display(44.0),
        TEXT,
    );
    p.text(
        Pos2::new(left, rect.top() + 86.0),
        Align2::LEFT_TOP,
        subtitle,
        FontId::proportional(15.0),
        WEAK,
    );
    ui.add_space(6.0);
}

fn card<R>(ui: &mut egui::Ui, add: impl FnOnce(&mut egui::Ui) -> R) -> R {
    egui::Frame::new()
        .fill(CARD)
        .stroke(Stroke::new(1.0, EDGE))
        .corner_radius(6)
        .inner_margin(Margin::same(18))
        // Left-aligned, not the justified layout of ui.columns, which spreads wrapped text out.
        .show(ui, |ui| {
            ui.with_layout(Layout::top_down(Align::Min), add).inner
        })
        .inner
}

fn settings_card(ui: &mut egui::Ui, title: &str, id: &str, add: impl FnOnce(&mut egui::Ui)) {
    card(ui, |ui| {
        ui.set_width(ui.available_width());
        eyebrow(ui, title);
        egui::Grid::new(id)
            .num_columns(2)
            .min_col_width(190.0)
            .spacing([16.0, 12.0])
            .show(ui, add);
    });
}

fn row(ui: &mut egui::Ui, label: &str, add: impl FnOnce(&mut egui::Ui)) {
    ui.label(RichText::new(label).color(WEAK));
    ui.horizontal(add);
    ui.end_row();
}

fn combo<T: PartialEq + Clone>(
    ui: &mut egui::Ui,
    id: &str,
    value: &mut T,
    options: Vec<(T, String)>,
) {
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
        });
}

/// A panel's heading.
fn eyebrow(ui: &mut egui::Ui, text: &str) {
    ui.label(title(text, 20.0));
}

fn field(ui: &mut egui::Ui, text: &str) {
    ui.add_space(2.0);
    ui.label(RichText::new(text).small().strong().color(WEAK));
    ui.add_space(-6.0);
}

fn big_button(text: &str, primary: bool) -> egui::Button<'static> {
    egui::Button::new(RichText::new(text).font(display(21.0)).color(if primary {
        INK
    } else {
        TEXT
    }))
    .fill(if primary { ACCENT } else { BUTTON })
    .corner_radius(4)
    .min_size(Vec2::new(0.0, 42.0))
}

/// A short status in the display face.
fn pill(ui: &mut egui::Ui, text: &str, color: Color32) {
    ui.label(RichText::new(text).font(display(17.0)).color(color));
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
                        ui.label(RichText::new(text).color(color));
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
        ui.label(RichText::new(text).color(if color == WEAK { TEXT } else { color }));
    });
}

fn banner_frame(color: Color32) -> egui::Frame {
    egui::Frame::new()
        .fill(color.gamma_multiply(0.10))
        .stroke(Stroke::new(1.0, color.gamma_multiply(0.45)))
        .corner_radius(4)
        .inner_margin(Margin::symmetric(14, 10))
}

/// An on/off switch.
fn toggle(ui: &mut egui::Ui, on: &mut bool) -> egui::Response {
    let (rect, mut response) = ui.allocate_exact_size(Vec2::new(40.0, 22.0), Sense::click());
    if response.clicked() {
        *on = !*on;
        response.mark_changed();
    }
    let t = ui.ctx().animate_bool(response.id, *on);
    let off = if response.hovered() {
        Color32::from_rgb(0x38, 0x42, 0x58)
    } else {
        Color32::from_rgb(0x2c, 0x34, 0x46)
    };
    let fill = off.lerp_to_gamma(ACCENT, t);
    let fill = if ui.is_enabled() {
        fill
    } else {
        fill.gamma_multiply(0.5)
    };
    let p = ui.painter();
    p.rect_filled(rect, 11, fill);
    let x = egui::lerp((rect.left() + 11.0)..=(rect.right() - 11.0), t);
    p.circle_filled(Pos2::new(x, rect.center().y), 8.0, Color32::WHITE);
    response.on_hover_cursor(egui::CursorIcon::PointingHand)
}

/// A sidebar entry: condensed capitals, with a gold stud by the open page.
fn nav_item(
    ui: &mut egui::Ui,
    art: &Art,
    label: &str,
    selected: bool,
    badge: Option<&str>,
) -> egui::Response {
    let (rect, response) =
        ui.allocate_exact_size(Vec2::new(ui.available_width(), 44.0), Sense::click());
    let p = ui.painter();
    if selected {
        shade(
            p,
            rect,
            ACCENT.gamma_multiply(0.14),
            Color32::TRANSPARENT,
            true,
        );
        image(
            p,
            &art.stud_gold,
            Rect::from_center_size(rect.left_center() + Vec2::new(16.0, 0.0), Vec2::splat(30.0)),
            Color32::WHITE,
        );
    }
    let color = if selected {
        TEXT
    } else if response.hovered() {
        Color32::from_rgb(0xc5, 0xcb, 0xd6)
    } else {
        WEAK
    };
    p.text(
        rect.left_center() + Vec2::new(34.0, 0.0),
        Align2::LEFT_CENTER,
        label,
        display(22.0),
        color,
    );
    if let Some(badge) = badge {
        p.text(
            rect.right_center() - Vec2::new(10.0, 0.0),
            Align2::RIGHT_CENTER,
            badge,
            display(18.0),
            ACCENT,
        );
    }
    response.on_hover_cursor(egui::CursorIcon::PointingHand)
}

/// A texture filling `rect`.
fn image(p: &Painter, texture: &TextureHandle, rect: Rect, tint: Color32) {
    p.image(
        texture.id(),
        rect,
        Rect::from_min_max(Pos2::ZERO, Pos2::new(1.0, 1.0)),
        tint,
    );
}

fn dot(ui: &mut egui::Ui, color: Color32) {
    let (rect, _) = ui.allocate_exact_size(Vec2::splat(12.0), Sense::hover());
    ui.painter().circle_filled(rect.center(), 5.0, color);
    ui.painter().circle_stroke(
        rect.center(),
        7.0,
        Stroke::new(1.0, color.gamma_multiply(0.35)),
    );
}

fn status_dot(ui: &mut egui::Ui, ok: bool, text: &str) {
    ui.horizontal(|ui| {
        dot(ui, if ok { GOOD } else { ACCENT });
        ui.label(RichText::new(text).small().color(WEAK));
    });
}

/// A character's HUD portrait: inside a player's ring (0 or 1) as in the game, or on a plain
/// disc. Clickable.
fn portrait(
    ui: &mut egui::Ui,
    art: &Art,
    face: usize,
    ring: Option<usize>,
    size: f32,
) -> egui::Response {
    let (rect, response) = ui.allocate_exact_size(Vec2::splat(size), Sense::click());
    let p = ui.painter();
    let inner = match ring {
        Some(seat) => {
            image(p, &art.rings[seat.min(1)], rect, Color32::WHITE);
            rect.shrink(size * 0.06)
        }
        None => {
            let fill = if response.hovered() {
                Color32::from_rgb(0x22, 0x29, 0x37)
            } else {
                Color32::from_rgb(0x14, 0x18, 0x22)
            };
            p.circle_filled(rect.center(), size / 2.0, fill);
            rect.shrink(size * 0.04)
        }
    };
    image(
        p,
        &art.faces[face.min(art.faces.len() - 1)],
        inner,
        Color32::WHITE,
    );
    response.on_hover_cursor(egui::CursorIcon::PointingHand)
}

#[allow(clippy::too_many_arguments)]
fn player_card(
    ui: &mut egui::Ui,
    art: &Art,
    seat: u8,
    name: &str,
    face: usize,
    you: bool,
    status: (&str, Color32),
    codes: Option<&str>,
) {
    let color = SEAT[usize::from(seat.min(1))];
    card(ui, |ui| {
        ui.set_min_height(96.0);
        ui.set_width(ui.available_width());
        ui.horizontal(|ui| {
            portrait(ui, art, face, Some(usize::from(seat)), 92.0);
            ui.add_space(6.0);
            ui.vertical(|ui| {
                ui.label(
                    RichText::new(format!(
                        "Player {}  ·  {}{}",
                        seat + 1,
                        if seat == 0 { "Host" } else { "Guest" },
                        if you { "  ·  You" } else { "" }
                    ))
                    .font(display(18.0))
                    .color(color),
                );
                ui.add_space(-8.0);
                ui.add(egui::Label::new(title(name, 30.0)).truncate());
                ui.add_space(-8.0);
                ui.horizontal_wrapped(|ui| {
                    let ok = status.1 == GOOD;
                    let (r, _) = ui.allocate_exact_size(Vec2::splat(18.0), Sense::hover());
                    if ok {
                        image(ui.painter(), &art.stud_gold, r, Color32::WHITE);
                    } else {
                        image(ui.painter(), &art.stud_silver, r, Color32::from_gray(120));
                    }
                    ui.add_space(-4.0);
                    pill(ui, status.0, status.1);
                    let codes = match codes.and_then(|c| c.split(':').next()) {
                        None => "no codes".to_string(),
                        Some("1") => "1 code".to_string(),
                        Some(n) => format!("{n} codes"),
                    };
                    ui.label(RichText::new(format!("·  {codes}")).color(WEAK));
                });
            });
        });
    });
}

fn empty_seat_card(ui: &mut egui::Ui, art: &Art, seat: u8) {
    let seat = usize::from(seat.min(1));
    egui::Frame::new()
        .fill(CARD.gamma_multiply(0.5))
        .stroke(Stroke::new(1.0, EDGE))
        .corner_radius(6)
        .inner_margin(Margin::same(18))
        .show(ui, |ui| {
            ui.set_min_height(96.0);
            ui.set_width(ui.available_width());
            ui.horizontal(|ui| {
                let (rect, _) = ui.allocate_exact_size(Vec2::splat(92.0), Sense::hover());
                let p = ui.painter();
                image(p, &art.rings[seat], rect, Color32::from_gray(90));
                image(
                    p,
                    &art.unknown,
                    Rect::from_center_size(rect.center(), Vec2::splat(44.0)),
                    Color32::from_gray(150),
                );
                ui.add_space(6.0);
                ui.vertical(|ui| {
                    ui.label(
                        RichText::new(format!("Player {}", seat + 1))
                            .font(display(18.0))
                            .color(SEAT[seat].gamma_multiply(0.6)),
                    );
                    ui.add_space(-8.0);
                    ui.label(title("Open seat", 30.0).color(WEAK));
                    ui.horizontal(|ui| {
                        ui.spinner();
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

/// "ABCD" as "A B C D".
fn spaced(code: &str) -> String {
    code.chars()
        .map(|c| c.to_string())
        .collect::<Vec<_>>()
        .join(" ")
}

/// A gradient across `r`: `a` to `b`, left to right or top to bottom.
fn shade(p: &Painter, r: Rect, a: Color32, b: Color32, horizontal: bool) {
    let (tl, tr, bl, br) = if horizontal {
        (a, b, a, b)
    } else {
        (a, a, b, b)
    };
    let mut mesh = egui::Mesh::default();
    mesh.colored_vertex(r.left_top(), tl);
    mesh.colored_vertex(r.right_top(), tr);
    mesh.colored_vertex(r.left_bottom(), bl);
    mesh.colored_vertex(r.right_bottom(), br);
    mesh.add_triangle(0, 1, 2);
    mesh.add_triangle(1, 3, 2);
    p.add(egui::Shape::mesh(mesh));
}

/// The game's key art, cropped to fill `rect`, darkened by `dim` (0..1), its left side shaded
/// for text, and fading into the page at the bottom.
fn keyart(p: &Painter, art: &Art, rect: Rect, dim: f32) {
    p.rect_filled(rect, 0, BG);
    let [w, h] = art.keyart.resolution().map(|n| n as f32);
    let (iw, ia) = (w / h, rect.width() / rect.height());
    // Crop to the rect's shape, keeping the four heroes (a little above the middle) in view.
    let uv = if ia > iw {
        let vh = iw / ia;
        let top = (0.40 - vh / 2.0).clamp(0.0, 1.0 - vh);
        Rect::from_min_max(Pos2::new(0.0, top), Pos2::new(1.0, top + vh))
    } else {
        let uw = ia / iw;
        let left = (0.5 - uw / 2.0).clamp(0.0, 1.0 - uw);
        Rect::from_min_max(Pos2::new(left, 0.0), Pos2::new(left + uw, 1.0))
    };
    p.image(art.keyart.id(), rect, uv, Color32::WHITE);
    if dim > 0.0 {
        p.rect_filled(rect, 0, BG.gamma_multiply(dim));
    }
    let left = Rect::from_min_max(
        rect.left_top(),
        Pos2::new(rect.left() + rect.width().min(640.0), rect.bottom()),
    );
    shade(p, left, BG.gamma_multiply(0.55), Color32::TRANSPARENT, true);
    let fade = Rect::from_min_max(
        Pos2::new(rect.left(), rect.bottom() - rect.height().min(150.0)),
        rect.right_bottom(),
    );
    shade(p, fade, Color32::TRANSPARENT, BG, false);
}
