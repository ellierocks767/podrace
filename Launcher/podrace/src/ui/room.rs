//! The room both players sit in before a run.

use super::*;

impl App {
    pub(super) fn lobby_view(&mut self, ui: &mut egui::Ui) {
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
}

/// A lobby seat: seat number, name, ready, codes.
pub(super) type Seat = (u8, String, bool, Option<String>);

/// Shared room settings shown in the room action card. When `synced`, only the host can change
/// them (guest sees them greyed out with the host's live values) and the host's Gecko codes apply
/// automatically to both players. Returns true if the host clicked "Manage" on Gecko codes.
#[allow(clippy::too_many_arguments)]
pub(super) fn room_run_options(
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

/// A seat's number in the game's font on a disc of its player color, as the game marks P1 and P2;
/// dimmed for an empty seat.
/// The controller ports a room card's player plays.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub(super) enum Ports {
    /// One port, from 0.
    One(u8),
    /// Spectator mode's host: ports 1 and 2.
    Both,
    /// Spectator mode's guest: none.
    Watching,
}

pub(super) fn seat_badge(ui: &mut egui::Ui, ports: Ports, taken: bool) {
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
pub(super) fn player_card(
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

pub(super) fn empty_seat_card(ui: &mut egui::Ui, ports: Ports, seat: u8) {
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
