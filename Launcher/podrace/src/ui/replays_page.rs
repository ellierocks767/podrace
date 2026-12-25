//! The Replays page.

use super::*;

impl App {
    pub(super) fn replays_page(&mut self, ui: &mut egui::Ui) {
        egui::Frame::new()
            .inner_margin(Margin {
                left: 40,
                right: 40,
                top: 22,
                bottom: 0,
            })
            .show(ui, |ui| {
                ui.set_max_width(ui.available_width().min(1040.0));
                ui.horizontal(|ui| {
                    ui.spacing_mut().item_spacing.x = 4.0;
                    for (pc, label, hover, playing) in [
                        (
                            false,
                            "YG Dolphin",
                            "Saved runs from the GameCube release, played through Podrace Dolphin.",
                            self.playback.is_some(),
                        ),
                        (
                            true,
                            "GGPO (PC)",
                            "Saved runs from the Japanese PC release.",
                            self.pc_playback.is_some(),
                        ),
                    ] {
                        let badge = playing.then_some("playing");
                        if tab_item(ui, label, self.settings.replays_pc == pc, badge)
                            .on_hover_text(hover)
                            .clicked()
                        {
                            self.settings.replays_pc = pc;
                            self.confirm_delete = None;
                        }
                    }
                });
                let tabs = ui.min_rect();
                ui.painter().hline(
                    tabs.left()..=tabs.left() + ui.max_rect().width(),
                    tabs.bottom() + 0.5,
                    Stroke::new(1.0, EDGE),
                );
            });
        ui.add_space(-22.0);
        if self.settings.replays_pc {
            self.pc_replays_view(ui);
        } else {
            self.gc_replays_view(ui);
        }
    }

    pub(super) fn gc_replays_view(&mut self, ui: &mut egui::Ui) {
        self.load_replays();
        let mut play: Option<(usize, String)> = None;
        let mut stop = false;
        let mut refresh = false;
        let mut open_folder: Option<std::path::PathBuf> = None;
        let mut delete: Option<std::path::PathBuf> = None;
        let mut confirm: Option<Option<std::path::PathBuf>> = None;
        egui::ScrollArea::vertical()
            .auto_shrink([false, false])
            .show(ui, |ui| {
                page_body(ui, |ui| {
                    page_header(ui, "Replays", "Watch your saved GameCube runs.");
                    self.banners(ui);
                    if let Some(playback) = &self.playback {
                        card(ui, |ui| {
                            ui.set_width(ui.available_width());
                            ui.horizontal(|ui| {
                                let stop_width = 60.0;
                                let text_width = (ui.available_width()
                                    - stop_width
                                    - ui.spacing().item_spacing.x)
                                    .max(0.0);
                                ui.vertical(|ui| {
                                    ui.set_width(text_width);
                                    let title = format!("Watching {}", playback.title);
                                    ui.label(RichText::new(title).font(display(21.0)).color(TEXT));
                                    ui.label(RichText::new(playback_status(playback)).color(WEAK));
                                });
                                stop = ui
                                    .add_sized(
                                        [stop_width, ui.spacing().interact_size.y],
                                        egui::Button::new("Stop"),
                                    )
                                    .clicked();
                            });
                            if playback.status == "seeking" {
                                let fraction = seek_progress(&playback.detail)
                                    .map(|(begin, at, target)| {
                                        at.saturating_sub(begin) as f32
                                            / target.saturating_sub(begin).max(1) as f32
                                    })
                                    .unwrap_or(0.0);
                                ui.add(
                                    egui::ProgressBar::new(fraction)
                                        .fill(ACCENT)
                                        .desired_height(8.0),
                                );
                            }
                        });
                    }
                    ui.horizontal(|ui| {
                        ui.checkbox(&mut self.settings.save_replays, "Save replays");
                        if ui.button("Open the replays folder").clicked() {
                            open_folder = Some(replays::root(&self.dirs.data));
                        }
                        refresh = ui.button("Refresh").clicked();
                    });
                    let can_watch = self.lobby.is_none()
                        && self.solo.is_none()
                        && self.playback.is_none()
                        && self.pc_playback.is_none();
                    let list = self.replays.as_deref().unwrap_or(&[]);
                    if self.replays.is_none() {
                        ui.spinner();
                    } else if list.is_empty() {
                        card(ui, |ui| {
                            ui.set_width(ui.available_width());
                            heading(ui, "No replays yet");
                            ui.label(
                                RichText::new("Runs you play from now on are saved here.")
                                    .color(WEAK),
                            );
                        });
                    }
                    let mut show = |ui: &mut egui::Ui, index: usize| {
                        let replay = &list[index];
                        let can_delete = self
                            .playback
                            .as_ref()
                            .is_none_or(|playback| playback.plan.path != replay.path);
                        let confirming =
                            can_delete && self.confirm_delete.as_ref() == Some(&replay.path);
                        match replay_card(ui, replay, can_watch, can_delete, confirming) {
                            ReplayAction::None => {}
                            ReplayAction::Watch(title) => play = Some((index, title)),
                            ReplayAction::Folder => open_folder = Some(replay.folder().to_path_buf()),
                            ReplayAction::ConfirmDelete => confirm = Some(Some(replay.path.clone())),
                            ReplayAction::Keep => confirm = Some(None),
                            ReplayAction::Delete => delete = Some(replay.path.clone()),
                        }
                    };
                    for row in replay_rows(list) {
                        match row {
                            ReplayRow::Run(index) => show(ui, index),
                            ReplayRow::Resets(indices) => {
                                let key = list[indices[0]].path.clone();
                                let open = self.open_resets.contains(&key);
                                let group: Vec<&replays::Replay> =
                                    indices.iter().map(|&i| &list[i]).collect();
                                if resets_card(ui, &group, open) {
                                    if open {
                                        self.open_resets.remove(&key);
                                    } else {
                                        self.open_resets.insert(key);
                                    }
                                }
                                if open {
                                    ui.indent(("resets", indices[0]), |ui| {
                                        for &index in &indices {
                                            show(ui, index);
                                        }
                                    });
                                }
                            }
                        }
                    }
                });
            });
        if stop {
            if let Some(playback) = &mut self.playback {
                playback.stopping = true;
                playback.game.kill();
            }
        }
        if let Some(confirm) = confirm {
            self.confirm_delete = confirm;
        }
        if let Some(path) = delete {
            if let Err(e) = replays::delete(&path) {
                self.error = Some(format!("Couldn't delete the replay: {e}"));
            }
            self.confirm_delete = None;
            refresh = true;
        }
        if let Some(path) = open_folder {
            open_path(&path);
        }
        if refresh {
            self.invalidate_replays();
            self.load_replays();
        }
        if let Some((index, title)) = play {
            self.play_replay(index, title);
        }
    }

    pub(super) fn pc_replays_view(&mut self, ui: &mut egui::Ui) {
        self.load_pc_replays();
        let has_pc_install = matches!(self.pc_install(), Some(Ok(_)));
        let mut play: Option<(usize, String)> = None;
        let mut stop = false;
        let mut refresh = false;
        let mut do_import = false;
        let mut export_path: Option<std::path::PathBuf> = None;
        let mut open_folder: Option<std::path::PathBuf> = None;
        let mut delete: Option<std::path::PathBuf> = None;
        let mut confirm: Option<Option<std::path::PathBuf>> = None;
        egui::ScrollArea::vertical()
            .auto_shrink([false, false])
            .show(ui, |ui| {
                page_body(ui, |ui| {
                    page_header(
                        ui,
                        "PC Replays",
                        "Watch your saved PC runs. Playback uses each replay's recorded saves and never touches yours.",
                    );
                    self.banners(ui);
                    if !has_pc_install {
                        banner_fixed(
                            ui,
                            "Choose your Japanese 1.0 PC game folder on the Play → GGPO tab to watch PC replays.",
                            ACCENT,
                        );
                    }
                    if let Some(playback) = &self.pc_playback {
                        card(ui, |ui| {
                            ui.set_width(ui.available_width());
                            ui.horizontal(|ui| {
                                let stop_width = 60.0;
                                let text_width = (ui.available_width()
                                    - stop_width
                                    - ui.spacing().item_spacing.x)
                                    .max(0.0);
                                ui.vertical(|ui| {
                                    ui.set_width(text_width);
                                    let title = format!("Watching {}", playback.title);
                                    ui.label(RichText::new(title).font(display(21.0)).color(TEXT));
                                    ui.label(
                                        RichText::new(pc_playback_status(playback)).color(WEAK),
                                    );
                                });
                                stop = ui
                                    .add_sized(
                                        [stop_width, ui.spacing().interact_size.y],
                                        egui::Button::new("Stop"),
                                    )
                                    .clicked();
                            });
                            if let Some((at, total)) = pc_play_progress(&playback.detail) {
                                let fraction =
                                    (at as f32 / total.max(1) as f32).clamp(0.0, 1.0);
                                ui.add(
                                    egui::ProgressBar::new(fraction)
                                        .fill(if playback.mismatch.is_some() {
                                            BAD
                                        } else {
                                            ACCENT
                                        })
                                        .desired_height(8.0),
                                );
                            }
                            if let Some(mismatch) = &playback.mismatch {
                                ui.add(
                                    egui::Label::new(
                                        RichText::new(format!("Not as recorded: {mismatch}"))
                                            .color(BAD),
                                    )
                                    .wrap(),
                                );
                            }
                            if let Some(last) = playback.corrections.last() {
                                let n = playback.corrections.len();
                                let times = if n == 1 { "once".into() } else { format!("{n} times") };
                                ui.add(
                                    egui::Label::new(
                                        RichText::new(format!(
                                            "Put back to the recording {times}, last at {}.",
                                            crate::correction_time(last)
                                        ))
                                        .color(ACCENT),
                                    )
                                    .wrap(),
                                );
                            }
                        });
                    }
                    ui.horizontal_wrapped(|ui| {
                        ui.checkbox(&mut self.settings.save_replays, "Save co-op replays")
                            .on_hover_text("Save each linked PC co-op run to watch again.");
                        record_solo_checkbox(ui, &mut self.settings.pc_record_solo);
                        if ui.button("Import…").clicked() {
                            do_import = true;
                        }
                        if ui.button("Open the replays folder").clicked() {
                            open_folder = Some(pc_replays::root(&self.dirs.data));
                        }
                        refresh = ui.button("Refresh").clicked();
                    });
                    let can_watch = has_pc_install
                        && self.lobby.is_none()
                        && self.solo.is_none()
                        && self.playback.is_none()
                        && self.pc_playback.is_none()
                        && !self.pc_starting
                        && self.pc_game.is_none();
                    let list = self.pc_replays.as_deref().unwrap_or(&[]);
                    if self.pc_replays.is_none() {
                        ui.spinner();
                    } else if list.is_empty() {
                        card(ui, |ui| {
                            ui.set_width(ui.available_width());
                            heading(ui, "No PC replays yet");
                            ui.label(
                                RichText::new(
                                    "Linked PC co-op runs you play from now on are saved here, and solo runs when you turn that on. You can also import a .podrace-pc file.",
                                )
                                .color(WEAK),
                            );
                        });
                    }
                    for (index, replay) in list.iter().enumerate() {
                        let can_delete = self
                            .pc_playback
                            .as_ref()
                            .is_none_or(|playback| playback.path != replay.path);
                        let confirming =
                            can_delete && self.confirm_delete.as_ref() == Some(&replay.path);
                        match pc_replay_card(
                            ui,
                            replay,
                            can_watch,
                            has_pc_install,
                            can_delete,
                            confirming,
                        ) {
                            PcReplayAction::None => {}
                            PcReplayAction::Watch(title) => play = Some((index, title)),
                            PcReplayAction::Export => export_path = Some(replay.path.clone()),
                            PcReplayAction::Folder => {
                                open_folder = Some(replay.folder().to_path_buf())
                            }
                            PcReplayAction::ConfirmDelete => {
                                confirm = Some(Some(replay.path.clone()))
                            }
                            PcReplayAction::Keep => confirm = Some(None),
                            PcReplayAction::Delete => delete = Some(replay.path.clone()),
                        }
                    }
                });
            });
        if stop {
            self.stop_pc_replay();
        }
        if do_import {
            if let Some(src) = rfd::FileDialog::new()
                .set_title("Import a PC replay")
                .add_filter("Podrace PC replay", &[pc_replays::EXTENSION])
                .pick_file()
            {
                self.import_pc_replay(&src);
            }
        }
        if let Some(src) = export_path {
            let default_name = src
                .file_name()
                .and_then(|n| n.to_str())
                .unwrap_or("replay.podrace-pc");
            if let Some(dst) = rfd::FileDialog::new()
                .set_title("Export PC replay")
                .set_file_name(default_name)
                .add_filter("Podrace PC replay", &[pc_replays::EXTENSION])
                .save_file()
            {
                self.export_pc_replay(&src, &dst);
            }
        }
        if let Some(confirm) = confirm {
            self.confirm_delete = confirm;
        }
        if let Some(path) = delete {
            if let Err(e) = pc_replays::delete(&path) {
                self.error = Some(format!("Couldn't delete the replay: {e}"));
            }
            self.confirm_delete = None;
            refresh = true;
        }
        if let Some(path) = open_folder {
            open_path(&path);
        }
        if refresh {
            self.invalidate_pc_replays();
            self.load_pc_replays();
        }
        if let Some((index, title)) = play {
            self.play_pc_replay(index, title);
        }
    }
}

pub(super) fn seek_progress(detail: &str) -> Option<(u32, u32, u32)> {
    let (begin, rest) = detail.split_once('/')?;
    let (at, target) = rest.split_once('/')?;
    Some((begin.parse().ok()?, at.parse().ok()?, target.parse().ok()?))
}

pub(super) enum ReplayAction {
    None,
    Watch(String),
    Folder,
    ConfirmDelete,
    Keep,
    Delete,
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
    let count = if group.len() == 1 {
        "1 reset".to_string()
    } else {
        format!("{} resets", group.len())
    };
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
    about.push_str(&format!(
        "  ·  {} in all  ·  {}  ·  None got past the first level",
        replays::duration(frames),
        replays::format_size(size)
    ));
    card(ui, |ui| {
        ui.set_width(ui.available_width());
        ui.horizontal(|ui| {
            heading(ui, &format!("{who}: {count}"));
            ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                toggle = ui.button(if open { "Hide" } else { "Show" }).clicked();
            });
        });
        ui.add(egui::Label::new(RichText::new(about).small().color(WEAK)).wrap());
    });
    toggle
}

pub(super) fn replay_card(
    ui: &mut egui::Ui,
    replay: &replays::Replay,
    can_watch: bool,
    can_delete: bool,
    confirming: bool,
) -> ReplayAction {
    let mut action = ReplayAction::None;
    let meta = &replay.meta;
    let partner = if meta.partner.is_empty() {
        "your partner"
    } else {
        &meta.partner
    };
    let date = replays::date(meta.started);
    card(ui, |ui| {
        ui.set_width(ui.available_width());
        let mut about = format!("{date}  ·  {}", replays::duration(replay.frames));
        if replay.is_reset() {
            about.push_str("  ·  Reset");
        }
        if replay.size > 0 {
            about.push_str(&format!("  ·  {}", replays::format_size(replay.size)));
        }
        if !meta.version.is_empty() {
            about.push_str(&format!("  ·  Podrace {}", meta.version));
        }
        if meta.spectator {
            about.push_str("  ·  Spectator");
        }
        if meta.dual_core {
            about.push_str("  ·  Dual core");
        }
        if meta.fast_loads {
            about.push_str("  ·  Fast loads");
        }
        if meta.codes {
            about.push_str("  ·  Gecko codes on");
        }
        ui.horizontal(|ui| {
            if meta.solo {
                heading(ui, "Solo");
            } else {
                heading(ui, &format!("With {partner}"));
            }
            ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                if confirming {
                    if ui.button(RichText::new("Delete it").color(BAD)).clicked() {
                        action = ReplayAction::Delete;
                    }
                    if ui.button("Keep").clicked() {
                        action = ReplayAction::Keep;
                    }
                } else if ui
                    .add_enabled(can_delete, egui::Button::new("Delete"))
                    .clicked()
                {
                    action = ReplayAction::ConfirmDelete;
                }
                if ui.button("Folder").clicked() {
                    action = ReplayAction::Folder;
                }
                if ui
                    .add_enabled(can_watch, egui::Button::new("Watch"))
                    .clicked()
                {
                    let title = if meta.solo {
                        "your solo run".to_string()
                    } else {
                        format!("the run with {partner}")
                    };
                    action = ReplayAction::Watch(title);
                }
            });
        });
        ui.add(egui::Label::new(RichText::new(about).small().color(WEAK)).wrap());
    });
    action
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

pub(super) fn record_solo_checkbox(ui: &mut egui::Ui, on: &mut bool) {
    ui.checkbox(on, "Record solo runs").on_hover_text(
        "Save each run you play locally as a replay. Level music and the opening movies are off \
         while recording, so it plays back the same every time.",
    );
}

pub(super) fn pc_playback_status(playback: &crate::PcPlayback) -> String {
    match playback.status.as_str() {
        "playing" => match pc_play_progress(&playback.detail) {
            Some((at, total)) => format!(
                "Playing in the game window ({} / {}).",
                replays::duration(at),
                replays::duration(total)
            ),
            None => format!(
                "Playing in the game window ({}).",
                replays::duration(playback.total_frames)
            ),
        },
        "ended" => playback.detail.clone(),
        _ => "Starting the PC game…".to_string(),
    }
}

pub(super) enum PcReplayAction {
    None,
    Watch(String),
    Export,
    Folder,
    ConfirmDelete,
    Keep,
    Delete,
}

pub(super) fn pc_replay_card(
    ui: &mut egui::Ui,
    replay: &pc_replays::PcReplay,
    can_watch: bool,
    has_pc_install: bool,
    can_delete: bool,
    confirming: bool,
) -> PcReplayAction {
    let mut action = PcReplayAction::None;
    let meta = &replay.meta;
    let compat = replay.compatibility();
    let partner = if meta.partner.is_empty() {
        "your partner"
    } else {
        &meta.partner
    };
    let date = replays::date(meta.started);
    card(ui, |ui| {
        ui.set_width(ui.available_width());
        let mut about = format!("{date}  ·  {}", replays::duration(replay.frames));
        if replay.size > 0 {
            about.push_str(&format!("  ·  {}", replays::format_size(replay.size)));
        }
        if !meta.version.is_empty() {
            about.push_str(&format!("  ·  Podrace {}", meta.version));
        }
        if !meta.solo {
            about.push_str(&format!("  ·  P{}", meta.seat.min(1) + 1));
            if meta.delay == 0 {
                about.push_str("  ·  Auto delay");
            } else {
                about.push_str(&format!("  ·  Delay {}", meta.delay));
            }
        }
        if meta.baby_menu {
            about.push_str("  ·  Baby menu");
        }
        ui.horizontal(|ui| {
            if meta.solo {
                heading(ui, "Solo");
            } else {
                heading(ui, &format!("With {partner}"));
            }
            if !compat.is_compatible() {
                pill(ui, "Incompatible version", BAD);
            }
            if let Some(label) = replay.desync_label() {
                pill(ui, &label, BAD);
            }
            if replay.truncated {
                pill(ui, "Incomplete", ACCENT);
            }
            ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                if confirming {
                    if ui.button(RichText::new("Delete it").color(BAD)).clicked() {
                        action = PcReplayAction::Delete;
                    }
                    if ui.button("Keep").clicked() {
                        action = PcReplayAction::Keep;
                    }
                } else if ui
                    .add_enabled(can_delete, egui::Button::new("Delete"))
                    .clicked()
                {
                    action = PcReplayAction::ConfirmDelete;
                }
                if ui.button("Folder").clicked() {
                    action = PcReplayAction::Folder;
                }
                if ui
                    .button("Export…")
                    .on_hover_text("Save a copy of this .podrace-pc replay file.")
                    .clicked()
                {
                    action = PcReplayAction::Export;
                }
                let watch_label = if compat.is_compatible() {
                    "Watch"
                } else {
                    "Watch anyway"
                };
                let playable = can_watch && replay.can_play();
                let watch = ui.add_enabled(playable, egui::Button::new(watch_label));
                let watch = if !replay.can_play() {
                    watch.on_disabled_hover_text(
                        compat
                            .message()
                            .unwrap_or_else(|| "This replay cannot be played.".to_string()),
                    )
                } else if !has_pc_install {
                    watch.on_disabled_hover_text(
                        "Choose your PC game folder on the Play → GGPO tab first.",
                    )
                } else if !compat.is_compatible() {
                    watch.on_hover_text(
                        compat
                            .message()
                            .unwrap_or_else(|| "Recorded by a different Podrace version.".into()),
                    )
                } else {
                    watch
                };
                if watch.clicked() {
                    let title = if meta.solo {
                        "your PC solo run".to_string()
                    } else {
                        format!("the PC run with {partner}")
                    };
                    action = PcReplayAction::Watch(title);
                }
            });
        });
        ui.add(egui::Label::new(RichText::new(about).small().color(WEAK)).wrap());
        if let Some(warning) = compat.message() {
            ui.add(egui::Label::new(RichText::new(warning).small().color(BAD)).wrap());
        }
    });
    action
}
