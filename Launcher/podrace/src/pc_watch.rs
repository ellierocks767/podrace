//! Watching PC recordings. All the files of a run play on one timeline, in one game. Others play them through
//! unseen beforehand and keep a picture of the game every second (Launcher/pc/replay-cache.c), so that the
//! one being watched can go anywhere at once, and each game of a video can start where its piece does.

use std::collections::{HashMap, HashSet, VecDeque};
use std::fs::{self, File};
use std::io::Read;
use std::path::{Path, PathBuf};
use std::sync::mpsc::Sender;
use std::sync::Arc;
use std::time::{Duration, Instant, SystemTime};

use sha2::Digest;

use crate::jump_files::{self, PC_EXTENSION as EXTENSION};
use crate::mods::{self, Mod};
use crate::pc_replays::{self, ForGame, RunTimeline};
use crate::{combined_runs, game, jump_pack, pc, pc_saves, Event, RoomMode};

/// What it takes to start the game, on any thread.
#[derive(Clone)]
pub struct Setup {
    pub data: PathBuf,
    pub install: pc::Install,
    pub display: pc::Display,
    /// Those that this Podrace has, or why it can't say.
    pub mods: Result<Vec<Mod>, String>,
}

/// What to watch.
pub enum Source {
    /// These recordings, one after the other.
    Files(Vec<PathBuf>),
    /// A `.podrace-run` archive.
    Archive(PathBuf),
}

/// Where to start.
#[derive(Clone, Copy)]
pub enum Place {
    Run(u32),
    Part(usize, u32),
}

/// A recording, and how its game has to start.
#[derive(Clone)]
struct Part {
    path: PathBuf,
    file: ForGame,
    names: [String; 2],
    mods: Vec<Mod>,
    states: bool,
    saves: pc_saves::Saves,
    /// The file for what the unseen game keeps.
    moments: PathBuf,
}

impl Part {
    /// `trusted`: the game may load the states saved in the file, though this PC may not have made it.
    fn open(
        setup: &Setup,
        path: &Path,
        file: ForGame,
        trusted: bool,
        opened: pc_replays::PcPlaybackData,
    ) -> Result<(Self, Option<String>), String> {
        let all = setup.mods.as_deref().map_err(Clone::clone);
        let (mods, note) = mods::for_playback(RoomMode::Pc, all, &opened.mods, opened.meta.seat)?;
        let names = game::seat_names(opened.meta.seat, &opened.meta.me, &opened.meta.partner);
        let states = trusted || pc_replays::recorded_here(&setup.data, path);
        // All that decides what is in the game's memory.
        let (recording, mut sum) = File::open(&file).and_then(jump_files::pc_recording).map_err(|e| e.to_string())?;
        let mut add = |bytes: &[u8]| {
            sum.update((bytes.len() as u64).to_le_bytes());
            sum.update(bytes);
        };
        mods.iter().for_each(|m| add(format!("{} {} {:?}", m.id, m.hash, m.set).as_bytes()));
        names.iter().for_each(|name| add(name.as_bytes()));
        add(format!("{states} {:?}", setup.display.resolution).as_bytes());
        // `jump_files` finds those of one recording by how the names begin.
        let name = format!("{recording}-{}-{}.{EXTENSION}", u8::from(states), jump_files::name(sum));
        let moments = jump_files::pc_folder(&setup.data)?.join(name);
        Ok((Self { path: path.into(), file, names, mods, states, saves: opened.saves, moments }, note))
    }

    /// Whether a game that started as `self` did can go on with `other`.
    fn like(&self, other: &Self) -> bool {
        let of = |p: &Self| p.mods.iter().map(|m| (m.id.clone(), m.hash.clone(), m.set.clone())).collect::<Vec<_>>();
        self.names == other.names && self.states == other.states && of(self) == of(other)
    }

    /// The file that a game which shows it reads: the packed one, if there is.
    fn stored(&self, setup: &Setup) -> PathBuf {
        let packed = jump_pack::ready(&self.moments, &setup.install.root);
        let path = if packed { jump_pack::packed_path(&self.moments) } else { self.moments.clone() };
        used(&path);
        path
    }

    fn plan(&self, shown: pc::Shown) -> pc::ReplayPlan {
        let (path, names, mods) = (self.file.as_ref().to_owned(), self.names.clone(), self.mods.clone());
        pc::ReplayPlan { path, names, mods, states: self.states, shown }
    }
}

/// A clip resolved against the same clock that the hidden games will read.
pub struct Video {
    pub run: Box<Run>,
    pub range: Option<(u32, u32)>,
}

/// A run being watched.
pub struct Run {
    parts: Vec<Part>,
    timeline: RunTimeline,
    /// The first frame and the last of what to show, if not all of it.
    view: Option<(u32, u32)>,
    /// The timeline's file, and those of an archive. They go when this does.
    temp: tempfile::TempDir,
    /// The part that is playing, and where to start in it.
    current: usize,
    from: u32,
    speed: Option<u32>,
    paused: bool,
    /// Whether the viewer put the controls away, which lasts until they bring them back.
    hidden: bool,
    /// What Podrace has to say about its mods.
    pub note: Option<String>,
    /// The saves in an archive don't fit together.
    pub mismatch: bool,
    /// It played as recorded from its first frame until now.
    pub exact: bool,
}

impl Run {
    /// `view`: the first and the last of the run's frames to show, for one attempt of several.
    pub fn open(
        setup: &Setup,
        source: &Source,
        trusted: bool,
        from: Place,
        view: Option<(u32, u32)>,
    ) -> Result<Self, String> {
        Self::open_as(setup, source, trusted, from, view, false)
    }

    /// The run on a video's timeline (`RunTimeline::open_for_video`), from its beginning.
    pub fn open_for_video(setup: &Setup, source: &Source, clip: pc_replays::Clip) -> Result<Video, String> {
        let run = Box::new(Self::open_as(setup, source, false, Place::Run(0), None, true)?);
        let range = run.timeline.clip(clip)?;
        Ok(Video { run, range })
    }

    fn open_as(
        setup: &Setup,
        source: &Source,
        trusted: bool,
        from: Place,
        view: Option<(u32, u32)>,
        video: bool,
    ) -> Result<Self, String> {
        let (temp, paths, mismatch) = match source {
            Source::Files(paths) => (tempfile::tempdir().map_err(|e| e.to_string())?, paths.clone(), false),
            Source::Archive(path) => {
                let (manifest, temp, paths) = combined_runs::extract_for_playback(path)
                    .map_err(|e| format!("Couldn't open the combined run: {e}"))?;
                let saves = combined_runs::overall_continuity(&manifest.segments);
                (temp, paths, saves == combined_runs::Continuity::Mismatch)
            }
        };
        let mut note = None;
        let mut parts = Vec::new();
        let files = paths.iter().map(|path| ForGame::open(path)).collect::<Result<Vec<_>, _>>().map_err(|e| e.to_string())?;
        let (timeline, recordings) = if video { RunTimeline::open_for_video(&files)? } else { RunTimeline::open(&files)? };
        for ((path, file), recording) in paths.iter().zip(files).zip(recordings) {
            let (part, about) = Part::open(setup, path, file, trusted, recording)?;
            note = note.or(about);
            parts.push(part);
        }
        if view.is_some_and(|(first, last)| first == 0 || first > last || last > timeline.total) {
            return Err("That attempt isn't in the run.".into());
        }
        let (current, from) = match from {
            Place::Part(part, frame) => (part, frame),
            // What starts with a part starts before its first frame.
            Place::Run(frame) => {
                let frame = view.map_or(frame, |(first, last)| {
                    let starts = timeline.starts.binary_search(&(first - 1)).is_ok();
                    frame.clamp(first - u32::from(starts), last)
                });
                match timeline.starts.binary_search(&frame) {
                    Ok(part) => (part, 0),
                    Err(_) => timeline.locate(frame).ok_or("The recording ends before that.")?,
                }
            }
        };
        if current >= parts.len() {
            return Err("That part isn't in the run.".into());
        }
        let current = (current..parts.len()).find(|&part| from > 0 || !timeline.empty[part]).unwrap_or(current);
        let exact = current == 0 && from == 0;
        let (speed, paused, hidden) = (None, false, false);
        Ok(Self { parts, timeline, view, temp, current, from, speed, paused, hidden, note, mismatch, exact })
    }

    /// Starts the game that shows it.
    pub fn start(
        &self,
        setup: &Setup,
        events: Sender<Event>,
        wake: Arc<dyn Fn() + Send + Sync>,
    ) -> Result<pc::ReplayGame, String> {
        let part = &self.parts[self.current];
        let mut files = Vec::new();
        for other in &self.parts {
            // One that needs other mods gets a game of its own.
            let moments = other.stored(setup);
            let moments = if part.like(other) { pc::game_path(&moments)? } else { String::new() };
            files.push((pc::game_path(other.file.as_ref())?, moments));
        }
        let timeline = self.temp.path().join("timeline.txt");
        self.timeline.write(&timeline, &files, self.view).map_err(|e| format!("Couldn't write the run's timeline: {e}"))?;
        let (from, speed, paused, hidden) = (self.from, self.speed, self.paused, self.hidden);
        let plan = part.plan(pc::Shown::Run { timeline, part: self.current, from, speed, paused, hidden });
        let data = &setup.data;
        pc::launch_replay(
            &setup.install,
            &pc_saves::playback_dir(data),
            &part.saves,
            &pc::prefix(data),
            &data.join("pc-replay.log"),
            pc::Display { windowed: true, ..setup.display },
            &plan,
            events,
            wake,
        )
    }

    /// How many recordings it is made of.
    pub fn recordings(&self) -> usize {
        self.parts.len()
    }

    /// Where in the run this frame of one of its recordings is, as the run's frames count.
    pub fn run_frame(&self, recording: usize, frame: u32) -> u32 {
        self.timeline.starts.get(recording).copied().unwrap_or(0) + frame
    }

    /// What each game of a video plays when `games` run at once: every recording, the short ones too, as a
    /// video leaves nothing out, and the long ones shared between them. `range`: the first and the last of the
    /// run's frames that the video has, if not all.
    pub fn pieces(&self, games: usize, range: Option<(u32, u32)>) -> Vec<Piece> {
        let stored = |part: &Part| complete(&part.moments) || complete(&jump_pack::packed_path(&part.moments));
        let stored: Vec<bool> = self.parts.iter().map(stored).collect();
        pieces(&spans(&self.timeline.starts, self.timeline.total, range), &stored, games)
    }

    /// How long a video of it is, in milliseconds.
    pub fn length_ms(&self, range: Option<(u32, u32)>) -> u32 {
        range.map_or(self.timeline.length_ms, |(first, last)| {
            self.timeline.video_ms(last).saturating_sub(self.timeline.video_ms(first.max(1))).saturating_add(17)
        })
    }

    pub fn work_order(&self, pieces: &[Piece]) -> VecDeque<usize> {
        crate::video::work_order(pieces.iter().map(|piece| {
            if let Some((first, end)) = piece.frames {
                // The game plays up to its piece without rendering, which is that much faster.
                end - first + if piece.stored { 0 } else { first / SEEK_SPEED }
            } else {
                let starts = &self.timeline.starts;
                starts.get(piece.recording + 1).copied().unwrap_or(self.timeline.total) - starts[piece.recording]
            }
        }))
    }

    /// Starts the game that plays one piece of it unseen for a video, and sends its pictures and sound `to`
    /// the launcher at this `size`. `part`: which of the video's games it is. The folder it runs in is
    /// `video_folder`'s.
    pub fn film(
        &self,
        setup: &Setup,
        (part, piece): (usize, Piece),
        (to, size): (String, (u16, u16)),
        number: u64,
        events: Sender<Event>,
        wake: Arc<dyn Fn() + Send + Sync>,
    ) -> Result<pc::ReplayGame, String> {
        let recording = self.parts.get(piece.recording).ok_or("That part isn't in the run.")?;
        let mut files = Vec::new();
        for (i, other) in self.parts.iter().enumerate() {
            // It goes nowhere but to the start of its piece. With only some moments stored it plays on from the last.
            let goes = i == piece.recording;
            files.push((pc::game_path(other.file.as_ref())?, if goes { pc::game_path(&other.stored(setup))? } else { String::new() }));
        }
        // One for each game: another may be reading its own while this is written.
        let timeline = self.temp.path().join(format!("timeline-video-{part}.txt"));
        self.timeline.write(&timeline, &files, None).map_err(|e| format!("Couldn't write the run's timeline: {e}"))?;
        let data = &setup.data;
        let dir = video_folder(data, number, part);
        let display = pc::Display {
            windowed: true,
            resolution: Some(size),
            vsync: false,
            obs_capture: false,
            mangosplit: false,
            ..setup.display
        };
        pc::launch_video(
            &setup.install,
            &dir,
            &recording.saves,
            &pc::prefix(data),
            &dir.with_extension("log"),
            display,
            &recording.plan(pc::Shown::Video { timeline, part: piece.recording, frames: piece.frames, to }),
            (number, part),
            events,
            wake,
        )
    }

    pub fn trusted(&self) -> bool {
        self.parts[self.current].states
    }

    /// The game went on to this part by itself.
    pub fn entered(&mut self, part: usize) {
        self.current = part.min(self.parts.len() - 1);
    }

    pub fn set_speed(&mut self, speed: Option<u32>) {
        self.speed = speed;
    }

    pub fn set_hidden(&mut self, hidden: bool) {
        self.hidden = hidden;
    }

    /// Where the game asks to go, which takes another one: "frame/speed/paused".
    pub fn jump(&mut self, detail: &str) -> Option<()> {
        let mut words = detail.split('/').map(str::parse::<u32>);
        let mut next = || words.next()?.ok();
        let (frame, speed, paused) = (next()?, next()?, next()?);
        (self.current, self.from) = self.timeline.locate(frame)?;
        (self.speed, self.paused, self.exact) = (Some(speed), paused != 0, false);
        Some(())
    }

    /// Goes on to the next part, if there is one to show.
    pub fn next(&mut self) -> bool {
        let shown = |part: &usize| self.view.is_none_or(|(_, last)| self.timeline.starts[*part] < last);
        let next = (self.current + 1..self.parts.len()).find(|&part| !self.timeline.empty[part]).filter(shown);
        if let Some(part) = next {
            (self.current, self.from, self.paused) = (part, 0, false);
        }
        next.is_some()
    }

    /// What to play unseen for it, the most wanted first.
    pub fn jobs(&self) -> Vec<Job> {
        let order = (self.current..self.parts.len()).chain((0..self.current).rev());
        let job = |i: usize| {
            let part = &self.parts[i];
            Job { path: part.path.clone(), trusted: part.states, _temp: None, watched: true }
        };
        order.filter(|&i| !self.timeline.empty[i]).map(job).collect()
    }

    pub fn has(&self, path: &Path) -> bool {
        self.parts.iter().any(|part| part.path == path)
    }
}

/// Plays the recording of a run that someone else is still playing. Nothing in it is trusted with more than
/// a replay from a stranger is.
pub fn play_live(
    setup: &Setup,
    path: &Path,
    events: Sender<Event>,
    wake: Arc<dyn Fn() + Send + Sync>,
) -> Result<pc::ReplayGame, String> {
    let opened = pc_replays::open_for_playback(path).map_err(|e| e.to_string())?;
    let all = setup.mods.as_deref().map_err(Clone::clone);
    let (mods, _) = mods::for_playback(RoomMode::Pc, all, &opened.mods, opened.meta.seat)?;
    let names = game::seat_names(opened.meta.seat, &opened.meta.me, &opened.meta.partner);
    let plan = pc::ReplayPlan { path: path.into(), names, mods, states: false, shown: pc::Shown::Live };
    let data = &setup.data;
    pc::launch_replay(
        &setup.install,
        &pc_saves::playback_dir(data),
        &opened.saves,
        &pc::prefix(data),
        &data.join("pc-replay.log"),
        pc::Display { windowed: true, ..setup.display },
        &plan,
        events,
        wake,
    )
}

/// Half an hour takes about 50 MB once it's packed.
const MOST_BYTES: u64 = 768 << 20;
/// How many times larger one is that hasn't been packed. It counts as if it had been: a run that is watched as soon
/// as it ends may have several, and none of it should go for that.
const UNPACKED: u64 = 8;

/// `prune` goes by when it was used.
fn used(moments: &Path) {
    if let Ok(file) = File::options().append(true).open(moments) {
        let _ = file.set_modified(SystemTime::now());
    }
}

/// Whether the game that wrote this file got to the end of the replay, and nothing is cut off.
fn complete(moments: &Path) -> bool {
    let mut head = [0; 40];
    let read = File::open(moments).and_then(|mut file| {
        file.read_exact(&mut head)?;
        file.metadata()
    });
    let number = |at: usize| u32::from_le_bytes([head[at], head[at + 1], head[at + 2], head[at + 3]]);
    head.starts_with(b"PODRSEEK") && number(36) != 0 && read.is_ok_and(|file| file.len() >= u64::from(number(32)) * 16)
}

/// The files with this ending, with when each was used and how large it is, and the one used last at the end.
fn stored(folder: &Path, extension: &str) -> Vec<(SystemTime, u64, PathBuf)> {
    let found = fs::read_dir(folder).into_iter().flatten().filter_map(Result::ok);
    let mut files: Vec<_> = found
        .filter(|e| e.path().extension().is_some_and(|ext| ext == extension))
        .filter_map(|e| Some((e.metadata().ok()?, e.path())))
        .filter_map(|(meta, path)| Some((meta.modified().ok()?, meta.len(), path)))
        .collect();
    files.sort();
    files
}

/// Deletes those that were watched or made longest ago.
fn prune(folder: &Path, most: u64) {
    let mut files = stored(folder, EXTENSION);
    files.iter_mut().for_each(|(_, size, _)| *size /= UNPACKED);
    files.extend(stored(folder, jump_pack::EXTENSION));
    files.sort();
    let mut total = 0;
    for (_, size, path) in files.into_iter().rev() {
        total += size;
        if total > most {
            let _ = fs::remove_file(path);
        }
    }
}

/// A recording to play unseen.
#[derive(Clone, Debug)]
pub struct Job {
    path: PathBuf,
    trusted: bool,
    /// The folder it was extracted to, which goes with the last job for it.
    _temp: Option<Arc<tempfile::TempDir>>,
    /// Someone is watching it.
    watched: bool,
}

impl Job {
    /// One that nobody watches yet. This reads all of it, as its game states are only for the PC that recorded it.
    pub fn new(data: &Path, path: PathBuf) -> Self {
        let trusted = pc_replays::recorded_here(data, &path);
        Self { path, trusted, _temp: None, watched: false }
    }
}

impl PartialEq for Job {
    fn eq(&self, other: &Self) -> bool {
        self.path == other.path && self.trusted == other.trusted
    }
}

struct Running {
    id: u64,
    job: Job,
    /// The folder it runs in, `pc-prepare-0` and so on.
    slot: usize,
    /// None until it has started.
    game: Option<Unseen>,
    stopping: bool,
    /// How it ended, in the game's words.
    ended: String,
    corrected: bool,
}

/// Plays recordings through unseen, a few at a time.
#[derive(Default)]
pub struct Preparer {
    waiting: VecDeque<Job>,
    running: Vec<Running>,
    last_id: u64,
    /// Whether each one that it played matched the recording from start to end.
    exact: HashMap<PathBuf, bool>,
    /// They couldn't start for someone watching. One that failed before that gets another chance, as it may
    /// have needed a mod that has been added since.
    failed: HashSet<PathBuf>,
    /// Those that it has begun. One that had to stop is waiting again.
    begun: HashSet<PathBuf>,
    /// The file of moments that is being packed, which takes the place of a game.
    packing: Option<jump_pack::Work>,
    /// There was nothing left to pack, and there is nothing new since.
    all_packed: bool,
    /// Not before this.
    packs_from: Option<Instant>,
    /// These couldn't be. They stay as they are until Podrace starts again.
    unpackable: HashSet<PathBuf>,
}

/// Short recordings are only the logos before a reset.
pub fn worth_preparing(frames: u32) -> bool {
    frames > 600
}

/// The recordings that someone may open next, from `runs` with the most likely first. Podrace needs new moments after
/// an update, so without this the first jumps in all of them would be slow. They take a game or two a few minutes, and
/// about 400 MB once they're packed. What a short run has is there soon enough without.
pub fn worth_preparing_ahead<'a>(runs: impl Iterator<Item = &'a pc_replays::PcReplay>) -> Vec<PathBuf> {
    const MINUTE: u32 = 60 * 60;
    let mut frames = 0;
    let runs = runs.filter(|run| run.can_play() && run.frames >= 2 * MINUTE).take_while(|run| {
        let more = frames < 2 * 60 * MINUTE;
        frames += run.frames;
        more
    });
    let long = |run: &pc_replays::PcReplay| match run.parts.as_slice() {
        [] => vec![run.path.clone()],
        parts => parts.iter().filter(|part| worth_preparing(part.frames)).map(|part| part.path.clone()).collect(),
    };
    runs.flat_map(long).collect()
}

/// What one game of a video plays: a recording, or its `frames` from the first of them to before the second.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Piece {
    pub recording: usize,
    pub frames: Option<(u32, u32)>,
    /// All the recording's moments are stored, so its game starts there. Without them it plays up to there first.
    pub stored: bool,
}

/// A game takes seconds to start, and may have to play to its piece before it films it. A piece of fewer frames
/// isn't worth that.
const SHORTEST_PIECE: u32 = 60 * 60;
const SHORTEST_STORED: u32 = 30 * 60;

/// What a video has of one recording: its frames from `first` to before `end`, which may be the `whole` of it.
#[derive(Clone, Copy, Debug, PartialEq)]
struct Span {
    first: u32,
    end: u32,
    whole: bool,
}

/// What a video has of each recording of a run. `starts`: how many of the run's frames come before each, of
/// `total`. `range`: the first and the last of the run's frames that the video has, if not all.
fn spans(starts: &[u32], total: u32, range: Option<(u32, u32)>) -> Vec<Span> {
    let one = |(part, &base): (usize, &u32)| {
        let frames = starts.get(part + 1).unwrap_or(&total) - base;
        let (first, end) = match range {
            Some((from, to)) => (from.saturating_sub(base).max(1), to.saturating_sub(base).saturating_add(1).min(frames + 1)),
            None => (1, frames + 1),
        };
        // Without a range a recording with nothing in it is in the video all the same: its game shows that.
        Span { first, end, whole: range.is_none() || (first == 1 && end == frames + 1 && frames > 0) }
    };
    starts.iter().enumerate().map(one).collect()
}

/// How many times sooner a game gets to a frame in the middle of a recording than it films up to there, roughly.
const SEEK_SPEED: u32 = 10;

/// Where a recording's pieces begin and end, as fractions of what the video has of it. A game plays up to its
/// piece before it films it, so a later piece is that much shorter: each is nine tenths of the one before, and
/// all the games finish together. With equal pieces the last game of eight would still be filming when the
/// first had been done for a fifth of the time. Equal all the same if the last would be shorter than `least`.
fn edges(count: u64, least: f64) -> Vec<f64> {
    let (mut sizes, mut size) = (Vec::new(), 1.0);
    for _ in 0..count {
        sizes.push(size);
        size *= 1.0 - 1.0 / f64::from(SEEK_SPEED);
    }
    let all: f64 = sizes.iter().sum();
    if sizes.last().is_some_and(|last| last / all < least) {
        return (0..=count).map(|piece| piece as f64 / count as f64).collect();
    }
    let mut edges = vec![0.0];
    edges.extend(sizes.iter().scan(0.0, |so_far, size| {
        *so_far += size;
        Some(*so_far / all)
    }));
    edges[count as usize] = 1.0;
    edges
}

/// A run's recordings as pieces of about what each of `games` at once can have. A game gets to the middle of
/// a recording some ten times sooner than it films there, so a recording that is most of a run is filmed by
/// several. `stored`: whether each has its moments, with which it gets there at once.
fn pieces(spans: &[Span], stored: &[bool], games: usize) -> Vec<Piece> {
    let length = |span: &Span| u64::from(span.end.saturating_sub(span.first));
    let share = spans.iter().map(length).sum::<u64>() / games.max(1) as u64;
    let mut all = Vec::new();
    for (recording, (span, &stored)) in spans.iter().zip(stored).enumerate() {
        let (whole, frames) = (span.whole, length(span));
        if frames == 0 && !whole {
            continue;
        }
        let shortest = u64::from(if stored { SHORTEST_STORED } else { SHORTEST_PIECE });
        let share = share.max(shortest);
        let count = ((frames + share / 2) / share).min(frames / shortest).max(1);
        // Equal ones for games that start where they film.
        let least = if stored { 1.0 } else { shortest as f64 / frames.max(1) as f64 };
        let edges = edges(count, least);
        let edge = |piece: u64| span.first + (frames as f64 * edges[piece as usize]).round() as u32;
        all.extend((0..count).map(|piece| Piece {
            recording,
            frames: (count > 1 || !whole).then(|| (edge(piece), edge(piece + 1))),
            stored,
        }));
    }
    all
}

fn most_at_once() -> usize {
    1 + usize::from(std::thread::available_parallelism().is_ok_and(|cores| cores.get() >= 8))
}

/// A game that plays a recording unseen, and what it reads.
pub struct Unseen {
    game: pc::ReplayGame,
    _recording: ForGame,
    moments: PathBuf,
}

/// `Preparer::start`'s answer: None if there was nothing to do.
pub type Started = Result<Option<Unseen>, String>;

impl Preparer {
    /// These before anything else, and in this order.
    pub fn now(&mut self, jobs: Vec<Job>) {
        self.waiting.retain(|job| !jobs.contains(job));
        for job in jobs.iter().rev().filter(|job| !self.failed.contains(&job.path)) {
            if !self.running.iter().any(|r| r.job == *job && !r.stopping) {
                self.waiting.push_front(job.clone());
            }
        }
        self.stop_if(|running| !jobs.contains(&running.job));
    }

    /// A new recording, once nothing else is going on.
    pub fn later(&mut self, path: PathBuf) {
        self.add(Job { path, trusted: true, _temp: None, watched: false });
    }

    /// One that was just imported. Its game states are only for the PC that recorded it.
    pub fn imported(&mut self, data: &Path, path: PathBuf) {
        self.add_imported(data, path, None);
    }

    /// The recordings of an imported archive, extracted to `temp`. The first is played first.
    pub fn imported_run(&mut self, data: &Path, temp: tempfile::TempDir, paths: Vec<PathBuf>) {
        let temp = Some(Arc::new(temp));
        paths.into_iter().rev().for_each(|path| self.add_imported(data, path, temp.clone()));
    }

    fn add_imported(&mut self, data: &Path, path: PathBuf, temp: Option<Arc<tempfile::TempDir>>) {
        if pc_replays::load(&path).is_some_and(|replay| worth_preparing(replay.frames)) {
            self.add(Job { _temp: temp, ..Job::new(data, path) });
        }
    }

    /// `worth_preparing_ahead`'s, after everything that was asked for. Once each, as most are ready already.
    pub fn ahead(&mut self, jobs: Vec<Job>) {
        for job in jobs {
            if !self.begun.contains(&job.path) && !self.waiting.contains(&job) {
                self.waiting.push_back(job);
            }
        }
    }

    fn add(&mut self, job: Job) {
        self.waiting.push_front(job);
        self.waiting.truncate(100);
    }

    pub fn forget(&mut self, path: &Path) {
        self.waiting.retain(|job| job.path != path);
        self.stop_if(|running| running.job.path == path);
        self.waiting.retain(|job| job.path != path);
        // What it kept goes next, and nothing may have that open.
        self.stop_packing();
        self.packs_from = Some(Instant::now() + Duration::from_secs(10));
    }

    /// Whether these all matched their recordings, if that is known.
    pub fn exact(&self, run: &Run) -> Option<bool> {
        let parts = run.parts.iter().zip(&run.timeline.empty).filter(|(_, empty)| !**empty);
        parts.map(|(part, _)| self.exact.get(&part.path)).try_fold(true, |all, one| Some(all && *one?))
    }

    /// It goes on from there later.
    pub fn pause(&mut self) {
        self.stop_if(|_| true);
        self.stop_packing();
    }

    fn stop_packing(&mut self) {
        self.packing = None;
        self.all_packed = false;
    }

    /// Packs what the games have kept, one file at a time and the one used last first. That goes before preparing more
    /// that nobody is watching. `places`: the folder they are in, and the game's. `quiet`: no game shows or films a
    /// recording, so that none has one of these open. Returns what there is to say about one that couldn't be packed.
    pub fn pack(&mut self, places: Option<(&Path, &Path)>, quiet: bool, wake: &Arc<dyn Fn() + Send + Sync>) -> Option<String> {
        if !quiet {
            self.stop_packing();
            return None;
        }
        if let Some(done) = self.packing.as_ref().map(jump_pack::Work::done) {
            let failed = done?.clone().err();
            let moments = self.packing.take()?.moments;
            self.all_packed = false;
            if let Some(why) = failed {
                self.unpackable.insert(moments);
                wake(); // For the next one.
                return Some(why);
            }
        }
        if !self.may_pack() {
            return None;
        }
        // Looked at again once there is something new.
        self.all_packed = true;
        let (folder, game) = places?;
        jump_pack::clean(folder);
        for (_, _, moments) in stored(folder, EXTENSION).into_iter().rev() {
            if !complete(&moments) || self.unpackable.contains(&moments) {
                continue;
            }
            // That was compared with this one before it got its name.
            if jump_pack::ready(&moments, game) {
                if fs::remove_file(moments).is_err() {
                    // Something else has it open, like a virus scanner.
                    self.all_packed = false;
                    self.packs_from = Some(Instant::now() + Duration::from_secs(10));
                }
                continue;
            }
            if !jump_pack::packable(&moments) {
                continue;
            }
            match jump_pack::Work::start(&moments, game, wake.clone()) {
                Ok(work) => self.packing = Some(work),
                Err(e) => {
                    self.all_packed = false;
                    self.unpackable.insert(moments);
                    wake();
                    return Some(e.to_string());
                }
            }
            return None;
        }
        None
    }

    /// Whether `pack` would look for one now, which takes knowing the `places`.
    pub fn may_pack(&self) -> bool {
        let ready = match &self.packing {
            Some(work) => work.done().is_some(),
            None => !self.all_packed && self.games() < most_at_once(),
        };
        ready && self.packs_from.is_none_or(|from| Instant::now() >= from)
    }

    /// How many are at work, with the one that packs.
    fn games(&self) -> usize {
        self.running.len() + usize::from(self.packing.is_some())
    }

    fn stop_if(&mut self, which: impl Fn(&Running) -> bool) {
        for running in self.running.iter_mut().filter(|r| !r.stopping && which(r)) {
            running.stopping = true;
            if let Some(unseen) = &running.game {
                unseen.game.stop("stopped");
            }
            self.waiting.push_back(running.job.clone());
        }
    }

    #[cfg(test)]
    pub fn idle(&self) -> bool {
        self.waiting.is_empty() && self.running.is_empty() && self.packing.is_none() && self.all_packed
    }

    pub fn busy(&self) -> bool {
        self.games() > 0
    }

    pub fn has_room(&self) -> bool {
        !self.waiting.is_empty() && self.games() < most_at_once()
    }

    /// Starts what there is room for.
    pub fn start(&mut self, setup: &Setup, events: &Sender<Event>, wake: &Arc<dyn Fn() + Send + Sync>) {
        let most = most_at_once();
        while self.games() < most {
            let slot = (0..most).find(|slot| self.running.iter().all(|r| r.slot != *slot)).unwrap_or(0);
            // The same one may still be closing.
            let ready = |job: &Job| !self.running.iter().any(|r| r.job.path == job.path);
            let Some(job) = self.waiting.iter().position(ready).and_then(|i| self.waiting.remove(i)) else { return };
            self.begun.insert(job.path.clone());
            self.last_id += 1;
            let id = self.last_id;
            let (ended, corrected) = (String::new(), false);
            self.running.push(Running { id, job: job.clone(), slot, game: None, stopping: false, ended, corrected });
            let (setup, events, wake) = (setup.clone(), events.clone(), wake.clone());
            std::thread::spawn(move || {
                let started = launch(&setup, &job, slot, id, &events, &wake);
                let _ = events.send(Event::PcPrepareStarted(id, started));
                wake();
            });
        }
    }

    pub fn started(&mut self, id: u64, result: Started) {
        let Some(at) = self.running.iter().position(|r| r.id == id) else { return };
        match result {
            Ok(Some(unseen)) => {
                if self.running[at].stopping {
                    unseen.game.stop("stopped");
                }
                self.running[at].game = Some(unseen);
            }
            result => {
                let running = self.running.remove(at);
                if result.is_err() && !running.stopping && running.job.watched {
                    self.failed.insert(running.job.path);
                }
            }
        }
    }

    /// Gives back the recording it's about, if it doesn't play as recorded.
    pub fn status(&mut self, id: u64, status: &str, detail: String) -> Option<PathBuf> {
        let running = self.running.iter_mut().find(|r| r.id == id)?;
        match status {
            "ended" => running.ended = detail,
            "corrected" => running.corrected = true,
            "mismatch" => return Some(running.job.path.clone()),
            _ => {}
        }
        None
    }

    pub fn exited(&mut self, id: u64, data: &Path) {
        let Some(at) = self.running.iter().position(|r| r.id == id) else { return };
        let running = self.running.remove(at);
        pc_saves::cleanup(&run_folder(data, running.slot));
        let moments = running.game.map(|unseen| unseen.moments);
        if running.stopping {
            // It was deleted, which may have been before this game began to write.
            if let Some(moments) = moments.filter(|_| !running.job.path.exists()) {
                jump_files::forget(data, &moments);
            }
            return;
        }
        self.exact.insert(running.job.path, running.ended == "Verified" && !running.corrected);
        self.all_packed = false;
        if let Some(moments) = moments {
            std::thread::spawn(move || {
                if complete(&moments) {
                    jump_files::keep_only(&moments);
                }
                moments.parent().inspect(|folder| prune(folder, MOST_BYTES));
            });
        }
    }

    /// As Podrace closes.
    pub fn close(&mut self, data: &Path) {
        self.pause();
        for running in self.running.drain(..) {
            if running.game.is_some_and(|unseen| unseen.game.wait_for_exit()) {
                pc_saves::cleanup(&run_folder(data, running.slot));
            }
        }
    }
}

fn run_folder(data: &Path, slot: usize) -> PathBuf {
    data.join(format!("pc-prepare-{slot}"))
}

/// Where the game runs that plays this recording of a run for the video with this number. It is removed
/// when the game has closed (`pc_saves::cleanup`).
pub fn video_folder(data: &Path, number: u64, part: usize) -> PathBuf {
    data.join(format!("pc-video-{number}-{part}"))
}

fn launch(
    setup: &Setup,
    job: &Job,
    slot: usize,
    id: u64,
    events: &Sender<Event>,
    wake: &Arc<dyn Fn() + Send + Sync>,
) -> Started {
    let data = &setup.data;
    let recording = ForGame::open(&job.path).map_err(|e| e.to_string())?;
    let (clock, mut opened) = RunTimeline::open(std::slice::from_ref(&recording))?;
    let (part, _) = Part::open(setup, &job.path, recording, job.trusted, opened.remove(0))?;
    // In this order, as the first goes once there is the other.
    if complete(&part.moments) || jump_pack::ready(&part.moments, &setup.install.root) {
        jump_files::keep_only(&part.moments);
        return Ok(None);
    }
    part.moments.parent().map_or(Ok(()), fs::create_dir_all).map_err(|e| e.to_string())?;
    let dir = run_folder(data, slot);
    // A video's sound goes by the recording's clock, so what its games go on from has to as well.
    let timeline = dir.with_extension("txt");
    let file = (pc::game_path(part.file.as_ref())?, pc::game_path(&part.moments)?);
    clock.write(&timeline, &[file], None).map_err(|e| format!("Couldn't write the recording's timeline: {e}"))?;
    let display = pc::Display { windowed: true, obs_capture: false, mangosplit: false, vsync: false, ..setup.display };
    pc::launch_unseen(
        &setup.install,
        &dir,
        &part.saves,
        &pc::prefix(data),
        &dir.with_extension("log"),
        display,
        &part.plan(pc::Shown::Unseen(timeline)),
        id,
        events.clone(),
        wake.clone(),
    )
    .map(|game| Some(Unseen { game, _recording: part.file, moments: part.moments }))
}

#[cfg(test)]
mod tests {
    use super::*;

    /// A long recording is shared between the games that run at once. Short ones keep a game each.
    #[test]
    fn a_long_recording_is_filmed_by_several_games() {
        let whole = |recording| Piece { recording, frames: None, stored: false };
        let part = |recording, first, end| Piece { recording, frames: Some((first, end)), stored: false };
        let starts = |lengths: &[u32]| lengths.iter().scan(0, |at, frames| Some(std::mem::replace(at, *at + frames))).collect::<Vec<_>>();
        let with = |stored: &[bool], lengths: &[u32], games, range| pieces(&spans(&starts(lengths), lengths.iter().sum(), range), stored, games);
        let of = |lengths: &[u32], games, range| with(&vec![false; lengths.len()], lengths, games, range);
        let pieces = |lengths: &[u32], games| of(lengths, games, None);
        // An hour in one recording: three games, which together play every frame once. The later ones have
        // less of it, as they play up to it first: with that each has as much to do as the others.
        assert_eq!(pieces(&[216_000], 3), [part(0, 1, 79_706), part(0, 79_706, 151_440), part(0, 151_440, 216_001)]);
        let eight = pieces(&[216_000], 8);
        let work = |piece: &Piece| piece.frames.map(|(first, end)| end - first + first / SEEK_SPEED).unwrap();
        assert_eq!((eight.len(), eight[0].frames.unwrap().0, eight[7].frames.unwrap().1), (8, 1, 216_001));
        assert!(eight.windows(2).all(|two| two[0].frames.unwrap().1 == two[1].frames.unwrap().0));
        assert!(eight.iter().all(|piece| work(piece).abs_diff(37_926) <= 1), "{eight:?}");
        // Three recordings of a run have a game each as it is.
        assert_eq!(pieces(&[70_000, 80_000, 66_000], 3), [whole(0), whole(1), whole(2)]);
        // Logos before a reset, then the run.
        assert_eq!(pieces(&[500, 100_000], 2), [whole(0), part(1, 1, 52_633), part(1, 52_633, 100_001)]);
        // Nothing is shared by one game, and nothing short is.
        assert_eq!(pieces(&[216_000], 1), [whole(0)]);
        assert_eq!(pieces(&[7_000], 3), [whole(0)]);
        assert_eq!(pieces(&[7_200], 3), [part(0, 1, 3_601), part(0, 3_601, 7_201)]);
        assert_eq!(pieces(&[0], 3), [whole(0)]);
        // A chapter: only the recordings it is in, and of those only its frames.
        assert_eq!(of(&[500, 100_000, 9_000], 3, Some((601, 4_000))), [part(1, 101, 3_501)]);
        assert_eq!(of(&[500, 100_000, 9_000], 3, Some((100_001, 101_000))), [part(1, 99_501, 100_001), part(2, 1, 501)]);
        assert_eq!(of(&[500, 100_000], 3, Some((1, 500))), [whole(0)]);
        assert_eq!(of(&[0, 500, 0, 9_000], 3, Some((1, 500))), [whole(1)]);
        assert_eq!(of(&[90_000], 3, Some((30_001, 60_000))), [part(0, 30_001, 41_071), part(0, 41_071, 51_034), part(0, 51_034, 60_001)]);
        // With its moments stored each game starts at its piece, so they are equal and can be shorter.
        let stored = |recording, first, end| Piece { stored: true, ..part(recording, first, end) };
        assert_eq!(with(&[true], &[216_000], 3, None), [stored(0, 1, 72_001), stored(0, 72_001, 144_001), stored(0, 144_001, 216_001)]);
        assert_eq!(with(&[true], &[90_000], 3, Some((30_001, 36_000))), [stored(0, 30_001, 32_001), stored(0, 32_001, 34_001), stored(0, 34_001, 36_001)]);
        assert_eq!(with(&[true], &[90_000], 8, Some((30_001, 33_700))), [stored(0, 30_001, 31_851), stored(0, 31_851, 33_701)]);
        assert_eq!(with(&[true], &[90_000], 8, Some((30_001, 33_000))), [stored(0, 30_001, 33_001)]);
        assert_eq!(with(&[false, true], &[3_000, 6_000], 3, None), [whole(0), stored(1, 1, 3_001), stored(1, 3_001, 6_001)]);
    }

    fn job(name: &str) -> Job {
        Job { path: name.into(), trusted: true, _temp: None, watched: true }
    }

    fn running(id: u64, name: &str) -> Running {
        let ended = String::new();
        Running { id, job: job(name), slot: id as usize, game: None, stopping: false, ended, corrected: false }
    }

    #[test]
    fn what_is_watched_goes_first() {
        let data = tempfile::tempdir().unwrap();
        let mut preparer = Preparer::default();
        preparer.later("old".into());
        preparer.running = vec![running(1, "other"), running(2, "b")];
        preparer.now(vec![job("a"), job("b"), job("c")]);
        assert_eq!(preparer.waiting, [job("a"), job("c"), job("old"), job("other")]);
        assert_eq!(preparer.running.iter().map(|r| r.stopping).collect::<Vec<_>>(), [true, false]);
        // It was stopped, so nothing is known about it.
        preparer.exited(1, data.path());
        assert!(preparer.exact.is_empty());
        assert_eq!(preparer.status(2, "mismatch", String::new()), Some("b".into()));
        preparer.status(2, "ended", "Verified".into());
        preparer.exited(2, data.path());
        assert_eq!(preparer.exact.get(Path::new("b")), Some(&true));
        preparer.forget(Path::new("a"));
        assert!(!preparer.waiting.contains(&job("a")));
    }

    #[test]
    fn imported_recordings_are_queued_without_trust() {
        let data = tempfile::tempdir().unwrap();
        let temp = tempfile::tempdir().unwrap();
        let folder = temp.path().to_owned();
        let recording = |frames: usize| {
            let meta = pc_replays::PcMeta { game: podrace_proto::PC_JP_1_0.into(), ..Default::default() };
            let path = pc_replays::create(&folder, &meta, &[], &Default::default()).unwrap();
            pc_replays::tests::append_frames_chunk(&path, 1, &vec![(0, 0); frames], &[]);
            path
        };
        let paths = vec![recording(601), recording(600), recording(700)];
        let mut preparer = Preparer::default();
        preparer.imported_run(data.path(), temp, paths.clone());
        let queued: Vec<_> = preparer.waiting.iter().map(|job| (job.path.clone(), job.trusted)).collect();
        assert_eq!(queued, [(paths[0].clone(), false), (paths[2].clone(), false)]);
        // The files stay until the last of them has been played.
        preparer.waiting.pop_front();
        assert!(paths[2].exists());
        preparer.waiting.clear();
        assert!(!folder.exists());
    }

    #[test]
    fn what_someone_may_open_next_waits_for_everything_else() {
        let mut preparer = Preparer::default();
        preparer.later("new".into());
        preparer.begun.insert("ready".into());
        preparer.ahead(vec![job("best"), job("ready"), job("new"), job("second")]);
        preparer.ahead(vec![job("best")]);
        preparer.later("newer".into());
        assert_eq!(preparer.waiting, [job("newer"), job("new"), job("best"), job("second")]);
    }

    #[test]
    fn two_hours_of_runs_are_prepared_ahead() {
        const MINUTE: u32 = 60 * 60;
        let run = |name: &str, minutes: u32| {
            let meta = pc_replays::PcMeta { game: podrace_proto::PC_JP_1_0.into(), ..Default::default() };
            let format_version = pc_replays::FORMAT_VERSION;
            pc_replays::PcReplay { path: name.into(), meta, frames: minutes * MINUTE, format_version, ..Default::default() }
        };
        let mut resets = run("first", 30);
        resets.parts = [("first", 600), ("second", 601)].map(|(path, frames)| pc_replays::Part { path: path.into(), frames }).into();
        let runs = [run("best", 90), run("short", 1), resets, run("third", 20), run("too much", 20)];
        assert_eq!(worth_preparing_ahead(runs.iter()), ["best", "second"].map(PathBuf::from));
        assert_eq!(worth_preparing_ahead(runs[3..].iter()), ["third", "too much"].map(PathBuf::from));
        let unknown = pc_replays::PcReplay { format_version: u16::MAX, ..run("from the future", 30) };
        assert!(worth_preparing_ahead([unknown].iter()).is_empty());
    }

    #[test]
    fn a_failed_start_is_not_tried_again() {
        let mut preparer = Preparer { running: vec![running(1, "a")], ..Default::default() };
        preparer.started(1, Err("no".into()));
        preparer.now(vec![job("a")]);
        assert!(!preparer.has_room());
    }

    #[test]
    fn one_that_failed_before_anyone_watched_is_tried_again() {
        let mut preparer = Preparer { running: vec![running(1, "a")], ..Default::default() };
        preparer.running[0].job.watched = false;
        preparer.started(1, Err("a mod is missing".into()));
        assert!(!preparer.has_room());
        preparer.now(vec![job("a")]);
        assert!(preparer.has_room());
    }

    #[test]
    fn the_oldest_moments_go_first() {
        let dir = tempfile::tempdir().unwrap();
        let name = |i: u32| dir.path().join(format!("{i}.{EXTENSION}"));
        for i in 0..4 {
            fs::write(name(i), [0; 100]).unwrap();
            let file = File::options().append(true).open(name(i)).unwrap();
            file.set_modified(SystemTime::UNIX_EPOCH + Duration::from_secs(1000 - u64::from(i))).unwrap();
        }
        fs::write(dir.path().join("notes.txt"), [0; 900]).unwrap();
        prune(dir.path(), 250 / UNPACKED);
        assert_eq!([0, 1, 2, 3].map(|i| name(i).exists()), [true, true, false, false]);
        assert!(dir.path().join("notes.txt").exists());
    }

    /// One that hasn't been packed counts as it will be then.
    #[test]
    fn a_run_that_was_just_played_keeps_all_of_its_moments() {
        let dir = tempfile::tempdir().unwrap();
        let name = |i: u32, extension| dir.path().join(format!("{i}.{extension}"));
        let file = |path: PathBuf, size: usize, age: u64| {
            fs::write(&path, vec![0; size]).unwrap();
            let file = File::options().append(true).open(&path).unwrap();
            file.set_modified(SystemTime::UNIX_EPOCH + Duration::from_secs(1000 - age)).unwrap();
            path
        };
        let new = [0, 1].map(|i| file(name(i, EXTENSION), 100 * UNPACKED as usize, u64::from(i)));
        let packed = [file(name(2, jump_pack::EXTENSION), 100, 2), file(name(3, jump_pack::EXTENSION), 100, 3)];
        prune(dir.path(), 300);
        assert_eq!([&new[0], &new[1], &packed[0], &packed[1]].map(|path| path.exists()), [true, true, true, false]);
    }

    #[test]
    fn what_was_kept_is_packed_while_nobody_watches() {
        let data = tempfile::tempdir().unwrap();
        let game = tempfile::tempdir().unwrap();
        let wake: Arc<dyn Fn() + Send + Sync> = Arc::new(|| {});
        let moments = data.path().join("one").with_extension(EXTENSION);
        // As the app does.
        let pack = |preparer: &mut Preparer, quiet| {
            let places = (quiet && preparer.may_pack()).then_some((data.path(), game.path()));
            preparer.pack(places, quiet, &wake)
        };
        fs::copy(jump_pack::tests::make(game.path(), 4), &moments).unwrap();
        let other = moments.with_file_name("other").with_extension(EXTENSION);
        let damaged = fs::read(&moments).unwrap();
        fs::write(&other, [&damaged[..damaged.len() / 2], &[7; 64], &damaged[damaged.len() / 2 + 64..]].concat()).unwrap();
        fs::write(moments.with_file_name(".packing-old.part"), [0; 9]).unwrap();

        let mut preparer = Preparer { running: (0..8).map(|id| running(id, "busy")).collect(), ..Default::default() };
        assert_eq!(pack(&mut preparer, true), None);
        assert!(preparer.packing.is_none());
        preparer.running.clear();
        // Nor while something is being deleted.
        preparer.forget(Path::new("deleted"));
        assert_eq!(pack(&mut preparer, true), None);
        assert!(preparer.packing.is_none() && !preparer.idle());
        preparer.packs_from = Some(Instant::now());
        // Someone opens a run, so it stops. Afterwards it starts again.
        assert_eq!(pack(&mut preparer, true), None);
        assert!(preparer.packing.is_some());
        assert_eq!(pack(&mut preparer, false), None);
        assert!(preparer.packing.is_none() && moments.exists());
        let (mut said, began) = (Vec::new(), Instant::now());
        while !preparer.idle() {
            assert!(began.elapsed().as_secs() < 60);
            said.extend(pack(&mut preparer, true));
            std::thread::sleep(Duration::from_millis(5));
        }
        assert!(!moments.with_file_name(".packing-old.part").exists());
        // The damaged one stays as it was.
        assert_eq!(said.len(), 1, "{said:?}");
        let packed = jump_pack::packed_path(&moments);
        assert!(complete(&packed) && !moments.exists() && other.exists() && !jump_pack::packed_path(&other).exists());
        assert!(jump_pack::ready(&moments, game.path()));
    }

    #[test]
    fn only_a_finished_file_is_complete() {
        let file = tempfile::NamedTempFile::new().unwrap();
        let mut head = [0; 64];
        head[..8].copy_from_slice(b"PODRSEEK");
        fs::write(file.path(), head).unwrap();
        assert!(!complete(file.path()));
        head[32] = 4; // It ends after four times 16 bytes.
        head[36] = 1;
        fs::write(file.path(), head).unwrap();
        assert!(complete(file.path()));
        fs::write(file.path(), &head[..60]).unwrap();
        assert!(!complete(file.path()));
        fs::write(file.path(), &head[..38]).unwrap();
        assert!(!complete(file.path()));
    }
}
