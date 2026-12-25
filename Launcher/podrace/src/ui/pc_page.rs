//! The Play page for the PC release.

use super::*;

impl App {
    pub(super) fn pc_page(&mut self, ui: &mut egui::Ui) {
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
}

/// How this player's PC game is shown. `saved` names the size from the game's own options.
pub(super) fn pc_display_options(ui: &mut egui::Ui, s: &mut settings::Settings, saved: &str) {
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
pub(super) fn pc_room_options(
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
