//! The Settings page.

use super::*;

impl App {
    pub(super) fn settings_page(&mut self, ui: &mut egui::Ui) {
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

    pub(super) fn export_logs(&mut self) {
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
}

/// Settings → Updates.
pub(super) fn updates_card(ui: &mut egui::Ui, s: &mut settings::Settings, install: &update::Install) {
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

pub(super) fn settings_card(ui: &mut egui::Ui, title: &str, id: &str, add: impl FnOnce(&mut egui::Ui)) {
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

pub(super) fn network_settings_card(ui: &mut egui::Ui, s: &mut settings::Settings) {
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
