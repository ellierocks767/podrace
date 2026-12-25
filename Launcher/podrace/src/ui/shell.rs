//! The sidebar and the banners every page shows.

use super::*;

const SPEEDRUN_URL: &str = "https://www.speedrun.com/lsw";
const GUIDES_URL: &str = "https://www.speedrun.com/lsw/guides";

impl App {
    pub(super) fn sidebar(&mut self, ui: &mut egui::Ui) {
        ui.horizontal(|ui| {
            ui.add_space(8.0);
            game_text(ui, "Podrace", 38.0, 0.0, ACCENT);
        });
        ui.add_space(6.0);
        self.game_switch(ui);
        ui.add_space(12.0);

        let active = self.codes.active().len();
        let play = if self.pc_starting || self.pc_game.is_some() || self.run.is_some() {
            Some("playing".to_string())
        } else {
            // The room's code, to read out from any page.
            self.lobby.as_ref().map(|l| l.code.clone().unwrap_or_else(|| "connecting".into()))
        };
        let replays = (self.playback.is_some() || self.pc_playback.is_some())
            .then(|| "playing".to_string());
        let mods = if self.settings.play_pc { self.mods_on().len() } else { 0 };
        let on = |n: usize| (n > 0).then(|| format!("{n} on"));
        let runs = if self.settings.play_pc {
            (Page::Mods, "Mods", on(mods))
        } else {
            (Page::Codes, "Gecko codes", on(active))
        };
        let pages = [
            (Page::Play, "Play", play),
            (Page::Replays, "Replays", replays),
            runs,
            (Page::Controls, "Controls", None),
            (Page::Settings, "Settings", None),
        ];
        ui.spacing_mut().item_spacing.y = 2.0;
        for (page, label, badge) in pages {
            if nav_item(ui, label, self.page == page, badge.as_deref()).clicked() {
                self.page = page;
            }
        }

        ui.add_space(14.0);
        for (label, url) in [("Leaderboards", SPEEDRUN_URL), ("Rules and guides", GUIDES_URL)] {
            if sidebar_link(ui, label).on_hover_text(url).clicked() {
                open_url(url);
            }
        }

        ui.with_layout(Layout::bottom_up(Align::Min), |ui| {
            ui.spacing_mut().item_spacing.y = 3.0;
            ui.spacing_mut().interact_size.y = 18.0;
            ui.horizontal(|ui| {
                ui.add_space(10.0);
                ui.label(
                    RichText::new(format!("Podrace {VERSION}"))
                        .small()
                        .color(FAINT),
                );
            });
            self.update_line(ui);
            ui.add_space(3.0);
            if let Some(l) = self.lobby.as_ref().filter(|l| l.offline) {
                let text = if l.reconnect.is_some() { "Reconnecting…" } else { "Room server lost" };
                status_line(ui, false, text);
            }
            let (ok, text) = self.game_status();
            status_line(ui, ok, &text);
        });
    }

    /// Whether the picked game's files are ready, in a few words.
    pub(super) fn game_status(&mut self) -> (bool, String) {
        if self.settings.play_pc {
            return match self.pc_install() {
                Some(Ok(_)) => (true, "PC folder ready".into()),
                Some(Err(_)) => (false, "Can't use this PC game".into()),
                None => (false, "No PC game chosen".into()),
            };
        }
        match &self.disc_id {
            Some(id) if id.game == disc::LSW1 => (true, format!("Disc ready, rev {}", id.revision)),
            Some(_) => (false, "Wrong disc".into()),
            None => (false, "No disc chosen".into()),
        }
    }

    /// Which game every page is about. A room holds it to the room's game.
    pub(super) fn game_switch(&mut self, ui: &mut egui::Ui) {
        let enabled = self.lobby.is_none();
        if segmented_switch(
            ui,
            "sidebar_game_switch",
            &mut self.settings.play_pc,
            "GameCube",
            "PC",
            enabled,
            "Leave the room to switch games.",
        ) {
            self.confirm_delete = None;
            self.confirm_states = None;
            self.start_from = None;
        }
    }

    /// A newer release, above the version: its download, or a button to put it in. Compatible
    /// launcher-only hotfixes (`ready.silent`) stay quiet here and apply automatically on close.
    pub(super) fn update_line(&mut self, ui: &mut egui::Ui) {
        let Some(status) = self.update.clone() else {
            return;
        };
        if matches!(&status, update::Status::Ready(ready) if ready.silent) {
            return;
        }
        match status {
            update::Status::Downloading(version) => {
                ui.horizontal(|ui| {
                    ui.add_space(6.0);
                    ui.spinner();
                    ui.add(
                        egui::Label::new(
                            RichText::new(format!("Downloading {version}"))
                                .small()
                                .color(WEAK),
                        )
                        .truncate(),
                    );
                });
            }
            update::Status::Ready(ready) => {
                let busy = self.busy_for_update();
                let btn = egui::Button::new(
                    RichText::new(format!("Restart for {}", ready.version))
                        .size(13.0)
                        .color(if busy { WEAK } else { ACCENT }),
                )
                .stroke(Stroke::new(1.0, ACCENT))
                .min_size(Vec2::new(ui.available_width(), 30.0));
                let clicked = ui
                    .add_enabled(!busy, btn)
                    .on_hover_text(format!("Install Podrace {} and open it again.", ready.version))
                    .on_disabled_hover_text(format!(
                        "Podrace {} installs when you close Podrace, or here once the game is closed.",
                        ready.version
                    ))
                    .clicked();
                if clicked {
                    self.restart_to_update(ui.ctx());
                }
            }
            update::Status::Manual(release) => {
                let btn = egui::Button::new(
                    RichText::new(format!("Get Podrace {}", release.version))
                        .size(13.0)
                        .color(ACCENT),
                )
                .stroke(Stroke::new(1.0, ACCENT))
                .min_size(Vec2::new(ui.available_width(), 30.0));
                let clicked = ui
                    .add(btn)
                    .on_hover_text("Open the release's page to download it.")
                    .clicked();
                if clicked {
                    open_url(&release.page);
                }
            }
            update::Status::Failed(error) => {
                ui.horizontal(|ui| {
                    ui.add_space(8.0);
                    ui.label(RichText::new("Update failed").small().color(BAD))
                        .on_hover_text(error);
                });
            }
        }
    }

    /// The error and notice above a page's content, each dismissible.
    pub(super) fn banners(&mut self, ui: &mut egui::Ui) {
        if let Some(error) = &self.error {
            if banner(ui, error, BAD) {
                self.error = None;
            }
        }
        if let Some(notice) = &self.notice {
            if banner(ui, notice, GOOD) {
                self.notice = None;
            }
        }
        if self.ask_share_shaders && self.settings.share_shaders.is_none() {
            let mut choice = None;
            banner_frame(ACCENT).show(ui, |ui| {
                ui.set_width(ui.available_width());
                ui.add(
                    egui::Label::new(RichText::new("Share your shaders?").strong().color(TEXT)).wrap(),
                );
                ui.add(
                    egui::Label::new(
                        RichText::new(
                            "Podrace can send the list of shaders your game compiled, so other \
                             runners' games compile them before a run instead of stuttering \
                             mid-run. It holds no names, saves or inputs. You can change this in \
                             Settings.",
                        )
                        .color(WEAK),
                    )
                    .wrap(),
                );
                ui.add_space(4.0);
                ui.horizontal(|ui| {
                    let share = egui::Button::new(RichText::new("Share").color(INK))
                        .fill(ACCENT)
                        .stroke(Stroke::NONE);
                    if ui.add(share).clicked() {
                        choice = Some(true);
                    }
                    if ui.button("Don't share").clicked() {
                        choice = Some(false);
                    }
                });
            });
            if let Some(share) = choice {
                self.settings.share_shaders = Some(share);
                self.ask_share_shaders = false;
                if share {
                    self.share_shaders_now();
                }
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn sidebar_fits_at_minimum_height_with_update_and_badges() {
        let dir = std::env::temp_dir().join(format!("podrace-sidebar-test-{}", std::process::id()));
        let dirs = settings::Dirs {
            config: dir.join("config"),
            data: dir.join("data"),
            user: dir.join("data/User"),
        };
        let mut codes = codes::Codes::default();
        codes.add(vec![
            Code {
                name: "A".into(),
                lines: "04123456 00000063".into(),
                enabled: true,
                ..Code::default()
            },
            Code {
                name: "B".into(),
                lines: "04123458 00000063".into(),
                enabled: true,
                ..Code::default()
            },
        ]);
        let mut app = App::assemble(
            dirs,
            settings::Settings::default(),
            codes,
            Some(disc::DiscId { game: disc::LSW1.into(), revision: 1 }),
            update::Install::Zip("/nowhere".into()),
            std::sync::mpsc::channel(),
            egui::Context::default(),
        );
        app.update = Some(update::Status::Ready(update::Ready {
            version: "0.8.1".into(),
            staged: std::path::PathBuf::from("/tmp/stage"),
            in_place: true,
            silent: false,
        }));
        let ctx = egui::Context::default();
        style(&ctx);
        let raw = egui::RawInput {
            screen_rect: Some(Rect::from_min_size(Pos2::ZERO, Vec2::new(820.0, 560.0))),
            ..Default::default()
        };
        let mut shapes = Vec::new();
        for _ in 0..2 {
            let mut out = ctx.run_ui(raw.clone(), |ui| app.draw(ui));
            out.textures_delta.clear();
            shapes = out.shapes;
        }
        let mut texts = Vec::new();
        fn collect(shape: &egui::epaint::Shape, texts: &mut Vec<(String, Rect)>) {
            match shape {
                egui::epaint::Shape::Text(t) => texts.push((
                    t.galley.text().to_string(),
                    t.galley.rect.translate(t.pos.to_vec2()),
                )),
                egui::epaint::Shape::Vec(v) => v.iter().for_each(|s| collect(s, texts)),
                _ => {}
            }
        }
        for clipped in &shapes {
            collect(&clipped.shape, &mut texts);
        }
        let find = |label: &str| {
            texts
                .iter()
                .find(|(t, r)| t == label && r.left() < 212.0)
                .unwrap_or_else(|| panic!("missing sidebar label {label:?}"))
                .1
        };
        let play = find("Play");
        let replays = find("Replays");
        let gecko = find("Gecko codes");
        let code_badge = find("2 on");
        let controls = find("Controls");
        let settings = find("Settings");
        let guides = find("Rules and guides");
        let status = find("Disc ready, rev 1");
        let update_btn = find("Restart for 0.8.1");
        let version = find(&format!("Podrace {VERSION}"));

        // Required nav order: Play, Replays, Gecko codes, Controls, Settings.
        assert!(play.top() < replays.top());
        assert!(replays.top() < gecko.top());
        assert!(gecko.top() < controls.top());
        assert!(controls.top() < settings.top());
        assert!((code_badge.center().y - gecko.center().y).abs() < 6.0);

        // The links and the bottom status and update block must not collide at 820x560.
        assert!(guides.bottom() + 10.0 < status.top(), "guides={guides:?} status={status:?}");
        assert!(status.bottom() < update_btn.top());
        assert!(update_btn.bottom() < version.top());
        assert!(version.bottom() <= 560.0);
        let _ = std::fs::remove_dir_all(&dir);
    }
}
