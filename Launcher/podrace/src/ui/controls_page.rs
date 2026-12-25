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
        use crate::pc_input::{defaults, keys_held, ACTIONS};
        const ESC: u8 = 27;
        const START: usize = ACTIONS.len() - 1;
        self.pc_controls_shown = true;
        if busy {
            self.pc_pads = None;
            self.pc_binding = None;
        } else if !linux_blocker
            && self.pc_pads.is_none()
            && pc::prefix_ready(&pc::prefix(&self.dirs.data))
        {
            self.look_for_pads();
        }
        let seen = self.pc_pads.as_ref().map(|w| w.seen());
        let players = self.settings.pc_players;
        let view = PcControls {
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
                (waiting.all && waiting.action < START).then_some(PcBinding {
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
                    page_header(ui, "Controls", "Each player's controller or keyboard for the PC game.");
                    self.banners(ui);
                    ui.add_enabled_ui(!busy, |ui| self.pc_controls(ui, busy, blocker, gc_adapter));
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
                    "A GameCube controller on the adapter plays without setup. Without one, set up the keyboard or a gamepad.",
                );
                self.banners(ui);
                card(ui, |ui| {
                    ui.set_width(ui.available_width());
                    heading(ui, "Hotkeys");
                    let reset = controls::reset_binding(&self.dirs.user).unwrap_or_else(|| "Not bound".into());
                    egui::Grid::new("keys").num_columns(2).min_col_width(150.0).spacing([16.0, 10.0]).show(ui, |ui| {
                        // Dolphin writes alternatives as "R|SDL/0/*:Back": a key, or a gamepad's button.
                        let reset: Vec<String> = reset
                            .split('|')
                            .map(|k| match k.rsplit_once(':') {
                                Some((device, button)) if device.contains('/') => format!("{button} on a gamepad"),
                                _ => k.to_string(),
                            })
                            .collect();
                        let reset: Vec<&str> = reset.iter().map(String::as_str).collect();
                        for (what, keys, between) in [
                            ("Reset", reset, "or"),
                            (
                                "Fullscreen",
                                if cfg!(windows) { vec!["Alt+Enter", "F11"] } else { vec!["Alt+Enter"] },
                                "or",
                            ),
                        ] {
                            ui.label(RichText::new(what).color(WEAK));
                            ui.horizontal(|ui| {
                                ui.spacing_mut().item_spacing.x = 6.0;
                                for (i, k) in keys.into_iter().enumerate() {
                                    if i > 0 {
                                        ui.label(RichText::new(between).color(FAINT));
                                    }
                                    keycap(ui, k);
                                }
                            });
                            ui.end_row();
                        }
                    });
                    ui.add_space(4.0);
                    ui.label(
                        RichText::new("Reset presses the console's reset button for both players on the same frame: \
                             use it on an episode's last status screen to skip the ending.")
                            .color(WEAK),
                    );
                });
                self.controllers_section(ui);
                card(ui, |ui| {
                    ui.set_width(ui.available_width());
                    heading(ui, "Copy or reset");
                    ui.label(
                        RichText::new("Copying brings Dolphin's ports 1 and 2 into the setup above. A port Dolphin \
                             doesn't play keeps what it has here, and port 1 always keeps keys.")
                            .color(WEAK),
                    );
                    ui.add_space(4.0);
                    ui.horizontal_wrapped(|ui| {
                        if let Some(dir) = controls::dolphin_config_dirs().into_iter().next() {
                            if ui
                                .button("Copy my Dolphin controls")
                                .on_hover_text(dir.display().to_string())
                                .clicked()
                            {
                                self.import_controls(&dir);
                            }
                        }
                        if ui
                            .button("Copy from another Dolphin…")
                            .on_hover_text("Pick the GCPadNew.ini in a Dolphin's Config folder, such as a portable Dolphin's User/Config.")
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
                        if ui.button("Use Podrace's defaults").clicked() {
                            self.binding = None;
                            match controls::reset_defaults(&self.dirs.user) {
                                Ok(()) => self.notice = Some(self.controls_saved("Controls are back to Podrace's defaults.")),
                                Err(e) => self.error = Some(e.to_string()),
                            }
                        }
                        if ui.button("Open the config folder").clicked() {
                            open_path(&controls::config_dir(&self.dirs.user));
                        }
                    });
                    ui.label(
                        RichText::new("For analog triggers, dead zones or anything else, use Podrace Dolphin \
                             (Settings, then All options): Controllers, then Configure for port 1 or 2. Mappings are in \
                             Dolphin's GCPadNew.ini and Hotkeys.ini (General/Reset).")
                            .small()
                            .color(FAINT),
                    );
                });
                self.adapter_section(ui);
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

/// The rate the adapter runs at, as a pill: gold when overclocked.
pub(super) fn rate_pill(ui: &mut egui::Ui, hz: Option<u32>) {
    match hz {
        Some(hz) if hz > adapter::STOCK_HZ => pill(ui, &format!("{hz} Hz"), ACCENT),
        Some(hz) => pill(ui, &format!("{hz} Hz"), WEAK),
        None => pill(ui, "Not plugged in", WEAK),
    }
}

/// The card's heading, with the adapter's rate on the right.
pub(super) fn adapter_heading(ui: &mut egui::Ui, hz: Option<u32>) {
    ui.horizontal(|ui| {
        heading(ui, "GameCube adapter");
        ui.with_layout(Layout::right_to_left(Align::Center), |ui| rate_pill(ui, hz));
    });
}

/// Rates as a row of joined buttons; true when one was clicked.
pub(super) fn rate_picker(ui: &mut egui::Ui, value: &mut u32, enabled: bool) -> bool {
    let cell = Vec2::new(92.0, 36.0);
    let (rect, _) = ui.allocate_exact_size(
        Vec2::new(cell.x * adapter::RATES.len() as f32, cell.y),
        Sense::hover(),
    );
    let p = ui.painter();
    p.rect_filled(rect, 8, WELL);
    p.rect_stroke(rect, 8, Stroke::new(1.0, EDGE), egui::StrokeKind::Inside);
    let mut clicked = false;
    for (i, hz) in adapter::RATES.into_iter().enumerate() {
        let r = Rect::from_min_size(rect.min + Vec2::new(cell.x * i as f32, 0.0), cell);
        let id = ui.scope_id().with(("adapter-rate", hz));
        let sense = if enabled {
            Sense::click()
        } else {
            Sense::hover()
        };
        let response = ui.interact(r, id, sense);
        let selected = *value == hz;
        let inner = r.shrink(3.0);
        let p = ui.painter();
        if selected {
            p.rect_filled(
                inner,
                6,
                if enabled {
                    ACCENT
                } else {
                    ACCENT.gamma_multiply(0.5)
                },
            );
        } else if response.hovered() && enabled {
            p.rect_filled(inner, 6, HOVER);
        }
        let color = match (selected, enabled) {
            (true, _) => INK,
            (false, true) => TEXT,
            (false, false) => FAINT,
        };
        p.text(
            inner.center(),
            Align2::CENTER_CENTER,
            format!("{hz} Hz"),
            FontId::proportional(15.0),
            color,
        );
        if response.clicked() {
            *value = hz;
            clicked = true;
        }
        if enabled {
            response.on_hover_cursor(egui::CursorIcon::PointingHand);
        }
    }
    clicked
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
    ui.label(
        RichText::new(
            "On Linux, the gcadapter-oc kernel module overclocks the adapter. Podrace shows the rate \
             the kernel polls it at.",
        )
        .color(WEAK),
    );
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
        } else {
            ui.label(RichText::new("gcadapter_oc isn't loaded").color(WEAK));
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
                .on_hover_text("Downloads Slippi’s WinUSB installer for the GameCube adapter. Windows may ask for administrator permission.")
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

pub(super) fn pc_controls_card(ui: &mut egui::Ui, view: &PcControls) -> Option<PcControl> {
    use crate::pc_pads::Adapter;
    let small = |ui: &mut egui::Ui, text: &str, color| {
        ui.add(egui::Label::new(RichText::new(text).size(13.0).color(color)).wrap());
    };
    let mut action = None;
    card(ui, |ui| {
        ui.set_width(ui.available_width());
        heading(ui, "PC controls");
        small(
            ui,
            "Click an action, then press the key or button for it. Right-click picks from a list. \
             In a room, the host plays with Player 1's controls and the guest with Player 2's.",
            WEAK,
        );
        match view.seen {
            None => {
                if view.linux_blocker {
                    small(ui, "Install Wine above before looking for controllers.", WEAK);
                } else if pc::WINE {
                    small(
                        ui,
                        "Looking for controllers starts Wine and sets up Podrace's prefix on the first run.",
                        WEAK,
                    );
                }
                if ui
                    .add_enabled(!view.linux_blocker, egui::Button::new("Look for controllers"))
                    .clicked()
                {
                    action = Some(PcControl::Look);
                }
            }
            Some(seen) => {
                if let Some(why) = &seen.error {
                    small(ui, &format!("Couldn't look for controllers: {why}"), BAD);
                    if ui.button("Try again").clicked() {
                        action = Some(PcControl::Look);
                    }
                } else if !seen.ready {
                    small(ui, "Looking for controllers…", WEAK);
                } else if seen.pads.iter().all(Option::is_none) {
                    small(ui, "No controller found. Plug one in and it shows up here.", WEAK);
                } else {
                    small(ui, "Press a button on a controller and it lights up here.", WEAK);
                }
                match seen.adapter {
                    Adapter::NoDriver => small(
                        ui,
                        "Found a GameCube adapter without its WinUSB driver. The Controls page can \
                         set that up.",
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
                if pc::WINE
                    && view.linux_gc_adapter
                    && seen.ready
                    && seen.pads.iter().all(Option::is_none)
                {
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
        }
        for port in 0..view.players.len() {
            ui.push_id(port, |ui| {
                if let Some(chosen) = pc_player_controls(ui, view, port) {
                    action = Some(chosen);
                }
            });
        }
        let [one, two] = view.players;
        if one.controller.is_some() && one.controller == two.controller {
            small(
                ui,
                "Both players use the same controller. That's fine in a room, but not on one computer.",
                BAD,
            );
        }
    });
    action
}

pub(super) fn pc_player_controls(ui: &mut egui::Ui, view: &PcControls, port: usize) -> Option<PcControl> {
    use crate::pc_input::{choices, device as kind_of, name, Kind, ACTIONS, DEVICES};
    let player = &view.players[port];
    let kind = player.kind();
    let held = view.held(port);
    let mut action = None;
    list_row(ui, &format!("Player {}", port + 1), |ui| {
        let mut device = |value: Option<u8>, text: String, lit: bool, color| {
            let chosen = player.controller == value;
            let text = RichText::new(text).color(if chosen { INK } else { color });
            let mut button = egui::Button::new(text);
            if chosen {
                button = button.fill(ACCENT);
            }
            if lit {
                button = button.stroke(Stroke::new(2.0, GOOD));
            }
            if ui.add(button).clicked() && !chosen {
                action = Some(PcControl::Device(port, value));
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
    });
    ui.add_space(4.0);
    let columns = ((ui.available_width() / 272.0) as usize).clamp(1, 3);
    let rows = ACTIONS.len().div_ceil(columns);
    egui::Grid::new("actions").spacing([18.0, 6.0]).show(ui, |ui| {
        for row in 0..rows {
            for i in (row..ACTIONS.len()).step_by(rows) {
                ui.horizontal(|ui| {
                    let (rect, _) = ui.allocate_exact_size(Vec2::new(104.0, 28.0), Sense::hover());
                    ui.painter().text(
                        rect.left_center(),
                        Align2::LEFT_CENTER,
                        ACTIONS[i],
                        FontId::proportional(14.0),
                        WEAK,
                    );
                    let code = player.codes()[i];
                    let waiting = view.waiting == Some((port, i));
                    let text = match (waiting, kind != Kind::Keyboard) {
                        (true, true) => RichText::new("Press a button…").color(INK),
                        (true, false) => RichText::new("Press a key…").color(INK),
                        _ => RichText::new(name(kind, code)).color(TEXT),
                    };
                    let mut button =
                        egui::Button::new(text.size(14.0)).min_size(Vec2::new(136.0, 28.0));
                    if waiting {
                        button = button.fill(ACCENT);
                    } else if held.has(code) {
                        button = button.stroke(Stroke::new(2.0, GOOD));
                    }
                    let response = ui.add(button);
                    if response.clicked() {
                        action = Some(if waiting {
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
                                    action = Some(PcControl::Bind(port, i, code));
                                    ui.close();
                                }
                            }
                        });
                    });
                });
            }
            ui.end_row();
        }
    });
    ui.add_space(4.0);
    ui.horizontal(|ui| {
        let waiting = view.waiting.is_some_and(|(p, _)| p == port);
        let response = ui.button(if waiting { "Stop" } else { "Set all in order" });
        if response.clicked() {
            action = Some(if waiting {
                PcControl::Stop
            } else {
                PcControl::Wait(port, 0, true)
            });
            response.surrender_focus();
        }
        if ui.button("Reset").clicked() {
            action = Some(PcControl::Reset(port));
        }
    });
    action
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
    let PortView { port, bindings, other_gamepad, shared_keys, adapter, waiting } = view;
    let mut action = None;
    card(ui, |ui| {
        ui.set_width(ui.available_width());
        ui.horizontal(|ui| {
            heading(ui, "Controllers");
            ui.add_space(12.0);
            for p in [1u8, 2] {
                if ui.selectable_label(port == p, format!("Port {p}")).clicked() && port != p {
                    action = Some(PortAction::Port(p));
                }
            }
        });
        let who = if port == 1 { "You play port 1" } else { "Port 2 is a second player at this computer, in solo games" };
        let adapter_text = match adapter {
            AdapterSeen::Found => format!(
                "GameCube adapter found: a controller in its port {port} plays port {port}, with nothing to set up. \
                 With nothing in that port, port {port} plays on the keys and gamepad below."
            ),
            AdapterSeen::Missing => format!(
                "No GameCube adapter found, so port {port} plays on the keys and gamepad below. \
                 Plug one in and a controller in its port {port} plays instead."
            ),
            AdapterSeen::Unknown => format!(
                "A GameCube controller in an adapter's port {port} plays port {port}. \
                 Without one, port {port} plays on the keys and gamepad below."
            ),
        };
        ui.label(RichText::new(format!("{who}. {adapter_text}")).color(WEAK));
        ui.add_space(6.0);
        let gamepad = bindings.gamepad;
        let plugged = match &bindings.device {
            controls::PortDevice::Keyboard if port == 1 => {
                format!("Always plugged in: the keyboard and gamepad {} both play it.", gamepad + 1)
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
        ui.horizontal_wrapped(|ui| {
            ui.label(RichText::new(plugged).color(TEXT));
        });
        ui.add_space(6.0);
        let mut body = |ui: &mut egui::Ui| {
            ui.horizontal(|ui| {
                ui.label(RichText::new("Gamepad").color(WEAK));
                egui::ComboBox::from_id_salt(("port gamepad", port))
                    .selected_text(format!("Gamepad {}", gamepad + 1))
                    .width(110.0)
                    .show_ui(ui, |ui| {
                        for n in 0..4u8 {
                            if ui.selectable_label(n == gamepad, format!("Gamepad {}", n + 1)).clicked() && n != gamepad {
                                action = Some(PortAction::Gamepad(n));
                            }
                        }
                    });
                ui.label(RichText::new("Gamepads count in the order they were connected.").small().color(FAINT));
            });
            if other_gamepad == Some(gamepad) {
                ui.label(
                    RichText::new(format!(
                        "Port {} uses gamepad {} too: pick another so each player has their own.",
                        3 - port,
                        gamepad + 1
                    ))
                    .color(BAD),
                );
            }
            if !shared_keys.is_empty() {
                ui.label(
                    RichText::new(format!(
                        "Port {} uses {} too: one press moves both players. Give each port its own keys.",
                        3 - port,
                        shared_keys.join(", ")
                    ))
                    .color(BAD),
                );
            }
            ui.add_space(4.0);
            ui.label(
                RichText::new(
                    "Click a key, then press its new key: Esc cancels, right-click clears. Click a gamepad \
                     button to pick it. The game window needs focus for the keyboard to reach it.",
                )
                .color(WEAK),
            );
            ui.add_space(8.0);
            // Four groups to a row when they fit, else two, so a row never holds one alone.
            const GROUP: f32 = 268.0;
            const GAP: f32 = 28.0;
            let room = ui.available_width();
            let per_row = if room >= 4.0 * GROUP + 3.0 * GAP {
                4
            } else if room >= 2.0 * GROUP + GAP {
                2
            } else {
                1
            };
            for row in ["Buttons", "Control stick", "C-stick", "D-pad"].chunks(per_row) {
                ui.horizontal_top(|ui| {
                    ui.spacing_mut().item_spacing = Vec2::new(GAP, 14.0);
                    for &group in row {
                        ui.vertical(|ui| {
                            ui.set_width(GROUP);
                            ui.spacing_mut().item_spacing.y = 6.0;
                            ui.horizontal(|ui| {
                                ui.spacing_mut().item_spacing.x = 6.0;
                                let name = if group == "Control stick" { "Stick" } else { group };
                                for (text, width) in [(name, 44.0), ("Key", 106.0), ("Gamepad", 106.0)] {
                                    let (rect, _) = ui.allocate_exact_size(Vec2::new(width, 14.0), Sense::hover());
                                    ui.painter().text(
                                        rect.left_center(),
                                        Align2::LEFT_CENTER,
                                        text,
                                        FontId::proportional(12.0),
                                        FAINT,
                                    );
                                }
                            });
                            for input in controls::PAD_INPUTS.iter().filter(|p| p.group == group) {
                                ui.horizontal(|ui| {
                                    ui.spacing_mut().item_spacing.x = 6.0;
                                    let (rect, _) = ui.allocate_exact_size(Vec2::new(44.0, 22.0), Sense::hover());
                                    ui.painter().text(
                                        rect.left_center(),
                                        Align2::LEFT_CENTER,
                                        input.label,
                                        FontId::proportional(14.0),
                                        WEAK,
                                    );
                                    let listening = waiting == Some(input.key);
                                    let keys = bindings.keys.get(input.key).map(|k| k.join(" / ")).unwrap_or_default();
                                    let text = if listening {
                                        RichText::new("Press key…").color(INK)
                                    } else if keys.is_empty() {
                                        RichText::new("None").color(FAINT)
                                    } else {
                                        RichText::new(keys).color(TEXT)
                                    };
                                    let mut button = egui::Button::new(text).min_size(Vec2::new(106.0, 22.0));
                                    if listening {
                                        button = button.fill(ACCENT);
                                    }
                                    let response = ui.add(button);
                                    if response.clicked() {
                                        action = Some(PortAction::Bind(input.key));
                                        // Leave Enter and Space to the binding, not this button.
                                        response.surrender_focus();
                                    }
                                    if response.secondary_clicked() {
                                        action = Some(PortAction::Clear(input.key));
                                    }
                                    let buttons: Vec<String> = bindings
                                        .buttons
                                        .get(input.key)
                                        .map(|b| b.iter().map(|c| controls::gamepad_label(c)).collect())
                                        .unwrap_or_default();
                                    let text = if buttons.is_empty() {
                                        RichText::new("None").color(FAINT)
                                    } else {
                                        RichText::new(buttons.join(" / ")).color(TEXT)
                                    };
                                    let (response, _) = egui::containers::menu::MenuButton::from_button(
                                        egui::Button::new(text).min_size(Vec2::new(106.0, 22.0)),
                                    )
                                    .ui(ui, |ui| {
                                        egui::ScrollArea::vertical().max_height(320.0).show(ui, |ui| {
                                            if ui.button("None").clicked() {
                                                action = Some(PortAction::Button(input.key, None));
                                            }
                                            for (control, _, long) in controls::GAMEPAD_CONTROLS {
                                                if ui.button(*long).clicked() {
                                                    action = Some(PortAction::Button(input.key, Some(control)));
                                                }
                                            }
                                        });
                                    });
                                    if response.secondary_clicked() {
                                        action = Some(PortAction::Button(input.key, None));
                                    }
                                });
                            }
                        });
                    }
                });
            }
            ui.add_space(8.0);
            if ui.button(format!("Reset port {port}")).clicked() {
                action = Some(PortAction::Reset);
            }
        };
        if adapter == AdapterSeen::Found {
            egui::CollapsingHeader::new(format!("Keys and gamepad for port {port}"))
                .id_salt(("port setup", port))
                .default_open(waiting.is_some())
                .show(ui, body);
        } else {
            body(ui);
        }
    });
    action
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
        .corner_radius(5)
        .inner_margin(Margin::symmetric(8, 2))
        .show(ui, |ui| {
            ui.label(RichText::new(key).size(14.0).color(TEXT));
        });
}
