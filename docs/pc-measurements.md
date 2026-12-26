# PC measurements

The numbers behind the [PC release plan](pc-release-plan.md), up to #210. Add new results here and
keep the plan short. "Step 1" below means the performance step of the plan before 22 December 2026.

## A Windows PC with a GPU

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

## Windows against Wine

No differences between the games in 20,400 frames of Windows against Wine, or in 4,200 frames at a
107 ms round trip with 2% simulated loss. Both ran on Star, with Windows in a headless VM.

## Measurements on Star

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

## Follow-up on beta 0.7.36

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
check passed. Performance stays open. The long run had higher input medians and
worse isolated stalls despite lower p99. Neither 87.9% nor 66.4% meets
99%. Two deep replays alone exceeded budget. The stock split still
prevents a one-refresh claim. Physical phase, other refresh rates, VRR,
stock versus linked loads and native release log export still need the
[Windows check](pc-windows-check.md).

## Cheaper replays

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

## Controller reading

**Before.** XInput was polled synchronously on the game thread only once per frame (60 Hz in
gameplay, 30 Hz in menus), with a 1 s throttle on disconnected slots because `xinput9_1_0` can
stall for milliseconds when a pad is absent on Windows. The GameCube WinUSB (`adapter_thread`) and
PlayStation HID (`sony_reader`) threads already read continuously at `THREAD_PRIORITY_HIGHEST`, but
overwrote the latest report without latching button presses, so a tap that began and ended between
two frame samples was lost on every controller type. PlayStation HID also kept Windows' default
32-report input ring buffer, and WinUSB GameCube decoding subtracted a fixed center of 128.

**What changed.**

- **Rising-edge button latching (`PadLatch`):** every background report ORs newly pressed button
  and trigger bits (`cur & ~prev`) into a per-slot latch that is consumed once on the next frame
  sample and cleared on focus loss or disconnect. Stick axes are never latched, so GameCube stick
  snapback cannot be caught.
- **Background XInput polling (`xinput_thread`):** prefers `xinput1_4.dll` with fallback to
  `xinput9_1_0`, polls connected requested slots on a 1 ms high-resolution waitable timer at
  `THREAD_PRIORITY_HIGHEST`, and probes disconnected slots every 500 ms off the game thread. When a
  slot is already connected, `device_read` still takes a non-blocking fresh read via
  `TryAcquireSRWLockExclusive` right at sample time so the background thread adds zero delay.
- **PlayStation HID queue hygiene:** caps the ring buffer to 4 reports (`HidD_SetNumInputBuffers`)
  and flushes startup backlog (`HidD_FlushQueue`) before reading.
- **GameCube WinUSB origin calibration:** captures each port's stick center on connect when within
  128 ± 20 (falling back to 128 if held over at connect) and rounds scaled axes symmetrically.

**Measurements on Star (Wine 11.23).** Microbenchmarks built with LLVM-MinGW against `devices.c`
in an isolated Wine prefix.

| Measure | Before | After |
|---|---|---|
| Disconnected XInput `device_read` on game thread (Wine) | 1.3 µs avg / 7.8 µs max (`XInputGetState`) | 0.20 µs p50 / 0.30 µs p99 / 2.80 µs max (cached) |
| Connected XInput `XInputGetState` (Wine, `xinput1_4` / `xinput9_1_0`) | 0.2 µs avg / 0.3–1.0 µs max | 0.2 µs avg (non-blocking refresh at sample) |
| `xinput_thread` 1 ms waitable timer cadence (N = 500, Wine) | none (60 / 30 Hz on game thread) | 1.078 / 1.108 / 1.121 ms (929.7 Hz) |
| 8 ms / 12 ms tap caught in 60 Hz gameplay (1,000 random phases, 1 ms poll) | 48.0% / 72.0% | 100.0% / 100.0% (0% stretched, 0 ms added delay) |
| 12 ms / 16 ms / 24 ms tap caught in 30 Hz menu (1,000 random phases, 1 ms poll) | 36.0% / 48.0% / 72.0% | 100.0% / 100.0% / 100.0% (0% stretched) |
| GameCube stick resting at (138, 118): neutral / cardinal Up error / L–R deadzone | (3682, −3682) / 7.60° / 32 vs 12 raw | (0, 0) / 0.00° / 22 vs 22 raw |

**Not verified here.** Native Windows `xinput1_4` / `xinput9_1_0` disconnect stall times, real
WinUSB GameCube adapter hardware (overclocked or stock), and real DualSense/DualShock 4 HID
hardware on Windows or Linux `hidraw`.

## Wine fullscreen and solo pacing

Star, JP 1.0, Wine 11.23, DXVK 3.2.1, RTX 3070 Ti, XWayland on a hidden Hyprland
desktop reporting 844×682 at 60 Hz. Each run used a 640×480 picture, automatic refresh,
trace and solo recording for 2,700 steps. The input script pressed jump for three steps every
30 steps from 30 through 720, then from 1,200 cycled left, up, right and down for 15 steps
each with 15 neutral steps after each direction. The table covers continuous play in the diner.
Pairs are histogram p50 / p99 in ms from the exit summary. Both clocks end at Direct3D
Present return. The old borderless path ignored `PODRACE_PC_VSYNC=1` and presented immediately.

| Build and requested VSync | Gameplay intervals | Mean ms | Frame ms | Sample to Present ms | Within 1 ms |
|---|---:|---:|---|---|---:|
| a877beacf5, on | 2,036 | 16.667 | 16.66 / 17.00 | 1.06 / 1.54 | 2,018 |
| Exclusive, off | 2,036 | 16.667 | 16.66 / 19.66 | 1.14 / 3.73 | 1,727 |
| Exclusive, on | 513 | 66.023 | 66.37 / 67.81 | 60.91 / 63.59 | 0 |
| a877beacf5, on, repeat | 2,035 | 16.666 | 16.66 / 17.11 | 0.99 / 1.68 | 2,018 |
| Exclusive, off, repeat | 2,036 | 16.667 | 16.66 / 17.04 | 0.93 / 1.34 | 2,024 |

The first exclusive run with VSync off had 495 step wakes over 0.1 ms late against one on
the original build. The back-to-back repeats had zero and one respectively.
These runs show no reliable speedup from exclusive mode alone.
With VSync on, FIFO blocked inside Present for about 60 ms here. The existing catch-up
path still ran all steps in 48.9 s including startup, showing fewer pictures. All 45 logged
solo hashes matched across runs. Strict playback of the original recording verified all
93 replay hashes with zero corrections. Forcing `dxvk.tearFree=True` with interval zero also selected
FIFO here and averaged 66.019 ms between pictures.

**Where the time went.** A separate instrumented baseline at 844×1376 collected QPC
timestamps for 1,437 gameplay samples. The wait for the next step already ends just before
sampling (0.007 / 0.043 ms). Sampling and recording through entry to the game update took
0.20 / 0.37 ms. Update and drawing together took 0.69 / 0.96 ms. The final picture copy
and Present call each took under 0.013 ms at p99. Overlapping GPU timestamps from scene
start through the copy gave 0.69 / 1.20 ms across 1,436 samples. The previous frame's
event query usually cost about 0.002 ms. There was little to gain from another wait or
moving the sample past the first pad reader.

**Queue and display.** DXVK logged `d3d9.maxFrameLatency = 1` on both builds. Its
D3D9 swap chain waits for the previous frame at that limit. A conflicting `DXVK_CONFIG`
now keeps unrelated options while the game sets the cap and interval. Off or unset gives
D3D9 interval `0x80000000`, `d3d9.presentInterval=0`, `dxvk.tearFree=False` and
`VK_PRESENT_MODE_IMMEDIATE_KHR`. On gives interval one and `VK_PRESENT_MODE_FIFO_KHR`.
In a separate immediate run, 1,157 XWayland Present completion events shared 293 timestamps,
278 in groups of four, with a median gap of 66.03 ms between groups. The hidden compositor
batches completions even at 60 submissions per second. Actual scan-out, tearing, VRR,
controller-to-photon delay and native Windows performance remain unmeasured.

**Pacing experiments.** Wine's D3DKMT adapter open failed, so there was no physical
refresh clock to target. An offline check fed the baseline's wake-to-Present times to
`lead_value` and added measured wake lateness when testing each deadline. After 16 warmup
samples, an adaptive 2.93 ms median lead missed 5 of 1,421 CPU deadlines against 6 at a
fixed 2 ms and 3 at 4 ms. This assumes perfect phase and excludes GPU and compositor delay.
Keep the 60 Hz step timer independent of vblank for Wine immediate mode. Shortening the
waitable timer's backup timeout gave 17.10 and 17.12 ms frame p99 and still had 35–37 ms
stalls, so the timeout stayed unchanged.

**Recovery.** A diagnostic build forced exclusive creation to fail and retried in borderless
mode. Both modes recovered from repeated simulated device loss during reset. Letting the
desktop manage focus kept the 4:3 picture and black bars after switching away and back.
The launcher's Stop pipe closed the recording and exited cleanly. The Wine pacing test ran
120 intervals including a 65 ms hitch in 2.000001 s, with two catch-up steps. After a 150 ms
stall the next interval took 16.667 ms. Two fullscreen games with VSync unset completed
`pair.py --fullscreen --frames 1800 --synctest 4 --lose-device 940` with 1,800 checked
frames, zero differences and no audit drift.

## Replay player overhaul (0.9.0)

Measured on Star (Ryzen 7 3700X, RTX 3070 Ti, Linux, Wine 11.23 + DXVK for PC, Dolphin nogui
for GameCube, null audio sink).

### GameCube (`GL5E4F`, two-tier zstd + XOR cache)

| Measure | Value |
|---|---|
| Raw rollback savestate size | 33.6 MiB |
| Savestate save / load time | ~18 ms / ~22 ms |
| zstd level-1 full keyframe (every 60 s) | ~4.2 MiB (compressed off-thread) |
| XOR delta against prior keyframe (every 10 s & level change) | ~1.5–2.2 MiB |
| Unseen fast-forward (rendering skipped via `SkipRenderFrame`) | ~230–300 fps (~4–5× realtime) |
| Warm seek to cached point (`.seekcache` on disk, excl. ~2.4 s Dolphin boot) | ~50–150 ms |
| Cold seek `0 -> 1750` (building `.seekcache` on first watch) | 7.47 s (42.6 MiB cache) |
| Warm seek `-> 1750` / `-> 1200` (from `.seekcache`, incl. Dolphin boot) | 2.67 s / 2.43 s |
| Single-frame step back (`,`, 24-frame `StepRing`) | ~25 ms |

### PC (`pc-jp-1.0`, `tour-solo.podrace-pc`, 4,200 frames across 4 rooms)

| Measure | Value |
|---|---|
| Single-frame step back (`,`, 17-frame `snapshot.c` undo ring) | < 0.2 ms |
| In-room `PODP_STATE` build / size (every 10 s locally, 30 s in file) | 3.2–9.6 ms / 38–140 KiB |
| In-room `PODP_STATE` apply (`state_apply`) | ~2–5 ms |
| Unseen fast-forward inside a room (`replayed.c` + `skip_render`) | ~1,700–3,200 fps (~28–53× realtime) |
| Worst-case in-room seek (10 s from local state / 30 s from file state) | ~0.20–0.35 s / ~0.6–1.0 s |
| Full 70 s, 4-room tour (`Title -> Diner -> Negotiations -> Naboo`), unseeked verify | 5.2 s (~13.5× realtime incl. loads & startup), 149/149 hashes, 0 mismatches |
| Forward seek `1 -> 3812` (Invasion of Naboo), trusted (teleports through intermediate rooms via `STATE_LEAVING`) | 4.9 s game time (5.7 s wall incl. Wine) |
| Forward seek `1 -> 3812`, untrusted (pure unseen fast-forward) | 5.5 s game time (6.5 s wall incl. Wine) |

**PC direct cross-room loading test.** Direct room loading via `0x772438` + `0x7732d0` with a
matched double-buffered world slot (`0x03295d60` vs `0x03297b78`) loaded the target room and
reproduced the exact player arena pointer (`0x214e4429`) and frame-3812 state hash (`e98d6b15`)
when `0x453680` ran normally. However, the first `0xe0000` bytes of the arena mix cross-room
simulation linked lists (`0x200725fc` effects, diffed by `PODP_STATE`) with live D3D9/material
lists (`0x518ce0` / `0x2f549c0` outside `image[]`): overwriting that region crashed at `0x518ce0`,
while leaving it untouched let `state_apply` create a cycle at `0x4c8140`. Per the release plan's
main-risk fallback, PC cross-room seeking therefore plays fast and unseen across room loads while
teleporting across intermediate rooms via their saved `STATE_LEAVING` states (~3 ms per room),
and backward cross-room seeks seamlessly restart `LegoStarwars.exe` inside `podrace-pc.exe` to
the target frame while preserving pause state and speed.

## PC character animation loads

JP 1.0, Wine 11.23 with DXVK on Star, 640×480 windowed, silent audio. One paced
4,200-frame pair tour per build. Seat 0 recorded both runs. The table measures
`EVENT_LOAD` through `EVENT_LOADED` in the recording, including any completion
callback. The baseline also logged the job address and separate callback time.

| Request | Job | Frame | Before (ms) | Cached (ms) |
|---|---|---|---:|---:|
| 4188c5 | 4187b0 | 636, 637, 638 | 5, 7, 3 | 4, 5, 2 |
| 45382d | 453520 | 1650 | 245 | 64 |
| 451c63 | 480e00 | 2763, 3751 | 38, 39 | 35, 18 |
| 41df4a | 41dee0, then 41ded0 | Outside this tour | — | — |

A separate replay trace counted 609 animation requests at `4f5480`. Of those,
340 reused bytes, including 164 during frame 1650. The 269 distinct files took
1,714,507 bytes. The cache clears when the next entry would exceed 512 paths or
2 MiB of data. Timing varies with host load and filesystem performance.

Both pairs checked 4,200 frames with zero differences. The cached build also
played the baseline recording with file states untrusted and matched all 150
hashes without corrections or skips.
