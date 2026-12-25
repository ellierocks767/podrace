//! Runners' shared shader lists (Launcher/cloudflare/src/shaders.ts).
//!
//! The game writes each shader it compiles to a UID cache in `User/Cache`, and compiles everything
//! listed there before its first frame, so a shader seen once never stutters again. Podrace fetches
//! the shaders runners have shared and adds them to that cache before each game starts, and, for a
//! runner who agreed to share, sends what their game compiled after each run.
//!
//! The files hold only the shaders' descriptions (vertex layouts, TEV stages, blend modes): no names,
//! saves or inputs.

use std::collections::HashSet;
use std::path::{Path, PathBuf};
use std::time::Duration;

use crate::settings::DEFAULT_SERVER;

const GAME: &str = "GL5E4F";

/// A UID cache this sharing knows: its file in `User/Cache` and the header the emulator writes,
/// which must match exactly (another emulator version's records mean something else).
struct Kind {
    suffix: &'static str,
    header: &'static [u8],
    record: usize,
    /// The format the server files it under.
    format: &'static str,
    valid_record: fn(&[u8]) -> bool,
}

/// "PUID", GX_PIPELINE_UID_VERSION 9; records are sizeof(SerializedGXPipelineUid) as GCC and Clang
/// lay it out. See `KINDS` for Windows.
const PIPELINES: Kind = Kind {
    suffix: "uidcache",
    header: &[0x50, 0x55, 0x49, 0x44, 9, 0, 0, 0],
    record: 566,
    format: "9",
    valid_record: valid_pipeline,
};
/// "ECPY", EFB_COPY_UID_VERSION 1, sizeof(TextureConversionShaderGen::UidData) 5.
const EFB_COPIES: Kind = Kind {
    suffix: "efbcopy.uidcache",
    header: &[0x45, 0x43, 0x50, 0x59, 1, 0, 0, 0, 5, 0, 0, 0],
    record: 5,
    format: "1:5",
    valid_record: |_| true,
};
/// Whether this platform has shaders to share, so whether to ask about it (see `KINDS`).
pub const SHARED: bool = !cfg!(windows);

/// The caches shared on this platform. MSVC pads the bitfields in a pipeline record (636 bytes, not
/// 566) under the same header, so a Windows cache read as `PIPELINES` is cut into garbage. Its EFB
/// copy records are 8 bytes, not 5, and say so, so they never match either. Until the emulator writes
/// one layout everywhere, Windows shares nothing.
#[cfg(not(windows))]
const KINDS: &[&Kind] = &[&PIPELINES, &EFB_COPIES];
#[cfg(windows)]
const KINDS: &[&Kind] = &[&EFB_COPIES];

/// Records per upload, as the server takes them.
const UPLOAD_BATCH: usize = 500;

impl Kind {
    fn file(&self) -> String {
        format!("{GAME}.{}", self.suffix)
    }

    /// The whole records of a cache file of this kind, or None for another kind or version.
    fn records<'a>(&self, bytes: &'a [u8]) -> Option<Vec<&'a [u8]>> {
        let body = bytes.strip_prefix(self.header)?;
        Some(
            body.chunks_exact(self.record)
                .filter(|record| (self.valid_record)(record))
                .collect(),
        )
    }
}

/// Whether a record is a pipeline the game could have written. The emulator compiles whatever its
/// cache lists and crashes on nonsense. Launcher/cloudflare/src/shaders.ts makes the same check.
///
/// SerializedGXPipelineUid in format 9:
///     0  PortableVertexDeclaration: a four-byte stride, then 15 AttributeFormats of 16 bytes
///   244  vertex_shader_uid_data (28 bytes)
///   272  geometry_shader_uid_data (1 byte)
///   273  pixel_shader_uid_data (281 bytes): num_values, 13 bytes of state, 16 TEV stages of 16
///        bytes, 8 bytes of lighting
///   554  rasterization, depth and blending state
fn valid_pipeline(record: &[u8]) -> bool {
    let attributes = record[4..244].chunks_exact(16).all(|attribute| {
        let enabled = attribute[12];
        let integer = attribute[13];
        let component_type = u32::from_le_bytes(attribute[..4].try_into().unwrap());
        let components = u32::from_le_bytes(attribute[4..8].try_into().unwrap());
        enabled <= 1
            && integer <= 1
            && (enabled == 0 || (component_type <= 7 && (1..=4).contains(&components)))
    });
    // All three shaders take the same texture coordinates, at most 8.
    let texgens = record[278] >> 4;
    let same_texgens = texgens <= 8 && record[246] & 0xf == texgens && record[272] & 0xf == texgens;
    // num_values is where the used TEV stages end, or the whole struct with per-pixel lighting.
    let num_values = u32::from_le_bytes(record[273..277].try_into().unwrap());
    let stages = u32::from(record[279] & 0xf) + 1;
    attributes && same_texgens && (num_values == 17 + 16 * stages || num_values == 281)
}

fn base_url() -> String {
    std::env::var("PODRACE_SHADER_SERVER").unwrap_or_else(|_| format!("https://{DEFAULT_SERVER}"))
}

fn agent() -> ureq::Agent {
    ureq::Agent::config_builder()
        .timeout_global(Some(Duration::from_secs(30)))
        .http_status_as_error(false)
        .user_agent(concat!("podrace/", env!("CARGO_PKG_VERSION")))
        .build()
        .into()
}

/// Where the shared lists and the record of what was sent are kept.
fn dir(data: &Path) -> PathBuf {
    data.join("Shaders")
}

/// FNV-1a: a stable fingerprint of a record, to remember what was sent.
fn fingerprint(record: &[u8]) -> u64 {
    record.iter().fold(0xcbf2_9ce4_8422_2325, |h, &b| {
        (h ^ u64::from(b)).wrapping_mul(0x0000_0100_0000_01b3)
    })
}

fn write_atomic(path: &Path, bytes: &[u8]) -> std::io::Result<()> {
    let tmp = path.with_extension("tmp");
    std::fs::write(&tmp, bytes)?;
    std::fs::rename(&tmp, path)
}

/// Fetches the shared lists into `data`/Shaders. Off the UI thread; a failure keeps the last copy.
pub fn fetch(data: &Path) {
    let dir = dir(data);
    if std::fs::create_dir_all(&dir).is_err() {
        return;
    }
    let agent = agent();
    for kind in KINDS {
        let file = kind.file();
        let path = dir.join(&file);
        let etag_path = dir.join(format!("{file}.etag"));
        let url = format!("{}/shaders/{file}?format={}", base_url(), kind.format);
        let mut request = agent.get(&url);
        let etag = std::fs::read_to_string(&etag_path).unwrap_or_default();
        if path.is_file() && !etag.is_empty() {
            request = request.header("If-None-Match", etag.trim());
        }
        let Ok(mut response) = request.call() else {
            continue;
        };
        if response.status() != 200 {
            continue;
        }
        let new_etag = response
            .headers()
            .get("etag")
            .and_then(|v| v.to_str().ok())
            .unwrap_or_default()
            .to_string();
        let Ok(bytes) = response
            .body_mut()
            .with_config()
            .limit(32 * 1024 * 1024)
            .read_to_vec()
        else {
            continue;
        };
        if kind.records(&bytes).is_none() || write_atomic(&path, &bytes).is_err() {
            continue;
        }
        let _ = write_atomic(&etag_path, new_etag.as_bytes());
    }
}

/// Adds the shared shaders the game's cache in `user`/Cache doesn't have yet, before a game starts.
/// The game compiles everything in its cache before its first frame.
pub fn merge(data: &Path, user: &Path) {
    for kind in KINDS {
        let shared = dir(data).join(kind.file());
        let bytes = std::fs::read(&shared).unwrap_or_default();
        let records = kind.records(&bytes).unwrap_or_default();
        let cache = user.join("Cache").join(kind.file());
        if let Err(e) = merge_into(kind, &cache, &records) {
            eprintln!(
                "podrace: couldn't add shared shaders to {}: {e}",
                cache.display()
            );
        }
    }
}

/// Merges valid records and repairs malformed records or a torn tail in the local cache.
fn merge_into(kind: &Kind, path: &Path, records: &[&[u8]]) -> std::io::Result<usize> {
    let existing = match std::fs::read(path) {
        Ok(bytes) => Some(bytes),
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => None,
        Err(e) => return Err(e),
    };
    let local = match &existing {
        Some(bytes) => match kind.records(bytes) {
            Some(records) => records,
            None => return Ok(0),
        },
        None => Vec::new(),
    };
    let mut seen: HashSet<&[u8]> = local.iter().copied().collect();
    let new: Vec<_> = records.iter().copied().filter(|r| seen.insert(r)).collect();
    let keep = kind.header.len() + local.len() * kind.record;
    let needs_repair = existing.as_ref().is_some_and(|bytes| bytes.len() != keep);
    if new.is_empty() && !needs_repair {
        return Ok(0);
    }
    if let Some(dir) = path.parent() {
        std::fs::create_dir_all(dir)?;
    }
    let mut out = Vec::with_capacity(keep + new.len() * kind.record);
    out.extend_from_slice(kind.header);
    for record in local.into_iter().chain(new.iter().copied()) {
        out.extend_from_slice(record);
    }
    write_atomic(path, &out)?;
    Ok(new.len())
}

/// Sends what the game in `user` compiled that the shared lists and the shipped seed (`sys`, the
/// emulator's Sys folder) don't have, and that this install hasn't sent before. Off the UI thread.
pub fn share(data: &Path, user: &Path, sys: Option<&Path>) {
    let dir = dir(data);
    if std::fs::create_dir_all(&dir).is_err() {
        return;
    }
    let agent = agent();
    for kind in KINDS {
        let file = kind.file();
        let Ok(bytes) = std::fs::read(user.join("Cache").join(&file)) else {
            continue;
        };
        let Some(records) = kind.records(&bytes) else {
            continue;
        };
        let known = |path: PathBuf| -> HashSet<u64> {
            std::fs::read(path)
                .ok()
                .and_then(|b| {
                    kind.records(&b)
                        .map(|r| r.into_iter().map(fingerprint).collect())
                })
                .unwrap_or_default()
        };
        let mut skip = known(dir.join(&file));
        if let Some(sys) = sys {
            skip.extend(known(sys.join("Orca/ShaderUIDs").join(&file)));
        }
        let sent_path = dir.join(format!("{file}.sent"));
        let mut sent: HashSet<u64> = std::fs::read_to_string(&sent_path)
            .unwrap_or_default()
            .lines()
            .filter_map(|l| u64::from_str_radix(l, 16).ok())
            .collect();
        let mut fresh: Vec<&[u8]> = Vec::new();
        let mut batch_seen = HashSet::new();
        for r in records {
            let f = fingerprint(r);
            if !skip.contains(&f) && !sent.contains(&f) && batch_seen.insert(f) {
                fresh.push(r);
            }
        }
        let url = format!("{}/shaders/{file}", base_url());
        for batch in fresh.chunks(UPLOAD_BATCH) {
            let mut body = kind.header.to_vec();
            for r in batch {
                body.extend_from_slice(r);
            }
            let ok = agent
                .post(&url)
                .header("Content-Type", "application/octet-stream")
                .send(&body[..])
                .is_ok_and(|r| r.status() == 200);
            if !ok {
                break;
            }
            sent.extend(batch.iter().map(|r| fingerprint(r)));
            let lines: String = sent.iter().map(|f| format!("{f:016x}\n")).collect();
            let _ = write_atomic(&sent_path, lines.as_bytes());
        }
    }
}

/// Whether this player has a shader cache worth asking to share.
pub fn has_cache(user: &Path) -> bool {
    SHARED && user.join("Cache").join(PIPELINES.file()).is_file()
}

/// The emulator's Sys folder, where the shipped seed is.
pub fn sys_dir(emulator: &Path) -> Option<PathBuf> {
    let sys = emulator.parent()?.join("Sys");
    sys.is_dir().then_some(sys)
}

#[cfg(test)]
mod tests {
    use super::*;

    /// A valid record told apart by its last byte: a pipeline has one TEV stage and nothing else.
    fn record(kind: &Kind, seed: u8) -> Vec<u8> {
        let mut record = vec![0; kind.record];
        if kind.suffix == PIPELINES.suffix {
            record[273] = 33;
        }
        record[kind.record - 1] = seed;
        record
    }

    fn cache(kind: &Kind, seeds: &[u8]) -> Vec<u8> {
        let mut out = kind.header.to_vec();
        for &s in seeds {
            out.extend(record(kind, s));
        }
        out
    }

    #[test]
    fn formats_match_the_shipped_seed() {
        let seeds = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../Data/Sys/Orca/ShaderUIDs");
        for kind in [&PIPELINES, &EFB_COPIES] {
            let bytes = std::fs::read(seeds.join(kind.file())).unwrap();
            let records = kind.records(&bytes).expect("the seed's header matches");
            assert!(!records.is_empty());
            assert_eq!(
                bytes.len(),
                kind.header.len() + records.len() * kind.record,
                "{} has whole records",
                kind.file()
            );
        }
    }

    #[test]
    fn merge_appends_only_missing_records_and_cuts_a_torn_tail() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("Cache").join(PIPELINES.file());
        let shared = cache(&PIPELINES, &[1, 2, 3]);
        let shared = PIPELINES.records(&shared).unwrap();

        // No cache yet: the shared records become it.
        assert_eq!(merge_into(&PIPELINES, &path, &shared).unwrap(), 3);
        assert_eq!(std::fs::read(&path).unwrap(), cache(&PIPELINES, &[1, 2, 3]));

        // A cache with some of them and a torn last record.
        let mut torn = cache(&PIPELINES, &[2, 9]);
        torn.extend([7; 100]);
        std::fs::write(&path, &torn).unwrap();
        assert_eq!(merge_into(&PIPELINES, &path, &shared).unwrap(), 2);
        assert_eq!(
            std::fs::read(&path).unwrap(),
            cache(&PIPELINES, &[2, 9, 1, 3])
        );

        // Nothing new: the file is left alone.
        assert_eq!(merge_into(&PIPELINES, &path, &shared).unwrap(), 0);

        // Another version's cache isn't touched.
        let mut other = cache(&PIPELINES, &[4]);
        other[4] = 8;
        std::fs::write(&path, &other).unwrap();
        assert_eq!(merge_into(&PIPELINES, &path, &shared).unwrap(), 0);
        assert_eq!(std::fs::read(&path).unwrap(), other);
    }

    #[test]
    fn malformed_pipeline_records_are_filtered_and_removed_from_local_cache() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join(PIPELINES.file());
        let mut damaged = cache(&PIPELINES, &[1, 2, 3]);
        let start = PIPELINES.header.len() + PIPELINES.record;
        damaged[start + 4 + 12] = 1; // Enabled position with zero components.
        assert_eq!(PIPELINES.records(&damaged).unwrap().len(), 2);
        std::fs::write(&path, damaged).unwrap();

        assert_eq!(merge_into(&PIPELINES, &path, &[]).unwrap(), 0);
        assert_eq!(std::fs::read(&path).unwrap(), cache(&PIPELINES, &[1, 3]));
    }

    /// 0.7.45 crashed at boot on these: a Windows game's 636-byte records cut every 566 bytes.
    #[test]
    fn a_windows_cache_has_no_valid_records() {
        let seeds = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../Data/Sys/Orca/ShaderUIDs");
        let seed = std::fs::read(seeds.join(PIPELINES.file())).unwrap();
        let mut windows = PIPELINES.header.to_vec();
        for r in PIPELINES.records(&seed).unwrap() {
            // The same UID as MSVC lays it out: wider bitfield units, so padding after the geometry
            // UID, the pixel UID's state and in every TEV stage.
            windows.extend_from_slice(&r[..273]);
            windows.extend([0; 3]);
            let stages = u32::from(r[279] & 0xf) + 1;
            windows.extend((20 + 20 * stages).to_le_bytes());
            windows.extend_from_slice(&r[277..290]);
            windows.extend([0; 3]);
            for stage in r[290..546].chunks_exact(16) {
                windows.extend_from_slice(stage);
                windows.extend([0; 4]);
            }
            windows.extend_from_slice(&r[546..]);
        }
        assert_eq!((windows.len() - 8) % 636, 0);
        assert!(PIPELINES.records(&windows).unwrap().is_empty());
    }

    #[test]
    fn records_refuse_other_kinds() {
        let efb = cache(&EFB_COPIES, &[1, 2]);
        assert_eq!(EFB_COPIES.records(&efb).unwrap().len(), 2);
        assert!(PIPELINES.records(&efb).is_none());
    }

    /// Against a local Worker (`npm run dev` in Launcher/cloudflare), which trusts a sent
    /// CF-Connecting-IP: PODRACE_SHADER_SERVER=http://127.0.0.1:8787 cargo test -- --ignored
    #[test]
    #[ignore]
    fn round_trip_through_a_local_server() {
        let base = std::env::var("PODRACE_SHADER_SERVER").expect("PODRACE_SHADER_SERVER");
        let data = tempfile::tempdir().unwrap();
        let user = tempfile::tempdir().unwrap();
        let other = tempfile::tempdir().unwrap();
        let stamp = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .unwrap()
            .as_nanos() as u64;
        // Records no other run sent: a pipeline record and an EFB copy record from the stamp.
        let mut pipeline = record(&PIPELINES, 0);
        pipeline[558..].copy_from_slice(&stamp.to_le_bytes());
        let mut copy = vec![0u8; EFB_COPIES.record];
        copy[..5].copy_from_slice(&stamp.to_le_bytes()[..5]);
        std::fs::create_dir_all(user.path().join("Cache")).unwrap();
        for (kind, rec) in [(&PIPELINES, &pipeline), (&EFB_COPIES, &copy)] {
            let mut file = kind.header.to_vec();
            file.extend_from_slice(rec);
            std::fs::write(user.path().join("Cache").join(kind.file()), &file).unwrap();
        }

        // This runner shares; a second sends the same, from another address.
        share(data.path(), user.path(), None);
        for kind in KINDS {
            let sent =
                std::fs::read_to_string(dir(data.path()).join(format!("{}.sent", kind.file())));
            assert_eq!(sent.unwrap().lines().count(), 1, "{} was sent", kind.file());
            let body = std::fs::read(user.path().join("Cache").join(kind.file())).unwrap();
            let status = agent()
                .post(&format!("{base}/shaders/{}", kind.file()))
                .header("CF-Connecting-IP", "10.9.9.9")
                .send(&body[..])
                .unwrap()
                .status();
            assert_eq!(status, 200);
        }
        // Sharing again sends nothing new.
        share(data.path(), user.path(), None);

        // Another player fetches the lists, and the next game start adds them to their cache.
        let fresh = tempfile::tempdir().unwrap();
        fetch(fresh.path());
        merge(fresh.path(), other.path());
        for (kind, rec) in [(&PIPELINES, &pipeline), (&EFB_COPIES, &copy)] {
            let cache = std::fs::read(other.path().join("Cache").join(kind.file())).unwrap();
            let records = kind.records(&cache).unwrap();
            assert!(
                records.contains(&&rec[..]),
                "{} got the shared record",
                kind.file()
            );
        }
        // A second fetch is answered from the ETag.
        fetch(fresh.path());
    }
}
