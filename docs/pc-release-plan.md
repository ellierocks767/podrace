# PC release plan

**Goal:** Podrace PC 1.0. Two players with the Japanese 1.0 PC release of *LEGO Star Wars* open a
Podrace room, link their games over ordinary home connections, and play the story in co-op with
rollback. A desync never costs them a level, and the link costs no time they can feel.

Podrace's PC support ships under GPL-2.0-or-later. Cantina is Ellie's, so its code may be ported
into Podrace. Each PR names what it ported, and third-party code keeps its own notice. The PC symbol
map comes from lsw1-decomp (`tools/pc_jp_symbols.py`).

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

- [x] Rooms for PC: the PC page can open and join rooms, ready up and start, with the lobby,
  chat and the game check above. The launcher runs the PC game in link mode and relays its
  signals and status (launcher side, #174).
- [x] The game link: a UDP link in `podrace-pc.dll`, set up through the signals above (each side
  offers its local and server-reflexive addresses and the run id, then punches through). Both
  games advance one frame only with both players' input for it, at the pad read (`ReadPads`,
  0x456830). Each player's local bindings fill their own seat's pad (game side).
- [x] Desync check: both games hash the game state at intervals and log the first frame that
  differs.
- [x] A local pair: a script that runs two linked games under Wine on one machine and checks
  that they agree for a scripted walk.

Exit: two launchers on star play the first level of Episode I linked through a local room server,
with 0 frames that differ.

### PC-F: feel

Lower latency and steadier frames than the retail game, solo and linked, so rollback's cost is
paid back. Ported from Cantina's display path. It runs alongside PC-1 and PC-2, and changes how
frames are paced and shown, never what a frame simulates.

- [x] Frame latency cap: after each real `Present`, an event query, and a wait on the previous
  frame's query, so at most one frame is queued on the GPU (`PODRACE_PC_MAX_FRAME_LATENCY`,
  default 1, 0 leaves queueing to the driver). A late GPU costs at most 50 ms a frame; after
  three in a row the cap rests, and returns only once the driver answers a query again.
- [x] Pacing: the 60 fps cap waits on a high-resolution waitable timer instead of `Sleep(1)`
  steps and a spin. When the display refreshes at a whole multiple of 60 Hz, each frame starts
  its measured work plus a margin ahead of a vblank (`D3DKMTWaitForVerticalBlankEvent`), so it
  shows at the next refresh. Other rates keep the plain clock. The process always asks for 1 ms
  timer resolution, covered or not: the game sleeps 1 to 3 ms on its main thread, which at
  Windows' default could cost a whole frame.
- [x] Input delay: pads are read as late in the frame as the game allows, and the press-to-present
  time is measured and logged.
- [x] Presentation: no driver-side VSync queue building up behind the cap; a frame that falls a
  refresh behind is dropped rather than queued.
- [x] Fixed step, solo too: the four simulation calls that read the frame clock (0x453be6,
  0x454f8b, 0x4587ff, 0x48ebd1 → 0x51f430) get the nominal 1/60 s step, as they already do
  linked, so a slow frame never moves things further in one step.
- [x] Hitch catch-up: after a slow frame, run the missed steps back to back, up to the game's own
  stall cap (0.1 s), and present only the caught-up frame, so a hitch costs no game time. Time
  spent waiting for the partner is not made up. The pacer's no-backlog rule then counts owed
  steps instead of dropping them. This is the same draw-without-present path rollback needs.
- [ ] Measurement: a `latency summary` in the trace log (GPU wait, present intervals, input scan
  to present) and a comparison against the stock game on real Windows at 60, 120 and 144 Hz.

Exit: on Windows, press-to-present is at least one refresh lower than the stock game at 60 Hz,
frame intervals hold 16.7 ms without drift, and a solo run looks and plays the same otherwise.

### PC-2: rollback

- [x] Save and restore the game's state: the image's writable sections and the game's heap,
  excluding process-local state (CRT, Direct3D, DirectInput, audio handles).
- [x] GGPO-style rollback on the pad read, with side effects (sound, disk) held back on predicted
  frames.
- [x] Sync test: re-simulate every frame k steps back and compare hashes, in the hub and two levels.

Exit: the pair script passes at k = 8 with simulated 60 ms latency and 1% loss.

### PC-3: reach

- [x] Native Windows: both seats on one Windows PC, then Windows against Wine. Run on a Windows VM
  with no GPU, so the game's own code ran natively but drew nothing: 6,780 frames with both seats
  on Windows, and a 20,400-frame soak against Wine, with no hash differences. Also 4,200 frames
  against Wine through menus, levels and cutscenes at a 107 ms round trip with 2% simulated
  loss, with no hash differences and no step over 25 ms during play on Windows. Drawing and input
  delay on a real Windows display are still to be checked.
- [ ] A real WAN run between two networks.
- [x] Reconnect after a short drop.
- [x] Release packaging: both release zips carry the PC runner and DLL, and the guide covers the
  PC page.

### PC 1.0

A full Episode I run in co-op from a new game over a real WAN, on Windows, with no desync that stops
the run.
