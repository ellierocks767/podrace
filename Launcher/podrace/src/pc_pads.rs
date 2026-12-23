// SPDX-License-Identifier: GPL-2.0-or-later
//! The controllers the PC game can read, for its controls page. The game's own runner reports them
//! (`podrace-pc.exe --pads`, Launcher/pc/pads.c), so on Linux they're the ones Wine gives the game,
//! in the same slots.

use std::io::{BufRead, BufReader};
use std::process::{Child, Command, Stdio};
use std::sync::{Arc, Mutex};

use crate::pc_input::DEVICES;

#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Pad {
    pub vendor: u16,
    /// The button codes held now, a bit each (Launcher/pc/pads.h).
    pub held: u32,
}

impl Pad {
    /// What to call an XInput controller.
    pub fn maker(&self) -> &'static str {
        match self.vendor {
            0x045e => "Xbox controller",
            0x054c => "PlayStation controller",
            0x057e => "Nintendo controller",
            0x28de => "Steam controller",
            0x2dc8 => "8BitDo controller",
            _ => "Controller",
        }
    }
}

/// The GameCube adapter, for when its ports can't be read.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub enum Adapter {
    #[default]
    None,
    Ready,
    /// It isn't on WinUSB.
    NoDriver,
    /// Another program has it.
    Busy,
}

#[derive(Clone, Debug, Default, PartialEq)]
pub struct Seen {
    /// Every device has been looked for.
    pub ready: bool,
    /// By device number, less one (crate::pc_input::device).
    pub pads: [Option<Pad>; DEVICES as usize],
    pub adapter: Adapter,
    /// Controllers the system has that the game can't read.
    pub others: Vec<String>,
    pub error: Option<String>,
}

impl Seen {
    fn read(&mut self, line: &str) {
        let line = line.trim_end();
        if let Some(names) = line.strip_prefix("others") {
            self.others = names
                .split('\t')
                .filter(|n| !n.is_empty())
                .map(str::to_owned)
                .collect();
            return;
        }
        let words: Vec<&str> = line.split(' ').collect();
        let slot = |n: &str| {
            n.parse::<usize>()
                .ok()
                .filter(|n| (1..=DEVICES.into()).contains(n))
                .map(|n| n - 1)
        };
        match words[..] {
            ["ready"] => self.ready = true,
            ["adapter", state] => {
                self.adapter = match state {
                    "ready" => Adapter::Ready,
                    "driver" => Adapter::NoDriver,
                    "busy" => Adapter::Busy,
                    _ => Adapter::None,
                }
            }
            ["gone", n] => {
                if let Some(slot) = slot(n) {
                    self.pads[slot] = None;
                }
            }
            ["pad", n, vendor, _, held] => {
                if let (Some(slot), Ok(vendor), Ok(held)) = (
                    slot(n),
                    u16::from_str_radix(vendor, 16),
                    u32::from_str_radix(held, 16),
                ) {
                    self.pads[slot] = Some(Pad { vendor, held });
                }
            }
            _ => {}
        }
    }
}

#[derive(Default)]
struct Shared {
    seen: Seen,
    child: Option<Child>,
    stopped: bool,
}

/// Watches the controllers until it's dropped.
pub struct Watcher(Arc<Mutex<Shared>>);

impl Watcher {
    /// `command` makes the runner's command. It runs off the UI thread, since Wine's first setup
    /// is slow.
    pub fn start(
        command: impl FnOnce() -> Result<Command, String> + Send + 'static,
        wake: Arc<dyn Fn() + Send + Sync>,
    ) -> Self {
        let shared = Arc::new(Mutex::new(Shared::default()));
        let thread = shared.clone();
        std::thread::spawn(move || {
            let result = command().and_then(|command| watch(command, &thread, &wake));
            thread.lock().unwrap().seen = Seen {
                error: Some(result.err().unwrap_or_else(|| "the check stopped.".into())),
                ..Seen::default()
            };
            wake();
        });
        Self(shared)
    }

    pub fn seen(&self) -> Seen {
        self.0.lock().unwrap().seen.clone()
    }
}

impl Drop for Watcher {
    fn drop(&mut self) {
        let mut shared = self.0.lock().unwrap();
        shared.stopped = true;
        // Wait too: an update can't replace the runner while it's open.
        if let Some(mut child) = shared.child.take() {
            let _ = child.kill();
            let _ = child.wait();
        }
    }
}

fn watch(
    mut command: Command,
    shared: &Mutex<Shared>,
    wake: &Arc<dyn Fn() + Send + Sync>,
) -> Result<(), String> {
    #[cfg(windows)]
    {
        use std::os::windows::process::CommandExt;
        const CREATE_NO_WINDOW: u32 = 0x0800_0000;
        command.creation_flags(CREATE_NO_WINDOW);
    }
    let output = {
        let mut shared = shared.lock().unwrap();
        if shared.stopped {
            return Ok(());
        }
        // The runner closes when stdin does, so it can't outlive the launcher.
        let mut child = command
            .stdin(Stdio::piped())
            .stdout(Stdio::piped())
            .stderr(Stdio::null())
            .spawn()
            .map_err(|e| e.to_string())?;
        let output = child.stdout.take();
        shared.child = Some(child);
        output
    };
    for line in output.into_iter().flat_map(|o| BufReader::new(o).lines()) {
        let Ok(line) = line else { break };
        shared.lock().unwrap().seen.read(&line);
        wake();
    }
    // Taken first, so a drop never waits on this thread's wait.
    let child = shared.lock().unwrap().child.take();
    if let Some(mut child) = child {
        let _ = child.kill();
        let _ = child.wait();
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn runner_lines_become_controllers() {
        let mut seen = Seen::default();
        for line in [
            "pad 1 045e 0b13 00000000\r",
            "pad 3 0000 0000 00201000",
            "pad 12 0000 0000 00000010",
            "adapter busy",
            "others\tDualSense",
            "ready",
        ] {
            seen.read(line);
        }
        assert!(seen.ready);
        assert_eq!(seen.pads[0].unwrap().maker(), "Xbox controller");
        assert_eq!(seen.pads[2].unwrap().held, 1 << 21 | 1 << 12);
        assert_eq!(seen.pads[11].unwrap().held, 1 << 4);
        assert_eq!(seen.adapter, Adapter::Busy);
        assert_eq!(seen.others, ["DualSense"]);
        for line in ["gone 1", "others", "gone 12", "pad 13 0 0 0", "adapter none", "gone 0", "pad 2 x y z", ""] {
            seen.read(line);
        }
        assert_eq!(seen.pads.iter().flatten().count(), 1);
        assert_eq!(seen.adapter, Adapter::None);
        assert!(seen.others.is_empty());
    }
}
