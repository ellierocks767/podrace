//! The room both players sit in before a run.

use super::*;

impl App {
    pub(super) fn lobby_view(&mut self, ui: &mut egui::Ui) {
        let mut leave = false;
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
        let synced_settings = self.uses_synced_room_settings();
        let lobby = self.lobby.as_ref().unwrap();
        let spectate = !is_pc && self.run.as_ref().map_or(
            synced_settings && lobby.room_settings.spectator, |run| run.spectate);
        let watcher_left = self.run.as_ref().is_some_and(|run| run.watcher_left);
        let swapped = !is_pc && !spectate && self.run.as_ref().map_or(lobby.swapped, |run| run.swapped);

        egui::ScrollArea::vertical().auto_shrink([false, false]).show(ui, |ui| {
            page_body(ui, |ui| {
                let lobby = self.lobby.as_ref().unwrap();
                let narrow = ui.available_width() < 680.0;
                band(ui, if narrow { 46.0 } else { 58.0 }, |ui| {
                    if let Some(code) = &lobby.code {
                        let height = if narrow { 46.0 } else { 58.0 };
                        if !narrow {
                            ui.add_sized([75.0, height], egui::Label::new(RichText::new("Room code").color(WEAK)));
                        }
                        game_text(ui, code, height, 6.0, ACCENT);
                        if ui.button("Copy").on_hover_text("Copy the code to send it to your partner.").clicked() {
                            ui.ctx().copy_text(code.clone());
                            self.notice = Some(format!("Copied {code}."));
                        }
                    } else {
                        ui.spinner();
                        ui.label(RichText::new("Connecting").color(ACCENT));
                        ui.label(RichText::new("Reaching the room server…").color(TEXT));
                    }
                    ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                        if ui.add_enabled(!in_run, egui::Button::new("Leave room"))
                            .on_disabled_hover_text("Stop the game first.").clicked() {
                            leave = true;
                        }
                        if swap_available(lobby, in_run, spectate) {
                            swap_ports(ui, lobby, &mut send);
                        }
                    });
                });
                self.banners(ui);
                if let Some(problem) = &peer_problem {
                    banner_fixed(ui, problem, BAD);
                }
                let lobby = self.lobby.as_mut().unwrap();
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
                if ui.available_width() < 480.0 {
                    for (i, seat) in seats.into_iter().enumerate() {
                        draw(ui, i, seat);
                    }
                } else {
                    panel_columns(ui, |cols| {
                        for ((i, seat), ui) in seats.into_iter().enumerate().zip(cols) {
                            draw(ui, i, seat);
                        }
                    });
                }

                // What happens next.
                room_card(ui, |ui| {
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
                                (GOOD, "Playing. Your watcher left.".to_string())
                            }
                            "linking" if run.spectate && lobby.seat == 0 && run.playing => {
                                (ACCENT, "Playing. Lost the link to your watcher.".to_string())
                            }
                            "linking" if run.playing => (BAD, "Lost the link, reconnecting…".to_string()),
                            "linking" => (ACCENT, "Finding a path to your partner…".to_string()),
                            "linked" => (
                                GOOD,
                                format!("{} Waiting for your partner's game…", describe_path(&run.detail)),
                            ),
                            "playing" if run.spectate && lobby.seat != 0 && run.path.is_empty() => {
                                (GOOD, "Watching".to_string())
                            }
                            "playing" if run.spectate && lobby.seat != 0 => {
                                (GOOD, format!("Watching. {}", describe_path(&run.path)))
                            }
                            "playing" if run.path.is_empty() && !run.detail.is_empty() => {
                                (GOOD, format!("Playing. {}", run.detail))
                            }
                            "playing" if run.path.is_empty() => (GOOD, "Playing".to_string()),
                            "playing" => (GOOD, format!("Playing. {}", describe_path(&run.path))),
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
                        let fast_loads_changed = !is_pc
                            && lobby.seat == 0
                            && lobby.fast_loads != lobby.room_settings.fast_loads;
                        let can_ready = !fast_loads_changed && lobby.peer.is_some() && peer_problem.is_none();
                        let both_ready = can_ready && !lobby.starting && lobby.ready && lobby.peer.as_ref().is_some_and(|p| p.ready);
                        // Too narrow for Ready, the delay and Start side by side: Start gets a line.
                        let narrow = !spectate && ui.available_width() < 580.0;
                        let mut start = false;
                        ui.horizontal(|ui| {
                            let ready_button = if lobby.ready {
                                big_button("Ready", false)
                                    .fill(GOOD.gamma_multiply(0.16))
                                    .stroke(Stroke::new(1.0, GOOD.gamma_multiply(0.7)))
                            } else {
                                big_button("I'm ready", can_ready)
                            };
                            if ui
                                .add_enabled_ui(can_ready, |ui| ui.add_sized([160.0, 44.0], ready_button))
                                .inner
                                .on_hover_text(if lobby.ready { "Click to unready." } else { "" })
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
                                    ui.spacing_mut().interact_size.y = 24.0;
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
                                                ui.add_sized([180.0, 44.0], big_button("Start the run", lobby.ready))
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
                                    ui.add_sized([ui.available_width(), 44.0], big_button("Start the run", lobby.ready))
                                })
                                .inner
                                .clicked();
                        }
                        start_run |= start;
                    }
                });

                if !in_run {
                    room_card(ui, |ui| {
                        self.run_options(ui);
                        if is_pc {
                            ui.separator();
                            self.room_display(ui);
                            play::restart_tip(ui, true);
                        }
                    });
                } else if is_pc {
                    play::restart_tip(ui, true);
                }
                let lobby = self.lobby.as_mut().unwrap();
                // Chat and what happened.
                room_card(ui, |ui| {
                    ui.spacing_mut().item_spacing.y = 8.0;
                    heading(ui, "Room chat");
                    egui::Frame::new()
                        .fill(WELL)
                        .corner_radius(ROUND)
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
                                .min_size(Vec2::new(0.0, 34.0))
                                .align(Align2::LEFT_CENTER)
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
        if self.lobby.as_ref().map(|lobby| (lobby.spectator, lobby.fast_loads)) != options_before {
            self.sync_host_room_settings();
        }
    }

    fn room_display(&mut self, ui: &mut egui::Ui) {
        let s = &mut self.settings;
        let host = self.lobby.as_ref().is_some_and(|l| l.seat == 0);
        let size = match s.pc_resolution {
            Some((w, h)) => format!("{w} × {h}"),
            None if host => "game default".into(),
            None => "host's default".into(),
        };
        let mode = if s.pc_windowed { "windowed" } else { "fullscreen" };
        ui.horizontal_wrapped(|ui| {
            ui.label(format!("Your display: {size}, {mode}."))
                .on_hover_text("If you leave resolution on the game default, the guest starts with the host's saved resolution.");
            if ui.link("Change").clicked() {
                self.page = Page::Settings;
            }
            ui.label(RichText::new("Your partner picks their own.").small().color(WEAK));
        });
        // Each seat has its own controls, and a guest who only set up Player 1's finds their
        // controller does nothing.
        let port = usize::from(!host);
        let players = s.pc_players;
        let missed = !host
            && players[1] == crate::pc_input::defaults(1)
            && players[0] != crate::pc_input::defaults(0);
        ui.horizontal_wrapped(|ui| {
            let (kind, n) = crate::pc_input::device(players[port].controller);
            use crate::pc_input::Kind;
            let device = match kind {
                Kind::Keyboard => "keyboard".to_owned(),
                Kind::Xbox => format!("Xbox controller {n}"),
                Kind::GameCube => format!("GameCube port {n}"),
                Kind::PlayStation => format!("PlayStation controller {n}"),
            };
            let text = format!("You play with your Player {} controls: {device}.", port + 1);
            ui.label(RichText::new(text).color(if missed { ACCENT } else { TEXT }));
            if ui.link("Change controls").clicked() {
                self.page = Page::Controls;
                self.controls_port = port as u8 + 1;
            }
        });
        if missed {
            let why = "You've only changed Player 1's, which play when you host or play solo.";
            ui.add(egui::Label::new(RichText::new(why).small().color(WEAK)).wrap());
        }
        ui.checkbox(&mut s.pc_show_ping, "Show ping").on_hover_text(
            "Show the round trip to your partner in place of the frame counter at the bottom right of your game.",
        );
    }
}

fn room_card(ui: &mut egui::Ui, add: impl FnOnce(&mut egui::Ui)) {
    card(ui, |ui| {
        ui.set_width(ui.available_width());
        add(ui);
    });
}

fn swap_available(lobby: &crate::Lobby, in_run: bool, spectate: bool) -> bool {
    !in_run && lobby.mode == RoomMode::GameCube && lobby.player_ports && lobby.seat == 0 && !spectate
}

fn swap_ports(ui: &mut egui::Ui, lobby: &crate::Lobby, send: &mut Vec<ClientMsg>) {
    let peer_supports_ports = lobby.peer.as_ref().is_some_and(|p| p.player.player_ports);
    if ui
        .add_enabled(peer_supports_ports, egui::Button::new("Swap ports"))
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

/// A lobby seat: seat number, name, ready, codes.
type Seat = (u8, String, bool, Option<String>);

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

/// Who the first level gives each player.
const PLAYERS: [Face; 2] = [Face::QuiGon, Face::ObiWan];

fn seat_badge(ui: &mut egui::Ui, ports: Ports, taken: bool) {
    let (rect, _) = ui.allocate_exact_size(Vec2::splat(58.0), Sense::hover());
    let p = ui.painter();
    let center = rect.center();
    let fill = |color: Color32| if taken { color.gamma_multiply(0.16) } else { Color32::TRANSPARENT };
    let ring = |color: Color32| if taken { color } else { EDGE_HOVER };
    let digit = |color: Color32| if taken { color } else { FAINT };
    match ports {
        Ports::One(port) => {
            let seat = usize::from(port.min(1));
            let color = SEAT[seat];
            if taken && face(ui, center, 58.0, PLAYERS[seat], color) {
                return;
            }
            p.circle_filled(center, 28.0, fill(color));
            p.circle_stroke(center, 27.0, Stroke::new(2.0, ring(color)));
            let galley = art::menu_layout(p, &(port + 1).to_string(), 40.0, 0.0);
            art::paint_menu(p, center - galley.size() / 2.0, galley, digit(color));
        }
        Ports::Both => {
            // Each half of the ring in its port's colour, a digit in each.
            let at = [center - Vec2::new(11.0, 8.0), center + Vec2::new(11.0, 8.0)];
            if taken && (0..2).all(|i| face(ui, at[i], 38.0, PLAYERS[i], SEAT[i])) {
                return;
            }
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
    room_card(ui, |ui| {
        ui.horizontal(|ui| {
            seat_badge(ui, ports, true);
            ui.add_space(4.0);
            ui.vertical(|ui| {
                ui.spacing_mut().item_spacing.y = 0.0;
                ui.spacing_mut().interact_size.y = 22.0;
                ui.label(
                    RichText::new(format!(
                        "{}, {}{}",
                        match ports {
                            Ports::Both => "Players 1 and 2",
                            Ports::Watching => "Watching",
                            Ports::One(0) => "Player 1",
                            Ports::One(_) => "Player 2",
                        },
                        if seat == 0 { "host" } else { "guest" },
                        if you { " (you)" } else { "" },
                    ))
                    .small()
                    .color(WEAK),
                );
                ui.add(
                    egui::Label::new(RichText::new(name).font(display(28.0)).color(TEXT))
                        .truncate(),
                ).on_hover_text(name);
                ui.horizontal_wrapped(|ui| {
                    ui.spacing_mut().item_spacing.x = 4.0;
                    let (text, ok) = status;
                    dot(ui, if ok { GOOD } else { FAINT });
                    ui.label(RichText::new(text).color(if ok { GOOD } else { WEAK }));
                    if show_codes {
                        let codes = match codes.and_then(|c| c.split(':').next()) {
                            None => "no codes".to_string(),
                            Some("1") => "1 code".to_string(),
                            Some(n) => format!("{n} codes"),
                        };
                        ui.label(RichText::new(format!("·  {codes}")).small().color(WEAK));
                    }
                });
            });
        });
    });
}

fn empty_seat_card(ui: &mut egui::Ui, ports: Ports, seat: u8) {
    egui::Frame::new()
        .stroke(Stroke::new(1.0, EDGE))
        .corner_radius(ROUND_PANEL)
        .inner_margin(PANEL_PAD)
        .show(ui, |ui| {
            ui.set_width(ui.available_width());
            ui.horizontal(|ui| {
                seat_badge(ui, ports, false);
                ui.add_space(4.0);
                ui.vertical(|ui| {
                    ui.spacing_mut().item_spacing.y = 0.0;
                    ui.spacing_mut().interact_size.y = 22.0;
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
                                RichText::new("Waiting for partner…").small().color(WEAK),
                            )
                            .wrap(),
                        );
                    });
                });
            });
        });
}
