# PC release plan

**Goal:** Podrace 1.0 by 31 December 2026. Two players with the Japanese 1.0 PC release of
*LEGO Star Wars* open a room, link over ordinary home connections, and play Episode I in co-op from
a new game to the end on Windows. No desync stops the run, neither player feels the link, and
the replay file is enough to verify the run, now and years from now.

**Who decides:** Ellie. She moderates the game, has run it for eight years and owns its Discord. What
belongs in Podrace, what is right for the game and what counts on the leaderboard are her calls.
Agents bring her facts and a recommendation when something is borderline, and build what she rules.

Updated 22 December 2026, at 0.7.42 (#210). Measurements are in [pc-measurements.md](pc-measurements.md).

## Where we are

The features are built: rooms, direct link with reconnect, rollback up to 8 steps, live desync
repair, saves for both players, restart, replays, controllers, steady display, and logs that explain
a failure. On one AMD machine, long simulated runs show no differences between the two games.

What's left is mostly proof, and nearly all of it needs people:

| Unknown | Why it matters |
|---|---|
| No co-op run on a Windows PC with a GPU | It is the setup 1.0 is for |
| No link between two real home networks | There is no relay, so some pairs may never connect |
| No Intel machine against an AMD one | Every sync result comes from one AMD CPU |
| Only the diner, *Negotiations* and *Invasion of Naboo* are tested | The other levels, their cutscenes and later saves could desync or crash |
| 0.7.42 combines #210 and #211 with one 6,780-frame check | #210's long runs were made without live repair |
| Desyncs are found by testing, not ruled out from the code | Repair should be a fallback, not how the game stays in sync |
| A replay is inputs and a hash every half second | One difference spoils the rest, and most co-op updates risk one, so old files can't be relied on |

The old plan finished performance first and made everything else wait. That order is gone: what
remains of performance can't be settled under Wine, and it was holding up the unknowns that could
stop 1.0.

## Rules until 1.0

- **Feature freeze.** After priorities 3 to 6, only fixes for problems found in testing. A new idea
  goes under *After 1.0*.
- **Few co-op breaks.** A `LINK_COMPAT` bump makes both testers update. Batch them, and never merge
  one while a test session is planned or running.
- **Testers stay on one version.** Every releasable merge to `main` publishes a beta, so name the
  version for each session.
- **A fix restarts only what it touches.** A change to co-op code needs the sync test and a soak again.
  A launcher text change doesn't.
- **Every problem gets an issue** with both logs, the version and the frame number.

## Priorities

In order of importance. 1 and 2 start now, side by side. Dates are targets.

### 1. Prove the current build (agent, 22–23 December)

Finish what #210 stopped, on `main` as it is now:

- [ ] 8-step sync test through the tour.
- [ ] 36,000-frame soak at 100 ms with 2% loss, with `--stick`.
- [ ] Windows against Wine at 107 ms with 2% loss.
- [ ] A refused repair, a save and load, and restarts in a row from either seat.
- [ ] `input-test` and `snapshot-test` run in CI. Today they only run by hand.

**Done when:** no differences, and that version is named as the one for the first session.

### 2. First real session (Ellie and someone from the Discord, by 24 December)

[#171](https://github.com/ellierocks767/podrace/issues/171), with the [checklist](pc-windows-check.md).
Keep it to about 45 minutes, because its job is to find problems while there is time to fix them.
Don't wait for priority 1 if a partner is free sooner. Ask the Discord for runners with the Japanese
1.0 PC release, noting their CPU and region, and keep the others for priorities 5 and 7.

- [ ] Windows on both sides if possible, otherwise Star on Windows and Surface on Linux. Use two
  separate networks; two machines in one home don't count.
- [ ] One Intel CPU against one AMD.
- [ ] Stock timing first on the same PC: the frame rate and the loads in the checklist.
- [ ] *Negotiations*, a pause, a restart, a 5-second disconnect, then swap hosts.

**Done when:** both networks connected without router changes, and every problem has an issue.

### 3. Account for every desync (agent, 23–26 December)

The two games must stay the same by design. Use lsw1-decomp and its PC symbol map to go from "no
test has differed" to "we know why it can't". Write the result in `docs/pc-determinism.md`.

- [ ] List everything a game step reads that could differ between two PCs: clocks, both random
  generators, controller state, file loads finishing, sound and movie positions, floating point,
  uninitialised memory, addresses, and settings such as resolution. Name the function for each, and
  how Podrace makes it the same.
- [ ] List every writable global and heap block a step writes. Each is saved for rollback, rebuilt, or
  never read by the game's logic, with the decomp function that shows it. `snapshot.c` picks its
  ranges by hand today, so check each gap between them.
- [ ] Fix what the lists turn up, in as few `LINK_COMPAT` breaks as possible.
- [ ] Mark what the decomp doesn't cover yet, and test those parts hardest in priority 5.
- [ ] Make repair a fallback that can be trusted. Force one in every kind of room, on both seats,
  during cutscenes and next to loads and saves. Today it refuses if anything was loaded or saved
  since the games last agreed: close that gap or show it can't be reached.
- [ ] Treat every repair in real play as a bug, with an issue that ends in a cause.

**Done when:** both lists have no unexplained row, and every forced repair recovers or has a written
reason it can't.

### 4. A replay file to verify runs with (agent, 23–27 December)

The replay file is the proof of a run, so its format has to be settled before 1.0. Today's
`.podrace-pc` file holds the starting saves, both players' inputs and a hash of the players' state
every 30 frames. Playback has no way back after a difference, and only co-op is recorded.

**The file**

- [ ] **Describes itself:** Podrace version and commit, game hash, both players' settings, whether
  practice tools were on, and every desync and repair.
- [ ] **Keeps states, not only inputs:** the game's state at the start of each room and about every 30
  seconds, using the words repair already sends. The one measured repair was 81 KB, so expect
  around 10 MB an hour; measure it.
- [ ] **Can be read without the game:** level, position, action and health of both players through the
  run, plus the real time of each level change, load, pause and wait. Runs are timed in real time,
  and counting game steps leaves out loads.
- [ ] **Shows damage:** a checksum per chunk and for the whole file. A file cut short by a crash still
  plays up to that point.
- [ ] **Is written down:** a spec in `docs/`, where unknown chunks are skipped and old meanings never
  change. Every later Podrace opens every 1.0 file, and none are ever deleted by an update.
- [ ] Solo runs are recorded too.

**Playback**

- [ ] On a difference, say where, load the next saved state and carry on.
- [ ] Give one of three results: **Verified** (the inputs alone reproduced the whole run), **Played with
  corrections** (with each place listed), or **Failed**. Corrected playback is for watching, and
  never reads as verified.
- [ ] Find why playback differs from the live run, starting with the lists from priority 3: load
  timing, frame waits and settings.
- [ ] If the game's behaviour has changed since the recording, offer the Podrace release that made the
  file. Releases stay on GitHub, so exact playback stays possible.
- [ ] Jump to a level or time from the nearest saved state.
- [ ] Keep a set of reference replays, played before every release. One that stops verifying blocks
  the release unless the change was meant to do that.

If time runs short, seeking and picking the old release can follow 1.0. The file's contents can't.

**Done when:** an hour-long co-op replay verifies on Windows and on Wine, on a machine that didn't
record it, and a damaged or altered file is caught.

### 5. Cover all of Episode I (agent and players, by 27 December)

- [ ] Extend `pair.py` to load every Episode I level, move both players and run the sync test there.
- [ ] Cover the story transitions between levels, cutscenes, and continuing from a save.
- [ ] Record the slowest replay in each level. Look only at levels where it causes a visible hitch.

**Done when:** every Episode I level has passed a sync test and a short soak. If a level can't be
automated, two people have played it through.

### 6. Say why a connection failed (agent, by 27 December)

Today the message only suggests the firewall.

- [ ] Tell the players when their networks can't reach each other directly, and what to try.
- [ ] Count how many real pairs connect. If a normal home pair can't, a relay becomes a 1.0
  decision for Ellie. Otherwise it stays after 1.0.

### 7. Release candidate (everyone, 27–30 December)

- [ ] Name one beta the candidate. Freeze `main` except for fixes to blockers.
- [ ] Two or three more pairs from the Discord play it, on different PCs and networks.
- [ ] One full Episode I co-op run from a new game, on Windows, between two networks.
- [ ] One emulator co-op session. 1.0 updates everyone, and the stable release is still 0.7.0 from
  9 December, so GameCube players get every change since then at once.
- [ ] Find out whether [#165](https://github.com/ellierocks767/podrace/issues/165) is a flaky test or a real
  link fault.
- [ ] A guide for setup, the firewall prompt, controllers, what differs from stock, and how to send logs.

### 8. Decide and release (Ellie, 30–31 December)

Ship 1.0 only if all of these hold:

- [ ] The full Episode I run finished with no repair, crash or freeze.
- [ ] At least three pairs connected and played for an hour with nothing unexplained.
- [ ] At least one of those pairs was Intel against AMD.
- [ ] Priority 5 has no level left out.
- [ ] Priority 3's lists have no unexplained row.
- [ ] The full run's replay verifies on a third machine, and the file format is final.
- [ ] No open blocker: a desync, crash, freeze, lost save, or failed connection on normal networks.

Then merge a `chore(release):` commit for 1.0.0, install that beta from its release page, play one
linked level, and run `Tools/podrace/promote-release.sh`. If the build is bad after promotion,
promote a fixed 1.0.1; players already on 1.0 won't go back to 0.7.0 by themselves.

**If a box is empty on the 31st,** keep the candidate as a beta and move the date.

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
| Priorities 3 and 4 are too much for the week | Lists or file format unfinished on 27 December | Move the date. A format we can't rely on would hurt every run made with it |
| No partner over the holidays | No session by 26 December | Post in the Discord now; move the date rather than skip the test |
| Intel and AMD differ | Repairs or audit differences in session 1 | Drop other work and find the first part that differs |
| Home networks don't connect | One normal pair fails | Find the cause, then decide on a relay |
| Late fixes break sync | A co-op change after the 28th | Repeat priority 1, or move the date |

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
- A relay for players whose networks can't connect directly, unless priority 6 brings it forward.
- Everything under *Cut from 1.0*.

## Notes for contributors

- Podrace's PC support ships under GPL-2.0-or-later. Cantina is Ellie's, so its code may be ported
  into Podrace. Each PR names what it ported, and third-party code keeps its own notice.
- The PC symbol map comes from lsw1-decomp (`tools/pc_jp_symbols.py`).
- A change to what the PC game runs in co-op bumps `LINK_COMPAT` once in the same PR.
- Tests and how to run them: [Launcher/README.md](../Launcher/README.md).
