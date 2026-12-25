//! The PC game's Mods page.

use super::*;
use crate::pc_mod_files::{self, Package};
use crate::pc_mods::Mod;
use std::path::{Path, PathBuf};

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
    /// The file it was added from, and its hash.
    file: Option<(PathBuf, String)>,
}

/// What the player clicked in the list.
enum Action {
    Folder(PathBuf),
    AskRemove(Option<PathBuf>),
    Remove(PathBuf),
}

fn quiet(text: &str) -> egui::Button<'_> {
    egui::Button::new(RichText::new(text).small().color(WEAK)).frame(false)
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
                file: m.file.clone().map(|file| (file, m.hash.clone())),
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
            file: None,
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
        let before: Vec<bool> = rows.iter().map(|r| r.on).collect();
        let mut action = None;
        let dropped = ui.input(|i| i.raw.dropped_files.first().map(|f| f.path().to_owned()));
        if let Some(path) = dropped.filter(|_| !in_run) {
            self.open_mod_file(&path);
        }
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
                ui.horizontal(|ui| {
                    ui.set_min_height(34.0);
                    let on = rows.iter().filter(|r| r.on).count();
                    if !rows.is_empty() {
                        let color = if on > 0 { TEXT } else { WEAK };
                        ui.label(RichText::new(format!("{on} of {} on", rows.len())).color(color));
                    }
                    ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                        let add = big_button("Add a mod", true).min_size(Vec2::new(0.0, 34.0));
                        let picked = ui
                            .add_enabled(!in_run, add)
                            .on_hover_text("Pick a mod's .zip file that you made or got from another player.")
                            .on_disabled_hover_text("Stop the game first.")
                            .clicked()
                            .then(|| {
                                rfd::FileDialog::new()
                                    .set_title("Add a mod")
                                    .add_filter("Mod", &["zip"])
                                    .pick_file()
                            });
                        if let Some(path) = picked.flatten() {
                            self.open_mod_file(&path);
                        }
                    });
                });
                self.adding_mod(ui, in_run);
                if !rows.is_empty() {
                    let removing = self.removing_pc_mod.as_deref();
                    card(ui, |ui| {
                        ui.set_width(ui.available_width());
                        ui.spacing_mut().item_spacing.y = 6.0;
                        for (i, row) in rows.iter_mut().enumerate() {
                            if i > 0 {
                                ui.add(egui::Separator::default().spacing(10.0));
                            }
                            ui.push_id(i, |ui| mod_row(ui, row, in_run, removing, &mut action));
                        }
                    });
                }
                if !self.broken_pc_mods.is_empty() {
                    let removing = self.removing_pc_mod.as_deref();
                    card(ui, |ui| {
                        ui.set_width(ui.available_width());
                        ui.spacing_mut().item_spacing.y = 6.0;
                        heading(ui, "Files Podrace can't use");
                        for file in &self.broken_pc_mods {
                            let name = file.path.file_name().unwrap_or_default().to_string_lossy();
                            ui.add(egui::Label::new(RichText::new(name).color(TEXT)).truncate());
                            ui.add(egui::Label::new(RichText::new(&file.why).small().color(BAD)).wrap());
                            ui.horizontal(|ui| {
                                ui.spacing_mut().button_padding.x = 0.0;
                                ui.spacing_mut().item_spacing.x = 14.0;
                                file_buttons(ui, &file.path, in_run, removing, &mut action);
                            });
                        }
                    });
                }
                ui.label(
                    RichText::new("Replays list the mods that were on, for both players.")
                        .small()
                        .color(WEAK),
                );
            });
        });
        // Only what the player clicked: a file added above can have changed the rest.
        let clicked: Vec<_> = rows.iter().zip(before).filter(|(r, was)| !r.host && r.on != *was).collect();
        for (row, _) in &clicked {
            self.settings.pc_mods.retain(|id| *id != row.id);
            if row.on {
                self.settings.pc_mods.push(row.id.clone());
            }
        }
        if !clicked.is_empty() {
            self.settings.save(&self.dirs);
            self.sync_host_room_settings();
            self.tell_mods();
        }
        match action {
            Some(Action::Folder(path)) => crate::open_path(&path),
            Some(Action::AskRemove(path)) => self.removing_pc_mod = path,
            Some(Action::Remove(path)) => self.remove_mod(&path),
            None => {}
        }
    }

    /// Adds the mod in the file that the player picked. One with code waits for them to say that they
    /// trust it.
    fn open_mod_file(&mut self, path: &Path) {
        (self.error, self.notice, self.adding_pc_mod) = (None, None, None);
        match pc_mod_files::open(path, self.pc_mod_list()) {
            Err(why) => self.error = Some(why),
            Ok(package) if self.pc_mod_list().iter().any(|m| m.hash == package.info.hash) => {
                self.notice = Some(format!("You already have {} {}.", package.info.name, package.info.version));
            }
            Ok(package) if package.info.code => self.adding_pc_mod = Some(package),
            Ok(package) => self.add_mod(&package),
        }
    }

    fn add_mod(&mut self, package: &Package) {
        let new = &package.info;
        let update = self.pc_mod_list().iter().any(|m| m.id == new.id);
        if let Err(why) = pc_mod_files::add(&self.dirs.data, package) {
            self.error = Some(why);
            return;
        }
        let name = format!("{} {}", new.name, new.version);
        if update {
            self.notice = Some(format!("Updated {name}."));
        } else {
            // Its id can still be there from before it was removed by hand.
            self.settings.pc_mods.retain(|id| *id != new.id);
            let host = new.changes_game && self.host_mods().is_some_and(|mods| mods.iter().any(|m| m.id == new.id));
            let state = if host { "The host has it on." } else { "It's off until you turn it on." };
            self.notice = Some(format!("Added {name}. {state}"));
        }
        self.mod_files_changed();
    }

    fn remove_mod(&mut self, file: &Path) {
        self.removing_pc_mod = None;
        let removed = pc_mod_files::remove(file);
        self.load_pc_mods();
        match removed {
            Err(why) => self.error = Some(why),
            Ok(()) => {
                // One that Podrace has itself by now stays as it was.
                let id = file.file_stem().unwrap_or_default();
                if !self.pc_mod_list().iter().any(|m| *id == *m.id) {
                    self.settings.pc_mods.retain(|on| *id != **on);
                }
            }
        }
        self.mod_files_changed();
    }

    fn mod_files_changed(&mut self) {
        self.load_pc_mods();
        self.settings.save(&self.dirs);
        self.sync_host_room_settings();
        self.tell_mods();
    }

    /// Asks whether to add a mod that has code.
    fn adding_mod(&mut self, ui: &mut egui::Ui, locked: bool) {
        let Some(package) = &self.adding_pc_mod else { return };
        let new = &package.info;
        let old = self.pc_mod_list().iter().find(|m| m.id == new.id);
        let mut choice = None;
        banner_frame(ACCENT).show(ui, |ui| {
            ui.set_width(ui.available_width());
            let title = match old {
                Some(old) if (&old.name, &old.version) == (&new.name, &new.version) => {
                    format!("Replace your {} {} with this other build of it?", new.name, new.version)
                }
                Some(old) => format!("Replace {} {} with {} {}?", old.name, old.version, new.name, new.version),
                None => format!("Add {} {}?", new.name, new.version),
            };
            ui.add(egui::Label::new(RichText::new(title).strong().color(TEXT)).wrap());
            ui.add(egui::Label::new(RichText::new(format!("by {} · {}", new.author, new.about)).color(WEAK)).wrap());
            ui.add(
                egui::Label::new(
                    RichText::new(
                        "This mod has code, and Podrace can't check what it does. A mod made to do harm could \
                         take over your PC, so only add it if you trust whoever made it and whoever sent it \
                         to you.",
                    )
                    .color(ACCENT),
                )
                .wrap(),
            );
            ui.add_space(4.0);
            ui.horizontal(|ui| {
                let add = egui::Button::new(RichText::new("I trust it, add it").color(INK))
                    .fill(ACCENT)
                    .stroke(Stroke::NONE);
                if ui.add_enabled(!locked, add).clicked() {
                    choice = Some(true);
                }
                if ui.button("Cancel").clicked() {
                    choice = Some(false);
                }
            });
        });
        if let Some(add) = choice {
            let package = self.adding_pc_mod.take().unwrap();
            if add {
                self.add_mod(&package);
            }
        }
    }
}

/// For a file that the player added: where it is, and removing it.
fn file_buttons(
    ui: &mut egui::Ui,
    file: &Path,
    locked: bool,
    removing: Option<&Path>,
    action: &mut Option<Action>,
) {
    if removing == Some(file) {
        ui.label(RichText::new("This deletes Podrace's copy of the file.").small().color(TEXT));
        if ui.add_enabled(!locked, quiet("Keep")).clicked() {
            *action = Some(Action::AskRemove(None));
        }
        let remove = egui::Button::new(RichText::new("Remove it").small().color(BAD)).frame(false);
        if ui.add_enabled(!locked, remove).clicked() {
            *action = Some(Action::Remove(file.to_owned()));
        }
        return;
    }
    if ui.add(quiet("Folder")).on_hover_text("Open the folder with its file, to send it to someone.").clicked() {
        *action = Some(Action::Folder(file.parent().unwrap_or(file).to_owned()));
    }
    if ui.add_enabled(!locked, quiet("Remove")).on_disabled_hover_text("Stop the game first.").clicked() {
        *action = Some(Action::AskRemove(Some(file.to_owned())));
    }
}

fn mod_row(
    ui: &mut egui::Ui,
    row: &mut Row,
    locked: bool,
    removing: Option<&Path>,
    action: &mut Option<Action>,
) {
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
                    let fix = if row.host {
                        "Ask the host for its file and add it here. If it's part of Podrace, update Podrace."
                    } else {
                        "Add its file again, or turn it off to play."
                    };
                    (format!("You don't have it. {fix}"), BAD)
                } else {
                    (format!("by {} · {}", row.author, row.about), WEAK)
                };
                ui.add(egui::Label::new(RichText::new(text).small().color(color)).wrap());
                if let Some((file, hash)) = &row.file {
                    ui.spacing_mut().interact_size.y = 20.0;
                    ui.horizontal(|ui| {
                        ui.spacing_mut().button_padding.x = 0.0;
                        ui.spacing_mut().item_spacing.x = 14.0;
                        ui.label(RichText::new("Added by you").small().color(ACCENT)).on_hover_text(format!(
                            "It isn't part of Podrace. Everyone in a room needs this same file: {hash}."
                        ));
                        file_buttons(ui, file, locked, removing, action);
                    });
                }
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

    #[derive(Debug)]
    struct Dropped(PathBuf);

    impl egui::DroppedFile for Dropped {
        fn path(&self) -> &Path {
            &self.0
        }

        fn bytes(&self) -> Result<Vec<u8>, String> {
            unreachable!("the page reads the path")
        }
    }

    #[test]
    fn a_dropped_file_starts_off_even_if_its_id_was_on_before() {
        let dir = tempfile::tempdir().unwrap();
        let mut app = previews::app(dir.path(), true);
        app.settings.pc_mods = vec!["looks".into(), "gone".into()];
        let file = dir.path().join("looks.zip");
        std::fs::write(&file, pc_mod_files::tests::texture_mod("looks")).unwrap();
        let input = egui::RawInput {
            dropped_files: vec![std::sync::Arc::new(Dropped(file))],
            ..Default::default()
        };
        let ctx = egui::Context::default();
        style(&ctx);
        ctx.run_ui(input, |ui| app.mods_page(ui)).textures_delta.clear();
        assert_eq!(app.notice.as_deref(), Some("Added Café mod 1.0. It's off until you turn it on."));
        assert_eq!(app.settings.pc_mods, ["gone"]);
    }

    #[test]
    fn a_mod_with_code_waits_for_the_player_and_starts_off() {
        let dir = tempfile::tempdir().unwrap();
        let mut app = previews::app(dir.path(), true);
        let file = dir.path().join("Moon (2).zip");
        std::fs::write(&file, pc_mod_files::tests::code_mod("moon", true)).unwrap();
        app.open_mod_file(&file);
        let list = || pc_mod_files::list(&dir.path().join("data")).0;
        assert_eq!(list(), [], "not before they say so");
        let package = app.adding_pc_mod.take().unwrap();
        app.settings.pc_mods = vec!["moon".into()];
        app.add_mod(&package);
        let added = list().pop().unwrap();
        assert_eq!((added.id.as_str(), app.settings.pc_mods.len()), ("moon", 0));

        // Another file for it keeps it on, and removing it turns it off.
        app.pc_mods = Some(Ok(vec![added.clone()]));
        app.settings.pc_mods = vec!["moon".into()];
        app.open_mod_file(&file);
        assert!(app.adding_pc_mod.is_none() && app.notice.take().unwrap().contains("already have"));
        std::fs::write(&file, pc_mod_files::tests::code_mod("moon", false)).unwrap();
        app.open_mod_file(&file);
        let package = app.adding_pc_mod.take().unwrap();
        app.add_mod(&package);
        assert_eq!(app.settings.pc_mods, ["moon"]);
        app.pc_mods = Some(Ok(vec![added.clone()]));
        app.remove_mod(added.file.as_deref().unwrap());
        assert!(app.settings.pc_mods.is_empty() && list().is_empty());

        std::fs::write(&file, b"no").unwrap();
        app.open_mod_file(&file);
        assert!(app.error.unwrap().starts_with("Couldn't add Moon (2).zip. "));
    }
}
