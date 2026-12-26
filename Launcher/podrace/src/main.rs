//! Podrace: finds your co-op partner, then starts both games together over a rollback link; or
//! starts the game for one player on their own (a solo run).

#![cfg_attr(not(debug_assertions), windows_subsystem = "windows")]

mod adapter;
mod art;
mod chapters;
mod codes;
mod combined_runs;
mod controls;
mod disc;
mod export;
mod game;
mod game_art;
mod gc_mods;
mod mod_files;
mod mods;
mod net;
mod pc;
mod pc_input;
mod pc_linux;
mod pc_pads;
mod pc_replays;
mod pc_saves;
mod replays;
mod settings;
mod shaders;
mod ui;
mod update;

use std::net::SocketAddr;
use std::sync::mpsc::{Receiver, Sender};
use std::sync::Arc;

use eframe::egui;
use podrace_proto::{ClientMsg, PlayerInfo, RoomSettings, ServerMsg};

use codes::Codes;
use disc::DiscId;
use game::{Game, LinkPlan};
use settings::{Dirs, Settings};

pub const VERSION: &str = env!("CARGO_PKG_VERSION");

pub enum Event {
    Server(u64, ServerMsg),
    Disconnected(u64, Option<String>),
    /// Signalling from a run's game, tagged with its run generation.
    GameSignal(u64, serde_json::Value),
    /// From a run's, a solo run's or a replay's game: its status and detail.
    GameStatus(game::Kind, String, String),
    /// The emulator rolled over to a fresh `.podrace` file on a new run mid-session.
    GameReplay(game::Kind, std::path::PathBuf),
    GameExited(game::Kind, Option<i32>),
    Update(update::Status),
    ReplaysListed(
        u64,
        Vec<replays::Replay>,
        Vec<combined_runs::CombinedRun>,
        Vec<combined_runs::SuggestedChain>,
    ),
    PcReplaysListed(
        u64,
        Vec<pc_replays::PcReplay>,
        Vec<combined_runs::CombinedRun>,
        Vec<combined_runs::SuggestedChain>,
    ),
    /// The GameCube adapter's state, read off the UI thread.
    Adapter(adapter::Status),
    /// A change to the adapter's rate finished.
    AdapterApplied(adapter::Change, Result<adapter::Applied, String>),
    /// The PC game started solo, or why it couldn't.
    PcStarted(Result<pc::SoloGame, String>),
    PcSoloExited,
    /// A linked PC game finished starting off the UI thread, or why it couldn't.
    PcLinkStarted(u64, Result<pc::LinkedGame, String>),
    /// A PC replay finished starting off the UI thread, or why it couldn't.
    PcReplayStarted(Result<pc::ReplayGame, String>),
    /// Status or mismatch report from a running PC replay.
    PcReplayStatus(String, String),
    /// A running PC replay exited.
    PcReplayExited(Option<i32>),
}

/// The two versions of the game. A room is for one of them, and so are its mods.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum RoomMode {
    GameCube,
    Pc,
}

enum RunningGame {
    Emulator(Game),
    Pc(pc::LinkedGame),
}

impl RunningGame {
    fn signal(&self, data: &serde_json::Value) {
        match self {
            Self::Emulator(game) => game.signal(data),
            Self::Pc(game) => game.signal(data),
        }
    }

    fn stop(&self, reason: &str) {
        match self {
            Self::Emulator(game) => game.stop(reason),
            Self::Pc(game) => game.stop(reason),
        }
    }

    fn log(&self) -> &std::path::Path {
        match self {
            Self::Emulator(game) => &game.log,
            Self::Pc(game) => &game.log,
        }
    }
}

struct Peer {
    seat: u8,
    id: String,
    player: PlayerInfo,
    ready: bool,
    /// PC: the mods that change only what this player sees. A GameCube room has none.
    looks: Vec<mods::Used>,
}

struct Lobby {
    mode: RoomMode,
    room: net::Room,
    code: Option<String>,
    seat: u8,
    id: String,
    peer: Option<Peer>,
    ready: bool,
    player_ports: bool,
    swapped: bool,
    room_settings_sync: bool,
    fast_loads_supported: bool,
    room_settings: RoomSettings,
    /// The host's pick for this room: it plays ports 1 and 2 and the guest watches. Not saved.
    spectator: bool,
    fast_loads: bool,
    chat: String,
    /// The room server went away mid-run: the run carries on over its own link.
    offline: bool,
    /// The room server's addresses, to come back to.
    urls: Vec<String>,
    /// The server's token for this seat (`Hello::resume`); None from servers before 0.7.
    resume: Option<String>,
    /// Offline mid-run: when to try the room server again, and until when it holds the seat.
    reconnect: Option<Reconnect>,
    /// The game's signals while offline, sent once back (the link may need them to rebuild).
    held_signals: Vec<serde_json::Value>,
    /// The host's seat was given up mid-run: leave the room once the run ends.
    host_gone: bool,
    /// PC: both seats use the exact snapshot sent just before Start.
    host_saves: Option<pc_saves::Saves>,
    /// Protect pc-link from another launcher until we leave the room.
    _pc_lock: Option<std::fs::File>,
    /// PC: a player reset the run (Ctrl+Shift+R), so both launchers ready up again once their
    /// game has closed and the host starts the next run.
    restart: bool,
    /// The host has asked the server to start and it hasn't answered yet.
    starting: bool,
    /// PC: what the partner was last told about our mods (`tell_mods`).
    told_mods: Option<serde_json::Value>,
}

struct Reconnect {
    attempt: u32,
    at: std::time::Instant,
    until: std::time::Instant,
}

/// Signals kept while offline; the link offers again on its own after that.
const MAX_HELD_SIGNALS: usize = 64;

impl Reconnect {
    fn first() -> Self {
        let now = std::time::Instant::now();
        Self {
            attempt: 0,
            at: now + std::time::Duration::from_secs(1),
            until: now + std::time::Duration::from_secs(podrace_proto::SEAT_HOLD_SECS),
        }
    }

    /// The next try after a failed one: 2 seconds on, then 4, then every 5 while the seat is held.
    fn next(&self) -> Option<Self> {
        let attempt = self.attempt + 1;
        let wait = std::time::Duration::from_secs(match attempt {
            1 => 2,
            2 => 4,
            _ => 5,
        });
        let at = std::time::Instant::now() + wait;
        (at < self.until).then_some(Self {
            attempt,
            at,
            until: self.until,
        })
    }
}

struct Run {
    generation: u64,
    mode: RoomMode,
    /// None while a linked PC game is still starting off the UI thread (Wine prefix setup).
    game: Option<RunningGame>,
    swapped: bool,
    /// Spectator mode: the host plays both ports and the guest watches.
    spectate: bool,
    status: String,
    detail: String,
    /// Podrace asked the game to stop.
    stopping: bool,
    /// Pending stop reason if stop was requested before `game` finished spawning.
    stop_reason: Option<String>,
    /// Both games have exchanged inputs.
    playing: bool,
    /// The two games stopped matching during this run; play carries on in lockstep.
    desync: Option<String>,
    /// Where the two games stopped matching and Podrace repaired it ("frame 1200").
    repairs: Vec<String>,
    /// The other player's game ended first.
    peer_ended: bool,
    /// Spectator mode: the watcher stopped watching and the host plays on.
    watcher_left: bool,
    /// How the link reaches the other player ("direct host/host 23 ms").
    path: String,
    /// The replay file the run is saved in.
    replay: Option<std::path::PathBuf>,
}

impl Run {
    fn stop(&mut self, reason: &str) {
        self.stopping = true;
        self.stop_reason = Some(reason.to_string());
        if let Some(game) = &self.game {
            game.stop(reason);
        }
    }

    /// How this game ended. The PC runner says only "Game closed" when Podrace stops it.
    fn ended_detail(&self, detail: String) -> String {
        match &self.stop_reason {
            Some(why) if self.mode == RoomMode::Pc && detail == "Game closed" => why.clone(),
            _ => detail,
        }
    }

    /// Why this game hadn't linked when the other player's gave up first.
    fn never_linked(&self) -> Option<String> {
        let why = self.detail.strip_prefix(NO_LINK_YET)?;
        (self.status == "connecting" && !self.playing).then(|| format!("{NEVER_LINKED}{why}"))
    }

    /// Applies a `lk` status update to this run. Returns true the first time a run desyncs.
    fn on_status(&mut self, status: String, detail: String) -> bool {
        if status == "desync" {
            if self.status == "ended" {
                return false;
            }
            self.playing = true;
            if matches!(self.status.as_str(), "starting" | "preparing" | "linked") {
                self.status = "playing".into();
                self.detail.clear();
            }
            if self.desync.is_none() {
                self.desync = Some(detail);
                return true;
            }
            return false;
        }
        if status == "repaired" {
            self.repairs.push(detail);
            return false;
        }
        match status.as_str() {
            "playing" => self.playing = true,
            "linked" => self.path = detail.clone(),
            _ => {}
        }
        // The link reports its path whenever it changes; once both games are
        // playing, that doesn't change what the run is doing.
        if !(self.playing && status == "linked") {
            self.status = status;
            self.detail = detail;
        }
        false
    }
}

/// How the PC game's details begin while the games haven't linked, and when they never did. What
/// follows is why, from that player's side (`Launcher/pc/connect.h`).
const NO_LINK_YET: &str = "No link yet. ";
const NEVER_LINKED: &str = "couldn't connect. ";

/// What the other player hears about how this game ended. Why it couldn't connect speaks of "your
/// partner", so it stays here: their own game gives them their side of it.
fn reason_for_partner(detail: &str) -> &str {
    if detail.starts_with(NEVER_LINKED) {
        "couldn't connect"
    } else if detail.starts_with(game::MODS_FAILED) {
        // The rest is about a file on this PC.
        "the emulator couldn't start the mods"
    } else {
        detail
    }
}

/// Shown until the run ends, and written in the lobby's log after it.
fn repair_notice(repairs: &[String]) -> String {
    let times = match repairs.len() {
        1 => "once".to_string(),
        n => format!("{n} times"),
    };
    format!(
        "The games stopped matching and Podrace repaired it {times} ({}). You can play on, but \
         this isn't a clean run. Its log and replay say so. Ask a moderator before submitting it.",
        repairs.join(", ")
    )
}

/// How playing a PC replay back ended.
#[derive(Debug, PartialEq, Eq)]
enum PlaybackResult {
    /// The whole recording played exactly as recorded, and the run itself never desynced.
    Verified,
    /// It played to the end, but the file doesn't prove the run by itself.
    Unclear(String),
    /// It played differently, or the game stopped.
    Failed(String),
    /// The game was closed before the end.
    Closed,
}

fn pc_failure(code: Option<i32>, log: &std::path::Path) -> String {
    let why = match code {
        Some(pc::CRASH_CODE) => "The PC game crashed.",
        Some(pc::START_FAILED) => "The PC game couldn't start. Check the game folder and Wine installation.",
        _ => "The PC game stopped unexpectedly.",
    };
    format!("{why} Log: {}", log.display())
}

fn playback_result(playback: &PcPlayback, code: Option<i32>) -> PlaybackResult {
    use PlaybackResult::*;
    if playback.status != "ended" {
        return match (&playback.mismatch, code) {
            (Some(mismatch), _) => {
                Failed(format!("The PC replay played differently from the recording. {mismatch}."))
            }
            (None, Some(0)) => Closed,
            (None, Some(code)) => {
                Failed(format!("The PC replay ended unexpectedly (code {code})."))
            }
            (None, None) => Failed("The PC replay crashed.".into()),
        };
    }
    let (result, notes) = playback
        .detail
        .split_once("; ")
        .map_or((playback.detail.as_str(), None), |(result, notes)| (result, Some(notes)));
    if matches!(result, "closed" | "stopped") {
        return Closed;
    }
    if result == "Verified" && notes.is_none() && playback.corrections.is_empty() {
        return Verified;
    }
    let mut why = if result == "Verified" {
        "It played exactly as recorded".to_string()
    } else {
        result.to_string()
    };
    if !playback.corrections.is_empty() {
        const SHOWN: usize = 6;
        let mut places: Vec<String> = playback
            .corrections
            .iter()
            .take(SHOWN)
            .map(|place| correction_time(place))
            .collect();
        if playback.corrections.len() > SHOWN {
            places.push(format!("{} more", playback.corrections.len() - SHOWN));
        }
        why.push_str(&format!(", at {}", places.join(", ")));
    }
    why.push('.');
    if result.starts_with("Played with") {
        why.push_str(" The game was put back to the recording there, so this isn't verified.");
    }
    if let Some(notes) = notes {
        why.push_str(&format!(" Also: {notes}."));
    }
    if result == "Verified" || result.starts_with("Played") {
        Unclear(why)
    } else if !playback.states {
        // An older recording, or one a guest made in a run that was repaired, can need its states.
        Failed(format!(
            "The PC replay didn't play as recorded. {why} Podrace has no record of making this file on \
             this PC, so it didn't load the game states saved in it. If you trust who made it, choose \
             Watch with corrections."
        ))
    } else {
        Failed(format!("The PC replay didn't play as recorded. {why}"))
    }
}

/// "Put right at frame 2822" as the time in the replay it names.
fn correction_time(place: &str) -> String {
    place
        .rsplit(' ')
        .next()
        .and_then(|frame| frame.parse().ok())
        .map_or_else(|| place.to_string(), replays::duration)
}

fn desync_notice(detail: &str) -> String {
    let detail = detail.trim().trim_end_matches('.');
    if detail.is_empty() {
        "The games no longer match. Press Ctrl+Shift+R to restart together.".to_string()
    } else {
        format!("The games no longer match ({detail}). Press Ctrl+Shift+R to restart together.")
    }
}

/// A solo run: the game for one player, with no room or link.
struct Solo {
    game: Game,
    status: String,
    detail: String,
    /// Podrace closed the game (the Stop button).
    stopping: bool,
    /// The replay file this run is recorded in.
    replay: Option<std::path::PathBuf>,
}

/// A replay playing in the emulator.
struct Playback {
    game: Game,
    plan: game::ReplayPlan,
    stopping: bool,
    /// What's playing ("Negotiations, 5 Dec 2026").
    title: String,
    status: String,
    detail: String,
}

/// A saved PC replay playing in the PC game.
struct PcPlayback {
    /// None while Wine prefix setup and process launch finish off the UI thread.
    game: Option<pc::ReplayGame>,
    path: std::path::PathBuf,
    title: String,
    total_frames: u32,
    stopping: bool,
    status: String,
    detail: String,
    /// Where the game first ran differently from the recording and couldn't be put right.
    mismatch: Option<String>,
    /// The places where playback put the game back to the recording.
    corrections: Vec<String>,
    /// The game may load the states saved in the file.
    states: bool,
}

#[derive(Clone, Copy, PartialEq, Eq)]
enum Page {
    Play,
    Mods,
    Replays,
    Settings,
    Controls,
}

struct StartFrom {
    path: std::path::PathBuf,
    markers: Vec<replays::Marker>,
    rooms: Vec<replays::RoomSplit>,
    time_text: String,
}

struct CombinePicker {
    platform: combined_runs::Platform,
    selected: Vec<std::path::PathBuf>,
    title: String,
    preview: Option<Result<combined_runs::Manifest, String>>,
}

struct CombinedPlayback {
    run_path: std::path::PathBuf,
    title: String,
    platform: combined_runs::Platform,
    _temp: tempfile::TempDir,
    segment_paths: Vec<std::path::PathBuf>,
    current: usize,
    single_segment: bool,
    all_verified: bool,
    continuity_mismatch: bool,
    trusted: bool,
}

/// The mods for one version of the game, and what the player is doing with them on the Mods page.
#[derive(Default)]
struct ModList {
    /// Those in this Podrace and those the player added. None until something needs them (`load_mods`).
    found: Option<Result<Vec<mods::Mod>, String>>,
    /// Files among them that can't be used.
    broken: Vec<mod_files::Broken>,
    /// A mod's file that the player picked, until they say whether to add it.
    adding: Option<mod_files::Package>,
    /// The added mod whose Remove button was clicked, until they say whether to.
    removing: Option<std::path::PathBuf>,
}

struct App {
    dirs: Dirs,
    settings: Settings,
    /// The settings as last saved, to save again when they change.
    saved: Settings,
    codes: Codes,
    page: Page,
    gc_mods: ModList,
    pc_mods: ModList,
    /// The code open in the editor.
    code_open: Option<usize>,
    /// Codes being pasted in, while that box is open.
    paste: Option<String>,
    events_tx: Sender<Event>,
    events_rx: Receiver<Event>,
    wake: Arc<dyn Fn() + Send + Sync>,
    disc_id: Option<DiscId>,
    join_code: String,
    host_here: bool,
    hosted: Option<tokio::runtime::Runtime>,
    lobby: Option<Lobby>,
    room_generation: u64,
    run_generation: u64,
    run: Option<Run>,
    pending_signals: Vec<serde_json::Value>,
    log: Vec<String>,
    error: Option<String>,
    notice: Option<String>,
    /// Podrace Dolphin, while its window is open.
    dolphin: Option<std::process::Child>,
    /// The saved replays, newest first, once the Replays page has read them.
    replays: Option<Vec<replays::Replay>>,
    gc_combined: Vec<combined_runs::CombinedRun>,
    gc_suggestions: Vec<combined_runs::SuggestedChain>,
    replays_loading: bool,
    replays_generation: u64,
    playback: Option<Playback>,
    /// Saved PC replays, newest first, once the PC Replays tab has read them.
    pc_replays: Option<Vec<pc_replays::PcReplay>>,
    pc_combined: Vec<combined_runs::CombinedRun>,
    pc_suggestions: Vec<combined_runs::SuggestedChain>,
    pc_replays_loading: bool,
    pc_replays_generation: u64,
    pc_playback: Option<PcPlayback>,
    /// Active multi-segment `.podrace-run` playback sequence.
    combined_playback: Option<CombinedPlayback>,
    /// Auto-detected save-and-reset chains dismissed by the player this session.
    dismissed_suggestions: std::collections::HashSet<Vec<String>>,
    /// Inline combiner panel for manually assembling a `.podrace-run`.
    combine_picker: Option<CombinePicker>,
    /// Combined run whose unified Rooms list is expanded.
    open_combined_rooms: Option<std::path::PathBuf>,
    solo: Option<Solo>,
    /// Skip disc timing for solo runs (off by default, not saved).
    solo_fast_loads: bool,
    /// The replay path waiting on a second click of Delete.
    confirm_delete: Option<std::path::PathBuf>,
    /// The PC replay whose own game states the player is asked to trust.
    confirm_states: Option<std::path::PathBuf>,
    /// The replay whose "Start from…" level/time picker is open.
    start_from: Option<StartFrom>,
    /// Folded runs of resets the player opened, by their newest replay's path.
    open_resets: std::collections::HashSet<std::path::PathBuf>,
    /// How this copy was installed, so how it updates.
    install: update::Install,
    /// This program, as it was started (an update moves the running file aside).
    exe: Option<std::path::PathBuf>,
    /// A newer release: downloading, ready, or to download by hand.
    update: Option<update::Status>,
    /// The GameCube adapter, as last read (the Controls page reads it every few seconds).
    adapter: Option<adapter::Status>,
    adapter_read_at: Option<std::time::Instant>,
    adapter_reading: bool,
    /// A rate change is waiting on Windows.
    adapter_applying: bool,
    /// The rate picked on the Controls page, until it's applied.
    adapter_choice: Option<u32>,
    /// Ask whether to share shaders: set after a run while the setting has never been chosen.
    ask_share_shaders: bool,
    /// The GameCube input waiting for a key press on the Controls page (its GCPadNew.ini key).
    binding: Option<&'static str>,
    /// The port the Controls page shows.
    controls_port: u8,
    /// The PC install as last checked, and the path it was checked at.
    pc_check: Option<(std::path::PathBuf, Result<pc::Install, pc::InstallError>)>,
    /// Setting up Wine and starting the PC game.
    pc_starting: bool,
    /// The PC game, while it runs.
    pc_game: Option<pc::SoloGame>,
    /// Reads the controllers while the PC page shows its controls.
    pc_pads: Option<pc_pads::Watcher>,
    /// The PC action waiting for a key or button.
    pc_binding: Option<ui::PcBinding>,
    /// The PC controls were drawn this frame.
    pc_controls_shown: bool,
    /// Linux setup checks and common-prefix game folder discovery for the PC tab.
    pc_linux: Option<pc_linux::Monitor>,
}

impl App {
    fn new(cc: &eframe::CreationContext<'_>) -> Self {
        ui::style(&cc.egui_ctx);
        let dirs = settings::dirs();
        let settings = Settings::load(&dirs);
        let codes = Codes::load(&dirs);
        let _ = controls::ensure_defaults(&dirs.user);
        replays::migrate(&replays::root(&dirs.data));
        let (events_tx, events_rx) = std::sync::mpsc::channel();
        let ctx = cc.egui_ctx.clone();
        let disc_id = settings.disc.as_deref().and_then(disc::read_id);
        let install = update::install();
        update::clean_up(&install, &update_downloads(&dirs));
        if settings.check_updates {
            check_for_update(
                &install,
                &dirs,
                settings.beta_updates,
                events_tx.clone(),
                cc.egui_ctx.clone(),
            );
        }
        let data = dirs.data.clone();
        std::thread::spawn(move || shaders::fetch(&data));
        Self::assemble(dirs, settings, codes, disc_id, install, (events_tx, events_rx), ctx)
    }

    /// The app at rest on the Play page, with nothing started: `new` and the page previews.
    fn assemble(
        dirs: Dirs,
        settings: Settings,
        codes: Codes,
        disc_id: Option<DiscId>,
        install: update::Install,
        (events_tx, events_rx): (Sender<Event>, Receiver<Event>),
        ctx: egui::Context,
    ) -> Self {
        Self {
            dirs,
            saved: settings.clone(),
            settings,
            codes,
            page: Page::Play,
            gc_mods: ModList::default(),
            pc_mods: ModList::default(),
            code_open: None,
            paste: None,
            events_tx,
            events_rx,
            wake: Arc::new(move || ctx.request_repaint()),
            disc_id,
            join_code: String::new(),
            host_here: false,
            hosted: None,
            lobby: None,
            room_generation: 0,
            run_generation: 0,
            run: None,
            pending_signals: Vec::new(),
            log: Vec::new(),
            error: None,
            notice: None,
            dolphin: None,
            replays: None,
            gc_combined: Vec::new(),
            gc_suggestions: Vec::new(),
            replays_loading: false,
            replays_generation: 0,
            playback: None,
            pc_replays: None,
            pc_combined: Vec::new(),
            pc_suggestions: Vec::new(),
            pc_replays_loading: false,
            pc_replays_generation: 0,
            pc_playback: None,
            combined_playback: None,
            dismissed_suggestions: Default::default(),
            combine_picker: None,
            open_combined_rooms: None,
            solo: None,
            solo_fast_loads: false,
            confirm_delete: None,
            confirm_states: None,
            start_from: None,
            open_resets: Default::default(),
            install,
            exe: std::env::current_exe().ok(),
            update: None,
            adapter: None,
            adapter_read_at: None,
            adapter_reading: false,
            adapter_applying: false,
            adapter_choice: None,
            ask_share_shaders: false,
            binding: None,
            controls_port: 1,
            pc_check: None,
            pc_starting: false,
            pc_game: None,
            pc_pads: None,
            pc_binding: None,
            pc_controls_shown: false,
            pc_linux: None,
        }
    }

    /// Something that an update's restart would end.
    pub fn busy_for_update(&self) -> bool {
        self.run.is_some()
            || self.solo.is_some()
            || self.playback.is_some()
            || self.pc_playback.is_some()
            || self.dolphin.is_some()
            || self.pc_starting
            || self.pc_game.is_some()
    }

    /// Installs the downloaded update and starts the new version. The window closes after.
    fn restart_to_update(&mut self, ctx: &egui::Context) {
        let Some(update::Status::Ready(ready)) = self.update.clone() else {
            return;
        };
        if self.busy_for_update() {
            self.error = Some("Close the game first, then restart to update.".into());
            return;
        }
        let Some(exe) = self.exe.clone() else {
            return;
        };
        // It runs the runner that the update replaces.
        self.pc_pads = None;
        match update::apply(&self.install, &ready, &exe, true) {
            Ok(()) => {
                self.update = None;
                ctx.send_viewport_cmd(egui::ViewportCommand::Close);
            }
            Err(e) => self.update = Some(update::Status::Failed(e)),
        }
    }

    /// On closing: installs an update that's ready, for the next start.
    fn update_on_exit(&mut self) {
        self.pc_pads = None;
        if pc::WINE {
            self.finish_wine_games();
        }
        self.leave_on_exit();
        let (Some(update::Status::Ready(ready)), Some(exe)) = (self.update.take(), &self.exe)
        else {
            return;
        };
        let _ = update::apply(&self.install, &ready, exe, false);
    }

    /// Tells the room server that the run is over, or it holds our seat for a while and the room is
    /// full if we come back.
    fn leave_on_exit(&mut self) {
        let in_run = self.run.as_ref().is_some_and(|run| !run.peer_ended);
        let Some(lobby) = self.lobby.take().filter(|l| in_run && !l.offline) else {
            return;
        };
        lobby.room.send(ClientMsg::Ended {
            reason: "closed Podrace".into(),
        });
        // The connection sends what's queued, then closes.
        drop(lobby);
        let until = std::time::Instant::now() + std::time::Duration::from_millis(500);
        while let Ok(event) = self
            .events_rx
            .recv_timeout(until.saturating_duration_since(std::time::Instant::now()))
        {
            if matches!(event, Event::Disconnected(g, _) if g == self.room_generation) {
                break;
            }
        }
    }

    // on_exit already requested Stop for linked games and replays. Keep
    // their pipes and the host's room lock alive until the game is done.
    // A solo game plays on without Podrace, as on Windows.
    fn finish_wine_games(&mut self) {
        if let Some(RunningGame::Pc(game)) = self.run.as_ref().and_then(|r| r.game.as_ref()) {
            if !game.wait_for_exit() {
                return; // Leave the host recovery marker for the next room.
            }
            if self.lobby.as_ref().is_some_and(|l| l.seat == 0) {
                self.keep_host_saves();
            }
            if let Some(path) = self.run.as_mut().and_then(|r| r.replay.take()) {
                self.finish_pc_replay(path, false);
            }
        }
        if let Some(game) = self.pc_playback.as_ref().and_then(|p| p.game.as_ref()) {
            if game.wait_for_exit() {
                pc_saves::cleanup(&pc_saves::playback_dir(&self.dirs.data));
            }
        }
    }

    /// Whether Podrace Dolphin's window is still open. It shares the runs' emulator data, so the
    /// lobby holds back I'm ready until it closes.
    fn dolphin_open(&mut self, ctx: &egui::Context) -> bool {
        let open = self
            .dolphin
            .as_mut()
            .is_some_and(|child| matches!(child.try_wait(), Ok(None)));
        if open {
            // Notice it closing without waiting for input.
            ctx.request_repaint_after(std::time::Duration::from_secs(1));
        } else {
            self.dolphin = None;
        }
        open
    }

    /// The PC install as checked at the chosen path, checking it again when the path changed.
    fn pc_install(&mut self) -> Option<&Result<pc::Install, pc::InstallError>> {
        let path = self.settings.pc_game.clone()?;
        if self.pc_check.as_ref().is_none_or(|(at, _)| *at != path) {
            let checked = pc::check(&path);
            self.pc_check = Some((path, checked));
        }
        self.pc_check.as_ref().map(|(_, checked)| checked)
    }

    /// Forgets a failed check, so a folder that has been fixed or plugged back in is looked at again.
    fn recheck_pc_install(&mut self) {
        if matches!(self.pc_check, Some((_, Err(_)))) {
            self.pc_check = None;
        }
    }

    /// Whether the PC game is still running.
    fn pc_running(&mut self, ctx: &egui::Context) -> bool {
        if pc::WINE || self.pc_game.is_none() {
            return self.pc_game.is_some();
        }
        let running = self.poll_pc_game();
        if running {
            ctx.request_repaint_after(std::time::Duration::from_secs(1));
        } else if self.pc_starting || self.error.is_some() {
            ctx.request_repaint();
        }
        running
    }

    fn poll_pc_game(&mut self) -> bool {
        let Some(game) = self.pc_game.as_mut() else {
            return false;
        };
        match game.try_wait() {
            Ok(None) => return true,
            Ok(Some(status)) => {
                let log = game.log.clone();
                let code = status.code();
                let replay = game.replay.take();
                let ended = game.ended().filter(|_| code != Some(pc::CRASH_CODE));
                self.pc_game = None;
                if let Some(path) = replay {
                    self.finish_pc_replay(path, matches!(code, Some(0 | pc::RESET_CODE)));
                }
                // The game's fast reset (Ctrl+Shift+R) closes it with code 4: start it again.
                if code == Some(pc::RESET_CODE) {
                    self.start_pc();
                } else if let (Some(why), false) = (ended, status.success()) {
                    self.error = Some(format!("{why}. Log: {}", log.display()));
                } else if pc::WINE && !status.success() {
                    self.error = Some(pc_failure(code, &log));
                } else if !status.success() {
                    let why = match code {
                        Some(code) => format!("ended unexpectedly (code {code})"),
                        None => "crashed".to_string(),
                    };
                    self.error = Some(format!(
                        "The PC game {why}. Log: {}",
                        log.display()
                    ));
                }
            }
            Err(_) => {
                if pc::WINE {
                    self.error = Some(pc_failure(None, &game.log));
                }
                let replay = game.replay.take();
                self.pc_game = None;
                if let Some(path) = replay {
                    self.finish_pc_replay(path, false);
                }
            }
        }
        false
    }

    /// Starts the PC game solo, off the UI thread: Wine's first run sets up its prefix.
    fn start_pc(&mut self) {
        self.error = None;
        if self.lobby.is_some() || self.run.is_some() {
            self.error = Some("Leave the room first.".into());
            return;
        }
        if self.solo.is_some() {
            self.error = Some("Close your solo run first.".into());
            return;
        }
        if self.playback.is_some() || self.pc_playback.is_some() {
            self.error = Some("Close the replay first.".into());
            return;
        }
        let Some(Ok(install)) = self.pc_install().cloned() else {
            return;
        };
        let prefix = pc::prefix(&self.dirs.data);
        if let Some(why) = pc::launch_blocker(&prefix, &install, &self.dirs.data.join("pc-game.log")) {
            self.error = Some(why);
            return;
        }
        self.load_mods(RoomMode::Pc);
        let mods = match self.picked_mods(RoomMode::Pc) {
            Ok(mods) => mods,
            Err(why) => {
                self.error = Some(why);
                return;
            }
        };
        let used: Vec<_> = mods.iter().map(|m| mods::Used::new(m, &[0])).collect();
        self.pc_starting = true;
        self.settings.save(&self.dirs);
        let display = self.settings.pc_display();
        let players = self.settings.pc_players;
        let record = self.settings.pc_record_solo.then(|| {
            let meta = pc_replays::PcMeta {
                game: podrace_proto::PC_JP_1_0.to_string(),
                version: VERSION.to_string(),
                link_compat: Some(podrace_proto::LINK_COMPAT),
                started: replays::now(),
                room: String::new(),
                seat: 0,
                me: self.settings.name.trim().to_string(),
                partner: String::new(),
                solo: true,
                baby_menu: false,
                all_effects: true,
                delay: 0,
                exe_sha256: pc::JP_SHA256.to_string(),
                commit: pc_replays::commit(),
            };
            (pc_replays::root(&self.dirs.data), meta)
        });
        let log = self.dirs.data.join("pc-game.log");
        let tx = self.events_tx.clone();
        let wake = self.wake.clone();
        std::thread::spawn(move || {
            let _ = std::fs::create_dir_all(log.parent().unwrap_or(&log));
            let start = || {
                // Asked to record, so it doesn't start a run that wouldn't be.
                let replay = match record {
                    Some((root, meta)) => Some(
                        pc_saves::solo(&install.root)
                            .and_then(|saves| pc_replays::create(&root, &meta, &used, &saves))
                            .map_err(|e| format!("Couldn't start recording: {e}"))?,
                    ),
                    None => None,
                };
                pc::launch(
                    &install, &prefix, &log, display, players, &mods, replay.clone(),
                )
                .inspect_err(|_| {
                    if let Some(path) = &replay {
                        let _ = pc_replays::delete(path);
                    }
                })
            };
            let _ = tx.send(Event::PcStarted(start()));
            wake();
        });
    }

    fn open_dolphin(&mut self) {
        let Some(emulator) = game::find_emulator(&self.settings) else {
            self.error = Some("The emulator isn't beside Podrace.".into());
            return;
        };
        let Some(dolphin) = game::find_dolphin(&emulator) else {
            self.error = Some("Podrace Dolphin isn't beside the emulator.".into());
            return;
        };
        let room = self.lobby.as_ref().filter(|_| self.uses_synced_room_settings());
        let dual_core = room.map_or(self.settings.dual_core, |lobby| lobby.room_settings.dual_core);
        let fast_loads = room.map_or(self.solo_fast_loads, |lobby| lobby.room_settings.fast_loads);
        match game::open_dolphin(&dolphin, &self.settings, &self.dirs.user, dual_core, fast_loads) {
            Ok(child) => self.dolphin = Some(child),
            Err(e) => self.error = Some(format!("Couldn't open Podrace Dolphin: {e}")),
        }
    }

    fn player_for(&self, mode: RoomMode) -> PlayerInfo {
        match mode {
            RoomMode::GameCube => PlayerInfo {
                name: self.settings.name.trim().to_string(),
                version: VERSION.to_string(),
                game: self.disc_id.as_ref().map(|d| d.game.clone()),
                revision: self.disc_id.as_ref().map(|d| d.revision),
                codes: self.codes.hash(),
                link: Some(podrace_proto::LINK_COMPAT),
                player_ports: true,
                room_settings: true,
                mods: Some(mods::game_keys(mode, self.mod_list(mode))),
            },
            RoomMode::Pc => PlayerInfo {
                name: self.settings.name.trim().to_string(),
                version: VERSION.to_string(),
                game: Some(podrace_proto::PC_JP_1_0.to_string()),
                revision: None,
                codes: None,
                link: Some(podrace_proto::LINK_COMPAT),
                player_ports: false,
                room_settings: true,
                mods: Some(mods::game_keys(mode, self.mod_list(mode))),
            },
        }
    }

    fn mods(&self, game: RoomMode) -> &ModList {
        match game {
            RoomMode::GameCube => &self.gc_mods,
            RoomMode::Pc => &self.pc_mods,
        }
    }

    fn mods_mut(&mut self, game: RoomMode) -> &mut ModList {
        match game {
            RoomMode::GameCube => &mut self.gc_mods,
            RoomMode::Pc => &mut self.pc_mods,
        }
    }

    /// Reads this game's mods again: someone writing one rebuilds them while Podrace is open.
    fn load_mods(&mut self, game: RoomMode) {
        let (found, broken) = match game {
            RoomMode::GameCube => {
                let (all, broken) = gc_mods::list(&self.settings, &self.dirs.data);
                (Ok(all), broken)
            }
            RoomMode::Pc => {
                let (added, broken) = mod_files::list(game, &self.dirs.data);
                (mods::all(added), broken)
            }
        };
        let list = self.mods_mut(game);
        (list.found, list.broken) = (Some(found), broken);
    }

    fn mod_list(&self, game: RoomMode) -> &[mods::Mod] {
        match &self.mods(game).found {
            Some(Ok(mods)) => mods,
            _ => &[],
        }
    }

    /// The mods this player turned on. With none on, it doesn't matter whether the list can be read.
    fn picked_mods(&self, game: RoomMode) -> Result<Vec<mods::Mod>, String> {
        let on = self.settings.mods(game);
        match &self.mods(game).found {
            Some(Err(why)) if !on.is_empty() => Err(why.clone()),
            _ => mods::pick(self.mod_list(game), on),
        }
    }

    /// The mods a room runs in both games and those only this player sees, or why it can't start.
    fn room_mods(
        &self,
        peer: &PlayerInfo,
    ) -> Result<(Vec<mods::Mod>, Vec<mods::Mod>), String> {
        let Some(lobby) = &self.lobby else { return Ok(Default::default()) };
        let game = lobby.mode;
        // None of what a GameCube guest has on runs here, so it doesn't matter if they have it.
        let picked = match game {
            RoomMode::GameCube if lobby.seat != 0 => Vec::new(),
            _ => self.picked_mods(game)?,
        };
        let (mine, looks): (Vec<_>, Vec<_>) = picked.into_iter().partition(|m| m.shared(game));
        if !lobby.room_settings_sync {
            return match mine.first().filter(|_| lobby.seat == 0) {
                Some(m) => Err(format!(
                    "This room server is too old for mods. Turn off {} to play here.",
                    m.name
                )),
                None => Ok((Vec::new(), looks)),
            };
        }
        let shared = mods::for_room(game, self.mod_list(game), &lobby.room_settings, peer)?;
        Ok((shared, looks))
    }

    /// Tells the partner which mods change only what we see and which others we have, once they are
    /// here and whenever it changes. Both ready up after that, so both replays have the same list.
    fn tell_mods(&mut self) {
        let Some(game) = self.lobby.as_ref().map(|l| l.mode) else { return };
        let looks: Vec<_> = self
            .picked_mods(game)
            .unwrap_or_default()
            .into_iter()
            .filter(|m| !m.shared(game))
            .collect();
        let message = mods::to_message(game, &looks, self.mod_list(game));
        let Some(lobby) = &mut self.lobby else { return };
        // An older Podrace would hand the message to its game.
        let knows = lobby.peer.as_ref().is_some_and(|p| p.player.mods.is_some());
        let told = lobby.told_mods.as_ref() == Some(&message);
        if self.run.is_some() || !knows || told {
            return;
        }
        if lobby.ready {
            lobby.ready = false;
            lobby.room.send(ClientMsg::Ready { ready: false, swapped: lobby.swapped });
        }
        lobby.room.send(ClientMsg::Signal { data: message.clone() });
        lobby.told_mods = Some(message);
    }

    fn local_room_settings(&self, game: RoomMode) -> RoomSettings {
        // A mod this Podrace doesn't have stops the run before it starts (room_mods).
        let mods: Vec<_> = self
            .mod_list(game)
            .iter()
            .filter(|m| m.shared(game) && self.settings.mods(game).contains(&m.id))
            .map(mods::Mod::room_mod)
            .collect();
        if game == RoomMode::Pc {
            // A PC room only carries the PC game's own options.
            return RoomSettings {
                baby_menu: mods.iter().any(|m| m.id == mods::BABY_MENU),
                mods,
                ..RoomSettings::default()
            };
        }
        RoomSettings {
            pause_rollback_on_dropout: self.settings.pause_rollback_on_dropout,
            dual_core: self.settings.dual_core,
            fast_loads: self.lobby.as_ref().is_some_and(|lobby| {
                lobby.seat == 0 && lobby.fast_loads_supported && lobby.fast_loads
            }),
            nametags: self.settings.nametags,
            codes_ini: self.codes.active_ini(),
            code_names: self.codes.active_names(),
            spectator: self
                .lobby
                .as_ref()
                .is_some_and(|lobby| lobby.seat == 0 && lobby.spectator),
            baby_menu: false,
            mods,
        }
    }

    fn sync_host_room_settings(&mut self) {
        let Some(game) = self.lobby.as_ref().map(|l| l.mode) else { return };
        if self.run.is_some() {
            return;
        }
        let next = self.local_room_settings(game);
        if let Some(lobby) = &mut self.lobby {
            if lobby.seat == 0 && lobby.room_settings_sync && lobby.room_settings != next {
                lobby.ready = false;
                if let Some(peer) = &mut lobby.peer {
                    peer.ready = false;
                }
                lobby.room_settings = next.clone();
                lobby.room.send(ClientMsg::SetRoomSettings { settings: next });
            }
        }
    }

    fn uses_synced_room_settings(&self) -> bool {
        self.lobby.as_ref().is_some_and(|lobby| {
            lobby.mode == RoomMode::GameCube
                && lobby.room_settings_sync
                && lobby
                    .peer
                    .as_ref()
                    .map_or(true, |peer| peer.player.room_settings)
        })
    }

    fn ready_to_connect(&mut self, mode: RoomMode) -> Result<(), String> {
        if self.settings.name.trim().is_empty() {
            return Err("Enter your name.".into());
        }
        match mode {
            RoomMode::GameCube => self.ready_to_play(),
            RoomMode::Pc => {
                let install = match self.pc_install().cloned() {
                    Some(Ok(install)) => install,
                    Some(Err(why)) => return Err(why.to_string()),
                    None => return Err("Choose your PC game folder first.".into()),
                };
                if !pc::WINE {
                    pc::find_runner()?;
                }
                let prefix = pc::prefix(&self.dirs.data);
                if let Some(why) = pc::launch_blocker(&prefix, &install, &self.dirs.data.join("pc-run.log")) {
                    return Err(why);
                }
                Ok(())
            }
        }
    }

    /// The disc and the emulator are there to start the game.
    fn ready_to_play(&self) -> Result<(), String> {
        match &self.disc_id {
            None => return Err("Choose your LEGO Star Wars disc image.".into()),
            Some(id) if id.game != disc::LSW1 => {
                return Err(format!(
                    "That disc is {}, not LEGO Star Wars: The Video Game (USA, {}).",
                    id.game,
                    disc::LSW1
                ))
            }
            _ => {}
        }
        if game::find_emulator(&self.settings).is_none() {
            return Err(
                "The emulator (podrace-emu) isn't beside Podrace. Set it in Settings.".into(),
            );
        }
        Ok(())
    }

    fn connect(&mut self, mode: RoomMode, room: Option<String>) {
        self.error = None;
        if self.lobby.is_some() {
            self.error = Some("Leave your current room first.".into());
            return;
        }
        if self.playback.is_some() || self.pc_playback.is_some() {
            self.error = Some("Close the replay first.".into());
            return;
        }
        if self.solo.is_some() {
            self.error = Some("Close your solo run first.".into());
            return;
        }
        if self.pc_starting || self.pc_game.is_some() {
            self.error = Some("Close the PC game first.".into());
            return;
        }
        if let Err(e) = self.ready_to_connect(mode) {
            self.error = Some(e);
            return;
        }
        let pc_lock = if mode == RoomMode::Pc {
            match pc_saves::open_room(&self.dirs.data) {
                Ok(lock) => Some(lock),
                Err(e) => {
                    self.error = Some(format!("Couldn't open the PC co-op folder: {e}"));
                    return;
                }
            }
        } else {
            None
        };
        self.load_mods(mode);
        self.settings.save(&self.dirs);
        let url = if self.host_here && room.is_none() {
            if let Err(e) = self.start_hosting() {
                self.error = Some(e);
                return;
            }
            vec![format!("ws://127.0.0.1:{}", self.settings.host_port)]
        } else {
            net::server_urls(self.settings.server())
        };
        let wake = self.wake.clone();
        self.room_generation += 1;
        let room_conn = net::connect(
            url.clone(),
            room,
            self.player_for(mode),
            None,
            self.room_generation,
            self.events_tx.clone(),
            move || wake(),
        );
        self.log.clear();
        let initial_settings = self.local_room_settings(mode);
        self.lobby = Some(Lobby {
            mode,
            room: room_conn,
            code: None,
            seat: 0,
            id: String::new(),
            peer: None,
            ready: false,
            player_ports: false,
            swapped: false,
            room_settings_sync: false,
            fast_loads_supported: false,
            room_settings: initial_settings,
            spectator: false,
            fast_loads: false,
            chat: String::new(),
            offline: false,
            urls: url,
            resume: None,
            reconnect: None,
            held_signals: Vec::new(),
            host_gone: false,
            host_saves: None,
            _pc_lock: pc_lock,
            restart: false,
            starting: false,
            told_mods: None,
        });
    }

    /// Offline mid-run with a seat the server holds: try to take it back when it's time.
    fn reconnect_room(&mut self, ctx: &egui::Context) {
        let mode = self.lobby.as_ref().map_or(RoomMode::GameCube, |l| l.mode);
        let player = self.player_for(mode);
        let Some(lobby) = &mut self.lobby else { return };
        let Some(reconnect) = &lobby.reconnect else {
            return;
        };
        let now = std::time::Instant::now();
        if now < reconnect.at {
            ctx.request_repaint_after(reconnect.at - now);
            return;
        }
        let (Some(code), Some(token)) = (lobby.code.clone(), lobby.resume.clone()) else {
            lobby.reconnect = None;
            return;
        };
        // Due again only once this attempt fails (Event::Disconnected).
        lobby.reconnect.as_mut().unwrap().at = reconnect.until;
        let wake = self.wake.clone();
        self.room_generation += 1;
        lobby.room = net::connect(
            lobby.urls.clone(),
            Some(code),
            player,
            Some(token),
            self.room_generation,
            self.events_tx.clone(),
            move || wake(),
        );
    }

    fn start_hosting(&mut self) -> Result<(), String> {
        if self.hosted.is_some() {
            return Ok(());
        }
        let addr = SocketAddr::from(([0, 0, 0, 0], self.settings.host_port));
        let runtime = tokio::runtime::Builder::new_multi_thread()
            .worker_threads(1)
            .enable_all()
            .build()
            .map_err(|e| e.to_string())?;
        let listener = runtime
            .block_on(tokio::net::TcpListener::bind(addr))
            .map_err(|e| format!("Couldn't open port {}: {e}", self.settings.host_port))?;
        runtime.spawn(podrace_server::serve(listener));
        self.hosted = Some(runtime);
        Ok(())
    }

    fn leave(&mut self) {
        if let Some(run) = &mut self.run {
            run.stop("the other player left the room");
        }
        self.lobby = None;
        self.pending_signals.clear();
        if let Some(runtime) = self.hosted.take() {
            runtime.shutdown_background();
        }
    }

    /// Leaves a room that went away during the run. True if it had.
    fn leave_gone_room(&mut self) -> bool {
        let Some(lobby) = &self.lobby else { return false };
        if lobby.offline {
            self.leave();
            self.error = Some("Lost the room server.".into());
        } else if lobby.host_gone {
            self.leave();
            self.notice = Some("The host closed the room.".into());
        } else {
            return false;
        }
        true
    }

    fn compatible(&self, peer: &PlayerInfo) -> Result<(), String> {
        let mode = self.lobby.as_ref().map_or(RoomMode::GameCube, |l| l.mode);
        let mine = self.player_for(mode);
        let sync = self.lobby.as_ref().is_some_and(|l| l.room_settings_sync);
        compatible_players(&mine, peer, sync)?;
        self.room_mods(peer).map(|_| ())
    }

    fn load_pc_replays(&mut self) {
        if self.pc_replays.is_some() || self.pc_replays_loading {
            return;
        }
        self.pc_replays_loading = true;
        let generation = self.pc_replays_generation;
        let data = self.dirs.data.clone();
        let events = self.events_tx.clone();
        let wake = self.wake.clone();
        std::thread::spawn(move || {
            let list = pc_replays::list_all(&data);
            let combined = combined_runs::list(&pc_replays::root(&data), combined_runs::Platform::Pc);
            let paths: Vec<_> = list.iter().map(|r| r.path.clone()).collect();
            let suggestions =
                combined_runs::detect_chains(combined_runs::Platform::Pc, &paths, &combined);
            if events
                .send(Event::PcReplaysListed(generation, list, combined, suggestions))
                .is_ok()
            {
                wake();
            }
        });
    }

    fn invalidate_pc_replays(&mut self) {
        self.pc_replays = None;
        self.pc_replays_generation += 1;
    }

    /// `closed`: the game ended by itself, so its replay should be whole.
    fn finish_pc_replay(&mut self, path: std::path::PathBuf, closed: bool) {
        let finished = pc_replays::finish(&path).and_then(|replay| {
            if replay.is_some() {
                pc_replays::remember(&self.dirs.data, &path)?;
            }
            Ok(replay)
        });
        match finished {
            Ok(Some(replay)) if closed && replay.truncated => {
                self.notice = Some(format!(
                    "The replay of that run stops at {}, as Podrace couldn't write the rest. Check \
                     that the disk isn't full.",
                    replays::duration(replay.frames)
                ));
            }
            Ok(_) => {}
            Err(error) => self.log.push(format!("Couldn't finalize the PC replay: {error}")),
        }
        self.invalidate_pc_replays();
    }

    fn load_replays(&mut self) {
        if self.replays.is_some() || self.replays_loading {
            return;
        }
        self.replays_loading = true;
        let generation = self.replays_generation;
        let root = replays::root(&self.dirs.data);
        let events = self.events_tx.clone();
        let wake = self.wake.clone();
        std::thread::spawn(move || {
            let list = replays::list(&root);
            let combined = combined_runs::list(&root, combined_runs::Platform::Gc);
            let paths: Vec<_> = list.iter().map(|r| r.path.clone()).collect();
            let suggestions =
                combined_runs::detect_chains(combined_runs::Platform::Gc, &paths, &combined);
            if events
                .send(Event::ReplaysListed(generation, list, combined, suggestions))
                .is_ok()
            {
                wake();
            }
        });
    }

    fn invalidate_replays(&mut self) {
        self.replays = None;
        self.replays_generation += 1;
    }

    fn finish_replay(&mut self, path: std::path::PathBuf) {
        if let Err(error) = replays::finish(&path) {
            self.log
                .push(format!("Couldn't finalize the replay: {error}"));
        }
        self.invalidate_replays();
    }

    /// Reads the adapter's state in the background when it's a few seconds old.
    fn read_adapter(&mut self) {
        let fresh = self
            .adapter_read_at
            .is_some_and(|at| at.elapsed() < std::time::Duration::from_secs(3));
        if self.adapter_reading || self.adapter_applying || fresh {
            return;
        }
        self.adapter_reading = true;
        let tx = self.events_tx.clone();
        let wake = self.wake.clone();
        std::thread::spawn(move || {
            if tx.send(Event::Adapter(adapter::status())).is_ok() {
                wake();
            }
        });
    }

    /// Changes the adapter's rate or hidusbf, through Windows' permission prompt.
    fn apply_adapter(&mut self, change: adapter::Change) {
        if self.adapter_applying {
            return;
        }
        self.adapter_applying = true;
        // The controllers' watcher holds the adapter open.
        self.pc_pads = None;
        self.pc_binding = None;
        let tx = self.events_tx.clone();
        let wake = self.wake.clone();
        std::thread::spawn(move || {
            let result = adapter::apply(change);
            if tx.send(Event::AdapterApplied(change, result)).is_ok() {
                wake();
            }
        });
    }

    fn handle(&mut self, event: Event) {
        // A game from an earlier run (stopped while a newer one started) can still report its
        // status or exit; that must not end or relabel the current run.
        if link_generation(&event).is_some_and(|generation| generation != self.run_generation) {
            return;
        }
        match event {
            Event::Server(generation, msg) if generation == self.room_generation => {
                self.on_server(msg);
            }
            Event::Disconnected(generation, reason)
                if generation == self.room_generation && self.lobby.is_some() =>
            {
                if let (Some(lobby), Some(_)) = (&mut self.lobby, &self.run) {
                    let first = !lobby.offline;
                    lobby.offline = true;
                    // A refusal (the seat is no longer held) ends the tries.
                    let refused = reason
                        .as_deref()
                        .is_some_and(|r| r.contains("no longer holds"));
                    lobby.reconnect = match &lobby.reconnect {
                        _ if lobby.resume.is_none() || refused => None,
                        None => Some(Reconnect::first()),
                        Some(r) => r.next(),
                    };
                    if first {
                        self.log.push(if lobby.reconnect.is_some() {
                            "Lost the room server; reconnecting. The run carries on over its own link."
                                .into()
                        } else {
                            "Lost the room server. The run carries on; you'll leave the room when it ends."
                                .into()
                        });
                    } else if lobby.reconnect.is_none() {
                        self.log.push(
                            "Couldn't get back into the room. The run carries on; you'll leave the room when it ends."
                                .into(),
                        );
                    }
                    return;
                }
                if let Some(reason) = reason {
                    self.error = Some(reason);
                }
                self.leave();
            }
            Event::Server(..) | Event::Disconnected(..) => {}
            Event::Update(status) => self.update = Some(status),
            Event::PcStarted(started) => {
                self.pc_starting = false;
                match started {
                    Ok(child) => {
                        // The page only looks while it's drawn: a minimised window isn't.
                        child.notify_on_exit(self.events_tx.clone(), self.wake.clone());
                        self.pc_game = Some(child);
                    }
                    Err(why) => self.error = Some(why),
                }
            }
            Event::PcSoloExited => {
                self.poll_pc_game();
            }
            Event::PcLinkStarted(generation, started) => match started {
                Ok(game) => match &mut self.run {
                    Some(run) if run.generation == generation => {
                        if run.stopping {
                            game.stop(run.stop_reason.as_deref().unwrap_or("stopped"));
                        } else {
                            for data in self.pending_signals.drain(..) {
                                game.signal(&data);
                            }
                        }
                        run.game = Some(RunningGame::Pc(game));
                    }
                    _ => game.stop("stopped"),
                },
                Err(why) => {
                    if self.run.as_ref().is_some_and(|r| r.generation == generation) {
                        if let Some(run) = self.run.take() {
                            if let Some(path) = run.replay {
                                let _ = pc_replays::delete(&path);
                                self.invalidate_pc_replays();
                            }
                            if !run.peer_ended {
                                if let Some(lobby) = &self.lobby {
                                    lobby.room.send(ClientMsg::Ended {
                                        reason: "couldn't start the PC game".into(),
                                    });
                                }
                            }
                        }
                        self.pending_signals.clear();
                        self.leave_gone_room();
                        self.error = Some(why);
                    }
                }
            }
            Event::PcReplayStarted(started) => match started {
                Ok(game) => {
                    if let Some(playback) = &mut self.pc_playback {
                        if playback.stopping {
                            game.stop("stopped");
                        }
                        playback.game = Some(game);
                    } else {
                        game.stop("stopped");
                    }
                }
                Err(why) => {
                    self.pc_playback = None;
                    self.error = Some(why);
                }
            }
            Event::PcReplayStatus(status, detail) => {
                if let Some(playback) = &mut self.pc_playback {
                    if status == "mismatch" {
                        if playback.mismatch.is_none() {
                            playback.mismatch = Some(detail);
                        }
                    } else if status == "corrected" {
                        playback.corrections.push(detail);
                    } else {
                        playback.status = status;
                        playback.detail = detail;
                    }
                }
            }
            Event::PcReplayExited(code) => {
                pc_saves::cleanup(&pc_saves::playback_dir(&self.dirs.data));
                if let Some(playback) = self.pc_playback.take() {
                    if playback.stopping {
                        self.combined_playback = None;
                        return;
                    }
                    if pc::WINE
                        && playback.status != "ended"
                        && code != Some(0)
                        && playback.mismatch.is_none()
                    {
                        self.combined_playback = None;
                        let log = playback.game.as_ref().map(|game| game.log.clone())
                            .unwrap_or_else(|| self.dirs.data.join("pc-replay.log"));
                        self.error = Some(pc_failure(code, &log));
                        return;
                    }
                    let log_path = playback
                        .game
                        .as_ref()
                        .map(|g| g.log.display().to_string())
                        .unwrap_or_else(|| self.dirs.data.join("pc-replay.log").display().to_string());
                    let result = playback_result(&playback, code);
                    if self.advance_combined_pc_playback(&result, &log_path) {
                        return;
                    }
                    let title = &playback.title;
                    match result {
                        PlaybackResult::Verified => {
                            self.notice = Some(format!(
                                "Verified: {title} played back exactly as it was recorded."
                            ));
                        }
                        PlaybackResult::Unclear(why) => {
                            self.error = Some(format!("Watched {title}. {why}"));
                        }
                        PlaybackResult::Failed(why) => {
                            self.error = Some(format!("{why} Log: {log_path}"));
                        }
                        PlaybackResult::Closed => {}
                    }
                }
            }
            Event::PcReplaysListed(generation, list, combined, suggestions) => {
                self.pc_replays_loading = false;
                if generation == self.pc_replays_generation {
                    self.pc_replays = Some(list);
                    self.pc_combined = combined;
                    self.pc_suggestions = suggestions;
                }
            }
            Event::Adapter(status) => {
                self.adapter_reading = false;
                self.adapter_read_at = Some(std::time::Instant::now());
                self.adapter = Some(status);
            }
            Event::AdapterApplied(change, result) => {
                self.adapter_applying = false;
                self.adapter_choice = None;
                self.adapter_read_at = None;
                match (change, result) {
                    (adapter::Change::Rate(hz), Ok(applied)) => {
                        let done = if hz == adapter::STOCK_HZ {
                            "The adapter is back to its own 125 Hz.".to_string()
                        } else {
                            format!("The adapter now polls at {hz} Hz.")
                        };
                        self.notice = Some(match applied {
                            adapter::Applied::Done => done,
                            adapter::Applied::NeedsRestart => {
                                format!("{done} Restart Windows to finish.")
                            }
                        });
                    }
                    (adapter::Change::UpdateDriver, Ok(applied)) => {
                        self.notice = Some(match applied {
                            adapter::Applied::Done => {
                                format!("hidusbf is updated to {}.", adapter::BUNDLED_VERSION)
                            }
                            adapter::Applied::NeedsRestart => format!(
                                "hidusbf {} is copied in. Restart Windows to finish.",
                                adapter::BUNDLED_VERSION
                            ),
                        });
                    }
                    (adapter::Change::InstallWinUsb, Ok(applied)) => {
                        self.notice = Some(match applied {
                            adapter::Applied::Done => "WinUSB setup finished.".into(),
                            adapter::Applied::NeedsRestart => {
                                "Restart Windows to finish installing WinUSB.".into()
                            }
                        });
                    }
                    (_, Err(e)) => self.error = Some(e),
                }
            }
            Event::ReplaysListed(generation, list, combined, suggestions) => {
                self.replays_loading = false;
                if generation == self.replays_generation {
                    self.replays = Some(list);
                    self.gc_combined = combined;
                    self.gc_suggestions = suggestions;
                }
            }
            Event::GameSignal(_, data) => {
                if let Some(lobby) = &mut self.lobby {
                    if !lobby.offline {
                        lobby.room.send(ClientMsg::Signal { data });
                    } else if lobby.held_signals.len() < MAX_HELD_SIGNALS {
                        lobby.held_signals.push(data);
                    }
                }
            }
            Event::GameReplay(kind, path) => {
                match kind {
                    game::Kind::Link(_) => {
                        if let Some(run) = &mut self.run {
                            run.replay = Some(path);
                        }
                    }
                    game::Kind::Solo => {
                        if let Some(solo) = &mut self.solo {
                            solo.replay = Some(path);
                        }
                    }
                    game::Kind::Replay => {}
                }
                self.invalidate_replays();
            }
            Event::GameStatus(game::Kind::Solo, status, detail) => {
                if let Some(solo) = &mut self.solo {
                    solo.status = status;
                    solo.detail = detail;
                }
            }
            Event::GameExited(game::Kind::Solo, code) => {
                if self.solo.is_some() {
                    self.after_run();
                }
                if let Some(solo) = self.solo.take() {
                    if let Some(path) = solo.replay {
                        self.finish_replay(path);
                    }
                    match code {
                        _ if solo.stopping => {}
                        Some(0) => {}
                        _ if solo.detail.starts_with(game::MODS_FAILED) => {
                            self.error = Some(format!(
                                "The solo run stopped: {}. Log: {}",
                                solo.detail,
                                solo.game.log.display()
                            ))
                        }
                        Some(code) => {
                            self.error = Some(format!(
                                "The solo run ended unexpectedly (code {code}). Log: {}",
                                solo.game.log.display()
                            ))
                        }
                        None => {
                            self.error = Some(format!(
                                "The solo run crashed. Log: {}",
                                solo.game.log.display()
                            ))
                        }
                    }
                }
            }
            Event::GameStatus(game::Kind::Replay, status, detail) => {
                if let Some(playback) = &mut self.playback {
                    playback.status = status;
                    playback.detail = detail;
                }
            }
            Event::GameExited(game::Kind::Replay, code) => {
                if let Some(playback) = self.playback.take() {
                    if playback.stopping {
                        self.combined_playback = None;
                        return;
                    }
                    let reason = if playback.status == "ended" {
                        playback.detail
                    } else {
                        match code {
                            Some(0) => "closed".to_string(),
                            Some(code) => format!("the emulator stopped (code {code})"),
                            None => "the emulator crashed".to_string(),
                        }
                    };
                    let damaged = !matches!(
                        reason.as_str(),
                        "closed" | "stopped" | "end of the replay" | "end of the clip"
                    );
                    if self.advance_combined_gc_playback(&reason, damaged, &playback.game.log) {
                        return;
                    }
                    if damaged {
                        self.error = Some(format!(
                            "The replay stopped: {reason}. Log: {}",
                            playback.game.log.display()
                        ));
                    }
                }
            }
            Event::GameStatus(game::Kind::Link(_), status, detail) => {
                let detail = match &self.run {
                    Some(run) if status == "ended" => run.ended_detail(detail),
                    _ => detail,
                };
                if status == "ended" {
                    let peer_ended = self.run.as_ref().is_some_and(|r| r.peer_ended);
                    if !peer_ended {
                        if let Some(lobby) = &self.lobby {
                            lobby.room.send(ClientMsg::Ended {
                                reason: reason_for_partner(&detail).to_string(),
                            });
                        }
                    }
                    let reset = detail == "reset"
                        && self.run.as_ref().is_some_and(|r| r.mode == RoomMode::Pc && !r.peer_ended);
                    if reset {
                        if let Some(lobby) = &mut self.lobby {
                            lobby.restart = true;
                        }
                    }
                    self.log.push(if reset {
                        "You reset the run.".to_string()
                    } else if detail == "stopped" {
                        "You stopped the run.".to_string()
                    } else {
                        format!("Run over: {detail}.")
                    });
                }
                if let Some(run) = &mut self.run {
                    let repairs = run.repairs.len();
                    if run.on_status(status, detail) {
                        self.log
                            .push(desync_notice(run.desync.as_deref().unwrap_or("")));
                    } else if run.repairs.len() > repairs {
                        self.log.push(repair_notice(&run.repairs));
                    }
                }
            }
            Event::GameExited(game::Kind::Link(_), code) => {
                if self
                    .run
                    .as_ref()
                    .is_some_and(|run| run.mode == RoomMode::GameCube)
                {
                    self.after_run();
                }
                let pc_run = self.run.as_ref().is_some_and(|run| run.mode == RoomMode::Pc);
                if pc_run && self.lobby.as_ref().is_some_and(|l| l.seat == 0) {
                    self.keep_host_saves();
                }
                if let Some(run) = self.run.take() {
                    if let Some(path) = run.replay {
                        match run.mode {
                            RoomMode::GameCube => self.finish_replay(path),
                            RoomMode::Pc => self.finish_pc_replay(path, code == Some(0)),
                        }
                    }
                    if run.detail.starts_with(game::MODS_FAILED) {
                        let log = run.game.as_ref().map(|game| game.log().display().to_string());
                        self.error = Some(format!(
                            "The run stopped: {}. Log: {}",
                            run.detail,
                            log.unwrap_or_default()
                        ));
                    }
                    if pc::WINE && pc_run && !run.stopping && code != Some(0) {
                        let log = run.game.as_ref().map(|game| game.log().to_path_buf())
                            .unwrap_or_else(|| self.dirs.data.join("pc-run.log"));
                        if run.status != "ended" || code == Some(pc::CRASH_CODE)
                            || run.detail.starts_with("PC game failed")
                        {
                            self.error = Some(pc_failure(code, &log));
                        } else if code == Some(pc::START_FAILED) {
                            self.error = Some(format!("{}. Log: {}", run.detail, log.display()));
                        }
                    }
                    if run.status != "ended" {
                        let what = match run.mode {
                            RoomMode::GameCube => "the emulator",
                            RoomMode::Pc => "the game",
                        };
                        let reason = match code {
                            _ if run.stopping => "stopped".to_string(),
                            Some(0) => "the game was closed".to_string(),
                            Some(code) => format!("{what} stopped (code {code})"),
                            None => format!("{what} crashed"),
                        };
                        if !run.peer_ended {
                            if let Some(lobby) = &self.lobby {
                                lobby.room.send(ClientMsg::Ended {
                                    reason: reason.clone(),
                                });
                            }
                        }
                        match run.game.as_ref() {
                            Some(game) => self.log.push(format!(
                                "Run over: {reason}. Log: {}",
                                game.log().display()
                            )),
                            None => self.log.push(format!("Run over: {reason}.")),
                        }
                    }
                }
                if !self.leave_gone_room() {
                    // Player names can change on the Settings page during a GameCube run. The server
                    // takes it only now, after Ended.
                    if !pc_run {
                        self.sync_host_room_settings();
                    }
                    // Someone who joined while the game was closing hasn't heard it.
                    self.tell_mods();
                    if pc_run && self.lobby.as_ref().is_some_and(|l| l.restart) {
                        self.ready_to_restart();
                    }
                }
            }
        }
    }

    fn on_server(&mut self, msg: ServerMsg) {
        let Some(game) = self.lobby.as_ref().map(|l| l.mode) else { return };
        let local_settings = self.local_room_settings(game);
        let Some(lobby) = &mut self.lobby else { return };
        match msg {
            ServerMsg::Joined {
                room,
                seat,
                id,
                player_ports,
                room_settings,
                fast_loads_supported,
                resume,
            } => {
                if lobby.offline && lobby.code.as_deref() == Some(room.as_str()) {
                    // Back in the room mid-run.
                    lobby.offline = false;
                    lobby.reconnect = None;
                    for data in lobby.held_signals.drain(..) {
                        lobby.room.send(ClientMsg::Signal { data });
                    }
                    self.log.push("Back in the room.".into());
                    return;
                }
                lobby.resume = resume;
                self.log.push(if seat == 0 {
                    format!("Room {room} is open. Send your partner the code.")
                } else {
                    format!("Joined room {room}.")
                });
                lobby.code = Some(room);
                lobby.seat = seat;
                lobby.id = id;
                lobby.player_ports = player_ports;
                lobby.room_settings_sync = room_settings;
                lobby.fast_loads_supported = fast_loads_supported;
                if seat == 0 && room_settings {
                    lobby.room_settings = local_settings.clone();
                    lobby.room.send(ClientMsg::SetRoomSettings {
                        settings: local_settings,
                    });
                }
            }
            ServerMsg::Peer { seat, id, player } => {
                // Coming back into the room repeats who's there.
                if lobby.peer.as_ref().is_some_and(|p| p.id == id) {
                    return;
                }
                self.log.push(format!("{} is here.", player.name));
                lobby.peer = Some(Peer {
                    seat,
                    id,
                    player,
                    ready: false,
                    looks: Vec::new(),
                });
                lobby.told_mods = None;
                if lobby.seat == 0 && lobby.room_settings_sync {
                    lobby.room_settings = local_settings.clone();
                    lobby.room.send(ClientMsg::SetRoomSettings {
                        settings: local_settings,
                    });
                }
                self.tell_mods();
            }
            ServerMsg::PeerAway => {
                if let Some(peer) = &lobby.peer {
                    self.log.push(format!(
                        "{} lost the room server; the run carries on over the link.",
                        peer.player.name
                    ));
                }
            }
            ServerMsg::PeerBack => {
                if let Some(peer) = &lobby.peer {
                    self.log
                        .push(format!("{} is back in the room.", peer.player.name));
                }
            }
            ServerMsg::PeerLeft if self.run.is_some() => {
                // Mid-run the game's own link decides: it ends the run if the other game is gone.
                let name = lobby
                    .peer
                    .as_ref()
                    .map(|p| p.player.name.clone())
                    .unwrap_or_default();
                self.log.push(format!(
                    "{name} left the room; the run carries on over the link."
                ));
                if lobby.seat != 0 {
                    lobby.host_gone = true;
                } else {
                    // The seat is free for the next to join once the run ends.
                    lobby.peer = None;
                    lobby.ready = false;
                    lobby.swapped = false;
                }
            }
            ServerMsg::PeerLeft => {
                lobby.starting = false;
                if lobby.seat != 0 {
                    self.leave();
                    self.notice = Some("The host closed the room.".into());
                    return;
                }
                if let Some(peer) = lobby.peer.take() {
                    self.log.push(format!("{} left.", peer.player.name));
                }
                lobby.ready = false;
                lobby.swapped = false;
            }
            ServerMsg::PeerReady { ready } => {
                lobby.starting = false;
                if let Some(peer) = &mut lobby.peer {
                    peer.ready = ready;
                }
                self.restart_if_ready();
            }
            ServerMsg::PlayerPorts { swapped } => {
                if lobby.mode != RoomMode::GameCube {
                    return;
                }
                lobby.swapped = swapped;
                lobby.starting = false;
                lobby.ready = false;
                if let Some(peer) = &mut lobby.peer {
                    peer.ready = false;
                }
            }
            ServerMsg::RoomSettings { mut settings } => {
                // A room server from before 0.9.0 leaves the mods out of what it sends back. Keep the
                // host's, so the room still says that it can't run them.
                if lobby.seat == 0 && settings.mods.is_empty() {
                    settings.mods = std::mem::take(&mut lobby.room_settings.mods);
                }
                lobby.room_settings = settings;
                lobby.starting = false;
                lobby.ready = false;
                if let Some(peer) = &mut lobby.peer {
                    peer.ready = false;
                }
            }
            ServerMsg::Start {
                delay,
                run,
                swapped,
                fast_loads,
            } => {
                lobby.ready = false;
                lobby.restart = false;
                lobby.starting = false;
                if let Some(peer) = &mut lobby.peer {
                    peer.ready = false;
                }
                self.start_run(delay, run, swapped, fast_loads);
            }
            ServerMsg::PeerEnded { reason } => {
                let name = lobby
                    .peer
                    .as_ref()
                    .map(|p| p.player.name.clone())
                    .unwrap_or_default();
                let reset = reason == "reset" && lobby.mode == RoomMode::Pc;
                if reset {
                    lobby.restart = true;
                }
                let why = if reset {
                    format!("{name} reset the run")
                } else if reason == "stopped" {
                    format!("{name} stopped the run")
                } else {
                    format!("{name}'s game ended: {reason}")
                };
                match &mut self.run {
                    // The host plays on when its watcher goes.
                    Some(run) if run.spectate && lobby.seat == 0 => {
                        run.watcher_left = true;
                        self.log.push(if reason == "stopped" {
                            format!("{name} stopped watching.")
                        } else {
                            format!("{name} stopped watching: {reason}.")
                        });
                    }
                    // Ours ends too, saying why: the games can't go on apart.
                    Some(run) if run.status != "ended" && !run.stopping => {
                        run.peer_ended = true;
                        let why = run.never_linked().unwrap_or(why);
                        run.stop(&why);
                    }
                    Some(_) => {}
                    None => {
                        self.log.push(format!("{why}."));
                        if reset {
                            self.ready_to_restart();
                        }
                    }
                }
            }
            ServerMsg::Signal { data } => {
                if let Some(told) = mods::from_message(&data) {
                    if let Some(peer) = &mut lobby.peer {
                        peer.looks = told.looks;
                        // They can add one while in the room.
                        peer.player.mods = told.have.or(peer.player.mods.take());
                    }
                    return;
                }
                if let Some(saves) = pc_saves::from_message(&data) {
                    if lobby.seat != 0 {
                        // Without them the games would start apart; the run refuses to start.
                        lobby.host_saves = saves.inspect_err(|why| self.log.push(why.clone())).ok();
                    }
                    return;
                }
                match self.run.as_ref().and_then(|r| r.game.as_ref()) {
                    Some(game) => game.signal(&data),
                    None => self.pending_signals.push(data),
                }
            }
            ServerMsg::Chat { text } => {
                let name = lobby
                    .peer
                    .as_ref()
                    .map(|p| p.player.name.clone())
                    .unwrap_or_default();
                self.log.push(format!("{name}: {text}"));
            }
            ServerMsg::Error { message } => {
                lobby.starting = false;
                self.error = Some(message);
            }
        }
    }

    fn start_run(&mut self, delay: u8, run: String, swapped: bool, fast_loads: bool) {
        let Some((mode, peer_player)) = self
            .lobby
            .as_ref()
            .and_then(|l| l.peer.as_ref().map(|p| (l.mode, p.player.clone())))
        else {
            return;
        };
        if self.run.is_some() {
            return;
        }
        self.load_mods(mode);
        if let Err(why) = self.compatible(&peer_player) {
            if let Some(lobby) = &self.lobby {
                lobby.room.send(ClientMsg::Ended {
                    reason: "incompatible game".into(),
                });
            }
            self.error = Some(why);
            return;
        }
        if mode == RoomMode::Pc {
            self.start_pc_run(delay, run);
            return;
        }
        let Some(lobby) = &self.lobby else { return };
        let Some(peer) = &lobby.peer else { return };
        let synced = self.uses_synced_room_settings();
        // Spectator mode keeps the host on port 1 (and 2): a swap doesn't apply.
        let spectate = synced && lobby.room_settings.spectator;
        let port = if spectate {
            lobby.seat
        } else {
            lobby.seat ^ u8::from(swapped)
        };
        let Some(emulator) = game::find_emulator(&self.settings) else {
            lobby.room.send(ClientMsg::Ended {
                reason: "couldn't find the emulator".into(),
            });
            self.error = Some("The emulator isn't beside Podrace.".into());
            return;
        };
        let staged = self.room_mods(&peer_player).and_then(|(mods, _)| {
            let used = mods::used_in_room(&mods, &[], lobby.seat, &[]);
            Ok((gc_mods::stage(&self.dirs.data, &mods)?, used))
        });
        let (mods, used_mods) = match staged {
            Ok(staged) => staged,
            Err(why) => {
                lobby.room.send(ClientMsg::Ended {
                    reason: "couldn't turn on the mods".into(),
                });
                self.error = Some(why);
                return;
            }
        };
        let pause_rollback_on_dropout = if synced {
            lobby.room_settings.pause_rollback_on_dropout
        } else {
            self.settings.pause_rollback_on_dropout
        };
        let dual_core = if synced {
            lobby.room_settings.dual_core
        } else {
            self.settings.dual_core
        };
        let nametags = if synced {
            lobby.room_settings.nametags
        } else {
            self.settings.nametags
        };
        let codes_result = if synced && lobby.seat != 0 {
            match lobby.room_settings.codes_ini.as_deref() {
                Some(ini) => Codes::write_sanitized_ini(ini, &self.dirs.user),
                None => Ok(None),
            }
        } else {
            self.codes.write_run_file(&self.dirs.user)
        };
        let codes = match codes_result {
            Ok(codes) => codes,
            Err(e) => {
                lobby.room.send(ClientMsg::Ended {
                    reason: "couldn't write the Gecko codes".into(),
                });
                self.error = Some(format!("Couldn't write the Gecko codes: {e}"));
                return;
            }
        };
        let record = if self.settings.save_replays {
            let meta = replays::Meta {
                version: VERSION.to_string(),
                link_compat: Some(podrace_proto::LINK_COMPAT),
                started: replays::now(),
                room: lobby.code.clone().unwrap_or_default(),
                seat: port,
                me: self.settings.name.trim().to_string(),
                partner: peer.player.name.clone(),
                revision: self.disc_id.as_ref().map(|d| d.revision),
                codes: codes.is_some(),
                solo: false,
                dual_core,
                fast_loads,
                spectator: spectate,
                nametags,
                mods: used_mods,
            };
            match replays::create(&replays::root(&self.dirs.data), &meta, codes.as_deref()) {
                Ok(path) => Some(path),
                Err(e) => {
                    self.log
                        .push(format!("Couldn't save a replay of this run: {e}"));
                    None
                }
            }
        } else {
            None
        };
        let plan = LinkPlan {
            // run_generation moves to this once the emulator starts.
            generation: self.run_generation + 1,
            seat: port,
            me: lobby.id.clone(),
            peer: peer.id.clone(),
            run,
            delay,
            pause_rollback_on_dropout,
            dual_core,
            fast_loads,
            nametags,
            codes,
            mods,
            record: record.clone(),
            spectate,
        };
        let names = if spectate {
            let host = if port == 0 { &self.settings.name } else { &peer.player.name };
            game::spectate_names(host)
        } else {
            game::seat_names(port, &self.settings.name, &peer.player.name)
        };
        let _ = controls::ensure_defaults(&self.dirs.user);
        shaders::merge(&self.dirs.data, &self.dirs.user);
        match Game::start(
            &emulator,
            &self.settings,
            &self.dirs.user,
            game::Launch::Link(&plan),
            &names,
            self.events_tx.clone(),
            self.wake.clone(),
        ) {
            Ok(game) => {
                for data in self.pending_signals.drain(..) {
                    game.signal(&data);
                }
                self.log.push(match (spectate, port, delay) {
                    (true, 0, _) => format!("Run started. {} is watching.", peer.player.name),
                    (true, _, _) => format!("Watching {}'s run.", peer.player.name),
                    (false, _, 0) => "Run started with adaptive input delay.".to_string(),
                    (false, _, _) => format!("Run started with input delay {delay}."),
                });
                self.run_generation += 1;
                self.run = Some(Run {
                    generation: self.run_generation,
                    mode: RoomMode::GameCube,
                    game: Some(RunningGame::Emulator(game)),
                    swapped,
                    spectate,
                    status: "starting".into(),
                    detail: String::new(),
                    stopping: false,
                    stop_reason: None,
                    playing: false,
                    desync: None,
                    repairs: Vec::new(),
                    peer_ended: false,
                    watcher_left: false,
                    path: String::new(),
                    replay: record,
                });
            }
            Err(e) => {
                if let Some(path) = &record {
                    let _ = replays::delete(path);
                }
                lobby.room.send(ClientMsg::Ended {
                    reason: "couldn't start the emulator".into(),
                });
                self.error = Some(e);
            }
        }
        self.pending_signals.clear();
    }

    /// The host, starting a PC run: the guest's game boots from the host's saves (pc_saves), so
    /// they go just before Start, over the relay that keeps them in order.
    fn start_room_run(&mut self) {
        let Some(lobby) = &self.lobby else { return };
        if lobby.starting {
            return;
        }
        if lobby.mode == RoomMode::Pc {
            let Some(Ok(install)) = self.pc_install().cloned() else {
                self.error = Some("Choose your PC game folder first.".into());
                return;
            };
            let saves = match pc_saves::host(&self.dirs.data, &install.root) {
                Ok(saves) => saves,
                Err(e) => {
                    self.error = Some(format!("Couldn't prepare your co-op saves: {e}"));
                    return;
                }
            };
            let Some(lobby) = &mut self.lobby else { return };
            lobby.room.send(ClientMsg::Signal {
                data: pc_saves::to_message(&saves),
            });
            lobby.host_saves = Some(saves);
        }
        let Some(lobby) = &mut self.lobby else { return };
        lobby.starting = true;
        lobby.room.send(ClientMsg::Start {
            delay: self.settings.delay,
            swapped: if lobby.mode == RoomMode::Pc { false } else { lobby.swapped },
        });
    }

    /// After the host's PC run, its saves go back where its next run starts from.
    fn keep_host_saves(&mut self) {
        let Some(Ok(install)) = self.pc_install().cloned() else { return };
        let run_dir = pc_saves::run_dir(&self.dirs.data);
        if let Err(e) = pc_saves::keep(&run_dir, &self.dirs.data, &install.root) {
            self.log.push(format!("Couldn't keep your co-op saves: {e}"));
        }
    }

    /// A reset's game has closed: ready up again, and the host starts once both are.
    fn ready_to_restart(&mut self) {
        let Some(lobby) = &mut self.lobby else { return };
        lobby.ready = true;
        lobby.room.send(ClientMsg::Ready {
            ready: true,
            swapped: false,
        });
        self.restart_if_ready();
    }

    fn restart_if_ready(&mut self) {
        let Some(lobby) = &mut self.lobby else { return };
        let both = lobby.ready && lobby.peer.as_ref().is_some_and(|p| p.ready);
        if lobby.restart && lobby.seat == 0 && both && self.run.is_none() {
            lobby.restart = false;
            self.start_room_run();
        }
    }

    fn start_pc_run(&mut self, delay: u8, run: String) {
        // The game needs the adapter, and a minimised window doesn't draw the page that frees it.
        self.pc_pads = None;
        self.pc_binding = None;
        let install = match self.pc_install().cloned() {
            Some(Ok(install)) => install,
            Some(Err(why)) => {
                if let Some(lobby) = &self.lobby {
                    lobby.room.send(ClientMsg::Ended {
                        reason: "PC game install isn't ready".into(),
                    });
                }
                self.error = Some(why.to_string());
                return;
            }
            None => {
                if let Some(lobby) = &self.lobby {
                    lobby.room.send(ClientMsg::Ended {
                        reason: "PC game folder isn't chosen".into(),
                    });
                }
                self.error = Some("Choose your PC game folder first.".into());
                return;
            }
        };
        let prefix = pc::prefix(&self.dirs.data);
        if let Some(why) = pc::launch_blocker(&prefix, &install, &self.dirs.data.join("pc-run.log")) {
            if let Some(lobby) = &self.lobby {
                lobby.room.send(ClientMsg::Ended {
                    reason: "couldn't start the PC game".into(),
                });
            }
            self.error = Some(why);
            return;
        }
        let saves = self.lobby.as_mut().and_then(|l| l.host_saves.take());
        let Some(saves) = saves else {
            if let Some(lobby) = &self.lobby {
                lobby.room.send(ClientMsg::Ended {
                    reason: "the host's saves didn't arrive".into(),
                });
            }
            self.error = Some("The host's saves didn't arrive. Try starting again.".into());
            return;
        };
        let Some(lobby) = &self.lobby else { return };
        let Some(peer) = &lobby.peer else { return };
        let (mods, used) = match self.room_mods(&peer.player) {
            Ok((shared, looks)) => (
                shared.iter().chain(&looks).cloned().collect(),
                mods::used_in_room(&shared, &looks, lobby.seat, &peer.looks),
            ),
            Err(why) => {
                lobby.room.send(ClientMsg::Ended {
                    reason: "couldn't turn on the mods".into(),
                });
                self.error = Some(why);
                return;
            }
        };
        let record = if self.settings.save_replays {
            let meta = pc_replays::PcMeta {
                game: podrace_proto::PC_JP_1_0.to_string(),
                version: VERSION.to_string(),
                link_compat: Some(podrace_proto::LINK_COMPAT),
                started: replays::now(),
                room: lobby.code.clone().unwrap_or_default(),
                seat: lobby.seat,
                me: self.settings.name.trim().to_string(),
                partner: peer.player.name.clone(),
                solo: false,
                baby_menu: false,
                all_effects: true,
                delay,
                exe_sha256: pc::JP_SHA256.to_string(),
                commit: pc_replays::commit(),
            };
            match pc_replays::create(&pc_replays::root(&self.dirs.data), &meta, &used, &saves) {
                Ok(path) => Some(path),
                Err(e) => {
                    self.log
                        .push(format!("Couldn't save a replay of this run: {e}"));
                    None
                }
            }
        } else {
            None
        };
        let plan = pc::LinkPlan {
            seat: lobby.seat,
            run,
            me: lobby.id.clone(),
            peer: peer.id.clone(),
            delay,
            names: game::seat_names(lobby.seat, &self.settings.name, &peer.player.name),
            mods,
            show_ping: self.settings.pc_show_ping,
            record: record.clone(),
        };
        self.settings.save(&self.dirs);
        self.run_generation += 1;
        let generation = self.run_generation;
        self.log.push(if delay == 0 {
            "Run started with adaptive input delay.".to_string()
        } else {
            format!("Run started with input delay {delay}.")
        });
        self.run = Some(Run {
            generation,
            mode: RoomMode::Pc,
            game: None,
            swapped: false,
            spectate: false,
            status: "starting".into(),
            detail: String::new(),
            stopping: false,
            stop_reason: None,
            playing: false,
            desync: None,
            repairs: Vec::new(),
            peer_ended: false,
            watcher_left: false,
            path: String::new(),
            replay: record,
        });
        let display = self.settings.pc_display();
        let players = self.settings.pc_players;
        let log = self.dirs.data.join("pc-run.log");
        let run_dir = pc_saves::run_dir(&self.dirs.data);
        let events = self.events_tx.clone();
        let wake = self.wake.clone();
        std::thread::spawn(move || {
            let started = pc::launch_link(
                &install,
                &run_dir,
                &saves,
                &prefix,
                &log,
                display,
                players,
                &plan,
                generation,
                events.clone(),
                wake.clone(),
            );
            let _ = events.send(Event::PcLinkStarted(generation, started));
            wake();
        });
    }
}

/// The run generation a room run's game event belongs to, if it is one.
fn link_generation(event: &Event) -> Option<u64> {
    match event {
        Event::GameSignal(generation, _)
        | Event::GameStatus(game::Kind::Link(generation), ..)
        | Event::GameReplay(game::Kind::Link(generation), _)
        | Event::GameExited(game::Kind::Link(generation), _) => Some(*generation),
        _ => None,
    }
}

fn compatible_players(
    mine: &PlayerInfo,
    peer: &PlayerInfo,
    room_settings_sync: bool,
) -> Result<(), String> {
    if !peer.same_co_op(mine) {
        return Err(format!(
            "{} runs Podrace {}, you run {}: the two can't run together. Update to the newest release.",
            peer.name, peer.version, mine.version
        ));
    }
    if mine.is_pc() {
        if peer.game.as_deref() != Some(podrace_proto::PC_JP_1_0) {
            return Err(if peer.is_pc() {
                format!(
                    "{} is running a different PC build ({}) than yours ({}).",
                    peer.name,
                    peer.game.as_deref().unwrap_or("unknown"),
                    podrace_proto::PC_JP_1_0
                )
            } else {
                format!(
                    "{} is playing the GameCube version, not the PC version. Both players must use the same version.",
                    peer.name
                )
            });
        }
        return Ok(());
    }
    if peer.is_pc() {
        return Err(format!(
            "{} is playing the PC version, not the GameCube version. Both players must use the same version.",
            peer.name
        ));
    }
    if peer.game.as_deref() != Some(disc::LSW1) {
        return Err(format!("{}'s disc isn't LEGO Star Wars (USA).", peer.name));
    }
    if peer.revision != mine.revision {
        return Err(format!(
            "{} has disc revision {}, you have {}.",
            peer.name,
            peer.revision.unwrap_or(0),
            mine.revision.unwrap_or(0)
        ));
    }
    // When the room server and both launchers support host-authoritative room settings, the
    // host's Gecko codes apply automatically for the guest.
    if !(room_settings_sync && peer.room_settings) && peer.codes != mine.codes {
        let count = |c: &Option<String>| match c {
            None => "no codes".to_string(),
            Some(c) => match c.split(':').next() {
                Some("1") => "1 code".to_string(),
                Some(n) => format!("{n} codes"),
                None => "codes".to_string(),
            },
        };
        return Err(format!(
            "Your Gecko codes differ: {} has {} on, you have {}. Turn on the same codes \
             on the Mods page, or the games would play differently.",
            peer.name,
            count(&peer.codes),
            count(&mine.codes)
        ));
    }
    Ok(())
}

impl App {
    /// Plays a saved full-run replay from the beginning (or `from_frame`).
    fn play_replay(&mut self, index: usize, title: String, from_frame: u32) {
        let Some(path) = self
            .replays
            .as_ref()
            .and_then(|replays| replays.get(index))
            .map(|r| r.path.clone())
        else {
            return;
        };
        self.combined_playback = None;
        self.play_gc_file(&path, title, from_frame);
    }

    fn play_gc_file(&mut self, path: &std::path::Path, title: String, from_frame: u32) -> bool {
        self.error = None;
        self.notice = None;
        if self.run.is_some() || self.lobby.is_some() {
            self.error = Some("Leave the room to watch a replay.".into());
            return false;
        }
        if self.solo.is_some() {
            self.error = Some("Close your solo run to watch a replay.".into());
            return false;
        }
        if self.playback.is_some() || self.pc_playback.is_some() {
            return false;
        }
        let Some(replay) = replays::load(path) else {
            self.error = Some("Couldn't open that GameCube replay file.".into());
            return false;
        };
        let game = RoomMode::GameCube;
        self.load_mods(game);
        let mods = mods::for_playback(game, Ok(self.mod_list(game)), &replay.meta.mods, replay.meta.seat)
            .and_then(|(mods, note)| Ok((gc_mods::stage(&self.dirs.data, &mods)?, note)));
        let mods = match mods {
            Ok((mods, note)) => {
                self.notice = note;
                mods
            }
            Err(why) => {
                self.error = Some(why);
                return false;
            }
        };
        let plan = game::ReplayPlan {
            path: replay.path.clone(),
            mods,
            seat_names: if replay.meta.spectator {
                let host = if replay.meta.seat == 0 { &replay.meta.me } else { &replay.meta.partner };
                game::spectate_names(host)
            } else {
                game::seat_names(replay.meta.seat, &replay.meta.me, &replay.meta.partner)
            },
            dual_core: replay.meta.dual_core,
            nametags: replay.meta.nametags,
            fast_loads: replay.meta.fast_loads,
            from_frame: from_frame.min(replay.frames.saturating_sub(1)),
        };
        self.start_playback(plan, title);
        self.playback.is_some()
    }

    fn start_playback(&mut self, plan: game::ReplayPlan, title: String) {
        let Some(emulator) = game::find_emulator(&self.settings) else {
            self.error = Some("The emulator isn't beside Podrace.".into());
            return;
        };
        shaders::merge(&self.dirs.data, &self.dirs.user);
        match Game::start(
            &emulator,
            &self.settings,
            &self.dirs.user,
            game::Launch::Replay(&plan),
            &plan.seat_names,
            self.events_tx.clone(),
            self.wake.clone(),
        ) {
            Ok(game) => {
                self.playback = Some(Playback {
                    game,
                    plan,
                    stopping: false,
                    title,
                    status: "starting".into(),
                    detail: String::new(),
                })
            }
            Err(e) => self.error = Some(e),
        }
    }

    /// Plays a saved PC replay from its recorded saves in an isolated playback folder. `trusted`: the
    /// player lets the file's own game states in, though this PC may not have made it.
    fn play_pc_replay(&mut self, index: usize, title: String, trusted: bool, from_frame: u32) {
        let Some(path) = self
            .pc_replays
            .as_ref()
            .and_then(|list| list.get(index))
            .map(|r| r.path.clone())
        else {
            return;
        };
        self.combined_playback = None;
        self.play_pc_file(&path, title, trusted, from_frame);
    }

    fn play_pc_file(
        &mut self,
        path: &std::path::Path,
        title: String,
        trusted: bool,
        from_frame: u32,
    ) -> bool {
        self.error = None;
        self.notice = None;
        if self.run.is_some() || self.lobby.is_some() {
            self.error = Some("Leave the room to watch a replay.".into());
            return false;
        }
        if self.solo.is_some() || self.pc_starting || self.pc_game.is_some() {
            self.error = Some("Close the game first to watch a replay.".into());
            return false;
        }
        if self.playback.is_some() || self.pc_playback.is_some() {
            return false;
        }
        let install = match self.pc_install().cloned() {
            Some(Ok(install)) => install,
            Some(Err(why)) => {
                self.error = Some(why.to_string());
                return false;
            }
            None => {
                self.error = Some(
                    "Choose your PC game folder on Play first."
                        .into(),
                );
                return false;
            }
        };
        let prefix = pc::prefix(&self.dirs.data);
        if let Some(why) = pc::launch_blocker(&prefix, &install, &self.dirs.data.join("pc-replay.log")) {
            self.error = Some(why);
            return false;
        }
        let opened = match pc_replays::open_for_playback(path) {
            Ok(data) => data,
            Err(why) => {
                self.error = Some(why.to_string());
                return false;
            }
        };
        self.load_mods(RoomMode::Pc);
        let all = match &self.pc_mods.found {
            Some(Err(why)) => Err(why.clone()),
            _ => Ok(self.mod_list(RoomMode::Pc)),
        };
        let mods = match mods::for_playback(RoomMode::Pc, all, &opened.mods, opened.meta.seat) {
            Ok((mods, note)) => {
                self.notice = note;
                mods
            }
            Err(why) => {
                self.error = Some(why);
                return false;
            }
        };
        let states = trusted || pc_replays::recorded_here(&self.dirs.data, &opened.path);
        let plan = pc::ReplayPlan {
            path: opened.path.clone(),
            names: game::seat_names(opened.meta.seat, &opened.meta.me, &opened.meta.partner),
            mods,
            states,
            from_frame: from_frame.min(opened.frames),
        };
        self.pc_playback = Some(PcPlayback {
            game: None,
            path: opened.path,
            title,
            total_frames: opened.frames,
            stopping: false,
            status: "starting".into(),
            detail: String::new(),
            mismatch: None,
            corrections: Vec::new(),
            states,
        });
        let playback_dir = pc_saves::playback_dir(&self.dirs.data);
        let log = self.dirs.data.join("pc-replay.log");
        let mut display = self.settings.pc_display();
        display.windowed = true;
        let saves = opened.saves;
        let events = self.events_tx.clone();
        let wake = self.wake.clone();
        std::thread::spawn(move || {
            let started = pc::launch_replay(
                &install,
                &playback_dir,
                &saves,
                &prefix,
                &log,
                display,
                &plan,
                events.clone(),
                wake.clone(),
            );
            let _ = events.send(Event::PcReplayStarted(started));
            wake();
        });
        true
    }

    /// Plays a `.podrace-run` archive from segment 0 (playing each segment back-to-back) or jumps
    /// straight into a chosen segment & frame (e.g. clicking a room in the unified Rooms table).
    fn play_combined_run(
        &mut self,
        run_path: &std::path::Path,
        segment_index: Option<usize>,
        from_frame: u32,
        trusted: bool,
    ) {
        self.error = None;
        self.notice = None;
        let (manifest, temp, segment_paths) = match combined_runs::extract_for_playback(run_path) {
            Ok(extracted) => extracted,
            Err(e) => {
                self.error = Some(format!("Couldn't open combined run: {e}"));
                return;
            }
        };
        let start_seg = segment_index.unwrap_or(0);
        let Some(seg_path) = segment_paths.get(start_seg).cloned() else {
            self.error = Some("That segment wasn't found in the combined run.".into());
            return;
        };
        let total_segs = segment_paths.len();
        let single_segment = segment_index.is_some();
        let continuity_mismatch =
            combined_runs::overall_continuity(&manifest.segments) == combined_runs::Continuity::Mismatch;
        let seg_title = format!("{} (Segment {}/{})", manifest.title, start_seg + 1, total_segs);
        let started = match manifest.platform {
            combined_runs::Platform::Gc => self.play_gc_file(&seg_path, seg_title, from_frame),
            combined_runs::Platform::Pc => {
                self.play_pc_file(&seg_path, seg_title, trusted, from_frame)
            }
        };
        if started {
            self.combined_playback = Some(CombinedPlayback {
                run_path: run_path.to_path_buf(),
                title: manifest.title,
                platform: manifest.platform,
                _temp: temp,
                segment_paths,
                current: start_seg,
                single_segment,
                all_verified: !single_segment && from_frame == 0,
                continuity_mismatch,
                trusted,
            });
        }
    }

    fn advance_combined_pc_playback(&mut self, result: &PlaybackResult, log_path: &str) -> bool {
        let Some(mut cp) = self.combined_playback.take() else {
            return false;
        };
        if cp.platform != combined_runs::Platform::Pc {
            self.combined_playback = Some(cp);
            return false;
        }
        if cp.single_segment {
            return false;
        }
        match result {
            PlaybackResult::Verified => {}
            PlaybackResult::Unclear(_) => {
                cp.all_verified = false;
            }
            PlaybackResult::Closed => {
                return true;
            }
            PlaybackResult::Failed(why) => {
                self.error = Some(format!(
                    "{} (Segment {}/{}): {why} Log: {log_path}",
                    cp.title,
                    cp.current + 1,
                    cp.segment_paths.len()
                ));
                return true;
            }
        }
        let next = cp.current + 1;
        if next < cp.segment_paths.len() {
            let next_path = cp.segment_paths[next].clone();
            let seg_title = format!("{} (Segment {}/{})", cp.title, next + 1, cp.segment_paths.len());
            cp.current = next;
            let trusted = cp.trusted;
            if self.play_pc_file(&next_path, seg_title, trusted, 0) {
                self.combined_playback = Some(cp);
            }
            return true;
        }
        let n = cp.segment_paths.len();
        if cp.all_verified && !cp.continuity_mismatch {
            self.notice = Some(format!(
                "Verified: {} ({n} segments) played back cleanly from start to end.",
                cp.title
            ));
        } else if cp.continuity_mismatch {
            self.error = Some(format!(
                "Watched {} ({n} segments). Not verified: save continuity had a mismatch between segments.",
                cp.title
            ));
        } else {
            self.notice = Some(format!(
                "Finished {} ({n} segments). Not verified end-to-end (seeked or unchecked segment).",
                cp.title
            ));
        }
        true
    }

    fn advance_combined_gc_playback(
        &mut self,
        reason: &str,
        damaged: bool,
        log_path: &std::path::Path,
    ) -> bool {
        let Some(mut cp) = self.combined_playback.take() else {
            return false;
        };
        if cp.platform != combined_runs::Platform::Gc {
            self.combined_playback = Some(cp);
            return false;
        }
        if cp.single_segment {
            return false;
        }
        if damaged {
            self.error = Some(format!(
                "{} (Segment {}/{}) stopped: {reason}. Log: {}",
                cp.title,
                cp.current + 1,
                cp.segment_paths.len(),
                log_path.display()
            ));
            return true;
        }
        if !matches!(reason, "end of the replay" | "end of the clip") {
            return true;
        }
        let next = cp.current + 1;
        if next < cp.segment_paths.len() {
            let next_path = cp.segment_paths[next].clone();
            let seg_title = format!("{} (Segment {}/{})", cp.title, next + 1, cp.segment_paths.len());
            cp.current = next;
            if self.play_gc_file(&next_path, seg_title, 0) {
                self.combined_playback = Some(cp);
            }
            return true;
        }
        let n = cp.segment_paths.len();
        if cp.continuity_mismatch {
            self.error = Some(format!(
                "Watched {} ({n} segments). Continuity check flagged a mismatch between segments.",
                cp.title
            ));
        } else {
            self.notice = Some(format!("Finished watching {} ({n} segments).", cp.title));
        }
        true
    }

    fn stop_pc_replay(&mut self) {
        self.combined_playback = None;
        if let Some(playback) = &mut self.pc_playback {
            playback.stopping = true;
            if let Some(game) = &playback.game {
                game.stop("stopped");
            }
        }
    }

    fn save_combined_run(
        &mut self,
        platform: combined_runs::Platform,
        paths: &[std::path::PathBuf],
        title: Option<&str>,
    ) {
        self.error = None;
        let root = match platform {
            combined_runs::Platform::Gc => replays::root(&self.dirs.data),
            combined_runs::Platform::Pc => pc_replays::root(&self.dirs.data),
        };
        match combined_runs::create(&root, platform, paths, title) {
            Ok(run) => {
                let extra = run
                    .manifest
                    .any_percent
                    .as_ref()
                    .map(|ap| format!(" · Any% {}", replays::format_split_time(ap.gameplay_frames)))
                    .unwrap_or_default();
                self.notice = Some(format!(
                    "Saved combined run \"{}\" ({} segments{extra}).",
                    run.manifest.title,
                    run.manifest.segments.len()
                ));
                self.combine_picker = None;
                self.open_combined_rooms = Some(run.path);
                match platform {
                    combined_runs::Platform::Gc => {
                        self.invalidate_replays();
                        self.load_replays();
                    }
                    combined_runs::Platform::Pc => {
                        self.invalidate_pc_replays();
                        self.load_pc_replays();
                    }
                }
            }
            Err(e) => self.error = Some(format!("Couldn't combine replays: {e}")),
        }
    }

    fn import_any_replay(&mut self, src: &std::path::Path) {
        self.error = None;
        if src.extension().and_then(|e| e.to_str()) == Some(combined_runs::EXTENSION) {
            match combined_runs::import(
                src,
                &replays::root(&self.dirs.data),
                &pc_replays::root(&self.dirs.data),
            ) {
                Ok((run, _dst)) => {
                    self.notice = Some(format!(
                        "Imported combined run \"{}\" ({} segments).",
                        run.manifest.title,
                        run.manifest.segments.len()
                    ));
                    match run.manifest.platform {
                        combined_runs::Platform::Gc => {
                            self.invalidate_replays();
                            self.load_replays();
                        }
                        combined_runs::Platform::Pc => {
                            self.invalidate_pc_replays();
                            self.load_pc_replays();
                        }
                    }
                }
                Err(e) => self.error = Some(format!("Couldn't import combined run: {e}")),
            }
            return;
        }
        self.import_pc_replay(src);
    }

    fn import_pc_replay(&mut self, src: &std::path::Path) {
        self.error = None;
        match pc_replays::import(src, &pc_replays::root(&self.dirs.data)) {
            Ok(dst) => {
                let name = dst
                    .file_name()
                    .and_then(|n| n.to_str())
                    .unwrap_or("the replay");
                self.notice = Some(format!("Imported {name}."));
                self.invalidate_pc_replays();
                self.load_pc_replays();
            }
            Err(why) => self.error = Some(format!("Couldn't import replay: {why}")),
        }
    }

    fn export_pc_replay(&mut self, src: &std::path::Path, dst: &std::path::Path) {
        self.error = None;
        match pc_replays::export(src, dst) {
            Ok(()) => {
                self.notice = Some(format!("Exported replay to {}.", dst.display()));
            }
            Err(e) => self.error = Some(format!("Couldn't export replay: {e}")),
        }
    }

    fn export_combined_run(&mut self, src: &std::path::Path, dst: &std::path::Path) {
        self.error = None;
        match combined_runs::export(src, dst) {
            Ok(()) => {
                self.notice = Some(format!("Exported combined run to {}.", dst.display()));
            }
            Err(e) => self.error = Some(format!("Couldn't export combined run: {e}")),
        }
    }
}

impl App {
    /// Starts the game for one player on their own, with their settings, controls and Gecko codes.
    /// After a run's or a solo run's game closes: share its shaders, or ask the first time.
    fn after_run(&mut self) {
        match self.settings.share_shaders {
            Some(true) => self.share_shaders_now(),
            Some(false) => {}
            None => self.ask_share_shaders = shaders::has_cache(&self.dirs.user),
        }
    }

    /// Sends this player's new shaders, off the UI thread.
    pub fn share_shaders_now(&self) {
        let data = self.dirs.data.clone();
        let user = self.dirs.user.clone();
        let sys = game::find_emulator(&self.settings).and_then(|e| shaders::sys_dir(&e));
        std::thread::spawn(move || shaders::share(&data, &user, sys.as_deref()));
    }

    fn start_solo(&mut self) {
        self.error = None;
        if self.solo.is_some() || self.lobby.is_some() {
            return;
        }
        if self.playback.is_some() || self.pc_playback.is_some() {
            self.error = Some("Close the replay first.".into());
            return;
        }
        if self
            .dolphin
            .as_mut()
            .is_some_and(|child| matches!(child.try_wait(), Ok(None)))
        {
            self.error =
                Some("Close Podrace Dolphin first: the run uses the same emulator data.".into());
            return;
        }
        if let Err(e) = self.ready_to_play() {
            self.error = Some(e);
            return;
        }
        let Some(emulator) = game::find_emulator(&self.settings) else {
            return;
        };
        self.settings.save(&self.dirs);
        let codes = match self.codes.write_run_file(&self.dirs.user) {
            Ok(codes) => codes,
            Err(e) => {
                self.error = Some(format!("Couldn't write the Gecko codes: {e}"));
                return;
            }
        };
        self.load_mods(RoomMode::GameCube);
        let staged = self.picked_mods(RoomMode::GameCube).and_then(|mods| {
            let used = mods.iter().map(|m| mods::Used::new(m, &[0])).collect();
            Ok((gc_mods::stage(&self.dirs.data, &mods)?, used))
        });
        let (mods, used_mods): (_, Vec<_>) = match staged {
            Ok(staged) => staged,
            Err(why) => {
                self.error = Some(why);
                return;
            }
        };
        let record = if self.settings.gc_records_solo() {
            let meta = replays::Meta {
                version: VERSION.to_string(),
                link_compat: Some(podrace_proto::LINK_COMPAT),
                started: replays::now(),
                me: self.settings.name.trim().to_string(),
                solo: true,
                revision: self.disc_id.as_ref().map(|d| d.revision),
                codes: codes.is_some(),
                dual_core: self.settings.dual_core,
                fast_loads: self.solo_fast_loads,
                nametags: self.settings.nametags,
                mods: used_mods,
                ..Default::default()
            };
            match replays::create(&replays::root(&self.dirs.data), &meta, codes.as_deref()) {
                Ok(path) => Some(path),
                Err(e) => {
                    self.log
                        .push(format!("Couldn't save a replay of this run: {e}"));
                    None
                }
            }
        } else {
            None
        };
        let _ = controls::ensure_defaults(&self.dirs.user);
        shaders::merge(&self.dirs.data, &self.dirs.user);
        match Game::start(
            &emulator,
            &self.settings,
            &self.dirs.user,
            game::Launch::Solo {
                codes: codes.as_deref(),
                mods: mods.as_deref(),
                record: record.as_deref(),
                fast_loads: self.solo_fast_loads,
            },
            &game::seat_names(0, &self.settings.name, ""),
            self.events_tx.clone(),
            self.wake.clone(),
        ) {
            Ok(game) => {
                self.solo = Some(Solo {
                    game,
                    status: "starting".into(),
                    detail: String::new(),
                    stopping: false,
                    replay: record,
                })
            }
            Err(e) => {
                if let Some(path) = &record {
                    let _ = replays::delete(path);
                }
                self.error = Some(e)
            }
        }
    }

    /// Closes the solo run's game.
    fn stop_solo(&mut self) {
        if let Some(solo) = &mut self.solo {
            solo.stopping = true;
            solo.game.kill();
        }
    }
}

/// The link's path ("direct host/srflx 23 ms", "relay ...") in words.
fn describe_path(path: &str) -> String {
    let rtt = path
        .split_whitespace()
        .rev()
        .nth(1)
        .filter(|_| path.ends_with(" ms"))
        .and_then(|n| n.parse::<i64>().ok())
        .filter(|&ms| ms >= 0);
    let how = if path.starts_with("relay") {
        "Connected through a relay"
    } else {
        "Connected directly"
    };
    match rtt {
        Some(ms) => format!("{how}, {ms} ms round trip."),
        None => format!("{how}."),
    }
}

fn update_downloads(dirs: &Dirs) -> std::path::PathBuf {
    dirs.data.join("Updates")
}

/// Asks GitHub for a newer release on a thread of its own, and downloads it if this install can
/// take it. Reports each step as an Event::Update.
fn check_for_update(
    install: &update::Install,
    dirs: &Dirs,
    beta: bool,
    events: Sender<Event>,
    ctx: egui::Context,
) {
    let install = install.clone();
    let downloads = update_downloads(dirs);
    std::thread::spawn(move || {
        let send = |status| {
            let _ = events.send(Event::Update(status));
            ctx.request_repaint();
        };
        // PODRACE_UPDATE_TEST_FROM=0.1.0: check as that version, to test an update.
        let current = std::env::var("PODRACE_UPDATE_TEST_FROM").unwrap_or_else(|_| VERSION.into());
        let release = match update::check(&install, &current, beta) {
            Ok(Some(release)) => release,
            Ok(None) => return,
            Err(e) => {
                eprintln!("Podrace: {e}");
                return;
            }
        };
        if let update::Install::Manual(why) = &install {
            eprintln!(
                "Podrace {} is out; this copy can't update itself: {why}",
                release.version
            );
            send(update::Status::Manual(release));
            return;
        }
        match update::download(&install, &release, &downloads, || {
            send(update::Status::Downloading(release.version.clone()));
        }) {
            Ok(ready) => send(update::Status::Ready(ready)),
            Err(e) => {
                eprintln!("Podrace: {e}");
                send(update::Status::Manual(release));
            }
        }
    });
}

/// Opens a web page in the player's browser.
fn open_url(url: &str) {
    let mut command = if cfg!(windows) {
        let mut c = std::process::Command::new("explorer");
        c.arg(url);
        c
    } else {
        let mut c = std::process::Command::new(if cfg!(target_os = "macos") {
            "open"
        } else {
            "xdg-open"
        });
        c.arg(url);
        c
    };
    let _ = command.spawn();
}

fn open_path(path: &std::path::Path) {
    let _ = std::fs::create_dir_all(path);
    let program = if cfg!(windows) {
        "explorer"
    } else if cfg!(target_os = "macos") {
        "open"
    } else {
        "xdg-open"
    };
    let _ = std::process::Command::new(program).arg(path).spawn();
}

fn main() -> eframe::Result<()> {
    // `podrace --hidusbf ...`: Podrace, elevated, changing the adapter's rate.
    if let Some(code) = adapter::helper_main() {
        std::process::exit(code);
    }
    // rustls needs one crypto backend for the whole process: the room server's wss:// connection and
    // the update check both take it from here, and rustls panics if none is chosen.
    let _ = rustls::crypto::aws_lc_rs::default_provider().install_default();
    #[cfg(windows)]
    if let Some(code) = adapter::installer_main() {
        std::process::exit(code);
    }
    let options = eframe::NativeOptions {
        viewport: egui::ViewportBuilder::default()
            .with_title("Podrace")
            .with_inner_size([1000.0, 680.0])
            .with_min_inner_size([820.0, 560.0]),
        ..Default::default()
    };
    eframe::run_native(
        "Podrace",
        options,
        Box::new(|cc| Ok(Box::new(App::new(cc)))),
    )
}

#[cfg(test)]
mod tests {
    use std::time::{Duration, Instant};

    #[test]
    fn wine_failures_distinguish_kills_from_startup_and_crashes() {
        use super::{pc, pc_failure};
        let log = std::path::Path::new("/data/pc-game.log");
        for (code, reason) in [
            (Some(pc::START_FAILED), "couldn't start"),
            (Some(pc::CRASH_CODE), "crashed"),
            (Some(1), "stopped unexpectedly"),
            (None, "stopped unexpectedly"),
        ] {
            let message = pc_failure(code, log);
            assert!(message.contains(reason) && message.ends_with("/data/pc-game.log"));
        }
    }

    #[test]
    fn only_an_exact_whole_clean_playback_reads_as_verified() {
        use super::PlaybackResult::*;
        let play = |status: &str, detail: &str, corrections: &[&str], code, states| {
            let playback = super::PcPlayback {
                game: None,
                path: Default::default(),
                title: "a run".into(),
                total_frames: 6000,
                stopping: false,
                status: status.into(),
                detail: detail.into(),
                mismatch: None,
                corrections: corrections.iter().map(|c| c.to_string()).collect(),
                states,
            };
            super::playback_result(&playback, code)
        };
        let result = |status: &str, detail: &str, corrections: &[&str], code| {
            play(status, detail, corrections, code, true)
        };
        assert_eq!(result("ended", "Verified", &[], Some(0)), Verified);
        assert_eq!(
            result("ended", "Verified; the recording stops early", &[], Some(0)),
            Unclear("It played exactly as recorded. Also: the recording stops early.".into())
        );
        let damage = "the file is damaged, so nothing after 0:27 could be checked";
        assert_eq!(
            result("ended", &format!("Verified; {damage}"), &[], Some(0)),
            Unclear(format!("It played exactly as recorded. Also: {damage}."))
        );
        let corrected = result(
            "ended",
            "Played with 1 correction",
            &["Put right at frame 3600"],
            Some(6),
        );
        assert_eq!(
            corrected,
            Unclear(
                "Played with 1 correction, at 1:00. The game was put back to the recording there, \
                 so this isn't verified."
                    .into()
            )
        );
        let failed = result("ended", "Failed: different from frame 60 on (hash)", &[], Some(5));
        assert!(matches!(failed, Failed(why) if why.contains("different from frame 60")
            && !why.contains("Watch with corrections")));
        let untrusted = play("ended", "Failed: different from frame 60 on (hash)", &[], Some(5), false);
        assert!(matches!(untrusted, Failed(why) if why.contains("Watch with corrections")));
        assert_eq!(
            result("ended", "Played, but the file has nothing to check it with", &[], Some(6)),
            Unclear("Played, but the file has nothing to check it with.".into())
        );
        assert_eq!(result("playing", "60/6000", &[], Some(0)), Closed);
        assert!(matches!(result("playing", "60/6000", &[], None), Failed(_)));
    }

    #[test]
    fn link_events_carry_their_run_generation() {
        use super::{game::Kind, link_generation, Event};
        assert_eq!(link_generation(&Event::GameExited(Kind::Link(4), Some(0))), Some(4));
        assert_eq!(
            link_generation(&Event::GameStatus(Kind::Link(5), "ended".into(), String::new())),
            Some(5)
        );
        assert_eq!(link_generation(&Event::GameSignal(6, serde_json::Value::Null)), Some(6));
        assert_eq!(link_generation(&Event::GameExited(Kind::Solo, Some(0))), None);
        assert_eq!(link_generation(&Event::GameExited(Kind::Replay, None)), None);
    }

    #[test]
    fn reconnecting_backs_off_until_the_seat_is_given_up() {
        let waits = |r: &super::Reconnect| r.at.saturating_duration_since(Instant::now());
        let first = super::Reconnect::first();
        assert!(waits(&first) <= Duration::from_secs(1));
        let second = first.next().unwrap();
        assert!(waits(&second) > Duration::from_secs(1));
        let third = second.next().unwrap();
        assert!(waits(&third) > Duration::from_secs(3));
        let fourth = third.next().unwrap();
        assert!(waits(&fourth) > Duration::from_secs(4));
        assert_eq!(fourth.until, first.until);
        let late = super::Reconnect {
            attempt: 9,
            at: Instant::now(),
            until: Instant::now() + Duration::from_secs(3),
        };
        assert!(late.next().is_none());
    }

    #[test]
    fn lobby_compatibility_refuses_gamecube_vs_pc_and_ignores_gc_settings_on_pc() {
        use podrace_proto::{PlayerInfo, LINK_COMPAT, PC_JP_1_0};

        let gc = |name: &str, rev: Option<u8>, codes: Option<&str>| PlayerInfo {
            name: name.into(),
            version: "0.7.0".into(),
            game: Some(crate::disc::LSW1.into()),
            revision: rev,
            codes: codes.map(str::to_string),
            link: Some(LINK_COMPAT),
            player_ports: true,
            room_settings: true,
            mods: None,
        };
        let pc = |name: &str| PlayerInfo {
            name: name.into(),
            version: "0.7.0".into(),
            game: Some(PC_JP_1_0.into()),
            revision: None,
            codes: None,
            link: Some(LINK_COMPAT),
            player_ports: false,
            room_settings: false,
            mods: None,
        };
        let old_gc = PlayerInfo {
            name: "Legacy".into(),
            version: "0.7.0".into(),
            game: None,
            revision: None,
            codes: None,
            link: Some(LINK_COMPAT),
            player_ports: false,
            room_settings: false,
            mods: None,
        };

        assert!(super::compatible_players(&pc("Host"), &pc("Guest"), false).is_ok());
        assert!(super::compatible_players(&gc("Host", Some(0), None), &gc("Guest", Some(0), None), true).is_ok());

        let gc_sees_pc =
            super::compatible_players(&gc("Host", Some(0), None), &pc("Guest"), true).unwrap_err();
        assert!(gc_sees_pc.contains("PC version"), "got: {gc_sees_pc}");

        let pc_sees_gc =
            super::compatible_players(&pc("Host"), &gc("Guest", Some(0), Some("1:abc")), false)
                .unwrap_err();
        assert!(pc_sees_gc.contains("GameCube version"), "got: {pc_sees_gc}");

        let pc_sees_old = super::compatible_players(&pc("Host"), &old_gc, false).unwrap_err();
        assert!(pc_sees_old.contains("GameCube version"), "got: {pc_sees_old}");

        let mut old_pc = pc("OldPC");
        old_pc.link = Some(LINK_COMPAT - 1);
        assert!(super::compatible_players(&pc("Host"), &old_pc, false).is_err());
    }

    fn pc_run() -> super::Run {
        super::Run {
            generation: 1,
            mode: super::RoomMode::Pc,
            game: None,
            swapped: false,
            spectate: false,
            status: "starting".into(),
            detail: String::new(),
            stopping: false,
            stop_reason: None,
            playing: false,
            desync: None,
            repairs: Vec::new(),
            peer_ended: false,
            watcher_left: false,
            path: String::new(),
            replay: None,
        }
    }

    #[test]
    fn each_player_reads_their_own_reason_for_no_link() {
        let mut run = pc_run();
        run.on_status("connecting".into(), "Starting PC link".into());
        assert_eq!(run.never_linked(), None);
        run.on_status("connecting".into(), "No link yet. Your network blocks it".into());
        let why = run.never_linked().unwrap();
        assert_eq!(why, "couldn't connect. Your network blocks it");
        assert_eq!(super::reason_for_partner(&why), "couldn't connect");
        assert_eq!(super::reason_for_partner("stopped"), "stopped");
        let why = format!("{}The mod moon is damaged", super::game::MODS_FAILED);
        assert_eq!(super::reason_for_partner(&why), "the emulator couldn't start the mods");

        // The runner doesn't repeat why Podrace stopped it.
        assert_eq!(run.ended_detail("Game closed".into()), "Game closed");
        run.stop(&why);
        assert_eq!(run.ended_detail("Game closed".into()), why);
        assert_eq!(run.ended_detail("PC game failed. See pc-run.log".into()), "PC game failed. See pc-run.log");

        run.on_status("playing".into(), String::new());
        assert_eq!(run.never_linked(), None);
    }

    #[test]
    fn desync_keeps_run_playing_persists_across_link_updates_and_preserves_end() {
        let mut run = pc_run();

        assert!(!run.on_status("playing".into(), "1 frame delay, 32 ms RTT".into()));
        assert!(run.playing);
        assert_eq!(run.status, "playing");

        // First desync sets the notice without clobbering playing status/detail.
        assert!(run.on_status("desync".into(), "frame 1200".into()));
        assert!(run.playing);
        assert_eq!(run.status, "playing");
        assert_eq!(run.detail, "1 frame delay, 32 ms RTT");
        assert_eq!(run.desync.as_deref(), Some("frame 1200"));

        // Duplicate desync does not re-notify.
        assert!(!run.on_status("desync".into(), "frame 1205".into()));
        assert_eq!(run.desync.as_deref(), Some("frame 1200"));

        // Subsequent linked / reconnect / playing lines keep the desync notice alive.
        assert!(!run.on_status("linked".into(), "direct host/srflx 30 ms".into()));
        assert_eq!(run.status, "playing");
        assert_eq!(run.path, "direct host/srflx 30 ms");
        assert_eq!(run.desync.as_deref(), Some("frame 1200"));

        assert!(!run.on_status("connecting".into(), "Reconnecting to peer".into()));
        assert!(run.playing);
        assert_eq!(run.status, "connecting");
        assert_eq!(run.desync.as_deref(), Some("frame 1200"));

        assert!(!run.on_status("playing".into(), "Reconnected (28 ms RTT)".into()));
        assert_eq!(run.status, "playing");
        assert_eq!(run.detail, "Reconnected (28 ms RTT)");
        assert_eq!(run.desync.as_deref(), Some("frame 1200"));

        // A repair is kept for the whole run and doesn't end it.
        assert!(!run.on_status("repaired".into(), "frame 900".into()));
        assert!(!run.on_status("repaired".into(), "frame 1100".into()));
        assert_eq!(run.status, "playing");
        let notice = super::repair_notice(&run.repairs);
        assert!(notice.contains("2 times (frame 900, frame 1100)") && notice.contains("isn't a clean run"));

        // "ended" still transitions cleanly so GameExited sees run.status == "ended".
        assert!(!run.on_status("ended".into(), "reset".into()));
        assert_eq!(run.status, "ended");
        assert_eq!(run.detail, "reset");

        // Late desync after ended does not overwrite "ended".
        assert!(!run.on_status("desync".into(), "late".into()));
        assert_eq!(run.status, "ended");

        assert!(super::desync_notice("frame 1200").contains("Ctrl+Shift+R"));
        assert!(super::desync_notice("frame 1200").contains("no longer match"));
        assert!(super::desync_notice("").contains("Ctrl+Shift+R"));
    }

    /// Podrace with a GameCube mod from a file, called moon.
    fn with_gc_mod(dir: &std::path::Path) -> super::App {
        use super::{mod_files, RoomMode};
        let mut app = super::ui::previews::app(dir, true);
        let folder = mod_files::root(RoomMode::GameCube, &app.dirs.data);
        std::fs::create_dir_all(&folder).unwrap();
        std::fs::write(folder.join("moon.zip"), mod_files::tests::gc_mod("moon", false)).unwrap();
        // A file that can't run, so no test finds and starts a real emulator.
        let emulator = dir.join("emulator");
        std::fs::write(&emulator, b"").unwrap();
        app.settings.emulator = Some(emulator);
        app.load_mods(RoomMode::GameCube);
        app
    }

    #[test]
    fn a_gamecube_room_runs_what_the_host_has_on() {
        use super::RoomMode::GameCube;
        let enter = super::ui::previews::enter_room;
        let dir = tempfile::tempdir().unwrap();
        let mut app = with_gc_mod(dir.path());
        app.settings.gc_mods = vec!["moon".into()];
        enter(&mut app, GameCube, 0, true);
        let picked = app.local_room_settings(GameCube);
        assert_eq!(picked.mods.len(), 1, "though it only changes how the game looks");
        let mut peer = app.lobby.as_ref().unwrap().peer.as_ref().unwrap().player.clone();
        assert_eq!(app.player_for(GameCube).mods, peer.mods);

        let run = |app: &super::App, peer: &super::PlayerInfo| {
            app.room_mods(peer).map(|(shared, looks)| (shared.len(), looks.len()))
        };
        app.lobby.as_mut().unwrap().room_settings = picked.clone();
        assert_eq!(run(&app, &peer), Ok((1, 0)));
        let key = peer.mods.replace(Vec::new()).unwrap().remove(0);
        assert!(run(&app, &peer).unwrap_err().contains("Partner doesn't have the mod"));
        peer.mods = Some(vec!["moon:ffff".into()]);
        assert!(run(&app, &peer).unwrap_err().contains("Partner has another build"));
        peer.mods = None;
        assert!(run(&app, &peer).unwrap_err().contains("needs a newer Podrace"));

        // So it is with a server that leaves the mods out when it sends the settings back.
        app.on_server(super::ServerMsg::RoomSettings {
            settings: super::RoomSettings { mods: Vec::new(), ..picked.clone() },
        });
        assert!(run(&app, &peer).unwrap_err().contains("newer room server"));

        // A server from before the room's settings can't tell the guest.
        app.lobby.as_mut().unwrap().room_settings_sync = false;
        assert!(run(&app, &peer).unwrap_err().contains("room server is too old for mods"));

        // The guest runs the host's mods, whatever their own page says.
        peer.mods = Some(vec![key]);
        enter(&mut app, GameCube, 1, true);
        app.settings.gc_mods = vec!["gone".into()];
        assert_eq!(run(&app, &peer), Ok((0, 0)));
        app.lobby.as_mut().unwrap().room_settings = picked;
        assert_eq!(run(&app, &peer), Ok((1, 0)));
        app.lobby.as_mut().unwrap().room_settings.mods[0].hash = "ffff".into();
        assert!(run(&app, &peer).unwrap_err().contains("You have another build"));
        app.gc_mods.found = Some(Ok(Vec::new()));
        assert!(run(&app, &peer).unwrap_err().contains("which you don't have"));
    }

    #[test]
    fn a_gamecube_run_does_not_start_when_the_players_mods_differ() {
        use super::{mod_files, App, ClientMsg, RoomMode::GameCube};
        let dirs = [tempfile::tempdir().unwrap(), tempfile::tempdir().unwrap()];
        let mut apps = dirs.each_ref().map(|dir| with_gc_mod(dir.path()));
        apps[0].settings.gc_mods = vec!["moon".into()];
        // Both seats learn what the room server passes on, then the server starts the run.
        let start = |apps: &mut [App; 2]| {
            let picked = {
                super::ui::previews::enter_room(&mut apps[0], GameCube, 0, true);
                apps[0].local_room_settings(GameCube)
            };
            let players = apps.each_ref().map(|app| app.player_for(GameCube));
            [0, 1].map(|seat| {
                let app = &mut apps[seat];
                let staged = mod_files::root(GameCube, &app.dirs.data).join("run-mods.txt");
                let _ = std::fs::remove_file(&staged);
                super::ui::previews::enter_room(app, GameCube, seat as u8, true);
                let (tx, sent) = std::sync::mpsc::channel();
                let lobby = app.lobby.as_mut().unwrap();
                lobby.room = super::net::Room { tx };
                lobby.room_settings = picked.clone();
                lobby.peer.as_mut().unwrap().player = players[1 - seat].clone();
                let ready = app.compatible(&players[1 - seat]);
                app.start_run(2, "run".into(), false, false);
                assert!(app.run.is_none(), "the test's emulator can't run");
                let refused = sent.try_iter().any(
                    |m| matches!(m, ClientMsg::Ended { reason } if reason == "incompatible game"),
                );
                assert_eq!(staged.exists(), !refused && !picked.mods.is_empty());
                assert_eq!(refused, ready.is_err());
                let why = app.error.take();
                refused.then(|| {
                    assert_eq!(ready.err(), why);
                    why.unwrap()
                })
            })
        };
        let add = |app: &mut App, id: &str, zip: &[u8]| {
            let folder = mod_files::root(GameCube, &app.dirs.data);
            let _ = std::fs::remove_file(folder.join("moon.zip"));
            std::fs::write(folder.join(format!("{id}.zip")), zip).unwrap();
            app.load_mods(GameCube);
            assert_eq!(app.mod_list(GameCube).len(), 1, "{:?}", app.gc_mods.broken);
        };
        assert_eq!(start(&mut apps), [None, None], "the same file");

        // The same id, version and text, with one other byte in its mod.gcm.
        let mut gcm = super::gc_mods::tests::gcm();
        gcm[0x44] ^= 1;
        add(&mut apps[1], "moon", &mod_files::tests::gc_mod_with("moon", false, &gcm));
        let [host, guest] = start(&mut apps).map(Option::unwrap);
        assert!(host.contains("has another build of the mod"), "{host}");
        assert!(guest.contains("You have another build of the mod"), "{guest}");

        // Another id.
        add(&mut apps[1], "sun", &mod_files::tests::gc_mod("sun", false));
        let [host, guest] = start(&mut apps).map(Option::unwrap);
        assert!(host.contains("doesn't have the mod"), "{host}");
        assert!(guest.contains("which you don't have"), "{guest}");

        // What only the guest has on doesn't run, so it isn't in the way.
        apps[0].settings.gc_mods.clear();
        apps[1].settings.gc_mods = vec!["sun".into()];
        assert_eq!(start(&mut apps), [None, None]);
    }

    #[test]
    fn rooms_for_the_two_games_keep_their_mods_apart() {
        use super::RoomMode::{GameCube, Pc};
        let dir = tempfile::tempdir().unwrap();
        let mut app = with_gc_mod(dir.path());
        app.settings.gc_mods = vec!["moon".into()];
        app.settings.pc_mods = vec!["baby-menu".into()];
        for (game, id) in [(GameCube, "moon"), (Pc, "baby-menu"), (GameCube, "moon")] {
            super::ui::previews::enter_room(&mut app, game, 0, true);
            let settings = app.local_room_settings(game);
            assert_eq!(settings.mods.iter().map(|m| m.id.as_str()).collect::<Vec<_>>(), [id]);
            assert_eq!(settings.baby_menu, game == Pc);
            assert!(app.player_for(game).mods.unwrap()[0].starts_with(&format!("{id}:")));
            app.tell_mods();
            let told = app.lobby.as_ref().unwrap().told_mods.as_ref().unwrap();
            let told = super::mods::from_message(told).unwrap();
            assert!(told.have.unwrap()[0].starts_with(id));
        }
    }

    #[test]
    fn a_replay_needs_the_gamecube_mods_it_was_recorded_with() {
        let dir = tempfile::tempdir().unwrap();
        let mut app = with_gc_mod(dir.path());
        let used = |app: &super::App, hash: Option<&str>| {
            let mut used = super::mods::Used::new(&app.mod_list(super::RoomMode::GameCube)[0], &[0]);
            if let Some(hash) = hash {
                (used.id, used.hash) = ("gone".into(), hash.into());
            }
            used
        };
        let play = |app: &mut super::App, used| {
            let meta = super::replays::Meta { solo: true, mods: vec![used], ..Default::default() };
            let path = super::replays::create(dir.path(), &meta, None).unwrap();
            // Its frames: a chunk (3) of 8 bytes, from frame 0, with 60 of them.
            let mut file = std::fs::OpenOptions::new().append(true).open(&path).unwrap();
            std::io::Write::write_all(&mut file, &[3, 8, 0, 0, 0, 0, 0, 0, 0, 60, 0, 1, 0]).unwrap();
            assert_eq!(super::replays::load(&path).unwrap().meta.mods, meta.mods);
            app.play_gc_file(&path, "a run".into(), 0);
            app.error.take().unwrap()
        };
        let gone = used(&app, Some("ffff"));
        let why = play(&mut app, gone);
        assert!(why.contains("Café mod") && why.contains("ffff"), "{why}");
        // With the mod, it gets as far as the emulator.
        let here = used(&app, None);
        let why = play(&mut app, here);
        assert!(!why.contains("Café mod"), "{why}");
        let list = super::mod_files::root(super::RoomMode::GameCube, &app.dirs.data).join("run-mods.txt");
        assert!(std::fs::read_to_string(list).unwrap().starts_with("moon "));
    }
}
