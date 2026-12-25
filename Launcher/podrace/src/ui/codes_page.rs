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
                    "Codes you turn on run in every game. Rooms use the host's.",
                    [Face::Maul, Face::Sidious],
                );
                self.banners(ui);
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
                if !self.codes.list.is_empty() {
                    ui.label(
                        RichText::new(
                            "Codes that set values (studs, characters, unlocks) are the safe kind. One that rewrites \
                             the game's own code while you play can desync a room.",
                        )
                        .small()
                        .color(WEAK),
                    );
                }
            });
        });
        if self.codes.list != before {
            self.codes.save(&self.dirs);
            self.sync_host_room_settings();
        }
    }

    pub(super) fn codes_editor(&mut self, ui: &mut egui::Ui) {
        ui.horizontal(|ui| {
            ui.set_min_height(34.0);
            let on = self.codes.active().len();
            if !self.codes.list.is_empty() {
                let color = if on > 0 { ACCENT } else { WEAK };
                ui.label(RichText::new(format!("{on} of {} on", self.codes.list.len())).color(color));
            }
            ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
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
                let add = egui::Button::new("Import").min_size(Vec2::new(0.0, 34.0));
                egui::containers::menu::MenuButton::from_button(add).ui(ui, |ui| {
                    if ui.button("Paste codes…").clicked() {
                        self.paste = Some(String::new());
                    }
                    if ui.button("From a file…").clicked() {
                        if let Some(path) = rfd::FileDialog::new()
                            .add_filter("Codes", &["ini", "txt"])
                            .pick_file()
                        {
                            self.import_codes_file(&path, &path.display().to_string());
                        }
                    }
                    for ini in codes::dolphin_game_inis() {
                        if ui
                            .button("From Dolphin")
                            .on_hover_text(ini.display().to_string())
                            .clicked()
                        {
                            self.import_codes_file(&ini, "Dolphin");
                        }
                    }
                });
            });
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
                        RichText::new("Make one, or import yours from a file or Dolphin.")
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
        let mut open = self.code_open;
        card(ui, |ui| {
            ui.set_width(ui.available_width());
            ui.spacing_mut().item_spacing.y = 6.0;
            for (i, code) in self.codes.list.iter_mut().enumerate() {
                if i > 0 {
                    ui.add(egui::Separator::default().spacing(10.0));
                }
                let editing = open == Some(i);
                ui.push_id(i, |ui| {
                    code_row(ui, code, problems[i].is_some(), editing).then(|| {
                        open = if editing { None } else { Some(i) };
                    });
                    if editing && code_fields(ui, code, problems[i].as_deref()) {
                        delete = Some(i);
                    }
                });
            }
        });
        self.code_open = open;
        if let Some(i) = delete {
            self.codes.list.remove(i);
            self.code_open = None;
        }
    }

    fn import_codes_file(&mut self, path: &std::path::Path, from: &str) {
        match std::fs::read_to_string(path) {
            Ok(text) => self.import_codes(&text, from),
            Err(e) => self.error = Some(format!("Couldn't read {}: {e}", path.display())),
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

/// A code in the list: its switch, name, who made it and its first line of notes. True when Edit
/// (or Done) was clicked.
fn code_row(ui: &mut egui::Ui, code: &mut Code, broken: bool, editing: bool) -> bool {
    ui.horizontal(|ui| {
        toggle(ui, &mut code.enabled);
        ui.add_space(4.0);
        ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
            let clicked = ui.button(if editing { "Done" } else { "Edit" }).clicked();
            ui.with_layout(Layout::top_down(Align::Min), |ui| {
                ui.spacing_mut().item_spacing.y = 1.0;
                let name = match code.name.trim() {
                    "" => "Unnamed code",
                    name => name,
                };
                let color = if code.enabled { TEXT } else { WEAK };
                ui.add(egui::Label::new(RichText::new(name).size(16.0).color(color)).truncate());
                let mut about = Vec::new();
                if !code.creator.trim().is_empty() {
                    about.push(format!("by {}", code.creator.trim()));
                }
                if let Some(note) = code.notes.lines().map(str::trim).find(|l| !l.is_empty()) {
                    about.push(note.to_string());
                }
                if about.is_empty() {
                    let lines = code.lines.lines().filter(|l| !l.trim().is_empty()).count();
                    about.push(format!("{lines} line{}", if lines == 1 { "" } else { "s" }));
                }
                let (text, color) = if broken {
                    ("Needs fixing: it won't run until you edit it.".to_string(), BAD)
                } else {
                    (about.join(" · "), WEAK)
                };
                let line = ui.add(egui::Label::new(RichText::new(text).small().color(color)).truncate());
                if !code.notes.trim().is_empty() {
                    line.on_hover_text(code.notes.trim());
                }
            });
            clicked
        })
        .inner
    })
    .inner
}

/// The open code's fields; true when Delete was clicked.
fn code_fields(ui: &mut egui::Ui, code: &mut Code, problem: Option<&str>) -> bool {
    ui.add_space(4.0);
    let half = (ui.available_width() - 16.0) / 2.0;
    ui.horizontal_top(|ui| {
        ui.spacing_mut().item_spacing.x = 16.0;
        for (label, text, hint) in [
            ("Name", &mut code.name, ""),
            ("Creator", &mut code.creator, "Optional"),
        ] {
            ui.vertical(|ui| {
                ui.set_width(half);
                ui.spacing_mut().item_spacing.y = 10.0;
                field(ui, label);
                ui.add(egui::TextEdit::singleline(text).hint_text(hint).desired_width(f32::INFINITY));
            });
        }
    });
    ui.spacing_mut().item_spacing.y = 10.0;
    field(ui, "Code");
    ui.add(
        egui::TextEdit::multiline(&mut code.lines)
            .code_editor()
            .desired_rows(6)
            .desired_width(f32::INFINITY)
            .hint_text("04123456 00000063"),
    );
    if let Some(problem) = problem {
        ui.label(RichText::new(problem).color(BAD));
    }
    field(ui, "Notes");
    ui.add(
        egui::TextEdit::multiline(&mut code.notes)
            .desired_rows(2)
            .desired_width(f32::INFINITY)
            .hint_text("Optional"),
    );
    ui.button(RichText::new("Delete this code").color(BAD)).clicked()
}
