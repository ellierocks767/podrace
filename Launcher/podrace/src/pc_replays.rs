// SPDX-License-Identifier: GPL-2.0-or-later
//! Saved PC replays, solo and co-op, stored as single self-contained `.podrace-pc` files under
//! `<data>/Replays/PC`.
//!
//! `docs/pc-replay-format.md` is the format's specification, and `Launcher/pc/replay-format.h` the
//! game's side of it. This file writes the header, META, SAVES and MODS before the game
//! starts, `podrace-pc.dll` appends the rest while it runs, and either can read the whole file. The magic
//! differs from GameCube's `PODR` (`replays.rs`), so neither kind can be opened as the other.

use std::collections::{BTreeMap, HashSet};
use std::fmt;
use std::fs::{self, File};
use std::io::{self, BufReader, Read, Write};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicUsize, Ordering};

use serde::{Deserialize, Serialize};
use sha2::{Digest, Sha256};

use crate::mods::{self, Used};
use crate::{pc, pc_saves, replays};

pub const EXTENSION: &str = "podrace-pc";
pub const FPS: u32 = replays::FPS;

pub const MAGIC: &[u8; 4] = b"PODP";
const GAMECUBE_MAGIC: &[u8; 4] = b"PODR";
/// What this Podrace records: every chunk ends in a checksum, and the game's own state is in the
/// file. Versions 1 to 3 still play. Rises only when the framing changes, never for a new chunk.
pub const FORMAT_VERSION: u16 = 4;
/// Version 2 of a run whose games desynced. From version 4 the DESYNC chunks alone say so.
const FORMAT_DESYNCED: u16 = 3;
const FORMAT_CHECKSUMS: u16 = 4;
const HEADER_SIZE: u64 = 8;
const CHUNK_HEADER_SIZE: u64 = 5;
const CHECKSUM_SIZE: u64 = 4;
const FOOTER_MAGIC: &[u8; 4] = b"ENDP";

pub const TAG_META: u8 = 0x01;
pub const TAG_SAVES: u8 = 0x02;
pub const TAG_FRAMES: u8 = 0x03;
pub const TAG_FOOTER: u8 = 0x04;
pub const TAG_DESYNC: u8 = 0x05;
pub const TAG_SUMMARY: u8 = 0x08;
pub const TAG_EVENT: u8 = 0x09;
pub const TAG_MODS: u8 = 0x0a;
pub const TAG_ROOMS: u8 = 0x0b;
pub const TAG_END_SAVES: u8 = 0x0c;
const DESYNC_FOUND: u32 = 1;
const DESYNC_REPAIRED: u32 = 2;
const DESYNC_GAVE_UP: u32 = 3;
const EVENT_LOAD: u32 = 1;
const SUMMARY_BYTES: usize = 80;

/// The first `LINK_COMPAT` whose PC replays play the same in this version. Raising `LINK_COMPAT`
/// for a GameCube-only change does not invalidate PC recordings; raise this only when PC
/// simulation changes.
pub const FIRST_PLAYABLE_COMPAT: u32 = 94;

fn readable(format_version: u16) -> bool {
    (1..=FORMAT_VERSION).contains(&format_version)
}

fn yes() -> bool {
    true
}

/// Metadata stored inside a PC replay file.
#[derive(Clone, Debug, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(default)]
pub struct PcMeta {
    /// Game identifier (`podrace_proto::PC_JP_1_0`).
    pub game: String,
    /// Podrace launcher version when recorded.
    pub version: String,
    /// The commit that build came from. Empty for a build made by hand.
    pub commit: String,
    /// `podrace_proto::LINK_COMPAT` when recorded.
    pub link_compat: Option<u32>,
    /// When the run started, in seconds since 1970 (UTC).
    pub started: u64,
    pub room: String,
    /// This player's seat (0 = host / P1, 1 = guest / P2).
    pub seat: u8,
    pub me: String,
    pub partner: String,
    pub solo: bool,
    /// The settings that change what the game does, the same for both players in a room. The game's
    /// own options are in SAVES, and mods in MODS. `baby_menu` is that mod, for a Podrace from before
    /// there was a list of them.
    pub baby_menu: bool,
    #[serde(default = "yes")]
    pub all_effects: bool,
    /// Requested input delay (0 = adaptive, 1..=6 = fixed).
    pub delay: u8,
    /// SHA-256 of the executable that recorded this run.
    pub exe_sha256: String,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum Compatibility {
    Compatible,
    DifferentVersion {
        recorded_version: String,
        recorded_compat: Option<u32>,
        current_compat: u32,
    },
    UnsupportedGame(String),
    UnsupportedFormat(u16),
}

impl Compatibility {
    pub fn is_compatible(&self) -> bool {
        matches!(self, Self::Compatible)
    }

    pub fn message(&self) -> Option<String> {
        match self {
            Self::Compatible => None,
            Self::UnsupportedFormat(v) => Some(format!(
                "Made by a newer Podrace PC replay format (v{v}). Update Podrace to watch it."
            )),
            Self::UnsupportedGame(game) => Some(format!(
                "Made for a different PC game build ({game}) than Japanese 1.0."
            )),
            Self::DifferentVersion {
                recorded_version,
                recorded_compat: Some(old),
                current_compat,
            } => {
                let ver = if recorded_version.is_empty() {
                    "another version".to_string()
                } else {
                    format!("Podrace {recorded_version}")
                };
                if *old < *current_compat {
                    Some(format!(
                        "Made by an older version ({ver}, link {old}; this Podrace is link \
                         {current_compat}). Playback may differ. To play it \
                         exactly, use the Podrace that made it, from the releases page."
                    ))
                } else {
                    Some(format!(
                        "Made by a newer version ({ver}, link {old}; this Podrace is link \
                         {current_compat}). Update Podrace for accurate playback."
                    ))
                }
            }
            Self::DifferentVersion {
                recorded_version,
                recorded_compat: None,
                current_compat,
            } => {
                let ver = if recorded_version.is_empty() {
                    "an unknown version".to_string()
                } else {
                    format!("Podrace {recorded_version}")
                };
                Some(format!(
                    "Made by {ver} without compatibility info (this Podrace is link \
                     {current_compat}). Playback may differ. To play it \
                         exactly, use the Podrace that made it, from the releases page."
                ))
            }
        }
    }
}

#[derive(Clone, Debug)]
pub struct PcReplay {
    pub path: PathBuf,
    pub meta: PcMeta,
    /// Every mod either player had on.
    pub mods: Vec<Used>,
    pub frames: u32,
    pub hashes: u32,
    pub size: u64,
    pub format_version: u16,
    /// True when the file has no clean footer (e.g. the game crashed or was killed), yet still
    /// contains readable frames.
    pub truncated: bool,
    /// The games stopped matching during play.
    pub desynced: bool,
    /// Desyncs that Podrace repaired during play. See `desync_label`.
    pub repairs: u32,
    /// This PC probably recorded it, going by its size. `recorded_here` makes sure.
    pub own: bool,
}

/// The commit this Podrace was built from, where the build knows it.
pub fn commit() -> String {
    option_env!("GITHUB_SHA").unwrap_or_default().to_string()
}

impl PcReplay {
    /// What to call a run whose games stopped matching. None for a clean one.
    pub fn desync_label(&self) -> Option<String> {
        if !self.desynced {
            return None;
        }
        Some(match self.repairs {
            0 => "Desynced".into(),
            1 => "Desynced, repaired once".into(),
            n => format!("Desynced, repaired {n} times"),
        })
    }

    pub fn folder(&self) -> &Path {
        self.path.parent().unwrap_or(&self.path)
    }

    pub fn compatibility(&self) -> Compatibility {
        if !readable(self.format_version) {
            return Compatibility::UnsupportedFormat(self.format_version);
        }
        if !self.meta.game.is_empty() && self.meta.game != podrace_proto::PC_JP_1_0 {
            return Compatibility::UnsupportedGame(self.meta.game.clone());
        }
        if !self.meta.exe_sha256.is_empty()
            && !self.meta.exe_sha256.eq_ignore_ascii_case(pc::JP_SHA256)
        {
            return Compatibility::UnsupportedGame(self.meta.exe_sha256.clone());
        }
        if !self.meta.link_compat.is_some_and(|c| {
            (FIRST_PLAYABLE_COMPAT..=podrace_proto::LINK_COMPAT).contains(&c)
        }) {
            return Compatibility::DifferentVersion {
                recorded_version: self.meta.version.clone(),
                recorded_compat: self.meta.link_compat,
                current_compat: podrace_proto::LINK_COMPAT,
            };
        }
        Compatibility::Compatible
    }

    pub fn can_play(&self) -> bool {
        readable(self.format_version)
            && self.frames > 0
            && !matches!(self.compatibility(), Compatibility::UnsupportedGame(_))
    }
}

#[derive(Debug)]
pub enum OpenError {
    Io(io::Error),
    GameCubeReplay,
    InvalidFormat,
    UnsupportedFormat(u16),
    InvalidSaves,
    NoFrames,
}

impl From<io::Error> for OpenError {
    fn from(err: io::Error) -> Self {
        Self::Io(err)
    }
}

impl fmt::Display for OpenError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Self::Io(e) => write!(f, "{e}"),
            Self::GameCubeReplay => {
                write!(f, "That's a GameCube replay (.podrace), not a PC replay.")
            }
            Self::InvalidFormat => write!(f, "That isn't a valid Podrace PC replay file."),
            Self::UnsupportedFormat(v) => write!(
                f,
                "This PC replay uses format v{v}, which this version of Podrace can't open. \
                 Update Podrace to watch it."
            ),
            Self::InvalidSaves => {
                write!(
                    f,
                    "The starting saves inside this replay are damaged or invalid."
                )
            }
            Self::NoFrames => write!(f, "This replay has no recorded frames."),
        }
    }
}

#[derive(Clone, Debug)]
pub struct PcPlaybackData {
    pub path: PathBuf,
    pub meta: PcMeta,
    pub mods: Vec<Used>,
    pub saves: pc_saves::Saves,
    pub frames: u32,
}

pub fn root(data: &Path) -> PathBuf {
    replays::root(data).join("PC")
}

/// Writes chunks in the current format, each with a checksum of it and everything before it.
struct Writer {
    file: File,
    sum: crc32fast::Hasher,
}

impl Writer {
    fn new(mut file: File) -> io::Result<Self> {
        let mut header = [0u8; HEADER_SIZE as usize];
        header[0..4].copy_from_slice(MAGIC);
        header[4..6].copy_from_slice(&FORMAT_VERSION.to_le_bytes());
        file.write_all(&header)?;
        let mut sum = crc32fast::Hasher::new();
        sum.update(&header);
        Ok(Self { file, sum })
    }

    fn chunk(&mut self, tag: u8, payload: &[u8]) -> io::Result<()> {
        let len = u32::try_from(payload.len())
            .map_err(|_| io::Error::new(io::ErrorKind::InvalidInput, "replay chunk too large"))?;
        let mut header = [0u8; CHUNK_HEADER_SIZE as usize];
        header[0] = tag;
        header[1..5].copy_from_slice(&len.to_le_bytes());
        self.sum.update(&header);
        self.sum.update(payload);
        let sum = self.sum.clone().finalize();
        self.file.write_all(&header)?;
        self.file.write_all(payload)?;
        self.file.write_all(&sum.to_le_bytes())?;
        self.sum = crc32fast::Hasher::new_with_initial(sum);
        Ok(())
    }
}

fn word(bytes: &[u8], at: usize) -> u32 {
    u32::from_le_bytes([bytes[at], bytes[at + 1], bytes[at + 2], bytes[at + 3]])
}

#[derive(Serialize, Deserialize)]
struct ModList {
    mods: Vec<Used>,
}

/// Everything in a file up to its footer, or to where it was cut short or damaged.
#[derive(Default)]
struct Contents {
    meta: Option<PcMeta>,
    /// None in a file from before replays listed them.
    mods: Option<Vec<Used>>,
    /// None when the file has none, an error when they can't be used.
    saves: Option<Result<pc_saves::Saves, OpenError>>,
    frames: u32,
    hashes: u32,
    desynced: bool,
    repairs: u32,
    /// The file has its footer, so it holds the whole run.
    complete: bool,
}

struct Reader {
    file: BufReader<File>,
    version: u16,
    len: u64,
    /// Bytes not read yet.
    left: u64,
    sum: u32,
}

impl Reader {
    fn open(path: &Path) -> Result<Self, OpenError> {
        let file = File::open(path)?;
        let len = file.metadata()?.len();
        if len < HEADER_SIZE {
            return Err(OpenError::InvalidFormat);
        }
        let mut file = BufReader::with_capacity(64 << 10, file);
        let mut header = [0u8; HEADER_SIZE as usize];
        file.read_exact(&mut header)?;
        if &header[0..4] == GAMECUBE_MAGIC {
            return Err(OpenError::GameCubeReplay);
        }
        if &header[0..4] != MAGIC {
            return Err(OpenError::InvalidFormat);
        }
        Ok(Self {
            file,
            version: u16::from_le_bytes([header[4], header[5]]),
            len,
            left: len - HEADER_SIZE,
            sum: crc32fast::hash(&header),
        })
    }

    /// Reads the next chunk header without allocating or reading the payload.
    /// Returns `(tag, payload_len, checksum_len)` or `None` at EOF or truncation.
    fn next_header(&mut self) -> io::Result<Option<(u8, u64, u64)>> {
        if self.left < CHUNK_HEADER_SIZE {
            return Ok(None);
        }
        let mut header = [0u8; CHUNK_HEADER_SIZE as usize];
        self.file.read_exact(&mut header)?;
        self.left -= CHUNK_HEADER_SIZE;
        let tag = header[0];
        let len = u64::from(word(&header, 1));
        let sum_size = if self.version >= FORMAT_CHECKSUMS { CHECKSUM_SIZE } else { 0 };
        if len + sum_size > self.left {
            return Ok(None);
        }
        self.left -= len + sum_size;
        Ok(Some((tag, len, sum_size)))
    }

    fn skip(&mut self, bytes: u64) -> io::Result<()> {
        if bytes == 0 {
            return Ok(());
        }
        let offset = i64::try_from(bytes)
            .map_err(|_| io::Error::new(io::ErrorKind::InvalidData, "chunk too large to seek"))?;
        self.file.seek_relative(offset)
    }

    /// Reads the next chunk in full while verifying its running CRC-32 checksum.
    fn next_checked(&mut self) -> io::Result<Option<(u8, usize, Vec<u8>)>> {
        if self.left < CHUNK_HEADER_SIZE {
            return Ok(None);
        }
        let mut header = [0u8; CHUNK_HEADER_SIZE as usize];
        self.file.read_exact(&mut header)?;
        self.left -= CHUNK_HEADER_SIZE;
        let tag = header[0];
        let len = u64::from(word(&header, 1));
        let sum_size = if self.version >= FORMAT_CHECKSUMS { CHECKSUM_SIZE } else { 0 };
        if len + sum_size > self.left {
            return Ok(None);
        }
        self.left -= len + sum_size;
        let mut payload = vec![0u8; len as usize];
        self.file.read_exact(&mut payload)?;
        if sum_size != 0 {
            let mut stored = [0u8; CHECKSUM_SIZE as usize];
            self.file.read_exact(&mut stored)?;
            let mut sum = crc32fast::Hasher::new_with_initial(self.sum);
            sum.update(&header);
            sum.update(&payload);
            self.sum = sum.finalize();
            if self.sum != u32::from_le_bytes(stored) {
                return Ok(None);
            }
        }
        Ok(Some((tag, len as usize, payload)))
    }

    /// Reads the file through. `check` reads every byte and stops at the first damage; without it
    /// the saves are left out and skipped chunks are seeked past without allocation.
    fn contents(&mut self, check: bool) -> io::Result<Contents> {
        let mut found = Contents { desynced: self.version == FORMAT_DESYNCED, ..Default::default() };
        if check {
            while let Some((tag, len, payload)) = self.next_checked()? {
                match tag {
                    TAG_META => found.meta = serde_json::from_slice(&payload).ok(),
                    TAG_MODS => {
                        // One that can't be read must not look like a run without mods.
                        found.mods = Some(serde_json::from_slice::<ModList>(&payload).map_or_else(
                            |_| vec![Used { name: "unknown".into(), changes_game: true, ..Used::default() }],
                            |list| list.mods,
                        ));
                    }
                    TAG_SAVES => {
                        found.saves = Some(decode_saves(&payload).ok_or(OpenError::InvalidSaves));
                    }
                    TAG_FRAMES => {
                        if len < 8 {
                            break;
                        }
                        let frames = usize::from(u16::from_le_bytes([payload[4], payload[5]]));
                        let hashes = usize::from(u16::from_le_bytes([payload[6], payload[7]]));
                        if len != 8 + frames * 4 + hashes * 8
                            || u64::from(word(&payload, 0)) != u64::from(found.frames) + 1
                        {
                            break;
                        }
                        found.frames = found.frames.saturating_add(frames as u32);
                        found.hashes = found.hashes.saturating_add(hashes as u32);
                    }
                    TAG_DESYNC if len >= 4 => {
                        found.desynced = true;
                        found.repairs += u32::from(word(&payload, 0) == DESYNC_REPAIRED);
                    }
                    TAG_FOOTER => {
                        found.complete = len == 12
                            && &payload[8..12] == FOOTER_MAGIC
                            && word(&payload, 0) == found.frames;
                        break;
                    }
                    _ => {}
                }
            }
            return Ok(found);
        }

        while let Some((tag, len, sum_size)) = self.next_header()? {
            match tag {
                TAG_META => {
                    let mut payload = vec![0u8; len as usize];
                    self.file.read_exact(&mut payload)?;
                    self.skip(sum_size)?;
                    found.meta = serde_json::from_slice(&payload).ok();
                }
                TAG_MODS => {
                    let mut payload = vec![0u8; len as usize];
                    self.file.read_exact(&mut payload)?;
                    self.skip(sum_size)?;
                    // One that can't be read must not look like a run without mods.
                    found.mods = Some(serde_json::from_slice::<ModList>(&payload).map_or_else(
                        |_| vec![Used { name: "unknown".into(), changes_game: true, ..Used::default() }],
                        |list| list.mods,
                    ));
                }
                TAG_FRAMES => {
                    if len < 8 {
                        break;
                    }
                    let mut prefix = [0u8; 8];
                    self.file.read_exact(&mut prefix)?;
                    let frames = usize::from(u16::from_le_bytes([prefix[4], prefix[5]]));
                    let hashes = usize::from(u16::from_le_bytes([prefix[6], prefix[7]]));
                    if len as usize != 8 + frames * 4 + hashes * 8
                        || u64::from(word(&prefix, 0)) != u64::from(found.frames) + 1
                    {
                        break;
                    }
                    found.frames = found.frames.saturating_add(frames as u32);
                    found.hashes = found.hashes.saturating_add(hashes as u32);
                    self.skip(len - 8 + sum_size)?;
                }
                TAG_DESYNC if len >= 4 => {
                    let mut kind = [0u8; 4];
                    self.file.read_exact(&mut kind)?;
                    found.desynced = true;
                    found.repairs += u32::from(word(&kind, 0) == DESYNC_REPAIRED);
                    self.skip(len - 4 + sum_size)?;
                }
                TAG_FOOTER => {
                    if len == 12 {
                        let mut body = [0u8; 12];
                        self.file.read_exact(&mut body)?;
                        found.complete = &body[8..12] == FOOTER_MAGIC
                            && word(&body, 0) == found.frames;
                    }
                    break;
                }
                _ => {
                    self.skip(len + sum_size)?;
                }
            }
        }
        Ok(found)
    }
}

impl Contents {
    fn mods(&mut self) -> Vec<Used> {
        self.mods.take().unwrap_or_else(|| match &self.meta {
            Some(meta) if meta.baby_menu => vec![Used::old_baby_menu(meta.solo)],
            _ => Vec::new(),
        })
    }
}

fn encode_saves(saves: &pc_saves::Saves) -> io::Result<Vec<u8>> {
    let count = u16::try_from(saves.len())
        .map_err(|_| io::Error::new(io::ErrorKind::InvalidInput, "too many save files"))?;
    let mut out = Vec::new();
    out.extend_from_slice(&count.to_le_bytes());
    for (name, bytes) in saves {
        let name_bytes = name.as_bytes();
        let name_len = u16::try_from(name_bytes.len())
            .map_err(|_| io::Error::new(io::ErrorKind::InvalidInput, "save name too long"))?;
        let data_len = u32::try_from(bytes.len())
            .map_err(|_| io::Error::new(io::ErrorKind::InvalidInput, "save file too large"))?;
        out.extend_from_slice(&name_len.to_le_bytes());
        out.extend_from_slice(name_bytes);
        out.extend_from_slice(&data_len.to_le_bytes());
        out.extend_from_slice(bytes);
    }
    Ok(out)
}

fn decode_saves(mut data: &[u8]) -> Option<pc_saves::Saves> {
    if data.len() < 2 {
        return None;
    }
    let count = u16::from_le_bytes([data[0], data[1]]) as usize;
    data = &data[2..];
    let mut saves = pc_saves::Saves::new();
    for _ in 0..count {
        if data.len() < 2 {
            return None;
        }
        let name_len = u16::from_le_bytes([data[0], data[1]]) as usize;
        data = &data[2..];
        if data.len() < name_len + 4 {
            return None;
        }
        let name = std::str::from_utf8(&data[..name_len]).ok()?.to_string();
        data = &data[name_len..];
        let data_len = u32::from_le_bytes([data[0], data[1], data[2], data[3]]) as usize;
        data = &data[4..];
        if data.len() < data_len {
            return None;
        }
        let bytes = data[..data_len].to_vec();
        data = &data[data_len..];
        saves.insert(name, bytes);
    }
    if !data.is_empty() || !pc_saves::valid(&saves) {
        return None;
    }
    Some(saves)
}

/// Creates a new single-file `.podrace-pc` replay with its header, metadata, starting saves and mods
/// already synced on disk so `podrace-pc.dll` can append frames asynchronously.
pub fn create(
    root: &Path,
    meta: &PcMeta,
    mods: &[Used],
    saves: &pc_saves::Saves,
) -> io::Result<PathBuf> {
    fs::create_dir_all(root)?;
    let (y, mo, d, h, mi, s) = replays::civil(meta.started);
    let base = format!("{y:04}-{mo:02}-{d:02}_{h:02}{mi:02}{s:02}");
    let mut path = root.join(format!("{base}.{EXTENSION}"));
    let mut n = 2;
    while path.exists() {
        path = root.join(format!("{base}-{n}.{EXTENSION}"));
        n += 1;
    }
    let mut writer = Writer::new(File::create(&path)?)?;
    let meta = PcMeta {
        baby_menu: mods.iter().any(|m| m.id == mods::BABY_MENU),
        ..meta.clone()
    };
    writer.chunk(TAG_META, &serde_json::to_vec(&meta)?)?;
    writer.chunk(TAG_SAVES, &encode_saves(saves)?)?;
    writer.chunk(TAG_MODS, &serde_json::to_vec(&ModList { mods: mods.to_vec() })?)?;
    writer.file.sync_all()?;
    Ok(path)
}

/// The recordings this PC made: a SHA-256 and a size on each line. It is kept outside the replays, so
/// a file can't claim to be one. Playback may load the game states saved in these without asking.
fn recorded_list(data: &Path) -> PathBuf {
    data.join("pc-recorded.txt")
}

fn recorded(data: &Path) -> Vec<(String, u64)> {
    let list = fs::read_to_string(recorded_list(data)).unwrap_or_default();
    list.lines()
        .filter_map(|line| line.split_once(' '))
        .filter_map(|(sum, size)| Some((sum.to_string(), size.parse().ok()?)))
        .collect()
}

/// Notes a finished recording as made on this PC.
pub fn remember(data: &Path, path: &Path) -> io::Result<()> {
    let line = format!("{} {}\n", pc::sha256_file(path)?, fs::metadata(path)?.len());
    let mut list = File::options().create(true).append(true).open(recorded_list(data))?;
    list.write_all(line.as_bytes())
}

/// Whether this PC recorded this file and it hasn't changed since.
pub fn recorded_here(data: &Path, path: &Path) -> bool {
    let Ok(size) = fs::metadata(path).map(|m| m.len()) else {
        return false;
    };
    let mut sums = recorded(data).into_iter().filter(|(_, s)| *s == size).peekable();
    sums.peek().is_some()
        && pc::sha256_file(path).is_ok_and(|found| sums.any(|(sum, _)| sum == found))
}

/// Drops recordings shorter than one second (e.g. a failed start or immediate close), and returns
/// any other.
pub fn finish(path: &Path) -> io::Result<Option<PcReplay>> {
    // A sharing violation or read error says nothing about the length of a run.
    match load_checked(path) {
        Ok(replay) if replay.frames >= FPS => Ok(Some(replay)),
        Ok(_) | Err(OpenError::NoFrames) => fs::remove_file(path).map(|()| None),
        Err(OpenError::Io(e)) if e.kind() == io::ErrorKind::NotFound => Ok(None),
        Err(OpenError::Io(e)) => Err(e),
        Err(e) => Err(io::Error::new(io::ErrorKind::InvalidData, e.to_string())),
    }
}

pub fn delete(path: &Path) -> io::Result<()> {
    if path.is_dir() {
        fs::remove_dir_all(path)
    } else {
        fs::remove_file(path)
    }
}

/// Lists a PC replay file: its metadata, length and desyncs. Reads one cut short by a crash up to
/// there. Checksums are left to `open_for_playback`, so a folder of long runs lists quickly.
pub fn load_checked(path: &Path) -> Result<PcReplay, OpenError> {
    let mut reader = Reader::open(path)?;
    let known = readable(reader.version);
    let mut found = if known {
        reader.contents(false)?
    } else {
        // Only META, which later formats are meant to keep first, to say what the file is.
        let meta = match reader.next_header()? {
            Some((TAG_META, len, _)) => {
                let mut payload = vec![0u8; len as usize];
                reader.file.read_exact(&mut payload)?;
                serde_json::from_slice(&payload).ok()
            }
            _ => None,
        };
        Contents { meta, ..Default::default() }
    };
    if known && found.frames == 0 {
        return Err(OpenError::NoFrames);
    }
    Ok(PcReplay {
        path: path.to_path_buf(),
        mods: found.mods(),
        meta: found.meta.unwrap_or_default(),
        frames: found.frames,
        hashes: found.hashes,
        size: reader.len,
        format_version: reader.version,
        truncated: known && !found.complete,
        desynced: found.desynced,
        repairs: found.repairs,
        own: false,
    })
}

pub fn load(path: &Path) -> Option<PcReplay> {
    if !path.is_file() || path.extension()?.to_str()? != EXTENSION {
        return None;
    }
    load_checked(path).ok()
}

/// Every saved PC replay, newest first, with the ones this PC recorded marked.
pub fn list_all(data: &Path) -> Vec<PcReplay> {
    let recorded_sizes: HashSet<u64> = recorded(data).into_iter().map(|(_, size)| size).collect();
    let mut replays = list(&root(data));
    for replay in &mut replays {
        replay.own = recorded_sizes.contains(&replay.size);
    }
    replays
}

fn list(root: &Path) -> Vec<PcReplay> {
    let Ok(entries) = fs::read_dir(root) else {
        return Vec::new();
    };
    let paths: Vec<PathBuf> = entries
        .filter_map(Result::ok)
        .map(|e| e.path())
        .filter(|p| p.extension().and_then(|e| e.to_str()) == Some(EXTENSION))
        .collect();
    let mut replays: Vec<PcReplay> = if paths.len() >= 8 {
        let workers = std::thread::available_parallelism()
            .map(|n| n.get())
            .unwrap_or(1)
            .min(8)
            .min(paths.len() / 4)
            .max(1);
        if workers <= 1 {
            paths.iter().filter_map(|p| load(p)).collect()
        } else {
            let next = AtomicUsize::new(0);
            std::thread::scope(|s| {
                let handles: Vec<_> = (0..workers)
                    .map(|_| {
                        s.spawn(|| {
                            let mut local = Vec::new();
                            loop {
                                let idx = next.fetch_add(1, Ordering::Relaxed);
                                if idx >= paths.len() {
                                    break;
                                }
                                if let Some(r) = load(&paths[idx]) {
                                    local.push(r);
                                }
                            }
                            local
                        })
                    })
                    .collect();
                let mut all = Vec::with_capacity(paths.len());
                for h in handles {
                    all.extend(h.join().unwrap_or_default());
                }
                all
            })
        }
    } else {
        paths.iter().filter_map(|p| load(p)).collect()
    };
    replays.sort_by(|a, b| {
        (b.meta.started, b.path.file_stem()).cmp(&(a.meta.started, a.path.file_stem()))
    });
    replays
}

fn parse_summary_markers(
    payload: &[u8],
    last_level: &mut Option<u32>,
    last_paused: &mut bool,
    markers: &mut Vec<replays::Marker>,
    include_pauses: bool,
) {
    for entry in payload.chunks_exact(SUMMARY_BYTES) {
        let frame = word(entry, 0);
        let level = word(entry, 8);
        if level != u32::MAX && *last_level != Some(level) {
            *last_level = Some(level);
            markers.push(replays::Marker {
                frame,
                kind: replays::MarkerKind::Level,
                level: level as i32,
                label: replays::format_level(level as i32),
            });
        }
        if include_pauses {
            let paused = word(entry, 20) != 0;
            if paused && !*last_paused {
                markers.push(replays::Marker {
                    frame,
                    kind: replays::MarkerKind::Pause,
                    level: -1,
                    label: "Paused".into(),
                });
            }
            *last_paused = paused;
        }
    }
}

fn parse_event_marker(payload: &[u8], markers: &mut Vec<replays::Marker>) {
    if payload.len() >= 12 {
        let kind = word(payload, 0);
        let frame = word(payload, 4);
        if kind == EVENT_LOAD {
            markers.push(replays::Marker {
                frame,
                kind: replays::MarkerKind::Load,
                level: -1,
                label: "Load".into(),
            });
        }
    }
}

fn parse_desync_marker(payload: &[u8], markers: &mut Vec<replays::Marker>) {
    if payload.len() < 24 {
        return;
    }
    let kind = word(payload, 0);
    let first = word(payload, 8);
    match kind {
        DESYNC_FOUND => {
            if !markers
                .iter()
                .any(|m| m.kind == replays::MarkerKind::Desync && m.frame == first)
            {
                markers.push(replays::Marker {
                    frame: first,
                    kind: replays::MarkerKind::Desync,
                    level: -1,
                    label: "Desync".into(),
                });
            }
        }
        DESYNC_REPAIRED => {
            if let Some(existing) = markers
                .iter_mut()
                .find(|m| m.kind == replays::MarkerKind::Desync && m.frame == first)
            {
                existing.label = "Desync (repaired)".into();
            } else {
                markers.push(replays::Marker {
                    frame: first,
                    kind: replays::MarkerKind::Desync,
                    level: -1,
                    label: "Desync (repaired)".into(),
                });
            }
        }
        DESYNC_GAVE_UP => {
            if let Some(existing) = markers
                .iter_mut()
                .find(|m| m.kind == replays::MarkerKind::Desync && m.frame == first)
            {
                existing.label = "Desync (gave up)".into();
            } else {
                markers.push(replays::Marker {
                    frame: first,
                    kind: replays::MarkerKind::Desync,
                    level: -1,
                    label: "Desync (gave up)".into(),
                });
            }
        }
        _ => {}
    }
}

fn hash_start_saves(payload: &[u8]) -> BTreeMap<String, String> {
    let mut out = BTreeMap::new();
    if let Some(saves) = decode_saves(payload) {
        for (name, bytes) in saves {
            if name.starts_with("lsw_") {
                let hash = format!("{:x}", Sha256::digest(&bytes));
                out.insert(name, hash);
            }
        }
    }
    out
}

/// Extracts timeline markers (levels, loads, pauses and desyncs) from a `.podrace-pc` file
/// without launching the game or reading saved states.
pub fn timeline(path: &Path) -> Result<Vec<replays::Marker>, OpenError> {
    let mut reader = Reader::open(path)?;
    if !readable(reader.version) {
        return Err(OpenError::UnsupportedFormat(reader.version));
    }
    let mut markers = Vec::new();
    let mut last_level: Option<u32> = None;
    let mut last_paused = false;
    let mut scratch = Vec::new();
    while let Some((tag, len, sum_size)) = reader.next_header()? {
        match tag {
            TAG_SUMMARY => {
                scratch.resize(len as usize, 0);
                reader.file.read_exact(&mut scratch)?;
                reader.skip(sum_size)?;
                parse_summary_markers(&scratch, &mut last_level, &mut last_paused, &mut markers, true);
            }
            TAG_EVENT if len >= 12 => {
                let mut body = [0u8; 12];
                reader.file.read_exact(&mut body)?;
                reader.skip(len - 12 + sum_size)?;
                parse_event_marker(&body, &mut markers);
            }
            TAG_DESYNC if len >= 24 => {
                let mut body = [0u8; 24];
                reader.file.read_exact(&mut body)?;
                reader.skip(len - 24 + sum_size)?;
                parse_desync_marker(&body, &mut markers);
            }
            _ => reader.skip(len + sum_size)?,
        }
    }
    markers.sort_by_key(|m| (m.frame, m.kind));
    Ok(markers)
}

#[derive(Deserialize)]
struct EndSavesChunk {
    slots: BTreeMap<String, String>,
}

/// Reads both timeline markers and per-room splits (`TAG_ROOMS`, falling back to `TAG_SUMMARY` on
/// older recordings) in a single buffered pass.
pub fn timeline_and_rooms(
    path: &Path,
) -> Result<(Vec<replays::Marker>, Vec<replays::RoomSplit>), OpenError> {
    let mut reader = Reader::open(path)?;
    if !readable(reader.version) {
        return Err(OpenError::UnsupportedFormat(reader.version));
    }
    let mut markers = Vec::new();
    let mut rooms = Vec::new();
    let mut last_level: Option<u32> = None;
    let mut last_paused = false;
    let mut footer_frames = 0u32;
    let mut scanned_frames = 0u32;
    let mut frames_ok = true;
    let mut scratch = Vec::new();
    while let Some((tag, len, sum_size)) = reader.next_header()? {
        match tag {
            TAG_SUMMARY => {
                scratch.resize(len as usize, 0);
                reader.file.read_exact(&mut scratch)?;
                reader.skip(sum_size)?;
                parse_summary_markers(&scratch, &mut last_level, &mut last_paused, &mut markers, true);
            }
            TAG_EVENT if len >= 12 => {
                let mut body = [0u8; 12];
                reader.file.read_exact(&mut body)?;
                reader.skip(len - 12 + sum_size)?;
                parse_event_marker(&body, &mut markers);
            }
            TAG_DESYNC if len >= 24 => {
                let mut body = [0u8; 24];
                reader.file.read_exact(&mut body)?;
                reader.skip(len - 24 + sum_size)?;
                parse_desync_marker(&body, &mut markers);
            }
            TAG_ROOMS => {
                scratch.resize(len as usize, 0);
                reader.file.read_exact(&mut scratch)?;
                reader.skip(sum_size)?;
                rooms.extend(replays::decode_rooms(&scratch));
            }
            TAG_FRAMES if frames_ok && len >= 8 => {
                let mut prefix = [0u8; 8];
                reader.file.read_exact(&mut prefix)?;
                let frames = usize::from(u16::from_le_bytes([prefix[4], prefix[5]]));
                let hashes = usize::from(u16::from_le_bytes([prefix[6], prefix[7]]));
                if len as usize == 8 + frames * 4 + hashes * 8
                    && u64::from(word(&prefix, 0)) == u64::from(scanned_frames) + 1
                {
                    scanned_frames = scanned_frames.saturating_add(frames as u32);
                } else {
                    frames_ok = false;
                }
                reader.skip(len - 8 + sum_size)?;
            }
            TAG_FOOTER if len >= 12 => {
                let mut body = [0u8; 12];
                reader.file.read_exact(&mut body)?;
                if &body[8..12] == FOOTER_MAGIC {
                    footer_frames = word(&body, 0);
                }
                reader.skip(len - 12 + sum_size)?;
            }
            _ => reader.skip(len + sum_size)?,
        }
    }
    markers.sort_by_key(|m| (m.frame, m.kind));
    if rooms.is_empty() {
        let total_frames = if footer_frames > 0 { footer_frames } else { scanned_frames };
        rooms = replays::derive_rooms_from_markers(&markers, total_frames);
    }
    Ok((markers, rooms))
}

/// Reads per-room splits (`TAG_ROOMS`) from a `.podrace-pc` file, falling back to spans derived
/// from `TAG_SUMMARY` on older recordings, in a single buffered pass.
pub fn rooms(path: &Path) -> Result<Vec<replays::RoomSplit>, OpenError> {
    let mut reader = Reader::open(path)?;
    if !readable(reader.version) {
        return Err(OpenError::UnsupportedFormat(reader.version));
    }
    let mut out = Vec::new();
    let mut level_markers = Vec::new();
    let mut last_level: Option<u32> = None;
    let mut last_paused = false;
    let mut footer_frames = 0u32;
    let mut scanned_frames = 0u32;
    let mut frames_ok = true;
    let mut scratch = Vec::new();
    while let Some((tag, len, sum_size)) = reader.next_header()? {
        match tag {
            TAG_ROOMS => {
                scratch.resize(len as usize, 0);
                reader.file.read_exact(&mut scratch)?;
                reader.skip(sum_size)?;
                out.extend(replays::decode_rooms(&scratch));
            }
            TAG_SUMMARY => {
                scratch.resize(len as usize, 0);
                reader.file.read_exact(&mut scratch)?;
                reader.skip(sum_size)?;
                parse_summary_markers(&scratch, &mut last_level, &mut last_paused, &mut level_markers, false);
            }
            TAG_FRAMES if frames_ok && len >= 8 => {
                let mut prefix = [0u8; 8];
                reader.file.read_exact(&mut prefix)?;
                let frames = usize::from(u16::from_le_bytes([prefix[4], prefix[5]]));
                let hashes = usize::from(u16::from_le_bytes([prefix[6], prefix[7]]));
                if len as usize == 8 + frames * 4 + hashes * 8
                    && u64::from(word(&prefix, 0)) == u64::from(scanned_frames) + 1
                {
                    scanned_frames = scanned_frames.saturating_add(frames as u32);
                } else {
                    frames_ok = false;
                }
                reader.skip(len - 8 + sum_size)?;
            }
            TAG_FOOTER if len >= 12 => {
                let mut body = [0u8; 12];
                reader.file.read_exact(&mut body)?;
                if &body[8..12] == FOOTER_MAGIC {
                    footer_frames = word(&body, 0);
                }
                reader.skip(len - 12 + sum_size)?;
            }
            _ => reader.skip(len + sum_size)?,
        }
    }
    if out.is_empty() {
        level_markers.sort_by_key(|m| (m.frame, m.kind));
        let total_frames = if footer_frames > 0 { footer_frames } else { scanned_frames };
        out = replays::derive_rooms_from_markers(&level_markers, total_frames);
    }
    Ok(out)
}

/// Reads the ending save-slot SHA-256 map (`TAG_END_SAVES`) recorded when a PC run closed.
pub fn end_saves(path: &Path) -> Result<BTreeMap<String, String>, OpenError> {
    let mut reader = Reader::open(path)?;
    if !readable(reader.version) {
        return Err(OpenError::UnsupportedFormat(reader.version));
    }
    let mut slots = BTreeMap::new();
    let mut scratch = Vec::new();
    while let Some((tag, len, sum_size)) = reader.next_header()? {
        if tag == TAG_END_SAVES {
            scratch.resize(len as usize, 0);
            reader.file.read_exact(&mut scratch)?;
            reader.skip(sum_size)?;
            if let Ok(parsed) = serde_json::from_slice::<EndSavesChunk>(&scratch) {
                slots = parsed.slots;
            }
        } else {
            reader.skip(len + sum_size)?;
        }
    }
    Ok(slots)
}

/// Computes SHA-256 hex digests for each save slot file in `TAG_SAVES` (starting saves).
pub fn start_save_hashes(path: &Path) -> Result<BTreeMap<String, String>, OpenError> {
    let mut reader = Reader::open(path)?;
    if !readable(reader.version) {
        return Err(OpenError::UnsupportedFormat(reader.version));
    }
    while let Some((tag, len, sum_size)) = reader.next_header()? {
        if tag == TAG_SAVES {
            let mut payload = vec![0u8; len as usize];
            reader.file.read_exact(&mut payload)?;
            return Ok(hash_start_saves(&payload));
        }
        reader.skip(len + sum_size)?;
    }
    Ok(BTreeMap::new())
}

#[derive(Default)]
pub(crate) struct PcChainDetails {
    pub rooms: Vec<replays::RoomSplit>,
    pub start_saves: BTreeMap<String, String>,
    pub end_saves: BTreeMap<String, String>,
}

/// Reads rooms (with `TAG_SUMMARY` fallback), starting save hashes, and ending save hashes in one
/// buffered pass, skipping frames and saved states.
pub(crate) fn chain_details(path: &Path, fallback_frames: u32) -> Result<PcChainDetails, OpenError> {
    let mut reader = Reader::open(path)?;
    if !readable(reader.version) {
        return Err(OpenError::UnsupportedFormat(reader.version));
    }
    let mut details = PcChainDetails::default();
    let mut got_start_saves = false;
    let mut level_markers = Vec::new();
    let mut last_level: Option<u32> = None;
    let mut last_paused = false;
    let mut footer_frames = 0u32;
    let mut scratch = Vec::new();
    while let Some((tag, len, sum_size)) = reader.next_header()? {
        match tag {
            TAG_SAVES if !got_start_saves => {
                scratch.resize(len as usize, 0);
                reader.file.read_exact(&mut scratch)?;
                reader.skip(sum_size)?;
                details.start_saves = hash_start_saves(&scratch);
                got_start_saves = true;
            }
            TAG_ROOMS => {
                scratch.resize(len as usize, 0);
                reader.file.read_exact(&mut scratch)?;
                reader.skip(sum_size)?;
                details.rooms.extend(replays::decode_rooms(&scratch));
            }
            TAG_END_SAVES => {
                scratch.resize(len as usize, 0);
                reader.file.read_exact(&mut scratch)?;
                reader.skip(sum_size)?;
                if let Ok(parsed) = serde_json::from_slice::<EndSavesChunk>(&scratch) {
                    details.end_saves = parsed.slots;
                }
            }
            TAG_SUMMARY => {
                scratch.resize(len as usize, 0);
                reader.file.read_exact(&mut scratch)?;
                reader.skip(sum_size)?;
                parse_summary_markers(&scratch, &mut last_level, &mut last_paused, &mut level_markers, false);
            }
            TAG_FOOTER if len >= 12 => {
                let mut body = [0u8; 12];
                reader.file.read_exact(&mut body)?;
                if &body[8..12] == FOOTER_MAGIC {
                    footer_frames = word(&body, 0);
                }
                reader.skip(len - 12 + sum_size)?;
            }
            _ => reader.skip(len + sum_size)?,
        }
    }
    if details.rooms.is_empty() {
        level_markers.sort_by_key(|m| (m.frame, m.kind));
        let total_frames = if footer_frames > 0 { footer_frames } else { fallback_frames };
        details.rooms = replays::derive_rooms_from_markers(&level_markers, total_frames);
    }
    Ok(details)
}

/// Single-pass inspection for combined runs: loads metadata, mods, frame counts, rooms (with
/// `TAG_SUMMARY` fallback), start/end save hashes, and full-file SHA-256 in one sequential pass.
pub(crate) fn inspect_for_combine(
    path: &Path,
) -> Result<(PcReplay, PcChainDetails, String), OpenError> {
    let file = File::open(path)?;
    let file_len = file.metadata()?.len();
    if file_len < HEADER_SIZE {
        return Err(OpenError::InvalidFormat);
    }
    let mut reader = BufReader::with_capacity(64 << 10, replays::HashingReader::new(file));
    let mut header = [0u8; HEADER_SIZE as usize];
    reader.read_exact(&mut header)?;
    if &header[0..4] == GAMECUBE_MAGIC {
        return Err(OpenError::GameCubeReplay);
    }
    if &header[0..4] != MAGIC {
        return Err(OpenError::InvalidFormat);
    }
    let version = u16::from_le_bytes([header[4], header[5]]);
    let known = readable(version);
    let sum_size = if version >= FORMAT_CHECKSUMS { CHECKSUM_SIZE } else { 0 };
    let mut left = file_len - HEADER_SIZE;

    let mut found = Contents {
        desynced: version == FORMAT_DESYNCED,
        ..Default::default()
    };
    let mut details = PcChainDetails::default();

    if !known {
        if left >= CHUNK_HEADER_SIZE {
            let mut ch = [0u8; CHUNK_HEADER_SIZE as usize];
            reader.read_exact(&mut ch)?;
            left -= CHUNK_HEADER_SIZE;
            let tag = ch[0];
            let len = u64::from(word(&ch, 1));
            if tag == TAG_META && len + sum_size <= left {
                let mut payload = vec![0u8; len as usize];
                reader.read_exact(&mut payload)?;
                found.meta = serde_json::from_slice(&payload).ok();
            }
        }
    } else {
        let mut got_start_saves = false;
        let mut level_markers = Vec::new();
        let mut last_level: Option<u32> = None;
        let mut last_paused = false;
        let mut footer_frames = 0u32;
        let mut contents_active = true;
        let mut scratch = Vec::new();

        while left >= CHUNK_HEADER_SIZE {
            let mut ch = [0u8; CHUNK_HEADER_SIZE as usize];
            reader.read_exact(&mut ch)?;
            left -= CHUNK_HEADER_SIZE;
            let tag = ch[0];
            let len = u64::from(word(&ch, 1));
            if len + sum_size > left {
                break;
            }
            left -= len + sum_size;

            match tag {
                TAG_META if contents_active => {
                    scratch.resize(len as usize, 0);
                    reader.read_exact(&mut scratch)?;
                    replays::skip_buffered(&mut reader, sum_size)?;
                    found.meta = serde_json::from_slice(&scratch).ok();
                }
                TAG_MODS if contents_active => {
                    scratch.resize(len as usize, 0);
                    reader.read_exact(&mut scratch)?;
                    replays::skip_buffered(&mut reader, sum_size)?;
                    found.mods = Some(serde_json::from_slice::<ModList>(&scratch).map_or_else(
                        |_| vec![Used { name: "unknown".into(), changes_game: true, ..Used::default() }],
                        |list| list.mods,
                    ));
                }
                TAG_SAVES if !got_start_saves => {
                    scratch.resize(len as usize, 0);
                    reader.read_exact(&mut scratch)?;
                    replays::skip_buffered(&mut reader, sum_size)?;
                    details.start_saves = hash_start_saves(&scratch);
                    got_start_saves = true;
                }
                TAG_FRAMES if contents_active => {
                    if len < 8 {
                        contents_active = false;
                        replays::skip_buffered(&mut reader, len + sum_size)?;
                    } else {
                        let mut prefix = [0u8; 8];
                        reader.read_exact(&mut prefix)?;
                        let frames = usize::from(u16::from_le_bytes([prefix[4], prefix[5]]));
                        let hashes = usize::from(u16::from_le_bytes([prefix[6], prefix[7]]));
                        if len as usize != 8 + frames * 4 + hashes * 8
                            || u64::from(word(&prefix, 0)) != u64::from(found.frames) + 1
                        {
                            contents_active = false;
                        } else {
                            found.frames = found.frames.saturating_add(frames as u32);
                            found.hashes = found.hashes.saturating_add(hashes as u32);
                        }
                        replays::skip_buffered(&mut reader, len - 8 + sum_size)?;
                    }
                }
                TAG_DESYNC if contents_active && len >= 4 => {
                    let mut kind = [0u8; 4];
                    reader.read_exact(&mut kind)?;
                    found.desynced = true;
                    found.repairs += u32::from(word(&kind, 0) == DESYNC_REPAIRED);
                    replays::skip_buffered(&mut reader, len - 4 + sum_size)?;
                }
                TAG_SUMMARY => {
                    scratch.resize(len as usize, 0);
                    reader.read_exact(&mut scratch)?;
                    replays::skip_buffered(&mut reader, sum_size)?;
                    parse_summary_markers(&scratch, &mut last_level, &mut last_paused, &mut level_markers, false);
                }
                TAG_ROOMS => {
                    scratch.resize(len as usize, 0);
                    reader.read_exact(&mut scratch)?;
                    replays::skip_buffered(&mut reader, sum_size)?;
                    details.rooms.extend(replays::decode_rooms(&scratch));
                }
                TAG_END_SAVES => {
                    scratch.resize(len as usize, 0);
                    reader.read_exact(&mut scratch)?;
                    replays::skip_buffered(&mut reader, sum_size)?;
                    if let Ok(parsed) = serde_json::from_slice::<EndSavesChunk>(&scratch) {
                        details.end_saves = parsed.slots;
                    }
                }
                TAG_FOOTER => {
                    if len >= 12 {
                        let mut body = [0u8; 12];
                        reader.read_exact(&mut body)?;
                        if &body[8..12] == FOOTER_MAGIC {
                            footer_frames = word(&body, 0);
                            if contents_active && len == 12 && footer_frames == found.frames {
                                found.complete = true;
                            }
                        }
                        replays::skip_buffered(&mut reader, len - 12 + sum_size)?;
                    } else {
                        replays::skip_buffered(&mut reader, len + sum_size)?;
                    }
                    contents_active = false;
                }
                _ => {
                    replays::skip_buffered(&mut reader, len + sum_size)?;
                }
            }
        }

        if found.frames == 0 {
            return Err(OpenError::NoFrames);
        }
        if details.rooms.is_empty() {
            level_markers.sort_by_key(|m| (m.frame, m.kind));
            let total_frames = if footer_frames > 0 { footer_frames } else { found.frames };
            details.rooms = replays::derive_rooms_from_markers(&level_markers, total_frames);
        }
    }

    replays::drain_to_eof(&mut reader)?;
    let sha256 = reader.into_inner().finalize_hex();
    let replay = PcReplay {
        path: path.to_path_buf(),
        mods: found.mods(),
        meta: found.meta.unwrap_or_default(),
        frames: found.frames,
        hashes: found.hashes,
        size: file_len,
        format_version: version,
        truncated: known && !found.complete,
        desynced: found.desynced,
        repairs: found.repairs,
        own: false,
    };
    Ok((replay, details, sha256))
}

/// Opens a PC replay for playback, checking every byte. A damaged file opens up to the damage.
/// Refuses GameCube (`PODR`) files and unsupported format versions.
pub fn open_for_playback(path: &Path) -> Result<PcPlaybackData, OpenError> {
    let mut reader = Reader::open(path)?;
    if !readable(reader.version) {
        return Err(OpenError::UnsupportedFormat(reader.version));
    }
    let mut found = reader.contents(true)?;
    let saves = found.saves.take().transpose()?;
    if found.frames == 0 {
        return Err(OpenError::NoFrames);
    }
    Ok(PcPlaybackData {
        path: path.to_path_buf(),
        mods: found.mods(),
        meta: found.meta.unwrap_or_default(),
        saves: saves.unwrap_or_default(),
        frames: found.frames,
    })
}

/// Validates and copies an external `.podrace-pc` file into Podrace's PC replays folder.
pub fn import(src: &Path, root: &Path) -> Result<PathBuf, OpenError> {
    let data = open_for_playback(src)?;
    fs::create_dir_all(root)?;
    let stem = src
        .file_stem()
        .and_then(|s| s.to_str())
        .filter(|s| !s.is_empty())
        .map(str::to_owned)
        .unwrap_or_else(|| {
            let (y, mo, d, h, mi, s) = replays::civil(data.meta.started);
            format!("{y:04}-{mo:02}-{d:02}_{h:02}{mi:02}{s:02}")
        });
    let mut dst = root.join(format!("{stem}.{EXTENSION}"));
    let mut n = 2;
    while dst.exists() {
        dst = root.join(format!("{stem}-{n}.{EXTENSION}"));
        n += 1;
    }
    copy_whole(src, &dst)?;
    Ok(dst)
}

/// Copies a saved PC replay to `dst` to share with another runner.
pub fn export(src: &Path, dst: &Path) -> io::Result<()> {
    if fs::canonicalize(src)? == fs::canonicalize(dst).unwrap_or_default() {
        return Err(io::Error::new(
            io::ErrorKind::InvalidInput,
            "that's the replay itself. Choose another name or folder",
        ));
    }
    copy_whole(src, dst)
}

/// Copies beside `dst` first, so a full disk doesn't leave half a replay or lose an older one.
fn copy_whole(src: &Path, dst: &Path) -> io::Result<()> {
    let mut part = dst.as_os_str().to_owned();
    part.push(".part");
    let part = PathBuf::from(part);
    fs::copy(src, &part)
        .and_then(|_| fs::rename(&part, dst))
        .inspect_err(|_| {
            let _ = fs::remove_file(&part);
        })
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::io::{Seek, SeekFrom};

    fn sample_meta() -> PcMeta {
        PcMeta {
            game: podrace_proto::PC_JP_1_0.into(),
            version: "0.7.29".into(),
            commit: "0123abcd".into(),
            link_compat: Some(podrace_proto::LINK_COMPAT),
            started: 1_796_481_845,
            room: "ABCD".into(),
            seat: 0,
            me: "Alice".into(),
            partner: "Bob".into(),
            solo: false,
            baby_menu: true,
            all_effects: true,
            delay: 2,
            exe_sha256: pc::JP_SHA256.into(),
        }
    }

    fn sample_mods() -> Vec<Used> {
        vec![Used {
            id: mods::BABY_MENU.into(),
            name: "Baby menu".into(),
            author: "Someone".into(),
            version: "1.0".into(),
            hash: "0123456789abcdef".into(),
            changes_game: true,
            added: false,
            seats: vec![0, 1],
        }]
    }

    fn sample_saves() -> pc_saves::Saves {
        pc_saves::Saves::from([
            (pc_saves::OPTIONS.to_string(), vec![1; 512]),
            ("lsw_0/LSW.BIN".to_string(), vec![2; 532]),
            ("lsw_0/CODE.BIN".to_string(), vec![3; 4]),
        ])
    }

    /// Carries on from the last chunk's checksum, as podrace-pc.dll does.
    fn append(path: &Path, tag: u8, payload: &[u8]) {
        let mut file = fs::OpenOptions::new().read(true).append(true).open(path).unwrap();
        file.seek(SeekFrom::End(-4)).unwrap();
        let mut last = [0u8; 4];
        file.read_exact(&mut last).unwrap();
        let sum = crc32fast::Hasher::new_with_initial(u32::from_le_bytes(last));
        Writer { file, sum }.chunk(tag, payload).unwrap();
    }

    /// The file as an older Podrace wrote it: another version, and no checksums.
    fn as_version(path: &Path, version: u16) -> PathBuf {
        let bytes = fs::read(path).unwrap();
        let mut old = bytes[..8].to_vec();
        old[4..6].copy_from_slice(&version.to_le_bytes());
        let mut at = 8;
        while at < bytes.len() {
            let end = at + 5 + word(&bytes, at + 1) as usize;
            old.extend_from_slice(&bytes[at..end]);
            at = end + 4;
        }
        let out = path.with_file_name(format!("v{version}.{EXTENSION}"));
        fs::write(&out, old).unwrap();
        out
    }

    fn append_frames_chunk(path: &Path, first: u32, pads: &[(u16, u16)], hashes: &[(u32, u32)]) {
        let mut payload = Vec::new();
        payload.extend_from_slice(&first.to_le_bytes());
        payload.extend_from_slice(&(pads.len() as u16).to_le_bytes());
        payload.extend_from_slice(&(hashes.len() as u16).to_le_bytes());
        for &(p0, p1) in pads {
            payload.extend_from_slice(&p0.to_le_bytes());
            payload.extend_from_slice(&p1.to_le_bytes());
        }
        for &(frame, hash) in hashes {
            payload.extend_from_slice(&frame.to_le_bytes());
            payload.extend_from_slice(&hash.to_le_bytes());
        }
        append(path, TAG_FRAMES, &payload);
    }

    fn append_footer(path: &Path, total_frames: u32, total_hashes: u32) {
        let mut payload = Vec::with_capacity(12);
        payload.extend_from_slice(&total_frames.to_le_bytes());
        payload.extend_from_slice(&total_hashes.to_le_bytes());
        payload.extend_from_slice(FOOTER_MAGIC);
        append(path, TAG_FOOTER, &payload);
    }

    #[test]
    fn creates_loads_and_opens_pc_replay_with_saves_and_metadata() {
        let root = tempfile::tempdir().unwrap();
        let meta = sample_meta();
        let saves = sample_saves();
        let path = create(root.path(), &meta, &sample_mods(), &saves).unwrap();
        assert_eq!(path.extension().and_then(|e| e.to_str()), Some(EXTENSION));

        let pads = vec![(0x0010, 0x0002); 90];
        append_frames_chunk(&path, 1, &pads, &[(1, 0x11223344), (60, 0x55667788)]);
        append_footer(&path, 90, 2);
        finish(&path).unwrap();
        assert!(path.is_file());

        let listed = list(root.path());
        assert_eq!(listed.len(), 1);
        assert_eq!(listed[0].frames, 90);
        assert_eq!(listed[0].hashes, 2);
        assert!(!listed[0].truncated);
        assert_eq!(listed[0].meta, meta);
        assert_eq!(listed[0].mods, sample_mods());
        assert_eq!(listed[0].compatibility(), Compatibility::Compatible);
        assert!(listed[0].can_play());

        let opened = open_for_playback(&path).unwrap();
        assert_eq!(opened.frames, 90);
        assert_eq!(opened.meta, meta);
        assert_eq!(opened.mods, sample_mods());
        assert_eq!(opened.saves, saves);
    }

    #[test]
    fn only_a_recording_finished_here_counts_as_this_pcs() {
        let data = tempfile::tempdir().unwrap();
        let root = root(data.path());
        let path = create(&root, &sample_meta(), &sample_mods(), &sample_saves()).unwrap();
        append_frames_chunk(&path, 1, &[(0x0010, 0x0002); 90], &[(1, 0x11223344)]);
        append_footer(&path, 90, 1);
        assert!(!recorded_here(data.path(), &path));
        finish(&path).unwrap();
        remember(data.path(), &path).unwrap();
        assert!(recorded_here(data.path(), &path));
        assert!(list_all(data.path())[0].own);

        // The same size, but one byte differs.
        let mut bytes = fs::read(&path).unwrap();
        let at = bytes.len() / 2;
        bytes[at] ^= 1;
        fs::write(&path, bytes).unwrap();
        assert!(!recorded_here(data.path(), &path));
    }

    #[test]
    fn exporting_onto_itself_keeps_the_replay() {
        let root = tempfile::tempdir().unwrap();
        let path = create(root.path(), &sample_meta(), &sample_mods(), &sample_saves()).unwrap();
        let before = fs::read(&path).unwrap();
        assert!(export(&path, &path).is_err());
        assert_eq!(fs::read(&path).unwrap(), before);

        let copy = root.path().join("copy.podrace-pc");
        fs::write(&copy, b"an older export").unwrap();
        export(&path, &copy).unwrap();
        assert_eq!(fs::read(&copy).unwrap(), before);
        assert_eq!(fs::read_dir(root.path()).unwrap().count(), 2);
    }

    #[test]
    fn crashed_pc_replay_without_footer_and_with_truncated_tail_still_loads() {
        let root = tempfile::tempdir().unwrap();
        let path = create(root.path(), &sample_meta(), &sample_mods(), &sample_saves()).unwrap();
        append_frames_chunk(&path, 1, &vec![(1, 2); 60], &[(1, 0xaaaa), (30, 0xbbbb)]);
        append_frames_chunk(&path, 61, &vec![(3, 4); 60], &[(61, 0xcccc), (90, 0xdddd)]);
        // Simulate a crash mid-write on a third chunk.
        let mut file = fs::OpenOptions::new().append(true).open(&path).unwrap();
        file.write_all(&[TAG_FRAMES, 0xff, 0x00, 0x00, 0x00, 0x79, 0x00, 0x00, 0x00])
            .unwrap();

        drop(file);
        finish(&path).unwrap();
        let replay = load(&path).unwrap();
        assert_eq!(replay.frames, 120);
        assert_eq!(replay.hashes, 4);
        assert!(replay.truncated);
        assert!(replay.can_play());

        let opened = open_for_playback(&path).unwrap();
        assert_eq!(opened.frames, 120);
        assert_eq!(opened.saves, sample_saves());
    }

    #[test]
    fn finish_preserves_a_recording_it_cannot_inspect() {
        let root = tempfile::tempdir().unwrap();
        let path = root.path().join("broken.podrace-pc");
        fs::write(&path, b"bad header").unwrap();
        assert!(finish(&path).is_err());
        assert_eq!(fs::read(path).unwrap(), b"bad header");
    }

    #[test]
    fn finish_deletes_short_pc_recordings() {
        let root = tempfile::tempdir().unwrap();
        let path = create(root.path(), &sample_meta(), &sample_mods(), &sample_saves()).unwrap();
        append_frames_chunk(&path, 1, &vec![(0, 0); 30], &[(1, 0x1234)]);
        append_footer(&path, 30, 1);
        finish(&path).unwrap();
        assert!(!path.exists());
    }

    #[test]
    fn refuses_gamecube_replays_as_pc_replays_and_pc_replays_as_gamecube() {
        let root = tempfile::tempdir().unwrap();
        // Create a real GameCube replay.
        let gc_meta = replays::Meta {
            started: 100,
            solo: true,
            ..Default::default()
        };
        let gc_path = replays::create(root.path(), &gc_meta, None).unwrap();
        // Opening it as a PC replay must fail with GameCubeReplay.
        assert!(matches!(
            open_for_playback(&gc_path),
            Err(OpenError::GameCubeReplay)
        ));
        // Even if renamed to .podrace-pc, PC loader must reject it.
        let renamed_gc = root.path().join("sneaky.podrace-pc");
        fs::copy(&gc_path, &renamed_gc).unwrap();
        assert!(load(&renamed_gc).is_none());
        assert!(matches!(
            import(&renamed_gc, root.path()),
            Err(OpenError::GameCubeReplay)
        ));

        // Create a real PC replay.
        let pc_path = create(root.path(), &sample_meta(), &sample_mods(), &sample_saves()).unwrap();
        append_frames_chunk(&pc_path, 1, &vec![(0, 0); 60], &[(1, 0x1234)]);
        append_footer(&pc_path, 60, 1);
        // Opening it as a GameCube replay must fail, even if renamed to .podrace.
        let renamed_pc = root.path().join("sneaky.podrace");
        fs::copy(&pc_path, &renamed_pc).unwrap();
        assert!(replays::load(&renamed_pc).is_none());
        let err = replays::PlaybackFiles::open(&renamed_pc).err().unwrap();
        assert!(
            err.to_string().contains("PC replay"),
            "expected clear wrong-kind error, got: {err}"
        );
    }

    #[test]
    fn rejects_invalid_saves_and_future_format_versions() {
        let root = tempfile::tempdir().unwrap();
        // Corrupt SAVES chunk with path traversal.
        let bad_saves = root.path().join("bad_saves.podrace-pc");
        {
            let bad = pc_saves::Saves::from([("../evil".into(), vec![0; 4])]);
            let mut writer = Writer::new(File::create(&bad_saves).unwrap()).unwrap();
            writer.chunk(TAG_SAVES, &encode_saves(&bad).unwrap()).unwrap();
        }
        append_frames_chunk(&bad_saves, 1, &vec![(0, 0); 60], &[(1, 1)]);
        assert!(matches!(
            open_for_playback(&bad_saves),
            Err(OpenError::InvalidSaves)
        ));

        // A future format version.
        let path = create(root.path(), &sample_meta(), &sample_mods(), &sample_saves()).unwrap();
        append_frames_chunk(&path, 1, &[(0, 0); 60], &[(1, 1)]);
        let future = as_version(&path, FORMAT_VERSION + 1);
        assert!(matches!(
            open_for_playback(&future),
            Err(OpenError::UnsupportedFormat(5))
        ));
        let summary = load(&future).unwrap();
        assert_eq!(summary.compatibility(), Compatibility::UnsupportedFormat(5));
        assert!(!summary.can_play());
        assert!(summary.compatibility().message().unwrap().contains("v5"));
    }

    #[test]
    fn a_desynced_run_never_looks_clean() {
        let root = tempfile::tempdir().unwrap();
        let path = create(root.path(), &sample_meta(), &sample_mods(), &sample_saves()).unwrap();
        append_frames_chunk(&path, 1, &vec![(0, 0); 60], &[(1, 1)]);
        assert_eq!(load(&path).unwrap().desync_label(), None);

        let event = |kind: u32| {
            let words = [kind, 0, 40, 45, 60, 1];
            let payload: Vec<u8> = words.iter().flat_map(|w| w.to_le_bytes()).collect();
            append(&path, TAG_DESYNC, &payload);
        };
        event(1);
        let crashed = load(&path).unwrap();
        assert_eq!(crashed.desync_label().as_deref(), Some("Desynced"));
        event(2);
        append_frames_chunk(&path, 61, &vec![(0, 0); 60], &[]);
        append_footer(&path, 120, 1);
        let replay = load(&path).unwrap();
        assert_eq!(replay.desync_label().as_deref(), Some("Desynced, repaired once"));
        assert_eq!((replay.frames, replay.truncated), (120, false));
        assert!(replay.can_play() && replay.compatibility().is_compatible());
        assert_eq!(open_for_playback(&path).unwrap().frames, 120);
        // Version 3 said so in its header, and may have stopped before saying more.
        assert!(load(&as_version(&path, FORMAT_DESYNCED)).unwrap().desynced);
        // A copy to share says the same.
        let copy = import(&path, root.path()).unwrap();
        assert_eq!(load(&copy).unwrap().repairs, 1);
    }

    /// The same bytes as pc/replay-test.c holds: what a 1.0 file is, for good.
    #[test]
    fn writes_the_bytes_the_format_promises() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("fixed.podrace-pc");
        let mut writer = Writer::new(File::create(&path).unwrap()).unwrap();
        writer.chunk(TAG_META, b"{}").unwrap();
        writer.chunk(TAG_FOOTER, b"").unwrap();
        assert_eq!(
            fs::read(&path).unwrap(),
            [
                b'P', b'O', b'D', b'P', 4, 0, 0, 0, // header
                1, 2, 0, 0, 0, b'{', b'}', 0x62, 0x71, 0x31, 0xb6, // META
                4, 0, 0, 0, 0, 0x90, 0x34, 0xe5, 0x94, // FOOTER
            ]
        );
    }

    #[test]
    fn every_older_version_still_opens() {
        let root = tempfile::tempdir().unwrap();
        let path = create(root.path(), &sample_meta(), &sample_mods(), &sample_saves()).unwrap();
        append_frames_chunk(&path, 1, &[(1, 2); 60], &[(1, 1)]);
        append_footer(&path, 60, 1);
        for version in 1..FORMAT_VERSION {
            let old = as_version(&path, version);
            let listed = load(&old).unwrap();
            assert_eq!((listed.frames, listed.truncated), (60, false), "v{version}");
            assert_eq!(listed.desynced, version == FORMAT_DESYNCED);
            assert!(listed.can_play());
            let opened = open_for_playback(&old).unwrap();
            assert_eq!((opened.frames, opened.saves), (60, sample_saves()));
        }
        // Before the list of mods, META said whether the baby menu was on.
        let path = root.path().join(format!("no-list.{EXTENSION}"));
        let mut writer = Writer::new(File::create(&path).unwrap()).unwrap();
        writer.chunk(TAG_META, &serde_json::to_vec(&sample_meta()).unwrap()).unwrap();
        append_frames_chunk(&path, 1, &[(1, 2); 60], &[(1, 1)]);
        assert_eq!(load(&path).unwrap().mods, [Used::old_baby_menu(false)]);
        // A list this Podrace can't read isn't the same as no mods.
        append(&path, TAG_MODS, b"[]");
        assert_eq!(load(&path).unwrap().mods[0].name, "unknown");
        append(&path, TAG_MODS, br#"{"mods":[],"later":1}"#);
        assert_eq!(open_for_playback(&path).unwrap().mods, []);
        // Metadata from before a field existed reads too.
        let old: PcMeta = serde_json::from_str(r#"{"version":"0.7.29","delay":3}"#).unwrap();
        assert_eq!((old.delay, old.all_effects, old.commit.as_str()), (3, true, ""));
    }

    #[test]
    fn a_cut_or_damaged_file_opens_up_to_there() {
        let root = tempfile::tempdir().unwrap();
        let path = create(root.path(), &sample_meta(), &sample_mods(), &sample_saves()).unwrap();
        let start = fs::metadata(&path).unwrap().len() as usize;
        append_frames_chunk(&path, 1, &[(1, 2); 60], &[(1, 1)]);
        let second = fs::metadata(&path).unwrap().len() as usize;
        // A chunk from a later Podrace is skipped.
        append(&path, 0xee, b"later");
        append_frames_chunk(&path, 61, &[(3, 4); 60], &[(61, 1)]);
        append_footer(&path, 120, 2);
        assert_eq!(open_for_playback(&path).unwrap().frames, 120);

        let whole = fs::read(&path).unwrap();
        let bad = root.path().join("bad.podrace-pc");
        for at in start..whole.len() {
            fs::write(&bad, &whole[..at]).unwrap();
            let cut = open_for_playback(&bad).map_or(0, |r| r.frames);
            assert_eq!(cut >= 60, at >= second, "cut at {at}");
            assert!(load(&bad).is_none_or(|r| r.truncated), "cut at {at}");
            let mut flipped = whole.clone();
            flipped[at] ^= 0x10;
            fs::write(&bad, &flipped).unwrap();
            let damaged = open_for_playback(&bad).map_or(0, |r| r.frames);
            assert_eq!(damaged >= 60, at >= second, "damaged at {at}");
        }
    }

    #[test]
    fn reports_incompatible_link_compat_clearly() {
        let root = tempfile::tempdir().unwrap();
        let mut old_meta = sample_meta();
        old_meta.version = "0.7.10".into();
        old_meta.link_compat = Some(FIRST_PLAYABLE_COMPAT - 1);
        let path = create(root.path(), &old_meta, &[], &sample_saves()).unwrap();
        append_frames_chunk(&path, 1, &vec![(0, 0); 60], &[(1, 1)]);
        append_footer(&path, 60, 1);

        let replay = load(&path).unwrap();
        assert!(!replay.compatibility().is_compatible());
        let msg = replay.compatibility().message().unwrap();
        assert!(
            msg.contains("older version") && msg.contains("0.7.10"),
            "{msg}"
        );
        assert!(replay.can_play());

        // Recordings from FIRST_PLAYABLE_COMPAT up to current LINK_COMPAT stay compatible even when
        // LINK_COMPAT rises for GameCube-only changes (e.g. 0.8.0 link 96 in 0.8.1 link 97).
        let mut compat_meta = sample_meta();
        compat_meta.version = "0.8.0".into();
        compat_meta.link_compat = Some(FIRST_PLAYABLE_COMPAT);
        let compat_path = create(root.path(), &compat_meta, &[], &sample_saves()).unwrap();
        append_frames_chunk(&compat_path, 1, &vec![(0, 0); 60], &[(1, 1)]);
        append_footer(&compat_path, 60, 1);
        assert_eq!(load(&compat_path).unwrap().compatibility(), Compatibility::Compatible);

        // Recordings from a newer Podrace still warn.
        let mut newer_meta = sample_meta();
        newer_meta.version = "9.9.9".into();
        newer_meta.link_compat = Some(podrace_proto::LINK_COMPAT + 1);
        let newer_path = create(root.path(), &newer_meta, &[], &sample_saves()).unwrap();
        append_frames_chunk(&newer_path, 1, &vec![(0, 0); 60], &[(1, 1)]);
        append_footer(&newer_path, 60, 1);
        let newer = load(&newer_path).unwrap();
        assert!(!newer.compatibility().is_compatible());
        assert!(newer.compatibility().message().unwrap().contains("newer version"));
    }

    #[test]
    fn extracts_timeline_markers_from_summary_event_and_desync_chunks() {
        let root = tempfile::tempdir().unwrap();
        let path = create(root.path(), &sample_meta(), &sample_mods(), &sample_saves()).unwrap();
        append_frames_chunk(&path, 1, &vec![(0, 0); 120], &[(1, 1)]);

        let summary_entry = |frame: u32, level: u32, paused: u32| {
            let mut words = [0u32; 20];
            words[0] = frame;
            words[2] = level;
            words[5] = paused;
            words.into_iter().flat_map(u32::to_le_bytes).collect::<Vec<u8>>()
        };
        let mut summary = Vec::new();
        summary.extend_from_slice(&summary_entry(1, 123, 0));
        summary.extend_from_slice(&summary_entry(30, 123, 1));
        summary.extend_from_slice(&summary_entry(60, 123, 1)); // still paused: no duplicate
        summary.extend_from_slice(&summary_entry(90, 2, 0));
        append(&path, TAG_SUMMARY, &summary);

        let load_event: Vec<u8> = [EVENT_LOAD, 80, 1300].into_iter().flat_map(u32::to_le_bytes).collect();
        append(&path, TAG_EVENT, &load_event);

        let found: Vec<u8> = [DESYNC_FOUND, 0, 100, 100, 0, 0].into_iter().flat_map(u32::to_le_bytes).collect();
        let repaired: Vec<u8> = [DESYNC_REPAIRED, 0, 100, 105, 110, 1].into_iter().flat_map(u32::to_le_bytes).collect();
        append(&path, TAG_DESYNC, &found);
        append(&path, TAG_DESYNC, &repaired);
        append_footer(&path, 120, 1);

        let markers = timeline(&path).unwrap();
        assert_eq!(markers.len(), 5);
        assert_eq!((markers[0].frame, markers[0].kind, markers[0].label.as_str()), (1, replays::MarkerKind::Level, "Dexter's Diner"));
        assert_eq!((markers[1].frame, markers[1].kind), (30, replays::MarkerKind::Pause));
        assert_eq!((markers[2].frame, markers[2].kind), (80, replays::MarkerKind::Load));
        assert_eq!((markers[3].frame, markers[3].kind, markers[3].label.as_str()), (90, replays::MarkerKind::Level, "Negotiations"));
        assert_eq!((markers[4].frame, markers[4].kind, markers[4].label.as_str()), (100, replays::MarkerKind::Desync, "Desync (repaired)"));

        // Older files without TAG_ROOMS derive room spans from SUMMARY markers.
        let fallback = rooms(&path).unwrap();
        assert_eq!(fallback.len(), 2);
        assert_eq!(fallback[0].name, "Dexter's Diner");
        assert_eq!((fallback[0].start_frame, fallback[0].end_frame), (1, 90));
        assert_eq!(fallback[1].name, "Negotiations");
        assert_eq!((fallback[1].start_frame, fallback[1].end_frame), (90, 120));
    }

    #[test]
    fn reads_pc_room_splits_and_save_continuity_hashes() {
        let root = tempfile::tempdir().unwrap();
        let saves = sample_saves();
        let path = create(root.path(), &sample_meta(), &sample_mods(), &saves).unwrap();
        append_frames_chunk(&path, 1, &vec![(0, 0); 200], &[(1, 1)]);

        let mut payload = Vec::new();
        let mut push = |start: u32, end: u32, level: i32, kind: u8, flags: u8, name: &str| {
            payload.extend_from_slice(&start.to_le_bytes());
            payload.extend_from_slice(&end.to_le_bytes());
            payload.extend_from_slice(&level.to_le_bytes());
            payload.push(kind);
            payload.push(flags);
            payload.push(name.len() as u8);
            payload.push(0);
            payload.extend_from_slice(name.as_bytes());
        };
        push(5, 5, 124, 3, 1, "New Game");
        push(30, 150, 2, 1, 1, "Negotiations - Room 1");
        push(190, 190, 19, 4, 3, "Darth Maul (Any% End)");
        append(&path, TAG_ROOMS, &payload);

        let expected_start = start_save_hashes(&path).unwrap();
        assert_eq!(expected_start.len(), 2);
        assert!(expected_start.contains_key("lsw_0/LSW.BIN"));
        assert!(expected_start.contains_key("lsw_0/CODE.BIN"));

        let end_json = serde_json::json!({ "slots": expected_start }).to_string();
        append(&path, TAG_END_SAVES, end_json.as_bytes());
        append_footer(&path, 200, 1);

        let splits = rooms(&path).unwrap();
        assert_eq!(splits.len(), 3);
        assert_eq!(splits[0].kind, replays::RoomKind::NewGame);
        assert_eq!(splits[1].name, "Negotiations - Room 1");
        assert_eq!(splits[1].duration_frames(), 120);
        assert_eq!(replays::any_percent_bounds(&splits), Some((5, 190)));
        assert_eq!(end_saves(&path).unwrap(), expected_start);
    }

    #[test]
    fn import_and_export_round_trip() {
        let src_dir = tempfile::tempdir().unwrap();
        let dst_dir = tempfile::tempdir().unwrap();
        let path = create(src_dir.path(), &sample_meta(), &sample_mods(), &sample_saves()).unwrap();
        append_frames_chunk(&path, 1, &vec![(1, 2); 60], &[(1, 0xdeadbeef)]);
        append_footer(&path, 60, 1);

        let imported = import(&path, dst_dir.path()).unwrap();
        assert!(imported.is_file());
        assert_eq!(list(dst_dir.path()).len(), 1);
        // Importing the same file again creates a unique name rather than overwriting.
        let second = import(&path, dst_dir.path()).unwrap();
        assert_ne!(imported, second);
        assert_eq!(list(dst_dir.path()).len(), 2);

        let exported = src_dir.path().join("shared.podrace-pc");
        export(&imported, &exported).unwrap();
        assert_eq!(fs::read(&imported).unwrap(), fs::read(&exported).unwrap());
    }

    #[test]
    fn single_pass_timeline_rooms_and_chain_details_match_separate_calls() {
        let root = tempfile::tempdir().unwrap();
        // 1. Truncated PC replay without TAG_ROOMS or footer, with a large skipped TAG_STATE chunk.
        let fallback_path = create(root.path(), &sample_meta(), &sample_mods(), &sample_saves()).unwrap();
        append_frames_chunk(&fallback_path, 1, &vec![(0, 0); 120], &[(1, 1)]);
        append(&fallback_path, 0x06, &vec![0x55; 96 * 1024]); // TAG_STATE skipped via seek_relative
        let summary_entry = |frame: u32, level: u32| {
            let mut words = [0u32; 20];
            words[0] = frame;
            words[2] = level;
            words.into_iter().flat_map(u32::to_le_bytes).collect::<Vec<u8>>()
        };
        let mut summary = Vec::new();
        summary.extend_from_slice(&summary_entry(1, 123));
        summary.extend_from_slice(&summary_entry(60, 2));
        append(&fallback_path, TAG_SUMMARY, &summary);

        let loaded = load_checked(&fallback_path).unwrap();
        assert_eq!(loaded.frames, 120);
        assert!(loaded.truncated);
        let (m1, r1) = timeline_and_rooms(&fallback_path).unwrap();
        assert_eq!(m1, timeline(&fallback_path).unwrap());
        assert_eq!(r1, rooms(&fallback_path).unwrap());
        assert_eq!(r1.len(), 2);
        assert_eq!((r1[0].start_frame, r1[0].end_frame), (1, 60));
        assert_eq!((r1[1].start_frame, r1[1].end_frame), (60, 120));

        let details = chain_details(&fallback_path, loaded.frames).unwrap();
        assert_eq!(details.rooms, r1);
        assert_eq!(details.start_saves, start_save_hashes(&fallback_path).unwrap());
        assert_eq!(details.end_saves, end_saves(&fallback_path).unwrap());
    }
}
