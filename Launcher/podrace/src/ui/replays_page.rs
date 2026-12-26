//! The Replays page.

use super::*;
use crate::combined_runs;
use std::path::{Path, PathBuf};

fn quiet(text: &str) -> egui::Button<'_> {
    egui::Button::new(RichText::new(text).color(WEAK)).frame(false)
}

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
                self.combine_picker_panel(ui);
                self.suggested_chains(ui);
                self.combined_runs_list(ui, installed);
                if let Some(action) = self.replay_list(ui, installed) {
                    self.replay_action(action);
                }
            });
        });
    }

    fn replay_toolbar(&mut self, ui: &mut egui::Ui) {
        let pc = self.settings.play_pc;
        // Two switches and the buttons don't fit on one row in a small window.
        let stacked = ui.available_width() < 680.0;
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
        let platform = if pc { combined_runs::Platform::Pc } else { combined_runs::Platform::Gc };
        let replay_count = if pc {
            self.pc_replays.as_ref().map_or(0, Vec::len)
        } else {
            self.replays.as_ref().map_or(0, Vec::len)
        };
        let mut order = [0, 1, 2, 3];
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
                2 if replay_count >= 2
                    && ui
                        .button("Combine…")
                        .on_hover_text("Combine multi-segment save-and-reset replays into one run.")
                        .clicked() =>
                {
                    if self
                        .combine_picker
                        .as_ref()
                        .is_some_and(|p| p.platform == platform)
                    {
                        self.combine_picker = None;
                    } else {
                        self.combine_picker = Some(crate::CombinePicker {
                            platform,
                            selected: Vec::new(),
                            title: String::new(),
                            preview: None,
                        });
                    }
                }
                3 if ui
                    .button("Import…")
                    .on_hover_text(if pc {
                        "Add a .podrace-pc replay or .podrace-run archive."
                    } else {
                        "Add a combined .podrace-run archive."
                    })
                    .clicked() =>
                {
                    let mut dialog = rfd::FileDialog::new().set_title("Import a replay or combined run");
                    if pc {
                        dialog = dialog.add_filter(
                            "Podrace PC replay or combined run",
                            &[pc_replays::EXTENSION, combined_runs::EXTENSION],
                        );
                    } else {
                        dialog = dialog.add_filter(
                            "Podrace combined run",
                            &[combined_runs::EXTENSION],
                        );
                    }
                    if let Some(src) = dialog.pick_file() {
                        self.import_any_replay(&src);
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
            self.combined_playback = None;
            if let Some(playback) = &mut self.playback {
                playback.stopping = true;
                playback.game.kill();
            } else {
                self.stop_pc_replay();
            }
        }
    }

    fn suggested_chains(&mut self, ui: &mut egui::Ui) {
        let pc = self.settings.play_pc;
        let suggestions: Vec<combined_runs::SuggestedChain> = if pc {
            self.pc_suggestions.clone()
        } else {
            self.gc_suggestions.clone()
        };
        let mut to_combine: Option<combined_runs::SuggestedChain> = None;
        let mut to_dismiss: Option<Vec<String>> = None;
        for chain in suggestions {
            if self.dismissed_suggestions.contains(&chain.sha256s) {
                continue;
            }
            card(ui, |ui| {
                ui.set_width(ui.available_width());
                ui.horizontal_wrapped(|ui| {
                    ui.label(
                        RichText::new("Save-and-reset run detected")
                            .strong()
                            .color(ACCENT),
                    );
                    ui.label(RichText::new(format!("·  {}", chain.summary)).color(TEXT));
                });
                ui.add_space(4.0);
                ui.horizontal(|ui| {
                    if ui
                        .button("Combine into run")
                        .on_hover_text("Bundle these segments into a single .podrace-run archive.")
                        .clicked()
                    {
                        to_combine = Some(chain.clone());
                    }
                    if ui.add(quiet("Dismiss")).clicked() {
                        to_dismiss = Some(chain.sha256s.clone());
                    }
                });
            });
            ui.add_space(6.0);
        }
        if let Some(chain) = to_combine {
            self.save_combined_run(chain.platform, &chain.paths, Some(&chain.title));
        }
        if let Some(hashes) = to_dismiss {
            self.dismissed_suggestions.insert(hashes);
        }
    }

    fn combine_picker_panel(&mut self, ui: &mut egui::Ui) {
        let pc = self.settings.play_pc;
        let platform = if pc { combined_runs::Platform::Pc } else { combined_runs::Platform::Gc };
        let open = self
            .combine_picker
            .as_ref()
            .is_some_and(|p| p.platform == platform);
        if !open {
            return;
        }
        // Snapshot candidate replays oldest-first so multi-segment selection reads naturally.
        let mut candidates: Vec<(PathBuf, String, u64)> = if pc {
            self.pc_replays
                .iter()
                .flatten()
                .map(|r| {
                    let label = format!(
                        "{}  ·  {}",
                        replays::date(r.meta.started),
                        replays::duration(r.frames)
                    );
                    (r.path.clone(), label, r.meta.started)
                })
                .collect()
        } else {
            self.replays
                .iter()
                .flatten()
                .map(|r| {
                    let lvl = r
                        .progress
                        .and_then(|p| crate::chapters::name(p.furthest))
                        .map(|n| format!("  ·  {n}"))
                        .unwrap_or_default();
                    let label = format!(
                        "{}  ·  {}{lvl}",
                        replays::date(r.meta.started),
                        replays::duration(r.frames)
                    );
                    (r.path.clone(), label, r.meta.started)
                })
                .collect()
        };
        candidates.sort_by_key(|(_, _, started)| *started);

        let mut close = false;
        let mut save_args: Option<(Vec<PathBuf>, String)> = None;
        let mut selection_changed = false;

        if let Some(picker) = &mut self.combine_picker {
            card(ui, |ui| {
                ui.set_width(ui.available_width());
                heading(ui, "Combine save-and-reset replays");
                ui.label(
                    RichText::new(
                        "Pick segments in order (New Game -> save & reset -> next episode -> Darth Maul).",
                    )
                    .small()
                    .color(WEAK),
                );
                ui.add_space(4.0);
                ui.horizontal(|ui| {
                    ui.label(RichText::new("Run name:").small().color(WEAK));
                    ui.add(
                        egui::TextEdit::singleline(&mut picker.title)
                            .hint_text("Auto (e.g. Any% Run)")
                            .desired_width(240.0),
                    );
                });
                ui.add_space(4.0);
                ui.label(RichText::new("Available replays (click to add/remove):").small().color(WEAK));
                egui::ScrollArea::vertical()
                    .id_salt(("combine_candidates", pc))
                    .max_height(130.0)
                    .show(ui, |ui| {
                        for (path, label, _) in &candidates {
                            let pos = picker.selected.iter().position(|p| p == path);
                            let prefix = match pos {
                                Some(i) => format!("[#{}] ", i + 1),
                                None => "+ ".into(),
                            };
                            let text = format!("{prefix}{label}");
                            let btn = egui::Button::new(
                                RichText::new(text)
                                    .small()
                                    .color(if pos.is_some() { ACCENT } else { TEXT }),
                            );
                            if ui.add(btn).clicked() {
                                if let Some(i) = pos {
                                    picker.selected.remove(i);
                                } else {
                                    picker.selected.push(path.clone());
                                }
                                selection_changed = true;
                            }
                        }
                    });

                if !picker.selected.is_empty() {
                    ui.add_space(4.0);
                    ui.label(
                        RichText::new(format!("Selected order ({} segments):", picker.selected.len()))
                            .small()
                            .color(WEAK),
                    );
                    let len = picker.selected.len();
                    let mut move_up = None;
                    let mut move_down = None;
                    let mut remove_idx = None;
                    for (i, path) in picker.selected.iter().enumerate() {
                        let label = candidates
                            .iter()
                            .find(|(p, _, _)| p == path)
                            .map(|(_, l, _)| l.as_str())
                            .unwrap_or("Replay");
                        ui.horizontal(|ui| {
                            ui.label(RichText::new(format!("{}. {label}", i + 1)).small());
                            if i > 0 && ui.small_button("↑").clicked() {
                                move_up = Some(i);
                            }
                            if i + 1 < len && ui.small_button("↓").clicked() {
                                move_down = Some(i);
                            }
                            if ui.small_button("×").clicked() {
                                remove_idx = Some(i);
                            }
                        });
                    }
                    if let Some(i) = move_up {
                        picker.selected.swap(i - 1, i);
                        selection_changed = true;
                    } else if let Some(i) = move_down {
                        picker.selected.swap(i, i + 1);
                        selection_changed = true;
                    } else if let Some(i) = remove_idx {
                        picker.selected.remove(i);
                        selection_changed = true;
                    }
                }

                if selection_changed {
                    picker.preview = if picker.selected.len() >= 2 {
                        Some(
                            combined_runs::preview_manifest(
                                platform,
                                &picker.selected,
                                Some(&picker.title),
                            )
                            .map_err(|e| e.to_string()),
                        )
                    } else {
                        None
                    };
                }

                if let Some(preview) = &picker.preview {
                    ui.add_space(4.0);
                    match preview {
                        Ok(manifest) => {
                            if let Some(ap) = &manifest.any_percent {
                                let rta = ap
                                    .rta_secs
                                    .map(|s| format!(" · RTA {}", replays::duration((s as u32).saturating_mul(replays::FPS))))
                                    .unwrap_or_default();
                                ui.label(
                                    RichText::new(format!(
                                        "Any% (New Game -> Darth Maul): {}{rta}",
                                        replays::format_split_time(ap.gameplay_frames)
                                    ))
                                    .small()
                                    .color(GOOD),
                                );
                            }
                            for seg in &manifest.segments[1..] {
                                let color = continuity_color(seg.continuity);
                                ui.label(
                                    RichText::new(format!(
                                        "Seg {} -> {}: {} ({})",
                                        seg.index,
                                        seg.index + 1,
                                        seg.continuity.label(),
                                        seg.continuity_note
                                    ))
                                    .small()
                                    .color(color),
                                );
                            }
                        }
                        Err(why) => {
                            ui.label(RichText::new(why).small().color(BAD));
                        }
                    }
                }

                ui.add_space(6.0);
                ui.horizontal(|ui| {
                    let can_save = picker.selected.len() >= 2
                        && matches!(picker.preview, Some(Ok(_)));
                    if ui
                        .add_enabled(can_save, egui::Button::new("Save combined run"))
                        .clicked()
                    {
                        save_args = Some((picker.selected.clone(), picker.title.clone()));
                    }
                    if ui.add(quiet("Cancel")).clicked() {
                        close = true;
                    }
                });
            });
            ui.add_space(8.0);
        }
        if close {
            self.combine_picker = None;
        }
        if let Some((paths, title)) = save_args {
            self.save_combined_run(platform, &paths, Some(&title));
        }
    }

    fn combined_runs_list(&mut self, ui: &mut egui::Ui, installed: bool) {
        let pc = self.settings.play_pc;
        let runs: Vec<combined_runs::CombinedRun> = if pc {
            self.pc_combined.clone()
        } else {
            self.gc_combined.clone()
        };
        if runs.is_empty() {
            return;
        }
        let watching = self
            .combined_playback
            .as_ref()
            .map(|c| c.run_path.as_path());
        let blocked = if !installed {
            Some("Choose your PC game folder on Play first.")
        } else if self.lobby.is_some() || self.run.is_some() {
            Some("Leave the room to watch a replay.")
        } else if self.playback.is_some() || self.pc_playback.is_some() {
            Some("Stop playback to watch another run.")
        } else if self.solo.is_some() || (pc && (self.pc_starting || self.pc_game.is_some())) {
            Some("Close the game to watch a replay.")
        } else {
            None
        };

        let mut watch_full: Option<PathBuf> = None;
        let mut watch_room: Option<(PathBuf, usize, u32)> = None;
        let mut export_path: Option<PathBuf> = None;
        let mut delete_path: Option<PathBuf> = None;
        let mut folder_path: Option<PathBuf> = None;

        panel(ui, |ui| {
            for (idx, run) in runs.iter().enumerate() {
                let m = &run.manifest;
                let continuity = run.overall_continuity();
                let is_open = self.open_combined_rooms.as_deref() == Some(run.path.as_path());
                let can_delete = watching != Some(run.path.as_path());
                let confirming_delete =
                    can_delete && self.confirm_delete.as_deref() == Some(run.path.as_path());

                section(ui, |ui| {
                    ui.spacing_mut().item_spacing.y = 3.0;
                    ui.horizontal(|ui| {
                        ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                            let watch = egui::Button::new("Watch").min_size(Vec2::new(88.0, 32.0));
                            let resp = ui.add_enabled(blocked.is_none(), watch);
                            if resp.on_disabled_hover_text(blocked.unwrap_or_default()).clicked() {
                                watch_full = Some(run.path.clone());
                            }
                            ui.with_layout(Layout::left_to_right(Align::Center), |ui| {
                                let primary_time = match &m.any_percent {
                                    Some(ap) => replays::format_split_time(ap.gameplay_frames),
                                    None => replays::duration(m.total_frames),
                                };
                                ui.label(
                                    RichText::new(primary_time)
                                        .font(display(23.0))
                                        .color(if m.any_percent.is_some() { GOOD } else { ACCENT }),
                                );
                                ui.separator();
                                ui.add(
                                    egui::Label::new(
                                        RichText::new(&m.title).font(display(21.0)).color(TEXT),
                                    )
                                    .truncate(),
                                );
                            });
                        });
                    });

                    let started = m.segments.first().map_or(m.created, |s| s.started);
                    let mut about = format!(
                        "{}   ·   {} segments",
                        replays::date(started),
                        m.segments.len()
                    );
                    if let Some(ap) = &m.any_percent {
                        about.push_str("   ·   Any% (New Game -> Darth Maul)");
                        if let Some(rta) = ap.rta_secs {
                            about.push_str(&format!(
                                "   ·   RTA {}",
                                replays::duration((rta as u32).saturating_mul(replays::FPS))
                            ));
                        }
                    }
                    ui.add(egui::Label::new(RichText::new(about).color(WEAK)).wrap());

                    ui.horizontal(|ui| {
                        ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                            if confirming_delete {
                                if ui.button(RichText::new("Delete it").color(BAD)).clicked() {
                                    delete_path = Some(run.path.clone());
                                }
                                if ui.button("Keep").clicked() {
                                    self.confirm_delete = None;
                                }
                            } else if ui.add_enabled(can_delete, quiet("Delete")).clicked() {
                                self.confirm_delete = Some(run.path.clone());
                            }
                            if ui.add(quiet("Folder")).clicked() {
                                folder_path = Some(run.folder().to_path_buf());
                            }
                            if ui
                                .add(quiet("Export…"))
                                .on_hover_text("Save this combined .podrace-run archive to share.")
                                .clicked()
                            {
                                export_path = Some(run.path.clone());
                            }
                            if ui
                                .add(quiet(if is_open { "Hide rooms" } else { "Rooms…" }))
                                .on_hover_text("Inspect segment continuity and every room's time.")
                                .clicked()
                            {
                                if is_open {
                                    self.open_combined_rooms = None;
                                } else {
                                    self.open_combined_rooms = Some(run.path.clone());
                                }
                            }
                            let mut line = egui::text::LayoutJob::default();
                            let font = FontId::proportional(13.0);
                            line.append(
                                continuity.label(),
                                0.0,
                                egui::TextFormat::simple(font.clone(), continuity_color(continuity)),
                            );
                            line.append("   ·   ", 0.0, egui::TextFormat::simple(font.clone(), WEAK));
                            line.append(
                                &replays::format_size(run.size),
                                0.0,
                                egui::TextFormat::simple(font, WEAK),
                            );
                            ui.with_layout(Layout::left_to_right(Align::Center), |ui| {
                                ui.add(egui::Label::new(line).truncate());
                            });
                        });
                    });

                    if is_open {
                        ui.add_space(4.0);
                        ui.separator();
                        ui.add_space(2.0);
                        for seg in &m.segments {
                            let note = if seg.index == 0 {
                                format!(
                                    "Seg 1: {} ({})",
                                    replays::duration(seg.frames),
                                    replays::date(seg.started)
                                )
                            } else {
                                format!(
                                    "Seg {}: {} · {} ({})",
                                    seg.index + 1,
                                    replays::duration(seg.frames),
                                    seg.continuity.label(),
                                    seg.continuity_note
                                )
                            };
                            ui.label(
                                RichText::new(note)
                                    .small()
                                    .color(if seg.index == 0 { WEAK } else { continuity_color(seg.continuity) }),
                            );
                        }
                        let rooms = run.all_rooms();
                        if !rooms.is_empty() {
                            ui.add_space(4.0);
                            ui.label(
                                RichText::new(format!(
                                    "All rooms ({}) — click any room to watch from there:",
                                    rooms.len()
                                ))
                                .small()
                                .color(WEAK),
                            );
                            egui::ScrollArea::vertical()
                                .id_salt(("combined_rooms", idx))
                                .max_height(180.0)
                                .show(ui, |ui| {
                                    ui.spacing_mut().item_spacing.y = 3.0;
                                    for r in &rooms {
                                        let split = replays::format_split_time(r.room.duration_frames());
                                        let at = replays::duration(r.run_frame);
                                        let text = format!(
                                            "S{} · {}  ·  {}  (@ {at})",
                                            r.segment_index + 1,
                                            r.room.name,
                                            split
                                        );
                                        if ui
                                            .add_enabled(
                                                blocked.is_none(),
                                                egui::Button::new(RichText::new(text).small()),
                                            )
                                            .clicked()
                                        {
                                            watch_room = Some((
                                                run.path.clone(),
                                                r.segment_index,
                                                r.room.start_frame,
                                            ));
                                        }
                                    }
                                });
                        }
                    }
                });
            }
        });
        ui.add_space(8.0);

        if let Some(path) = watch_full {
            self.play_combined_run(&path, None, 0, false);
        } else if let Some((path, seg_idx, frame)) = watch_room {
            self.play_combined_run(&path, Some(seg_idx), frame, false);
        } else if let Some(src) = export_path {
            let name = src.file_name().and_then(|n| n.to_str()).unwrap_or("run.podrace-run");
            if let Some(dst) = rfd::FileDialog::new()
                .set_title("Export combined run")
                .set_file_name(name)
                .add_filter("Podrace combined run", &[combined_runs::EXTENSION])
                .save_file()
            {
                self.export_combined_run(&src, &dst);
            }
        } else if let Some(path) = delete_path {
            if let Err(e) = combined_runs::delete(&path) {
                self.error = Some(format!("Couldn't delete combined run: {e}"));
            }
            self.confirm_delete = None;
            self.refresh_replays();
        } else if let Some(dir) = folder_path {
            open_path(&dir);
        }
    }

    fn replay_list(&mut self, ui: &mut egui::Ui, installed: bool) -> Option<ReplayAction> {
        let pc = self.settings.play_pc;
        let count =
            if pc { self.pc_replays.as_ref().map(Vec::len) } else { self.replays.as_ref().map(Vec::len) };
        let has_combined = if pc { !self.pc_combined.is_empty() } else { !self.gc_combined.is_empty() };
        match count {
            None => {
                ui.spinner();
                return None;
            }
            Some(0) if !has_combined => {
                empty_replays(ui, &self.settings);
                return None;
            }
            Some(0) => {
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

fn continuity_color(c: combined_runs::Continuity) -> Color32 {
    match c {
        combined_runs::Continuity::Start => WEAK,
        combined_runs::Continuity::SaveVerified => GOOD,
        combined_runs::Continuity::MetadataChecked => WEAK,
        combined_runs::Continuity::Warning => ACCENT,
        combined_runs::Continuity::Mismatch => BAD,
    }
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
    /// The mods and Gecko codes that were on, on lines of their own so none is cut off.
    extras: Vec<String>,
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
            extras: [("Mods", &m.mod_names()), ("Gecko codes", codes)]
                .into_iter()
                .filter(|(_, names)| !names.is_empty())
                .map(|(kind, names)| format!("{kind}: {}", names.join(", ")))
                .collect(),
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
            extras: (!mods.is_empty()).then(|| format!("Mods: {}", mods.join(", "))).into_iter().collect(),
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
        for extras in &run.extras {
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
            for label in ["Export…", "Watch with corrections…"] {
                assert_eq!(has(label), pc);
            }
            for label in [
                "Save co-op runs",
                "Save solo runs",
                "Open folder",
                "Refresh",
                "Combine…",
                "Import…",
                "Delete it",
                "Keep",
                "Watch",
            ] {
                assert!(has(label), "pc={pc}: missing {label}");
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

    #[test]
    fn combined_run_card_and_suggestion_fit_at_minimum_width() {
        let dir = tempfile::tempdir().unwrap();
        let mut app = previews::app(dir.path(), true);
        app.settings.play_pc = true;
        let run_path = dir.path().join("any-percent_2026-12-25.podrace-run");
        app.pc_suggestions.push(combined_runs::SuggestedChain {
            platform: combined_runs::Platform::Pc,
            paths: vec![PathBuf::from("/replays/0.podrace-pc"), PathBuf::from("/replays/1.podrace-pc")],
            sha256s: vec!["aaa".into(), "bbb".into()],
            title: "Any% Run (2 segments)".into(),
            total_frames: 90000,
            any_percent: Some(combined_runs::AnyPercentTiming {
                start_frame: 60,
                end_frame: 44000,
                gameplay_frames: 88940,
                rta_secs: Some(1500),
            }),
            overall_continuity: combined_runs::Continuity::SaveVerified,
            summary: "2 segments · Any% 24:42.33 · Save verified".into(),
        });
        app.pc_combined.push(combined_runs::CombinedRun {
            path: run_path.clone(),
            size: 2_800_000,
            manifest: combined_runs::Manifest {
                format_version: combined_runs::FORMAT_VERSION,
                platform: combined_runs::Platform::Pc,
                title: "Any% Run (2 segments)".into(),
                created: 1_790_000_000,
                total_frames: 90000,
                any_percent: Some(combined_runs::AnyPercentTiming {
                    start_frame: 60,
                    end_frame: 44000,
                    gameplay_frames: 88940,
                    rta_secs: Some(1500),
                }),
                segments: vec![
                    combined_runs::SegmentInfo {
                        index: 0,
                        entry: "segments/01.podrace-pc".into(),
                        original_name: "01.podrace-pc".into(),
                        sha256: "aaa".into(),
                        started: 1_790_000_000,
                        frames: 45000,
                        size: 1_400_000,
                        solo: true,
                        me: "Runner".into(),
                        partner: String::new(),
                        version: VERSION.into(),
                        link_compat: Some(podrace_proto::LINK_COMPAT),
                        extras: Vec::new(),
                        rooms: vec![replays::RoomSplit {
                            start_frame: 120,
                            end_frame: 900,
                            level: 0,
                            kind: replays::RoomKind::Split,
                            flags: 1,
                            name: "Negotiations · Room 1".into(),
                        }],
                        start_saves: Default::default(),
                        end_saves: Default::default(),
                        continuity: combined_runs::Continuity::Start,
                        continuity_note: "First segment".into(),
                    },
                    combined_runs::SegmentInfo {
                        index: 1,
                        entry: "segments/02.podrace-pc".into(),
                        original_name: "02.podrace-pc".into(),
                        sha256: "bbb".into(),
                        started: 1_790_000_765,
                        frames: 45000,
                        size: 1_400_000,
                        solo: true,
                        me: "Runner".into(),
                        partner: String::new(),
                        version: VERSION.into(),
                        link_compat: Some(podrace_proto::LINK_COMPAT),
                        extras: Vec::new(),
                        rooms: vec![replays::RoomSplit {
                            start_frame: 60,
                            end_frame: 1200,
                            level: 44,
                            kind: replays::RoomKind::ChapterEnd,
                            flags: 1,
                            name: "Darth Maul · Boss".into(),
                        }],
                        start_saves: Default::default(),
                        end_saves: Default::default(),
                        continuity: combined_runs::Continuity::SaveVerified,
                        continuity_note: "Save hash matched (1 slot).".into(),
                    },
                ],
            },
        });
        app.open_combined_rooms = Some(run_path);
        let texts = rendered_text(624.0, 1400.0, |ui| {
            app.replay_toolbar(ui);
            app.suggested_chains(ui);
            app.combined_runs_list(ui, true);
        });
        assert!(texts.iter().any(|(t, _)| t == "Save-and-reset run detected"));
        assert!(texts.iter().any(|(t, _)| t == "Combine into run"));
        assert!(texts.iter().any(|(t, _)| t.contains("Darth Maul · Boss")));
        for (label, rect) in &texts {
            assert!(rect.right() <= 584.0, "combined run UI: {label} overflowed: {rect:?}");
        }
    }
}
