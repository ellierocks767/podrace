//! The PC game's Mods page.

use super::*;
use crate::pc_mods::Mod;

/// One mod's line on the page.
struct Row {
    id: String,
    name: String,
    version: String,
    author: String,
    about: String,
    changes_game: bool,
    on: bool,
    /// The host decides this one.
    host: bool,
    /// Turned on, but this Podrace doesn't have it.
    missing: bool,
}

impl App {
    /// In someone else's room: the mods its host picked.
    fn host_mods(&self) -> Option<&[podrace_proto::RoomMod]> {
        let lobby = self.lobby.as_ref().filter(|l| l.mode == RoomMode::Pc && l.seat != 0)?;
        Some(&lobby.room_settings.mods)
    }

    fn mod_rows(&self) -> Vec<Row> {
        let host = self.host_mods();
        let old_baby_menu = host.is_some_and(|mods| mods.is_empty())
            && self.lobby.as_ref().is_some_and(|l| l.room_settings.baby_menu);
        let row = |m: &Mod| {
            let theirs = host.filter(|_| m.changes_game);
            Row {
                id: m.id.clone(),
                name: m.name.clone(),
                version: m.version.clone(),
                author: m.author.clone(),
                about: m.about.clone(),
                changes_game: m.changes_game,
                on: match theirs {
                    Some(mods) => {
                        mods.iter().any(|h| h.id == m.id)
                            || old_baby_menu && m.id == crate::pc_mods::BABY_MENU
                    }
                    None => self.settings.pc_mods.contains(&m.id),
                },
                host: theirs.is_some(),
                missing: false,
            }
        };
        let list = self.pc_mod_list();
        let mut rows: Vec<Row> = list.iter().map(row).collect();
        let here = |id: &str| list.iter().any(|m| m.id == id);
        let missing = |id: &str, name: &str, version: &str, host| Row {
            id: id.into(),
            name: name.into(),
            version: version.into(),
            author: String::new(),
            about: String::new(),
            changes_game: true,
            on: true,
            host,
            missing: true,
        };
        for m in host.unwrap_or_default().iter().filter(|m| !here(&m.id)) {
            rows.push(missing(&m.id, &m.name, &m.version, true));
        }
        for id in self.settings.pc_mods.iter().filter(|id| !here(id)) {
            rows.push(missing(id, id, "", false));
        }
        rows
    }

    /// The names of the mods the next run has on.
    pub(super) fn mods_on(&self) -> Vec<String> {
        self.mod_rows().into_iter().filter(|r| r.on).map(|r| r.name).collect()
    }

    pub(super) fn mods_page(&mut self, ui: &mut egui::Ui) {
        let in_run = self.run.as_ref().is_some_and(|r| r.mode == RoomMode::Pc);
        let mut rows = self.mod_rows();
        egui::ScrollArea::vertical().auto_shrink([false, false]).show(ui, |ui| {
            page_body(ui, |ui| {
                page_header(
                    ui,
                    "Mods",
                    "Mods you turn on run in every game. In a room, the host picks the ones that change the game.",
                    [Face::Maul, Face::Sidious],
                );
                self.banners(ui);
                if in_run {
                    banner_fixed(ui, "Stop the game first to change your mods.", ACCENT);
                } else if self.host_mods().is_some() {
                    banner_fixed(
                        ui,
                        "You're a guest in a room: the host's choice applies to mods that change the game.",
                        ACCENT,
                    );
                }
                if let Some(Err(why)) = &self.pc_mods {
                    banner_fixed(ui, why, BAD);
                }
                if rows.is_empty() {
                    return;
                }
                card(ui, |ui| {
                    ui.set_width(ui.available_width());
                    ui.spacing_mut().item_spacing.y = 6.0;
                    for (i, row) in rows.iter_mut().enumerate() {
                        if i > 0 {
                            ui.add(egui::Separator::default().spacing(10.0));
                        }
                        ui.push_id(i, |ui| mod_row(ui, row, in_run));
                    }
                });
                ui.label(
                    RichText::new("Replays list the mods that were on, for both players.")
                        .small()
                        .color(WEAK),
                );
            });
        });
        let before = self.settings.pc_mods.clone();
        for row in rows.iter().filter(|r| !r.host) {
            let picked = &mut self.settings.pc_mods;
            match picked.iter().position(|id| *id == row.id) {
                Some(at) if !row.on => {
                    picked.remove(at);
                }
                None if row.on => picked.push(row.id.clone()),
                _ => {}
            }
        }
        if self.settings.pc_mods != before {
            self.settings.save(&self.dirs);
            self.sync_host_room_settings();
            self.tell_looks();
        }
    }
}

fn mod_row(ui: &mut egui::Ui, row: &mut Row, locked: bool) {
    ui.horizontal(|ui| {
        ui.add_enabled(!locked && !row.host, egui::Checkbox::without_text(&mut row.on))
            .on_disabled_hover_text(if locked {
                "Stop the game first."
            } else {
                "The host picks this one."
            });
        ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
            if !row.missing {
                let (kind, tip) = if row.changes_game {
                    ("Changes the game", "In a room both games run it, and the host picks it.")
                } else {
                    ("Looks only", "Only you see it. In a room each player picks their own.")
                };
                ui.label(RichText::new(kind).small().color(FAINT)).on_hover_text(tip);
            }
            ui.with_layout(Layout::top_down(Align::Min), |ui| {
                ui.spacing_mut().item_spacing.y = 1.0;
                let color = if row.on { TEXT } else { WEAK };
                let name = format!("{} {}", row.name, row.version);
                ui.add(
                    egui::Label::new(RichText::new(name.trim_end()).size(16.0).color(color))
                        .truncate(),
                );
                let (text, color) = if row.missing {
                    let what = "This Podrace doesn't have it";
                    let fix = if row.host { "update Podrace to play here" } else { "turn it off to play" };
                    (format!("{what}: {fix}."), BAD)
                } else {
                    (format!("by {} · {}", row.author, row.about), WEAK)
                };
                ui.add(egui::Label::new(RichText::new(text).small().color(color)).wrap());
            });
        });
    });
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::ui::previews;

    fn on(app: &App) -> Vec<(String, bool, bool)> {
        app.mod_rows().into_iter().map(|r| (r.id, r.on, r.missing)).collect()
    }

    #[test]
    fn a_guest_sees_the_hosts_choice_and_keeps_their_own() {
        let dir = tempfile::tempdir().unwrap();
        let mut app = previews::app(dir.path(), true);
        app.settings.pc_mods = vec!["baby-menu".into(), "gone".into()];
        let row = |id: &str, on, missing| (id.to_string(), on, missing);
        let [baby, hud] = ["baby-menu", "test-hud"];
        assert_eq!(on(&app), [row(baby, true, false), row(hud, false, false), row("gone", true, true)]);

        previews::enter_room(&mut app, RoomMode::Pc, 1, true);
        assert!(!on(&app)[0].1, "the host has it off");
        app.settings.pc_mods = vec![baby.into(), hud.into()];
        app.lobby.as_mut().unwrap().room_settings.mods = vec![podrace_proto::RoomMod {
            id: "new".into(),
            name: "New".into(),
            ..Default::default()
        }];
        assert_eq!(on(&app), [row(baby, false, false), row(hud, true, false), row("new", true, true)]);
        assert_eq!(app.mods_on(), ["Test HUD", "New"]);
        // A host from before the list.
        let room = &mut app.lobby.as_mut().unwrap().room_settings;
        room.mods.clear();
        room.baby_menu = true;
        assert!(on(&app)[0].1);
    }
}
