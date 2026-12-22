# PC release plan

**Goal:** Podrace PC 1.0. Two players with the Japanese 1.0 PC release of *LEGO Star Wars* open a
room, link over ordinary home connections, and play Episode I in co-op from a new game to the end
on Windows. No desync stops the run, and neither player feels the link.

Work goes in this order. Each step has an exit, and the next one waits for it.

| Step | What | State |
|---|---|---|
| 1 | Finish performance | Next |
| 2 | Real test: Windows and Linux, two networks ([#171](https://github.com/ellierocks767/podrace/issues/171)) | After 1 |
| 3 | Runs that are easy to verify | After 2 |
| 4 | Full Episode I run, then 1.0 | After 3 |

## What a change may do

Podrace PC is for real speedruns, so a change must be felt by runners without changing what they run.

- **Yes:** lower input delay, steadier frames, better presentation, faster recovery from a slow
  frame, less waiting for the partner.
- **Never:** skip or shorten any part of the game, including fades, cutscenes and loading screens.
- **Practice only:** anything that changes the game itself, such as the Baby menu.
- **Solo and co-op alike** where possible, so the two don't play differently.

These shipped differences from the stock game need a moderator's answer before 1.0:

| Difference | Where | If moderators object |
|---|---|---|
| The opening movies don't play | Co-op only, before the title screen | Restore them and link after they end |
| A slow frame never makes one step move things further, so tricks that need lag act differently | Solo and co-op | Decide with them; rollback needs the fixed step |
| Some loads finish at once instead of in the background | Co-op only | Measure against stock first (step 1) |

## Where it stands

Built and released as of beta 0.7.35:

- **Rooms:** PC rooms, host saves for both players, quick restart, ping display and replays.
- **Link:** direct UDP with hole punching and reconnect. There is no relay.
- **Rollback:** up to 8 steps, through play, pauses, saves, cutscenes and fades. Corrections are
  smoothed on screen only.
- **Display:** DXVK by default on Windows, at most one queued frame, a precise 60 fps clock, vblank
  steering, a fixed step and hitch catch-up.
- **Diagnostics:** every run logs frame times, input-to-present, rollbacks, waits and the first part
  of the level to differ.

Checked, with no differences between the games: 20,400 frames of Windows against Wine, and 4,200
frames at a 107 ms round trip with 2% simulated loss.

**Not checked by anyone yet:** drawing, DXVK, pacing or input delay on a Windows PC with a GPU, a
connection between two real networks, and any timing of the stock game to compare with. The Windows
runs so far were on a VM that draws nothing.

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

## Step 1: finish performance

Measure first. Each item below starts with a number, and a change ships only if it improves that
number without making another one worse. Items marked *suspected* come from reading the code; if the
measurement says there's no problem, close the item and write that down.

- [ ] **Stock baseline.** Time the stock game with the same instruments: a mode that measures but
  changes nothing about pacing, step, loads or presentation. Record input-to-present and
  present-to-present at 60 Hz, plus 120 and 144 Hz where a display allows, and load times for the
  same rooms. Software timing stops at `Present`, so say so and don't claim click-to-photon numbers.
- [ ] **Other refresh rates.** Vblank steering only works when the refresh rate is a whole multiple
  of 60 Hz. At 144, 165 or 75 Hz the game uses the plain clock, so frames stay on screen for uneven
  times. Find the best presentation for these and for variable refresh.
- [ ] **Two clocks at once.** *Suspected:* in co-op, the faster game is slowed by 1 ms a step
  (`lead` in `link.c`) while vblank steering pulls it back to its own display. Test two displays
  that differ slightly, such as 59.94 and 60 Hz, for long enough to drift by several frames.
- [ ] **Delay on longer connections.** *Suspected:* Auto always picks 1 frame in rollback, and both
  that and the longer delay for held steps are fixed when the link starts. Measure waits, rollback
  depth and corrections at 30, 60, 100, 150 and 200 ms with jitter, then decide whether Auto should
  rise with the connection or adapt during a run.
- [ ] **Replay cost.** Time a worst-case 8-step rollback in the busiest levels on the slowest machine
  available. Snapshot, restore and replay must fit in the frame with the normal step.
- [ ] **Room changes.** The last step out of a room and the load after it wait for the partner, about
  25–125 ms per load. The game can't undo them, so look for ways to overlap the wait with loading.
  The loading screen and fade stay at their stock length.
- [ ] **Synchronous loads.** Compare co-op load times with stock for the same rooms. If they are
  faster than stock, record by how much for the moderators.

Exit, with the numbers written into this file:

- Input-to-present is at least one refresh lower than stock at 60 Hz, solo and co-op.
- Frames average 16.7 ms without drift, and 99% of gameplay frames are within 1 ms of the refresh
  they were meant for where the rate is a multiple of 60 Hz. Other rates have a recorded target.
- At a 100 ms round trip with 2% loss, a 10-minute run has no wait over 25 ms during gameplay.
- An 8-step rollback finishes within one 16.7 ms frame on the slowest machine tested.
- The 8-step sync test and the 107 ms Windows–Wine run still show no differences.
- The stock baseline and the same measurements of Podrace can be run by a player on Windows from a
  release build, without developer tools, and end in a log they can send.

These numbers come from Linux and, for anything that doesn't draw, the headless Windows VM. People
do the testing on Windows with a GPU, in step 2. Agents don't start the GPU passthrough VM for it.

## Step 2: the real test

Ellie, or other players, test on real Windows. Ellie's own setup is Star on Windows and Surface on
Linux. They play on two separate networks, first *Negotiations*, then on through
Episode I. Swap host and guest once.

- [ ] On Windows first, solo: the game draws through DXVK, windowed and fullscreen, and survives
  Alt+Tab. Stock and Podrace are measured on the same display, and step 1's targets hold there.
- [ ] Both launchers connect without help, apart from the firewall prompt.
- [ ] Quick restart, a short network drop and a pause all recover.
- [ ] Neither player reports a freeze, a delay they can feel or something that looks wrong.
- [ ] Logs from both machines (*Settings → Emulator → Export logs…*) agree with what they felt.

Exit: an hour of play with no desync and nothing reported that is still unexplained. Every problem
gets its own issue with both logs and its frame number.

## Step 3: runs that are easy to verify

- [ ] Ask the moderators about the table above, and what they need to see in a recording.
- [ ] A leaderboard setting that turns off practice tools and shows it is on, with the Podrace
  version and both players' settings, somewhere a recording captures.
- [ ] Apply what the moderators decide.

Exit: a moderator can tell from a video which version and settings a run used.

## Step 4: 1.0

- [ ] One full Episode I co-op run from a new game, on Windows, between two networks, with no desync
  that stops it.
- [ ] The guide covers setup, the firewall prompt and what differs from the stock game.

## After 1.0

- Instant room retries, for practice only. Not tried yet.
- A relay for players whose networks can't connect directly.

## Notes for contributors

- Podrace's PC support ships under GPL-2.0-or-later. Cantina is Ellie's, so its code may be ported
  into Podrace. Each PR names what it ported, and third-party code keeps its own notice.
- The PC symbol map comes from lsw1-decomp (`tools/pc_jp_symbols.py`).
- A change to what the PC game runs in co-op bumps `LINK_COMPAT` once in the same PR.
- Tests and how to run them: [Launcher/README.md](../Launcher/README.md).
