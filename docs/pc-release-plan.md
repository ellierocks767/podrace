# PC release plan

**Goal:** Podrace 1.0 by 31 December 2026. Two players with the Japanese 1.0 PC release of
*LEGO Star Wars* open a room, link over ordinary home connections, and play Episode I in co-op from
a new game to the end on Windows. No desync stops the run, neither player feels the link, and a
moderator can tell from the video what was used.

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
| No stock timing on Windows | Runs are timed in real time, so a faster load is an advantage |
| Moderators haven't been asked | They decide whether any of this counts |

The old plan finished performance first and made everything else wait. That order is gone: what
remains of performance can't be settled under Wine, and it was holding up the unknowns that could
stop 1.0.

## Rules until 1.0

- **Feature freeze.** After priorities 5 and 6, only fixes for problems found in testing. A new idea
  goes under *After 1.0*.
- **Few co-op breaks.** A `LINK_COMPAT` bump makes both testers update. Batch them, and never merge
  one while a test session is planned or running.
- **Testers stay on one version.** Every releasable merge to `main` publishes a beta, so name the
  version for each session.
- **A fix restarts only what it touches.** A change to co-op code needs the sync test and a soak again.
  A launcher text change doesn't.
- **Every problem gets an issue** with both logs, the version and the frame number.

## Priorities

In order of importance. 1 to 3 start now, side by side. Dates are targets.

### 1. Ask the moderators (Ellie, 22–23 December)

It has the longest wait, over the holidays, and any answer could mean work. Send the table under
*What a change may do*, and ask:

1. Is each difference allowed? If not, is the fallback in the table enough?
2. Does a run count if a desync was repaired? The guest's game takes the host's state for one frame
   and replays to the present. Logs, replay and screen all say so.
3. Runs are timed in real time. Podrace holds 60 fps where stock may run slower, and some co-op
   loads finish sooner. What comparison do you want to see?
4. What must a recording show?

**Done when:** each answer is written into the table. Until then, assume a repaired run doesn't count.

### 2. Prove the current build (agent, 22–23 December)

Finish what #210 stopped, on `main` as it is now:

- [ ] 8-step sync test through the tour.
- [ ] 36,000-frame soak at 100 ms with 2% loss, with `--stick`.
- [ ] Windows against Wine at 107 ms with 2% loss.
- [ ] A refused repair, a save and load, and restarts in a row from either seat.
- [ ] `input-test` and `snapshot-test` run in CI. Today they only run by hand.

**Done when:** no differences, and that version is named as the one for the first session.

### 3. First real session (Ellie and a partner, by 24 December)

[#171](https://github.com/ellierocks767/podrace/issues/171), with the [checklist](pc-windows-check.md).
Keep it to about 45 minutes, because its job is to find problems while there is time to fix them.
Don't wait for priority 2 if a partner is free sooner.

- [ ] Windows on both sides if possible, otherwise Star on Windows and Surface on Linux. Use two
  separate networks; two machines in one home don't count.
- [ ] One Intel CPU against one AMD.
- [ ] Stock timing first on the same PC: the frame rate and the loads in the checklist.
- [ ] *Negotiations*, a pause, a restart, a 5-second disconnect, then swap hosts.

**Done when:** both networks connected without router changes, and every problem has an issue.

### 4. Cover all of Episode I (agent and players, by 27 December)

- [ ] Extend `pair.py` to load every Episode I level, move both players and run the sync test there.
- [ ] Cover the story transitions between levels, cutscenes, and continuing from a save.
- [ ] Record the slowest replay in each level. Look only at levels where it causes a visible hitch.

**Done when:** every Episode I level has passed a sync test and a short soak. If a level can't be
automated, two people have played it through.

### 5. Leaderboard mode (agent, by 27 December)

Start with the parts no answer will change:

- [ ] One setting that turns off practice tools, such as the Baby menu, for both players.
- [ ] The Podrace version, both players' settings and the clean or repaired state, on screen at the
  start and end of a run, where a recording captures them.
- [ ] Then whatever the moderators ask for.

**Done when:** someone who wasn't there can read all of that from a video.

### 6. Say why a connection failed (agent, by 27 December)

Today the message only suggests the firewall.

- [ ] Tell the players when their networks can't reach each other directly, and what to try.
- [ ] Count how many real pairs connect. If a normal home pair can't, a relay becomes a 1.0
  decision for Ellie. Otherwise it stays after 1.0.

### 7. Release candidate (everyone, 27–30 December)

- [ ] Name one beta the candidate. Freeze `main` except for fixes to blockers.
- [ ] Two or three more pairs play it, on different PCs and networks.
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
- [ ] Priority 4 has no level left out.
- [ ] The moderators have answered, or the release says plainly that leaderboard approval is pending.
- [ ] No open blocker: a desync, crash, freeze, lost save, or failed connection on normal networks.

Then merge a `chore(release):` commit for 1.0.0, install that beta from its release page, play one
linked level, and run `Tools/podrace/promote-release.sh`. If the build is bad after promotion,
promote a fixed 1.0.1; players already on 1.0 won't go back to 0.7.0 by themselves.

**If a box is empty on the 31st,** keep the candidate as a beta and move the date. Pending
moderators alone don't delay it. An unfinished Episode I run does.

## Cut from 1.0

| Cut | Why |
|---|---|
| Making replays cheaper still | Typical 8-step replays take 4.6 ms. Reopen only for a hitch someone sees |
| Exact targets for 75, 144 and 165 Hz | Solo at 165 Hz already felt right. Record what testers see |
| "One refresh less input delay than stock" as a gate | Measure it for the moderators, but don't hold 1.0 for it |
| 99% of linked frames within 1 ms under Wine | Judge pacing by real Windows logs and what players feel |
| Overlapping room waits with loading | 25–125 ms per load, and risky to change now |
| Tuning Auto delay | Measured; it stays at 1 frame |

## Main risks

| Risk | Sign | Answer |
|---|---|---|
| Moderators are away or say no | No reply by 28 December | Release with approval pending, or use the fallbacks |
| No partner over the holidays | No session by 26 December | Ask in the community now; move the date rather than skip the test |
| Intel and AMD differ | Repairs or audit differences in session 1 | Drop other work and find the first part that differs |
| Home networks don't connect | One normal pair fails | Find the cause, then decide on a relay |
| Late fixes break sync | A co-op change after the 28th | Repeat priority 2, or move the date |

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
| Some loads finish at once instead of in the background | Co-op only | Match stock's load times once measured |
| 60 fps is held where stock may run slower | Solo and co-op | Show matched timing from Windows and decide with them |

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
