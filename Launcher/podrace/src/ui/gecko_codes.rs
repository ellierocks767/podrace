//! The Gecko codes among the GameCube game's mods, on its Mods page.

use super::*;

impl App {
    /// The names of the Gecko codes the next run has on: the host's in a room that shares its settings.
    pub(super) fn codes_on(&self) -> Vec<String> {
        match self.lobby.as_ref().filter(|_| self.uses_synced_room_settings()) {
            Some(lobby) => lobby.room_settings.code_names.clone(),
            None => self.codes.active_names(),
        }
    }

    /// In someone else's room: the names of the codes its host has on.
    fn host_codes(&self) -> Option<Vec<String>> {
        let guest = self.lobby.as_ref().is_some_and(|l| l.seat != 0) && self.uses_synced_room_settings();
        guest.then(|| self.codes_on())
    }

    /// Why this player can't change their Gecko codes now.
    pub(super) fn codes_locked(&self) -> Option<&'static str> {
        let lobby = self.lobby.as_ref().filter(|l| l.mode == RoomMode::GameCube)?;
        if self.run.as_ref().is_some_and(|r| r.mode == RoomMode::GameCube) {
            Some("Stop the game first.")
        } else if lobby.seat == 0 && lobby.room_settings_sync {
            None
        } else if self.host_codes().is_some() {
            Some("You're a guest in a room: the host picks the mods and Gecko codes.")
        } else {
            Some("You're in a room: leave it to change your Gecko codes.")
        }
    }

    /// The ways to add codes, in the page's Add menu.
    pub(super) fn add_codes_menu(&mut self, ui: &mut egui::Ui) {
        let locked = self.codes_locked();
        let item = |ui: &mut egui::Ui, text: &str| {
            ui.add_enabled(locked.is_none(), egui::Button::new(text))
                .on_disabled_hover_text(locked.unwrap_or_default())
        };
        if item(ui, "Write a Gecko code").clicked() {
            self.codes.add(vec![Code { name: "New code".into(), ..Code::default() }]);
            self.code_open = Some(self.codes.list.len() - 1);
        }
        if item(ui, "Paste Gecko codes…").clicked() {
            self.paste = Some(String::new());
        }
        if item(ui, "Gecko codes from a file…").clicked() {
            if let Some(path) = rfd::FileDialog::new().add_filter("Codes", &["ini", "txt"]).pick_file() {
                self.import_codes_file(&path, &path.display().to_string());
            }
        }
        for ini in codes::dolphin_game_inis() {
            if item(ui, "Gecko codes from Dolphin").on_hover_text(ini.display().to_string()).clicked() {
                self.import_codes_file(&ini, "Dolphin");
            }
        }
    }

    /// The box to paste codes in, while it is open.
    pub(super) fn paste_codes(&mut self, ui: &mut egui::Ui) {
        if self.codes_locked().is_some() {
            return;
        }
        if let Some(text) = &mut self.paste {
            let mut done = None;
            card(ui, |ui| {
                ui.set_width(ui.available_width());
                heading(ui, "Paste Gecko codes");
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
    }

    /// A row for each code, after `above` other rows in the same list.
    pub(super) fn code_rows(&mut self, ui: &mut egui::Ui, above: usize) {
        let locked = self.codes_locked();
        let host = self.host_codes();
        let problems: Vec<Option<String>> =
            self.codes.list.iter().map(|c| c.problem(&self.codes.list)).collect();
        let mut delete = None;
        let mut open = self.code_open.filter(|_| locked.is_none());
        let line = |ui: &mut egui::Ui, i: usize| {
            if above + i > 0 {
                ui.add(egui::Separator::default().spacing(10.0));
            }
        };
        for (i, code) in self.codes.list.iter_mut().enumerate() {
            line(ui, i);
            let editing = open == Some(i);
            ui.push_id(("code", i), |ui| {
                if code_row(ui, code, problems[i].is_some(), editing, locked, host.as_deref()) {
                    open = if editing { None } else { Some(i) };
                }
                if editing && code_fields(ui, code, problems[i].as_deref()) {
                    delete = Some(i);
                }
            });
        }
        if locked.is_none() {
            self.code_open = open;
        }
        if let Some(i) = delete {
            self.codes.list.remove(i);
            self.code_open = None;
        }
        for (i, name) in self.hosts_other_codes().iter().enumerate() {
            line(ui, self.codes.list.len() + i);
            ui.push_id(("host code", i), |ui| {
                ui.horizontal(|ui| {
                    ui.add_enabled(false, egui::Checkbox::without_text(&mut true))
                        .on_disabled_hover_text("The host picks this one.");
                    ui.vertical(|ui| {
                        ui.spacing_mut().item_spacing.y = 1.0;
                        ui.add(egui::Label::new(RichText::new(name).size(16.0).color(TEXT)).truncate());
                        let about = "Gecko code from the host. You don't need to add it.";
                        ui.add(egui::Label::new(RichText::new(about).small().color(WEAK)).wrap());
                    });
                });
            });
        }
    }

    /// The host's codes that this player has none by the same name of.
    fn hosts_other_codes(&self) -> Vec<String> {
        let mut names = self.host_codes().unwrap_or_default();
        names.retain(|name| !self.codes.list.iter().any(|c| c.name.trim() == name));
        names
    }

    /// How many codes the page lists.
    pub(super) fn code_count(&self) -> usize {
        self.codes.list.len() + self.hosts_other_codes().len()
    }

    pub(super) fn import_codes_file(&mut self, path: &std::path::Path, from: &str) {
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
/// (or Done) was clicked. `host` has the names of the codes that are on when the host picks them.
fn code_row(
    ui: &mut egui::Ui,
    code: &mut Code,
    broken: bool,
    editing: bool,
    locked: Option<&str>,
    host: Option<&[String]>,
) -> bool {
    let mut on = match host {
        Some(names) => names.iter().any(|n| n == code.name.trim()),
        None => code.enabled,
    };
    ui.horizontal(|ui| {
        let switch = ui
            .add_enabled(locked.is_none(), egui::Checkbox::without_text(&mut on))
            .on_disabled_hover_text(locked.unwrap_or_default());
        if switch.changed() {
            code.enabled = on;
        }
        ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
            let edit = egui::Button::new(if editing { "Done" } else { "Edit" });
            let clicked = ui
                .add_enabled(locked.is_none(), edit)
                .on_disabled_hover_text(locked.unwrap_or_default())
                .clicked();
            ui.with_layout(Layout::top_down(Align::Min), |ui| {
                ui.spacing_mut().item_spacing.y = 1.0;
                let name = match code.name.trim() {
                    "" => "Unnamed code",
                    name => name,
                };
                let color = if on { TEXT } else { WEAK };
                ui.add(egui::Label::new(RichText::new(name).size(16.0).color(color)).truncate());
                let mut about = match code.creator.trim() {
                    "" => "Gecko code".to_string(),
                    creator => format!("Gecko code by {creator}"),
                };
                if let Some(note) = code.notes.lines().map(str::trim).find(|l| !l.is_empty()) {
                    about.push_str(&format!(" · {note}"));
                }
                let (text, color) = if broken {
                    ("Gecko code. Needs fixing: it won't run until you edit it.".to_string(), BAD)
                } else {
                    (about, WEAK)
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
