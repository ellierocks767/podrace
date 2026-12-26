//! The Controls page.

use super::*;

impl App {
    /// The PC game's controls. `busy` while the game is open: it reads the controllers then.
    pub(super) fn pc_controls(
        &mut self,
        ui: &mut egui::Ui,
        busy: bool,
        linux_blocker: bool,
        linux_gc_adapter: bool,
    ) {
        use crate::pc_input::{defaults, keys_held, ACTIONS, START};
        const ESC: u8 = 27;
        self.pc_controls_shown = true;
        if busy {
            self.pc_pads = None;
            self.pc_binding = None;
        } else if !linux_blocker
            && !self.adapter_applying
            && self.pc_pads.is_none()
            && pc::prefix_ready(&pc::prefix(&self.dirs.data))
        {
            self.look_for_pads();
        }
        let seen = self.pc_pads.as_ref().map(|w| w.seen());
        let players = self.settings.pc_players;
        let view = PcControls {
            port: usize::from(self.controls_port.clamp(1, 2) - 1),
            players: &players,
            seen: seen.as_ref(),
            keys: keys_held(ui.ctx()),
            waiting: self.pc_binding.map(|b| (b.player, b.action)),
            linux_blocker,
            linux_gc_adapter,
        };
        if let Some(mut waiting) = self.pc_binding {
            // Keep Tab, Enter and Space from working the page.
            ui.input_mut(|i| {
                i.events
                    .retain(|e| !matches!(e, egui::Event::Key { .. } | egui::Event::Text(_)))
            });
            let player = &mut self.settings.pc_players[waiting.player];
            let held = view.held(waiting.player);
            // Esc cancels, except where it's the keyboard's own default.
            let binds_esc = player.controller.is_none() && waiting.action == START;
            let pressed = waiting.before.pressed(&held);
            self.pc_binding = if view.keys.has(ESC) && !binds_esc {
                None
            } else if let Some(code) = pressed {
                player.bind(waiting.action, code);
                (waiting.all && waiting.action + 1 < ACTIONS.len()).then_some(PcBinding {
                    action: waiting.action + 1,
                    before: held,
                    ..waiting
                })
            } else {
                Some(waiting)
            };
            ui.ctx()
                .request_repaint_after(std::time::Duration::from_millis(15));
        }
        match pc_controls_card(ui, &view) {
            Some(PcControl::Player(player)) => {
                self.controls_port = player as u8 + 1;
                self.pc_binding = None;
            }
            Some(PcControl::Device(player, device)) => {
                self.settings.pc_players[player].choose(device);
                self.pc_binding = None;
            }
            Some(PcControl::Wait(player, action, all)) => {
                self.pc_binding = Some(PcBinding {
                    player,
                    action,
                    all,
                    before: view.held(player),
                });
            }
            Some(PcControl::Stop) => self.pc_binding = None,
            Some(PcControl::Bind(player, action, code)) => {
                self.settings.pc_players[player].bind(action, code);
                self.pc_binding = None;
            }
            Some(PcControl::Reset(player)) => {
                let mut default = defaults(player);
                let player = &mut self.settings.pc_players[player];
                default.controller = player.controller;
                default.buttons = crate::pc_input::default_buttons(player.kind());
                *player.codes_mut() = *default.codes();
                self.pc_binding = None;
            }
            Some(PcControl::Look) if self.adapter_applying => {}
            Some(PcControl::Look) => self.look_for_pads(),
            None => {}
        }
    }

    pub(super) fn look_for_pads(&mut self) {
        let prefix = pc::prefix(&self.dirs.data);
        let log = self.dirs.data.join("pc-game.log");
        self.pc_pads = Some(crate::pc_pads::Watcher::start(
            move || pc::pads_command(&prefix, &log),
            self.wake.clone(),
        ));
    }

    pub(super) fn controls_page(&mut self, ui: &mut egui::Ui) {
        if self.settings.play_pc {
            self.pc_controls_page(ui);
        } else {
            self.gc_controls_page(ui);
        }
    }

    pub(super) fn pc_controls_page(&mut self, ui: &mut egui::Ui) {
        let busy = self.pc_starting
            || self.pc_running(ui.ctx())
            || self.run.as_ref().is_some_and(|r| r.mode == RoomMode::Pc);
        let report = self.linux_report().filter(|_| pc::WINE);
        let blocker = report.as_ref().is_some_and(|r| r.blocker.is_some());
        let gc_adapter = report.as_ref().is_some_and(|r| r.gamecube_adapter);
        egui::ScrollArea::vertical()
            .auto_shrink([false, false])
            .show(ui, |ui| {
                page_body(ui, |ui| {
                    page_header(
                        ui,
                        "Controls",
                        "Controllers, keys and hotkeys for the PC game.",
                        [Face::QuiGon, Face::ObiWan],
                    );
                    self.banners(ui);
                    if busy {
                        banner_fixed(ui, "Close the game to change its controls.", ACCENT);
                    }
                    ui.add_enabled_ui(!busy, |ui| self.pc_controls(ui, busy, blocker, gc_adapter));
                    hotkeys_card(
                        ui,
                        &[(
                            "Restart",
                            vec!["Ctrl+Shift+R".into()],
                            "Closes the game and starts it again. In a room, it does that for both players.",
                        )],
                    );
                    self.adapter_section(ui);
                });
            });
    }

    pub(super) fn gc_controls_page(&mut self, ui: &mut egui::Ui) {
        egui::ScrollArea::vertical()
            .auto_shrink([false, false])
            .show(ui, |ui| {
                page_body(ui, |ui| {
                    page_header(
                        ui,
                        "Controls",
                        "Controllers, keys and hotkeys for the GameCube game.",
                        [Face::QuiGon, Face::ObiWan],
                    );
                    self.banners(ui);
                    self.controllers_section(ui);
                    // Dolphin writes alternatives as "R|SDL/0/*:Back": a key, or a gamepad's button.
                    let reset = controls::reset_binding(&self.dirs.user)
                        .unwrap_or_else(|| "Not bound".into())
                        .split('|')
                        .map(|k| match k.rsplit_once(':') {
                            Some((device, button)) if device.contains('/') => format!("{button} on a gamepad"),
                            _ => k.to_string(),
                        })
                        .collect();
                    let mut fullscreen = vec!["Alt+Enter".to_string()];
                    if cfg!(windows) {
                        fullscreen.push("F11".into());
                    }
                    hotkeys_card(
                        ui,
                        &[
                            (
                                "Reset",
                                reset,
                                "The console's reset button, for both players on the same frame. Use it on an \
                                 episode's last status screen to skip the ending.",
                            ),
                            ("Fullscreen", fullscreen, "Switches between a window and the whole screen."),
                        ],
                    );
                    self.adapter_section(ui);
                    self.advanced_controls(ui);
                });
            });
    }

    /// Copying from Dolphin, starting over and the files themselves.
    fn advanced_controls(&mut self, ui: &mut egui::Ui) {
        card(ui, |ui| {
            ui.set_width(ui.available_width());
            // As far from its arrow as the one on Settings.
            ui.spacing_mut().indent = 28.0;
            egui::CollapsingHeader::new(RichText::new("Advanced").font(display(21.0)).color(TEXT))
                .id_salt("controls advanced")
                .show_unindented(ui, |ui| {
                    ui.add_space(6.0);
                    ui.horizontal_wrapped(|ui| {
                        const KEEPS: &str = "Brings over ports 1 and 2. A port that Dolphin doesn't play keeps \
                                             what it has here, and port 1 always keeps its keys.";
                        if let Some(dir) = controls::dolphin_config_dirs().into_iter().next() {
                            if ui
                                .button("Import my Dolphin controls")
                                .on_hover_text(format!("{KEEPS}\n{}", dir.display()))
                                .clicked()
                            {
                                self.import_controls(&dir);
                            }
                        }
                        if ui
                            .button("Import from another Dolphin…")
                            .on_hover_text(format!(
                                "{KEEPS}\nPick the GCPadNew.ini in that Dolphin's Config folder, such as a \
                                 portable Dolphin's User/Config."
                            ))
                            .clicked()
                        {
                            if let Some(dir) = rfd::FileDialog::new()
                                .set_title("Dolphin's GCPadNew.ini")
                                .add_filter("GCPadNew.ini", &["ini"])
                                .pick_file()
                                .and_then(|file| file.parent().map(std::path::Path::to_path_buf))
                            {
                                self.import_controls(&dir);
                            }
                        }
                        if ui
                            .button("Reset all controls")
                            .on_hover_text("Puts both ports and the hotkeys back to Podrace's defaults.")
                            .clicked()
                        {
                            self.binding = None;
                            match controls::reset_defaults(&self.dirs.user) {
                                Ok(()) => {
                                    self.notice = Some(self.controls_saved("Controls are back to Podrace's defaults."))
                                }
                                Err(e) => self.error = Some(e.to_string()),
                            }
                        }
                        if ui
                            .button("Open the config folder")
                            .on_hover_text("Mappings are in GCPadNew.ini, and the reset hotkey is in Hotkeys.ini (General/Reset).")
                            .clicked()
                        {
                            open_path(&controls::config_dir(&self.dirs.user));
                        }
                    });
                    ui.label(
                        RichText::new(
                            "Analog triggers, dead zones and the rest are in Podrace Dolphin, which opens from \
                             Settings: Controllers, then Configure for port 1 or 2.",
                        )
                        .small()
                        .color(WEAK),
                    );
                });
        });
    }

    /// A notice for a controls change: a running game keeps the mapping it started with.
    pub(super) fn controls_saved(&self, done: &str) -> String {
        if self.busy_for_update() {
            format!("{done} The game that's running keeps its controls until it next starts.")
        } else {
            done.to_string()
        }
    }

    pub(super) fn import_controls(&mut self, dir: &std::path::Path) {
        self.binding = None;
        self.controls_port = 1;
        match controls::import_from_dolphin(&self.dirs.user, dir) {
            Ok(note) => self.notice = Some(self.controls_saved(&note)),
            Err(e) => self.error = Some(format!("Couldn't copy them: {e}")),
        }
    }

    /// Ports 1 and 2: a key rebound by clicking it and pressing a key, a gamepad button by
    /// picking it.
    pub(super) fn controllers_section(&mut self, ui: &mut egui::Ui) {
        let port = self.controls_port;
        let user = self.dirs.user.clone();
        let saved = |app: &mut Self, result: std::io::Result<()>, what: &str| match result {
            Ok(()) if app.busy_for_update() => app.notice = Some(app.controls_saved("Saved.")),
            Ok(()) => {}
            Err(e) => app.error = Some(format!("Couldn't save {what}: {e}")),
        };
        if let Some(input) = self.binding {
            match take_key_press(ui) {
                Some(KeyPress::Cancel) => self.binding = None,
                Some(KeyPress::Key(name)) => {
                    self.binding = None;
                    saved(self, controls::set_key(&user, port, input, Some(name)), "the key");
                }
                Some(KeyPress::Unsupported) => {
                    self.error = Some("Podrace can't bind that key. Pick another, or press Esc.".into());
                }
                None => {}
            }
        }
        self.read_adapter();
        let bindings = controls::port_bindings(&user, port);
        let other = controls::port_bindings(&user, 3 - port);
        let other_gamepad = other
            .buttons
            .values()
            .any(|b| !b.is_empty())
            .then_some(other.gamepad)
            .filter(|_| other.device != controls::PortDevice::Unplugged);
        let shared_keys = controls::shared_keys(&user, port);
        let view = PortView {
            port,
            bindings: &bindings,
            other_gamepad,
            shared_keys,
            adapter: AdapterSeen::of(self.adapter.as_ref()),
            waiting: self.binding,
        };
        match controllers_card(ui, view) {
            Some(PortAction::Port(p)) => {
                self.controls_port = p;
                self.binding = None;
            }
            Some(PortAction::Bind(input)) => {
                self.binding = (self.binding != Some(input)).then_some(input);
                self.error = None;
            }
            Some(PortAction::Clear(input)) => {
                self.binding = None;
                saved(self, controls::set_key(&user, port, input, None), "the key");
            }
            Some(PortAction::Button(input, control)) => {
                self.binding = None;
                saved(self, controls::set_button(&user, port, input, control), "the button");
            }
            Some(PortAction::Gamepad(n)) => {
                self.binding = None;
                saved(self, controls::set_gamepad(&user, port, n), "the gamepad");
            }
            Some(PortAction::Reset) => {
                self.binding = None;
                match controls::reset_port(&user, port) {
                    Ok(()) => self.notice = Some(self.controls_saved(&format!("Port {port} is back to Podrace's defaults."))),
                    Err(e) => self.error = Some(e.to_string()),
                }
            }
            None => {}
        }
        if self.binding.is_some() {
            ui.ctx().request_repaint();
        }
    }

    /// The GameCube adapter's card, once its state has been read (not on macOS).
    pub(super) fn adapter_section(&mut self, ui: &mut egui::Ui) {
        self.read_adapter();
        ui.ctx()
            .request_repaint_after(std::time::Duration::from_secs(3));
        let Some(status) = self.adapter.clone() else {
            return;
        };
        let busy = AdapterBusy {
            applying: self.adapter_applying,
            game: self.busy_for_update(),
        };
        let beside = self
            .exe
            .as_deref()
            .and_then(|exe| exe.parent())
            .map(|dir| dir.join("hidusbf"))
            .filter(|dir| dir.exists());
        match adapter_card(ui, &status, &mut self.adapter_choice, busy) {
            Some(AdapterAction::Apply(change)) => self.apply_adapter(change),
            Some(AdapterAction::Open(url)) => open_url(url),
            Some(AdapterAction::Credits) => match beside {
                Some(dir) => open_path(&dir),
                None => open_url(adapter::HIDUSBF_URL),
            },
            None => {}
        }
    }
}

/// What's keeping the adapter's rate from changing right now.
#[derive(Clone, Copy, Default)]
pub(super) struct AdapterBusy {
    /// A change is waiting on Windows.
    pub(super) applying: bool,
    /// A game is open: restarting the adapter would drop its controllers.
    pub(super) game: bool,
}

pub(super) enum AdapterAction {
    Apply(adapter::Change),
    Open(&'static str),
    /// hidusbf's readme and Podrace's notice, beside the program.
    Credits,
}

/// The rate the adapter runs at, gold when overclocked.
pub(super) fn rate_text(ui: &mut egui::Ui, hz: Option<u32>) {
    match hz {
        Some(hz) if hz > adapter::STOCK_HZ => status_text(ui, &format!("{hz} Hz"), ACCENT),
        Some(hz) => status_text(ui, &format!("{hz} Hz"), WEAK),
        None => status_text(ui, "Not plugged in", WEAK),
    }
}

/// The card's heading, with the adapter's rate on the right.
pub(super) fn adapter_heading(ui: &mut egui::Ui, hz: Option<u32>) {
    ui.horizontal(|ui| {
        heading(ui, "GameCube adapter");
        ui.with_layout(Layout::right_to_left(Align::Center), |ui| rate_text(ui, hz));
    });
}

/// Choices as a row of joined buttons; the one clicked.
pub(super) fn segments(
    ui: &mut egui::Ui,
    id: &str,
    labels: &[String],
    selected: Option<usize>,
    width: f32,
    enabled: bool,
    tint: Option<[Color32; 2]>,
) -> Option<usize> {
    let cell = Vec2::new(width, 34.0);
    let (rect, _) = ui.allocate_exact_size(
        Vec2::new(cell.x * labels.len() as f32, cell.y),
        Sense::hover(),
    );
    let enabled = enabled && ui.is_enabled();
    let p = ui.painter();
    p.rect_filled(rect, ROUND, WELL);
    let mut clicked = None;
    for (i, label) in labels.iter().enumerate() {
        let r = Rect::from_min_size(rect.min + Vec2::new(cell.x * i as f32, 0.0), cell);
        let sense = if enabled { Sense::click() } else { Sense::hover() };
        let response = ui.interact(r, ui.scope_id().with((id, i)), sense);
        let on = selected == Some(i);
        response.widget_info(|| egui::WidgetInfo::selected(egui::Role::RadioButton, enabled, on, label));
        let inner = r.shrink(3.0);
        let p = ui.painter();
        if on {
            let fill = tint.map_or(segment_fill(enabled), |t| BG.lerp_to_gamma(t[i.min(1)], 0.4));
            p.rect_filled(inner, ROUND_SEGMENT, fill);
        } else if response.hovered() && enabled {
            p.rect_filled(inner, ROUND_SEGMENT, RAISED);
        }
        if response.has_focus() {
            p.rect_stroke(inner, ROUND_SEGMENT, Stroke::new(1.0, TEXT), egui::StrokeKind::Inside);
        }
        let color = match (on, enabled) {
            (true, true) => TEXT,
            (true, false) | (false, true) => WEAK,
            (false, false) => FAINT,
        };
        p.text(inner.center(), Align2::CENTER_CENTER, label, FontId::proportional(15.0), color);
        if response.clicked() {
            clicked = Some(i);
        }
        if enabled {
            response.on_hover_cursor(egui::CursorIcon::PointingHand);
        }
    }
    clicked
}

/// The polling rates; true when one was clicked.
pub(super) fn rate_picker(ui: &mut egui::Ui, value: &mut u32, enabled: bool) -> bool {
    let labels = adapter::RATES.map(|hz| format!("{hz} Hz"));
    let on = adapter::RATES.iter().position(|hz| hz == value);
    let clicked = segments(ui, "adapter-rate", &labels, on, 92.0, enabled, None);
    if let Some(i) = clicked {
        *value = adapter::RATES[i];
    }
    clicked.is_some()
}

/// The controllers card's heading, with who is being set up on the right.
fn controllers_heading(ui: &mut egui::Ui, labels: [&str; 2], selected: usize) -> Option<usize> {
    ui.horizontal(|ui| {
        heading(ui, "Controllers");
        ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
            segments(ui, "player", &labels.map(String::from), Some(selected), 96.0, true, Some(SEAT))
        })
        .inner
    })
    .inner
    .filter(|&i| i != selected)
}

/// A dot and one line on what plays.
fn state_line(ui: &mut egui::Ui, color: Color32, text: &str) -> egui::Response {
    ui.horizontal_top(|ui| {
        ui.spacing_mut().item_spacing.x = 6.0;
        let (rect, _) = ui.allocate_exact_size(Vec2::new(12.0, 19.0), Sense::hover());
        ui.painter().circle_filled(rect.center(), 4.0, color);
        ui.add(egui::Label::new(RichText::new(text).color(TEXT)).wrap())
    })
    .inner
}

/// The width of a group of bindings, and the space between two.
const GROUP: f32 = 268.0;
const GAP: f32 = 28.0;

/// Text at the left of a cell `width` wide.
fn cell(ui: &mut egui::Ui, text: &str, width: f32, height: f32, size: f32, color: Color32) {
    let (rect, _) = ui.allocate_exact_size(Vec2::new(width, height), Sense::hover());
    ui.painter().text(rect.left_center(), Align2::LEFT_CENTER, text, FontId::proportional(size), color);
}

/// One binding: gold while it waits, green while it's held.
fn bind_button(ui: &mut egui::Ui, text: &str, width: f32, waiting: bool, held: bool) -> egui::Response {
    let color = match (waiting, text) {
        (true, _) => INK,
        (_, "None") => FAINT,
        _ => TEXT,
    };
    let mut button = egui::Button::new(RichText::new(text).size(14.0).color(color)).min_size(Vec2::new(width, 28.0));
    if waiting {
        button = button.fill(ACCENT);
    } else if held {
        button = button.stroke(Stroke::new(2.0, GOOD));
    }
    ui.add(button)
}

/// The game's hotkeys: what each does, its keys, and the details.
pub(super) fn hotkeys_card(ui: &mut egui::Ui, hotkeys: &[(&str, Vec<String>, &str)]) {
    card(ui, |ui| {
        ui.set_width(ui.available_width());
        heading(ui, "Hotkeys");
        for (what, keys, detail) in hotkeys {
            list_row(ui, what, |ui| {
                ui.vertical(|ui| {
                    ui.spacing_mut().item_spacing.y = 4.0;
                    ui.add_space(2.0);
                    ui.horizontal(|ui| {
                        ui.spacing_mut().item_spacing.x = 6.0;
                        for (i, k) in keys.iter().enumerate() {
                            if i > 0 {
                                ui.label(RichText::new("or").color(WEAK));
                            }
                            keycap(ui, k);
                        }
                    });
                    ui.add(egui::Label::new(RichText::new(*detail).small().color(WEAK)).wrap());
                });
            });
        }
    });
}

/// The Controls page's GameCube adapter card: the rate the adapter is polled at, and on Windows,
/// hidusbf to change it.
pub(super) fn adapter_card(
    ui: &mut egui::Ui,
    status: &adapter::Status,
    choice: &mut Option<u32>,
    busy: AdapterBusy,
) -> Option<AdapterAction> {
    match status {
        adapter::Status::Unsupported => None,
        adapter::Status::Linux(linux) => card(ui, |ui| {
            ui.set_width(ui.available_width());
            adapter_linux(ui, linux)
        }),
        adapter::Status::Windows(win) => card(ui, |ui| {
            ui.set_width(ui.available_width());
            adapter_windows(ui, win, choice, busy)
        }),
    }
}

pub(super) fn adapter_linux(ui: &mut egui::Ui, linux: &adapter::Linux) -> Option<AdapterAction> {
    let mut action = None;
    let first = linux.adapters.first();
    adapter_heading(ui, first.map(|a| a.hz.unwrap_or(adapter::STOCK_HZ)));
    list_row(ui, "Adapter", |ui| match &linux.adapters[..] {
        [] => {
            ui.label(RichText::new("Not plugged in").color(WEAK));
        }
        adapters => {
            for (i, a) in adapters.iter().enumerate() {
                if i > 0 {
                    ui.label(RichText::new("·").color(FAINT));
                }
                let rate =
                    a.hz.map_or("rate unknown".to_string(), |hz| format!("{hz} Hz"));
                ui.label(format!("USB {}, {rate}", a.port));
            }
        }
    });
    list_row(ui, "Kernel module", |ui| {
        if linux.module {
            dot(ui, GOOD);
            let rate = linux
                .module_interval
                .map(|ms| format!(", set to {} Hz", adapter::hz(ms)))
                .unwrap_or_default();
            ui.label(format!("gcadapter_oc is loaded{rate}"));
        } else if linux.installed == adapter::Installed::OtherKernel {
            dot(ui, ACCENT);
            ui.label("gcadapter_oc isn't installed for the running kernel. If you just updated, restart your PC. If not, reinstall it.");
            if ui.link("Get gcadapter-oc-kmod").clicked() {
                action = Some(AdapterAction::Open(adapter::KMOD_URL));
            }
        } else if linux.installed == adapter::Installed::Yes {
            dot(ui, ACCENT);
            ui.label("gcadapter_oc is installed but not loaded. Restart your PC to load it.");
        } else {
            ui.label(RichText::new("gcadapter_oc isn't loaded. It makes the adapter faster on Linux.").color(WEAK));
            if ui.link("Get gcadapter-oc-kmod").clicked() {
                action = Some(AdapterAction::Open(adapter::KMOD_URL));
            }
        }
    });
    action
}

pub(super) fn adapter_windows(
    ui: &mut egui::Ui,
    win: &adapter::Windows,
    choice: &mut Option<u32>,
    busy: AdapterBusy,
) -> Option<AdapterAction> {
    let mut action = None;
    let plugged = !win.adapters.is_empty();
    let configured = win.configured_hz();
    // What the adapter runs at now: the set rate once hidusbf is running under it.
    let live = win
        .adapters
        .first()
        .map(|a| match (a.filtered, a.started, win.service) {
            (true, true, adapter::Service::Running) => configured,
            _ => adapter::STOCK_HZ,
        });
    adapter_heading(ui, live);
    if !plugged && !win.broken() && win.driver.is_none() {
        ui.label(
            RichText::new("Plug in a Wii U or Mayflash adapter (in Wii U mode) to set its polling rate and driver.")
                .color(WEAK),
        );
        return None;
    }
    if win.broken() {
        banner_fixed(
            ui,
            "hidusbf is set on the adapter but isn't installed, so the adapter can't start. Apply \
             a rate to install it, or choose 125 Hz to take it off.",
            BAD,
        );
    }
    let mut picked = choice.unwrap_or(configured);
    ui.add_space(2.0);
    ui.label(RichText::new("Polling rate").small().color(WEAK));
    let can_change = plugged && !busy.applying && !busy.game;
    ui.horizontal(|ui| {
        if rate_picker(ui, &mut picked, can_change) {
            *choice = (picked != configured || win.broken()).then_some(picked);
        }
        ui.add_space(6.0);
        // A broken setup reinstalls at the rate it's already set to.
        let changed = choice.is_some_and(|c| c != configured) || win.broken();
        let label = if busy.applying {
            "Applying…"
        } else {
            "Apply"
        };
        let apply = ui.add_enabled(
            can_change && changed,
            egui::Button::new(RichText::new(label).color(if changed { INK } else { WEAK }))
                .fill(if changed { ACCENT } else { RAISED })
                .min_size(Vec2::new(96.0, 36.0)),
        );
        if apply.clicked() {
            action = Some(AdapterAction::Apply(adapter::Change::Rate(picked)));
        }
    });
    let note = if !plugged {
        "Plug in the adapter (Wii U or Mayflash, in Wii U mode) to change its rate.".to_string()
    } else if busy.game {
        "Close the game first: the adapter restarts to change its rate.".to_string()
    } else if busy.applying {
        "Waiting for Windows setup to finish…".to_string()
    } else {
        "125 Hz is the adapter's own rate. Applying asks Windows for permission, then restarts \
         the adapter, which takes a second."
            .to_string()
    };
    ui.label(RichText::new(note).small().color(WEAK));

    list_row(ui, "Adapter", |ui| match win.adapters.first() {
        None => {
            ui.label(RichText::new("Not plugged in").color(WEAK));
        }
        Some(a) => {
            dot(ui, if a.started { GOOD } else { BAD });
            let driver = a.driver.as_deref().unwrap_or("no driver");
            let state = if a.started {
                "Connected"
            } else {
                "Not started"
            };
            ui.label(format!("{state}, {driver}"));
            if a.filtered {
                ui.label(RichText::new("· hidusbf on").color(WEAK));
            }
            if win.adapters.len() > 1 {
                ui.label(RichText::new(format!("· {} adapters", win.adapters.len())).color(WEAK));
            }
            let label = if win.adapters.iter().all(|a| {
                a.driver
                    .as_deref()
                    .is_some_and(|driver| driver.eq_ignore_ascii_case("WinUSB"))
            }) {
                "Reinstall WinUSB"
            } else {
                "Install WinUSB"
            };
            if ui
                .add_enabled(can_change, egui::Button::new(label))
                .on_hover_text("Downloads Slippi's WinUSB installer for the GameCube adapter. Windows may ask for administrator permission.")
                .on_disabled_hover_text("Close the game before installing WinUSB.")
                .clicked()
            {
                action = Some(AdapterAction::Apply(adapter::Change::InstallWinUsb));
            }
        }
    });
    list_row(ui, "hidusbf", |ui| match (&win.driver, win.service) {
        (None, _) | (_, adapter::Service::Missing) => {
            ui.label(
                RichText::new("Not installed. Podrace installs it when you apply a faster rate.")
                    .color(WEAK),
            );
        }
        (Some(file), service) => {
            dot(
                ui,
                if service == adapter::Service::Running {
                    GOOD
                } else {
                    WEAK
                },
            );
            let state = if service == adapter::Service::Running {
                "running"
            } else {
                "installed"
            };
            ui.label(format!("{} {state}", file.version));
            if file.patching() {
                ui.label(RichText::new("· patching build, kept as is").color(WEAK));
            } else if file.older() {
                let update = ui.add_enabled(
                    !busy.applying && !busy.game,
                    egui::Button::new(format!("Update to {}", adapter::BUNDLED_VERSION)),
                );
                if update
                    .on_hover_text(
                        "Replaces hidusbf.sys with the signed build Podrace ships, which works with \
                         Memory Integrity on. If you overclock a low-speed mouse with hidusbf, get \
                         SweetLow's newest patching build instead.",
                    )
                    .clicked()
                {
                    action = Some(AdapterAction::Apply(adapter::Change::UpdateDriver));
                }
            }
        }
    });
    ui.add(egui::Separator::default().spacing(10.0));
    ui.horizontal_wrapped(|ui| {
        ui.spacing_mut().item_spacing.x = 4.0;
        ui.label(
            RichText::new(
                "Overclocking uses hidusbf by SweetLow, signed with Battle Beaver Customs' help.",
            )
            .small()
            .color(FAINT),
        );
        if ui.link(RichText::new("hidusbf").small()).clicked() {
            action = Some(AdapterAction::Open(adapter::HIDUSBF_URL));
        }
        ui.label(RichText::new("·").small().color(FAINT));
        if ui
            .link(RichText::new("Credits and readme").small())
            .clicked()
        {
            action = Some(AdapterAction::Credits);
        }
    });
    action
}

/// A PC action waiting for a key or button.
#[derive(Clone, Copy)]
pub struct PcBinding {
    pub(super) player: usize,
    pub(super) action: usize,
    /// Go on to the next action after this one.
    pub(super) all: bool,
    /// What was held already, which doesn't count.
    pub(super) before: crate::pc_input::Held,
}

pub(super) enum PcControl {
    /// Show this player.
    Player(usize),
    Device(usize, Option<u8>),
    /// Wait for this action's key or button (and then the rest).
    Wait(usize, usize, bool),
    Stop,
    Bind(usize, usize, u8),
    Reset(usize),
    Look,
}

/// What the PC controls card shows.
pub(super) struct PcControls<'a> {
    /// The player shown.
    pub(super) port: usize,
    pub(super) players: &'a [crate::pc_input::Player; 2],
    /// None before anything has looked for controllers (on Linux, that starts Wine).
    pub(super) seen: Option<&'a crate::pc_pads::Seen>,
    pub(super) keys: crate::pc_input::Held,
    /// The player and action waiting.
    pub(super) waiting: Option<(usize, usize)>,
    /// True on Linux when Wine is missing, so looking for controllers would fail.
    pub(super) linux_blocker: bool,
    /// True on Linux when a GameCube USB adapter is plugged in.
    pub(super) linux_gc_adapter: bool,
}

impl PcControls<'_> {
    pub(super) fn pad(&self, n: u8) -> Option<crate::pc_pads::Pad> {
        *self.seen?.pads.get(usize::from(n).checked_sub(1)?)?
    }

    pub(super) fn held(&self, player: usize) -> crate::pc_input::Held {
        match self.players[player].controller {
            None => self.keys,
            Some(n) => crate::pc_input::Held::pad(self.pad(n).map_or(0, |p| p.held)),
        }
    }
}

/// The Controllers card for the PC game: a player's device, then a key or button per action.
pub(super) fn pc_controls_card(ui: &mut egui::Ui, view: &PcControls) -> Option<PcControl> {
    use crate::pc_pads::Adapter;
    let small = |ui: &mut egui::Ui, text: &str, color| {
        ui.add(egui::Label::new(RichText::new(text).size(13.0).color(color)).wrap());
    };
    let mut action = None;
    card(ui, |ui| {
        ui.set_width(ui.available_width());
        if let Some(player) = controllers_heading(ui, ["Player 1", "Player 2"], view.port) {
            action = Some(PcControl::Player(player));
        }
        ui.label(
            RichText::new(if view.port == 0 {
                "You play with these when you host a room or play solo."
            } else {
                "You play with these when you join a room. In solo, they're a second player at this computer."
            })
            .color(WEAK),
        );
        ui.add_space(2.0);
        ui.push_id(view.port, |ui| pc_device(ui, view, &mut action));
        if let Some(seen) = view.seen {
            if let Some(why) = &seen.error {
                small(ui, &format!("Couldn't look for controllers: {why}"), BAD);
            }
            match seen.adapter {
                Adapter::NoDriver => small(
                    ui,
                    "Found a GameCube adapter without its WinUSB driver. Install it under GameCube adapter below.",
                    BAD,
                ),
                Adapter::Busy => small(
                    ui,
                    "Found a GameCube adapter that another program is using. Close Dolphin or \
                     pause gc2sdl to play with it here.",
                    BAD,
                ),
                Adapter::None | Adapter::Ready => {}
            }
            if pc::WINE && view.linux_gc_adapter && seen.ready && seen.pads.iter().all(Option::is_none) {
                small(
                    ui,
                    "GameCube adapter detected. On Linux, start gc2sdl so the PC game can \
                     read it as an Xbox controller.",
                    WEAK,
                );
            }
            if !seen.others.is_empty() {
                small(
                    ui,
                    &format!(
                        "Found {}, which Podrace can't read here. Steam Input or a tool like it \
                         can present it as an Xbox controller.",
                        seen.others.join(", ")
                    ),
                    BAD,
                );
            }
        }
        let [one, two] = view.players;
        if one.controller.is_some() && one.controller == two.controller {
            small(
                ui,
                "Both players use the same controller. That's fine in a room, but not on one computer.",
                BAD,
            );
        }
        ui.add_space(4.0);
        ui.push_id(view.port, |ui| pc_bindings(ui, view, &mut action));
    });
    action
}

/// The keyboard and each controller found, to pick one, and what the search is doing.
fn pc_device(ui: &mut egui::Ui, view: &PcControls, action: &mut Option<PcControl>) {
    use crate::pc_input::{device as kind_of, Kind, DEVICES};
    let port = view.port;
    let player = &view.players[port];
    ui.horizontal_wrapped(|ui| {
        let mut device = |value: Option<u8>, text: String, lit: bool, color| {
            let chosen = player.controller == value;
            let text = RichText::new(text).color(if chosen { TEXT } else { color });
            let mut button = egui::Button::new(text).min_size(Vec2::new(0.0, 32.0));
            if chosen {
                button = button.fill(HOVER).stroke(Stroke::new(1.5, TEXT));
            }
            if lit {
                button = button.stroke(Stroke::new(2.0, GOOD));
            }
            if ui.add(button).clicked() && !chosen {
                *action = Some(PcControl::Device(port, value));
            }
        };
        device(None, "Keyboard".into(), false, TEXT);
        for n in 1..=DEVICES {
            let (kind, number) = kind_of(Some(n));
            let label = |pad: Option<crate::pc_pads::Pad>| match kind {
                Kind::GameCube => format!("GameCube port {number}"),
                Kind::PlayStation => format!("PlayStation controller {number}"),
                _ => format!("{} {number}", pad.map_or("Controller", |p| p.maker())),
            };
            if let Some(pad) = view.pad(n) {
                device(Some(n), label(Some(pad)), pad.held != 0, TEXT);
            } else if player.controller == Some(n) {
                let gone = view.seen.is_some_and(|s| s.ready);
                let state = if gone { " (not connected)" } else { "" };
                device(Some(n), label(None) + state, false, WEAK);
            }
        }
        match view.seen {
            None => {
                let look = ui.add_enabled(
                    !view.linux_blocker,
                    egui::Button::new("Look for controllers").min_size(Vec2::new(0.0, 32.0)),
                );
                let look = if pc::WINE && !view.linux_blocker {
                    look.on_hover_text("Starts Wine, and sets up Podrace's Wine prefix the first time.")
                } else {
                    look
                };
                if look.clicked() {
                    *action = Some(PcControl::Look);
                }
                if view.linux_blocker {
                    ui.label(RichText::new("The PC game isn't set up yet: see Play.").small().color(WEAK));
                }
            }
            Some(seen) if seen.error.is_some() => {
                if ui.button("Try again").clicked() {
                    *action = Some(PcControl::Look);
                }
            }
            Some(seen) => {
                let state = if !seen.ready {
                    "Looking for controllers…"
                } else if seen.pads.iter().all(Option::is_none) {
                    "No controller found. Plug one in and it shows up here."
                } else {
                    "Press a button on a controller to light it up."
                };
                ui.label(RichText::new(state).small().color(WEAK));
            }
        }
    });
}

fn pc_bindings(ui: &mut egui::Ui, view: &PcControls, action: &mut Option<PcControl>) {
    use crate::pc_input::{choices, name, Kind, ACTIONS};
    let port = view.port;
    let player = &view.players[port];
    let kind = player.kind();
    let held = view.held(port);
    let device = if kind == Kind::Keyboard { "Key" } else { "Button" };
    // Side by side down to the smallest window.
    let width = ((ui.available_width() - GAP) / 2.0).min(GROUP);
    let bind = width - 116.0;
    let group = |ui: &mut egui::Ui, title: &str, actions: std::ops::Range<usize>, action: &mut Option<PcControl>| {
        ui.vertical(|ui| {
            ui.set_width(width);
            ui.spacing_mut().item_spacing = Vec2::new(6.0, 6.0);
            ui.horizontal(|ui| {
                cell(ui, title, 110.0, 14.0, 12.0, WEAK);
                cell(ui, device, bind, 14.0, 12.0, WEAK);
            });
            for i in actions {
                ui.horizontal(|ui| {
                    cell(ui, ACTIONS[i], 110.0, 28.0, 14.0, TEXT);
                    let code = player.codes()[i];
                    let waiting = view.waiting == Some((port, i));
                    let text = match (waiting, kind != Kind::Keyboard) {
                        (true, true) => "Press a button…".to_string(),
                        (true, false) => "Press a key…".to_string(),
                        _ => name(kind, code),
                    };
                    let response = bind_button(ui, &text, bind, waiting, held.has(code));
                    if response.clicked() {
                        *action = Some(if waiting {
                            PcControl::Stop
                        } else {
                            PcControl::Wait(port, i, false)
                        });
                        // Leave Enter and Space to the binding, not this button.
                        response.surrender_focus();
                    }
                    response.context_menu(|ui| {
                        egui::ScrollArea::vertical().max_height(320.0).show(ui, |ui| {
                            for (code, name) in choices(kind) {
                                if ui.button(name).clicked() {
                                    *action = Some(PcControl::Bind(port, i, code));
                                    ui.close();
                                }
                            }
                        });
                    });
                });
            }
        });
    };
    ui.horizontal_top(|ui| {
        ui.spacing_mut().item_spacing.x = GAP;
        group(ui, "Movement", 0..4, action);
        group(ui, "Actions", 4..ACTIONS.len(), action);
    });
    ui.add_space(4.0);
    ui.label(RichText::new("Switch left and right change characters in Free Play.").small().color(WEAK));
    ui.add_space(4.0);
    ui.horizontal_wrapped(|ui| {
        let waiting = view.waiting.is_some_and(|(p, _)| p == port);
        let response = ui.button(if waiting { "Stop" } else { "Set all in order" });
        if response.clicked() {
            *action = Some(if waiting {
                PcControl::Stop
            } else {
                PcControl::Wait(port, 0, true)
            });
            response.surrender_focus();
        }
        if ui.button(format!("Reset player {}", port + 1)).clicked() {
            *action = Some(PcControl::Reset(port));
        }
        ui.label(
            RichText::new("Click to set, right-click to pick from a list, Esc to cancel.")
                .small()
                .color(WEAK),
        );
    });
}

pub(super) enum PortAction {
    /// Show this port.
    Port(u8),
    /// Wait for a key for this input (or stop waiting, if it already was).
    Bind(&'static str),
    Clear(&'static str),
    /// Bind this gamepad control (SDL's name) to the input, or with None, clear its controls.
    Button(&'static str, Option<&'static str>),
    /// Move the port's gamepad buttons to this gamepad (0 is the first).
    Gamepad(u8),
    Reset,
}

/// Whether the launcher saw a GameCube adapter plugged in.
#[derive(Clone, Copy, PartialEq, Eq)]
pub(super) enum AdapterSeen {
    Found,
    Missing,
    /// Not read yet, or not something this platform reads (macOS).
    Unknown,
}

impl AdapterSeen {
    pub(super) fn of(status: Option<&adapter::Status>) -> Self {
        match status {
            Some(adapter::Status::Linux(linux)) if !linux.adapters.is_empty() => Self::Found,
            Some(adapter::Status::Windows(windows)) if !windows.adapters.is_empty() => Self::Found,
            Some(adapter::Status::Linux(_) | adapter::Status::Windows(_)) => Self::Missing,
            Some(adapter::Status::Unsupported) | None => Self::Unknown,
        }
    }
}

/// The Controllers card for one port.
pub(super) struct PortView<'a> {
    pub(super) port: u8,
    pub(super) bindings: &'a controls::PortBindings,
    /// The other port's gamepad, when it has gamepad buttons.
    pub(super) other_gamepad: Option<u8>,
    /// Keys the other port has too, so one press moves both players.
    pub(super) shared_keys: Vec<String>,
    pub(super) adapter: AdapterSeen,
    /// The input listening for a key.
    pub(super) waiting: Option<&'static str>,
}

/// The Controllers card: ports 1 and 2, each played by a GameCube controller on the adapter when
/// one is in that port, else by the keys and gamepad buttons set here.
pub(super) fn controllers_card(ui: &mut egui::Ui, view: PortView) -> Option<PortAction> {
    let port = view.port;
    let mut action = None;
    card(ui, |ui| {
        ui.set_width(ui.available_width());
        if let Some(i) = controllers_heading(ui, ["Port 1", "Port 2"], usize::from(port - 1)) {
            action = Some(PortAction::Port(i as u8 + 1));
        }
        ui.label(
            RichText::new(if port == 1 {
                "You play with these, in a room or solo."
            } else {
                "A second player at this computer, in solo games or when you host in spectator mode."
            })
            .color(WEAK),
        );
        ui.add_space(2.0);
        match view.adapter {
            AdapterSeen::Found => state_line(
                ui,
                GOOD,
                &format!(
                    "GameCube adapter connected. A controller in port {port} overrides the bindings below."),
            ),
            AdapterSeen::Missing => ui.label(
                RichText::new(format!(
                    "No GameCube adapter detected. Plug one in to use port {port} on it, or set bindings below."
                ))
                .color(WEAK),
            ),
            AdapterSeen::Unknown => ui.label(
                RichText::new(format!(
                    "A controller in adapter port {port} overrides the bindings below."))
                .color(WEAK),
            ),
        };
        if view.adapter == AdapterSeen::Found {
            egui::CollapsingHeader::new(format!("Keys and gamepad for port {port}"))
                .id_salt(("port setup", port))
                .default_open(view.waiting.is_some())
                .show_unindented(ui, |ui| port_bindings(ui, &view, &mut action));
        } else {
            port_bindings(ui, &view, &mut action);
        }
    });
    action
}

/// A port's gamepad, then a key and a gamepad button per input.
fn port_bindings(ui: &mut egui::Ui, view: &PortView, action: &mut Option<PortAction>) {
    let PortView { port, bindings, other_gamepad, shared_keys, waiting, .. } = view;
    let gamepad = bindings.gamepad;
    let plugged = match &bindings.device {
        controls::PortDevice::Keyboard if *port == 1 => {
            format!("Always plugged in: the keyboard and gamepad {} both play.", gamepad + 1)
        }
        controls::PortDevice::Keyboard => {
            "Always plugged in, because it has keys. Clear them to plug it in only while its gamepad is connected.".into()
        }
        controls::PortDevice::Gamepad(n) => format!("Plugged in while gamepad {} is connected.", n + 1),
        controls::PortDevice::Other(device) => {
            format!("Plays on {device}, from Dolphin's own setup. Keys and gamepad buttons set here work too.")
        }
        controls::PortDevice::Unplugged => "Unplugged. Set a key or a gamepad button to plug it in.".into(),
    };
    ui.add_space(4.0);
    ui.horizontal(|ui| {
        egui::ComboBox::from_id_salt(("port gamepad", port))
            .selected_text(format!("Gamepad {}", gamepad + 1))
            .width(110.0)
            .show_ui(ui, |ui| {
                for n in 0..4u8 {
                    if ui.selectable_label(n == gamepad, format!("Gamepad {}", n + 1)).clicked() && n != gamepad {
                        *action = Some(PortAction::Gamepad(n));
                    }
                }
            })
            .response
            .on_hover_text("Gamepads count in the order they were connected.");
        ui.add(egui::Label::new(RichText::new(plugged).small().color(WEAK)).wrap());
    });
    let mut warn = |text: String| {
        ui.label(RichText::new(text).color(BAD));
    };
    if *other_gamepad == Some(gamepad) {
        warn(format!(
            "Port {} uses gamepad {} too: pick another so each player has their own.",
            3 - port,
            gamepad + 1
        ));
    }
    if !shared_keys.is_empty() {
        warn(format!(
            "Port {} uses {} too: one press moves both players. Give each port its own keys.",
            3 - port,
            shared_keys.join(", ")
        ));
    }
    ui.add_space(4.0);
    // Four groups to a row when they fit, else two, so a row never holds one alone.
    let room = ui.available_width();
    let per_row = if room >= 4.0 * GROUP + 3.0 * GAP { 4 } else { 2 };
    let group_width = ((room - GAP) / 2.0).min(GROUP);
    let button = (group_width - 56.0) / 2.0;
    for row in ["Buttons", "Control stick", "C-stick", "D-pad"].chunks(per_row) {
        ui.horizontal_top(|ui| {
            ui.spacing_mut().item_spacing = Vec2::new(GAP, 14.0);
            for &group in row {
                ui.vertical(|ui| {
                    ui.set_width(group_width);
                    ui.spacing_mut().item_spacing = Vec2::new(6.0, 6.0);
                    ui.horizontal(|ui| {
                        let name = if group == "Control stick" { "Stick" } else { group };
                        for (text, width) in [(name, 44.0), ("Key", button), ("Gamepad", button)] {
                            cell(ui, text, width, 14.0, 12.0, WEAK);
                        }
                    });
                    for input in controls::PAD_INPUTS.iter().filter(|p| p.group == group) {
                        ui.horizontal(|ui| {
                            cell(ui, input.label, 44.0, 28.0, 14.0, TEXT);
                            let listening = *waiting == Some(input.key);
                            let keys = bindings.keys.get(input.key).map(|k| k.join(" / ")).unwrap_or_default();
                            let text = match (listening, keys.is_empty()) {
                                (true, _) => "Press key…",
                                (false, true) => "None",
                                _ => &keys,
                            };
                            let response = bind_button(ui, text, button, listening, false);
                            if response.clicked() {
                                *action = Some(PortAction::Bind(input.key));
                                // Leave Enter and Space to the binding, not this button.
                                response.surrender_focus();
                            }
                            if response.secondary_clicked() {
                                *action = Some(PortAction::Clear(input.key));
                            }
                            let buttons: Vec<String> = bindings
                                .buttons
                                .get(input.key)
                                .map(|b| b.iter().map(|c| controls::gamepad_label(c)).collect())
                                .unwrap_or_default();
                            let text = if buttons.is_empty() {
                                RichText::new("None").size(14.0).color(FAINT)
                            } else {
                                RichText::new(buttons.join(" / ")).size(14.0).color(TEXT)
                            };
                            let (response, _) = egui::containers::menu::MenuButton::from_button(
                                egui::Button::new(text).min_size(Vec2::new(button, 28.0)).truncate(),
                            )
                            .ui(ui, |ui| {
                                egui::ScrollArea::vertical().max_height(320.0).show(ui, |ui| {
                                    if ui.button("None").clicked() {
                                        *action = Some(PortAction::Button(input.key, None));
                                    }
                                    for (control, _, long) in controls::GAMEPAD_CONTROLS {
                                        if ui.button(*long).clicked() {
                                            *action = Some(PortAction::Button(input.key, Some(control)));
                                        }
                                    }
                                });
                            });
                            if response.secondary_clicked() {
                                *action = Some(PortAction::Button(input.key, None));
                            }
                        });
                    }
                });
            }
        });
    }
    ui.add_space(4.0);
    ui.horizontal_wrapped(|ui| {
        if ui.button(format!("Reset port {port}")).clicked() {
            *action = Some(PortAction::Reset);
        }
        ui.label(
            RichText::new("Click to set, right-click to clear, Esc to cancel.")
                .small()
                .color(WEAK),
        )
        .on_hover_text("The game window needs focus for the keyboard to reach it.");
    });
}

pub(super) enum KeyPress {
    Key(&'static str),
    Unsupported,
    Cancel,
}

/// The key pressed this frame while a binding waits, taking it from the rest of the window. Shift,
/// Ctrl and Alt bind on their own (egui reports them only as modifiers). Windows and macOS name
/// keys by position, Linux by the layout's symbol.
pub(super) fn take_key_press(ui: &mut egui::Ui) -> Option<KeyPress> {
    ui.input_mut(|i| {
        let mut press = None;
        for event in &i.events {
            if let egui::Event::Key { key, physical_key, pressed: true, repeat: false, .. } = event {
                let key = if cfg!(target_os = "linux") { *key } else { physical_key.unwrap_or(*key) };
                press = Some(if key == egui::Key::Escape {
                    KeyPress::Cancel
                } else {
                    controls::key_name(key).map_or(KeyPress::Unsupported, KeyPress::Key)
                });
            }
        }
        if press.is_none() {
            press = if i.modifiers.shift {
                Some(KeyPress::Key("Shift"))
            } else if i.modifiers.ctrl {
                Some(KeyPress::Key("Ctrl"))
            } else if i.modifiers.alt {
                Some(KeyPress::Key("Alt"))
            } else {
                None
            };
        }
        i.events.retain(|e| !matches!(e, egui::Event::Key { .. } | egui::Event::Text(_)));
        press
    })
}

/// A key, drawn as a keycap.
pub(super) fn keycap(ui: &mut egui::Ui, key: &str) {
    egui::Frame::new()
        .fill(RAISED)
        .stroke(Stroke::new(1.0, EDGE_HOVER))
        .corner_radius(ROUND)
        .inner_margin(Margin::symmetric(8, 2))
        .show(ui, |ui| {
            ui.label(RichText::new(key).size(14.0).color(TEXT));
        });
}
