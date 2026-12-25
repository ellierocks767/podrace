//! The Play page outside a room.

use super::*;

impl App {
    pub(super) fn play_page(&mut self, ui: &mut egui::Ui) {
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

    pub(super) fn home_view(&mut self, ui: &mut egui::Ui) {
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

    pub(super) fn host_card(&mut self, ui: &mut egui::Ui, mode: RoomMode) {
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

    pub(super) fn join_card(&mut self, ui: &mut egui::Ui, mode: RoomMode) {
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

    pub(super) fn solo_card(&mut self, ui: &mut egui::Ui) {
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

    pub(super) fn setup_card(&mut self, ui: &mut egui::Ui) {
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
}

/// What a replay's game is doing, in words.
pub(super) enum SoloAction {
    None,
    Start,
    Stop,
}

pub(super) fn solo_run_options(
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

pub(super) fn solo_card_view(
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

pub(super) fn solo_status(solo: &crate::Solo) -> String {
    match solo.status.as_str() {
        "preparing" => format!("Preparing shaders {}", solo.detail),
        _ => "The game is running. Close its window or press Stop to end the run.".to_string(),
    }
}
