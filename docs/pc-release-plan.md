# PC release plan

**Goal:** Podrace PC 1.0. Two players with the Japanese 1.0 PC release of *LEGO Star Wars* open a
room, link over ordinary home connections, and play Episode I in co-op from a new game to the end
on Windows. No desync stops the run, and neither player feels the link.

Work goes in this order. Each step has an exit, and the next one waits for it.

| Step | What | State |
|---|---|---|
| 1 | Finish performance | Measured, targets still open |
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
| Level music and ambience don't play; cutscenes and sound effects do | Co-op only | Restore them once they play properly in co-op |
| A stick pushed fully to a corner runs, where stock can drop to a walk. No faster than keys, and players already do it with Steam Input or DS4Windows | Solo and co-op | Pass the stick through unshaped |
| Some loads finish at once instead of in the background | Co-op only | Measure against stock first (step 1) |

## Where it stands

Merged to `main` as of #203:

- **Rooms:** PC rooms, host saves for both players, quick restart, ping display and replays.
- **Link:** direct UDP with hole punching and reconnect. There is no relay.
- **Rollback:** up to 8 steps, through play, pauses, saves, cutscenes and fades. Corrections are
  smoothed on screen only.
- **Display:** a 4:3 picture on the desktop's own resolution, Windows' Direct3D (DXVK on Linux), at
  most one queued frame, a precise 60 fps clock, an even refresh rate, frames shown at the vblank, a fixed step and hitch catch-up.
- **Diagnostics:** every run logs frame times, input-to-present, rollbacks, waits, the first part
  of the level to differ, how the game ended, and where it was if it crashed or froze.

Checked, with no differences between the games: 20,400 frames of Windows against Wine, and 4,200
frames at a 107 ms round trip with 2% simulated loss.

**On a Windows PC with an RTX 3070 Ti,** 0.7.37 drew correctly through DXVK, but every frame went
through the desktop's compositor: 3,096 frames of play took 39 ms on average to appear, and 51 never
did. The player saw hitches. That is why Windows now always uses its own Direct3D.

**The same PC on #203** (165 Hz, G-Sync on, VSync on, exclusive fullscreen, solo, one player). The
numbers come from the release logs and end when Direct3D's Present returns, so they leave out GPU
time and the display.

| Picture | Gameplay frames | Within 1 ms | Frame p50 / p99 / worst ms | Pad to Present p50 / p99 / worst ms |
|---|---:|---:|---|---|
| 1920×1440 | 8,254 | 99.8% | 16.66 / 16.99 / 34.33 | 5.24 / 11.07 / 23.56 |
| 640×480 | 2,841 | 99.6% | 16.66 / 17.03 / 30.67 | 6.17 / 11.25 / 26.97 |

The player called pacing and camera great at 1920×1440, but characters looked less smooth than on
GameCube. 640×480 fixed that: "damn near the best experience" for speedrunning on PC. The game data
isn't the reason. All 845 GameCube character animations have the same bytes as the PC's, and so do
the settings in the 141 character files both have. A frame-by-frame recording at 1920×1440 showed
steady movement and a new pose every running frame. The likely reason is that a softer picture hides
the steps between frames, but GPU time hasn't been measured yet. Both versions' data also starts
jumps without blending, so the pose changes in one frame. That is the original look: leave it alone.

A few late frames remain. In five of the six examined, the time went into showing the picture, not
into the game's own work. The cause isn't known.

**Not checked by anyone yet:** matched stock timing, input delay against stock, and a connection
between two real networks.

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
- [x] **Delay on longer connections.** *Suspected:* Auto always picks 1 frame in rollback, and both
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

### Step 1 measurements on Star

Linux, Wine 11.23, Ryzen 7 3700X, RTX 3070 Ti, JP 1.0. The display was a hidden
desktop. Measurements end at the return from Direct3D Present. They cannot establish
click-to-photon delay, actual scanout, VRR behavior or native Windows GPU performance.
Percentiles are estimates from histograms. All triples below are p50 / p99 / worst in ms.

| Diner, stationary, exclusive 3420×1376, reported 60 Hz | Gameplay intervals | Mean | Frame ms | Pad sample to Present ms | Within 1 ms of 16.667 |
|---|---:|---:|---|---|---:|
| Stock, system D3D9 | 1,798 | 33.020 | 5.45 / 63.99 / 78.35 | 5.45 / 63.99 / 78.28 | 0% |
| Podrace before, DXVK | 2,023 | 16.667 | 16.66 / 17.07 / 20.21 | 1.20 / 1.74 / 4.83 | 99.90% |
| Stock repeat with Wine counter | 1,077 | 33.039 | 46.25 / 64.14 / 79.52 | 46.25 / 64.14 / 79.49 | 0% |
| Podrace after, diagnostics only | 1,971 | 16.667 | 16.66 / 16.96 / 25.32 | 1.01 / 1.40 / 6.17 | 99.80% |

Stock had 899 intervals over 25 ms, 896 of them over 50 ms. The low median sits on
one side of that split. Solo saved 4.25 ms at the median, below the 16.67 ms target.
The repeat had 539 of 1,077 intervals over 25 ms. Moving one sample across the
midpoint of this split can move the median by tens of milliseconds. There is no
reliable one-refresh result. The after run also had a worse maximum than before.
No pacing or networking change was retained. Physical vblank phase remains unmeasured.

**Instrumentation control.** Wine's own `+fps` counter, last 20 reporting windows
of a stationary diner run, identical prefix and display. Direct launch of the game
and stock timing both averaged 33.014 ms per swap from the reported rates. The
range of window averages was 33.003–33.025 ms direct and 32.960–33.069 ms observed.
No detectable change in mean cadence. These windows cannot rule out a single-frame
outlier or establish Windows overhead. Repeat via [the checklist](pc-windows-check.md).

**Long link test.** Two Wine processes, 640×480 windowed, Auto, soak seed 171, 50 ms
each way, 2% configured loss (3,287 of 168,070 packets dropped), 42,000 checked frames
over 705.7 s. No differences or audit drift. Simulated vblanks differed by 0.06 Hz,
enough for 42 refreshes of relative drift. On both seats the longest measured gameplay
wait was 0.00 ms. The whole-run maximum includes loading and startup.

| Simulated Hz | Mean frame | Frame ms | Input ms | Within 1 ms | Max stall anywhere | Mean steering per step |
|---|---:|---|---|---:|---:|---:|
| 59.94 | 16.684 | 16.69 / 20.93 / 24.24 | 19.35 / 24.05 / 27.73 | 25,091 / 38,531 | 50.2 | +0.016 ms |
| 60 | 16.681 | 16.65 / 23.05 / 27.40 | 19.35 / 25.98 / 32.62 | 23,555 / 38,537 | 150.4 | −0.085 ms |

For a fixed display at 75, 144 or 165 Hz the presentation target is the nearest
refresh to each 60 Hz deadline, with respectively 1–2, 2–3 or 2–3 refreshes per
frame and at most 6.67, 3.47 or 3.03 ms of quantization error. These are targets,
not observed results. At 120 Hz the original 1 ms target applies. No physical
120/144/165/75 Hz or VRR display was available on the hidden desktop.

**Clock control.** Same executable, seed, delay and loss, comparing the first 60 s
of each run. Disabling steering gave the following gameplay results.

| Seat | Steering on, frame ms | Off, frame ms | On, input ms | Off, input ms |
|---|---|---|---|---|
| 59.94 | 16.68 / 20.35 / 22.42 | 16.66 / 20.39 / 21.75 | 18.68 / 22.71 / 25.53 | 18.71 / 22.47 / 24.25 |
| 60 | 16.66 / 21.47 / 23.81 | 16.70 / 20.95 / 22.49 | 18.66 / 23.83 / 26.69 | 18.69 / 23.24 / 25.46 |

Both input medians rose, and seat 0 frame p99 rose. Keep steering. The opposing
mean shifts are consistent with the two clocks interacting. This comparison does
not isolate the 1 ms lead correction as the cause of uneven frames.

**Replay cost.** Two processes on Star, windowed 640×480, 60 ms each way, 1% loss,
`--tour --synctest 8`. Each row covers over 2,100 gameplay restores and eight-step
replays, timed from immediately before restore through the final replay hash and audit.
The normal step costs extra. This is a demanding verification workload and includes
test-only checks. The scripted tour covers the diner, Negotiations and Invasion of
Naboo. It cannot stand in for all of Episode I or the Surface CPU.

| Seat | Before, replay ms | Compare dirty pages before copying, replay ms | Before, frame ms | Candidate, frame ms |
|---|---|---|---|---|
| Host | 9.42 / 16.02 / 18.17 | 9.34 / 15.69 / 17.39 | 16.66 / 21.43 / 1407.06 | 16.64 / 21.68 / 1540.38 |
| Guest | 9.54 / 16.23 / 18.08 | 9.45 / 15.46 / 27.27 | 16.65 / 21.12 / 1083.01 | 16.63 / 21.72 / 1566.31 |

Both runs checked 4,200 frames with zero differences. Rejected the extra comparison
because frame p99 rose on both seats and worst replay rose on the guest. Even before
the change the worst replay exceeded 16.7 ms. An initial run also reached 30.22 ms.
The very long present gaps above occurred under continuous eight-step verification.
They remain in the measurements. Gameplay flags at both ends cannot identify every
stall between presents.

**Auto delay.** Same 4,200-frame tour for each row, two Wine processes at 640×480,
2% configured loss, ±5 ms uniform one-way jitter with seed 171. RTT is injected.
Counts combine both seats. Depth is the maximum correction depth. Timing columns
take the higher of the two seat values at each percentile. Room wait is the
largest partner wait inside any measured room transition, including fades.

| RTT ms | Auto / held steps | Corrections | Depth | Gameplay wait max ms | Room wait max ms | Frame ms | Input ms |
|---:|---|---:|---:|---:|---:|---|---|
| 30 | 1 / 3 | 51 | 2 | 1.16 | 0.00 | 16.66 / 18.78 / 28.00 | 18.75 / 21.25 / 29.99 |
| 60 | 1 / 3 | 203 | 2 | 13.25 | 108.66 | 16.66 / 19.28 / 22.68 | 18.76 / 21.88 / 25.20 |
| 100 | 1 / 5 | 204 | 3 | 38.63 | 50.77 | 16.66 / 20.41 / 30.69 | 18.67 / 22.96 / 35.84 |
| 150 | 1 / 6 | 204 | 5 | 58.24 | 101.22 | 16.65 / 22.13 / 24.63 | 18.68 / 24.71 / 27.34 |
| 200 | 1 / 8 | 204 | 6 | 82.68 | 148.79 | 16.66 / 24.32 / 35.72 | 18.75 / 27.08 / 37.56 |

All five tours matched. Auto stayed at one frame and each seat kept its initial
hold value. With the same settings at 200 ms, a diagnostic rerun compared Auto to
two frames. The only wait flagged as gameplay was at frame 1,541, in the scripted
save sequence, on the path that confirms inputs before retrying an irreversible
operation. The separate 42,000-frame soak does not force a save.

| 200 ms | Worst wait with gameplay flags | Frame ms | Input ms | Maximum correction |
|---|---:|---|---|---:|
| Auto | 83.67 | 16.67 / 24.84 / 29.45 | 18.72 / 27.46 / 32.71 | 6 |
| Two frames | 65.90 | 16.66 / 23.52 / 29.82 | 35.47 / 42.93 / 49.11 | 5 |

Keep Auto at one. Two frames worsened input timing and the worst interval. Both
runs checked 4,200 frames with zero differences. No change to save or load ordering.
The room waits overlap an irreversible boundary. Starting that work on speculative
input would risk committing the wrong room or save.

**Windows against Wine.** The headless win11-desk VM used the test-only Windows
D3D9 NULLREF wrapper. Both seats checked 4,200 frames with zero differences and
no audit drift at 53.5 ms added each way and 2% loss. Reported median RTT was
110.4 ms on Windows and 112.8 ms on Wine. This checks simulation, not drawing.

**Same-resolution linked check.** The 3420×1376 exclusive tour at 100 ms added
RTT and 2% loss checked 4,200 frames without differences. Host and guest input
times were 18.75 / 23.83 / 29.02 and 18.74 / 24.03 / 42.10 ms. Frame intervals
were 16.66 / 20.81 / 26.67 and 16.66 / 21.05 / 40.00 ms. Both averaged 16.666 ms.
This tour includes movement in three rooms. Its mix of gameplay differs from the
stationary solo sample.

**Room timing for moderators.** At 3420×1376 exclusive, the title-to-diner
transition (124 → 123) took 3,502.52 ms stock, 3,117.60 ms solo and
3,175.12 / 3,140.01 ms linked at 100 ms added RTT and 2% loss. The linked
transition was 327.40 / 362.51 ms shorter than stock, including 54.45 / 54.56 ms
of partner waiting. These are single observations from the last ready Present
in one room to the first ready Present in the next, including fades. The pair
used the tour with its window and resolution overrides removed. Stock ran at
roughly half the frame rate. Do not attribute this whole difference to synchronous
I/O. The scripted doors to levels 2 and 8 are not comparable to stock story doors.
No content, load, fade or simulation change was made.

**Priority and exit decision.** The largest recurring problem is linked frame
variation, followed by deep replay cost and the less frequent waits on saves
and room changes. Changing Auto would cost input time on every step. Display
choice outside 60 Hz remains unranked pending physical measurements.

| Exit | Result |
|---|---|
| One refresh less input delay at 60 Hz | Open. Solo median gain 4.25 ms in the first comparison. Linked median 19.35 ms on the long run. Neither establishes the target. |
| 16.7 ms without drift and 99% within 1 ms | Open. Solo cadence 99.80% on repeat. Linked cadence 65.1% / 61.1%. Phase against physical refresh unverified. |
| Ten minutes, 100 ms RTT and 2% loss, no gameplay wait over 25 ms | Passed the 705.7 s soak at 0.00 ms. The shorter jitter tour with a forced save reached 38.63 ms. |
| Eight-step rollback under 16.7 ms | Missed. Worst 30.22 ms on Star, even before the normal step. |
| Eight-step sync and Windows–Wine | Passed, 4,200 checked frames each with zero differences. |
| Release-build comparison and export | Stock switch and both logs tested through the runner on Wine. Native Windows launcher export and published package still need verification. |

### Step 1 follow-up on beta 0.7.36

**Where the time went.** In the 100 ms control below, 13,137 corrections
replayed one to four steps. Through frame 42,000 the two seats averaged
1.49 / 1.37 ms per replayed step including restore. Three steps can put a
presentation about 4 ms late. At 200 ms with jitter, most corrections ran
five or six steps. Increasing input delay would cost time on every frame.

In linked gameplay the pacer now checks received pads up to 2 ms before
the deadline. If a pad already contradicts a prediction, it starts the
next step then. That also samples local input up to 2 ms earlier. The
following deadline stays put. The check cannot confirm a pad or step the
game. Menus, saves, loads, fades and cutscenes keep their normal timing.
No change to Auto, simulation, stock mode or release logging.

Snapshots still record every step. Swap the arena page's previous buffer
into the undo list instead of copying it there. Query written pages each
step and reset tracking after eight saves or a restore. Some unchanged
pages therefore appear again, trading larger undo lists for fewer write
faults. This differs from the rejected comparison of page contents above.

**Discarded trials.** Tracking across restores could carry old pages
forward indefinitely (724 kB per save during verification). Batching only
during replay raised both input medians on the long soak. Batching all
saves alone gave 24 intervals over 25 ms against eight in the control.
Buffer reuse without the pacing change improved p99 but reached 34.18 ms.
Restricting batching to deep corrections still left frame p99 at 24.88 /
24.14 ms on the 200 ms tour. None of those versions shipped separately.

**Matched tours on Star.** Wine, DXVK, 640×480 windowed, Auto, 4,200
checked frames each. Run the two builds in both orders with the same
settings. Each triple is the higher of the two seats' p50 / p99 / worst
in ms. The ordinary tour used 100 ms each way, ±5 ms jitter with seed
171 and 2% loss. Verification used 60 ms each way, 1% loss and
`--synctest 8`. All eight tours matched without audit drift.

| Gameplay measure | 0.7.36 | Revised |
|---|---|---|
| Frame, 200 ms RTT | 16.66 / 26.18 / 99.84 | 16.66 / 22.75 / 219.21 |
| Frame, reverse order | 16.66 / 25.42 / 38.02 | 16.67 / 22.89 / 30.65 |
| Input to Present, 200 ms RTT | 18.96 / 29.16 / 102.65 | 18.75 / 25.39 / 220.80 |
| Input to Present, reverse order | 18.83 / 28.39 / 39.72 | 18.72 / 25.69 / 34.24 |
| Eight-step replay | 10.02 / 15.47 / 28.97 | 9.39 / 15.23 / 17.63 |
| Eight-step replay, reverse order | 10.81 / 16.84 / 30.36 | 9.41 / 14.84 / 16.92 |
| Frame during verification | 16.66 / 22.25 / 989.79 | 16.65 / 21.12 / 1,501.62 |
| Frame during verification, reverse order | 16.66 / 22.95 / 2,708.04 | 16.64 / 21.41 / 1,456.32 |

The repeatable gain on the 200 ms link was 2.53–3.43 ms at frame p99
and 2.70–3.77 ms at input p99. No reliable gain in the worst interval.
The first revised tour had simultaneous 210 / 219 ms gaps near frame 840.
The longest measured correction was 10.9 ms and the longest gameplay
wait 83.65 ms. Neither explains those gaps. Other processes, including
a second pair, shared Star for parts of these tests. The spikes did not
repeat in reverse order and remain unexplained. A separate 120 ms tour
during a build reached 25.25 ms frame p99 and a verification run reached
22.19 ms replay p99. Do not extrapolate to a busy machine.

Continuous verification kept about 562 kB per snapshot against 540 kB.
Replay alone exceeded 16.7 ms **2 times in 8,420 after, 56 in 8,423
before**. The normal step costs extra. Catch-up still leaves very long
gaps under continuous verification. Neither the full-frame budget nor
performance on the slowest PC is established.

**Windows against Wine.** Both checked 4,200 frames with no differences or
audit drift. Linux alone injected 53.5 ms each way and dropped 353 of 17,274
packets. Median RTT was 111.8 ms on both seats. The headless Windows guest
used a temporary NULLREF wrapper. Its UDP ports were preserved over the
direct Tailscale connection. This verifies simulation only.

**Long link check.** Seed 171, 100 ms added RTT, 2% configured loss,
simulated 59.94 / 60 Hz. A shared Wine prefix stopped progressing at
frame 9,840. The fresh prefix completed 36,600 frames in 615.8 s with
2,891 of 146,507 packets dropped, no differences and no audit drift.
The control ran 42,000 frames in 705.5 s. The revised run overlapped
other pairs for part of the test. Use these as exit checks, not a
controlled estimate of the change in latency.

| Build and simulated Hz | Mean | Frame ms | Input ms | Within 1 ms | Max gameplay wait |
|---|---:|---|---|---:|---:|
| 0.7.36, 59.94 | 16.684 | 16.70 / 20.69 / 24.47 | 19.28 / 23.77 / 27.59 | 25,252 / 38,531 | 0.00 |
| Revised, 59.94 | 16.689 | 16.69 / 19.08 / 131.57 | 19.42 / 22.62 / 133.71 | 29,232 / 33,249 | 0.00 |
| 0.7.36, 60 | 16.681 | 16.64 / 22.81 / 27.99 | 19.31 / 25.63 / 30.86 | 23,710 / 38,534 | 0.00 |
| Revised, 60 | 16.688 | 16.64 / 21.96 / 98.60 | 19.44 / 25.12 / 96.51 | 22,065 / 33,246 | 12.31 |

**Exit decision.** The ten-minute wait check, sync test and Windows–Wine
check passed. Keep step 1 open. The long run had higher input medians and
worse isolated stalls despite lower p99. Neither 87.9% nor 66.4% meets
99%. Two deep replays alone exceeded budget. The stock split still
prevents a one-refresh claim. Physical phase, other refresh rates, VRR,
stock versus linked loads and native release log export still need the
[Windows check](pc-windows-check.md).

### Cheaper replays

Every rollback is now timed by part, in the `stats` and `summary` lines and in the sync test's trace.
Before cutting anything, a profile of 8-step replays (user code only, on Star under Wine) put 65% of
the CPU samples in the game's drawing code. Most of that filled and then walked a queue of meshes
that a replay never shows.

**What changed.** Times are per 8-step replay, medians of one or two
sync tour runs, with nothing sent to the renderer in either half. The queue was switched on and off between
replays of one run, and messages and sounds, which fall in different parts, together in another. The snapshot changes were separate builds, run twice each.

| Cut | Part | Before ms | After ms |
|---|---|---:|---:|
| Don't queue meshes, text and glows (`replayed.c`) | draw | 5.4–5.6 | 1.0 |
| Leave window messages to the next frame shown | draw | 1.9–2.0 | 1.0 |
| Leave the sound update to the next frame shown | steps | 5.1–5.5 | 1.2 |
| Don't save the frame just loaded again | watch | 0.49–0.54 | 0.44–0.49 |
| Leave the renderer's queues and the sine table out of the globals, swap blocks | compared | 0.46–0.56 | 0.30–0.38 |
| Audit hash four words at a time | check | 0.35 | 0.17 |

The sound figure is inflated here. Star has no sound device, so its mixer runs flat out and holds
DirectSound's lock. Expect less on a real PC. The message figure is mostly trips to Wine's server.
Not saving the loaded frame again helps its own part, but the whole replay's time didn't move beyond
the noise between runs.

A model is still tested against the view, posed and marked as on screen exactly as before, because
gameplay reads all of that. The pass that draws characters into the shadow map also stays: R2's
hover jets give off particles in it, which draws from the game's RNG.

**Before and after.** Two processes on Star, Wine, software rendering, 640×480, each row one run of
the 4,200-frame tour, main first and then this change. Star was busy (load 14–19 with 4 threads free),
which hurts main most: its replays wait on Wine's server and the sound lock. Trust the direction, not
the ratio. Triples are p50 / p99 / worst in ms. Neither run says anything about Windows.

| 8-step sync test, 60 ms each way, 1% loss | Main | Now |
|---|---|---|
| Host, 8-step replay | 34.52 / 545.01 / 974.87 | 4.59 / 12.86 / 31.75 |
| Guest, 8-step replay | 33.12 / 223.58 / 411.96 | 4.65 / 10.68 / 18.17 |
| Replays over 16.7 ms, both seats | 3,802 of 4,212 | 13 of 4,215 |

In the ordinary tour at 200 ms round trip, ±5 ms jitter and 2% loss, the guest's correction averaged
4.12 ms for 6.8 steps. The slowest took 10.8 ms, against 659 ms on main. On a quieter Star (load 4–9), two sync runs
with every cut but the hash one, and nothing sent to the renderer, gave 3.8–4.3 ms p50 and 5.8–6.3 ms p99.

**Checks.** No differences and no audit drift in either tour, in the tour with a widescreen guest that
loses its device every 600 frames, or in a 15,000-frame soak at 200 ms and 2% loss with 1,973
rollbacks. The soak's slowest rollbacks took 19.1 and 25.6 ms on a busy machine, each in one part
(steps or draw), so an 8-step replay can still miss a frame. The drift and desync tests still catch
what they plant. The sync tour and the soak were run again on top of #209, but the soak used pads,
not `--stick`. A bench build, which still had the arena cut below, also compared every saved word of
a replay with the first run: 26 words differ now, against 6,604 and 13,860 on the two seats before.
All 26 differed before too.

One replay in the lost-device run took 586 ms, 582 of it in the drawing code, four frames after a
planned device loss. The reset probably landed inside the replay, as it can on main.

**Tried and left out.**

- **Skipping the lost-device check in replays:** under 0.01 ms.
- **Asking about only the used part of the arena:** saved 0.13 ms. Nothing wrote past it in the
  three tour rooms, but that is no proof for every room, and a missed write would desync.
- **Not advancing scrolling textures in replays,** as Cantina does: 9% of the steps' 0.8 ms, and it
  would leave the two players' textures out of step.
- **Not saving steps whose input is already known:** pads arrive one at a time, so in play only the
  first replayed step qualifies, and that save is gone already.

## Step 2: the real test

[One-page Windows and Surface checklist](pc-windows-check.md)

Ellie, or other players, test on real Windows. Ellie's own setup is Star on Windows and Surface on
Linux. They play on two separate networks, first *Negotiations*, then on through
Episode I. Swap host and guest once.

- [ ] On Windows first, solo: the game draws correctly, windowed and fullscreen, and survives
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
- [ ] Ask whether a run with a repaired desync counts. Its logs, replay file and screen all say it was
  repaired; the guest's game took the host's state for one frame and replayed to the present.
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
