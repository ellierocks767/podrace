# The PC runner

What Podrace adds to the Japanese 1.0 PC release, for people who work on it. Players have the
[PC guide](../../docs/PC-GUIDE.md), and mod makers [their own](../../docs/pc-modding.md).

`podrace-pc.exe` (`runner.c`) checks the game, makes a private copy that can use 4 GB of memory, and starts it with
`podrace-pc.dll` in it. The DLL hooks the game. Both are 32-bit, and run as they are on Windows and through Wine on Linux. The
launcher starts the runner with environment variables and talks to it in lines on stdin and stdout, which
[How the launcher and the game talk](#how-the-launcher-and-the-game-talk) writes down.

| Files | What they do |
|---|---|
| `runner.c`, `game-start.c` | The runner: checks, the private copy, starting the game |
| `hooks.c`, `code.c`, `stock.h` | The hooks in the game, and how they're put in |
| `present.c`, `pacing.c`, `textures.c`, `smooth.c` | The picture: display modes, 60 fps, replaced textures, corrected places |
| `ahead.c`, `asset-cache.h`, `find-text.h` | Loads: the next rooms ready before the game asks for them, files kept for the next load, a faster search in their settings |
| `input.h`, `pads.c`, `devices.c` | Controllers and keys |
| `link.c`, `seal.c`, `paths.h`, `priority.c`, `stun.h`, `lockstep.h` | The link between two games, and prediction |
| `snapshot.c`, `audit.c`, `repair.c` | Saving and restoring the game, comparing it, and repairing a difference |
| `replay*.c`, `replayed.c`, `video.c` | Recording, playback, its controls, and saving as a video |
| `replay-cache.c`, `replay-packed.h` | The moments that a jump goes to: the file that a hidden game writes, and the one that the launcher packs it into |
| `mods.c`, `mod.h`, `mods/` | Mods |
| `stats.c`, `late.c`, `watch.c`, `crash.c` | The log: statistics, late pictures, freezes and crashes |
| `pair.py`, `pair_*.py`, `checks.py`, `tour.c`, `*-test.c` | Tests |

[Why two PC games stay the same](../../docs/pc-determinism.md) lists what a step reads and writes.
[The replay format](../../docs/pc-replay-format.md) describes the files.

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

`podrace-pc.exe` also has options of its own. Each ends when its input closes, so none outlives the launcher:

- `--hold` keeps Wine running for the next game, and nothing else (`Launcher/podrace/src/pc/held.rs` says when). It writes
  `dxvk passed` once DXVK has drawn there. The launcher then starts the game with `PODRACE_PC_DXVK_PASSED=1`, which skips the
  game's own check, as after a quick reset.
- `--pads` reports the controllers for the launcher's Controls page (`pads.c`).

`--dxvk-probe` is that check. Its exit code is 0 if DXVK works.

## How co-op runs

This is [GGPO](https://www.ggpo.net)'s method in Podrace's own code, without GGPO's library.
[How rollback works](../../docs/ROLLBACK.md) explains it from the start, and compares it with the GameCube version's.

Each game repeats the last remote input for up to eight steps, and plays again from the first wrong prediction when the real
input arrives. A fixed delay is 1 to 6 frames. The pause menu, saves, cutscenes and the fades
between rooms are predicted too. Both games wait for real inputs only on the last step out of a room and while the next one
loads. After a wrong prediction, characters and the camera slide to their real place over a few frames.

There are two delays, and the host picks both for both games: `delay` in play and `hold` for the steps that wait for real
inputs. **Auto** is one frame, plus whatever part of the trip the slower PC can't correct comfortably (`comfortable_steps()`).
`hold` covers the whole trip, and with a fixed delay too. Both follow the ping: up after 0.75 seconds, down after 10
(`follow()` in `lockstep.h`). Each packet carries the delays and the step they count from, which is further ahead than the other
game can get without that packet, so both change on the same step. The log says `input delay 1->2, in loads 4->9, from step 1832`.

Every packet is sealed with ChaCha20-Poly1305 (`seal.c`), so nobody else can read, change or fake one, and a copy doesn't count.
For each run, both games draw 32 random bytes and send them to each other through the room, with their addresses. HKDF-SHA256 over
both gives a key for each direction. It works like GameCube's, with the same library, Mbed TLS. Whoever can read what goes through
the room server has the keys too, so one on the internet [needs TLS](../../docs/SELF-HOSTING.md#put-it-behind-tls).

The link is UDP over IPv4, with STUN, and IPv6, each on a socket of its own, with hole punching and no relay. Of IPv6 only the
address that the PC reaches the internet from is offered, as routers don't change it. The host times every address that answers for a
second and takes the one with the lowest ping. The addresses of Tailscale, Hamachi and Radmin VPN only count after two seconds without another, as on GameCube
they were seen to connect and then lose packets. An answer within 2 ms ends the wait. The first connection waits up to two minutes, for Wine's setup
and firewall prompts. After 1.5 seconds of silence it reports reconnecting, offers its addresses again, and goes on from the
last confirmed frame, also when the partner's address changed. The host does that too if the guest hasn't taken the address it
picked by then, as what it sends there doesn't arrive. After 30 seconds the run ends.

On Windows, `priority.c` marks the link's packets as voice through qWAVE, so that a Wi-Fi adapter sends them before a download's. The
log says `network priority: on`, or why not. Wine has no qWAVE.

Both games start from the host's saves, in `pc-link` in Podrace's data folder: a copy of the executable, the game's data linked
in, and the saves. The host's co-op saves live in `pc-host-saves`, which is filled from the game folder on the first co-op run.
If the launcher closes before it copied a host's saves back, the next PC room does that first.

## How controllers are read

Background threads with high priority read XInput, DualSense and DualShock 4, and the GameCube adapter. They keep a tap shorter than a
frame for the next step, without stretching held inputs, and an unplugged pad can't stall the game. An adapter port's stick center is
taken when its controller connects, if it's near neutral.

On Linux the launcher keeps a Wine for the game, of the version named in `../podrace/src/pc/own_wine.rs`. `cargo test -p podrace gets_the_wanted_wine
-- --ignored` with `PODRACE_WINE_DATA` and `PODRACE_PC_RUNNER` set gets it into a folder of your own. `pair.py` uses the launcher's if it's
there, as players do, and the system's otherwise. `PODRACE_WINE` names another. Look for a newer version before a stable release, and
take it only after `checks.py` and a comparison of its [pacing](../../docs/pc-measurements.md#which-wine-on-linux).

`../podrace/src/pc/wayland.rs` finds out what Wine's Wayland driver does for a game on this desktop. It needs a Wine of its own. With
`PODRACE_WINE_KIND=wayland`, the test above gets that one. Unset `DISPLAY` to have `pair.py` use the driver.

Wine can't open the adapter, so on Linux `podrace --gc-adapter` (`../podrace/src/gc_adapter.rs`) reads it beside the runner and sends it
the reports over UDP on this computer. Wine's SDL has a driver for the adapter too, which `wine_command` turns off: it would take the
adapter first and number the controllers in the order it finds them instead of by port. gc2sdl shows its controllers as Xbox 360 ones, and the runner knows them by their names in
`/proc/bus/input/devices`.

The original takes the larger of the stick's two axes for how far it's pushed and runs from 80%. A round stick reaches only 71% of each
axis on a diagonal, so a full push there walks. Podrace stretches the circle to the square the game expects and keeps the angle.
Stick calibration comes before that. Where a corner was measured past the circle, the launcher gives the game the circle's edge instead
(`Shape::encode` in `../podrace/src/pc_stick.rs`), or a calibration made with another tool or range would bring the walk back. Calibrations from
before 1.1.7 had GameCube notches at the wrong angles, so the launcher straightens those as it reads them (`Saved` there).

The left stick's dead zone is 24% of the tilt, or the player's own (`PODRACE_PC_DEAD_ZONES`). The game has one too, up to about 30%
with a stick straight to one side. So below 24%, `shape_stick` gives the game its slowest walk as soon as the stick leaves the
player's dead zone. From there on, every dead zone gives the same.

The GameCube game's Controls page asks the emulator where the sticks are (`--sticks`, `StickReport.h`). A gamepad's calibration
goes into `GCPadNew.ini` as Dolphin's own, and `PODRACE_GC_GAMEPADS` says which gamepad that was, so that the emulator leaves it
out for another one. The adapter's is passed in `PODRACE_GC_STICKS` and `PODRACE_GC_DEAD_ZONES` (`StickShape.h`).

## Settings

The launcher sets these. By hand they're for finding a problem.

| Variable | What it does |
|---|---|
| `PODRACE_PC_TRACE=1` | Writes display, pacing, input, snapshot and state-hash details to the log |
| `PODRACE_PC_STOCK=1` | Solo only: the game with none of Podrace's changes, [to compare timing](#timing-the-stock-game) |
| `PODRACE_PC_DXVK=0` | Linux: Wine's own Direct3D |
| `PODRACE_PC_ROLLBACK=0` | Delay-based lockstep for the whole run. **Auto** then takes 1 to 6 frames from the round trip |
| `PODRACE_PC_REPAIR=0` | No repairs |
| `PODRACE_PC_SYNCTEST=8` | Goes back 8 steps all the time and compares |
| `PODRACE_PC_STATE_FILTER=0` | Replayed frames set device state right away, to check a wrong picture |
| `PODRACE_PC_TEST_DUMP=300` | Writes the whole image on every 300th confirmed frame, for `image-diff.py` |

## The log

Solo runs write `pc-game.log`, linked ones `pc-run.log` and replays `pc-replay.log`, in Podrace's data folder. The ten before are
kept as `pc-game.N.log`, the highest N the newest. They hold no folder paths or IP addresses.

- **`startup`:** system or Wine version, processor, graphics card, display mode, refresh rate and build.
- **`stats`**, about every 60 seconds, and **`summary`** at the end: steps shown, caught up and dropped, percentiles between
  pictures and from input to picture, and intervals over 25 and 50 ms. Linked runs add the round trip, loss, delay, rollbacks,
  replayed steps, waits, reconnects, the desync frame, and `drift`: which part of the level first differed and when. `postponed`
  counts rollbacks put off until after a picture they would have made late.
- **`late picture`**, for the eight in play that took longest: the time since the one before, and where that went: between the steps
  (`between`), in the game's step (`game`), waiting for its time (`hold`) and in Direct3D (`present`). The `_late` ones are waits that ended
  late. While a picture is late, `late.c` looks at the game's thread, every millisecond at first and then less often: `looks` counts that,
  and `moved` how often it had got further since the look before. `at` is where it was seen most often, from the innermost call out, with the
  number of times. Long `ask_ms` or `stop_ms` mean the whole PC or `wineserver` was busy.
- **`streamed room=94 ms=6.66 files=11/11 textures=55/55`:** a room that was loaded during play, how long the game stood still for it, and how
  much of what it asked for was ready. The first room right after a level's start never is.
- **`wait_timer`**, in `stats` and `summary`: `high-res` on Windows, `wine` for waits that don't go through `wineserver`, and `Sleep` where
  neither works. In co-op, waiting for the partner's next packet still goes through it on a Wine without `ntsync`, `fsync` or `esync`.
- **The connection**, in linked runs: `path` is `lan`, `internet`, `vpn` (Tailscale, Hamachi or Radmin) or `same-pc`, and `adapter` is
  `wifi`, `cable`, `loopback` or `other`, which most VPNs are. Under Wine, `adapter` may be wrong. `rtt_ms` is the lowest round trip of each half second,
  which hides spikes. `echo_ms` is p50, p99 and worst of every one, with the up to one frame that the partner takes to answer.
  `gap_ms` is the same for the time between the partner's packets. They come at least every 80 ms, also while it loads, so
  `gap_over100` counts hiccups of the network or a partner's PC that stood still.
- **`replay_mean` and `replay_slowest`** split a rollback's milliseconds into the restore (`load`), the saves (`watch` asks the
  system which pages were written, `written` keeps them, `compared` finds changed globals), the game's `steps`, the rest of its
  loop (`draw`), the hashes (`check`) and `other`.
- **`crash`:** the exception, the registers and the calls on the stack as module and offset.
- **`freeze`**, when no new picture comes for 5 seconds: the same for the main thread, what it was doing, and later how long it
  took. Podrace never closes a frozen game. On Windows a small minidump goes beside the log.
- **`the window didn't answer for N ms`:** the game's thread didn't look at its window messages for a second or more. From 5 seconds on
  Windows says "Not Responding" and puts a frozen copy in front, which also takes the controls. Loads, movies and the opening crawl have
  loops of their own that never look, so `hooks.c` does it in them.
- **The last line** says how the game ended and how long it ran.

### Timing the stock game

On Windows, close Podrace, type `cmd` in the address bar of its folder, and run `set PODRACE_PC_STOCK=1` and then `podrace.exe`.
Choose **PC**, then **Start a run** under **Solo**. Stock keeps the game's own controls, display settings, renderer, movies, loads
and clock. Quit the game normally, save a report, and close Podrace and that window. Then start Podrace normally for the
comparison, with the same display, resolution, refresh rate and route. [The Windows
checklist](../../docs/pc-windows-check.md) covers both runs.

`run=stock` or `run=solo` in the startup line tells them apart. `frame_ms` and `play_input_ms` give about p50 and p99 and the
measured maximum of continuous gameplay. Input starts at pad sampling and ends when Direct3D's Present returns, so it leaves out
polling before that and the display after. `within1ms` counts intervals within 1 ms of 16.667 ms. Room lines measure from the
last picture in one room to the first in the next, with partner wait on its own. `max_play_wait_ms` is time blocked on the
partner between frames.

## Build and test

Put LLVM-MinGW on `PATH` (`Tools/podrace/fetch-llvm-mingw.sh DIR` gets it) and run the commands from `Launcher/`.
`pc/build.sh target/debug` puts the runner and DLL beside a debug launcher. On Linux,
`../Tools/podrace/fetch-dxvk.sh target/debug` puts DXVK there, once.

### Without a game

These test the packets and their encryption, STUN, repairs, replay files, snapshots, a video's sound and colours, input,
pacing, statistics, mods and the crash and freeze reports. The pull request's `pc` check runs them.

```sh
cc -O2 -Wall -Wextra -Werror pc/link-test.c -o target/link-test && target/link-test
cc -O2 -Wall -Wextra -Werror -I../Externals/mbedtls/include pc/seal-test.c -o target/seal-test && target/seal-test
cc -O2 -Wall -Wextra -Werror pc/repair-test.c -o target/repair-test && target/repair-test
cc -O2 -Wall -Wextra -Werror pc/pacing-test.c -lm -o target/pacing-test && target/pacing-test
cc -O2 -Wall -Wextra -Werror pc/stats-test.c -lm -o target/stats-test && target/stats-test
cc -O2 -Wall -Wextra -Werror pc/replay-test.c -o target/replay-test && target/replay-test
cc -O2 -Wall -Wextra -Werror pc/replay-pack-test.c -o target/replay-pack-test && target/replay-pack-test
cc -O2 -Wall -Wextra -Werror pc/replay-packed-test.c -o target/replay-packed-test && target/replay-packed-test
cc -O2 -Wall -Wextra -Werror pc/code-test.c -o target/code-test && target/code-test
cc -O2 -Wall -Wextra -Werror pc/find-text-test.c -o target/find-text-test && target/find-text-test
python3 pc/mods-test.py
i686-w64-mingw32-clang -O2 -Wall -Wextra -Werror pc/pacing-test.c pc/pacing.c pc/late.c pc/crash.c -lgdi32 -lwinmm \
  -o target/pacing-test.exe && wine target/pacing-test.exe
# build.sh makes these.
wine target/debug/game-start-test.exe
wine target/debug/snapshot-test.exe
wine target/debug/seal-test.exe
wine target/debug/soft-sound-test.exe
wine target/debug/video-test.exe
wine target/debug/device-table-test.exe
wine target/debug/input-test.exe
wine target/debug/watch-test.exe
```

### Two games on one computer

`python3 pc/pair.py /path/to/LegoStarwars.exe target/debug` runs a linked pair under Wine on a graphical desktop.
It uses a temporary prefix and two separate game directories, relays the runners' signals,
and checks both players move in Episode I's first level with matching hashes. Pass
`--delay 3` to test a fixed delay. Scripts leave out the opening movie; `--movie` plays it and lets Player 2 skip it. `--latency 53.5` adds 107 ms round trip.
`--latency-change 1000:100,1900:15` changes it on those frames and expects the delays to follow in both games.
`--jitter 5 --jitter-seed 171` varies each one-way delay by up to 5 ms with independent
random streams in each direction. Run `python3 pc/pair-test.py` to check the proxy options.

For local simulation checks, add `--fast`: no frame pacing, and only one step in 60 draws, on different
steps in the two games. The rest run the game's drawing code without the renderer, as a replayed step
does. With `--synctest N` it goes back `N` steps on every `N`th step, so each step is still played again
once. `--sync-every 1` goes back on every step. The games run at normal speed while a repair is on its way.
Confirmed hashes are the same at both speeds. Use regular speed for network, display, timing and long
soak tests. A fast tour does not replace the two network runs below.

### Named sets of checks

`pc/checks.py` runs a named set of fast checks, two pairs at a time, and prints only what fails, with the
command that repeats it:

```sh
python3 pc/checks.py /path/to/LegoStarwars.exe target/debug quick
python3 pc/checks.py --list
```

On Star it needs nothing around it: it takes one `heavy` slot and a hidden desktop by itself. `quick` takes about
three minutes and also checks that a wrong hash, a drift and repairs are still noticed, that a replay shows the same
after a jump as when it's played to there, and that a part of a video is the same from a stored moment. With a launcher
beside the DLL, those two are checked with a packed file of moments as well. `rooms1`,
`ends1`, `repairs1` and `pictures1` go through Episode I, and 2 and 3 through the others. `pictures1` is that last
check of a replay, for a recording of each room. After a fix, add `--rooms 40-43` to rerun only the rooms it touches,
and `--seed` for other random pads. `cuts` and `soaks` run at the game's pace, about 8 and 30 minutes, so leave them
for a release.

`pc/status-test.py` compares every step of the status screens with and without Nocuts Noships, when nobody presses anything and
when Player 1 taps. It needs a build with `PODRACE_PC_MOD_FOLDERS=pc/test-mods`, and its first lines say how to run it.

### The rollback test

Use the stock Japanese 1.0 executable. The tour starts a new game,
joins Player 2 and uses scripted room requests to reach Negotiations and Invasion of Naboo
from the diner. It checks movement and confirmed hashes in all three areas, and that the run
predicted through a pause, a cutscene, a fade and a save. The UDP proxy
adds 60 ms **each way** and drops 1% of packets. Run both commands to exercise ordinary
prediction and the more expensive rolling sync test.

```sh
python3 pc/pair.py /path/to/LegoStarwars.exe target/debug --tour --latency 60 --loss 1
python3 pc/pair.py /path/to/LegoStarwars.exe target/debug --tour --latency 60 --loss 1 --synctest 8
```

`--blackout-secs 5` cuts the link for 5 seconds mid-level, and both games must reconnect. `--blackout-seat 1` with it loses
only the guest's packets, so that the guest still hears the host.

`--synctest 8` sets `PODRACE_PC_SYNCTEST=8`. On every eligible step with eight snapshots
in the current room, each game restores eight steps back and verifies every intermediate
hash against the original inputs before applying corrections. It runs the game's draw and
swap code for RNG and pad state while skipping redundant GPU draws and presentation.
The one replayed step that is drawn is one whose picture the game keeps, such as the one behind the pause menu. After a
jump in a replay, so is the last one before the place itself, or the last four near something shiny, as some of what it
shows comes from them.
Replayed frames also put off device state until the next shown frame, which
`PODRACE_PC_STATE_FILTER=0` turns off to check a wrong picture.
The check covers both RNG streams, room and mode flags, and each player's position, flags, action and
health. A mismatch fails the test. In a normal game, both log their full state for the frame that differed, so
the two logs show which value it was, and [the guest is repaired from the host](#repairing-a-desync). When that
can't be done, both games show `DESYNC` at the bottom right, stop predicting and play on apart.

Behind that check, each frame of play also hashes one of eight parts of the level in turn: scenery, force, AI,
characters, lights, triggers, pickups and counters. A difference there is only logged, as `PC audit frame N PART`,
since it may never reach the players. It names what drifted first when a desync follows. The pair test fails on one.
The sync test compares these parts after each replay too, and draws all characters out of place, so it fails if the
game ever reads back a smoothed position.

### More of pair.py's options

| Option | What it does |
|---|---|
| `--soak SEED` | Random inputs across the three areas, for `--frames` |
| `--rooms 2-4,8` | Opens those rooms one after another, with random inputs in each for 25 seconds, picked by `--soak`. The numbers are the game's own, up to 123. It fails if a room is never seen: random inputs sometimes walk straight back out, so try it again by itself first |
| `--room-frames 4500` | Stays in each room for 75 seconds, long enough for an intro or outro to lead to the next by itself |
| `--roam` | Takes both players to each opponent in the room, bosses too, and hits them there |
| `--room-end 300` | Leaves each room by one of its doors after 300 frames, or ends the chapter if it has none |
| `--saves DIR` | Checks that both games wrote the same saves and keeps them in `DIR`. If it has some already, the games continue from them |
| `--mods IDS`, `--guest-mods IDS` | Those mods in both games, or only in Player 2's. For testing a mod, `modkit.py` runs all this ([guide](../../docs/pc-modding.md)) |
| `--shots 1400,3300 --shots-to DIR` | Pictures of both games at those frames |
| `--play FILE` | Plays a recording from `--record FILE` to its end and checks it. `--expect` is the exit code it must end with, and `--untrusted` leaves out its states |
| `--play FILE --seeks 3000,500 --pictures` | Jumps to those frames, and to some behind each pause menu and in each wipe, and compares each picture with the one from playing to there |
| `--play FILE --films 1100-1140,2710-2750` | Makes those parts of a video with games that start at a stored moment, and compares each picture and all sound with a video that is played from the start |
| `--play FILE --profile 10-16` | Prints what the game spends its time on between those seconds, with Podrace's own functions by name. Needs `perf` and `llvm-symbolizer` |
| `--play FILE --watch --repair-test 1000,3000` | Changes the game at those frames while it's watched, which the recording has to put right |
| `--play FILE --seeks 2500,2000 --repair-test 2764` | Changes the game as a room begins, after a jump. The recording's states don't fit that room, and none may be used |
| `--desync-test` | Turns repairs off and sends one wrong hash, which has to be noticed |
| `--drift-test` | Changes every part of the level for Player 2, which both logs have to say |
| `--lose-device FRAMES` | Loses both Direct3D devices that often, as leaving fullscreen does on Windows, and twice more while the game recovers |
| `--ipv6` | Offers the games only each other's IPv6 addresses, on a PC with IPv6 internet |
| `--unlike` | Player 2 in widescreen with D3DX's plain maths, standing in for a different PC |
| `--d3d9 FILE` | Another Direct3D, put beside the game |
| `--seat 0 --relay-listen ADDRESS:PORT` | One half of a test on two machines. The other runs `--seat 1 --relay-connect ADDRESS:PORT` with the same options |

`--roam` and `--room-end` are scripted steps in `tour.c`.

## Repairing a desync

Both games start a room from the same state. `pc/repair.c` keeps a copy of every page the game
writes to, as it was when the room began: about 150 pages, or 0.6 MB, and 1.6 MB of globals. When a
confirmed hash differs, the host sends each word that has changed since then, for its newest
confirmed frame, in packets beside the inputs at up to 4 Mbit/s. The guest checks the whole message,
puts the words over its own copy of the room's beginning, and replays to the present on both
players' real pads. The host never stops. The host's game sends the guest's own addresses (Direct3D objects, heap blocks)
as references, which the guest matches to its own. That keeps two honest games apart, but it isn't a
guard: the guest trusts the host, so a changed game could send anything. Players are
[told so](../../docs/CO-OP.md). After three
tries with a Direct3D object that has no match, the repair is refused.

Both logs then have a `Podrace PC: repaired desync` line with the frame, what differed, the bytes and
the time. The game shows `REPAIRED` for the rest of the run, the launcher says so, and the replay
file records it, which marks the run in the replay list. Such a run still counts, but Podrace never presents it as a clean one.

A load or a save ends what a repair can go back to. So before one, both games wait until every step up
to it has been compared, and finish any repair first. That normally takes as long as a packet does, and
at most five seconds. In a cutscene or the opening crawl there is nothing to go back to. A difference
there is logged as `the games differ at frame N, to repair in the next room`, both games then set up
that room with the same random numbers, and a repair is made as it begins.

A repair is refused, and both games show `DESYNC`, after three failed attempts, after five seconds, for a
fourth desync in a minute, or when no room begins within a minute of a difference outside one.
`PODRACE_PC_REPAIR=0` turns repairs off. [pc-determinism.md](../../docs/pc-determinism.md) lists what keeps
the games the same in the first place.

`--tour --repair-test 3250,3580` changes Player 2's place, the random numbers and one word in every audited
part of the level on those frames, and expects both games to report each repair and nothing to differ
again. Add `--loss 5` to test it on a bad link. Frame 1649 is just before a load: with `--door-test 0` or
`--door-test 1` only that player reaches the next room until the repair. `--repair-refused` turns
repairs off and expects both to report a desync. With `PODRACE_PC_TEST_DUMP=300`, each game writes
its whole image on every 300th confirmed frame, for `pc/image-diff.py` to compare.
