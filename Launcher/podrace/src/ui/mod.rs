//! Barlow for body text and Podrace Menu for titles, headings, seat badges and room codes.

use eframe::egui::{
    self, Align, Align2, Color32, CornerRadius, FontFamily, FontId, Layout, Margin, Pos2, Rect,
    RichText, Sense, Stroke, Vec2,
};
use podrace_proto::{normalize_code, ClientMsg};

use crate::art;
use crate::codes::{self, Code};
use crate::game_art::Face;
use crate::settings::{self, DEFAULT_SERVER};
use crate::{
    adapter, controls, describe_path, disc, game, open_path, open_url, pc, pc_linux, pc_replays,
    replays, update, App, Page, RoomMode, VERSION,
};

mod backdrop;
mod codes_page;
mod controls_page;
mod mods_page;
mod pc_display;
mod play;
mod replays_page;
mod room;
mod run_options;
mod settings_page;
mod shell;
mod theme;
mod widgets;
#[cfg(test)]
pub(crate) mod previews;
#[cfg(test)]
mod tests;

use backdrop::{band, face, logo_band};
#[cfg(test)]
use controls_page::*;
#[cfg(test)]
use replays_page::*;
use settings_page::*;
use theme::*;
use widgets::*;
pub use controls_page::PcBinding;
pub use theme::style;

impl eframe::App for App {
    fn logic(&mut self, ctx: &egui::Context, _frame: &mut eframe::Frame) {
        while let Ok(event) = self.events_rx.try_recv() {
            self.handle(event);
        }
        self.reconnect_room(ctx);
    }

    fn ui(&mut self, ui: &mut egui::Ui, _frame: &mut eframe::Frame) {
        let games = (self.settings.pc_game.clone(), self.settings.disc.clone());
        crate::game_art::update(ui.ctx(), games);
        self.draw(ui);
        if self.settings != self.saved {
            self.settings.save(&self.dirs);
            self.saved = self.settings.clone();
            self.sync_host_room_settings();
        }
    }

    fn on_exit(&mut self, _gl: Option<&eframe::glow::Context>) {
        self.settings.save(&self.dirs);
        self.codes.save(&self.dirs);
        if let Some(run) = &mut self.run {
            run.stop("the other player closed Podrace");
        }
        if let Some(playback) = &self.playback {
            playback.game.kill();
        }
        if let Some(playback) = &mut self.pc_playback {
            playback.stopping = true;
            if let Some(game) = &playback.game {
                game.stop("closed");
            }
        }
        if let Some(solo) = &self.solo {
            solo.game.kill();
        }
        self.update_on_exit();
    }
}

impl App {
    /// The whole window: the sidebar, then the open page for the picked game.
    fn draw(&mut self, ui: &mut egui::Ui) {
        // A room is for one game, so the pages stay on it until you leave.
        if let Some(lobby) = &self.lobby {
            self.settings.play_pc = lobby.mode == RoomMode::Pc;
        }
        // Gecko codes are for the GameCube game.
        if self.page == Page::Codes && self.settings.play_pc {
            self.page = Page::Mods;
        }
        if self.mods(self.shown_game()).found.is_none() {
            self.load_mods(self.shown_game());
        }
        egui::Panel::left("nav")
            .exact_size(212.0)
            .resizable(false)
            .show_separator_line(false)
            .frame(egui::Frame::new().fill(SIDEBAR).inner_margin(Margin {
                left: 14,
                right: 14,
                top: 14,
                bottom: 12,
            }))
            .show(ui, |ui| {
                let (before, game) = (self.page, self.shown_game());
                self.sidebar(ui);
                let opened = self.page == Page::Play && before != Page::Play;
                let (now, switched) = (self.shown_game(), self.shown_game() != game);
                if self.page == Page::Mods && (before != Page::Mods || switched) {
                    self.load_mods(now);
                    let list = self.mods_mut(now);
                    (list.adding, list.removing) = (None, None);
                }
                if before == Page::Mods && (self.page != Page::Mods || switched) {
                    self.notice = None;
                }
                if opened || ui.input(|i| i.events.contains(&egui::Event::WindowFocused(true))) {
                    self.recheck_pc_install();
                }
            });
        self.pc_controls_shown = false;
        egui::CentralPanel::default()
            .frame(egui::Frame::new().fill(BG))
            .show(ui, |ui| {
                match self.page {
                    Page::Play => self.play_page(ui),
                    Page::Codes => self.codes_page(ui),
                    Page::Mods => self.mods_page(ui),
                    Page::Replays => self.replays_page(ui),
                    Page::Settings => self.settings_page(ui),
                    Page::Controls => self.controls_page(ui),
                }
            });
        if !self.pc_controls_shown {
            self.pc_pads = None;
            self.pc_binding = None;
        }
    }
}
