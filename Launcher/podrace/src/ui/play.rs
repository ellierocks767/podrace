//! The Play page outside a room.

use super::*;

impl App {
    /// What Linux needs for the PC game: checked once, and again when `pc_linux` is cleared.
    pub(super) fn linux_report(&mut self) -> Option<pc_linux::SetupReport> {
        if pc::WINE && self.pc_linux.is_none() {
            self.pc_linux = Some(pc_linux::Monitor::start(
                self.dirs.data.clone(),
                self.settings.pc_game.is_none(),
                self.wake.clone(),
            ));
        }
        self.pc_linux.as_ref().map(|m| m.report())
    }

    pub(super) fn play_page(&mut self, ui: &mut egui::Ui) {
        if self.lobby.is_some() {
            self.lobby_view(ui);
            return;
        }

        let pc = self.settings.play_pc;
        let mode = if pc { RoomMode::Pc } else { RoomMode::GameCube };
        let report = if pc { self.linux_report() } else { None };
        let pc_running = self.pc_running(ui.ctx());
        let busy = if self.playback.is_some() || self.pc_playback.is_some() {
            Some("Close the replay first.")
        } else if self.solo.is_some() {
            Some("Stop your solo run first.")
        } else if self.pc_starting || pc_running {
            Some("Close the PC game first.")
        } else {
            None
        };
        let game = self.check_game(report.as_ref());
        let named = !self.settings.name.trim().is_empty();
        let complete = named && game.ready;
        let edit_id = ui.make_persistent_id(("change_setup", pc));
        let editing = ui.data(|d| d.get_temp::<bool>(edit_id).unwrap_or(false));
        let setup_first = !complete || editing;
        let room = busy.or(match (named, game.ready) {
            (false, false) => Some("Set up your name and game first."),
            (false, true) => Some("Enter your name first."),
            (true, false) => Some(game.hint),
            (true, true) => None,
        });
        let solo = busy.or_else(|| {
            if !game.ready {
                Some(game.hint)
            } else if !pc && self.dolphin_open(ui.ctx()) {
                Some("Close Podrace Dolphin first.")
            } else {
                None
            }
        });

        egui::ScrollArea::vertical()
            .auto_shrink([false, false])
            .show(ui, |ui| {
                page_body(ui, |ui| {
                    let copy = if pc { "PC, Japanese 1.0" } else { "GameCube, USA" };
                    // The logo already names the game.
                    let subtitle = if crate::game_art::get(ui.ctx()).is_some() {
                        copy.to_owned()
                    } else {
                        format!("LEGO Star Wars: The Video Game  ·  {copy}")
                    };
                    logo_band(ui, "Play", &subtitle);
                    self.banners(ui);
                    if let Some(report) = report.as_ref().filter(|r| pc::WINE && r.ready) {
                        if linux_setup_banners(ui, report) {
                            self.pc_linux = None;
                        }
                    }
                    if setup_first {
                        self.setup_card(ui, &game, report.as_ref(), complete, edit_id);
                    }
                    panel_columns(ui, |cols| {
                        self.host_card(&mut cols[0], mode, room);
                        self.join_card(&mut cols[1], mode, room);
                    });
                    self.solo_card(ui, mode, solo);
                    if !setup_first {
                        ui.horizontal(|ui| {
                            ui.label(RichText::new("Your setup").strong());
                            ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                                if ui.link("Change").clicked() {
                                    ui.data_mut(|d| d.insert_temp(edit_id, true));
                                }
                                ui.with_layout(Layout::left_to_right(Align::Center), |ui| {
                                    let summary = format!(
                                        "{}  ·  {}  ·  {}",
                                        self.settings.name.trim(),
                                        game.file,
                                        game.status
                                    );
                                    ui.add(
                                        egui::Label::new(RichText::new(summary).color(WEAK))
                                            .truncate(),
                                    )
                                    .on_hover_text(&game.path);
                                });
                            });
                        });
                    }
                    if self.settings.server() != DEFAULT_SERVER {
                        ui.horizontal_wrapped(|ui| {
                            ui.label(
                                RichText::new(format!("Room server: {}", self.settings.server()))
                                    .color(WEAK),
                            );
                            if ui.link("Change").clicked() {
                                self.page = Page::Settings;
                            }
                        });
                    }
                    if pc && pc::WINE && !pc::prefix_ready(&pc::prefix(&self.dirs.data)) {
                        ui.label(
                            RichText::new("Podrace sets up its own Wine prefix on the first launch.")
                                .small()
                                .color(WEAK),
                        );
                    }
                });
            });
    }

    fn host_card(&mut self, ui: &mut egui::Ui, mode: RoomMode, blocked: Option<&str>) {
        card(ui, |ui| {
            ui.set_width(ui.available_width());
            ui.spacing_mut().item_spacing.y = 8.0;
            ui.horizontal(|ui| {
                heading(ui, "Host a room");
                if !self.host_here {
                    ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                        let more = egui::Button::new(RichText::new("More…").color(WEAK)).frame(false);
                        egui::containers::menu::MenuButton::from_button(more).ui(ui, |ui| {
                            host_here(ui, &mut self.host_here, self.settings.host_port);
                        });
                    });
                }
            });
            ui.label(
                RichText::new(blocked.unwrap_or("Share a code with your partner.")).color(WEAK),
            );
            if ui
                .add_enabled_ui(blocked.is_none(), |ui| {
                    ui.add_sized(
                        [ui.available_width(), 44.0],
                        big_button("Open a room", blocked.is_none()),
                    )
                })
                .inner
                .clicked()
            {
                self.connect(mode, None);
            }
            if self.host_here {
                host_here(ui, &mut self.host_here, self.settings.host_port);
            }
        });
    }

    fn join_card(&mut self, ui: &mut egui::Ui, mode: RoomMode, blocked: Option<&str>) {
        card(ui, |ui| {
            ui.set_width(ui.available_width());
            ui.spacing_mut().item_spacing.y = 8.0;
            ui.horizontal(|ui| {
                heading(ui, "Join a room");
            });
            ui.label(
                RichText::new(blocked.unwrap_or("Enter your partner's room code.")).color(WEAK),
            );
            ui.horizontal(|ui| {
                let width = ui.available_width() - 90.0;
                let edit = ui.add(
                    egui::TextEdit::singleline(&mut self.join_code)
                        .hint_text("ABCD")
                        .char_limit(9)
                        .font(display(26.0))
                        .align(Align2::CENTER_CENTER)
                        .margin(Margin::symmetric(8, 6))
                        .desired_width(width),
                );
                if edit.changed() {
                    self.join_code.make_ascii_uppercase();
                }
                let enter = edit.lost_focus() && ui.input(|i| i.key_pressed(egui::Key::Enter));
                let join = ui.add_enabled(
                    blocked.is_none(),
                    big_button("Join", false).min_size(Vec2::new(80.0, 44.0)),
                );
                if blocked.is_none() && (join.clicked() || enter) {
                    match normalize_code(&self.join_code) {
                        Some(code) => self.connect(mode, Some(code)),
                        None => self.error = Some("A room code is four letters.".into()),
                    }
                }
            });
            ui.add(
                egui::Label::new(
                    RichText::new(
                        "Only join people you trust. Your computers connect directly, so your partner \
                         can see your IP address, and the host's game can change yours.",
                    )
                    .small()
                    .color(WEAK),
                )
                .wrap(),
            );
        });
    }

    fn solo_card(&mut self, ui: &mut egui::Ui, mode: RoomMode, blocked: Option<&str>) {
        let pc = mode == RoomMode::Pc;
        card(ui, |ui| {
            ui.set_width(ui.available_width());
            ui.spacing_mut().item_spacing.y = 5.0;
            ui.horizontal(|ui| {
                let width = ui.available_width() - 146.0;
                ui.vertical(|ui| {
                    ui.set_width(width);
                    heading(ui, "Play solo");
                    let description = if let Some(solo) = self.solo.as_ref().filter(|_| !pc) {
                        match solo.status.as_str() {
                            "preparing" => format!("Preparing shaders {}", solo.detail),
                            _ => "Close the game or press Stop to end the run.".into(),
                        }
                    } else if pc && self.pc_starting {
                        "Starting the PC game…".into()
                    } else if pc && self.pc_game.is_some() {
                        "Close the game to end the run.".into()
                    } else if let Some(why) = blocked {
                        why.into()
                    } else if pc {
                        "Play locally with your own saves.".into()
                    } else {
                        "No added input delay. A second player can join on port 2.".into()
                    };
                    ui.add(egui::Label::new(RichText::new(description).color(WEAK)).wrap());
                });
                ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                    if let Some(run) = self.solo.as_ref().filter(|_| !pc) {
                        if ui
                            .add_enabled(
                                !run.stopping,
                                big_button("Stop", false).min_size(Vec2::new(110.0, 44.0)),
                            )
                            .clicked()
                        {
                            self.stop_solo();
                        }
                    } else {
                        let label = if pc && self.pc_starting {
                            "Starting…"
                        } else if pc && self.pc_game.is_some() {
                            "Playing"
                        } else {
                            "Start"
                        };
                        if ui
                            .add_enabled(
                                blocked.is_none(),
                                big_button(label, false).min_size(Vec2::new(110.0, 44.0)),
                            )
                            .clicked()
                        {
                            if pc {
                                self.start_pc()
                            } else {
                                self.start_solo()
                            }
                        }
                        if pc && self.pc_starting {
                            ui.spinner();
                        }
                    }
                });
            });
            ui.separator();
            ui.add_enabled_ui(
                self.solo.is_none()
                    && !self.pc_starting
                    && self.pc_game.is_none()
                    && self.playback.is_none()
                    && self.pc_playback.is_none(),
                |ui| {
                    self.run_options(ui);
                },
            );
            if pc {
                restart_tip(ui, false);
            }
        });
    }

    fn check_game(&mut self, report: Option<&pc_linux::SetupReport>) -> GameCheck {
        let pc = self.settings.play_pc;
        let path = if pc {
            &self.settings.pc_game
        } else {
            &self.settings.disc
        };
        let mut game = GameCheck {
            file: path
                .as_deref()
                .and_then(|p| p.file_name())
                .map(|s| s.to_string_lossy().into_owned())
                .unwrap_or_default(),
            path: path
                .as_ref()
                .map(|p| p.display().to_string())
                .unwrap_or_default(),
            file_ok: false,
            ready: false,
            hint: if pc {
                "Choose a game folder first."
            } else {
                "Choose a disc image first."
            },
            status: String::new(),
            error: None,
        };
        if pc {
            let prefix = pc::prefix(&self.dirs.data);
            match self.pc_install() {
                None => return game,
                Some(Err(why)) => {
                    game.status = if matches!(why, pc::InstallError::Unsupported(_)) {
                        "Not the Japanese release".into()
                    } else {
                        "Can't use this folder".into()
                    };
                    game.error = Some(why.to_string());
                    game.hint = "Check your game folder.";
                    return game;
                }
                Some(Ok(install)) => {
                    game.file_ok = true;
                    game.status = "Japanese 1.0".into();
                    // launch_blocker also runs Wine and rotates logs. Keep those for launch.
                    let runner = match pc::find_runner() {
                        Ok(path) => path,
                        Err(why) => {
                            game.error = Some(why);
                            game.hint = "Podrace PC files are missing.";
                            return game;
                        }
                    };
                    if pc::WINE
                        && runner
                            .extension()
                            .is_some_and(|e| e.eq_ignore_ascii_case("exe"))
                        && (report.is_some_and(|r| r.blocker.is_some())
                            || pc_linux::prefix_holds_install(&prefix, &install.root))
                    {
                        game.hint = "Check your Wine setup.";
                        if report.is_none_or(|r| r.blocker.is_none()) {
                            game.error = Some("The game is inside Podrace's Wine prefix. Choose a separate folder or set PODRACE_WINEPREFIX.".into());
                        }
                        return game;
                    }
                }
            }
        } else {
            match &self.disc_id {
                None if self.settings.disc.is_none() => return game,
                None => {
                    game.status = "Can't read this disc".into();
                    game.hint = "Choose a readable disc image.";
                    return game;
                }
                Some(id) if id.game != disc::LSW1 => {
                    game.status = format!("{} isn't LSW1 (USA)", id.game);
                    game.hint = "Choose the USA disc image.";
                    return game;
                }
                Some(id) => game.status = format!("{} · rev {}", id.game, id.revision),
            }
            game.file_ok = true;
            if let Err(why) = self.ready_to_play() {
                game.error = Some(why);
                game.hint = "Set the emulator in Settings.";
                return game;
            }
        }
        game.ready = true;
        game
    }

    fn setup_card(
        &mut self,
        ui: &mut egui::Ui,
        game: &GameCheck,
        report: Option<&pc_linux::SetupReport>,
        complete: bool,
        edit_id: egui::Id,
    ) {
        let pc = self.settings.play_pc;
        card(ui, |ui| {
            ui.set_width(ui.available_width());
            ui.spacing_mut().item_spacing.y = 8.0;
            ui.horizontal_wrapped(|ui| {
                heading(ui, "Your setup");
                if complete {
                    if ui.button("Done").clicked() {
                        ui.data_mut(|d| d.remove::<bool>(edit_id));
                    }
                } else {
                    ui.label(
                        RichText::new("A name is optional for solo runs.").color(WEAK),
                    );
                }
            });
            ui.horizontal(|ui| {
                setup_label(ui, "Your name");
                let name = ui.add(
                    egui::TextEdit::singleline(&mut self.settings.name)
                        .hint_text("What your partner sees")
                        .id(edit_id.with("name"))
                        .desired_width(ui.available_width().min(260.0))
                        .char_limit(24),
                );
                // Don't fold the form away after typing the first letter.
                if !game.ready || name.has_focus() {
                    ui.data_mut(|d| d.insert_temp(edit_id, game.ready));
                }
            });
            let found = report.map(|r| r.installs.as_slice()).unwrap_or(&[]);
            ui.horizontal(|ui| {
                let label = if pc { "Game folder" } else { "Disc image" };
                setup_label(ui, label);
                let browse = egui::Button::new(RichText::new("Browse…").color(if game.file_ok {
                    TEXT
                } else {
                    INK
                }));
                let browse = if game.file_ok {
                    browse
                } else {
                    browse.fill(ACCENT)
                };
                if ui.add(browse).clicked() {
                    if pc {
                        let mut dialog = rfd::FileDialog::new()
                            .set_title(format!("The folder with {}", pc::EXE_NAME));
                        if pc::WINE {
                            if let Some(dir) =
                                pc_linux::browse_start_dir(self.settings.pc_game.as_deref(), found)
                            {
                                dialog = dialog.set_directory(dir);
                            }
                        }
                        if let Some(dir) = dialog.pick_folder() {
                            self.settings.pc_game = Some(dir);
                            self.pc_check = None;
                            crate::game_art::reload(ui.ctx());
                        }
                    } else if let Some(path) = rfd::FileDialog::new()
                        .add_filter("GameCube disc", &["iso", "gcm", "rvz", "wia", "ciso"])
                        .pick_file()
                    {
                        self.disc_id = disc::read_id(&path);
                        self.settings.disc = Some(path);
                        crate::game_art::reload(ui.ctx());
                    }
                }
                let text = if game.path.is_empty() {
                    if pc {
                        "Japanese 1.0 without SecuROM"
                    } else {
                        "USA · ISO, RVZ, GCM, WIA or CISO"
                    }
                } else {
                    &game.path
                };
                ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                    if !game.status.is_empty() {
                        status_text(ui, &game.status, if game.file_ok { GOOD } else { BAD });
                    }
                    ui.with_layout(Layout::left_to_right(Align::Center), |ui| {
                        ui.add(egui::Label::new(RichText::new(text).color(WEAK)).truncate())
                            .on_hover_text(text);
                    });
                });
            });
            if let Some(why) = &game.error {
                ui.add(egui::Label::new(RichText::new(why).color(BAD)).wrap());
            }
            if pc && self.settings.pc_game.is_none() {
                for path in found {
                    ui.horizontal(|ui| {
                        if ui
                            .button(if found.len() == 1 {
                                "Use found install"
                            } else {
                                "Use"
                            })
                            .clicked()
                        {
                            self.settings.pc_game = Some(path.clone());
                            self.pc_check = None;
                        }
                        ui.add(egui::Label::new(pc_linux::shorten_home(path)).truncate())
                            .on_hover_text(path.display().to_string());
                    });
                }
            }
        });
    }
}

struct GameCheck {
    file: String,
    path: String,
    file_ok: bool,
    ready: bool,
    hint: &'static str,
    status: String,
    error: Option<String>,
}

fn setup_label(ui: &mut egui::Ui, text: &str) {
    ui.scope(|ui| {
        ui.set_width(94.0);
        ui.label(RichText::new(text).color(WEAK));
    });
}

fn host_here(ui: &mut egui::Ui, enabled: &mut bool, port: u16) {
    ui.checkbox(enabled, "Host on this computer").on_hover_text(format!(
        "Your partner enters your address as their room server. TCP port {port} must be open to them over the same network, a VPN like Tailscale or port forwarding."
    ));
    if *enabled && port != podrace_proto::DEFAULT_PORT {
        ui.label(RichText::new(format!("Port {port}")).color(WEAK));
    }
}

pub(super) fn restart_tip(ui: &mut egui::Ui, room: bool) {
    let tip = if room {
        "Ctrl+Shift+R restarts the game for both of you, from the host's saves."
    } else {
        "Ctrl+Shift+R restarts the game."
    };
    ui.add(
        egui::Label::new(
            RichText::new(tip).color(WEAK),
        )
        .wrap(),
    );
}
