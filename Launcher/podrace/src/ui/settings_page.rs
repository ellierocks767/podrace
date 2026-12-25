//! The Settings page.

use super::pc_display::pc_display_options;
use super::*;
use settings::Settings;

pub(super) fn advanced_id(pc: bool) -> egui::Id {
    egui::Id::unique(("advanced_settings", pc))
}

impl App {
    pub(super) fn settings_page(&mut self, ui: &mut egui::Ui) {
        let pc = self.settings.play_pc;
        egui::ScrollArea::vertical().id_salt(("settings", pc)).auto_shrink([false, false]).show(ui, |ui| {
            page_body(ui, |ui| {
                page_header(
                    ui,
                    "Settings",
                    "Changes apply from the next run.",
                    [Face::Anakin, Face::JarJar],
                );
                self.banners(ui);
                panel(ui, |ui| {
                    if pc {
                        self.pc_display_section(ui);
                    } else {
                        gamecube_settings(ui, &mut self.settings);
                    }
                    network_settings(ui, &mut self.settings);
                    updates_section(ui, &mut self.settings, &self.install);
                    self.help_section(ui);
                    self.advanced_section(ui);
                });
            });
        });
    }

    fn help_section(&mut self, ui: &mut egui::Ui) {
        section(ui, |ui| {
            heading(ui, "Help and logs");
            ui.columns(2, |cols| {
                if cols[0].horizontal(|ui| ui.button("Export logs…")).inner.on_hover_text(
                    "Save a zip for a bug report with recent logs, packet counts, versions and settings. Your TURN login is left out.",
                ).clicked() {
                    self.export_logs();
                }
                if !self.settings.play_pc && crate::shaders::SHARED {
                    let s = &mut self.settings;
                    let mut on = s.share_shaders == Some(true);
                    if setting_switch(&mut cols[1], "Share shaders", &mut on,
                        "After a run, send the list of shaders your game compiled, without names, saves or inputs. You get the shared shaders before each run either way.",
                    ).changed() {
                        s.share_shaders = Some(on);
                    }
                }
            });
        });
    }

    fn advanced_section(&mut self, ui: &mut egui::Ui) {
        let pc = self.settings.play_pc;
        section(ui, |ui| {
            let changed = advanced_changes(&self.settings);
            let mut state = egui::collapsing_header::CollapsingState::load_with_default_open(
                ui.ctx(),
                advanced_id(pc),
                false,
            );
            ui.horizontal(|ui| {
                state.show_toggle_button(ui, egui::collapsing_header::paint_default_icon);
                let header = ui.horizontal(|ui| {
                    heading(ui, "Advanced");
                    if changed > 0 {
                        status_text(ui, &format!("{changed} changed"), WEAK);
                    }
                    ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                        let note = if pc { "Network port" } else { "Graphics, network and emulator" };
                        ui.label(RichText::new(note).small().color(WEAK));
                    });
                });
                if header
                    .response
                    .interact(Sense::click())
                    .on_hover_cursor(egui::CursorIcon::PointingHand)
                    .clicked()
                {
                    state.toggle(ui);
                }
            });
            state.show_body_unindented(ui, |ui| {
                if !pc {
                    advanced_graphics(ui, &mut self.settings);
                }
                advanced_network(ui, &mut self.settings);
                if !pc {
                    self.emulator_settings(ui);
                }
            });
        });
    }

    fn pc_display_section(&mut self, ui: &mut egui::Ui) {
        let running = self.pc_running(ui.ctx())
            || self.pc_starting
            || self.pc_playback.is_some()
            || self.run.as_ref().is_some_and(|r| r.mode == RoomMode::Pc);
        let guest = self.lobby.as_ref().is_some_and(|l| l.seat != 0);
        section(ui, |ui| {
            heading(ui, "Display");
            if running {
                banner_fixed(ui, "Close the game or replay to change these.", ACCENT);
            }
            ui.add_enabled_ui(!running, |ui| {
                pc_display_options(
                    ui,
                    &mut self.settings,
                    if guest { "Same as the host's game" } else { "Game default" },
                );
            });
            if pc::WINE && pc::prefix_ready(&pc::prefix(&self.dirs.data)) {
                if let Some(ver) = self.linux_report().and_then(|r| r.wine_version) {
                    ui.label(
                        RichText::new(format!("Podrace runs the game in its own Wine prefix ({ver})."))
                            .small()
                            .color(WEAK),
                    );
                }
            }
        });
    }

    fn emulator_settings(&mut self, ui: &mut egui::Ui) {
        let open = self.dolphin_open(ui.ctx());
        // Dolphin shares the emulator data with a GameCube run.
        let busy = self.run.as_ref().is_some_and(|r| r.mode == RoomMode::GameCube)
            || self.solo.is_some()
            || self.playback.is_some()
            || self.lobby.as_ref().is_some_and(|l| l.mode == RoomMode::GameCube && l.ready);
        ui.add_space(GROUP_GAP);
        heading(ui, "Emulator");
        let mut launch = false;
        let s = &mut self.settings;
        let width = ui.available_width() - FORM_LABEL - FORM_GAP;
        form(ui, "emulator", |ui| {
            row_top(ui, "Emulator path", |ui| {
                ui.set_width(width);
                let found = game::find_emulator(s);
                let path =
                    found.as_ref().map(|p| p.display().to_string()).unwrap_or_else(|| "Not found".into());
                ui.add(
                    egui::Label::new(RichText::new(path).color(if found.is_some() { TEXT } else { BAD }))
                        .wrap(),
                )
                .on_hover_text("Podrace looks beside the launcher unless you choose a different emulator.");
                ui.horizontal_wrapped(|ui| {
                    if ui.button("Choose…").clicked() {
                        if let Some(path) = rfd::FileDialog::new().pick_file() {
                            s.emulator = Some(path);
                        }
                    }
                    if s.emulator.is_some() && ui.button("Find automatically").clicked() {
                        s.emulator = None;
                    }
                });
            });
            row(ui, "Debug logs", |ui| {
                ui.checkbox(&mut s.debug_logs, "").on_hover_text(
                    "Log the JIT, warm-up, CPU and connection in detail from the next game. Leave off for runs.",
                );
            });
            row(ui, "Folders", |ui| {
                if ui
                    .button("Emulator data")
                    .on_hover_text("Open the folder with saves and emulator settings.")
                    .clicked()
                {
                    open_path(&self.dirs.user);
                }
                if ui.button("Logs").on_hover_text("Open the emulator logs folder.").clicked() {
                    open_path(&self.dirs.user.join("Logs"));
                }
            });
            row(ui, "Dolphin", |ui| {
                let text = if open { "Podrace Dolphin is open" } else { "Open Podrace Dolphin" };
                launch = ui.add_enabled(!open && !busy, egui::Button::new(text))
                    .on_hover_text("Open Dolphin with Podrace's settings and data. Use the launcher to change options it controls.")
                    .on_disabled_hover_text("Close Dolphin or finish your run and make sure you aren't ready in a room.")
                    .clicked();
            });
        });
        if launch {
            self.open_dolphin();
        }
    }

    pub(super) fn export_logs(&mut self) {
        let Some(path) =
            rfd::FileDialog::new().set_file_name("podrace-logs.zip").add_filter("Zip", &["zip"]).save_file()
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

pub(super) fn setting_switch(ui: &mut egui::Ui, label: &str, on: &mut bool, help: &str) -> egui::Response {
    ui.checkbox(on, label).on_hover_text(help)
}

/// How far down a checkbox sits to line up with the menu of a `choice` beside it.
pub(super) const CHOICE_LABEL: f32 = 25.0;

pub(super) fn choice<T: PartialEq>(
    ui: &mut egui::Ui,
    label: &str,
    value: &mut T,
    options: impl IntoIterator<Item = (T, String)>,
    help: &str,
) {
    let options: Vec<_> = options.into_iter().collect();
    let name = options.iter().find(|(v, _)| v == value).map_or("Custom", |(_, name)| name);
    ui.label(RichText::new(label).color(WEAK)).on_hover_text(help);
    ui.add_space(-6.0);
    egui::ComboBox::from_id_salt(label)
        .selected_text(name)
        .width(ui.available_width())
        .show_ui(ui, |ui| {
            for (v, text) in options {
                ui.selectable_value(value, v, text);
            }
        })
        .response
        .on_hover_text(help);
}

fn gamecube_settings(ui: &mut egui::Ui, s: &mut Settings) {
    section(ui, |ui| {
        heading(ui, "Display");
        ui.columns(2, |cols| {
            choice(
                &mut cols[0],
                "Graphics backend",
                &mut s.backend,
                settings::backends().iter().map(|(id, name)| (id.to_string(), name.to_string())),
                "Which graphics API the emulator uses. Try another if the picture glitches.",
            );
            choice(
                &mut cols[1],
                "Internal resolution",
                &mut s.resolution,
                (1..=6u8).map(|n| (n, format!("{n}×  ({}p)", 480 * u32::from(n)))),
                "1× is the original 640 × 480. Higher resolutions look sharper and use more GPU power.",
            );
            choice(
                &mut cols[0],
                "Aspect ratio",
                &mut s.aspect,
                [
                    (0, "Auto".into()),
                    (1, "Force 16:9".into()),
                    (2, "Force 4:3".into()),
                    (3, "Stretch to window".into()),
                ],
                "Keep the game's aspect ratio, force a shape or fill the window.",
            );
            choice(
                &mut cols[1],
                "Anti-aliasing",
                &mut s.msaa,
                [(1, "Off".into()), (2, "2× MSAA".into()), (4, "4× MSAA".into()), (8, "8× MSAA".into())],
                "Smooth jagged edges. More samples take more GPU power.",
            );
            choice(
                &mut cols[0],
                "Texture filtering",
                &mut s.anisotropy,
                [
                    (-1, "Game default".into()),
                    (1, "2× anisotropic".into()),
                    (2, "4× anisotropic".into()),
                    (3, "8× anisotropic".into()),
                    (4, "16× anisotropic".into()),
                ],
                "Anisotropic filtering keeps surfaces sharp when seen at an angle.",
            );
            cols[1].add_space(CHOICE_LABEL);
            setting_switch(
                &mut cols[1],
                "Fullscreen",
                &mut s.fullscreen,
                if cfg!(windows) {
                    "Start in fullscreen. Alt+Enter or F11 switches while playing."
                } else {
                    "Start in fullscreen. Alt+Enter switches while playing."
                },
            );
        });
    });
    section(ui, |ui| {
        heading(ui, "On screen");
        ui.columns(2, |cols| {
            choice(&mut cols[0], "Connection stats", &mut s.link_stats,
                [("off".into(), "Off".into()), ("ping".into(), "Ping".into()), ("full".into(), "Ping, delay and rollbacks".into())],
                "Top left in co-op. Show round-trip ping alone or add the direct or TURN route, input delay and rollbacks per second.");
            choice(&mut cols[1], "Frame meter", &mut s.perf,
                [("off".into(), "Off".into()), ("fps".into(), "FPS and frame time".into()), ("detailed".into(), "FPS, frame time and graph".into())],
                "Top left. Show FPS and the longest frame time in milliseconds, optionally with a two-second graph.");
            setting_switch(&mut cols[0], "Player names", &mut s.nametags,
                "Show each name over the character in that player's color. The host chooses for both players in a room.");
            setting_switch(&mut cols[1], "On-screen messages", &mut s.osd,
                "Show emulator messages over the game, including connection status.");
        });
    });
    section(ui, |ui| {
        heading(ui, "Sound and input");
        ui.columns(2, |cols| {
            let ui = &mut cols[0];
            ui.label(RichText::new("Volume").color(WEAK));
            ui.add_space(-6.0);
            ui.spacing_mut().slider_width = ui.available_width() - 88.0;
            ui.add(egui::Slider::new(&mut s.volume, 0..=100).suffix("%"))
                .on_hover_text("Slide to zero to mute.");
            setting_switch(
                &mut cols[1],
                "Background input",
                &mut s.background_input,
                "Keep reading the controller while another window, like your stream or chat, is in front.",
            );
            cols[1].add_space(-8.0);
            cols[1].horizontal(|ui| {
                // Under the checkbox's label.
                ui.spacing_mut().interact_size.y = 16.0;
                ui.add_space(ui.spacing().icon_width + ui.spacing().icon_spacing);
                ui.spacing_mut().item_spacing.x = 0.0;
                ui.label(RichText::new("Keep playing when you switch windows.").small().color(WEAK));
            });
        });
    });
}

pub(super) fn network_settings(ui: &mut egui::Ui, s: &mut Settings) {
    section(ui, |ui| {
        heading(ui, "Network");
        ui.horizontal(|ui| {
            ui.label(RichText::new("Room server").color(WEAK));
            ui.add(egui::TextEdit::singleline(&mut s.server)
                .hint_text(DEFAULT_SERVER).desired_width(ui.available_width()))
                .on_hover_text("Leave blank for Podrace's free server or enter an address like podrace.example.org or 203.0.113.5.");
        });
    });
}

pub(super) fn updates_section(ui: &mut egui::Ui, s: &mut Settings, install: &update::Install) {
    section(ui, |ui| {
        heading(ui, "Updates");
        ui.columns(2, |cols| {
            setting_switch(&mut cols[0], "Check for updates", &mut s.check_updates,
                "Check GitHub and download updates when Podrace opens. Install them when you restart or close Podrace.");
            cols[1].add_enabled_ui(s.check_updates, |ui| {
                setting_switch(ui, "Beta releases", &mut s.beta_updates,
                    "Get new builds before the stable release. Both players need the same co-op version. Turning this off keeps your beta until a newer stable release is out.");
            });
        });
        if let update::Install::Manual(why) = install {
            ui.label(RichText::new(format!("This copy only links new releases: {why}.")).small().color(WEAK));
        }
    });
}

fn advanced_changes(s: &Settings) -> usize {
    let d = Settings::default();
    let shared = [s.host_port != d.host_port];
    // The PC version connects by itself, without these servers.
    let gc = [
        s.stun != d.stun,
        s.turn != d.turn,
        s.turn_user != d.turn_user,
        s.turn_pass != d.turn_pass,
        s.shader_mode != d.shader_mode,
        s.gpu_texture_decoding != d.gpu_texture_decoding,
        s.cpu_cull != d.cpu_cull,
        s.backend_multithreading != d.backend_multithreading,
        s.emulator != d.emulator,
        s.debug_logs != d.debug_logs,
    ];
    shared.into_iter().chain(gc.into_iter().filter(|_| !s.play_pc)).filter(|&changed| changed).count()
}

const FORM_LABEL: f32 = 180.0;
const FORM_GAP: f32 = 16.0;
/// Extra room above each group in Advanced, so its heading belongs to the rows below.
const GROUP_GAP: f32 = 8.0;

fn form(ui: &mut egui::Ui, id: &str, add: impl FnOnce(&mut egui::Ui)) {
    egui::Grid::new(id).num_columns(2).min_col_width(FORM_LABEL).spacing([FORM_GAP, 10.0]).show(ui, add);
}

fn advanced_graphics(ui: &mut egui::Ui, s: &mut Settings) {
    heading(ui, "Graphics");
    form(ui, "graphics", |ui| {
        row(ui, "Shader mode", |ui| {
            combo(ui, "shader_mode", &mut s.shader_mode, vec![
                ("async_uber".into(), "Hybrid ubershaders".into()),
                ("async_skip".into(), "Skip drawing".into()),
            ]).on_hover_text("Hybrid ubershaders are recommended. Skip drawing is lighter on slow GPUs but can hide objects while shaders compile.");
        });
        row(ui, "GPU texture decoding", |ui| {
            ui.checkbox(&mut s.gpu_texture_decoding, "")
                .on_hover_text("Decode GameCube textures on the graphics card instead of the CPU.");
        });
        row(ui, "CPU culling", |ui| {
            ui.checkbox(&mut s.cpu_cull, "")
                .on_hover_text("Skip off-screen draws before sending them to the graphics card.");
        });
        row(ui, "Backend multithreading", |ui| {
            ui.checkbox(&mut s.backend_multithreading, "")
                .on_hover_text("Record graphics commands on a worker thread with Vulkan or Direct3D 12.");
        });
    });
}

fn advanced_network(ui: &mut egui::Ui, s: &mut Settings) {
    ui.add_space(GROUP_GAP);
    heading(ui, "Connection");
    let width = ui.available_width() - FORM_LABEL - FORM_GAP;
    form(ui, "connection", |ui| {
        row(ui, "Hosting port", |ui| {
            ui.add(egui::DragValue::new(&mut s.host_port).range(1024..=65535))
                .on_hover_text("The port for rooms hosted on this computer.");
        });
        if s.play_pc {
            return;
        }
        for (label, value, help, password) in [
            ("STUN server", &mut s.stun, "The server that helps your partner reach you directly.", false),
            (
                "TURN relay",
                &mut s.turn,
                "Optional relay for connections that can't go direct. Enter host:port.",
                false,
            ),
            ("TURN user", &mut s.turn_user, "Username for your TURN relay.", false),
            ("TURN password", &mut s.turn_pass, "Password for your TURN relay.", true),
        ] {
            row(ui, label, |ui| {
                ui.add(egui::TextEdit::singleline(value).password(password).desired_width(width - 12.0))
                    .on_hover_text(help);
            });
        }
    });
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::ui::tests::rendered_text;

    #[test]
    fn advanced_counts_only_changes_for_this_game() {
        let mut s = Settings::default();
        assert_eq!(advanced_changes(&s), 0);
        s.server = "example.org".into();
        s.debug_logs = true;
        s.cpu_cull = !s.cpu_cull;
        s.turn_pass = "example".into();
        assert_eq!(advanced_changes(&s), 3);
        s.play_pc = true;
        assert_eq!(advanced_changes(&s), 0);
        s.host_port += 1;
        assert_eq!(advanced_changes(&s), 1);
    }

    #[test]
    fn settings_follow_the_game_and_keep_run_options_out() {
        let dir = tempfile::tempdir().unwrap();
        let mut app = previews::app(dir.path(), true);
        app.settings.host_port += 1;
        for pc in [false, true] {
            app.settings.play_pc = pc;
            let texts = rendered_text(680.0, 1600.0, |ui| app.settings_page(ui));
            let has = |label| texts.iter().any(|(t, _)| t == label);
            for label in
                ["Display", "Room server", "Check for updates", "Export logs…", "Advanced", "1 changed"]
            {
                assert!(has(label), "missing {label} on PC={pc}");
            }
            assert_eq!(has("Windowed"), pc);
            for label in ["Player names", "Background input"] {
                assert_eq!(has(label), !pc);
            }
            assert_eq!(has("Share shaders"), !pc && crate::shaders::SHARED);
            for label in
                ["Hosting port", "Debug logs", "Save replays", "Dual core", "Pause rollback on drop-out"]
            {
                assert!(!has(label));
            }
        }
    }
}
