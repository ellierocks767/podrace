// SPDX-License-Identifier: GPL-2.0-or-later
//! Multi-segment save-and-reset runs stored as self-contained `.podrace-run` archives.
//!
//! LSW1 speedruns regularly finish an episode, save in Dexter's Diner, reset/relaunch, and
//! continue from that save into the next episode. A `.podrace-run` ZIP bundles the unmodified
//! `.podrace` or `.podrace-pc` segments in order alongside a `manifest.json` that records:
//! - SHA-256 digests of every segment file;
//! - save-continuity checks between consecutive segments (cryptographic SHA-256 save-slot matching
//!   on PC replays with `PODP_END_SAVES`, and sequence/settings checks on GameCube or older files);
//! - unified per-room splits across all segments;
//! - exact Any% run timing from pressing A on New Game in segment 1 to the last hit on Darth Maul
//!   before his outro cutscene in the final segment.

use std::collections::{BTreeMap, HashSet};
use std::fs::{self, File};
use std::io::{self, Read, Write};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicUsize, Ordering};

use serde::{Deserialize, Serialize};
use sha2::{Digest, Sha256};
use zip::write::SimpleFileOptions;
use zip::{CompressionMethod, ZipArchive, ZipWriter};

use crate::{pc_replays, replays};

pub const EXTENSION: &str = "podrace-run";
pub const FORMAT_VERSION: u32 = 1;
const MANIFEST_ENTRY: &str = "manifest.json";
/// Maximum idle gap between consecutive segments to suggest an automatic chain (20 minutes).
const MAX_AUTO_CHAIN_GAP_SECS: u64 = 20 * 60;

#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum Platform {
    Gc,
    Pc,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum Continuity {
    /// First segment of the run.
    Start,
    /// Previous segment's ending save SHA-256 matched this segment's starting save SHA-256.
    SaveVerified,
    /// Chronological order, mode, players, and mods/codes matched (no ending save hash in file).
    MetadataChecked,
    /// Playable, but something changed between segments (e.g. mods/codes, large gap, or New Game).
    Warning,
    /// Save file changed between segments, timestamps went backwards, or mode/platform mismatched.
    Mismatch,
}

impl Continuity {
    pub fn label(self) -> &'static str {
        match self {
            Self::Start => "Start",
            Self::SaveVerified => "Save verified",
            Self::MetadataChecked => "Sequence checked",
            Self::Warning => "Check transition",
            Self::Mismatch => "Mismatch",
        }
    }
}

#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub struct SegmentInfo {
    pub index: usize,
    pub entry: String,
    pub original_name: String,
    pub sha256: String,
    pub started: u64,
    pub frames: u32,
    pub size: u64,
    pub solo: bool,
    pub me: String,
    pub partner: String,
    pub version: String,
    pub link_compat: Option<u32>,
    #[serde(default)]
    pub extras: Vec<String>,
    #[serde(default)]
    pub rooms: Vec<replays::RoomSplit>,
    #[serde(default)]
    pub start_saves: BTreeMap<String, String>,
    #[serde(default)]
    pub end_saves: BTreeMap<String, String>,
    pub continuity: Continuity,
    pub continuity_note: String,
}

#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub struct AnyPercentTiming {
    /// Frame of the New Game press in segment 0.
    pub start_frame: u32,
    /// Frame of the last hit on Darth Maul before his outro cutscene in the last segment.
    pub end_frame: u32,
    /// Exact frame count across all segments from New Game -> Darth Maul.
    pub gameplay_frames: u32,
    /// Wall-clock span in seconds (including resets between segments) when timestamps are valid.
    pub rta_secs: Option<u64>,
}

#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub struct Manifest {
    pub format_version: u32,
    pub platform: Platform,
    pub title: String,
    pub created: u64,
    pub segments: Vec<SegmentInfo>,
    pub total_frames: u32,
    pub any_percent: Option<AnyPercentTiming>,
}

#[derive(Clone, Debug)]
pub struct CombinedRun {
    pub path: PathBuf,
    pub size: u64,
    pub manifest: Manifest,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct CombinedRoom {
    pub segment_index: usize,
    pub room: replays::RoomSplit,
    /// Frames elapsed since New Game (when present in segment 0) or frame 0 of segment 0.
    pub run_frame: u32,
}

#[derive(Clone, Debug)]
pub struct SuggestedChain {
    pub platform: Platform,
    pub paths: Vec<PathBuf>,
    pub sha256s: Vec<String>,
    pub title: String,
    pub total_frames: u32,
    pub any_percent: Option<AnyPercentTiming>,
    pub overall_continuity: Continuity,
    pub summary: String,
}

impl CombinedRun {
    pub fn folder(&self) -> &Path {
        self.path.parent().unwrap_or(&self.path)
    }

    pub fn overall_continuity(&self) -> Continuity {
        overall_continuity(&self.manifest.segments)
    }

    pub fn all_rooms(&self) -> Vec<CombinedRoom> {
        unified_rooms(&self.manifest.segments)
    }

    pub fn segment_hashes(&self) -> Vec<String> {
        self.manifest.segments.iter().map(|s| s.sha256.clone()).collect()
    }
}

/// Overall continuity grade across all transitions after segment 0.
pub fn overall_continuity(segments: &[SegmentInfo]) -> Continuity {
    if segments.len() <= 1 {
        return Continuity::Start;
    }
    let mut worst = Continuity::SaveVerified;
    for seg in &segments[1..] {
        if seg.continuity > worst {
            worst = seg.continuity;
        }
    }
    worst
}

/// Evaluates continuity between `prev` and `cur` segments.
pub fn evaluate_continuity(prev: &SegmentInfo, cur: &SegmentInfo) -> (Continuity, String) {
    if prev.started > 0 && cur.started > 0 && cur.started < prev.started {
        return (
            Continuity::Mismatch,
            "Segment started earlier than the previous segment.".into(),
        );
    }
    if prev.solo != cur.solo {
        return (
            Continuity::Mismatch,
            "Switched between solo and co-op across segments.".into(),
        );
    }
    if !prev.solo && !prev.partner.is_empty() && !cur.partner.is_empty() && prev.partner != cur.partner {
        return (
            Continuity::Warning,
            format!("Co-op partner changed ({} -> {}).", prev.partner, cur.partner),
        );
    }

    let extras_changed = prev.extras != cur.extras;
    let cur_new_game = cur.rooms.iter().any(|r| r.kind == replays::RoomKind::NewGame);

    // Cryptographic PC save-slot continuity check when both ending and starting saves exist.
    if !prev.end_saves.is_empty() && !cur.start_saves.is_empty() {
        let mut matched_story = 0usize;
        for (slot, end_hash) in &prev.end_saves {
            if let Some(start_hash) = cur.start_saves.get(slot) {
                if end_hash != start_hash {
                    return (
                        Continuity::Mismatch,
                        format!("Save file {slot} changed between segments."),
                    );
                }
                if slot.ends_with("/LSW.BIN") {
                    matched_story += 1;
                }
            }
        }
        if matched_story > 0 {
            if extras_changed {
                return (
                    Continuity::Warning,
                    "Save hash matched, but mods changed between segments.".into(),
                );
            }
            if cur_new_game {
                return (
                    Continuity::Warning,
                    "Save hash matched, but this segment pressed New Game.".into(),
                );
            }
            return (
                Continuity::SaveVerified,
                format!(
                    "Save hash matched ({matched_story} slot{}).",
                    if matched_story == 1 { "" } else { "s" }
                ),
            );
        }
        return (
            Continuity::Warning,
            "No overlapping save slot found between segments.".into(),
        );
    }

    if cur_new_game {
        return (
            Continuity::Warning,
            "This segment started a New Game instead of continuing.".into(),
        );
    }
    if extras_changed {
        return (
            Continuity::Warning,
            "Mods or Gecko codes changed between segments.".into(),
        );
    }
    if prev.started > 0 && cur.started > 0 {
        let prev_end = prev.started.saturating_add((prev.frames / replays::FPS) as u64);
        if cur.started > prev_end.saturating_add(3600) {
            return (
                Continuity::Warning,
                "More than an hour passed between segments.".into(),
            );
        }
    }
    (
        Continuity::MetadataChecked,
        "Sequence & settings matched (no save hash in file).".into(),
    )
}

/// Computes official Any% timing (New Game press in segment 0 -> last hit on Darth Maul before
/// his outro cutscene in the last segment).
pub fn compute_any_percent(segments: &[SegmentInfo]) -> Option<AnyPercentTiming> {
    let first = segments.first()?;
    let last = segments.last()?;
    let start_frame = first
        .rooms
        .iter()
        .find(|r| r.kind == replays::RoomKind::NewGame)
        .map(|r| r.start_frame)?;
    let end_frame = last
        .rooms
        .iter()
        .rev()
        .find(|r| {
            r.kind == replays::RoomKind::RunEnd && r.flags & replays::ROOM_FLAG_MAUL_END != 0
        })
        .map(|r| r.start_frame)?;

    let gameplay_frames = if segments.len() == 1 {
        if end_frame <= start_frame {
            return None;
        }
        end_frame - start_frame
    } else {
        let mut total = first.frames.saturating_sub(start_frame);
        for mid in &segments[1..segments.len() - 1] {
            total = total.saturating_add(mid.frames);
        }
        total = total.saturating_add(end_frame.min(last.frames));
        total
    };

    let rta_secs = if segments.len() == 1 {
        Some((gameplay_frames / replays::FPS) as u64)
    } else if first.started > 0 && last.started >= first.started {
        let start_s = first.started.saturating_add((start_frame / replays::FPS) as u64);
        let end_s = last.started.saturating_add((end_frame / replays::FPS) as u64);
        end_s.checked_sub(start_s)
    } else {
        None
    };

    Some(AnyPercentTiming {
        start_frame,
        end_frame,
        gameplay_frames,
        rta_secs,
    })
}

/// Builds a unified room list across all segments with cumulative run frames.
pub fn unified_rooms(segments: &[SegmentInfo]) -> Vec<CombinedRoom> {
    let ng_offset = segments
        .first()
        .and_then(|s| s.rooms.iter().find(|r| r.kind == replays::RoomKind::NewGame))
        .map(|r| r.start_frame)
        .unwrap_or(0);
    let mut out = Vec::new();
    let mut seg_base = 0u32;
    for (idx, seg) in segments.iter().enumerate() {
        for r in &seg.rooms {
            if !r.is_room() {
                continue;
            }
            let run_frame = if idx == 0 {
                r.start_frame.saturating_sub(ng_offset)
            } else {
                seg_base.saturating_add(r.start_frame)
            };
            out.push(CombinedRoom {
                segment_index: idx,
                room: r.clone(),
                run_frame,
            });
        }
        let contrib = if idx == 0 {
            seg.frames.saturating_sub(ng_offset)
        } else {
            seg.frames
        };
        seg_base = seg_base.saturating_add(contrib);
    }
    out
}

fn sha256_file(path: &Path) -> io::Result<String> {
    let mut file = File::open(path)?;
    let mut hasher = Sha256::new();
    let mut buf = [0u8; 65536];
    loop {
        let n = file.read(&mut buf)?;
        if n == 0 {
            break;
        }
        hasher.update(&buf[..n]);
    }
    Ok(format!("{:x}", hasher.finalize()))
}

fn sanitize_name(path: &Path, fallback: &str) -> String {
    let raw = path
        .file_name()
        .and_then(|n| n.to_str())
        .filter(|s| !s.is_empty())
        .unwrap_or(fallback);
    raw.chars()
        .map(|c| {
            if c.is_ascii_alphanumeric() || matches!(c, '.' | '-' | '_') {
                c
            } else {
                '_'
            }
        })
        .collect()
}

/// Reads metadata, rooms, and save hashes for a single replay file in one buffered pass to
/// preview or build a combined run.
pub fn inspect_segment(platform: Platform, path: &Path, index: usize) -> io::Result<SegmentInfo> {
    let original_name = sanitize_name(
        path,
        match platform {
            Platform::Gc => "segment.podrace",
            Platform::Pc => "segment.podrace-pc",
        },
    );
    let entry = format!("segments/{:02}_{original_name}", index + 1);

    match platform {
        Platform::Gc => {
            let (replay, rooms, sha256) = replays::inspect_for_combine(path)?.ok_or_else(|| {
                io::Error::new(io::ErrorKind::InvalidData, "Not a valid GameCube .podrace replay.")
            })?;
            let mut extras = replay.meta.mod_names();
            extras.extend(replay.code_names);
            Ok(SegmentInfo {
                index,
                entry,
                original_name,
                sha256,
                started: replay.meta.started,
                frames: replay.frames,
                size: replay.size,
                solo: replay.meta.solo,
                me: replay.meta.me,
                partner: replay.meta.partner,
                version: replay.meta.version,
                link_compat: replay.meta.link_compat,
                extras,
                rooms,
                start_saves: BTreeMap::new(),
                end_saves: BTreeMap::new(),
                continuity: Continuity::Start,
                continuity_note: "First segment".into(),
            })
        }
        Platform::Pc => {
            let (replay, details, sha256) = pc_replays::inspect_for_combine(path)
                .map_err(|e| io::Error::new(io::ErrorKind::InvalidData, e.to_string()))?;
            let extras = replay
                .mods
                .iter()
                .map(|m| m.label_in(replay.meta.solo))
                .collect();
            Ok(SegmentInfo {
                index,
                entry,
                original_name,
                sha256,
                started: replay.meta.started,
                frames: replay.frames,
                size: replay.size,
                solo: replay.meta.solo,
                me: replay.meta.me,
                partner: replay.meta.partner,
                version: replay.meta.version,
                link_compat: replay.meta.link_compat,
                extras,
                rooms: details.rooms,
                start_saves: details.start_saves,
                end_saves: details.end_saves,
                continuity: Continuity::Start,
                continuity_note: "First segment".into(),
            })
        }
    }
}

/// Builds a `Manifest` preview for an ordered list of replay paths without writing an archive.
pub fn preview_manifest(
    platform: Platform,
    paths: &[PathBuf],
    title: Option<&str>,
) -> io::Result<Manifest> {
    if paths.len() < 2 {
        return Err(io::Error::new(
            io::ErrorKind::InvalidInput,
            "Select at least 2 replays to combine.",
        ));
    }
    let mut segments = Vec::with_capacity(paths.len());
    for (i, path) in paths.iter().enumerate() {
        segments.push(inspect_segment(platform, path, i)?);
    }
    for i in 1..segments.len() {
        let (status, note) = evaluate_continuity(&segments[i - 1], &segments[i]);
        segments[i].continuity = status;
        segments[i].continuity_note = note;
    }
    let total_frames = segments.iter().fold(0u32, |acc, s| acc.saturating_add(s.frames));
    let any_percent = compute_any_percent(&segments);
    let default_title = if any_percent.is_some() {
        format!("Any% Run ({} segments)", segments.len())
    } else {
        format!("Combined Run ({} segments)", segments.len())
    };
    let chosen_title = title
        .map(str::trim)
        .filter(|s| !s.is_empty())
        .map(str::to_owned)
        .unwrap_or(default_title);

    Ok(Manifest {
        format_version: FORMAT_VERSION,
        platform,
        title: chosen_title,
        created: replays::now(),
        segments,
        total_frames,
        any_percent,
    })
}

/// Bundles `paths` in order into a new `.podrace-run` archive inside `root`.
pub fn create(
    root: &Path,
    platform: Platform,
    paths: &[PathBuf],
    title: Option<&str>,
) -> io::Result<CombinedRun> {
    let manifest = preview_manifest(platform, paths, title)?;
    fs::create_dir_all(root)?;
    let started = manifest
        .segments
        .first()
        .map(|s| s.started)
        .filter(|&t| t > 0)
        .unwrap_or(manifest.created);
    let (y, mo, d, h, mi, s) = replays::civil(started);
    let prefix = if manifest.any_percent.is_some() { "any-percent" } else { "run" };
    let base = format!("{prefix}_{y:04}-{mo:02}-{d:02}_{h:02}{mi:02}{s:02}");
    let mut dst = root.join(format!("{base}.{EXTENSION}"));
    let mut n = 2;
    while dst.exists() {
        dst = root.join(format!("{base}-{n}.{EXTENSION}"));
        n += 1;
    }

    let tmp = root.join(format!(".{base}.tmp"));
    let write_res = (|| -> io::Result<()> {
        let file = File::create(&tmp)?;
        let mut zip = ZipWriter::new(file);
        let meta_opts = SimpleFileOptions::default().compression_method(CompressionMethod::Deflated);
        zip.start_file(MANIFEST_ENTRY, meta_opts)
            .map_err(|e| io::Error::new(io::ErrorKind::Other, e))?;
        let json = serde_json::to_vec_pretty(&manifest)
            .map_err(|e| io::Error::new(io::ErrorKind::InvalidData, e))?;
        zip.write_all(&json)?;

        let seg_opts = SimpleFileOptions::default().compression_method(CompressionMethod::Stored);
        for (seg, src) in manifest.segments.iter().zip(paths.iter()) {
            zip.start_file(&seg.entry, seg_opts)
                .map_err(|e| io::Error::new(io::ErrorKind::Other, e))?;
            let mut input = File::open(src)?;
            io::copy(&mut input, &mut zip)?;
        }
        let file = zip.finish().map_err(|e| io::Error::new(io::ErrorKind::Other, e))?;
        file.sync_all()?;
        Ok(())
    })();
    if let Err(e) = write_res {
        let _ = fs::remove_file(&tmp);
        return Err(e);
    }
    fs::rename(&tmp, &dst)?;
    let size = fs::metadata(&dst)?.len();
    Ok(CombinedRun { path: dst, size, manifest })
}

/// Loads a `.podrace-run` archive's manifest (fast; does not extract segments).
pub fn load(path: &Path) -> Option<CombinedRun> {
    if !path.is_file() || path.extension()?.to_str()? != EXTENSION {
        return None;
    }
    let size = fs::metadata(path).ok()?.len();
    let file = File::open(path).ok()?;
    let mut archive = ZipArchive::new(file).ok()?;
    let mut manifest_entry = archive.by_name(MANIFEST_ENTRY).ok()?;
    let mut json = Vec::new();
    manifest_entry.read_to_end(&mut json).ok()?;
    let manifest: Manifest = serde_json::from_slice(&json).ok()?;
    if manifest.format_version != FORMAT_VERSION || manifest.segments.is_empty() {
        return None;
    }
    Some(CombinedRun { path: path.to_path_buf(), size, manifest })
}

/// Lists all `.podrace-run` archives in `root` matching `platform`, newest first.
pub fn list(root: &Path, platform: Platform) -> Vec<CombinedRun> {
    let Ok(entries) = fs::read_dir(root) else {
        return Vec::new();
    };
    let mut runs: Vec<CombinedRun> = entries
        .filter_map(Result::ok)
        .filter_map(|e| load(&e.path()))
        .filter(|r| r.manifest.platform == platform)
        .collect();
    runs.sort_by(|a, b| {
        let a_t = a.manifest.segments.first().map_or(a.manifest.created, |s| s.started);
        let b_t = b.manifest.segments.first().map_or(b.manifest.created, |s| s.started);
        (b_t, b.manifest.created).cmp(&(a_t, a.manifest.created))
    });
    runs
}

/// Extracts all segments of a `.podrace-run` archive into a temporary directory, verifying every
/// segment's SHA-256 against the manifest.
pub fn extract_for_playback(path: &Path) -> io::Result<(Manifest, tempfile::TempDir, Vec<PathBuf>)> {
    let file = File::open(path)?;
    let mut archive = ZipArchive::new(file)
        .map_err(|e| io::Error::new(io::ErrorKind::InvalidData, format!("Corrupt run archive: {e}")))?;
    let manifest: Manifest = {
        let mut entry = archive
            .by_name(MANIFEST_ENTRY)
            .map_err(|_| io::Error::new(io::ErrorKind::InvalidData, "Missing manifest.json"))?;
        let mut buf = Vec::new();
        entry.read_to_end(&mut buf)?;
        serde_json::from_slice(&buf)
            .map_err(|e| io::Error::new(io::ErrorKind::InvalidData, format!("Bad manifest: {e}")))?
    };
    if manifest.format_version != FORMAT_VERSION {
        return Err(io::Error::new(
            io::ErrorKind::InvalidData,
            format!("Unsupported .podrace-run format version {}", manifest.format_version),
        ));
    }
    let temp = tempfile::tempdir()?;
    let mut out_paths = Vec::with_capacity(manifest.segments.len());
    for seg in &manifest.segments {
        if seg.entry.contains("..") || seg.entry.starts_with('/') || seg.entry.starts_with('\\') {
            return Err(io::Error::new(
                io::ErrorKind::InvalidData,
                "Invalid segment path in run archive.",
            ));
        }
        let mut entry = archive.by_name(&seg.entry).map_err(|_| {
            io::Error::new(
                io::ErrorKind::InvalidData,
                format!("Missing segment {} in run archive.", seg.entry),
            )
        })?;
        let filename = format!("{:02}_{}", seg.index + 1, sanitize_name(Path::new(&seg.original_name), "seg"));
        let dst = temp.path().join(filename);
        let mut out = File::create(&dst)?;
        let mut hasher = Sha256::new();
        let mut buf = [0u8; 65536];
        loop {
            let n = entry.read(&mut buf)?;
            if n == 0 {
                break;
            }
            hasher.update(&buf[..n]);
            out.write_all(&buf[..n])?;
        }
        out.flush()?;
        let got = format!("{:x}", hasher.finalize());
        if !seg.sha256.is_empty() && got != seg.sha256 {
            return Err(io::Error::new(
                io::ErrorKind::InvalidData,
                format!("Segment {} failed SHA-256 check (file modified or corrupt).", seg.index + 1),
            ));
        }
        out_paths.push(dst);
    }
    Ok((manifest, temp, out_paths))
}

/// Validates and copies an external `.podrace-run` archive into the appropriate replays folder.
pub fn import(src: &Path, gc_root: &Path, pc_root: &Path) -> io::Result<(CombinedRun, PathBuf)> {
    let (manifest, _temp, _paths) = extract_for_playback(src)?;
    let root = match manifest.platform {
        Platform::Gc => gc_root,
        Platform::Pc => pc_root,
    };
    fs::create_dir_all(root)?;
    let stem = src
        .file_stem()
        .and_then(|s| s.to_str())
        .filter(|s| !s.is_empty())
        .unwrap_or("combined-run");
    let mut dst = root.join(format!("{stem}.{EXTENSION}"));
    let mut n = 2;
    while dst.exists() {
        dst = root.join(format!("{stem}-{n}.{EXTENSION}"));
        n += 1;
    }
    fs::copy(src, &dst)?;
    let run = load(&dst).ok_or_else(|| {
        io::Error::new(io::ErrorKind::InvalidData, "Imported run archive could not be reopened.")
    })?;
    Ok((run, dst))
}

pub fn export(src: &Path, dst: &Path) -> io::Result<()> {
    if fs::canonicalize(src)? == fs::canonicalize(dst).unwrap_or_default() {
        return Err(io::Error::new(
            io::ErrorKind::InvalidInput,
            "That's the combined run itself. Choose another name or folder.",
        ));
    }
    fs::copy(src, dst)?;
    Ok(())
}

pub fn delete(path: &Path) -> io::Result<()> {
    fs::remove_file(path)
}

/// Lightweight metadata extracted from an already-loaded replay (or fast header/chunk scan) used
/// to pre-filter auto-chain candidates before doing any room/save I/O or SHA-256 hashing.
struct ChainCandidate {
    path: PathBuf,
    started: u64,
    frames: u32,
    size: u64,
    solo: bool,
    me: String,
    partner: String,
    version: String,
    link_compat: Option<u32>,
    extras: Vec<String>,
}

impl ChainCandidate {
    fn from_gc(replay: &replays::Replay) -> Self {
        let mut extras = replay.meta.mod_names();
        extras.extend(replay.code_names.iter().cloned());
        Self {
            path: replay.path.clone(),
            started: replay.meta.started,
            frames: replay.frames,
            size: replay.size,
            solo: replay.meta.solo,
            me: replay.meta.me.clone(),
            partner: replay.meta.partner.clone(),
            version: replay.meta.version.clone(),
            link_compat: replay.meta.link_compat,
            extras,
        }
    }

    fn from_pc(replay: &pc_replays::PcReplay) -> Self {
        let extras = replay
            .mods
            .iter()
            .map(|m| m.label_in(replay.meta.solo))
            .collect();
        Self {
            path: replay.path.clone(),
            started: replay.meta.started,
            frames: replay.frames,
            size: replay.size,
            solo: replay.meta.solo,
            me: replay.meta.me.clone(),
            partner: replay.meta.partner.clone(),
            version: replay.meta.version.clone(),
            link_compat: replay.meta.link_compat,
            extras,
        }
    }

    fn into_segment(
        self,
        rooms: Vec<replays::RoomSplit>,
        start_saves: BTreeMap<String, String>,
        end_saves: BTreeMap<String, String>,
    ) -> SegmentInfo {
        SegmentInfo {
            index: 0,
            entry: String::new(),
            original_name: String::new(),
            sha256: String::new(),
            started: self.started,
            frames: self.frames,
            size: self.size,
            solo: self.solo,
            me: self.me,
            partner: self.partner,
            version: self.version,
            link_compat: self.link_compat,
            extras: self.extras,
            rooms,
            start_saves,
            end_saves,
            continuity: Continuity::Start,
            continuity_note: "First segment".into(),
        }
    }
}

fn load_candidate(platform: Platform, path: &Path) -> Option<ChainCandidate> {
    match platform {
        Platform::Gc => replays::load(path).map(|r| ChainCandidate::from_gc(&r)),
        Platform::Pc => pc_replays::load_checked(path).ok().map(|r| ChainCandidate::from_pc(&r)),
    }
}

fn can_auto_chain_meta(prev: &ChainCandidate, cur: &ChainCandidate) -> bool {
    if prev.solo != cur.solo || prev.extras != cur.extras {
        return false;
    }
    if !prev.solo
        && !prev.partner.is_empty()
        && !cur.partner.is_empty()
        && prev.partner != cur.partner
    {
        return false;
    }
    if prev.started == 0 || cur.started < prev.started {
        return false;
    }
    let prev_end = prev.started.saturating_add((prev.frames / replays::FPS) as u64);
    cur.started <= prev_end.saturating_add(MAX_AUTO_CHAIN_GAP_SECS)
}

/// Fast auto-chain detection using already-loaded GameCube replays (skips extra I/O and SHA-256
/// for replays without a time-adjacent compatible neighbor).
pub fn detect_chains_from_gc(
    replays: &[replays::Replay],
    existing: &[CombinedRun],
) -> Vec<SuggestedChain> {
    let candidates: Vec<ChainCandidate> = replays.iter().map(ChainCandidate::from_gc).collect();
    detect_chains_from_candidates(Platform::Gc, candidates, existing)
}

/// Fast auto-chain detection using already-loaded PC replays (skips extra I/O and SHA-256 for
/// replays without a time-adjacent compatible neighbor).
pub fn detect_chains_from_pc(
    replays: &[pc_replays::PcReplay],
    existing: &[CombinedRun],
) -> Vec<SuggestedChain> {
    let candidates: Vec<ChainCandidate> = replays.iter().map(ChainCandidate::from_pc).collect();
    detect_chains_from_candidates(Platform::Pc, candidates, existing)
}

/// Scans chronological replays and suggests uncombined save-and-reset chains.
pub fn detect_chains(
    platform: Platform,
    replay_paths: &[PathBuf],
    existing: &[CombinedRun],
) -> Vec<SuggestedChain> {
    let candidates: Vec<ChainCandidate> = if replay_paths.len() >= 8 {
        let workers = std::thread::available_parallelism()
            .map(|n| n.get())
            .unwrap_or(1)
            .min(8)
            .min(replay_paths.len() / 4)
            .max(1);
        if workers <= 1 {
            replay_paths
                .iter()
                .filter_map(|p| load_candidate(platform, p))
                .collect()
        } else {
            let next = AtomicUsize::new(0);
            let mut indexed: Vec<(usize, ChainCandidate)> = std::thread::scope(|s| {
                let handles: Vec<_> = (0..workers)
                    .map(|_| {
                        s.spawn(|| {
                            let mut local = Vec::new();
                            loop {
                                let idx = next.fetch_add(1, Ordering::Relaxed);
                                if idx >= replay_paths.len() {
                                    break;
                                }
                                if let Some(cand) = load_candidate(platform, &replay_paths[idx]) {
                                    local.push((idx, cand));
                                }
                            }
                            local
                        })
                    })
                    .collect();
                let mut all = Vec::with_capacity(replay_paths.len());
                for h in handles {
                    all.extend(h.join().unwrap_or_default());
                }
                all
            });
            // Preserve caller order before the stable sort by `started`.
            indexed.sort_by_key(|(idx, _)| *idx);
            indexed.into_iter().map(|(_, c)| c).collect()
        }
    } else {
        replay_paths
            .iter()
            .filter_map(|p| load_candidate(platform, p))
            .collect()
    };
    detect_chains_from_candidates(platform, candidates, existing)
}

fn inspect_candidate_details(
    platform: Platform,
    path: &Path,
    frames: u32,
) -> (Vec<replays::RoomSplit>, BTreeMap<String, String>, BTreeMap<String, String>) {
    match platform {
        Platform::Gc => (
            replays::rooms(path).unwrap_or_default(),
            BTreeMap::new(),
            BTreeMap::new(),
        ),
        Platform::Pc => match pc_replays::chain_details(path, frames) {
            Ok(d) => (d.rooms, d.start_saves, d.end_saves),
            Err(_) => (Vec::new(), BTreeMap::new(), BTreeMap::new()),
        },
    }
}

fn detect_chains_from_candidates(
    platform: Platform,
    mut candidates: Vec<ChainCandidate>,
    existing: &[CombinedRun],
) -> Vec<SuggestedChain> {
    if candidates.len() < 2 {
        return Vec::new();
    }
    candidates.sort_by_key(|c| c.started);

    let n = candidates.len();
    let mut adj_ok = vec![false; n - 1];
    let mut need_inspect = vec![false; n];
    for k in 0..n - 1 {
        if can_auto_chain_meta(&candidates[k], &candidates[k + 1]) {
            adj_ok[k] = true;
            need_inspect[k] = true;
            need_inspect[k + 1] = true;
        }
    }

    let inspect_indices: Vec<usize> = (0..n).filter(|&k| need_inspect[k]).collect();
    if inspect_indices.is_empty() {
        return Vec::new();
    }

    // Only read rooms and save hashes for replays that have a time-adjacent compatible neighbor.
    let details_list: Vec<(usize, Vec<replays::RoomSplit>, BTreeMap<String, String>, BTreeMap<String, String>)> =
        if inspect_indices.len() >= 4 {
            let workers = std::thread::available_parallelism()
                .map(|n| n.get())
                .unwrap_or(1)
                .min(8)
                .min(inspect_indices.len() / 2)
                .max(1);
            if workers <= 1 {
                inspect_indices
                    .iter()
                    .map(|&idx| {
                        let (r, s, e) = inspect_candidate_details(
                            platform,
                            &candidates[idx].path,
                            candidates[idx].frames,
                        );
                        (idx, r, s, e)
                    })
                    .collect()
            } else {
                let next = AtomicUsize::new(0);
                std::thread::scope(|scope| {
                    let handles: Vec<_> = (0..workers)
                        .map(|_| {
                            scope.spawn(|| {
                                let mut local = Vec::new();
                                loop {
                                    let pos = next.fetch_add(1, Ordering::Relaxed);
                                    if pos >= inspect_indices.len() {
                                        break;
                                    }
                                    let idx = inspect_indices[pos];
                                    let (r, s, e) = inspect_candidate_details(
                                        platform,
                                        &candidates[idx].path,
                                        candidates[idx].frames,
                                    );
                                    local.push((idx, r, s, e));
                                }
                                local
                            })
                        })
                        .collect();
                    let mut all = Vec::with_capacity(inspect_indices.len());
                    for h in handles {
                        all.extend(h.join().unwrap_or_default());
                    }
                    all
                })
            }
        } else {
            inspect_indices
                .iter()
                .map(|&idx| {
                    let (r, s, e) = inspect_candidate_details(
                        platform,
                        &candidates[idx].path,
                        candidates[idx].frames,
                    );
                    (idx, r, s, e)
                })
                .collect()
        };

    let mut inspected: Vec<Option<(PathBuf, SegmentInfo)>> = vec![None; n];
    let mut cand_slots: Vec<Option<ChainCandidate>> = candidates.into_iter().map(Some).collect();
    for (idx, rooms, start_saves, end_saves) in details_list {
        if let Some(cand) = cand_slots[idx].take() {
            let path = cand.path.clone();
            inspected[idx] = Some((path, cand.into_segment(rooms, start_saves, end_saves)));
        }
    }

    let existing_sets: HashSet<Vec<String>> =
        existing.iter().map(CombinedRun::segment_hashes).collect();
    let mut sha_cache: Vec<Option<String>> = vec![None; n];

    let hash_indices_parallel = |indices: &[usize],
                                 inspected: &[Option<(PathBuf, SegmentInfo)>],
                                 sha_cache: &mut [Option<String>]| {
        let missing: Vec<usize> = indices
            .iter()
            .copied()
            .filter(|&idx| sha_cache[idx].is_none())
            .collect();
        if missing.is_empty() {
            return;
        }
        let workers = std::thread::available_parallelism()
            .map(|n| n.get())
            .unwrap_or(1)
            .min(8)
            .min(missing.len())
            .max(1);
        if workers <= 1 {
            for idx in missing {
                if let Some((path, _)) = &inspected[idx] {
                    sha_cache[idx] = sha256_file(path).ok();
                }
            }
            return;
        }
        let next = AtomicUsize::new(0);
        let results: Vec<(usize, Option<String>)> = std::thread::scope(|scope| {
            let handles: Vec<_> = (0..workers)
                .map(|_| {
                    scope.spawn(|| {
                        let mut local = Vec::new();
                        loop {
                            let pos = next.fetch_add(1, Ordering::Relaxed);
                            if pos >= missing.len() {
                                break;
                            }
                            let idx = missing[pos];
                            let hash = inspected[idx]
                                .as_ref()
                                .and_then(|(path, _)| sha256_file(path).ok());
                            local.push((idx, hash));
                        }
                        local
                    })
                })
                .collect();
            let mut all = Vec::with_capacity(missing.len());
            for h in handles {
                all.extend(h.join().unwrap_or_default());
            }
            all
        });
        for (idx, hash) in results {
            sha_cache[idx] = hash;
        }
    };

    let build_suggestion = |chain_paths: Vec<PathBuf>,
                            chain_segs: &[SegmentInfo],
                            hashes: Vec<String>|
     -> SuggestedChain {
        let total_frames = chain_segs
            .iter()
            .fold(0u32, |acc, s| acc.saturating_add(s.frames));
        let any_percent = compute_any_percent(chain_segs);
        let overall = overall_continuity(chain_segs);
        let title = if any_percent.is_some() {
            format!("Any% Run ({} segments)", chain_segs.len())
        } else {
            format!("Save & Reset Run ({} segments)", chain_segs.len())
        };
        let summary = match (&any_percent, overall) {
            (Some(ap), Continuity::SaveVerified) => format!(
                "{} segments · Any% {} · Save verified",
                chain_segs.len(),
                replays::format_split_time(ap.gameplay_frames)
            ),
            (Some(ap), _) => format!(
                "{} segments · Any% {} · {}",
                chain_segs.len(),
                replays::format_split_time(ap.gameplay_frames),
                overall.label()
            ),
            (None, _) => format!(
                "{} segments · {} · {}",
                chain_segs.len(),
                replays::duration(total_frames),
                overall.label()
            ),
        };
        SuggestedChain {
            platform,
            paths: chain_paths,
            sha256s: hashes,
            title,
            total_frames,
            any_percent,
            overall_continuity: overall,
            summary,
        }
    };

    let mut chains = Vec::new();
    let mut deferred: Vec<(Vec<usize>, Vec<PathBuf>, Vec<SegmentInfo>)> = Vec::new();
    let mut i = 0;
    while i < n {
        if i + 1 >= n || !adj_ok[i] {
            i += 1;
            continue;
        }
        let Some((first_path, first_seg)) = &inspected[i] else {
            i += 1;
            continue;
        };
        let mut chain_indices = vec![i];
        let mut chain_paths = vec![first_path.clone()];
        let mut chain_segs = vec![first_seg.clone()];
        let mut j = i + 1;
        while j < n && adj_ok[j - 1] {
            let Some((cand_path, cand)) = &inspected[j] else {
                break;
            };
            let prev = chain_segs.last().unwrap();
            if !can_auto_chain(prev, cand) {
                break;
            }
            let (status, note) = evaluate_continuity(prev, cand);
            if matches!(status, Continuity::Mismatch) {
                break;
            }
            // If PC ending/starting save hashes exist on both sides, only auto-suggest verified matches.
            if !prev.end_saves.is_empty()
                && !cand.start_saves.is_empty()
                && status != Continuity::SaveVerified
            {
                break;
            }
            let mut next = cand.clone();
            next.index = chain_segs.len();
            next.continuity = status;
            next.continuity_note = note;
            chain_indices.push(j);
            chain_paths.push(cand_path.clone());
            chain_segs.push(next);
            j += 1;
            // Stop extending a chain once Darth Maul Any% end is reached.
            if chain_segs.last().unwrap().rooms.iter().any(|r| {
                r.kind == replays::RoomKind::RunEnd && r.flags & replays::ROOM_FLAG_MAUL_END != 0
            }) {
                break;
            }
        }
        if chain_segs.len() >= 2 {
            let has_save_verified = chain_segs[1..]
                .iter()
                .all(|s| s.continuity == Continuity::SaveVerified);
            let has_continue_or_end = chain_segs[1..].iter().any(|s| {
                s.rooms.iter().any(|r| {
                    matches!(r.kind, replays::RoomKind::Continue | replays::RoomKind::RunEnd)
                })
            });
            let first_has_story = chain_segs[0].rooms.iter().any(|r| {
                r.kind == replays::RoomKind::NewGame || (r.is_room() && r.level >= 0 && r.level < 123)
            });
            if has_save_verified || (first_has_story && has_continue_or_end) {
                if existing_sets.is_empty() {
                    // Nothing to deduplicate against: defer SHA-256 so all accepted chains can be
                    // hashed together in parallel at the end.
                    deferred.push((chain_indices, chain_paths, chain_segs));
                    i = j;
                    continue;
                }
                hash_indices_parallel(&chain_indices, &inspected, &mut sha_cache);
                let mut hashes = Vec::with_capacity(chain_indices.len());
                let mut hash_ok = true;
                for &seg_idx in &chain_indices {
                    match &sha_cache[seg_idx] {
                        Some(h) => hashes.push(h.clone()),
                        None => {
                            hash_ok = false;
                            break;
                        }
                    }
                }
                if hash_ok && !existing_sets.contains(&hashes) {
                    chains.push(build_suggestion(chain_paths, &chain_segs, hashes));
                    i = j;
                    continue;
                }
            }
        }
        i += 1;
    }

    if !deferred.is_empty() {
        let mut all_indices: Vec<usize> = deferred
            .iter()
            .flat_map(|(idxs, _, _)| idxs.iter().copied())
            .collect();
        all_indices.sort_unstable();
        all_indices.dedup();
        hash_indices_parallel(&all_indices, &inspected, &mut sha_cache);
        for (chain_indices, chain_paths, chain_segs) in deferred {
            let mut hashes = Vec::with_capacity(chain_indices.len());
            let mut hash_ok = true;
            for &seg_idx in &chain_indices {
                match &sha_cache[seg_idx] {
                    Some(h) => hashes.push(h.clone()),
                    None => {
                        hash_ok = false;
                        break;
                    }
                }
            }
            if hash_ok {
                chains.push(build_suggestion(chain_paths, &chain_segs, hashes));
            }
        }
    }
    chains
}

fn can_auto_chain(prev: &SegmentInfo, cur: &SegmentInfo) -> bool {
    if prev.solo != cur.solo || prev.extras != cur.extras {
        return false;
    }
    if !prev.solo && !prev.partner.is_empty() && !cur.partner.is_empty() && prev.partner != cur.partner {
        return false;
    }
    // A fresh New Game starts a new run rather than continuing the previous one.
    if cur.rooms.iter().any(|r| r.kind == replays::RoomKind::NewGame) {
        return false;
    }
    if prev.started == 0 || cur.started < prev.started {
        return false;
    }
    let prev_end = prev.started.saturating_add((prev.frames / replays::FPS) as u64);
    cur.started <= prev_end.saturating_add(MAX_AUTO_CHAIN_GAP_SECS)
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::pc_saves;

    fn encode_rooms(entries: &[(u32, u32, i32, u8, u8, &str)]) -> Vec<u8> {
        let mut payload = Vec::new();
        for &(start, end, level, kind, flags, name) in entries {
            payload.extend_from_slice(&start.to_le_bytes());
            payload.extend_from_slice(&end.to_le_bytes());
            payload.extend_from_slice(&level.to_le_bytes());
            payload.push(kind);
            payload.push(flags);
            payload.push(name.len() as u8);
            payload.push(0);
            payload.extend_from_slice(name.as_bytes());
        }
        payload
    }

    fn make_pc_segment(
        dir: &Path,
        started: u64,
        frames: u32,
        start_save_byte: u8,
        end_save_byte: Option<u8>,
        rooms: &[(u32, u32, i32, u8, u8, &str)],
    ) -> PathBuf {
        let mut saves = pc_saves::Saves::new();
        saves.insert("lsw_0/LSW.BIN".into(), vec![start_save_byte; 532]);
        saves.insert("lsw_0/CODE.BIN".into(), vec![0u8; 4]);
        let meta = pc_replays::PcMeta {
            version: "0.8.7".into(),
            link_compat: Some(101),
            started,
            solo: true,
            me: "Ellie".into(),
            ..Default::default()
        };
        let path = pc_replays::create(dir, &meta, &[], &saves).unwrap();
        let mut bytes = fs::read(&path).unwrap();
        let mut crc = u32::from_le_bytes(bytes[bytes.len() - 4..].try_into().unwrap());
        let mut append = |tag: u8, payload: &[u8]| {
            let mut head = [0u8; 5];
            head[0] = tag;
            head[1..5].copy_from_slice(&(payload.len() as u32).to_le_bytes());
            let mut h = crc32fast::Hasher::new_with_initial(crc);
            h.update(&head);
            h.update(payload);
            crc = h.finalize();
            bytes.extend_from_slice(&head);
            bytes.extend_from_slice(payload);
            bytes.extend_from_slice(&crc.to_le_bytes());
        };
        // Minimal valid FRAMES chunk.
        let mut frames_payload = Vec::new();
        frames_payload.extend_from_slice(&1u32.to_le_bytes());
        frames_payload.extend_from_slice(&(frames as u16).to_le_bytes());
        frames_payload.extend_from_slice(&1u16.to_le_bytes());
        for _ in 0..frames {
            frames_payload.extend_from_slice(&0u16.to_le_bytes());
            frames_payload.extend_from_slice(&0u16.to_le_bytes());
        }
        frames_payload.extend_from_slice(&1u32.to_le_bytes());
        frames_payload.extend_from_slice(&0x12345678u32.to_le_bytes());
        append(0x03, &frames_payload);
        if !rooms.is_empty() {
            append(0x0b, &encode_rooms(rooms));
        }
        if let Some(b) = end_save_byte {
            let lsw_hash = format!("{:x}", Sha256::digest(vec![b; 532]));
            let code_hash = format!("{:x}", Sha256::digest(vec![0u8; 4]));
            let json = serde_json::json!({
                "slots": {
                    "lsw_0/LSW.BIN": lsw_hash,
                    "lsw_0/CODE.BIN": code_hash,
                }
            })
            .to_string();
            append(0x0c, json.as_bytes());
        }
        let mut footer = Vec::new();
        footer.extend_from_slice(&frames.to_le_bytes());
        footer.extend_from_slice(&1u32.to_le_bytes());
        footer.extend_from_slice(b"ENDP");
        append(0x04, &footer);
        fs::write(&path, bytes).unwrap();
        path
    }

    #[test]
    fn combines_pc_save_and_reset_any_percent_run_with_verified_continuity() {
        let dir = tempfile::tempdir().unwrap();
        let seg1 = make_pc_segment(
            dir.path(),
            1_700_000_000,
            600,
            0x01,
            Some(0x22), // Saved Episode II completion
            &[
                (60, 0, 124, 3, 1, "New Game"),
                (120, 420, 52, 1, 1, "Kamino · Room 1"),
                (420, 540, 55, 2, 1, "Kamino · Boss"),
            ],
        );
        let seg2 = make_pc_segment(
            dir.path(),
            1_700_000_020, // 10s reset gap after seg1 ended at +10s
            900,
            0x22, // Exact SHA-256 match with seg1 ending save!
            Some(0x33),
            &[
                (30, 0, 123, 5, 0, "Continue"),
                (100, 500, 44, 1, 1, "Darth Maul · Room 1"),
                (500, 810, 49, 2, 1, "Darth Maul · Boss"),
                (810, 0, 49, 4, 3, "Darth Maul (Any% End)"),
            ],
        );

        let suggestions = detect_chains(Platform::Pc, &[seg2.clone(), seg1.clone()], &[]);
        assert_eq!(suggestions.len(), 1);
        assert_eq!(suggestions[0].overall_continuity, Continuity::SaveVerified);
        let ap = suggestions[0].any_percent.as_ref().unwrap();
        // (600 - 60) + 810 = 1350 frames = 22.50 s
        assert_eq!(ap.gameplay_frames, 1350);
        // RTA: (1_700_000_020 + 810/60) - (1_700_000_000 + 60/60) = 32 s
        assert_eq!(ap.rta_secs, Some(32));

        let run = create(dir.path(), Platform::Pc, &[seg1.clone(), seg2.clone()], None).unwrap();
        assert_eq!(run.overall_continuity(), Continuity::SaveVerified);
        assert_eq!(run.all_rooms().len(), 4);
        assert_eq!(run.all_rooms()[0].segment_index, 0);
        assert_eq!(run.all_rooms()[2].segment_index, 1);
        assert_eq!(run.all_rooms()[2].run_frame, 540 + 100);

        // Once saved, detect_chains stops re-suggesting the same pair.
        assert!(detect_chains(Platform::Pc, &[seg1, seg2], &[run.clone()]).is_empty());

        // Reload and extract verify SHA-256 cleanly.
        let reloaded = load(&run.path).unwrap();
        assert_eq!(reloaded.manifest.segments.len(), 2);
        let (manifest, _tmp, extracted) = extract_for_playback(&run.path).unwrap();
        assert_eq!(manifest.segments.len(), 2);
        assert_eq!(extracted.len(), 2);
        assert!(extracted[0].is_file() && extracted[1].is_file());
    }

    #[test]
    fn flags_save_hash_mismatch_on_tampered_or_spliced_save() {
        let dir = tempfile::tempdir().unwrap();
        let seg1 = make_pc_segment(
            dir.path(),
            1_700_000_000,
            600,
            0x01,
            Some(0x22),
            &[(60, 0, 124, 3, 1, "New Game")],
        );
        let seg2 = make_pc_segment(
            dir.path(),
            1_700_000_020,
            600,
            0x99, // Different save file!
            Some(0xaa),
            &[(30, 0, 123, 5, 0, "Continue")],
        );
        // Must NOT auto-suggest a mismatched chain.
        assert!(detect_chains(Platform::Pc, &[seg1.clone(), seg2.clone()], &[]).is_empty());

        let preview = preview_manifest(Platform::Pc, &[seg1, seg2], Some("Suspect")).unwrap();
        assert_eq!(preview.segments[1].continuity, Continuity::Mismatch);
        assert!(preview.segments[1].continuity_note.contains("changed"));
    }

    fn make_gc_segment(
        dir: &Path,
        started: u64,
        frames: u32,
        rooms: &[(u32, u32, i32, u8, u8, &str)],
    ) -> PathBuf {
        let meta = replays::Meta {
            version: "0.8.7".into(),
            link_compat: Some(101),
            started,
            solo: true,
            me: "Ellie".into(),
            ..Default::default()
        };
        let path = replays::create(dir, &meta, None).unwrap();
        let mut file = fs::OpenOptions::new().append(true).open(&path).unwrap();
        let mut write_chunk = |tag: u8, payload: &[u8]| {
            file.write_all(&[tag]).unwrap();
            file.write_all(&(payload.len() as u32).to_le_bytes()).unwrap();
            file.write_all(payload).unwrap();
        };
        let mut fp = Vec::new();
        fp.extend_from_slice(&0u32.to_le_bytes());
        fp.extend_from_slice(&(frames as u16).to_le_bytes());
        fp.extend_from_slice(&[2, 0]);
        write_chunk(0x03, &fp);
        if !rooms.is_empty() {
            write_chunk(replays::TAG_ROOMS, &encode_rooms(rooms));
        }
        let mut footer = Vec::new();
        footer.extend_from_slice(&frames.to_le_bytes());
        footer.extend_from_slice(b"ENDR");
        write_chunk(0x04, &footer);
        path
    }

    #[test]
    fn combines_gamecube_segments_and_round_trips_import_export() {
        let dir = tempfile::tempdir().unwrap();
        let seg1 = make_gc_segment(
            dir.path(),
            1_700_100_000,
            1200,
            &[
                (120, 0, 124, 3, 1, "New Game"),
                (240, 1000, 88, 1, 1, "Chancellor · Room 1"),
            ],
        );
        let seg2 = make_gc_segment(
            dir.path(),
            1_700_100_035,
            1500,
            &[
                (60, 0, 123, 5, 0, "Continue"),
                (180, 1320, 44, 2, 1, "Darth Maul · Boss"),
                (1320, 0, 49, 4, 3, "Darth Maul (Any% End)"),
            ],
        );

        let chains = detect_chains(Platform::Gc, &[seg1.clone(), seg2.clone()], &[]);
        assert_eq!(chains.len(), 1);
        assert_eq!(chains[0].overall_continuity, Continuity::MetadataChecked);
        let ap = chains[0].any_percent.as_ref().unwrap();
        assert_eq!(ap.gameplay_frames, (1200 - 120) + 1320);

        let run = create(dir.path(), Platform::Gc, &[seg1, seg2], Some("GC Any%")).unwrap();
        let exported = dir.path().join("shared.podrace-run");
        export(&run.path, &exported).unwrap();

        let gc_dst = tempfile::tempdir().unwrap();
        let pc_dst = tempfile::tempdir().unwrap();
        let (imported, imported_path) = import(&exported, gc_dst.path(), pc_dst.path()).unwrap();
        assert!(imported_path.starts_with(gc_dst.path()));
        assert_eq!(imported.manifest.title, "GC Any%");
        assert_eq!(list(gc_dst.path(), Platform::Gc).len(), 1);
        assert!(list(pc_dst.path(), Platform::Pc).is_empty());
    }

    #[test]
    fn single_pass_inspect_and_fast_chain_detection_preserve_parity() {
        let dir = tempfile::tempdir().unwrap();

        // GC: standalone + active 2-segment chain + truncated tail file + corrupt file.
        let gc_solo = make_gc_segment(
            dir.path(),
            1_700_000_000,
            600,
            &[(60, 0, 124, 3, 1, "New Game")],
        );
        let gc_a = make_gc_segment(
            dir.path(),
            1_700_050_000,
            1200,
            &[(60, 0, 124, 3, 1, "New Game"), (120, 900, 2, 1, 1, "Neg")],
        );
        let gc_b = make_gc_segment(
            dir.path(),
            1_700_050_030,
            1200,
            &[
                (30, 0, 123, 5, 0, "Continue"),
                (1000, 0, 49, 4, 3, "Darth Maul (Any% End)"),
            ],
        );
        // Append trailing garbage after footer on a copy to verify single-pass SHA-256 drains EOF.
        let gc_trailing = dir.path().join("trailing.podrace");
        let mut raw_gc = fs::read(&gc_solo).unwrap();
        raw_gc.extend_from_slice(&[0x03, 0xff, 0x00, 0x00, 0x00, 0x11, 0x22]);
        fs::write(&gc_trailing, &raw_gc).unwrap();
        assert_eq!(
            inspect_segment(Platform::Gc, &gc_trailing, 0).unwrap().sha256,
            sha256_file(&gc_trailing).unwrap()
        );

        let corrupt_gc = dir.path().join("corrupt.podrace");
        fs::write(&corrupt_gc, b"NOT_A_REPLAY").unwrap();

        let gc_loaded = replays::list(dir.path());
        let gc_paths: Vec<PathBuf> = vec![
            corrupt_gc,
            gc_b.clone(),
            gc_solo.clone(),
            gc_a.clone(),
        ];
        let gc_from_paths = detect_chains(Platform::Gc, &gc_paths, &[]);
        let gc_from_loaded = detect_chains_from_gc(&gc_loaded, &[]);
        assert_eq!(gc_from_paths.len(), 1);
        assert_eq!(gc_from_loaded.len(), 1);
        assert_eq!(gc_from_loaded[0].paths, gc_from_paths[0].paths);
        assert_eq!(gc_from_loaded[0].sha256s, gc_from_paths[0].sha256s);
        assert_eq!(gc_from_loaded[0].any_percent, gc_from_paths[0].any_percent);

        // PC: 3-segment save-verified chain + standalone + truncated tail SHA-256 check + existing dedup.
        let pc_dir = tempfile::tempdir().unwrap();
        let pc_solo = make_pc_segment(
            pc_dir.path(),
            1_700_000_000,
            600,
            0x01,
            Some(0x02),
            &[(60, 0, 124, 3, 1, "New Game")],
        );
        let pc_1 = make_pc_segment(
            pc_dir.path(),
            1_700_100_000,
            600,
            0x01,
            Some(0x11),
            &[(60, 0, 124, 3, 1, "New Game"), (120, 500, 52, 1, 1, "Kamino")],
        );
        let pc_2 = make_pc_segment(
            pc_dir.path(),
            1_700_100_020,
            600,
            0x11,
            Some(0x22),
            &[(30, 0, 123, 5, 0, "Continue"), (100, 500, 2, 1, 1, "Neg")],
        );
        let pc_3 = make_pc_segment(
            pc_dir.path(),
            1_700_100_040,
            600,
            0x22,
            Some(0x33),
            &[
                (30, 0, 123, 5, 0, "Continue"),
                (500, 0, 49, 4, 3, "Darth Maul (Any% End)"),
            ],
        );
        let pc_trailing = pc_dir.path().join("trailing.podrace-pc");
        let mut raw_pc = fs::read(&pc_solo).unwrap();
        raw_pc.extend_from_slice(&[0x03, 0xff, 0x00, 0x00, 0x00, 0xde, 0xad]);
        fs::write(&pc_trailing, &raw_pc).unwrap();
        assert_eq!(
            inspect_segment(Platform::Pc, &pc_trailing, 0).unwrap().sha256,
            sha256_file(&pc_trailing).unwrap()
        );

        let pc_loaded: Vec<_> = [&pc_3, &pc_solo, &pc_1, &pc_2]
            .into_iter()
            .map(|p| pc_replays::load_checked(p).unwrap())
            .collect();
        let pc_paths = vec![pc_3.clone(), pc_solo, pc_1.clone(), pc_2.clone()];
        let pc_from_paths = detect_chains(Platform::Pc, &pc_paths, &[]);
        let pc_from_loaded = detect_chains_from_pc(&pc_loaded, &[]);
        assert_eq!(pc_from_paths.len(), 1);
        assert_eq!(pc_from_loaded.len(), 1);
        assert_eq!(pc_from_loaded[0].paths, vec![pc_1.clone(), pc_2.clone(), pc_3.clone()]);
        assert_eq!(pc_from_loaded[0].sha256s, pc_from_paths[0].sha256s);
        assert_eq!(pc_from_loaded[0].overall_continuity, Continuity::SaveVerified);

        // If [pc_1, pc_2, pc_3] is already combined, non-empty `existing` dedup path suppresses it
        // cleanly and still matches `detect_chains`.
        let combined = create(pc_dir.path(), Platform::Pc, &[pc_1, pc_2, pc_3], None).unwrap();
        let after_paths = detect_chains(Platform::Pc, &pc_paths, &[combined.clone()]);
        let after_loaded = detect_chains_from_pc(&pc_loaded, &[combined]);
        assert_eq!(after_paths.len(), after_loaded.len());
        assert_eq!(
            after_paths.iter().map(|c| &c.sha256s).collect::<Vec<_>>(),
            after_loaded.iter().map(|c| &c.sha256s).collect::<Vec<_>>()
        );
    }
}
