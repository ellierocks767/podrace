//! The Gecko codes page.

use super::*;

impl App {
    pub(super) fn codes_page(&mut self, ui: &mut egui::Ui) {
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

    pub(super) fn codes_editor(&mut self, ui: &mut egui::Ui) {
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

    pub(super) fn import_codes(&mut self, text: &str, from: &str) {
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
}
