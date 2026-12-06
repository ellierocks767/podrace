//! Saved runs, played back like Slippi replays. Each run Podrace starts with "Save replays" on gets
//! a folder in the data dir's Replays: the run's final pads (run.pads, ORCA_LINK_RECORD), the game
//! RAM it is split by (run.watch, ORCA_LINK_WATCH), what it was (run.json) and the Gecko codes it
//! ran with (codes.ini). The split follows the LSW1 autosplitter (ellierocks/autosplitters, lsw1):
//! an attempt starts on New Game, or on loading a save, and ends back on the title screen; inside
//! one, each chapter runs from loading its first level to leaving it, and is complete once the
//! game raises its level-complete status outside the podrace lap doors.

use std::fs::{self, File};
use std::io::{self, Read, Seek, SeekFrom, Write};
use std::path::{Path, PathBuf};

use serde::{Deserialize, Serialize};
use zip::{CompressionMethod, ZipArchive, ZipWriter, write::SimpleFileOptions};

pub const PADS: &str = "run.pads";
pub const WATCH: &str = "run.watch";
pub const META: &str = "run.json";
pub const CODES: &str = "codes.ini";
const MANIFEST: &str = "manifest.json";
const EXTENSION: &str = "podrace";
const FORMAT_VERSION: u32 = 1;

#[derive(Serialize, Deserialize)]
struct Manifest {
    format: u32,
    last_frame: u32,
}

/// The RAM a run's watch log keeps, in the order the bytes are written: status (u8), gamestate
/// (i32), level (i32), new game (u32), cutscene (u8) and the last door's name (16 bytes). The
/// addresses are the autosplitter's.
pub const WATCH_SPEC: &str = "802E1CB8:1,804093B0:4,804093AC:4,80409118:4,801BB45D:1,801DC964:16";
const WATCH_BYTES: usize = 1 + 4 + 4 + 4 + 1 + 16;

/// The game runs at 60 frames a second (NTSC).
pub const FPS: u32 = 60;

/// `gamestate` and `level` on the title screen.
const TITLE: i32 = 124;

/// Story chapters as level-table index ranges, each from its intro to its status level.
const CHAPTERS: &[(i32, i32, &str)] = &[
    (0, 6, "Negotiations"),
    (7, 13, "Invasion of Naboo"),
    (14, 22, "Escape from Naboo"),
    (23, 32, "Mos Espa Podrace"),
    (33, 43, "Retake Theed Palace"),
    (44, 50, "Darth Maul"),
    (52, 61, "Discovery on Kamino"),
    (62, 71, "Droid Factory"),
    (72, 75, "Jedi Battle"),
    (76, 78, "Gunship Cavalry"),
    (79, 83, "Count Dooku"),
    (86, 87, "Battle over Coruscant"),
    (88, 97, "Chancellor in Peril"),
    (98, 99, "General Grievous"),
    (100, 104, "Defense of Kashyyyk"),
    (105, 110, "Ruin of the Jedi"),
    (111, 115, "Darth Vader"),
    (119, 122, "Bonus"),
];

/// Podrace lap doors: crossing one briefly raises `status` too, so a rise while the door reads
/// one of these, or just cleared from one, isn't the chapter ending.
const PODRACE_DOORS: &[&[u8]] = &[b"door_A", b"door_B"];

fn chapter_of(level: i32) -> Option<usize> {
    CHAPTERS
        .iter()
        .position(|&(first, last, _)| (first..=last).contains(&level))
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Watched {
    pub status: u8,
    pub gamestate: i32,
    pub level: i32,
    pub new_game: u32,
    pub cutscene: u8,
    pub door: [u8; 16],
}

impl Watched {
    fn from_bytes(b: &[u8]) -> Option<Watched> {
        if b.len() != WATCH_BYTES {
            return None;
        }
        let word = |at: usize| u32::from_be_bytes(b[at..at + 4].try_into().unwrap());
        Some(Watched {
            status: b[0],
            gamestate: word(1) as i32,
            level: word(5) as i32,
            new_game: word(9),
            cutscene: b[13],
            door: b[14..30].try_into().unwrap(),
        })
    }

    fn door(&self) -> &[u8] {
        let end = self.door.iter().position(|&b| b == 0).unwrap_or(16);
        &self.door[..end]
    }

    fn door_in(&self, set: &[&[u8]]) -> bool {
        set.contains(&self.door())
    }
}

/// The watch log: the watched RAM on each frame it changed, in frame order.
pub fn parse_watch(text: &str) -> Vec<(u32, Watched)> {
    let mut lines = text.lines();
    if lines.next().and_then(|l| l.strip_prefix("# ")) != Some(WATCH_SPEC) {
        return Vec::new();
    }
    lines
        .filter_map(|line| {
            let (frame, hex) = line.split_once(' ')?;
            let frame = frame.parse().ok()?;
            if hex.len() != WATCH_BYTES * 2 || !hex.is_ascii() {
                return None;
            }
            let bytes = (0..WATCH_BYTES)
                .map(|i| u8::from_str_radix(&hex[i * 2..i * 2 + 2], 16).ok())
                .collect::<Option<Vec<u8>>>()?;
            Some((frame, Watched::from_bytes(&bytes)?))
        })
        .collect()
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Chapter {
    pub name: &'static str,
    pub start: u32,
    pub end: u32,
    /// The frame the game raised its level-complete status, if it did.
    pub completed: Option<u32>,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Began {
    NewGame,
    /// A saved game loaded (or the run started mid-game).
    Save,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Attempt {
    pub began: Began,
    pub start: u32,
    pub end: u32,
    pub chapters: Vec<Chapter>,
}

/// Splits a run into attempts and their chapters. `last` is the run's last frame.
pub fn split(samples: &[(u32, Watched)], last: u32) -> Vec<Attempt> {
    let mut attempts: Vec<Attempt> = Vec::new();
    let mut open: Option<Attempt> = None;
    let mut chapter: Option<(usize, Chapter)> = None;
    let close_chapter = |open: &mut Option<Attempt>, chapter: &mut Option<(usize, Chapter)>, at| {
        if let (Some(attempt), Some((_, mut c))) = (open.as_mut(), chapter.take()) {
            c.end = at;
            attempt.chapters.push(c);
        }
    };
    let close = |attempts: &mut Vec<Attempt>,
                 open: &mut Option<Attempt>,
                 chapter: &mut Option<(usize, Chapter)>,
                 at| {
        close_chapter(open, chapter, at);
        if let Some(mut attempt) = open.take() {
            attempt.end = at;
            attempts.push(attempt);
        }
    };
    let mut old = Watched {
        gamestate: -1,
        level: -1,
        ..Watched::default()
    };
    for &(frame, cur) in samples {
        // Back to the title ends the attempt, as it resets the timer; so does the reset hotkey,
        // which reboots the game (every value reads -1) without the title being requested.
        let title = cur.gamestate == TITLE && old.gamestate != TITLE;
        let reset = cur.level == -1 && old.level != -1;
        if open.is_some() && (title || reset) {
            close(&mut attempts, &mut open, &mut chapter, frame);
        }
        if old.new_game == 0 && cur.new_game != 0 {
            close(&mut attempts, &mut open, &mut chapter, frame);
            open = Some(Attempt {
                began: Began::NewGame,
                start: frame,
                end: frame,
                chapters: Vec::new(),
            });
        } else if open.is_none() && cur.level >= 0 && cur.level != TITLE && cur.level != old.level {
            open = Some(Attempt {
                began: Began::Save,
                start: frame,
                end: frame,
                chapters: Vec::new(),
            });
        }
        if open.is_some() {
            let now = chapter_of(cur.level);
            if now != chapter.as_ref().map(|(i, _)| *i) {
                close_chapter(&mut open, &mut chapter, frame);
                if let Some(i) = now {
                    chapter = Some((
                        i,
                        Chapter {
                            name: CHAPTERS[i].2,
                            start: frame,
                            end: frame,
                            completed: None,
                        },
                    ));
                }
            }
            let lap_door =
                cur.door_in(PODRACE_DOORS) || (old.door_in(PODRACE_DOORS) && cur.door().is_empty());
            if old.status == 0 && cur.status == 1 && !lap_door {
                if let Some((_, c)) = &mut chapter {
                    c.completed.get_or_insert(frame);
                }
            }
        }
        old = cur;
    }
    close(&mut attempts, &mut open, &mut chapter, last);
    attempts
}

/// What run.json keeps about a run.
#[derive(Clone, Debug, Default, Serialize, Deserialize)]
#[serde(default)]
pub struct Meta {
    pub version: String,
    /// When the run started, in seconds since 1970 (UTC).
    pub started: u64,
    pub room: String,
    /// This player's port, from 0.
    pub seat: u8,
    pub me: String,
    pub partner: String,
    pub revision: Option<u8>,
    pub codes: bool,
    /// A solo run (Play solo): no partner or room.
    pub solo: bool,
}

pub struct Replay {
    pub path: PathBuf,
    pub meta: Meta,
    /// The run's last frame.
    pub last: u32,
    pub attempts: Vec<Attempt>,
}

impl Replay {
    pub fn folder(&self) -> &Path {
        if self.path.is_dir() {
            &self.path
        } else {
            self.path.parent().unwrap_or(&self.path)
        }
    }
}

pub struct PlaybackFiles {
    pub pads: PathBuf,
    pub codes: Option<PathBuf>,
    // Keep extracted inputs alive until the emulator process has exited.
    _temp: Option<tempfile::TempDir>,
}

impl PlaybackFiles {
    pub fn open(path: &Path) -> io::Result<Self> {
        let temp = if path.is_dir() {
            None
        } else {
            let temp = tempfile::tempdir()?;
            let mut archive = ZipArchive::new(File::open(path)?)?;
            io::copy(
                &mut archive.by_name(PADS)?,
                &mut File::create(temp.path().join(PADS))?,
            )?;
            if archive.index_for_name(CODES).is_some() {
                io::copy(
                    &mut archive.by_name(CODES)?,
                    &mut File::create(temp.path().join(CODES))?,
                )?;
            }
            Some(temp)
        };
        let dir = temp.as_ref().map_or(path, |temp| temp.path());
        let codes = dir.join(CODES);
        Ok(Self {
            pads: dir.join(PADS),
            codes: codes.is_file().then_some(codes),
            _temp: temp,
        })
    }
}

pub fn root(data: &Path) -> PathBuf {
    data.join("Replays")
}

/// The run's last recorded frame: the first field of the pads file's last line.
fn last_frame(pads: &Path) -> Option<u32> {
    let mut file = std::fs::File::open(pads).ok()?;
    let len = file.metadata().ok()?.len();
    let tail = len.min(512);
    file.seek(SeekFrom::Start(len - tail)).ok()?;
    let mut text = String::new();
    file.read_to_string(&mut text).ok()?;
    let line = text.lines().rev().find(|l| !l.trim().is_empty())?;
    line.split_whitespace().next()?.parse().ok()
}

pub fn load(path: &Path) -> Option<Replay> {
    let (last, meta, watch) = if path.is_dir() {
        (
            last_frame(&path.join(PADS))?,
            fs::read_to_string(path.join(META)).ok(),
            fs::read_to_string(path.join(WATCH)).ok(),
        )
    } else {
        if path.extension()?.to_str()? != EXTENSION {
            return None;
        }
        let mut archive = ZipArchive::new(File::open(path).ok()?).ok()?;
        let manifest: Manifest = serde_json::from_reader(archive.by_name(MANIFEST).ok()?).ok()?;
        if manifest.format != FORMAT_VERSION || archive.index_for_name(PADS).is_none() {
            return None;
        }
        let mut read = |name| {
            let mut data = String::new();
            archive.by_name(name).ok()?.read_to_string(&mut data).ok()?;
            Some(data)
        };
        (manifest.last_frame, read(META), read(WATCH))
    };
    let meta = meta
        .and_then(|text| serde_json::from_str(&text).ok())
        .unwrap_or_default();
    let mut samples = watch.map(|text| parse_watch(&text)).unwrap_or_default();
    samples.retain(|(frame, _)| *frame <= last);
    samples.sort_by_key(|(frame, _)| *frame);
    Some(Replay {
        path: path.to_path_buf(),
        meta,
        last,
        attempts: split(&samples, last),
    })
}

/// Every replay saved, newest first.
pub fn list(root: &Path) -> Vec<Replay> {
    let Ok(entries) = std::fs::read_dir(root) else {
        return Vec::new();
    };
    let mut replays: Vec<Replay> = entries
        .filter_map(Result::ok)
        .filter_map(|e| load(&e.path()))
        .collect();
    replays.sort_by(|a, b| {
        (b.meta.started, b.path.file_stem()).cmp(&(a.meta.started, a.path.file_stem()))
    });
    replays
}

/// A new replay's folder, named for the time (UTC) it started.
pub fn create(root: &Path, meta: &Meta, codes: Option<&Path>) -> std::io::Result<PathBuf> {
    let (y, mo, d, h, mi, s) = civil(meta.started);
    let name = format!("{y:04}-{mo:02}-{d:02}_{h:02}{mi:02}{s:02}");
    let mut dir = root.join(&name);
    let mut n = 2;
    while dir.exists() || dir.with_extension(EXTENSION).exists() {
        dir = root.join(format!("{name}-{n}"));
        n += 1;
    }
    std::fs::create_dir_all(&dir)?;
    std::fs::write(
        dir.join(META),
        serde_json::to_string_pretty(meta).unwrap_or_default(),
    )?;
    if let Some(codes) = codes {
        std::fs::copy(codes, dir.join(CODES))?;
    }
    Ok(dir)
}

/// Finalize after the recorder exits. Keep the original files if writing the archive fails.
pub fn finish(dir: &Path) -> io::Result<()> {
    let Some(last_frame) = last_frame(&dir.join(PADS)).filter(|&last| last >= FPS) else {
        return fs::remove_dir_all(dir);
    };
    let mut temp = tempfile::NamedTempFile::new_in(dir.parent().unwrap_or(dir))?;
    let mut zip = ZipWriter::new(temp.as_file_mut());
    let options = SimpleFileOptions::default().compression_method(CompressionMethod::Deflated);
    zip.start_file(MANIFEST, options)?;
    zip.write_all(&serde_json::to_vec(&Manifest {
        format: FORMAT_VERSION,
        last_frame,
    })?)?;
    for name in [PADS, META, WATCH, CODES] {
        let mut file = match File::open(dir.join(name)) {
            Ok(file) => file,
            Err(error)
                if matches!(name, WATCH | CODES) && error.kind() == io::ErrorKind::NotFound =>
            {
                continue;
            }
            Err(error) => return Err(error),
        };
        zip.start_file(name, options)?;
        io::copy(&mut file, &mut zip)?;
    }
    zip.finish()?.sync_all()?;
    temp.persist_noclobber(dir.with_extension(EXTENSION))?;
    fs::remove_dir_all(dir)
}

pub fn delete(path: &Path) -> io::Result<()> {
    if path.is_dir() {
        fs::remove_dir_all(path)
    } else {
        fs::remove_file(path)
    }
}

pub fn now() -> u64 {
    std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .map(|d| d.as_secs())
        .unwrap_or(0)
}

/// Seconds since 1970 as a UTC date and time (Howard Hinnant's civil_from_days).
pub fn civil(secs: u64) -> (i64, u32, u32, u32, u32, u32) {
    let days = (secs / 86_400) as i64;
    let rem = secs % 86_400;
    let z = days + 719_468;
    let era = z.div_euclid(146_097);
    let doe = z.rem_euclid(146_097);
    let yoe = (doe - doe / 1460 + doe / 36_524 - doe / 146_096) / 365;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let d = (doy - (153 * mp + 2) / 5 + 1) as u32;
    let m = if mp < 10 { mp + 3 } else { mp - 9 } as u32;
    let y = yoe + era * 400 + i64::from(m <= 2);
    (
        y,
        m,
        d,
        (rem / 3600) as u32,
        (rem / 60 % 60) as u32,
        (rem % 60) as u32,
    )
}

/// "5 Dec 2026, 14:03 UTC".
pub fn date(secs: u64) -> String {
    const MONTHS: [&str; 12] = [
        "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec",
    ];
    let (y, m, d, h, mi, _) = civil(secs);
    format!("{d} {} {y}, {h:02}:{mi:02} UTC", MONTHS[(m - 1) as usize])
}

/// Frames as "1:02:03" or "2:03".
pub fn duration(frames: u32) -> String {
    let secs = frames / FPS;
    let (h, m, s) = (secs / 3600, secs / 60 % 60, secs % 60);
    if h > 0 {
        format!("{h}:{m:02}:{s:02}")
    } else {
        format!("{m}:{s:02}")
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn w(status: u8, gamestate: i32, level: i32, new_game: u32, door: &str) -> Watched {
        let mut d = [0u8; 16];
        d[..door.len()].copy_from_slice(door.as_bytes());
        Watched {
            status,
            gamestate,
            level,
            new_game,
            cutscene: 0,
            door: d,
        }
    }

    #[test]
    fn civil_dates() {
        assert_eq!(civil(0), (1970, 1, 1, 0, 0, 0));
        assert_eq!(civil(1_796_481_845), (2026, 12, 5, 14, 44, 5));
        assert_eq!(civil(951_782_400), (2000, 2, 29, 0, 0, 0));
    }

    #[test]
    fn parses_a_watch_log() {
        let text = "# 802E1CB8:1,804093B0:4,804093AC:4,80409118:4,801BB45D:1,801DC964:16\n\
                    0 00ffffffffffffffff000000000000000000000000000000000000000000\n\
                    719 00ffffffff0000007c000000000000000000000000000000000000000000\n\
                    900 000000007b0000007c00000001000000000000000000000000000000000000\n";
        let samples = parse_watch(text);
        assert_eq!(samples.len(), 2);
        assert_eq!(samples[1].0, 719);
        assert_eq!(samples[1].1.level, TITLE);
        assert_eq!(samples[1].1.gamestate, -1);
        assert!(parse_watch("# other\n0 00\n").is_empty());
    }

    #[test]
    fn splits_new_game_and_chapters() {
        let samples = vec![
            (0, w(0, -1, -1, 0, "")),
            (700, w(0, -1, TITLE, 0, "")),
            // New Game, to the diner (123).
            (1000, w(0, 123, TITLE, 1, "")),
            (1100, w(0, -1, 123, 1, "")),
            (1500, w(0, -1, 123, 0, "")),
            // Negotiations: two rooms, a level-complete status.
            (2000, w(0, 0, 0, 0, "")),
            (2600, w(0, -1, 1, 0, "door_1")),
            (5000, w(1, -1, 1, 0, "door_1")),
            (5100, w(0, -1, 6, 0, "")),
            (5400, w(0, -1, 123, 0, "")),
            // The podrace: lap doors raise status, then a quit to the diner.
            (6000, w(0, -1, 23, 0, "")),
            (6500, w(1, -1, 24, 0, "door_B")),
            (6510, w(1, -1, 24, 0, "")),
            (6600, w(0, -1, 24, 0, "")),
            (7000, w(0, -1, 123, 0, "")),
            // Back to the title, then a save loaded.
            (8000, w(0, TITLE, 123, 0, "")),
            (8100, w(0, -1, TITLE, 0, "")),
            (9000, w(0, -1, 44, 0, "")),
            // The reset hotkey: the game reboots to the title.
            (9200, w(0, -1, -1, 0, "")),
            (9900, w(0, -1, TITLE, 0, "")),
        ];
        let attempts = split(&samples, 10_000);
        assert_eq!(attempts.len(), 2);
        let a = &attempts[0];
        assert_eq!((a.began, a.start, a.end), (Began::NewGame, 1000, 8000));
        assert_eq!(a.chapters.len(), 2);
        assert_eq!(
            a.chapters[0],
            Chapter {
                name: "Negotiations",
                start: 2000,
                end: 5400,
                completed: Some(5000),
            }
        );
        assert_eq!(a.chapters[1].name, "Mos Espa Podrace");
        assert_eq!(a.chapters[1].completed, None);
        let b = &attempts[1];
        assert_eq!((b.began, b.start, b.end), (Began::Save, 9000, 9200));
        assert_eq!(b.chapters.len(), 1);
        assert_eq!(
            (b.chapters[0].name, b.chapters[0].end),
            ("Darth Maul", 9200)
        );
    }

    #[test]
    fn reads_the_last_frame() {
        let dir = std::env::temp_dir().join(format!("podrace-replay-test-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let pads = dir.join(PADS);
        let line = |f: u32| {
            format!(
                "{f} 0000ffffffff0010 0000000000000000 0000000000000000 0000000000000000 0000000000000000\n"
            )
        };
        std::fs::write(&pads, (0..3632).map(line).collect::<String>()).unwrap();
        assert_eq!(last_frame(&pads), Some(3631));
        std::fs::remove_dir_all(&dir).unwrap();
    }

    #[test]
    fn finalized_replay_keeps_playback_inputs_and_chapters() {
        let root = tempfile::tempdir().unwrap();
        let meta = Meta {
            solo: true,
            codes: true,
            ..Meta::default()
        };
        let codes = root.path().join(CODES);
        fs::write(&codes, "[Gecko]\n").unwrap();
        let dir = create(root.path(), &meta, Some(&codes)).unwrap();
        let pads: String = (0..120)
            .map(|frame| format!("{frame} 0000ffffffff0010 0000000000000000 0000000000000000 0000000000000000 0000000000000000\n"))
            .collect();
        fs::write(dir.join(PADS), &pads).unwrap();
        fs::write(
            dir.join(WATCH),
            format!(
                "# {WATCH_SPEC}\n60 00ffffffff00000000000000000000000000000000000000000000000000\n"
            ),
        )
        .unwrap();

        let legacy = load(&dir).unwrap();
        assert_eq!(legacy.attempts.len(), 1);
        finish(&dir).unwrap();

        let path = dir.with_extension(EXTENSION);
        assert!(!dir.exists());
        assert!(path.metadata().unwrap().len() < pads.len() as u64);
        let archive = list(root.path()).pop().unwrap();
        assert_eq!(archive.path, path);
        assert_eq!(archive.last, 119);
        assert_eq!(archive.attempts, legacy.attempts);
        assert!(archive.meta.solo && archive.meta.codes);

        let files = PlaybackFiles::open(&path).unwrap();
        assert_eq!(fs::read_to_string(&files.pads).unwrap(), pads);
        assert_eq!(
            fs::read_to_string(files.codes.as_ref().unwrap()).unwrap(),
            "[Gecko]\n"
        );
        let extracted = files.pads.clone();
        drop(files);
        assert!(!extracted.exists());
    }

    #[test]
    fn durations() {
        assert_eq!(duration(60 * 125), "2:05");
        assert_eq!(duration(60 * 3723), "1:02:03");
    }
}
