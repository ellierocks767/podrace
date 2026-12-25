# PC release plan

**Goal:** Podrace 1.0, when the list under priority 9 is done. Two players with the Japanese 1.0 PC
release of *LEGO Star Wars* open a room, link over ordinary home connections, and play Episode I in
co-op from a new game to the end on Windows. No desync stops the run, neither player feels the link, and
the replay file is enough to verify the run, now and years from now.

**Who decides:** Ellie. She moderates the game, has run it for eight years and owns its Discord. What
belongs in Podrace, what is right for the game and what counts on the leaderboard are her calls.
Agents bring her facts and a recommendation when something is borderline, and build what she rules.

Updated 24 December 2026, with 0.8.0. Measurements are in [pc-measurements.md](pc-measurements.md).

## The way to 1.0

| Release | What it's for |
|---|---|
| **0.8.0** | The first stable release with PC support |
| **0.8.x** | Fixes for what players report, a first PC session between two homes, and full PC runs |
| **0.9.0** | Much better replays (priority 5), and the release candidate for 1.0. Only fixes after it |
| **1.0.0** | The same build once priority 9 holds, with any blockers fixed |

There is no date for 1.0. Most of what is left needs real players, and 0.8.0 already gives everyone a
stable version. Replays come before 1.0 because Ellie asked for it on 24 December.

## Where we are

Runners have played full runs on the GameCube version with great feedback. The PC version has seemed
good so far, but nobody has tested it in full runs yet.

The features are built: rooms, direct link with reconnect, rollback up to 8 steps, live desync
repair, saves for both players, restart, replays, controllers, steady display, and logs that explain
a failure. On one AMD machine, long simulated runs show no differences between the two games.

Ellie reports that testing the current build on Windows is mostly done. What isn't recorded yet:

| Unknown | Why it matters |
|---|---|
| No link between two real home networks | There is no relay, so some pairs may never connect |
| No Intel machine against an AMD one | Every sync result comes from one AMD CPU |
| No full run has been played on the PC version, and rooms have had only short automated runs | Bosses, the later parts of rooms and later saves could desync or crash |
| No hour-long replay has been played on another machine | Playback is only proven on runs of about a minute, on the PC that made them |

The old plan finished performance first and made everything else wait. That order is gone: what
remains of performance can't be settled under Wine, and it was holding up the unknowns that could
stop 1.0.

## Rules until 1.0

- **Feature freeze.** Replays are the one big feature left. After 0.9.0, only fixes for problems
  found in testing. A new idea goes under *After 1.0*.
- **Few co-op breaks.** A `LINK_COMPAT` bump makes both testers update. Batch them, and never merge
  one while a test session is planned or running.
- **Testers stay on one version.** Every releasable merge to `main` publishes a beta, so name the
  version for each session.
- **A fix restarts only what it touches.** A change to co-op code needs the sync test and a soak again.
  A launcher text change doesn't.
- **Every problem gets an issue** with both logs, the version and the frame number.

## Priorities

1 to 4, 6 and 7 are what 0.8.x has left. 5 is the work for 0.9.0. 8 and 9 follow it.

### 1. Prove the current build (agent)

Finish what #210 stopped, on `main` as it is now:

- [x] 8-step sync test through the tour.
- [x] 36,000-frame soak at 100 ms with 2% loss, with `--stick`.
- [ ] Windows against Wine at 107 ms with 2% loss.
- [ ] A save and load, and restarts in a row from either seat.
- [x] A refused repair.
- [x] `input-test` and `snapshot-test` run in CI.

**Done when:** no differences, and that version is named as the one for the first session.

### 2. First real session (Ellie and someone from the Discord)

Ellie has mostly finished testing the current build on Windows. Tick what that covered; the rest still
stands.

[#171](https://github.com/ellierocks767/podrace/issues/171), with the [checklist](pc-windows-check.md).
Keep it to about 45 minutes, because its job is to find problems while there is time to fix them.
Don't wait for priority 1 if a partner is free sooner. Ask the Discord for runners with the Japanese
1.0 PC release, noting their CPU and region, and keep the others for priorities 6 and 8.

- [ ] Windows on both sides if possible, otherwise Star on Windows and Surface on Linux. Use two
  separate networks; two machines in one home don't count.
- [ ] One Intel CPU against one AMD.
- [ ] Stock timing first on the same PC: the frame rate and the loads in the checklist.
- [ ] *Negotiations*, a pause, a restart, a 5-second disconnect, then swap hosts.

**Done when:** both networks connected without router changes, and every problem has an issue.

### 3. Account for every desync (agent)

The two games must stay the same by design. Use lsw1-decomp and its PC symbol map to go from "no
test has differed" to "we know why it can't". Write the result in `docs/pc-determinism.md`.

- [x] List everything a game step reads that could differ between two PCs: clocks, both random
  generators, controller state, file loads finishing, sound and movie positions, floating point,
  uninitialised memory, addresses, and settings such as resolution. Name the function for each, and
  how Podrace makes it the same.
- [x] List every writable global and heap block a step writes. Each is saved for rollback, rebuilt, or
  never read by the game's logic, with the decomp function that shows it. `snapshot.c` picks its
  ranges by hand today, so check each gap between them.
- [x] Fix what the lists turn up, in as few `LINK_COMPAT` breaks as possible.
- [ ] Test what the lists don't cover hardest in priority 6: see *What isn't covered* in
  [pc-determinism.md](pc-determinism.md).
- [ ] Make repair a fallback that can be trusted. Force one in every kind of room, on both seats,
  during cutscenes and next to loads and saves. Loads, saves and cutscenes no longer make it refuse;
  the levels outside the tour are still to do.
- [ ] Treat every repair in real play as a bug, with an issue that ends in a cause.

**Done when:** both lists have no unexplained row, and every forced repair recovers or has a written
reason it can't.

### 4. A replay file to verify runs with (agent)

The replay file is the proof of a run, so its format has to be settled before 1.0. It is
written down in [pc-replay-format.md](pc-replay-format.md).

**The file**

- [x] **Describes itself:** Podrace version and commit, game hash, both players' settings, whether
  practice tools were on, and every desync and repair.
- [x] **Keeps states, not only inputs:** the game's state in each room and every 30 seconds, using the
  words repair already sends. About 10 to 20 MB an hour, judging by one-minute runs.
- [x] **Can be read without the game:** level, position, action and health of both players through the
  run, plus the real time of each level change, load, pause and wait. Runs are timed in real time,
  and counting game steps leaves out loads.
- [x] **Shows damage:** a checksum per chunk and for the whole file. A file cut short by a crash still
  plays up to that point.
- [x] **Is written down:** a spec in `docs/`, where unknown chunks are skipped and old meanings never
  change. Every later Podrace opens every 1.0 file, and none are ever deleted by an update.
- [x] Solo runs are recorded too, with **Record solo runs** on.

**Playback**

- [x] On a difference, say where, load the next saved state and carry on.
- [x] Give one of three results: **Verified** (the inputs alone reproduced the whole run), **Played with
  corrections** (with each place listed), or **Failed**. Corrected playback is for watching, and
  never reads as verified.
- [x] Find why playback differs from the live run, starting with the lists from priority 3: load
  timing, frame waits and settings.
- [ ] If the game's behaviour has changed since the recording, offer the Podrace release that made the
  file. Releases stay on GitHub, so exact playback stays possible.
- [ ] Keep a set of reference replays, played before every release. One that stops verifying blocks
  the release unless the change was meant to do that.

The file's contents have to be final in 0.9.0. If seeking needs anything new in the file, add it
before then.

**Done when:** an hour-long co-op replay verifies on Windows and on Wine, on a machine that didn't
record it, and a damaged or altered file is caught.

### 5. Replays that are good to watch (agent, for 0.9.0)

Finding a moment in a run should be quick, and both versions should have the same controls. Today:

- **PC:** playback only has **Stop**. There is no pause, seeking or speed.
- **GameCube:** the bar has **Pause**, **Stop** and a timeline you click. Seeking forward plays
  everything in between, even past a point already saved. Seeking back starts from one of about 12
  points spread over the run, up to 10 minutes apart in a two-hour run. Those points are made while
  watching and lost when the window closes. There are no keys, and the bar always covers the bottom of
  the picture.

**Controls, the same in both versions**

- [ ] Play and pause, back and forward by a few seconds, one frame at a time, and slow and fast speeds.
- [ ] Keys for all of these, and a controller if it's cheap.
- [ ] A timeline to drag, with the time under the pointer and marks for levels, loads, pauses and
  desyncs. Jump to the next or previous level.
- [ ] The controls hide by themselves, and never cover the picture while a run plays.
- [ ] Start from a chosen level or time on the Replays page.

**Seeking**

- [ ] **GameCube:** use the nearest saved point in both directions, and keep many more of them
  within a memory limit. Measure first what one costs. Then see whether they can be made ahead of
  the viewer, or kept on disk for the next time.
- [ ] **PC, inside a room:** go to the nearest state in the file or in memory, then play forward unseen.
- [ ] **PC, between rooms:** a state only fits once the game has loaded its room, so find a way to
  load any room from a replay. This is the riskiest part, so try it first.
- [ ] A seek never changes the result. **Verified** still means the inputs alone gave the whole run from
  start to end, so a viewing that jumped says that it wasn't checked.
- [ ] The rule about whose states may be loaded still holds. States made on this PC while watching are
  fine for any file.

**Done when:** in a two-hour GameCube run and an hour-long PC run, a jump to anywhere shows the right
picture in about two seconds, dragging the timeline feels smooth, and Ellie is happy with the controls.
Two seconds is a target until the first measurements.

### 6. Cover all of Episode I (agent and players)

- [x] Extend `pair.py` to load every Episode I level, move both players and run the sync test there.
  `--rooms` does this for every playable room of the game.
- [x] Cover the story transitions between levels, cutscenes, and continuing from a save. `pair.py`'s
  `--room-frames` and `--saves` do this.
- [ ] Record the slowest replay in each level. Look only at levels where it causes a visible hitch.

**Done when:** every Episode I level has passed a sync test and a short soak. If a level can't be
automated, two people have played it through.

### 7. Say why a connection failed (agent)

- [x] Tell the players when their networks can't reach each other directly, and what to try.
- [ ] Count how many real pairs connect. If a normal home pair can't, a relay becomes a 1.0
  decision for Ellie. Otherwise it stays after 1.0.

### 8. Release candidate (everyone, 0.9.0)

- [ ] Promote 0.9.0 to stable once priority 5 is done and the replay format is final. Then freeze `main`
  except for fixes to blockers.
- [ ] Two or three more pairs from the Discord play it, on different PCs and networks.
- [ ] One full Episode I co-op run from a new game, on Windows, between two networks.
- [x] Full GameCube runs by runners, before 0.8.0.
- [x] [#165](https://github.com/ellierocks767/podrace/issues/165) was the test, not a link fault (#223).
- [x] [A guide](PC-GUIDE.md) for setup, the firewall prompt, controllers, what differs from stock, and
  how to send logs.

### 9. Decide and release (Ellie)

Ship 1.0 only if all of these hold:

- [ ] The full Episode I run finished with no repair, crash or freeze.
- [ ] At least three pairs connected and played for an hour with nothing unexplained.
- [ ] At least one of those pairs was Intel against AMD.
- [ ] Priority 6 has no level left out.
- [ ] Priority 3's lists have no unexplained row.
- [ ] The full run's replay verifies on a third machine, and the file format is final.
- [ ] No open blocker: a desync, crash, freeze, lost save, or failed connection on normal networks.

Then merge a `chore(release):` commit for 1.0.0, install that beta from its release page, play one
linked level, and run `Tools/podrace/promote-release.sh`. If the build is bad after promotion,
promote a fixed 1.0.1; players already on 1.0 won't go back to 0.9 by themselves.

**If a box is empty,** 0.9 stays the stable release and 1.0 waits.

## Cut from 1.0

| Cut | Why |
|---|---|
| Making replays cheaper still | Typical 8-step replays take 4.6 ms. Reopen only for a hitch someone sees |
| Exact targets for 75, 144 and 165 Hz | Solo at 165 Hz already felt right. Record what testers see |
| "One refresh less input delay than stock" as a gate | Runners judge it by feel; the logs back them up |
| A leaderboard mode and on-screen version display | The replay file does this job |
| 99% of linked frames within 1 ms under Wine | Judge pacing by real Windows logs and what players feel |
| Overlapping room waits with loading | 25–125 ms per load, and risky to change now |
| Tuning Auto delay | Measured; it stays at 1 frame |

## Main risks

| Risk | Sign | Answer |
|---|---|---|
| A PC room can't be loaded from a replay | The first try in priority 5 fails | Seek inside a room, and play fast and unseen to reach another. Tell Ellie what that costs before going on |
| Replay work breaks verification | A reference replay stops verifying | Fix it before merging. Proof comes before comfort |
| No partner for PC sessions | No session between two homes by the time priority 5 is done | Post in the Discord; hold 1.0 rather than skip the test |
| Intel and AMD differ | Repairs or audit differences in session 1 | Drop other work and find the first part that differs |
| Home networks don't connect | One normal pair fails | Find the cause, then decide on a relay |
| Late fixes break sync | A co-op change after 0.9.0 | Repeat priority 1 before 1.0 |

## What a change may do

Podrace PC is for real speedruns, so a change must be felt by runners without changing what they run.

- **Yes:** lower input delay, steadier frames, better presentation, faster recovery from a slow
  frame, less waiting for the partner.
- **Never:** skip or shorten any part of the game, including fades, cutscenes and loading screens.
- **Practice only:** anything that changes the game itself, such as the Baby menu.
- **Solo and co-op alike** where possible, so the two don't play differently.

Podrace ships with these differences from the stock game. Ellie ruled on them on 22 December 2026:

| Difference | Where | Ruling |
|---|---|---|
| The opening movies don't play (the Nvidia intro and the title screen's) | Co-op only | Fine |
| Level music and ambience don't play; cutscenes and sound effects do | Co-op only | Fine for now; music is a game setting anyway |
| Some loads finish at once instead of in the background | Co-op only | Fine unless it makes loads clearly faster. They're near instant on an SSD anyway, so just note it from the stock timing in priority 2 |
| A repaired desync | Co-op only | The run counts, as long as repair is robust and stays a fallback |
| A slow frame never makes one step move things further, so tricks that need lag act differently | Solo and co-op | Stays; no ruling yet. Co-op rollback needs it |
| A stick pushed fully to a corner runs, where stock can drop to a walk. No faster than keys, and players already do it with Steam Input or DS4Windows | Solo and co-op | Stays; no ruling yet |
| 60 fps is held where stock may run slower | Solo and co-op | Stays; no ruling yet |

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

## After 1.0

- Instant room retries, for practice only. Not tried yet.
- A relay for players whose networks can't connect directly, unless priority 7 brings it forward.
- Everything under *Cut from 1.0*.

## Notes for contributors

- Podrace's PC support ships under GPL-2.0-or-later. Cantina is Ellie's, so its code may be ported
  into Podrace. Each PR names what it ported, and third-party code keeps its own notice.
- The PC symbol map comes from lsw1-decomp (`tools/pc_jp_symbols.py`).
- A change to what the PC game runs in co-op bumps `LINK_COMPAT` once in the same PR.
- Tests and how to run them: [Launcher/README.md](../Launcher/README.md).
