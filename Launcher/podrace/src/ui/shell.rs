//! The sidebar and the banners every page shows.

use super::*;

impl App {
    pub(super) fn sidebar(&mut self, ui: &mut egui::Ui) {
        ui.horizontal(|ui| {
            ui.add_space(10.0);
            game_text(ui, "Podrace", 46.0, 0.0, ACCENT);
        });
        ui.add_space(14.0);
        self.game_switch(ui);
        ui.add_space(14.0);
        let active = self.codes.active().len();
        let play = if self.pc_starting || self.pc_game.is_some() || self.run.is_some() {
            Some("playing".to_string())
        } else if self.lobby.is_some() {
            Some("in room".to_string())
        } else {
            None
        };
        let pages = [
            (Page::Play, "Play", play),
            (
                Page::Codes,
                "Gecko codes",
                (active > 0).then(|| active.to_string()),
            ),
            (
                Page::Replays,
                "Replays",
                (self.playback.is_some() || self.pc_playback.is_some()).then(|| "playing".to_string()),
            ),
            (Page::Settings, "Settings", None),
            (Page::Controls, "Controls", None),
        ];
        ui.spacing_mut().item_spacing.y = 2.0;
        for (page, label, badge) in pages {
            if page == Page::Codes && self.settings.play_pc {
                continue;
            }
            if nav_item(ui, label, self.page == page, badge.as_deref()).clicked() {
                self.page = page;
            }
        }

        ui.with_layout(Layout::bottom_up(Align::Min), |ui| {
            ui.spacing_mut().item_spacing.y = 4.0;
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
            ui.add_space(4.0);
            let (room_ok, room_text) = match &self.lobby {
                Some(l) if l.offline && l.reconnect.is_some() => {
                    (false, "Reconnecting to the room…".to_string())
                }
                Some(l) if l.offline => (false, "Room server lost".to_string()),
                Some(l) => match &l.code {
                    Some(code) => (true, format!("In room {code}")),
                    None => (false, "Connecting…".to_string()),
                },
                None => (true, "Not in a room".to_string()),
            };
            status_line(ui, room_ok, &room_text);
            let (disc_ok, disc_text) = self.game_status();
            status_line(ui, disc_ok, &disc_text);
        });
    }

    /// Whether the picked game's files are ready, in a few words.
    pub(super) fn game_status(&mut self) -> (bool, String) {
        if self.settings.play_pc {
            return match self.pc_install() {
                Some(Ok(_)) => (true, "PC game ready".into()),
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
        ui.add_enabled_ui(self.lobby.is_none(), |ui| {
            ui.horizontal(|ui| {
                for (pc, label) in [(false, "GameCube"), (true, "PC")] {
                    if tab_item(ui, label, self.settings.play_pc == pc, None)
                        .on_disabled_hover_text("Leave the room to switch games.")
                        .clicked()
                    {
                        self.settings.play_pc = pc;
                        self.confirm_delete = None;
                    }
                }
            });
        });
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
        ui.add_space(2.0);
        match status {
            update::Status::Downloading(version) => {
                ui.horizontal(|ui| {
                    ui.add_space(10.0);
                    ui.spinner();
                    ui.label(
                        RichText::new(format!("Downloading Podrace {version}"))
                            .small()
                            .color(WEAK),
                    );
                });
            }
            update::Status::Ready(ready) => {
                let busy = self.busy_for_update();
                let clicked = ui
                    .add_enabled(!busy, egui::Button::new(format!("Restart for {}", ready.version)))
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
                let clicked = ui
                    .button(format!("Get Podrace {}", release.version))
                    .on_hover_text("Open the release's page to download it.")
                    .clicked();
                if clicked {
                    open_url(&release.page);
                }
            }
            update::Status::Failed(error) => {
                ui.horizontal(|ui| {
                    ui.add_space(10.0);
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
