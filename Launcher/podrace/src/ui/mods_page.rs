//! The Mods page, for the version of the game that Podrace shows. The GameCube game's has its Gecko
//! codes too (gecko_codes.rs).

use super::*;
use crate::mod_files::{self, Package};
use crate::mods::Mod;
use std::path::{Path, PathBuf};

/// One mod's line on the page.
struct Row {
    id: String,
    name: String,
    version: String,
    author: String,
    about: String,
    /// Both players of a room run it, so the host picks it.
    shared: bool,
    /// More than how it looks.
    changes_game: bool,
    on: bool,
    /// The host decides this one.
    host: bool,
    /// Turned on, but this Podrace doesn't have it.
    missing: bool,
    /// The file that the player added it from, and its hash.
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
    /// The version of the game that the pages are about.
    pub(super) fn shown_game(&self) -> RoomMode {
        if self.settings.play_pc { RoomMode::Pc } else { RoomMode::GameCube }
    }

    /// In someone else's room: the mods its host picked.
    fn host_mods(&self) -> Option<&[podrace_proto::RoomMod]> {
        let lobby = self.lobby.as_ref().filter(|l| l.mode == self.shown_game() && l.seat != 0)?;
        Some(&lobby.room_settings.mods)
    }

    fn mod_rows(&self) -> Vec<Row> {
        let game = self.shown_game();
        let host = self.host_mods();
        let old_baby_menu = game == RoomMode::Pc
            && host.is_some_and(|mods| mods.is_empty())
            && self.lobby.as_ref().is_some_and(|l| l.room_settings.baby_menu);
        let row = |m: &Mod| {
            let theirs = host.filter(|_| m.shared(game));
            Row {
                id: m.id.clone(),
                name: m.name.clone(),
                version: m.version.clone(),
                author: m.author.clone(),
                about: m.about.clone(),
                shared: m.shared(game),
                changes_game: m.changes_game,
                on: match theirs {
                    Some(mods) => {
                        mods.iter().any(|h| h.id == m.id)
                            || old_baby_menu && m.id == crate::mods::BABY_MENU
                    }
                    None => self.settings.mods(game).contains(&m.id),
                },
                host: theirs.is_some(),
                missing: false,
                file: m.file.clone().filter(|_| m.added()).map(|file| (file, m.hash.clone())),
            }
        };
        let list = self.mod_list(game);
        let mut rows: Vec<Row> = list.iter().map(row).collect();
        let here = |id: &str| list.iter().any(|m| m.id == id);
        let missing = |id: &str, name: &str, version: &str, host| Row {
            id: id.into(),
            name: name.into(),
            version: version.into(),
            author: String::new(),
            about: String::new(),
            shared: true,
            changes_game: true,
            on: true,
            host,
            missing: true,
            file: None,
        };
        for m in host.unwrap_or_default().iter().filter(|m| !here(&m.id)) {
            rows.push(missing(&m.id, &m.name, &m.version, true));
        }
        // A guest's own don't run in a GameCube room.
        let mine = self.settings.mods(game).iter().filter(|_| game == RoomMode::Pc || host.is_none());
        for id in mine.filter(|id| !here(id)) {
            rows.push(missing(id, id, "", false));
        }
        rows
    }

    /// The names of what the next run has on: mods, then Gecko codes.
    pub(super) fn mods_on(&self) -> Vec<String> {
        let mods = self.mod_rows().into_iter().filter(|r| r.on).map(|r| r.name);
        let codes = match self.shown_game() {
            RoomMode::GameCube => self.codes_on(),
            RoomMode::Pc => Vec::new(),
        };
        mods.chain(codes).collect()
    }

    pub(super) fn mods_page(&mut self, ui: &mut egui::Ui) {
        let game = self.shown_game();
        let in_run = self.run.as_ref().is_some_and(|r| r.mode == game);
        let gc = game == RoomMode::GameCube;
        let (about, locked) = match game {
            RoomMode::GameCube => (
                "Full mods and Gecko codes both work here. What you turn on runs in every game. In a room, \
                 both players run what the host has on.",
                self.codes_locked(),
            ),
            RoomMode::Pc => (
                "Mods you turn on run in every game. In a room, the host picks the ones that change the game.",
                self.host_mods()
                    .map(|_| "You're a guest in a room: the host's choice applies to mods that change the game."),
            ),
        };
        let codes_before = gc.then(|| self.codes.list.clone());
        let mut rows = self.mod_rows();
        let before: Vec<bool> = rows.iter().map(|r| r.on).collect();
        let mut action = None;
        let dropped = ui.input(|i| i.raw.dropped_files.first().map(|f| f.path().to_owned()));
        if let Some(path) = dropped.filter(|_| !in_run) {
            let codes = path.extension().is_some_and(|e| e.eq_ignore_ascii_case("ini") || e.eq_ignore_ascii_case("txt"));
            match self.codes_locked() {
                Some(why) if gc && codes => self.error = Some(why.into()),
                None if gc && codes => self.import_codes_file(&path, &path.display().to_string()),
                _ => self.open_mod_file(&path),
            }
        }
        egui::ScrollArea::vertical().auto_shrink([false, false]).show(ui, |ui| {
            page_body(ui, |ui| {
                page_header(
                    ui,
                    "Mods",
                    about,
                    [Face::Maul, Face::Sidious],
                );
                self.banners(ui);
                if in_run {
                    banner_fixed(ui, "Stop the game first to change your mods.", ACCENT);
                } else if let Some(why) = locked {
                    banner_fixed(ui, why, ACCENT);
                }
                if let Some(Err(why)) = &self.mods(game).found {
                    banner_fixed(ui, why, BAD);
                }
                ui.horizontal(|ui| {
                    ui.set_min_height(34.0);
                    let all = rows.len() + if gc { self.code_count() } else { 0 };
                    let on = self.mods_on().len();
                    if all > 0 {
                        let color = if on > 0 { TEXT } else { WEAK };
                        ui.label(RichText::new(format!("{on} of {all} on")).color(color));
                    }
                    ui.with_layout(Layout::right_to_left(Align::Center), |ui| self.add_button(ui, in_run));
                });
                if gc && !in_run {
                    self.paste_codes(ui);
                }
                self.adding_mod(ui, in_run);
                let codes = if gc { self.code_count() } else { 0 };
                if rows.len() + codes > 0 {
                    let removing = self.mods(game).removing.clone();
                    card(ui, |ui| {
                        ui.set_width(ui.available_width());
                        ui.spacing_mut().item_spacing.y = 6.0;
                        for (i, row) in rows.iter_mut().enumerate() {
                            if i > 0 {
                                ui.add(egui::Separator::default().spacing(10.0));
                            }
                            ui.push_id(i, |ui| mod_row(ui, row, gc, in_run, removing.as_deref(), &mut action));
                        }
                        if codes > 0 {
                            self.code_rows(ui, rows.len());
                        }
                    });
                } else if gc {
                    card(ui, |ui| {
                        ui.set_width(ui.available_width());
                        ui.vertical_centered(|ui| {
                            ui.add_space(22.0);
                            ui.label(RichText::new("Nothing added yet").font(display(22.0)).color(TEXT));
                            let how = "Add a full mod from its .zip file, or write, paste or import Gecko codes.";
                            ui.label(RichText::new(how).color(WEAK));
                            ui.add_space(22.0);
                        });
                    });
                }
                if !self.mods(game).broken.is_empty() {
                    let removing = self.mods(game).removing.as_deref();
                    card(ui, |ui| {
                        ui.set_width(ui.available_width());
                        ui.spacing_mut().item_spacing.y = 6.0;
                        heading(ui, "Files Podrace can't use");
                        for file in &self.mods(game).broken {
                            let name = file.path.file_name().unwrap_or_default().to_string_lossy();
                            ui.add(egui::Label::new(RichText::new(name).color(TEXT)).truncate());
                            ui.add(egui::Label::new(RichText::new(&file.why).small().color(BAD)).wrap());
                            if file.ships {
                                continue;
                            }
                            ui.horizontal(|ui| {
                                ui.spacing_mut().button_padding.x = 0.0;
                                ui.spacing_mut().item_spacing.x = 14.0;
                                file_buttons(ui, &file.path, in_run, removing, &mut action);
                            });
                        }
                    });
                }
                let mut notes = vec![if gc {
                    "Replays list the mods and Gecko codes that were on, for both players."
                } else {
                    "Replays list the mods that were on, for both players."
                }];
                if codes > 0 {
                    notes.push(
                        "Gecko codes that set values (studs, characters, unlocks) are the safe kind. One that \
                         rewrites the game's own code while you play can desync a room.",
                    );
                }
                for note in notes {
                    ui.label(RichText::new(note).small().color(WEAK));
                }
            });
        });
        // Only what the player clicked: a file added above can have changed the rest.
        let clicked: Vec<_> = rows.iter().zip(before).filter(|(r, was)| !r.host && r.on != *was).collect();
        for (row, _) in &clicked {
            let ids = self.settings.mods_mut(game);
            ids.retain(|id| *id != row.id);
            if row.on {
                ids.push(row.id.clone());
            }
        }
        if !clicked.is_empty() {
            self.settings.save(&self.dirs);
            self.sync_host_room_settings();
            self.tell_mods();
        }
        if codes_before.is_some_and(|before| before != self.codes.list) {
            self.codes.save(&self.dirs);
            self.sync_host_room_settings();
        }
        match action {
            Some(Action::Folder(path)) => crate::open_path(&path),
            Some(Action::AskRemove(path)) => self.mods_mut(game).removing = path,
            Some(Action::Remove(path)) => self.remove_mod(&path),
            None => {}
        }
    }

    /// The page's one button to add something: a mod's file, or on GameCube also Gecko codes.
    fn add_button(&mut self, ui: &mut egui::Ui, in_run: bool) {
        const TIP: &str = "Pick a mod's .zip file that you made or got from another player.";
        let gc = self.shown_game() == RoomMode::GameCube;
        let text = if gc { "Add" } else { "Add a mod" };
        let button = big_button(text, true).min_size(Vec2::new(0.0, 34.0));
        let clicked = if gc {
            ui.add_enabled_ui(!in_run, |ui| {
                let menu = egui::containers::menu::MenuButton::from_button(button).ui(ui, |ui| {
                    let clicked = ui.button("Full mod from a file…").on_hover_text(TIP).clicked();
                    ui.separator();
                    self.add_codes_menu(ui);
                    clicked
                });
                menu.1.is_some_and(|shown| shown.inner)
            })
            .inner
        } else {
            ui.add_enabled(!in_run, button)
                .on_hover_text(TIP)
                .on_disabled_hover_text("Stop the game first.")
                .clicked()
        };
        if clicked {
            let picked = rfd::FileDialog::new().set_title("Add a mod").add_filter("Mod", &["zip"]).pick_file();
            if let Some(path) = picked {
                self.open_mod_file(&path);
            }
        }
    }

    /// Adds the mod in the file that the player picked. One with code waits for them to say that they
    /// trust it.
    fn open_mod_file(&mut self, path: &Path) {
        let game = self.shown_game();
        (self.error, self.notice, self.mods_mut(game).adding) = (None, None, None);
        match mod_files::open(game, path, self.mod_list(game)) {
            Err(why) => self.error = Some(why),
            Ok(package) if self.mod_list(game).iter().any(|m| m.hash == package.info.hash) => {
                self.notice = Some(format!("You already have {} {}.", package.info.name, package.info.version));
            }
            Ok(package) if package.info.code => self.mods_mut(game).adding = Some(package),
            Ok(package) => self.add_mod(&package),
        }
    }

    fn add_mod(&mut self, package: &Package) {
        let game = self.shown_game();
        let new = &package.info;
        let update = self.mod_list(game).iter().any(|m| m.id == new.id);
        if let Err(why) = mod_files::add(game, &self.dirs.data, package) {
            self.error = Some(why);
            return;
        }
        let name = format!("{} {}", new.name, new.version);
        if update {
            self.notice = Some(format!("Updated {name}."));
        } else {
            // Its id can still be there from before it was removed by hand.
            self.settings.mods_mut(game).retain(|id| *id != new.id);
            let host = new.shared(game) && self.host_mods().is_some_and(|mods| mods.iter().any(|m| m.id == new.id));
            let state = if host { "The host has it on." } else { "It's off until you turn it on." };
            self.notice = Some(format!("Added {name}. {state}"));
        }
        self.mod_files_changed();
    }

    fn remove_mod(&mut self, file: &Path) {
        let game = self.shown_game();
        self.mods_mut(game).removing = None;
        let removed = mod_files::remove(file);
        self.load_mods(game);
        match removed {
            Err(why) => self.error = Some(why),
            Ok(()) => {
                // One that Podrace has itself by now stays as it was.
                let id = file.file_stem().unwrap_or_default();
                if !self.mod_list(game).iter().any(|m| *id == *m.id) {
                    self.settings.mods_mut(game).retain(|on| *id != **on);
                }
            }
        }
        self.mod_files_changed();
    }

    fn mod_files_changed(&mut self) {
        self.load_mods(self.shown_game());
        self.settings.save(&self.dirs);
        self.sync_host_room_settings();
        self.tell_mods();
    }

    /// Asks whether to add a mod that has code.
    fn adding_mod(&mut self, ui: &mut egui::Ui, locked: bool) {
        let game = self.shown_game();
        let Some(package) = &self.mods(game).adding else { return };
        let risk = match game {
            RoomMode::GameCube => {
                "This mod has code, and Podrace can't check what it does. It runs inside the emulated GameCube, \
                 so it isn't meant to reach the rest of your PC, but it can crash the game, damage your save \
                 files, or misuse a mistake in the emulator. Only add it if you trust whoever made it and whoever sent \
                 it to you."
            }
            RoomMode::Pc => {
                "This mod has code, and Podrace can't check what it does. A mod made to do harm could \
                 take over your PC, so only add it if you trust whoever made it and whoever sent it \
                 to you."
            }
        };
        let new = &package.info;
        let old = self.mod_list(game).iter().find(|m| m.id == new.id);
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
            ui.add(egui::Label::new(RichText::new(risk).color(ACCENT)).wrap());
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
            let package = self.mods_mut(game).adding.take().unwrap();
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
    // The list has Gecko codes too, so say which this is.
    mixed: bool,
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
                let kind = if row.changes_game { "Changes the game" } else { "Looks only" };
                let tip = if row.shared {
                    "In a room both games run it, and the host picks it."
                } else {
                    "Only you see it. In a room each player picks their own."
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
                    (format!("{}You don't have it. {fix}", if mixed { "Full mod. " } else { "" }), BAD)
                } else {
                    let by = if mixed { "Full mod by" } else { "by" };
                    (format!("{by} {} · {}", row.author, row.about), WEAK)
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
    use crate::ui::{previews, tests::shape_texts};

    fn app(dir: &Path, game: RoomMode) -> App {
        let mut app = previews::app(dir, true);
        app.settings.play_pc = game == RoomMode::Pc;
        app
    }

    fn on(app: &App) -> Vec<(String, bool, bool)> {
        app.mod_rows().into_iter().map(|r| (r.id, r.on, r.missing)).collect()
    }

    #[test]
    fn a_guest_sees_the_hosts_choice_and_keeps_their_own() {
        let dir = tempfile::tempdir().unwrap();
        let mut app = app(dir.path(), RoomMode::Pc);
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

    #[test]
    fn the_gamecube_host_picks_every_mod() {
        let game = RoomMode::GameCube;
        let dir = tempfile::tempdir().unwrap();
        let mut app = app(dir.path(), game);
        app.settings.gc_mods = vec!["room-timer".into(), "gone".into()];
        app.settings.pc_mods = vec!["test-hud".into()];
        let row = |id: &str, on, missing| (id.to_string(), on, missing);
        let [timer, retry] = ["room-timer", "room-retry"];
        assert_eq!(on(&app), [row(timer, true, false), row(retry, false, false), row("gone", true, true)]);

        // The timer changes only what's drawn, and still follows the host.
        previews::enter_room(&mut app, game, 1, true);
        assert_eq!(on(&app), [row(timer, false, false), row(retry, false, false)]);
        let picked = app.mod_list(game)[0].room_mod();
        app.lobby.as_mut().unwrap().room_settings.mods = vec![picked];
        assert_eq!(app.mods_on(), ["Room timer"]);
        assert!(app.mod_rows().iter().all(|r| r.shared));
        assert_eq!(app.settings.gc_mods, [timer, "gone"], "their own choice stays");
    }

    /// What the page says, in the window's smallest width.
    fn page(app: &mut App, dropped: Option<PathBuf>) -> String {
        let ctx = egui::Context::default();
        style(&ctx);
        app.page = Page::Mods;
        let input = |dropped: Option<PathBuf>| egui::RawInput {
            screen_rect: Some(Rect::from_min_size(Pos2::ZERO, Vec2::new(820.0, 1500.0))),
            dropped_files: dropped.into_iter().map(|p| std::sync::Arc::new(Dropped(p)) as _).collect(),
            ..Default::default()
        };
        ctx.run_ui(input(dropped), |ui| app.draw(ui)).textures_delta.clear();
        let mut out = ctx.run_ui(input(None), |ui| app.draw(ui));
        out.textures_delta.clear();
        let texts = shape_texts(&out.shapes);
        for (text, rect) in &texts {
            assert!(rect.right() <= 821.0, "overflow: {text} {rect:?}");
        }
        texts.into_iter().map(|(text, _)| text + "\n").collect()
    }

    #[test]
    fn codes_from_before_the_joined_page_stay_as_they_were() {
        let dir = tempfile::tempdir().unwrap();
        let dirs = settings::Dirs {
            config: dir.path().join("config"),
            data: dir.path().join("data"),
            user: dir.path().join("data/User"),
        };
        std::fs::create_dir_all(&dirs.config).unwrap();
        // As 0.9 saved them: one of the player's own on, one off, and a bundled one on. They had deleted
        // the other bundled ones.
        let saved = r#"{"list": [
            {"name": "My studs", "creator": "Ada", "notes": "Mine.", "lines": "04001234 05F5E0FF", "enabled": true},
            {"name": "My other", "creator": "", "notes": "", "lines": "04001238 00000001", "enabled": false},
            {"name": "Only Barrel", "creator": "ellie", "notes": "", "lines": "0400123C 00000002", "enabled": true}
        ], "offered": ["No Title Movie"]}"#;
        std::fs::write(dirs.config.join("codes.json"), saved).unwrap();
        std::fs::write(dirs.config.join("settings.json"), r#"{"name": "Runner"}"#).unwrap();
        let codes = codes::Codes::load(&dirs);
        let list = codes.list.clone();
        let on = ["My studs", "Only Barrel"];
        assert_eq!((list.len(), codes.active_names()), (3, on.map(String::from).to_vec()));

        let settings = settings::Settings::load(&dirs);
        let mut app = App::assemble(
            dirs,
            settings,
            codes,
            None,
            update::Install::Zip("/nowhere".into()),
            std::sync::mpsc::channel(),
            egui::Context::default(),
        );
        app.gc_mods.found = Some(Ok(vec![Mod { id: "hud".into(), name: "HUD".into(), ..Default::default() }]));
        app.settings.gc_mods = vec!["hud".into()];
        let text = page(&mut app, None);
        for part in ["3 of 4 on", "Full mod by", "My studs", "Gecko code by Ada · Mine.", "My other", "Only Barrel"] {
            assert!(text.contains(part), "missing {part} in {text}");
        }
        assert_eq!(app.mods_on(), ["HUD", "My studs", "Only Barrel"]);
        assert_eq!(app.codes.list, list, "showing them changes nothing");
        app.codes.save(&app.dirs);
        assert_eq!(codes::Codes::load(&app.dirs).list, list);
        // The PC game has no codes.
        app.settings.play_pc = true;
        app.pc_mods.found = Some(Ok(Vec::new()));
        assert!(!page(&mut app, None).contains("My studs") && app.mods_on().is_empty());
    }

    #[test]
    fn a_guest_sees_the_hosts_codes_and_keeps_their_own() {
        let dir = tempfile::tempdir().unwrap();
        let mut app = app(dir.path(), RoomMode::GameCube);
        app.codes.add(codes::parse("$Mine\n04001234 00000001\n$Both\n04001238 00000001"));
        app.codes.list[1].enabled = false;
        assert_eq!((app.codes_locked(), app.mods_on()), (None, vec!["Mine".to_string()]));
        previews::enter_room(&mut app, RoomMode::GameCube, 1, true);
        app.lobby.as_mut().unwrap().room_settings.code_names = vec!["Both".into(), "Theirs".into()];
        let before = app.codes.list.clone();
        let text = page(&mut app, None);
        assert!(text.contains("2 of 5 on") && text.contains("Gecko code from the host"), "{text}");
        assert_eq!(app.mods_on(), ["Both", "Theirs"]);
        assert!(app.codes_locked().unwrap().contains("the host picks"));

        let file = dir.path().join("codes.txt");
        std::fs::write(&file, "$New\n0400123C 00000001").unwrap();
        page(&mut app, Some(file.clone()));
        assert!(app.error.take().unwrap().contains("the host picks"));
        assert_eq!(app.codes.list, before);

        // The host's page is as open as with no room.
        previews::enter_room(&mut app, RoomMode::GameCube, 0, true);
        page(&mut app, Some(file));
        assert_eq!(app.codes.list.len(), 3);
        assert_eq!(app.lobby.as_ref().unwrap().room_settings.code_names, ["Mine", "New"]);
        // A room server that doesn't pass them on.
        app.lobby.as_mut().unwrap().room_settings_sync = false;
        assert!(app.codes_locked().unwrap().contains("leave it to change your Gecko codes"));
    }

    #[test]
    fn each_page_adds_only_mods_for_its_game() {
        let dir = tempfile::tempdir().unwrap();
        let mut app = app(dir.path(), RoomMode::GameCube);
        let file = dir.path().join("moon.zip");
        std::fs::write(&file, mod_files::tests::code_mod("moon", true)).unwrap();
        app.open_mod_file(&file);
        assert!(app.gc_mods.adding.is_none());
        assert!(app.error.take().unwrap().contains("a mod for the PC version"));

        std::fs::write(&file, mod_files::tests::gc_mod("moon", true)).unwrap();
        app.open_mod_file(&file);
        let package = app.gc_mods.adding.take().unwrap();
        app.add_mod(&package);
        assert_eq!(app.error, None);
        let ids = |game| mod_files::list(game, &app.dirs.data).0.into_iter().map(|m| m.id).collect::<Vec<_>>();
        assert_eq!(ids(RoomMode::GameCube), ["moon"]);
        assert!(ids(RoomMode::Pc).is_empty());
        assert!(app.settings.gc_mods.is_empty(), "it starts off");

        app.settings.play_pc = true;
        app.open_mod_file(&file);
        assert!(app.pc_mods.adding.is_none());
        assert!(app.error.unwrap().contains("a mod for the GameCube version"));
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
        let mut app = app(dir.path(), RoomMode::Pc);
        app.settings.pc_mods = vec!["looks".into(), "gone".into()];
        let file = dir.path().join("looks.zip");
        std::fs::write(&file, mod_files::tests::texture_mod("looks")).unwrap();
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
        let mut app = app(dir.path(), RoomMode::Pc);
        let file = dir.path().join("Moon (2).zip");
        std::fs::write(&file, mod_files::tests::code_mod("moon", true)).unwrap();
        app.open_mod_file(&file);
        let list = || mod_files::list(RoomMode::Pc, &dir.path().join("data")).0;
        assert_eq!(list(), [], "not before they say so");
        let package = app.pc_mods.adding.take().unwrap();
        app.settings.pc_mods = vec!["moon".into()];
        app.add_mod(&package);
        let added = list().pop().unwrap();
        assert_eq!((added.id.as_str(), app.settings.pc_mods.len()), ("moon", 0));

        // Another file for it keeps it on, and removing it turns it off.
        app.pc_mods.found = Some(Ok(vec![added.clone()]));
        app.settings.pc_mods = vec!["moon".into()];
        app.open_mod_file(&file);
        assert!(app.pc_mods.adding.is_none() && app.notice.take().unwrap().contains("already have"));
        std::fs::write(&file, mod_files::tests::code_mod("moon", false)).unwrap();
        app.open_mod_file(&file);
        let package = app.pc_mods.adding.take().unwrap();
        app.add_mod(&package);
        assert_eq!(app.settings.pc_mods, ["moon"]);
        app.pc_mods.found = Some(Ok(vec![added.clone()]));
        app.remove_mod(added.file.as_deref().unwrap());
        assert!(app.settings.pc_mods.is_empty() && list().is_empty());

        std::fs::write(&file, b"no").unwrap();
        app.open_mod_file(&file);
        assert!(app.error.unwrap().starts_with("Couldn't add Moon (2).zip. "));
    }
}
