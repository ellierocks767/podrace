# Measurements

The numbers behind decisions in the [roadmap](ROADMAP.md) and the plan for 1.0 before it, mostly of the PC version, each as it was on the build it names.
Add new results here and keep the roadmap short. "Step 1" below means the performance step of the plan before 22 December 2026.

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

**Delays that follow the ping.** The tour on Proton 11.0-3, 2% loss and ±5 ms jitter, with the injected ping going from
30 to 200, 340 and back to 30 ms at frames 1,000, 1,900 and 2,700. Before, both delays stayed as the link began. Each
row is the same frames in both builds, and its delays are for play and for loads.

| Ping | Delays before | Mean / lowest fps before | Delays now | Mean / lowest fps now |
|---:|---|---:|---|---:|
| 200 ms | 1 / 3 | 52.4 / 34.4 | 1 / 8 | 58.6 / 55.3 |
| 340 ms | 1 / 3 | 22.5 / 21.4 | 5 / 12 | 58.4 / 53.4 |

Both games changed on the same steps, and 4,200 checked frames had no differences. After the ping fell, play was back at one frame
in 11 seconds. One run of each build.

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
stalls, so the timeout stayed unchanged. [Later](#small-hitches-in-play) those turned out to be `wineserver`'s.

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
| Stored states, one every 2 s, each piece of memory kept once (2:35 run) | 53 MB for the run; about 0.3 MB for one more state |
| Storing them ahead in the hidden process | ~340–370 fps (~6× realtime) |
| Unseen fast-forward (rendering skipped via `SkipRenderFrame`) | ~230–300 fps (~4–5× realtime) |
| Seek with states stored: restore, plus up to 2 s of game replayed | 40–670 ms |
| Single-frame step back (`,`, last 60 frames in a `SnapshotRing`) | 1–2 ms |

### PC earlier experiments (`pc-jp-1.0`, `tour-solo.podrace-pc`, 4,200 frames across 4 rooms)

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
while leaving it untouched let `state_apply` create a cycle at `0x4c8140`.

### Jumping anywhere in a PC replay

Measured on Star on 1 January 2027 with Wine 11.0 and DXVK 3.2.1, in a run of 27:43 (99,787 frames) with five mods whose timeline
was filled in. Each time is from asking for a place until its picture was on the screen.

| | Places | Median | 90% within | Slowest |
|---|---:|---:|---:|---:|
| All over the run, before | 329 | 50.5 ms | 66.1 ms | 101.6 ms |
| The same places, now | 329 | 10.6 ms | 12.3 ms | 30.7 ms |
| The pointer dragged from end to end in 2.3 s at 1280 × 960, now | 151 | 5.3 ms | 8.0 ms | 16.7 ms |

**The pictures.** 1,284 places were compared, pixel by pixel, with playing straight to them: 329 in that run, which has most
graphics effects off, and 955 in every room of the three episodes with the default settings. All were identical. Of another 180
just before and after something shiny came into view, two weren't: about a hundred pixels of a droid's reflection.

**Going on from there.** The game jumped to 1,762 of that run's 1,770 moments and played on from each until the next. The state
matched the recording's each time. The music was compared once a second after six jumps and two pauses, and was never more
than a quarter of a second off.

**Filling it in** took the hidden game 43 s and 410 MiB for that run. For every room of Episode I, II and III, 23, 15 and 13 minutes
with the default settings, it took 39, 21 and 19 s, and 289, 202 and 213 MiB.

**Before it's filled in**, a jump has to play everything up to its place undrawn. To 26:36 right after opening, with nothing else
running, that took 34.9 s and now takes 31.7 s (one run each). From the 10th to the 16th second of playing that run unseen, 17% of
the time went to the English menus mod, which compared every text with all of its 350 labels on every step. It now stops at the
first letter that differs and takes 1%. For every text in the game, the two gave the same translation. Most of the rest is
the game's own code, spread out as [below](#an-imported-pc-replay). Drawing a picture of the way every 0.2 s took no measurable
time, and the two places compared after such a jump were identical to playing straight to them.

**The file it jumps with** is packed once the run is filled in and nobody watches it ([how](pc-replay-format.md#seeking-and-continuing-a-run)).
Measured on Star on 2 January 2027 with Wine 11.0 in the same run, each alternating with the version before, in half of an
8-core processor:

| | Before | Packed |
|---|---:|---:|
| The file for that run | 432 MB | 104 MB |
| Five files, of runs between 2:39 and 64:12 | 1,282 MB | 321 MB |
| A jump, 3 × 299 places: median, 90% and 99% within, slowest | 13.1, 20.8, 28.7, 35.2 ms | 17.3, 25.4, 35.0, 40.5 ms |
| The same in the run of 64:12, 299 places | 14.9, 22.2, 37.5, 41.2 ms | 19.3, 27.4, 42.0, 47.2 ms |
| With only two processor threads, 149 places | 18.2, 28.2, 37.6, 41.7 ms | 27.1, 35.9, 48.5, 48.8 ms |
| The first 11 jumps when nothing of the files is in memory yet, three times: median, slowest | 15.1, 29.6 ms | 21.0, 58.5 ms |
| From starting the game to its first jump | no difference | no difference |
| The game's memory after 300 jumps | 980 to 1,032 MiB | 808 to 855 MiB |

Packing that run takes 26 s of one processor thread at the lowest priority and 190 MiB, and the longest 30 s. Meanwhile both files are
there. The bytes that the game unpacks for a jump are about the same, but zstd takes longer for them than LZ4.

**On slow disks** nothing of the files was in memory at first. Both were emulated with one request at a time: a hard disk with
6 ms for getting to another place and 150 MB/s, and a memory card with 0.7 ms and 90 MB/s. Each number is the median of 18 jumps in three
runs, and of six openings at a place in the middle:

| | Before | Packed |
|---|---:|---:|
| Hard disk: opening at a place | 6.1 s | 2.4 s |
| Hard disk: jumps straight after that, one after the other | 399 ms | 402 ms |
| Hard disk: jumps after 8 s of watching, and then every 3 s | 366 ms | 21 ms |
| Memory card: opening at a place | 3.2 s | 1.7 s |
| Memory card: jumps straight after that | 140 ms | 215 ms |
| Memory card: jumps after 8 s of watching | 142 ms | 17 ms |
| Only the game's folder on the hard disk: opening at a place | 1.4 s | 2.2 s |
| Only the game's folder there: jumps straight after that | 20 ms | 279 ms |
| Only the game's folder there: jumps after 8 s of watching | 16 ms | 20 ms |

What was found on the way:

- Mapping the game's own files for each room made one jump in ten take 18 ms longer on Wine. They're opened once, and read.
- On a hard disk a jump took 1.2 to 3.4 s at first. Three things changed that: referring to a game file only where 128 KB or more of it are
  used together (7 MB more for that run), reading what a jump needs in the order on the disk, and reading everything else from the
  game's files once in the meantime.
- Of the packed file for 28 minutes, 41 MB were pictures of the screen for pauses and wipes, and 32 MB were changed pages.

**Half as many moments, and no pictures.** Later that day the hidden game kept a moment every 120 frames in place of 60, and the
packer left out the pictures that the game froze for pauses and wipes. In the same run, both versions in turns:

| | Before | After |
|---|---:|---:|
| The file for that run | 104 MB | 46 MB |
| The run of 64:12 | 165 MB | 77 MB |
| Those two and eight shorter ones | 335 MB | 167 MB |
| A jump, 2 × 299 places: median, 90% and 99% within, slowest | 18, 27, 35, 45 ms | 25, 39, 55, 61 ms |
| To places behind a menu or in a wipe, 176 places | 17, 25, 37, 39 ms | 36, 54, 91, 239 ms |
| To where a room starts, 100 places | 11, 13, 18, 18 ms | 40, 63, 227, 227 ms |
| To places that have a moment, as while dragging, 252 places | 11, 14, 16, 20 ms | 12, 26, 44, 56 ms |
| With only two processor threads, 149 places | 32, 42, 57, 70 ms | 41, 62, 87, 92 ms |

- In that run the game froze 199 pictures and showed them for a sixth of the time. 101 of those pauses and wipes went into another room.
- The older files of five runs, packed in each way: 324 MB as before, 261 with half the moments.
- Of a jump, 8 ms are for loading the moment and 6 for drawing. Each frame on the way to the place takes 0.2 ms, or 0.1 to 0.35
  depending on the room. Most of that is the game's own code. One that makes a picture first loads two moments and draws in two places.
- The slowest went to rooms that weren't visited yet. To draw the end of the room before, the game also loads that one's textures.
- The game can freeze the screen at several steps in a row, six in the tour of `pair.py`. All of those are made on one way, as a way
  for each took about 10 ms longer.
- The file for that run now has 23 MB of changed pages, 13 of whole pages and 10 of everything else.
- A third of the changed pages is the game's pool of particles. Nearly all of what changes there are new ones that are still in view.
- Sorting the bytes of each number by their place made 14 of 5,062 blocks smaller.

**After an update** the launcher, opened on Replays, had that run filled in after 44 s, before anyone watched it. Watched right
away instead, with the hidden game beside it, a jump to 22:34 took 10.7 s.

`pair.py --play run.podrace-pc --profile 10-16` prints where the time goes, with Podrace's own functions by name. Give it the mods
that the run used with `--mods`.

`checks.py quick` repeats the pictures for the tour's three rooms, and `pictures1` to `pictures3` for every room. Each makes the
recording it needs. For any other recording, this compares the places listed:

```sh
python3 pc/pair.py /path/to/LegoStarwars.exe target/debug --play run.podrace-pc --expect 6 --pictures --seeks 3000,500,2500 --no-sound
```

### An imported PC replay

Until now an imported PC replay was only prepared once someone watched it, though the README said otherwise.
It's now prepared as soon as it's added. Measured on Star on 28 December 2026 with Wine 11.23, by the
launcher's own code in a data folder of its own: import a copy of a 92,579-frame recording (25:43), press
Watch, and jump to frame 90,000 at once. One run each.

| Wait after pressing Watch | Before | After, once it's prepared | |
| --- | ---: | ---: | ---: |
| The jump to frame 90,000 has landed | 137.3 s | 6.3 s | 22x |
| The whole timeline is ready | 159.4 s | 0.6 s | |

The runs followed each other while Star was busy with other work: the load average went from 25 to 44 during
the first and from 44 to 40 during the second. Both waits would be shorter on a quiet PC. Of the 6.3 s, 1.9 s
is the jump and the rest is the game starting.

Preparing itself is no faster: the hidden game took 109 s here, and about 42 s in an earlier run with a load of 4. Watch pressed
straight after importing waits as long as it did before, less the seconds since the import.

What limits it is that the hidden game is one busy thread, at about 2,200 frames a second. Of its time, 74% is
the game's own code, spread out so that its costliest function takes 11% and the first 200 take 64%.
Leaving out everything Podrace adds would give about 1.16x, going by that profile. Nor can several games share one
recording: a stored moment holds what differs from that game's own memory, and the same room at two visits
differs in hundreds to thousands of its pages, so a game that starts in the middle doesn't arrive at the
memory of one that played there.

### Packed recordings

1 January 2027, on Star. The launcher [packs](pc-replay-format.md#packed) a PC recording once its run is over, and unpacks it
into a temporary file whenever the game plays it.

| Recording | As the game wrote it | Packed | Packing | Unpacking |
|---|---:|---:|---:|---:|
| A run of 64 minutes | 40.1 MB | 8.7 MB | 1.1 s | 58 ms |
| One of 28 minutes | 24.9 MB | 5.9 MB | 0.7 s | 32 ms |
| One of 5 minutes | 5.6 MB | 1.1 MB | 0.2 s | 7 ms |
| Every room of Episode I, 23 minutes | 16.8 MB | 3.5 MB | 0.5 s | 25 ms |
| Of Episode II, 15 minutes | 16.6 MB | 3.2 MB | 0.4 s | 24 ms |
| Of Episode III, 13 minutes | 17.4 MB | 4.9 MB | 0.7 s | 30 ms |

States are 92 to 95% of what the game writes, and much alike. zstd at level 12 finds what they share in the 16 MB before.
The Replays page reads a recording once, and then remembers what was in it. For the 28 minutes that takes 24 ms instead of 9.

**The same video.** From a packed recording and from the one that the game wrote, 30 s of the 28 minutes were the same file
to the byte. So were 30 s from moments that were stored from a packed one, and 73 s across two of them in one run.

**What else was tried** on the 28 minutes. Level 19 makes it 5.6 MB in 5.4 s, which the Replays page would wait for. Storing how
each state differs from the one before, and then deflate, takes 5.9 MB for the states alone, and xz 4.5 MB. Packing only the
states, so that older versions of Podrace could still open the file, takes 22% more.

`PODRACE_PC_REPLAYS=a.podrace-pc:b.podrace-pc cargo test --release packs_real_recordings -- --ignored --nocapture` measures this
for copies of any recordings.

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

## Even pictures in co-op

JP 1.0, Wine 11.23 with DXVK on Star, 640×480 windowed, no sound. One paced run per build, with the
builds compared running at the same time on the hidden desktop. Both seats are given as host / guest.

**Why pictures were uneven.** Of 78 gameplay pictures more than 1 ms off in one 4,200-frame tour (50 ms
each way, ±5 ms, 2% loss), 71 had no correction and no clock shift. The game's step took 3 to 5 ms
instead of 2, and Linux showed each picture as soon as it was drawn. Windows already shows it a fixed
time after its step. Co-op on Linux with VSync off now does that too. Solo doesn't: it was at 99.8%.

| 4,200-frame tour | Within 1 ms | Input to Present p50 ms |
|---|---|---|
| Shown when drawn | 2,031 of 2,100 / 2,021 of 2,103 | 18.73 / 18.76 |
| A fixed time after the step | 2,094 of 2,100 / 2,098 of 2,103 | 20.04 / 20.67 |

**Corrections that don't fit.** One that would run past the next picture's time now waits until after
that picture, never twice in a row. The clock shift towards a partner two steps behind is 0.25 ms a
step instead of 1, unless the display's vblanks steer it. All three builds below show pictures a fixed
time after their step, with random stick input in rooms 2 and 8 for 6,300 frames, 100 ms each way,
±5 ms and 2% loss. Load reached 12.

| Build | More than 1 ms off | Missed their time | Input p50 ms |
|---|---|---|---|
| Before | 178 / 202 | 90 / 104 | 22.11 / 21.94 |
| Smaller clock shift | 154 / 119 | 84 / 64 | 21.12 / 21.37 |
| And postponed corrections | 107 / 97 | 55 / 54 | 21.78 / 21.47 |

At 100 ms round trip postponing made no clear difference, as most corrections fit.

**Windows, not measured.** The game's thread joins Windows' "Games" scheduling class, its GPU work
asks for above-normal priority, and the last stretch before a deadline spins for longer when the
timer keeps waking late. The `scheduling:` line in the log says whether Windows allowed the first two.

## From Play to the first picture

Released 0.9.13 against the launcher that builds the GameCube shaders ahead, 28 December 2026, on Star
(Ryzen 7 3700X, RTX 3070 Ti, Linux) with the Windows VM running. One run each, back to back. Seconds from
the click on **Start a run** to the first frame, or in a room from the first game's first output to both
games playing. Nothing after the first frame changes.

| GameCube | Before | After | Load before / after |
|---|---|---|---|
| Nothing compiled yet, solo | 8.52 | 1.34 (6.4×) | 4.5 / 3.6 |
| The same on a busy PC | 15.36 | 2.65 (5.8×) | 40 / 38 |
| Nothing compiled yet, room | 9.52 | 1.54 (6.2×) | 4.1 / 6.8 |
| Only the driver's cache gone | 1.30 | 0.90 (1.4×) | 7.7 / 6.1 |
| Everything compiled | 0.98 | 1.01 (same) | 8.3 / 8.3 |

Players meet the first rows after installing, after a graphics driver update and after changing graphics
settings; every other start is the last one. The build takes about 8 s here, from half a second after the
launcher opens, and 1.3 s with little to compile. A start 3 s into it took 5.3 s, at a load of 12.

**Tried and left out.** Making the PC game's Wine folder ahead of the first start: 8.39 s to the game's
window before, 12.26 s after. Keeping Wine running between PC games was left out here too, after two pairs of
runs, and is [done since](#a-pc-game-in-wine-that-is-already-up).

**Other waits in 0.9.13.** The launcher's window opens in 0.10 to 0.17 s. After closing the window, the
GameCube game is gone in 0.34 s. A PC room took 8.3 s until both played.

**Not measured:** Windows, slower GPUs, and other makes of GPU.

## A PC game in Wine that is already up

Main before the change against the change, 2 January 2027, on Star (Ryzen 7 3700X, RTX 3070 Ti, Linux), load 2 to 13, with Proton 11.0-3.
Seconds from the launcher's own start of the game to its first picture, both ways in turn. Median, and the lowest and highest.
The rows below the first three are from before the Wines shared their files, other than the one for two threads.

| PC game on Linux | Before | After |
|---|---|---|
| Solo, 5 each | 2.60 (2.58–3.19) | 1.12 (1.10–1.12), 2.3× |
| Solo, an earlier version of the change, 6 each | 2.66 (2.58–2.74) | 1.14 (1.12–1.19), 2.3× |
| The same in a busier moment, 3 each | 3.31 (2.98–3.49) | 1.63 (1.37–1.81), 2.0× |
| Solo, before the Wines shared their files, 6 each | 2.57 (2.56–2.68) | 1.04 (1.02–1.05), 2.5× |
| Both games of a room, on one computer, 4 each | 3.23 (3.17–3.64) | 1.54 (1.47–1.60), 2.1× |
| A quick reset, by ending the game and starting it again, 4 each | 2.31 (2.23–2.69) | 1.03 (0.99–1.06), 2.2× |
| In the Wine for Wayland, 4 each | 2.40 (2.32–2.64) | 1.07 (1.04–1.20), 2.2× |
| Two threads of one core, 4 each | 2.82 (2.81–2.86) | 1.24 (1.22–1.25), 2.3× |
| Game and Wine not in memory, 3 each | 2.66 (2.64–2.69) | 1.06 (1.04–1.22), 2.5× |

The launcher keeps a small program running in the game's Wine (`podrace-pc.exe --hold`), so Wine and its desktop are up. That program also
makes the check for DXVK, which took the game 0.3 s. `starts_the_game` in `pc/held.rs` takes these numbers again.

**Play pressed while that program is still starting,** which takes 1.6 s: 2.55 s at once, 2.27 after 0.4 s, 1.55 after 1 s, and 1.05 after
1.8 s, where one without that program took 2.62 (4 each). On two threads of one core the two checks for DXVK get in each other's way: 3.04 s
at once (2.74–4.39), where one without took 2.82 (10 each).

**What it costs while it waits:** 105 to 113 MB in 11 programs, and 5 ms of processor time a second. Wine's controller driver wakes 1,000 times
a second meanwhile. So it ends after 5 minutes without input, or one behind another window.

**What a game in there gets:** the same files in every program, the same window, and its own sound device. `checks.py quick` passes.

**What Wine looks at only when it starts** made a difference in two cases, so the launcher starts that Wine over when the input devices or the
screens change. A game that starts just then gets a Wine of its own, as before.

- **Controllers:** Wine numbers them in the system's order as it starts, and after that as they come. Of two Xbox pads (virtual ones), one that
  was away when Wine started and then came back was second there, and first in a Wine that starts then.
- **The main screen:** after a change from 1280x720 to 1600x900 the game drew 960x720 in that Wine, and 1200x900 in one that starts then.

**Wine saves its registry 30 s after it starts,** which has made one picture late in some runs. That now comes 30 s after Wine is up instead of 30 s
into the game. Neither way had a late picture at that moment in two runs each.

**Left out before, on two pairs of runs:** 4.44 and 2.29 s before, 1.57 and 1.94 s after, the first with cold files. An update of Wine would
also have broken the next start. Each version has had a folder of its own since.

**Not measured:** real controllers, a laptop's battery, and other graphics cards.

## Preparing GameCube replays

Main before the change against the change, 28 December 2026, on Star (Ryzen 7 3700X, Linux) with the
Windows VM running. Same compiler, same recordings, prepared as the launcher does it, one run each. The load was
between 3 and 5 all through. Seconds until every part of the timeline is filled in, starting the emulator included.

| Recording | Length | Before | After | Per hour of play, before / after |
|---|---|---|---|---|
| Solo, all four files | 9:28 | 96.4 | 61.7 (1.56×) | 612 / 391 |
| – up to the 1st reset, 5 level changes | 2:38 | 26.7 | 15.2 (1.76×) | |
| – up to the 2nd reset, 5 level changes | 2:21 | 24.9 | 10.2 (2.45×) | |
| – up to the 3rd reset, 2 level changes | 2:22 | 23.7 | 19.4 (1.22×) | |
| – to the end, 1 level change | 2:07 | 21.2 | 16.9 (1.25×) | |
| Co-op | 2:27 | 22.2 | 20.4 (1.09×) | 543 / 500 |
| Converted from a console | 12:01 | 75.4 | 66.7 (1.13×) | 377 / 333 |

The solo run is a script that mashes through menus and runs about, with the console's reset button pressed three
times. The other two are real runs. A reset starts a new file, and each file is prepared by itself.

**What gives it.** Storing only what changed since the last state helps every recording a little. The rest is up to
three more processes for a solo run, which start from the states that it stored at its level changes. A file with one
or two of those had no use for them. The longest stretch without a level change sets the limit: in the first file it is
65% of the whole. Four processes used 2.7 GB in all, the largest 740 MB.

**In real time** it is little for a short attempt: 5 to 15 s of a wait that happens after the run, unseen. For
co-op and console recordings it is about 45 s per hour of play.

**Also cheaper:** storing a state at a level change during a solo run, 9 to 11 ms before and 6 to 7 ms after.

**The same states.** In the second file, 73 states that the shared parts and one process alone both stored had the same
game memory, L1 cache, ARAM and memory cards. The savestates differed only in the parts listed in [ORCA.md](../ORCA.md#replays).
A solo run recorded with the released 0.9.13 opens and ends verified.

**Not measured:** Windows, a PC with fewer cores, and a real solo run of an hour.

## What an update leaves of the files to jump with

Main before the change against the change, 2 January 2027, on Star (Ryzen 7 3700X, NVMe, Linux), on a copy of a real data folder after
eight days of play and 20 or so updates. A file to jump with opens only in the build that made it. They used to go when a folder passed its limit,
6 GiB for PC and 2 GiB for GameCube, so with both full an update left up to 6.4 and 2.1 GB that nothing could open.

| | Before | After Podrace starts |
|---|---|---|
| PC | 33 files, 3,017 MB (28 of them, 1,735 MB, in a format that no game opens any more) | 0 |
| GameCube | 43 files, 2,147 MB, from 23 builds | 0 |

The first start also deletes what the current build stored before its files had a folder of their own. From then on they stay until the next
update. What is watched, or next to be, is stored again: here that was 1.3 GB of the 5.2.

| Median of five, load 4 | Before | After |
|---|---|---|
| Launcher's start to its first picture, folders empty | 134 ms (127–185) | 134 ms (133–155) |
| – with the folder above | 136 ms (128–147) | 140 ms (127–152), and the files are gone after 142 ms |
| – with 5,000 files of 4 KB | 136 ms (121–158) | 142 ms (140–177), gone after 301 ms |
| – the folder above on half a processor, emulator not in memory (three runs, emulated, load 6) | 160 ms (147–185) | 198 ms (192–223), gone after 211 ms |
| PC: 50 jumps in one viewing of 2:39 | 13 ms, slowest 3.8 s | 13 ms, slowest 3.9 s |
| GameCube: 50 jumps, each in a viewing of its own | 357 ms, slowest 742 | 348 ms, slowest 765 |

The slowest PC jump is the first, which waits for the game to start. The game and the emulator are the same ones in both halves.

To know its build, the launcher reads the emulator once (27 MB on Linux), on a thread of its own and only if there are files for it. That takes an old
PC with a slow disk a few tenths of a second. If a GameCube game starts before that, the start reads it, and the emulator then finds
it in memory. On a disk that takes 20 ms for each step the first picture came after 124 ms.

**Tried on purpose:** a folder that can't be written, a file held open, Podrace killed halfway, links in the folder and out of it, and other
files with the same endings. Podrace opened each time, left what it has to leave, and did the rest at the next start.

**Not measured:** Windows, where only the tests ran, and how long the click on **Delete** takes for a console recording whose attempts start after
a reset. The launcher cuts each of those out to know its size.

## Saving a run as a video

29 December 2026, on Star (Ryzen 7 3700X, RTX 3070 Ti, Linux), through the launcher's own code. Every run had half
of the processor (6 threads), and other agents' jobs had the other half and used the graphics card too, so these are
low. H.264 from the graphics card's encoder, at 1080p.

| Run | Length | Games at once | Took | Times as fast as played | Before NV12 |
|---|---|---|---|---|---|
| GameCube, 5,910 frames | 99.1 s | 1 | 34.7 s | 2.9 | 73.7 s |
| GameCube, the same, nothing stored for it | 99.1 s | 3 | 33.5 s | 3.0 | 47.9 s |
| PC, the opening movie and the cantina | 93.3 s | 1 | 43.0 s | 2.2 | 85.5 s |
| PC, three recordings with restarts | 197.3 s | 1 | 81.4 s | 2.4 | 186.3 s |
| PC, the same | 197.3 s | 3 | 64.7 s | 3.0 | |
| PC, one recording of 12,187 frames | 210.6 s | 1 | 84.7 s | 2.5 | |
| PC, the same | 210.6 s | 3 | 61.4 s | 3.4 | |

**Combined runs**, at 720p with two games at once: a GameCube run of two recordings, 198.2 s of video, took 31.0 s
(6.4 times as fast as played), and a PC run of two, 144.8 s, took 29.4 s (4.9 times).

**The same video.** Filmed by three emulators, every picture is the one that a single emulator gives, and the sound
differs by at most 5 in 32,768. Each emulator plays 8 frames before its part and 2 after it for the sound alone,
which the launcher needs to bring the console's 32,029 Hz to 48,000 Hz without a click at the joins. Two videos by
one emulator have the same sound to the sample.

**NV12.** The games send each picture as the encoder takes it: NV12 for BT.709 video, three eighths of the bytes
that four a pixel are. Making it takes the game 0.5 ms for a 1080p picture with SSSE3 and 3.3 ms without. Before,
they sent four bytes a pixel and FFmpeg converted them, which was most of the time a video took. The file says
what its colours are, which it didn't before, and its pictures are within one level in 255 of the old ones.
FFmpeg has to be told the colours of what it reads as well as of what it writes: told the second alone, it
converts every picture again by way of RGB, at 16 ms of processor time for each.

**What limits it now.** On GameCube, the emulator: alone, with the pictures thrown away, it plays this run at
230 frames a second at 640×480 and 178 at 1440×1080, and one emulator's video was made at 171. Three emulators
were no faster than one here because six threads (three cores) are not enough for them; they are for a PC with its
cores free.
On PC the game plays at 457 and 268 alone, and its video was made at 160 to 175: the game is waiting for its
pictures to be taken, each of which is copied five times on its way to the graphics card (out of the game, through
a socket, through a pipe). One encoder alone takes 410 pictures a second at 1080p from a pipe and 470 from a file.

**Several games for one PC recording.** A PC recording of two minutes or more is shared between the games that
run at once, in pieces of a minute or more (equal ones when this was measured). Each game plays what comes before its piece without drawing it, at
some 2,200 frames a second, and films from there. It draws the last 60 of those steps, or 720 in a room whose light
adapts, so that its first picture has what the ones before it leave on the screen. It does the same before the last
pause, as the picture behind the menu stays until the pause ends, and it draws all of a movie, which is read a picture
at a time.
On the steps that it doesn't draw it still hands every sound its volume and place, which the game otherwise
leaves out with the drawing: without that, sounds that began there were a little off for 2 to 5 s into the
piece. With it, the videos by one, two and three games have the same sound to the sample (two recordings, 93 s
and 211 s), the same frames, and pictures that differ only as two encodings of one picture do (46 dB at least).
This is how it is without moments stored for the run. With them, games
[start at their pieces](#parts-that-start-at-a-stored-moment).

**Stored states.** An emulator that starts in the middle of a run goes there from the nearest state that was stored
for it, and plays the rest unseen at 400 to 480 frames a second. With none stored, three emulators still finish
sooner than one: the last of them gets to its part while the first two film theirs.

**Not measured:** a PC with nothing else running, where several games at once should gain far more than they do
on six threads; Windows, macOS, other encoders, and a run of an hour.

### Shared memory and more games at once

31 December 2026, on the same PC and through the launcher's own code. A run had half of the processor (6 threads,
3 cores) unless it says otherwise, and other agents' jobs had the other half at times, which is most of the
spread. H.264 from the graphics card's encoder. "Before" is 1.1.1. The fastest of each are with the package that
the pull request's checks built and an FFmpeg rebuilt from the changed script.

| Run | Size | Games at once | Took | Times as fast as played |
|---|---|---|---|---|
| PC, one recording of 7,742 frames (129.0 s), before | 1920×1080 | 1 | 43.6 s | 3.0 |
| The same | 1920×1080 | 1 | 26.4 to 33.4 s | 3.9 to 4.9 |
| The same, before | 1920×1080 | 2 | 35.3 s | 3.7 |
| The same | 1920×1080 | 2 | 23.0 to 26.9 s | 4.8 to 5.6 |
| The same | 1280×720 | 2 | 22.1 s | 5.9 |
| The same twice at once, a half each: 4 games on 12 threads, before | 1920×1080 | 4 | 43.4 and 43.9 s | 5.9 together |
| The same twice at once | 1920×1080 | 4 | 25.1 to 30.1 s each | 9.0 to 9.9 together |
| GameCube, 12,776 frames (213.1 s), before | 1440×1080 | 1 | 66.4 s | 3.2 |
| The same | 1440×1080 | 1 | 68.5 s | 3.1 |
| The same, nothing stored for it, before | 1440×1080 | 2 | 60.8 s | 3.5 |
| The same, nothing stored for it | 1440×1080 | 2 | 50.0 to 62.7 s | 3.4 to 4.3 |
| The same twice at once, a half each: 4 emulators, nothing stored | 1440×1080 | 4 | 59.1 and 67.0 s | 6.8 together |

Before, four PC games on 12 threads made video 1.6 times as fast as two on 6. Now they make it nearly twice as
fast.

**What changed.** A game writes each picture into memory that it shares with the launcher (a file in `/dev/shm`,
or in the temporary folder on Windows, named in `PODRACE_VIDEO_RING`) and sends only the slot's number. The
launcher gives a slot back with one byte, in the order the slots were used. On Linux it lends the slot's pages to
the encoder's pipe (`vmsplice`) instead of copying them in, and asks the pipe how much is still unread before it
gives a slot back. A picture of 1920×1080 was copied five times on its way to the graphics card. Now the game
makes it in the shared memory, and it is copied once before FFmpeg has it, out of the pipe. If the memory can't be opened, pictures go through the
socket as before. The PC game converts and sends its pictures on a thread of its own, and a video's game no
longer stores moments and steps to undo, which it wrote and never read. The emulator used to stop after every
frame until the graphics card had drawn it. Up to three frames now wait.

**Games at once** are one for every three processor threads, at most eight: 2 on 6 threads, 5 on 16. With three
or more, NVIDIA's encoder writes the baseline profile, which it does a quarter faster (1,000 pictures a second of
1440×1080 against 808) for files an eighth larger. Since then there are [fewer for larger
pictures](#the-same-video-with-less-of-the-processor).

**PC pieces that finish together.** A game plays up to its piece before it films it, at ten times the speed, so
equal pieces leave the last game filming when the first is done. Each piece is now nine tenths of the one before
it. For an hour and eight games every game then has the same work, 37,926 frames' worth, against 45,900 for the
last of eight equal pieces.

**Sound in shares.** One AAC encoder takes 3.0 s for 213 s of sound, so about a minute for an hour, after the
pictures are done. A run of a minute or more is now split between several encoders, as many as there are
threads and at least 30 s each. Each gets 8 frames before its share and 4 after it, which are thrown away, so that it has settled by
the first frame that is kept. A tone through the joins is within 300 in 32,768 of the tone that was sent, as it
is with one encoder. The FFmpeg that comes with Podrace gets the `adts` muxer and the `aac` demuxer, parser and
decoder for this: without the decoder it can't tell the rate of the sound it reads back ("sample rate not set").
With an FFmpeg that can't do one of these, one encoder takes all of it as before. Joining the PC run took 1.0 s
against 2.2 to 2.5 s, and the GameCube run 1.5 s against 3.3 to 3.6 s. The first share is to the sample what one
encoder writes. The later ones are another encoding of the same sound, 38 dB below it on the PC run, with no
more of a difference where two shares meet than after it. The sound is also up to 21 ms longer than the
pictures, as it ends on a whole frame of 1,024 samples.

**The same video.** With one game, every one of the PC run's 7,742 pictures and the GameCube run's 12,776 is the
same as 1.1.1's to the bit, and so is the decoded sound when one encoder takes it. With two games the PC run's sound is still the same to
the sample and its pictures differ as two encodings of one picture do (46.8 dB at least). The GameCube run with
two emulators differs from one emulator's in sound after the join, by up to 4,856 in 32,768 once AAC has encoded
both, and 1.1.1 with three emulators differs in the same way (5,975).

**What limits it now.** One PC game's video is made at 254 to 284 pictures a second. On 29 December a game
alone, drawing 1080p pictures that nobody took, played another recording at 268: a game is now about as fast as
it can be, and more speed comes from more games. Two on three cores are short of processor. Four on six cores
made 635 to 693 pictures a second together. The graphics card's encoder is the next limit, at about 800 to 1,000 pictures a second of 1440×1080
when nothing else uses the card, which is 13 to 17 times as fast as played, and less for 1920×1080. On GameCube
one emulator is no faster than before (3.1 against 3.2), and two are a little faster at most: it emulates the
console at about that speed in the mode that replays need, and shared memory doesn't change that. More emulators
at once is all that helps, each starting from a stored state.

**An hour.** Not measured: there is no recording of an hour on this PC. From the four-game runs above, an hour of
PC video at 1080p would take 6 to 7 minutes on 12 threads: nearly all of it filming, up to a minute and a
quarter of a game's time getting to its piece, and seconds joining. A whole 16-thread PC runs five games.

### How large a video gets

31 December 2026 and 1 January 2027, through the launcher's own export. Podrace says how large a video gets before it
saves it, so these are what its numbers (`bytes_a_second` in `Launcher/podrace/src/video.rs`) come from. Every encoder is
told to keep the same quality, so what is on the screen decides how large the video gets.

| Video | Size | Encoder | MB a second |
|---|---|---|---|
| PC, 30 s of play | 854×480 | NVIDIA | 0.62 |
| The same | 1280×720 | NVIDIA | 0.96 |
| The same | 1920×1080 | NVIDIA | 1.55 |
| The same | 2560×1440 | NVIDIA | 2.14 |
| The same | 3840×2160 | NVIDIA | 3.56 |
| The same | 854×480 | The processor | 0.60 |
| The same | 1920×1080 | The processor | 1.82 |
| PC, two other parts of the same run, 30 s each | 1920×1080 | NVIDIA | 1.75 and 2.12 |
| PC, a run of 28 minutes, three games at once | 1920×1080 | NVIDIA | 2.5 |
| GameCube, 99 s and 48 s | 1440×1080 | NVIDIA | 1.03 and 1.04 |

- **Size:** a video with four times the pixels gets 2.2 times as large (pixels to the power of 0.58).
- **What Podrace says:** 2.5 MB a second for PC and 1.5 MB for GameCube, both at 1920×1080. That is on the high side for
  one game at once, as the baseline profile that three or more games get makes the file an eighth larger.
- **Space until it's done:** twice the video, because the parts stay until they are joined into the whole file.

**Not measured:** AMD's and Intel's encoders, a whole GameCube run, and GameCube above 1080p.

### Pictures read where the game left them

31 December 2026, later the same day, on the same PC with no other agent's work running, though the PC was in
use. Every run had half of the processor (6 threads, 3 cores) and NVIDIA's encoder. The first column is 1.1.1, the second is
[shared memory](#shared-memory-and-more-games-at-once) as it was merged, measured again here because the table
above was taken beside other work, and the third is this change. Each is times as fast as played, with how long
the whole export took.

| Run | Size | Games at once | 1.1.1 | Shared memory | Now |
|---|---|---|---|---|---|
| PC, 7,742 frames (129.0 s) | 1920×1080 | 1 | 3.0 (43.7 s) | 4.3 to 5.0 (26.0 to 30.3 s) | 6.4 to 6.6 (19.7 to 20.2 s) |
| The same | 1920×1080 | 2 | 3.6 (35.8 s) | 5.6 to 5.8 (22.1 to 23.0 s) | 6.1 to 7.1 (18.2 to 21.3 s) |
| The same | 2560×1440 | 1 | 1.9 (69.2 s) | 3.0 to 3.2 | 4.8 (27.1 s) |
| The same | 2560×1440 | 2 | 2.4 | 4.1 (31.1 s) | 4.3 to 5.0 (25.8 to 30.3 s) |
| GameCube, 12,776 frames (213.1 s) | 1440×1080 | 1 | 3.2 (66.1 s) | 4.0 (53.1 s) | 4.5 (47.1 s) |
| The same | 1920×1440 | 1 | 2.8 (77.3 s) | 3.9 (55.0 s) | 4.1 (52.0 s) |

The table above says that one emulator was no faster with shared memory. On a quiet PC it was a quarter faster.

**What the processor did for one PC game at 1080p.** With shared memory as merged, a game's video took about
3.75 threads' worth for 290 pictures a second. 1.4 of those were the pipe to FFmpeg: FFmpeg reading each picture
out of it (0.7), and the launcher's thread that fills it (0.7), nearly all of that inside the system. Now it takes
about 2.5 for 420: the game's own two threads (1.5), DXVK's (0.5), FFmpeg's encoder thread handing pictures to
the card (0.3) and Wine's server (0.1). The launcher and the rest of FFmpeg are below 0.05 together.

**The reader.** `Tools/podrace/ffmpeg/podrace_ring.c` is built into the FFmpeg that comes with Podrace as the
`podrace_ring` input. It maps the same file as the game and the launcher, and the launcher writes eight bytes to
its input for each picture: which slot, and for how many frames. The encoder reads the picture from where the
game wrote it, and when nothing in FFmpeg holds it any longer the slot's number comes back on FFmpeg's output,
which is when the launcher gives the slot back to the game. A picture that came through the socket follows its
eight bytes. FFmpeg is started with `-nofind_stream_info`, as it would otherwise read pictures ahead, and a
picture read ahead is a slot kept. FFmpeg keeps the newest picture until the next arrives, so a game has five of
its six slots.

When it chooses an encoder, the launcher asks FFmpeg whether it has that input and then tries the encoder
through it with three pictures. An encoder that hasn't given the first back within three seconds would leave a
game without a slot, so it gets `-ring_copy 1`: the reader copies each picture and frees the slot at once. NVIDIA's
encoder and x264 give them back at once. AMD's wasn't tried: as FFmpeg uses it, it copies each picture too. An
FFmpeg without the input, such as a system's, gets pictures through its pipe as before. Either way the file is
the same to the byte (PC with one game and with two, GameCube with one emulator), and with one PC game it is
the file that shared memory as merged made. The Windows build of the reader was tried under Wine with
x264 and a file in `/dev/shm`, not on Windows.

**The game's records were held back.** With the pipe gone the PC game got slower, 3.9 against 4.9, while using
less of the processor. Its thread that sends pictures spent 15 s of a 33 s export waiting for a slot, 14 ms at a
time, though the launcher had given every slot back. A record that names a slot is 28 bytes, written as two
small pieces, and the system keeps a small piece back until the other end has acknowledged the one before it
(Nagle's algorithm), which the other end puts off when it has nothing to say. So the launcher didn't hear of
pictures that were ready, and the game ran out of slots. The game now sets `TCP_NODELAY` and writes a record's
first two pieces as one. That alone took the pipe's way from 4.9 to 5.2, and the wait for a slot from 15 s to
1 s with the reader. The emulator's socket already had it set.

**NVIDIA's plainer profile stays for three games or more.** With two games on three cores it made no
difference (6.4 against 6.1 at 1080p, 4.4 against 4.3 at 2560×1440, within what the same run varies by) for a
file 14 to 16% larger: two games there are short of processor, not of the card's encoder.

**What limits it now.** One PC game's own thread is busy all the time at 420 pictures a second of 1080p, and
more speed comes from more games, each of which wants about two and a half threads. An emulator wants under
two. On three cores two PC games are short of processor, and how much faster they are than one depends on what
else the PC is doing. With enough cores the graphics card's encoder is
next: on this card about 1,000 pictures a second of 1440×1080 and 615 of 1920×1440, which is 16 and 10 times as
fast as played, and 450 to 470 of 2560×1440, which is 7.5 times. Not measured here: more than half of this PC's
processor at once, Windows, AMD's encoder, a GameCube run with stored states, and an hour.

**Without a graphics card's encoder** x264 is what takes the time. On 600 pictures of this run at 1080p, alone on
six threads:

| x264 | Pictures a second | Processor time for a picture | Size | PSNR |
|---|---|---|---|---|
| `superfast`, CRF 18 (what Podrace uses) | 150 | 27.6 ms | 23.0 MB | 40.3 dB |
| The same without B-frames | 233 | 24.4 ms | 27.6 MB | 40.5 dB |
| `ultrafast`, CRF 18 | 377 | 14.1 ms | 41.4 MB | 40.4 dB |
| `ultrafast`, CRF 20 | 388 | 13.2 ms | 32.5 MB | 39.9 dB |

A game's own part is about 6 ms a picture, so `ultrafast` would make a video about 1.6 times as fast for a file
1.4 to 1.8 times the size. That is left for the quality presets on the [roadmap](ROADMAP.md): an hour at 1080p is
already 8 GB.

**Not checked:** Windows (the shared memory and the emulator's waiting frames are untested there), AMD's and
Intel's encoders and x264 with more than two games, a GameCube run with stored states, and the FFmpeg that
comes with Podrace on Windows.

### A run of 28 minutes

1 January 2027, on the same PC, with half of the processor (6 threads) and other agents' jobs on the rest. A PC recording
of 99,787 frames, which is 27:55 of video, at 1920×1080 with NVIDIA's encoder and three games at once. It took 197.8 s,
8.5 times as fast as played, and the file is 4.2 GB.

| | Took |
|---|---|
| Starting | 1.3 s |
| The games, until the last was done | 182.5 s. While all three filmed they made 600 to 630 pictures a second together |
| The sound, with six encoders at once | about 8 s |
| Joining | about 6 s |

The second game's first picture came after 27 s and the third's after 48 s: each plays up to its piece unseen, at about
1,550 steps a second here. That was an eighth of what the three did in all. They waited for the encoder for 5 s together.

**The index at the front.** An MP4 has an index of where each picture and sound is, and with it at the front a player can
begin before it has the whole file. FFmpeg got it there by writing the file and then all of it once more. Podrace now
has it keep room from the start, for any run long enough that its sound is encoded in shares. Joining this one took 3.1 to
3.2 s instead of 5.3 to 6.1 s, on an NVMe drive and with the parts still in memory. The pictures and sound in it are the
same to the byte, and the file is 0.1% larger. Not measured: a slower disk, where writing it twice costs more.

### Parts that start at a stored moment

1 January 2027, on the same PC with half of the processor (6 threads), NVIDIA's encoder and the recording of 28 minutes
above, at 1920×1080. The launcher stores a run's moments after it, for [jumping](#jumping-anywhere-in-a-pc-replay). A
video's games now start at those, with the sound that was playing, instead of playing up to their pieces unseen.

| Saved | Games at once | From the run's start | From stored moments |
|---|---|---|---|
| 30.0 s, from 16:40 on | 1 | 22.0 s | 7.5 s |
| 60.2 s from there | 1, now 2 | 26.3 s | 11.2 s |
| 183.8 s from there | 2 | 39.3 and 41.6 s | 22.9 and 23.7 s |
| All 1,674.8 s | 3 | 194.9 s | 188.5 and 194.4 s |

Storing this run's moments takes 49 s and 438 MiB, where it was 43 s and 410 MiB without the sound. The later in the run
a part is, the more this saves. All of the run takes about as long as before: on three cores the games are short of
processor, and make 550 to 575 pictures a second together however they start. Not measured: the same with all 12 threads
and four games.

**The same video.** Parts that began at 174 places in the three episodes and this run, each from the nearest moment, were
compared with one game that played on from the start: every picture was the same to the bit, and the sound to the sample.
So were 41 parts at 1920×1080 from moments stored at 640×480, and 59 from moments stored at 2560×1440. The launcher's own
video of those 183.8 s has the same sound to the sample, and pictures that differ as two encodings of one do (46.6 dB at
least). So has its video of all 1,674.8 s: 100,486 pictures, 48.7 dB at least when compared at half the size.

**Pieces.** Games that start where they film have equal pieces, of 30 s or more instead of a minute. More pieces than
games made those 183.8 s slower (28.8 s with two pieces, 32.2 s with four and 35.5 s with six, with an FFmpeg that reads
from a pipe), as each game takes 3 to 5 s to its first picture. A video of 20 s took 7.1 s with one game and 7.7 s with
two.

**When a moment can't be used.** Files with flipped bytes, with zeros in them and cut off in the middle all gave the right
video, as did one that was still being written. A game that finds damage deletes the file and plays from the start. With
only the first 41,000 frames' moments stored, those 30.0 s took 13.3 s: the game goes to the last moment there is and
plays on from there. The video was the same file, to the byte, as with all of them.

### The same video with less of the processor

2 January 2027, on the same PC, through the launcher's own export and NVIDIA's encoder. The PC recording is 64 minutes long
and its picture is 4:3, so that 1440p is 1920×1440. Half of the processor (6 threads), and other agents' jobs on the rest.

| Saved | Games at once | 1.2.3 | Now | Processor time, 1.2.3 | Now |
|---|---|---|---|---|---|
| PC, 1920×1440, pictures a second while all film | 2 | 448 to 469 | 566 to 579 | 10.1 ms a picture | 6.0 ms |
| The same | 3 | 480 to 515 | 620 to 626 | 10.0 ms | 4.8 ms |
| PC, 1440×1080 | 2 | 577 to 696 | 741 to 901 | 7.2 ms | 5.1 ms |
| A minute of it at 1920×1440, the whole export | 2 | 14.5 to 15.3 s | 12.8 to 13.9 s | 53 and 54 s | 36 and 41 s |
| GameCube, 59.8 s at 1920×1440 | 2 | 18.2 s | 16.9 s | | |
| GameCube, 29.8 s at 1920×1440 | 1 | 9.7 and 11.3 s | 8.6 and 10.7 s | 24.6 s | 20.0 s |

With all 12 threads 1.2.3 made no more: its five games filmed 453 to 501 pictures a second of 1920×1440, for 10.6 threads'
worth of processor. Three games now take about three threads' worth for 620, which is 10.4 times as fast as played.

**What another program notices.** One that wants the processor for 4 ms at a time, with the three games at 1920×1440 on the same
six threads:

| | Nothing else running | 1.2.3 | Now |
|---|---|---|---|
| Those 4 ms took, 95 in 100 times at most | 4.3 ms | 10.2 ms | 4.3 ms |
| 99 in 100 times at most | 4.5 ms | 14.8 ms | 5.4 ms |
| The worst | 4.6 ms | 17.0 ms | 6.0 ms |
| It woke late, 95 in 100 times at most | 0.1 ms | 3.0 ms | 0.3 ms |
| It waited for the graphics card to do next to nothing, 95 in 100 times at most | 0.1 ms | 1.7 ms | 0.6 ms |

**The graphics card makes the colours.** A game used to read each picture back with four bytes a pixel and make it NV12 on the
processor, which was a quarter of all that an export used. Now the card draws it as NV12 into a target a quarter as wide, each
pixel of which is four bytes of NV12, and three eighths of the bytes are read back (`Launcher/pc/nv12-card.h`, and
`GenerateNv12PixelShader` in the emulator). Where a card can't, the processor does it as before, and the game's log says which
of them it was. The copy into the shared memory goes past the processor's cache: 0.21 ms instead of 0.41 ms for a picture of
1920×1440.

**The card fetches the pictures itself.** FFmpeg gave NVIDIA's encoder each picture by having the processor copy it into memory
of the driver's that is slow to write, an eighth of all that an export used. Now its reader registers the shared memory with the
driver, and the card copies each picture out of it (`-ring_card 1`). On 4,000 pictures of 1920×1440 that takes 0.45 ms of
processor time a picture instead of 1.03 ms, for the same file to the byte. At most six pictures are on the card at once. The
launcher tries this way first with an NVIDIA card, and the one before it if it doesn't work.

**A lower priority.** The games and encoders of a video run at nice 10 on Linux and at below normal on Windows, where the
graphics card is asked to do theirs last too. A game that films had asked Windows for a raised priority on the card, and the
emulator for a raised one on the processor, as when they are played. Wine's server and services stay as they are, because a game
that is played may use the same ones. On Linux the graphics card shares its time equally: DXVK has no setting for it.

**As many games as the encoder can take.** It is the limit now, and a game that waits for it only costs memory (380 to 480 MB).
So a video with a graphics card's encoder takes as many games as fill it and one more, where the processor has room for them:

| Size | One PC game alone, pictures a second | NVIDIA's encoder alone | PC games | Emulators |
|---|---|---|---|---|
| 960×720 | 701 to 887 | 2,098 | 7 | 8 |
| 1440×1080 | 652 to 869 | 1,072 | 4 | 6 |
| 1920×1440 | 523 to 563 | 631 | 3 | 4 |
| 2880×2160 | 232 to 267 | 268 | 2 | 3 |

One emulator alone makes 210 to 260 of 1920×1440. AMD's and Intel's encoders are taken to be as fast as NVIDIA's.

**The encoder's settings stay.** Where the games fill it, it gets the plainer profile, as it did from three games on.

| NVIDIA's encoder alone, 1920×1440 | Pictures a second | MB a second of video |
|---|---|---|
| H.264 high, `p1`, quality 20 (where the games don't fill it) | 568 to 571 | 5.1 |
| H.264 baseline (where they do) | 631 | 5.9 |
| The same with one reference picture | 641 to 643 | 6.0 |
| H.264 high without CABAC | 615 | |
| H.264 high, `p2` | 528 | |
| H.264 high, tuned for low latency | 530 to 539 | |
| H.265 `p1`, quality 20 | 520 | 5.0 |
| H.265 `p1`, quality 23 | 547 | 3.3 |

So H.265 would make smaller files, not faster ones.

**The same pictures.** Compared without loss with 1.2.3's, 600 pictures of the PC run at 960×720 are at most 2 apart of 255 (94%
of the light and 85% of the colour are equal, and all but a few of the others are 1 apart). 319 of a GameCube run are at most 1
apart, with Vulkan and with OpenGL. `Launcher/pc/video-test.c` checks this at six sizes, whatever the game has set on its device,
and that the device is as it was afterwards. It runs on Windows in every pull request. That found what Wine and DXVK don't show:
while a block of settings is recorded, Windows has other functions in the device's table, and puts its own back afterwards, not
Podrace's.

**Not checked:** all 12 threads at once with this change, an NVIDIA card on Windows, where the driver may refuse the shared memory
and copy each picture itself, AMD's and Intel's cards, and a GameCube run with Direct3D.

## Waits on the Replays page

This pass followed two waits on the Replays page through file I/O and parsing. Measurements are
from local captures on an AMD Ryzen 7 3700X under Linux, with the launcher's Cargo test profile and
warm OS caches. Timings cover launcher work. They do not include the PC game starting or a frame
reaching the display.

| Work | Before | After | Change |
| --- | ---: | ---: | ---: |
| Output writes to convert a Wii capture and export its attempt | 6,450 | 18 | 358× fewer writes |
| Convert, reload and export the same Wii capture on local storage | 237 ms | 231 ms | 6 ms saved |
| Walk a 12,511-frame PC replay clock | 5.07 ms | 3.05 ms | 1.66× faster |
| Checked parser passes for opening a PC segment and building its timeline | 2 | 1 | Half as many passes |
| Journals parsed per repeat refresh, with two populated mounts and an empty mount | All | 0 | Warm index reused |

The Wii timings are medians of seven runs of the existing `import_console_capture` test. The write
counts come from a separate `strace -f -e trace=write -yy` run, counting writes to the two output files.
The converted recording and exported attempt matched byte for byte. Buffering cuts file operations.
Copying a console run or an attempt now runs off the launcher thread, including the flush to storage.
That keeps the launcher responsive while waiting on the SD card or destination disk. Cutting an
attempt from a journal also stops scanning once it reaches the attempt's end.

The PC sample had 442 recorded frame times and 38 event times. The clock timings are medians of
seven passes over the same sample. The new timeline and validated playback data together took
22.5 ms. An additional full validation of that sample took 18.1 ms. SHA-256 input for replay cache
names is streamed in the same order as before. Playback keeps the same cache keys.

The two-card regression checks the persistent index after a repeat read. An empty mount used to
evict both populated mounts from the shared index. This check covers the work avoided on a repeat
refresh. There is no removable-media timing for it yet.

These changes cover replay handling on the launcher. The investigation did not establish a gain in
chapter loads, co-op frame pacing, or controller latency on current Windows hardware. Those still
require the game and display measurements in the [Windows check](pc-windows-check.md).

## Small hitches in play

1 January 2027, on Star (Ryzen 7 3700X, RTX 3070 Ti, Linux 7.4) with Proton 11.0-3, DXVK 3.2.1 and JP 1.0 in fullscreen on the hidden desktop,
silent audio. The pads come from two solo runs Ellie played on 1.1.12, of 5 and 28 minutes, whose logs show the hitches she saw. With them the
new build gives the same checksums as her recordings.

**Crossing into the next part of a level** was the one she noticed. In recorded runs, replays and co-op the game loads a room on the step that
asks for it, so that it comes on the same step every time, and that step's picture waited for it. Two crossings of the short run, in ms:

| | The load | Saving the room it replaces | Time to the picture |
|---|---|---|---|
| In Ellie's run | | | 55.9, 44.4 |
| 1.1.12, files not in memory yet | 37.1, 13.5 | 6.4, 8.6 | 61.9, 40.6 |
| 1.1.12, files in memory | 23.8, 10.6 | 6.5, 5.0 | 48.9, 34.0 |
| A faster search in the room's settings, and fewer questions about its memory | 20.7, 10.5 | 2.6, 2.3 | |
| And its files read and its textures made ahead | 7.0, 5.9 | 2.7, 2.3 | 27.8, 26.5 |
| And the step begun early | 6.8, 6.0 | 2.6, 2.3 | on time |

- **In every room that has such a line,** 215 crossings with the files in memory: the mean load went from 13.8 to 6.1 ms, p95 from 23.2 to 10.0
  and the longest from 38.6 to 17.4. All 1,670 checksums and all 279 pictures were the same with and without it.
- **The step is begun early** when the players are about to cross, in the wait before it. Its picture is still shown at its own time. Begun early
  on every 10th step, which is far more often than in play, 97.1% of 1,231 pictures were within 0.5 ms and the longest took 21.3 ms, against 96.1%
  and 21.8 ms without. Held to a fixed time as on Windows, it was 99.4% and 19.0 ms against 99.8% and 19.4 ms.
- **When a player joins,** the place between the players moves at once, which can be past a line. That was 5 of the 25 crossings in the long run,
  each with a picture 7 to 9 ms late. The game waits up to two seconds for that player's character to come into sight, and steps begin early during
  that wait if joining would cross the line. That leaves one of the 25, where the character was already in sight when START was pressed.
- **Debug messages.** The game tells a debugger about each name it can't find, hundreds in some rooms. That was half of some loads: room 42 took
  14 to 27 ms, and 4.6 to 6.3 ms without.

**`wineserver`** is one thread for every program in the prefix, and the timer that paced the game belongs to it. About 28 s into every game it
saves the registry, and nothing gets an answer for 13 to 40 ms. In Ellie's run a picture took 48 ms there. Waits now use the system's clock
directly, and the longest picture around that save was between 17.0 and 19.6 ms in four runs, two of them with the save kept from happening.

**Podrace's own runner** looked through the game's memory for its modules every 2 s at first and every 30 s later. On Wine the game's threads have
to answer that, and a picture took 2 to 6 ms longer each time. The game keeps that list itself now.

**After a solo run on Linux** the launcher's window stood still. It waits for the last lines of the game's log, and Wine's services keep the log
open after the game has gone: 174 to 557 ms in four runs, of which the window waited out up to 500. That wait now has a thread of its own. With a
program that held its output open for 250 and 600 ms, the window waited 241 and 500 ms before and not at all now (five runs each).

**What's left:**

- A player who presses START with their character in sight joins on that same step. If that crosses a line, its picture is 7 to 9 ms late.
- DXVK gives graphics memory back 20 s after it was last needed (`performTimedTasks`), which has no setting. That made one picture 5 ms late in
  each run, and 2 to 3 ms with pictures held to a fixed time.
- In one stretch of the short run, of about a second, the game's own step took 6 to 7.5 ms every third time in place of 3.

**When a picture is late,** the log's `late picture` lines now say [where its time went](../Launcher/pc/README.md#the-log). Nightly jobs on the
same PC held a test game up for 170 ms at a time, so time pictures on a quiet one.

## Which Wine on Linux

31 December 2026, on Star (Ryzen 7 3700X, RTX 3070 Ti, Linux 7.4) with DXVK 3.2.1, JP 1.0, 640×480 windowed on the hidden desktop, silent
audio. One solo run of 1,800 steps per row, without the right to raise priorities, as on most distributions. Other jobs ran beside them, so small
differences say nothing.

| Wine | Within 1 ms | Frame p50 / p99 ms | Input to Present p50 / p99 ms |
|---|---|---|---|
| 11.23, installed | 1,125 of 1,136 / 1,121 of 1,131 | 16.66 / 17.16, 16.67 / 17.14 | 1.36 / 2.25, 1.60 / 2.47 |
| Proton 11.0-3, Kron4ek's WoW64 build | 1,125 of 1,136 / 1,126 of 1,136 | 16.66 / 17.37, 16.66 / 17.35 | 1.69 / 3.09, 1.71 / 2.92 |
| The same without `/dev/ntsync` | 1,121 of 1,136 / 1,112 of 1,136 | 16.67 / 17.52, 16.66 / 17.65 | 1.80 / 3.18, 1.99 / 4.08 |
| 11.23, Kron4ek's WoW64 build | 1,094 of 1,131 | 16.65 / 17.71 | 1.41 / 2.73 |
| Proton on its Wayland driver, no XWayland | 1,106 of 1,129 | 16.66 / 17.59 | 1.58 / 3.18 |

The same again that day with the other builds Kron4ek makes, on his WoW64 ones only: three runs of 1,500 steps each, one at a time in changing order.

| Wine | Within 1 ms, all three | Worst frame ms, each run | Replay, seeking, live and a linked tour |
|---|---|---|---|
| Proton 11.0-3 | 2,475 of 2,508 (98.7%) | 19.49, 20.06, 19.57 | Pass |
| 11.23 | 2,434 of 2,507 (97.1%) | 34.77, 21.77, 40.63 | Pass |
| 11.23 staging | 2,396 of 2,508 (95.5%) | 22.35, 35.57, 36.66 | Pass |
| 12.0-rc2 | 2,433 of 2,508 (97.0%) | 20.71, 19.47, 21.37 | Pass |

- **Proton stays,** and each Podrace names the version it was tested with. It used to take the newest by itself.
- **Proton calls a pipe a character device** (`GetFileType`), where the others say pipe. Up to 1.1.6 no replay opened in it for that reason.
- **Proton paces as well as the newest Wine,** so the one Podrace keeps was picked for what it needs: glibc 2.25, no 32-bit libraries, and a
  74 MB download. GE-Proton needs glibc 2.38, which Debian 12 and Ubuntu 22.04 don't have, and is 571 MB.
- **A recording made on Wine 11.23 verified under Proton,** played without its stored states.
- **The Wayland driver** had one Present of over 300 ms and 7 pictures over 25 ms in play. Its window was never looked at, and
  [shows nothing](#wayland-or-xwayland).
- **A stick movement** on a virtual Xbox pad reached `XInputGetState` after 0.78 ms (p50) and 1.37 ms (p99) on 11.23, and 0.86 and
  1.48 ms on Proton. Without Wine's SDL backend it was 0.27 and 0.41 ms. SDL stays: it knows more controllers.
- **Raised priorities, left out.** Most distributions give Wine no right to raise them. RealtimeKit can, and was tried on the game's
  main thread, DXVK's and `wineserver` at nice -10, with 10 busy threads on the 6 the game had. In one pair of runs, 963 of 1,135 pictures were
  within 1 ms with it and 921 of 1,134 without. In a scheduling test alone the median step ended 0.55 ms sooner, and p99 was the same.
- **The DXVK check** took over 10 s under that load once, and the game then used Wine's own Direct3D. It gets 30 s now.

## Wayland or XWayland

31 December 2026, on Star with DXVK 3.2.1 and JP 1.0 in fullscreen, on KWin 6.8.4 and Hyprland 0.57.2 without a real screen. Wine is Kron4ek's
builds. Each picture was checked in the desktop's own screenshots.

**Sharpness is the difference.** What the game draws on a scaled desktop:

| Desktop | Screen | XWayland | Wine 11.23 on Wayland |
|---|---|---|---|
| Hyprland, 160% | 1280×720 | 600×450, stretched | 960×720 |
| KWin, 150% | 3840×2160 | 2880×2160 | 2880×2160 |
| KWin, 100% | 2560×1440 | 1920×1440 | 1920×1440 |
| KWin, 125% | 2560×1440 | Not tried | 1920×1440 |
| KWin, 200% | 3840×2160 | Not tried | 2880×2160 |

**Timing is the same.** KWin's log of when each picture reached it, at 2560×1440, 60 Hz and 100%, both on Wine 11.23 with VSync off, 1,100 steps per run:

| | Pictures within 1 ms | Interval p50 / p99 ms | Input to Present p50 / p99 ms |
|---|---|---|---|
| XWayland | 96.9%, 78.1% | 16.66 / 18.03, 16.66 / 61.46 | 1.11 / 3.25, 1.35 / 4.35 |
| Wayland | 96.2%, 95.3% | 16.66 / 18.93, 16.66 / 18.36 | 1.09 / 3.43, 1.27 / 4.05 |

The second XWayland run was the first in a new prefix and stuttered outside play, so it says nothing against XWayland. What a real screen adds,
variable refresh and tearing weren't measured.

- **Proton 11.0-3 shows nothing on Wayland.** When DXVK gets its surface, Proton's `win32u` drops the window's own, and `winewayland` then destroys
  the window with the picture in it. The game runs on, unseen. This happened wherever there was no `DISPLAY`. It also takes the scale from Wine's
  DPI setting, where 11.23 takes it from the desktop.
- **Screens of different sizes.** Wine asks for fullscreen without a screen, after it chose a size. Hyprland then resizes the window. KWin's
  one answer has the right size, but Wine keeps its own. So Podrace warns about it where screens differ in size.
- **Also seen working** on Hyprland at 160%: VSync, another workspace and back, two screens alike, and a window.
- GNOME, a real screen, AMD and Intel weren't tried.
