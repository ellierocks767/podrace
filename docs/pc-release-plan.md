# PC release plan

**Goal:** Podrace PC 1.0. Two players with the Japanese 1.0 PC release of *LEGO Star Wars* open a
Podrace room, link their games over ordinary home connections, and play the story in co-op with
rollback. A desync never costs them a level, and the link costs no time they can feel.

Podrace's PC support is written for Podrace under GPL-2.0-or-later. Cantina is closed source: its
docs may inform the design, but no Cantina code is copied. The PC symbol map comes from
lsw1-decomp (`tools/pc_jp_symbols.py`).

## Done

- **PC page** (#160): finds and checks the Japanese 1.0 install, runs it through Wine off Windows,
  plays solo.
- **Runner and hooks** (#161): `podrace-pc.exe` starts the game with `podrace-pc.dll` loaded. The DLL
  checks the bytes it patches, refuses other builds, and caps the game at 60 fps.
- **Display** (#162): windowed mode and a saved resolution, applied on device creation and reset.
- **Controls** (#163): keyboard and XInput bindings for each player, fed to the game's pad reader.

## How the launcher and the game talk

The PC runner uses the same contract as the emulator, so rooms treat both alike.

- The launcher starts `podrace-pc.exe` with `PODRACE_PC_LINK=1`, `PODRACE_PC_SEAT` (0 host, 1 guest),
  `PODRACE_PC_RUN` (the run id from `Start`), `PODRACE_PC_ME` and `PODRACE_PC_PEER` (the ids `Joined`
  and `Peer` gave), and `PODRACE_PC_DELAY` (0 adaptive, 1–6 fixed). Display and input variables stay
  as they are. Without `PODRACE_PC_LINK` the game plays solo, as today.
- The runner writes `lk <json>` lines on stdout: `{"signal": …}` for the other game's link (the
  launcher forwards it through the room unread and keeps it out of logs), and
  `{"status": "connecting" | "playing" | "ended", "detail": …}`.
- The launcher writes `lk {"signal": …}` lines on stdin with the other game's signals, and
  `lk {"stop": "<reason>"}` to end the run. The runner passes these to the DLL.
- A room only starts when both players run the same game: the PC page sends
  `PlayerInfo.game = "pc-jp-1.0"`, and the lobby refuses a GameCube player and a PC player together.

## Milestones

Each milestone ships as one or more PRs against `main`. A milestone that changes what the PC game
runs in co-op bumps `LINK_COMPAT` once.

### PC-1: online co-op, delay-based

The first playable online PC co-op. Lockstep with input delay, no rollback yet.

- [ ] Rooms for PC: the PC page can open and join rooms, ready up and start, with the lobby,
  chat and the game check above. The launcher runs the PC game in link mode and relays its
  signals and status (launcher side).
- [ ] The game link: a UDP link in `podrace-pc.dll`, set up through the signals above (each side
  offers its local and server-reflexive addresses and the run id, then punches through). Both
  games advance one frame only with both players' input for it, at the pad read (`ReadPads`,
  0x456830). Each player's local bindings fill their own seat's pad (game side).
- [ ] Desync check: both games hash the game state at intervals and log the first frame that
  differs.
- [ ] A local pair: a script that runs two linked games under Wine on one machine and checks
  that they agree for a scripted walk.

Exit: two launchers on star play the first level of Episode I linked through a local room server,
with 0 frames that differ.

### PC-2: rollback

- [ ] Save and restore the game's state: the image's writable sections and the game's heap,
  excluding process-local state (CRT, Direct3D, DirectInput, audio handles).
- [ ] GGPO-style rollback on the pad read, with side effects (sound, disk) held back on predicted
  frames.
- [ ] Sync test: re-simulate every frame k steps back and compare hashes, in the hub and two levels.

Exit: the pair script passes at k = 8 with simulated 60 ms latency and 1% loss.

### PC-3: reach

- [ ] Native Windows: both seats on one Windows PC, then Windows against Wine.
- [ ] A real WAN run between two networks.
- [ ] Reconnect after a short drop.
- [ ] Release packaging: both release zips carry the PC runner and DLL, and the guide covers the
  PC page.

### PC 1.0

A full Episode I run in co-op from a new game over a real WAN, on Windows, with no desync that stops
the run.
