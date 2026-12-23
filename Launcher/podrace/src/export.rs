//! "Export logs": one zip a runner can send after a bad run, with the emulator's logs (which hold
//! the link's counters each way), the launcher's settings without the TURN login, the launcher's
//! own messages and the versions.

use std::io::{Read, Seek, SeekFrom, Write};
use std::path::Path;

use crate::settings::{Dirs, Settings};

/// A log over this is cut to its last part: the end of a run is what explains how it ended.
const MAX_LOG_BYTES: u64 = 8 * 1024 * 1024;

/// Dolphin's config files worth sending: the options a run used. Others can hold logins.
const CONFIG_FILES: [&str; 2] = ["Dolphin.ini", "GFX.ini"];

/// The settings as they'd be shared: the TURN login left out.
fn redacted(settings: &Settings) -> String {
    let mut s = settings.clone();
    if !s.turn_user.is_empty() {
        s.turn_user = "(set, not exported)".into();
    }
    if !s.turn_pass.is_empty() {
        s.turn_pass = "(set, not exported)".into();
    }
    serde_json::to_string_pretty(&s).unwrap_or_default()
}

/// A file's contents, or its last MAX_LOG_BYTES with a note at the top that the start was cut.
fn tail(path: &Path) -> std::io::Result<Vec<u8>> {
    let mut file = std::fs::File::open(path)?;
    let size = file.metadata()?.len();
    let mut out = Vec::new();
    if size > MAX_LOG_BYTES {
        out.extend_from_slice(
            format!(
                "[Podrace: the first {} bytes were cut]\n",
                size - MAX_LOG_BYTES
            )
            .as_bytes(),
        );
        file.seek(SeekFrom::Start(size - MAX_LOG_BYTES))?;
    }
    file.read_to_end(&mut out)?;
    Ok(out)
}

/// Writes the zip to `to`; returns how many files went in.
pub fn write(
    to: &Path,
    dirs: &Dirs,
    settings: &Settings,
    launcher_log: &[String],
) -> Result<usize, String> {
    let file =
        std::fs::File::create(to).map_err(|e| format!("couldn't create {}: {e}", to.display()))?;
    let mut zip = zip::ZipWriter::new(file);
    let options = zip::write::SimpleFileOptions::default()
        .compression_method(zip::CompressionMethod::Deflated);
    let mut count = 0;
    let mut add =
        |zip: &mut zip::ZipWriter<std::fs::File>, name: &str, data: &[u8]| -> Result<(), String> {
            zip.start_file(name, options)
                .and_then(|()| zip.write_all(data).map_err(Into::into))
                .map_err(|e| format!("couldn't write {name}: {e}"))?;
            count += 1;
            Ok(())
        };

    let about = format!(
        "Podrace {}\nOS: {} {}\nEmulator: {}\nUser folder: {}\n",
        crate::VERSION,
        std::env::consts::OS,
        std::env::consts::ARCH,
        crate::game::find_emulator(settings)
            .map(|p| p.display().to_string())
            .unwrap_or_else(|| "not found".into()),
        dirs.user.display(),
    );
    add(&mut zip, "about.txt", about.as_bytes())?;
    add(&mut zip, "settings.json", redacted(settings).as_bytes())?;
    let mut messages = launcher_log.join("\n");
    messages.push('\n');
    add(&mut zip, "launcher.txt", messages.as_bytes())?;

    if let Ok(entries) = std::fs::read_dir(dirs.user.join("Logs")) {
        let mut paths: Vec<_> = entries
            .filter_map(Result::ok)
            .map(|e| e.path())
            .filter(|p| p.is_file())
            .collect();
        paths.sort();
        for path in paths {
            let Some(name) = path.file_name().and_then(|n| n.to_str()) else {
                continue;
            };
            if let Ok(data) = tail(&path) {
                add(&mut zip, &format!("Logs/{name}"), &data)?;
            }
        }
    }
    // The PC game's, with earlier runs' and its minidumps (never over MAX_LOG_BYTES).
    for path in crate::pc::log_files(&dirs.data) {
        let Some(name) = path.file_name().and_then(|n| n.to_str()) else {
            continue;
        };
        if let Ok(data) = tail(&path) {
            add(&mut zip, &format!("Logs/{name}"), &data)?;
        }
    }
    for name in CONFIG_FILES {
        if let Ok(data) = std::fs::read(dirs.user.join("Config").join(name)) {
            add(&mut zip, &format!("Config/{name}"), &data)?;
        }
    }
    zip.finish()
        .map_err(|e| format!("couldn't finish the zip: {e}"))?;
    Ok(count)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn zips_logs_and_settings_without_the_turn_login() {
        let dir = tempfile::tempdir().unwrap();
        let dirs = Dirs {
            config: dir.path().join("config"),
            data: dir.path().join("data"),
            user: dir.path().join("user"),
        };
        std::fs::create_dir_all(&dirs.data).unwrap();
        std::fs::create_dir_all(dirs.user.join("Logs")).unwrap();
        std::fs::create_dir_all(dirs.user.join("Config")).unwrap();
        std::fs::write(dirs.data.join("pc-run.log"), "Podrace PC: ok\n").unwrap();
        std::fs::write(dirs.data.join("pc-game.3.log"), "Podrace PC: crash: here\n").unwrap();
        std::fs::write(dirs.data.join("pc-game.3.dmp"), "MDMP").unwrap();
        std::fs::write(
            dirs.user.join("Logs/podrace-run.log"),
            "Link at the end: 3 links built",
        )
        .unwrap();
        std::fs::write(dirs.user.join("Config/GFX.ini"), "[Settings]").unwrap();
        std::fs::write(
            dirs.user.join("Config/RetroAchievements.ini"),
            "ApiToken = secret",
        )
        .unwrap();
        let settings = Settings {
            turn_user: "runner".into(),
            turn_pass: "hunter2".into(),
            ..Settings::default()
        };
        let out = dir.path().join("logs.zip");
        let count = write(&out, &dirs, &settings, &["Linked.".into()]).unwrap();
        assert_eq!(count, 8);

        let mut zip = zip::ZipArchive::new(std::fs::File::open(&out).unwrap()).unwrap();
        let mut read = |name: &str| {
            let mut text = String::new();
            zip.by_name(name)
                .unwrap()
                .read_to_string(&mut text)
                .unwrap();
            text
        };
        assert!(read("Logs/podrace-run.log").contains("3 links built"));
        assert!(read("Logs/pc-run.log").contains("Podrace PC: ok"));
        assert!(read("Logs/pc-game.3.log").contains("crash: here"));
        assert_eq!(read("Logs/pc-game.3.dmp"), "MDMP");
        assert_eq!(read("launcher.txt"), "Linked.\n");
        assert!(read("about.txt").contains(crate::VERSION));
        let json = read("settings.json");
        assert!(!json.contains("hunter2") && !json.contains("runner"));
        assert_eq!(read("Config/GFX.ini"), "[Settings]");
        assert!(zip.by_name("Config/RetroAchievements.ini").is_err());
    }

    #[test]
    fn cuts_a_long_log_to_its_end() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("big.log");
        let mut data = vec![b'a'; (MAX_LOG_BYTES + 10) as usize];
        data.extend_from_slice(b"the end");
        std::fs::write(&path, &data).unwrap();
        let out = tail(&path).unwrap();
        assert!(out.starts_with(b"[Podrace: the first 17 bytes were cut]\n"));
        assert!(out.ends_with(b"the end"));
    }
}
