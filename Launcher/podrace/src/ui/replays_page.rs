//! The Replays page.

use super::*;
use std::path::{Path, PathBuf};

impl App {
    pub(super) fn replays_page(&mut self, ui: &mut egui::Ui) {
        let pc = self.settings.play_pc;
        if pc {
            self.load_pc_replays();
        } else {
            self.load_replays();
        }
        let installed = !pc || matches!(self.pc_install(), Some(Ok(_)));
        egui::ScrollArea::vertical().id_salt(("replays", pc)).auto_shrink([false, false]).show(ui, |ui| {
            page_body(ui, |ui| {
                let subtitle = if pc {
                    "Watch your saved PC runs."
                } else {
                    "Watch your saved GameCube runs."
                };
                page_header(ui, "Replays", subtitle, [Face::R2D2, Face::C3PO]);
                self.banners(ui);
                self.replay_toolbar(ui);
                if !installed {
                    banner_fixed(
                        ui,
                        "Choose the Japanese 1.0 PC game folder on Play to watch replays.",
                        ACCENT,
                    );
                }
                self.now_playing(ui);
                if let Some(action) = self.replay_list(ui, installed) {
                    self.replay_action(action);
                }
            });
        });
    }

    fn replay_toolbar(&mut self, ui: &mut egui::Ui) {
        let pc = self.settings.play_pc;
        // Two switches and the buttons don't fit on one row in a small window.
        let stacked = ui.available_width() < if pc { 600.0 } else { 500.0 };
        ui.horizontal(|ui| {
            ui.spacing_mut().item_spacing.x = 12.0;
            let settings = &mut self.settings;
            // Until it's picked, GameCube solo follows the one switch that used to cover both.
            let gc_solo = settings.gc_record_solo.get_or_insert(settings.save_replays);
            setting_switch(
                ui,
                "Save co-op runs",
                &mut settings.save_replays,
                "Save co-op runs as replays, in both games.",
            );
            ui.add_space(4.0);
            if pc {
                ui.add_enabled_ui(!self.pc_starting && self.pc_game.is_none(), |ui| {
                    record_solo_checkbox(ui, &mut settings.pc_record_solo);
                });
            } else {
                setting_switch(ui, "Save solo runs", gc_solo, "Save GameCube solo runs as replays.");
            }
            if !stacked {
                ui.with_layout(Layout::right_to_left(Align::Center), |ui| self.replay_buttons(ui, true));
            }
        });
        if pc {
            ui.add_space(-8.0);
            ui.label(
                RichText::new("The opening movies are skipped while recording solo runs.")
                    .small()
                    .color(WEAK),
            );
        }
        if stacked {
            ui.horizontal(|ui| self.replay_buttons(ui, false));
        }
    }

    /// Drawn from the right on a shared row, so the order flips to read the same either way.
    fn replay_buttons(&mut self, ui: &mut egui::Ui, from_right: bool) {
        let pc = self.settings.play_pc;
        let mut order = [0, 1, 2];
        if from_right {
            order.reverse();
        }
        for button in order {
            match button {
                0 if ui.button("Open folder").clicked() => {
                    let root = if pc { pc_replays::root } else { replays::root };
                    open_path(&root(&self.dirs.data));
                }
                1 if ui.button("Refresh").clicked() => self.refresh_replays(),
                2 if pc
                    && ui
                        .button("Import…")
                        .on_hover_text("Add a .podrace-pc file to your replays.")
                        .clicked() =>
                {
                    if let Some(src) = rfd::FileDialog::new()
                        .set_title("Import a PC replay")
                        .add_filter("Podrace PC replay", &[pc_replays::EXTENSION])
                        .pick_file()
                    {
                        self.import_pc_replay(&src);
                    }
                }
                _ => {}
            }
        }
    }

    fn refresh_replays(&mut self) {
        if self.settings.play_pc {
            self.invalidate_pc_replays();
            self.load_pc_replays();
        } else {
            self.invalidate_replays();
            self.load_replays();
        }
    }

    fn now_playing(&mut self, ui: &mut egui::Ui) {
        let (title, status, fraction) = if let Some(p) = &self.playback {
            let progress = (p.status == "seeking").then(|| {
                seek_progress(&p.detail).map_or(0.0, |(begin, at, target)| {
                    at.saturating_sub(begin) as f32 / target.saturating_sub(begin).max(1) as f32
                })
            });
            (&p.title, playback_status(p), progress)
        } else if let Some(p) = &self.pc_playback {
            let progress = pc_play_progress(&p.detail).map(|(at, total)| at as f32 / total.max(1) as f32);
            (&p.title, pc_playback_status(p), progress)
        } else {
            return;
        };
        let stop = card(ui, |ui| {
            ui.set_width(ui.available_width());
            let stop = ui
                .horizontal(|ui| {
                    let width = ui.available_width() - 72.0 - ui.spacing().item_spacing.x;
                    ui.vertical(|ui| {
                        ui.set_width(width);
                        heading(ui, &format!("Watching {title}"));
                        ui.label(RichText::new(status).color(WEAK));
                    });
                    ui.add_sized([72.0, 32.0], egui::Button::new("Stop")).clicked()
                })
                .inner;
            let pc = self.pc_playback.as_ref();
            let mismatch = pc.and_then(|p| p.mismatch.as_ref());
            if let Some(fraction) = fraction {
                ui.add(
                    egui::ProgressBar::new(fraction.clamp(0.0, 1.0))
                        .fill(if mismatch.is_some() { BAD } else { ACCENT })
                        .desired_height(8.0),
                );
            }
            if let Some(mismatch) = mismatch {
                ui.label(RichText::new(format!("Not as recorded: {mismatch}")).color(BAD));
            }
            if let Some(corrections) = pc.map(|p| &p.corrections) {
                if let Some(last) = corrections.last() {
                    let n = corrections.len();
                    let times = if n == 1 { "once".into() } else { format!("{n} times") };
                    ui.label(
                        RichText::new(format!(
                            "Resynced {times}, last at {}.",
                            crate::correction_time(last)
                        ))
                        .color(ACCENT),
                    );
                }
            }
            stop
        });
        if stop {
            if let Some(playback) = &mut self.playback {
                playback.stopping = true;
                playback.game.kill();
            } else {
                self.stop_pc_replay();
            }
        }
    }

    fn replay_list(&mut self, ui: &mut egui::Ui, installed: bool) -> Option<ReplayAction> {
        let pc = self.settings.play_pc;
        let count =
            if pc { self.pc_replays.as_ref().map(Vec::len) } else { self.replays.as_ref().map(Vec::len) };
        match count {
            None => {
                ui.spinner();
                return None;
            }
            Some(0) => {
                empty_replays(ui, &self.settings);
                return None;
            }
            _ => {}
        }
        let watching = self
            .playback
            .as_ref()
            .map(|p| p.plan.path.as_path())
            .or_else(|| self.pc_playback.as_ref().map(|p| p.path.as_path()));
        let blocked = if !installed {
            Some("Choose your PC game folder on Play first.")
        } else if self.lobby.is_some() || self.run.is_some() {
            Some("Leave the room to watch a replay.")
        } else if watching.is_some() {
            Some("Stop playback to watch another run.")
        } else if self.solo.is_some() || (pc && (self.pc_starting || self.pc_game.is_some())) {
            Some("Close the game to watch a replay.")
        } else {
            None
        };
        let mut action = None;
        let mut show = |ui: &mut egui::Ui, index, run: RunCard<'_>| {
            let can_delete = watching != Some(run.path);
            let confirming = if can_delete && self.confirm_delete.as_deref() == Some(run.path) {
                Some(Confirming::Delete)
            } else if self.confirm_states.as_deref() == Some(run.path) {
                Some(Confirming::States)
            } else {
                None
            };
            let picker = self.start_from.as_mut().filter(|s| s.path == run.path);
            if let Some(clicked) =
                replay_card(ui, &run, index, blocked, can_delete, confirming, picker)
            {
                action = Some(clicked);
            }
        };
        panel(ui, |ui| if pc {
            for (i, replay) in self.pc_replays.iter().flatten().enumerate() {
                show(ui, i, RunCard::pc(replay));
            }
        } else if let Some(list) = &self.replays {
            for row in replay_rows(list) {
                match row {
                    ReplayRow::Run(i) => show(ui, i, RunCard::gc(&list[i])),
                    ReplayRow::Resets(indices) => {
                        let key = &list[indices[0]].path;
                        let open = self.open_resets.contains(key);
                        let group: Vec<_> = indices.iter().map(|&i| &list[i]).collect();
                        if resets_card(ui, &group, open) {
                            if open {
                                self.open_resets.remove(key);
                            } else {
                                self.open_resets.insert(key.clone());
                            }
                        }
                        if open {
                            for &i in &indices {
                                show(ui, i, RunCard::gc(&list[i]));
                            }
                        }
                    }
                }
            }
        });
        action
    }

    fn replay_action(&mut self, action: ReplayAction) {
        let pc = self.settings.play_pc;
        match action {
            ReplayAction::Watch(index, title, trusted, from_frame) if pc => {
                self.confirm_states = None;
                self.start_from = None;
                self.play_pc_replay(index, title, trusted, from_frame);
            }
            ReplayAction::Watch(index, title, _, from_frame) => {
                self.start_from = None;
                self.play_replay(index, title, from_frame);
            }
            ReplayAction::OpenStartFrom(path) => {
                self.confirm_delete = None;
                self.confirm_states = None;
                if self.start_from.as_ref().is_some_and(|s| s.path == path) {
                    self.start_from = None;
                } else {
                    let (markers, rooms) = if pc {
                        (
                            pc_replays::timeline(&path).unwrap_or_default(),
                            pc_replays::rooms(&path).unwrap_or_default(),
                        )
                    } else {
                        (
                            replays::timeline(&path).unwrap_or_default(),
                            replays::rooms(&path).unwrap_or_default(),
                        )
                    };
                    self.start_from = Some(crate::StartFrom {
                        path,
                        markers,
                        rooms,
                        time_text: String::new(),
                    });
                }
            }
            ReplayAction::CloseStartFrom => {
                self.start_from = None;
            }
            ReplayAction::Folder(path) => open_path(&path),
            ReplayAction::Confirm(path) => {
                self.confirm_delete = path;
                self.confirm_states = None;
            }
            ReplayAction::ConfirmStates(path) => {
                self.confirm_states = path;
                self.confirm_delete = None;
            }
            ReplayAction::Delete(path) => {
                let result = if pc { pc_replays::delete(&path) } else { replays::delete(&path) };
                if let Err(e) = result {
                    self.error = Some(format!("Couldn't delete the replay: {e}"));
                }
                self.confirm_delete = None;
                self.refresh_replays();
            }
            ReplayAction::Export(src) => {
                let name = src.file_name().and_then(|n| n.to_str()).unwrap_or("replay.podrace-pc");
                if let Some(dst) = rfd::FileDialog::new()
                    .set_title("Export PC replay")
                    .set_file_name(name)
                    .add_filter("Podrace PC replay", &[pc_replays::EXTENSION])
                    .save_file()
                {
                    self.export_pc_replay(&src, &dst);
                }
            }
        }
    }
}

pub(super) fn record_solo_checkbox(ui: &mut egui::Ui, on: &mut bool) {
    setting_switch(
        ui,
        "Save solo runs",
        on,
        "Save PC solo runs as replays. The opening movies are skipped while recording.",
    );
}

fn empty_replays(ui: &mut egui::Ui, s: &settings::Settings) {
    let solo = if s.play_pc { s.pc_record_solo } else { s.gc_records_solo() };
    let note = match (s.save_replays, solo) {
        (true, true) => "Finish a run and it shows up here.",
        (true, false) => {
            "Finish a co-op run and it shows up here. Turn on Save solo runs to keep those too."
        }
        (false, true) => {
            "Finish a solo run and it shows up here. Turn on Save co-op runs to keep those too."
        }
        (false, false) => "Turn on saving for co-op or solo to keep your next run.",
    };
    card(ui, |ui| {
        ui.set_width(ui.available_width());
        heading(ui, "No replays yet");
        ui.label(RichText::new(note).color(WEAK));
        if s.play_pc {
            ui.label(RichText::new("You can also import a .podrace-pc file.").color(WEAK));
        }
    });
}

#[derive(Clone, Copy, PartialEq, Eq)]
pub(super) enum Confirming {
    Delete,
    States,
}

pub(super) enum ReplayAction {
    /// The run, what to call it, whether to load the game states saved in the file, and starting frame.
    Watch(usize, String, bool, u32),
    OpenStartFrom(PathBuf),
    CloseStartFrom,
    Folder(PathBuf),
    Export(PathBuf),
    Confirm(Option<PathBuf>),
    ConfirmStates(Option<PathBuf>),
    Delete(PathBuf),
}

pub(super) fn seek_progress(detail: &str) -> Option<(u32, u32, u32)> {
    let (begin, rest) = detail.split_once('/')?;
    let (at, target) = rest.split_once('/')?;
    Some((begin.parse().ok()?, at.parse().ok()?, target.parse().ok()?))
}
pub(super) enum ReplayRow {
    Run(usize),
    /// Back-to-back resets with the same partner (or solo), newest first.
    Resets(Vec<usize>),
}

/// The Replays page's rows: each run on its own, and each stretch of resets folded into one row.
pub(super) fn replay_rows(list: &[replays::Replay]) -> Vec<ReplayRow> {
    let mut rows = Vec::new();
    for (index, replay) in list.iter().enumerate() {
        if !replay.is_reset() {
            rows.push(ReplayRow::Run(index));
            continue;
        }
        if let Some(ReplayRow::Resets(group)) = rows.last_mut() {
            let last = &list[*group.last().unwrap()].meta;
            if last.solo == replay.meta.solo && last.partner == replay.meta.partner {
                group.push(index);
                continue;
            }
        }
        rows.push(ReplayRow::Resets(vec![index]));
    }
    rows
}

/// A folded stretch of resets. True when Show or Hide was clicked.
pub(super) fn resets_card(ui: &mut egui::Ui, group: &[&replays::Replay], open: bool) -> bool {
    let mut toggle = false;
    let newest = group[0];
    let oldest = group[group.len() - 1];
    let frames: u32 = group.iter().map(|r| r.frames).sum();
    let size: u64 = group.iter().map(|r| r.size).sum();
    let count = if group.len() == 1 { "1 reset".to_string() } else { format!("{} resets", group.len()) };
    let who = if newest.meta.solo {
        "Solo".to_string()
    } else if newest.meta.partner.is_empty() {
        "With your partner".to_string()
    } else {
        format!("With {}", newest.meta.partner)
    };
    let mut about = replays::date(oldest.meta.started);
    if group.len() > 1 {
        let (y0, m0, d0, ..) = replays::civil(oldest.meta.started);
        let (y1, m1, d1, h, mi, _) = replays::civil(newest.meta.started);
        if (y0, m0, d0) == (y1, m1, d1) {
            // "7 Dec 2026, 23:47 to 23:58 UTC"
            about.truncate(about.len() - " UTC".len());
            about.push_str(&format!(" to {h:02}:{mi:02} UTC"));
        } else {
            about.push_str(&format!(" to {}", replays::date(newest.meta.started)));
        }
    }
    let total = if group.len() > 1 { " total" } else { "" };
    about.push_str(&format!(
        "  ·  {}{total}  ·  {}",
        replays::duration(frames),
        replays::format_size(size)
    ));
    section(ui, |ui| {
        ui.spacing_mut().item_spacing.y = 3.0;
        ui.horizontal(|ui| {
            ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                toggle = ui.button(if open { "Hide" } else { "Show" }).clicked();
                ui.with_layout(Layout::left_to_right(Align::Center), |ui| {
                    ui.add(
                        egui::Label::new(
                            RichText::new(format!("{count}   ·   {who}")).font(display(21.0)).color(TEXT),
                        )
                        .truncate(),
                    );
                });
            });
        });
        ui.add(egui::Label::new(RichText::new(about).small().color(WEAK)).wrap());
    });
    toggle
}

pub(super) fn playback_status(playback: &crate::Playback) -> String {
    match playback.status.as_str() {
        "preparing" => format!("Preparing shaders {}", playback.detail),
        "seeking" => seek_progress(&playback.detail)
            .map(|(_, _, target)| format!("Seeking to {}", replays::duration(target)))
            .unwrap_or_else(|| "Seeking in the recording".to_string()),
        "playing" => "Playing in the game window.".to_string(),
        "paused" => "Paused in the game window.".to_string(),
        "ended" => playback.detail.clone(),
        _ => "Starting the game".to_string(),
    }
}

pub(super) fn pc_play_progress(detail: &str) -> Option<(u32, u32)> {
    let (at, total) = detail.split_once('/')?;
    Some((at.parse().ok()?, total.parse().ok()?))
}

pub(super) fn pc_playback_status(playback: &crate::PcPlayback) -> String {
    match playback.status.as_str() {
        "playing" => match pc_play_progress(&playback.detail) {
            Some((at, total)) => format!(
                "Playing in the game window ({} / {}).",
                replays::duration(at),
                replays::duration(total)
            ),
            None => format!("Playing in the game window ({}).", replays::duration(playback.total_frames)),
        },
        "ended" => playback.detail.clone(),
        _ => "Starting the PC game…".to_string(),
    }
}

pub(super) struct RunCard<'a> {
    path: &'a Path,
    folder: &'a Path,
    /// Who recorded it, if that may not be this player.
    by: Option<&'a str>,
    partner: Option<&'a str>,
    room: &'a str,
    started: u64,
    frames: u32,
    size: u64,
    version: &'a str,
    level: Option<&'static str>,
    badges: Vec<(String, Color32)>,
    /// The mods or Gecko codes that were on, on a line of their own so none is cut off.
    extras: Option<String>,
    pc: bool,
    playable: bool,
    warning: Option<String>,
    /// The file has game states that Podrace won't load without asking.
    asks: bool,
}

impl<'a> RunCard<'a> {
    pub(super) fn gc(replay: &'a replays::Replay) -> Self {
        let m = &replay.meta;
        let mut badges = Vec::new();
        for (enabled, label) in [
            (replay.is_reset(), "Reset"),
            (m.spectator, "Spectator"),
            (m.dual_core, "Dual core"),
            (m.fast_loads, "Fast loads"),
            (m.codes && replay.code_names.is_empty(), "Gecko codes"),
        ] {
            if enabled {
                badges.push((label.into(), WEAK));
            }
        }
        let codes = &replay.code_names;
        Self {
            path: &replay.path,
            folder: replay.folder(),
            by: None,
            partner: (!m.solo).then_some(&m.partner),
            room: &m.room,
            started: m.started,
            frames: replay.frames,
            size: replay.size,
            version: &m.version,
            level: replay.progress.and_then(|p| crate::chapters::name(p.furthest)),
            badges,
            extras: (!codes.is_empty()).then(|| format!("Gecko codes: {}", codes.join(", "))),
            pc: false,
            playable: true,
            warning: replay.warning(),
            asks: false,
        }
    }

    pub(super) fn pc(replay: &'a pc_replays::PcReplay) -> Self {
        let m = &replay.meta;
        let compat = replay.compatibility();
        let mut badges = Vec::new();
        if !compat.is_compatible() {
            badges.push(("Incompatible version".into(), BAD));
        }
        if let Some(label) = replay.desync_label() {
            badges.push((label, BAD));
        }
        if replay.truncated {
            badges.push(("Incomplete".into(), ACCENT));
        }
        if !m.solo {
            let delay = if m.delay == 0 { "Auto delay".into() } else { format!("Delay {}", m.delay) };
            badges.push((format!("Player {}", m.seat.min(1) + 1), WEAK));
            badges.push((delay, WEAK));
        }
        let mods: Vec<_> = replay.mods.iter().map(|used| used.label_in(m.solo)).collect();
        Self {
            path: &replay.path,
            folder: replay.folder(),
            by: (!replay.own && !m.me.is_empty()).then_some(&m.me),
            partner: (!m.solo).then_some(&m.partner),
            room: &m.room,
            started: m.started,
            frames: replay.frames,
            size: replay.size,
            version: &m.version,
            level: None,
            badges,
            extras: (!mods.is_empty()).then(|| format!("Mods: {}", mods.join(", "))),
            pc: true,
            playable: replay.can_play(),
            warning: compat.message(),
            asks: !replay.own && replay.can_play(),
        }
    }
}

pub(super) fn replay_card(
    ui: &mut egui::Ui,
    run: &RunCard<'_>,
    index: usize,
    blocked: Option<&str>,
    can_delete: bool,
    confirming: Option<Confirming>,
    start_from: Option<&mut crate::StartFrom>,
) -> Option<ReplayAction> {
    let mut action = None;
    let partner = run.partner.map(|name| if name.is_empty() { "your partner" } else { name });
    let who = match (run.by, partner) {
        (None, None) => "Solo".into(),
        (None, Some(p)) => format!("With {p}"),
        (Some(me), None) => format!("Solo by {me}"),
        (Some(me), Some(p)) => format!("{me} with {p}"),
    };
    let title = || match (run.pc, run.by, partner) {
        (false, _, None) => "your GameCube solo run".into(),
        (false, _, Some(p)) => format!("the GameCube run with {p}"),
        (true, by, partner) => {
            let whose = by.map_or("your".into(), |me| format!("{me}'s"));
            let run_with = partner.map_or("solo run".into(), |p| format!("run with {p}"));
            format!("{whose} PC {run_with} ({})", replays::date(run.started))
        }
    };
    section(ui, |ui| {
        ui.spacing_mut().item_spacing.y = 3.0;
        ui.horizontal(|ui| {
            ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                let label = if run.warning.is_some() { "Watch anyway" } else { "Watch" };
                let watch = egui::Button::new(label).min_size(Vec2::new(88.0, 32.0));
                let response = ui.add_enabled(blocked.is_none() && run.playable, watch);
                let reason = if !run.playable {
                    run.warning.as_deref().unwrap_or("This replay cannot be played.")
                } else {
                    blocked.unwrap_or_default()
                };
                if response.on_disabled_hover_text(reason).clicked() {
                    action = Some(ReplayAction::Watch(index, title(), false, 0));
                }
                ui.with_layout(Layout::left_to_right(Align::Center), |ui| {
                    ui.label(RichText::new(replays::duration(run.frames)).font(display(23.0)).color(ACCENT));
                    ui.separator();
                    ui.add(egui::Label::new(RichText::new(&who).font(display(21.0)).color(TEXT)).truncate());
                });
            });
        });
        let mut about = replays::date(run.started);
        if partner.is_some() && !run.room.is_empty() {
            about.push_str(&format!("   ·   Room {}", run.room));
        }
        if let Some(level) = run.level {
            about.push_str(&format!("   ·   Reached {level}"));
        }
        ui.add(egui::Label::new(RichText::new(about).color(WEAK)).wrap());
        if let Some(extras) = &run.extras {
            ui.add(egui::Label::new(RichText::new(extras).color(WEAK)).wrap());
        }
        if let Some(warning) = &run.warning {
            ui.add(egui::Label::new(RichText::new(warning).small().color(BAD)).wrap());
        }
        if confirming == Some(Confirming::States) {
            ui.add(
                egui::Label::new(
                    RichText::new(
                        "This loads the game states saved in the file wherever it plays differently. \
                         A file made to do harm could take over your PC that way, so only do this if \
                         you trust whoever made it.",
                    )
                    .color(ACCENT),
                )
                .wrap(),
            );
        }
        // Small buttons, so a short line: `horizontal` takes its height from here.
        ui.spacing_mut().interact_size.y = 24.0;
        ui.horizontal(|ui| {
            ui.spacing_mut().button_padding = Vec2::new(5.0, 2.0);
            ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                let quiet = |text: &str| egui::Button::new(RichText::new(text).color(WEAK)).frame(false);
                if confirming == Some(Confirming::States) {
                    let trust = egui::Button::new(RichText::new("I trust it, watch").color(ACCENT));
                    if ui.add_enabled(blocked.is_none(), trust).clicked() {
                        action = Some(ReplayAction::Watch(index, title(), true, 0));
                    }
                    if ui.button("Cancel").clicked() {
                        action = Some(ReplayAction::ConfirmStates(None));
                    }
                    return;
                }
                if confirming == Some(Confirming::Delete) {
                    if ui.button(RichText::new("Delete it").color(BAD)).clicked() {
                        action = Some(ReplayAction::Delete(run.path.to_owned()));
                    }
                    if ui.button("Keep").clicked() {
                        action = Some(ReplayAction::Confirm(None));
                    }
                } else if ui.add_enabled(can_delete, quiet("Delete")).clicked() {
                    action = Some(ReplayAction::Confirm(Some(run.path.to_owned())));
                }
                if ui.add(quiet("Folder")).on_hover_text("Open this recording's folder.").clicked() {
                    action = Some(ReplayAction::Folder(run.folder.to_path_buf()));
                }
                if run.playable
                    && ui
                        .add_enabled(blocked.is_none(), quiet("Start from…"))
                        .on_hover_text("Inspect room times or start playback from a chosen room or timestamp.")
                        .clicked()
                {
                    action = Some(ReplayAction::OpenStartFrom(run.path.to_owned()));
                }
                if run.pc
                    && ui
                        .add(quiet("Export…"))
                        .on_hover_text("Save a copy of this .podrace-pc replay.")
                        .clicked()
                {
                    action = Some(ReplayAction::Export(run.path.to_owned()));
                }
                if run.asks
                    && ui
                        .add_enabled(blocked.is_none(), quiet("Watch with corrections…"))
                        .on_hover_text("Put the game back to the recording wherever it plays differently.")
                        .clicked()
                {
                    action = Some(ReplayAction::ConfirmStates(Some(run.path.to_owned())));
                }
                let mut info = run.badges.clone();
                if run.size > 0 {
                    info.push((replays::format_size(run.size), WEAK));
                }
                if !run.version.is_empty() {
                    info.push((format!("Podrace {}", run.version), WEAK));
                }
                let mut line = egui::text::LayoutJob::default();
                for (i, (text, color)) in info.iter().enumerate() {
                    let font = FontId::proportional(13.0);
                    if i > 0 {
                        line.append("   ·   ", 0.0, egui::TextFormat::simple(font.clone(), WEAK));
                    }
                    line.append(text, 0.0, egui::TextFormat::simple(font, *color));
                }
                ui.with_layout(Layout::left_to_right(Align::Center), |ui| {
                    ui.add(egui::Label::new(line).truncate());
                });
            });
        });
        if let Some(picker) = start_from {
            ui.add_space(4.0);
            ui.separator();
            ui.add_space(2.0);
            let run_start = picker
                .rooms
                .iter()
                .find(|r| r.kind == replays::RoomKind::NewGame)
                .map(|r| r.start_frame);
            if let Some((ng, end)) = replays::any_percent_bounds(&picker.rooms) {
                ui.label(
                    RichText::new(format!(
                        "Any% run time (New Game -> Darth Maul): {}",
                        replays::format_split_time(end.saturating_sub(ng))
                    ))
                    .small()
                    .color(GOOD),
                );
                ui.add_space(2.0);
            }
            let room_rows: Vec<&replays::RoomSplit> =
                picker.rooms.iter().filter(|r| r.is_room()).collect();
            if !room_rows.is_empty() {
                ui.label(
                    RichText::new(format!("Rooms ({}) — click any room to jump there:", room_rows.len()))
                        .small()
                        .color(WEAK),
                );
                egui::ScrollArea::vertical()
                    .id_salt(("rooms_scroll", index))
                    .max_height(168.0)
                    .show(ui, |ui| {
                        ui.spacing_mut().item_spacing.y = 3.0;
                        for r in &room_rows {
                            let split = replays::format_split_time(r.duration_frames());
                            let at = match run_start {
                                Some(ng) if r.start_frame >= ng => {
                                    replays::duration(r.start_frame - ng)
                                }
                                _ => replays::duration(r.start_frame),
                            };
                            let text = format!("{}  ·  {}  (@ {at})", r.name, split);
                            if ui
                                .add_enabled(
                                    blocked.is_none(),
                                    egui::Button::new(RichText::new(text).small()),
                                )
                                .clicked()
                            {
                                action =
                                    Some(ReplayAction::Watch(index, title(), false, r.start_frame));
                            }
                        }
                    });
            } else {
                let mut chapters_seen: Vec<(&str, u32)> = Vec::new();
                for m in &picker.markers {
                    if m.kind == replays::MarkerKind::Level
                        && chapters_seen.last().is_none_or(|(last, _)| *last != m.label)
                    {
                        chapters_seen.push((m.label.as_str(), m.frame));
                    }
                }
                if !chapters_seen.is_empty() {
                    ui.horizontal_wrapped(|ui| {
                        ui.spacing_mut().item_spacing = Vec2::new(6.0, 4.0);
                        for (label, frame) in &chapters_seen {
                            let text = format!("{label} ({})", replays::duration(*frame));
                            if ui
                                .add_enabled(
                                    blocked.is_none(),
                                    egui::Button::new(RichText::new(text).small()),
                                )
                                .clicked()
                            {
                                action = Some(ReplayAction::Watch(index, title(), false, *frame));
                            }
                        }
                    });
                }
            }
            ui.horizontal(|ui| {
                ui.label(RichText::new("Time:").small().color(WEAK));
                let edit = ui.add(
                    egui::TextEdit::singleline(&mut picker.time_text)
                        .desired_width(84.0)
                        .hint_text("m:ss"),
                );
                let parsed = replays::parse_time(&picker.time_text)
                    .map(|f| f.min(run.frames.saturating_sub(1)));
                let enter = edit.lost_focus() && ui.input(|i| i.key_pressed(egui::Key::Enter));
                if ui
                    .add_enabled(blocked.is_none() && parsed.is_some(), egui::Button::new("Watch from time"))
                    .clicked()
                    || (enter && blocked.is_none() && parsed.is_some())
                {
                    if let Some(frame) = parsed {
                        action = Some(ReplayAction::Watch(index, title(), false, frame));
                    }
                }
                if ui.button("Close").clicked() {
                    action = Some(ReplayAction::CloseStartFrom);
                }
            });
        }
    });
    action
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::ui::tests::rendered_text;

    #[test]
    fn recording_switches_and_delete_confirmation_fit_at_minimum_width() {
        let dir = tempfile::tempdir().unwrap();
        let mut app = previews::app(dir.path(), true);
        for pc in [false, true] {
            app.settings.play_pc = pc;
            app.confirm_delete = Some(if pc {
                app.pc_replays.as_ref().unwrap()[0].path.clone()
            } else {
                app.replays.as_ref().unwrap()[0].path.clone()
            });
            let texts = rendered_text(624.0, 1400.0, |ui| {
                app.replay_toolbar(ui);
                app.replay_list(ui, true);
            });
            let has = |label| texts.iter().any(|(t, _)| t == label);
            for label in ["Import…", "Export…", "Watch with corrections…"] {
                assert_eq!(has(label), pc);
            }
            for label in ["Save co-op runs", "Save solo runs", "Open folder", "Refresh", "Delete it", "Keep", "Watch"] {
                assert!(has(label), "missing {label}");
            }
            for (label, rect) in &texts {
                assert!(rect.right() <= 584.0, "{label} overflowed: {rect:?}");
            }
        }
    }

    #[test]
    fn start_from_picker_fits_at_minimum_width_for_both_games() {
        let dir = tempfile::tempdir().unwrap();
        let mut app = previews::app(dir.path(), true);
        for pc in [false, true] {
            app.settings.play_pc = pc;
            let path = if pc {
                app.pc_replays.as_ref().unwrap()[0].path.clone()
            } else {
                app.replays.as_ref().unwrap()[0].path.clone()
            };
            app.start_from = Some(crate::StartFrom {
                path,
                markers: vec![
                    replays::Marker {
                        frame: 638,
                        kind: replays::MarkerKind::Level,
                        level: 123,
                        label: "Dexter's Diner".into(),
                    },
                    replays::Marker {
                        frame: 2762,
                        kind: replays::MarkerKind::Level,
                        level: 2,
                        label: "Negotiations".into(),
                    },
                    replays::Marker {
                        frame: 3812,
                        kind: replays::MarkerKind::Level,
                        level: 8,
                        label: "Invasion of Naboo".into(),
                    },
                ],
                rooms: vec![
                    replays::RoomSplit {
                        start_frame: 10,
                        end_frame: 0,
                        level: 124,
                        kind: replays::RoomKind::NewGame,
                        flags: replays::ROOM_FLAG_ANY_PERCENT,
                        name: "New Game".into(),
                    },
                    replays::RoomSplit {
                        start_frame: 2762,
                        end_frame: 3240,
                        level: 0,
                        kind: replays::RoomKind::Split,
                        flags: replays::ROOM_FLAG_ANY_PERCENT,
                        name: "Negotiations · Room 1".into(),
                    },
                    replays::RoomSplit {
                        start_frame: 3240,
                        end_frame: 3750,
                        level: 2,
                        kind: replays::RoomKind::ChapterEnd,
                        flags: replays::ROOM_FLAG_ANY_PERCENT,
                        name: "Negotiations · Hangar".into(),
                    },
                ],
                time_text: "0:46".into(),
            });
            let texts = rendered_text(624.0, 1400.0, |ui| {
                app.replay_toolbar(ui);
                app.replay_list(ui, true);
            });
            let has = |label| texts.iter().any(|(t, _)| t == label);
            for label in ["Start from…", "Watch from time", "Close"] {
                assert!(has(label), "pc={pc}: missing {label}");
            }
            assert!(
                texts.iter().any(|(t, _)| t.contains("Negotiations · Room 1")),
                "pc={pc}: missing room split row"
            );
            for (label, rect) in &texts {
                assert!(rect.right() <= 584.0, "pc={pc}: {label} overflowed: {rect:?}");
            }
        }
    }
}
