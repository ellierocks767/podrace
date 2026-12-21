# Podrace: LSW1 rollback

Rollback netplay for co-op speedruns of **LEGO Star Wars: The Video Game** (GameCube, NTSC-U
`GL5E4F`). Podrace is built on [YG Dolphin](https://github.com/yougame-co/yg-dolphin) (codename
Orca), YouGame's rollback fork of Dolphin for Brawl and Project+. Players start from the launcher:
see [Launcher/README.md](Launcher/README.md).

The upstream engineering reference is [ORCA.md](ORCA.md), and the design is described in
[ORCA_ARCHITECTURE.md](ORCA_ARCHITECTURE.md). This page covers only what differs for LSW1.

## Why Orca

Orca rewinds the whole emulated console at one instruction in each frame. It feeds each player's
pad in at the SI hardware and re-runs frames without host rendering. Supporting a game needs very
little game knowledge: a disc profile with the frame-boundary address. Player 2 is just a second
controller on port 2, and that is how LSW1 drop-in co-op already works.

## Status

| Step | State |
|---|---|
| Fork based on upstream `main` (YG Dolphin 0.3.110) | done |
| `GL5E4F` disc profile and frame boundary | done |
| Linux `dolphin-emu-nogui` build | done |
| Boot LSW1 in a session (`ORCA_SESSION=1`); two runs give the same hashlog | done |
| Sync test (`YG_SYNCTEST=7`) from boot through the Diner load and fuzzed co-op: 7200 frames, 49,931 re-run frames, 0 RAM mismatches | done |
| Memory card in a session: buy a hint in the Diner, create the file, save to Game 1; sync test from boot through the save (4200 frames, 28,931 re-run frames, 0 RAM mismatches) | done |
| Synced reset button: the press travels with the pad and both machines hold reset on the same frames; after a Diner save the game hot-resets to the title. Sync test across save and reset (3900-4800, 6251 re-run frames, 0 RAM mismatches) | done |
| Sync test into a story level and across an episode-end save and reset | todo: needs a recorded run that reaches a story level |
| Two instances over a real link, through the launcher: host, join, start, synced reset, stop | done |
| Our own transport: direct ICE link (libjuice, STUN, optional TURN), signalled by the launcher's room server | done |
| Podrace: the launcher, the room server and the rebranded emulator; Linux and Windows release zips, and a Windows installer (MSI) with GameCube adapter setup | done |
| Co-op runs with two players on different networks | done |
| Room settings the host controls: input delay, Wii or fast loads, dual core, drop-out pause, room timer, gecko codes | done |
| Spectating: the host plays ports 1 and 2 and the guest watches | done |
| Replays: each run saved as one `.podrace` file, with seeking | done |
| Player names over each player, latched with the picture they belong to (see "Player names") | done |
| Updates in the launcher: full and emulator-reusing partial updates, hotfixes applied on close | done |
| Shared shader lists between runners, through the room server | done |
| Required PR checks: LINK_COMPAT, launcher tests, the Linux emulator and unit tests | done |
| A beta update channel, with stable releases promoted by hand (`Tools/podrace/promote-release.sh`) | done |
| Reconnecting through room and link drops: a dropped seat is held for 120 s and the run resumes | done |
| Desync recovery | not planned until a desync is reported: a checksum mismatch ends the run cleanly |
| Per-direction link loss and an "Export logs" bundle | done |
| macOS | not planned |

## The frame boundary

`Data/Sys/Orca/GL5E4F.ini` sets `FrameHook = 0x80025C0C` (`bl fn_800340E0`). That is in the
game's per-frame swap at `0x80025A70`, which the decomp currently names `NuRndrFootPrints`. That
name is a placeholder: the function signals the render semaphore, flips (`fn_80036D50`), begins the
next frame (`fn_800356FC`), bumps the frame counter at `0x80407D70`, reads the pads
(`fn_800340E0`, `PADRead` into `0x802292C0`) and waits on the semaphore again. Every game loop calls
it once per frame: `game/main.s` (title, menus, the Diner, levels), `levels.s`, `podrace.s`.

The hook sits on the pad read, not after the semaphore wait (`0x80025C20`, until Podrace 0.1.0), so
the pads the hook relatches (SI relatch, ORCA.md "Input latency") are read on this frame. At the old
spot the game read them a frame later.

**Loading screens.** The disc loader (`nucore/ngc/nufile_ngc_1.s`) draws loading frames by calling
the flip functions directly, not through the swap. No frame boundary fires during a load, so no
rollback or input happens there either. Both machines load the same data from the same disc
timings, so this should stay in sync. The sync test has to prove that.

The loader's file close (`fn_80009C00`) doesn't close a file itself on the main thread
(`lbl_80407F70`). It hands the handle to a helper thread (`fn_8000A724`, priority 20, below the
main thread's) and loops `OSReport`, the reset poll and `VIWaitForRetrace` until the helper has run
`DVDClose`, so each file loaded costs up to a field (16.7 ms). Every load path closes this way:
`NuFileClose`, `NuFileLoadBuffer`, `NuDatFileLoadBuffer` and `NuDatOpenEx`. `NuDatFileLoadBuffer`'s
sector read path (`NuDatFileLoadBufferLsn`), which skips the open and close, is gated on
`lbl_80407A54`, and the only write to it (`NuInitHardware`, `0x800393F8`) stores 0.

**Fast loads** turns off Emulate Disc Speed and adds `Data/Sys/Orca/GL5E4F.fastloads.patches`,
which makes the main thread call `DVDClose` directly (`0x80009CB0`, `bne` to `b`), as other
threads do. That changes emulation, so both players need Fast loads on (the room setting does it).
In a solo run with Fast loads, 100 ms of emulated time without a boundary also lets the throttle
go, muted, until the next boundary (`Rollback::IsFastLoad`). Link runs keep the throttle there: the
faster machine would wait out the difference at every load's end.

The only movie player (`fn_8010CA18`, called from `main.s` and `levels.s`) is patched to return in
every session (`GL5E4F.patches`), so no movie plays without boundaries.

**To verify:** that the hook fires exactly once per displayed frame in each loop, and that the sync
test passes across a level load. If it fails, try the main loop's own end in `game/main.s` (the
loop that reads the pending level, `0x804093B0`), as Brawl's profile does.

## Player names

The names above the players are read at the start of the game's flip (`fn_80036D50`,
`ngc_video.c`), through an HLE start hook (`OrcaLsw1Flip`, HLE.cpp), not at the frame boundary. The
presenter latches what was read there when the copy that flip issues becomes the picture
(`Presenter::ImmediateSwap`, `ViSwap`), and the overlay draws that.

Why the flip: every caller of the flip first runs `fn_80037188`, which busy-waits until
`GXReadDrawSync()` reads `0xB000`. The swap's begin-frame (`fn_800356FC`) sets that token after the
frame's draws, behind the previous copy in the FIFO. So at the flip's first instruction the previous
copy has been shown (single core presents on the CPU thread when the GPU reaches the copy) and this
frame's copy (`GXCopyDisp`, inside the flip) hasn't been issued. In a level the loop (`fn_800CA4AC`)
updates, renders (`fn_800274BC` to `fn_80027564`), then swaps, and the HUD pass (`fn_800D8038`)
ends by restoring the scene's clip matrix (`lbl_801B1778`, `NuCameraCalcFrustrumPlanes`), so the
positions and matrix read at the flip are the ones the picture was drawn with.

The frame boundary (the pad read) comes after the copy is issued. Single core runs the GPU in time
slots, so whether that copy had been shown by then moved with the GPU's load, and the names were a
frame behind the picture on some frames and not others. That read as lag and judder, more so once
Rush showed each copy as soon as it was processed. Re-run frames read the flip too, so a rollback's
corrected picture gets its own names. Only the swap's flip reads them (the hook checks its return
address, `0x80025AD8`); the disc loader's loading screens (`0x80009DDC`, `0x80009E3C`) and the
FMV player (`fn_80048B04`, `0x80048B9C`) flip too, and show none. The Z hold and the FPS HUD's visibility stay on the boundary.

**How they're drawn.** Each name sits beside a solid seat-coloured tag ("P1" blue, "P2" green) in
the game's lettering with a black outline, so a viewer can tell the players apart at stream
resolution. They're drawn on the host at output resolution, not in an offscreen target at the
game's resolution: ImGui's text is laid out at the font's baked size (whole 4 px steps, so a
growing name doesn't bake a new size each frame) and the vertices are then scaled and moved to the
exact sub-pixel spot, sampled linearly. So a name tracks its player with no whole-pixel stepping,
no deadband trailing and no blur from upscaling.

The anchor itself is never smoothed, so a name never lags its player. What eases (with time
constants, not per-frame steps, so the look doesn't change with the frame rate) are only the
changes the game makes in one frame: the jump between the head and the game's ring bubble, the
bubble's size, and the lift that stacks two overlapping names. Two overlapping names keep their
order until they're clearly apart again, and a name over the bubble goes under the other, so
crossing players don't make the names swap back and forth. A name fades in when a player joins,
fades out toward the picture's edges as a player walks off camera, and dims to 15% over the HUD's
portrait corners, the stud count between them and the room timer, so it never hides the hearts, studs or time. Nothing is drawn
on loading screens, menus, cutscenes or in demo mode, and the drawing is a few dozen quads on the
host, outside emulation.

## Input latency

Two changes, both in the compatibility key, take the time from a press to the copy that shows it
from 32.3 ms to 4.6 ms (median, emulated time, the Diner; the input delay comes on top):

- **The hook on the pad read** (above): the game acts on a press one frame sooner, 32.3 to 15.6 ms.
  A RAM diff of a jump confirms it: game state now changes on the press's own frame.
- **V-sync move** (`Data/Sys/Orca/GL5E4F.patches`), as Brawl's: the flip (`fn_80036D50`) waited
  for a retrace before its `GXCopyDisp`. It now waits at its end instead, so each frame is copied as
  soon as it is drawn: 15.6 to 4.6 ms (4.2-15.6). The game still times its steps by the retraces
  counted between flips (`0x8040A3F0`), and the intro movie's own 30 Hz wait (`0x80036F98`) is
  untouched.

The moved wait keeps the old one's rule: it waits only when no retrace has passed since the last
wait, so a frame that runs late is shown at once rather than held to the next retrace, and a heavy
level that runs a little under 60 fps stays there instead of dropping to 30. The flip keeps the
count after its wait in `0x80407F64`, which only the flip reads (as its once-only flag for
`GXSetDrawSyncCallback`; the count is never 0 once it has run). Releases before LINK_COMPAT 2
always waited.

Frame rates in the Diner with the GameCube's CPU underclocked to make it heavy (fps over 1200
frames after the load):

| CPU clock | Original game | Always wait (0.1.5) | Moved wait (now) |
| --------- | ------------- | ------------------- | ---------------- |
| 100%      | 60.0          | 60.0                | 60.0             |
| 32%       | 58.2          | 36.1                | 57.6             |
| 28%       | 51.7          | 33.2                | 50.8             |
| 20%       | 39.7          | -                   | 39.7             |

At full speed every frame takes one retrace, as before, and boot and the Diner load run as they
did. The sync test (fuzzed co-op, 7200 frames) passes.

**To verify:** press to glass on a real screen, a heavy story level on real hardware speeds, and a
run over a real link.

### Rush Frame Presentation

The press-to-copy time above is emulated time. With Dolphin's throttle, which sleeps at each event
so emulated time keeps up with wall time, it also took that long on the wall clock (4.6 ms in the
Diner, more in heavy levels). Runs force Rush Frame Presentation on, and it is Podrace Dolphin's
default: the throttle sleeps once after each present (at the flip's retrace wait, just before the
pad read) and the frame then runs from the pad read to its XFB copy at host speed. Host-side only:
emulated time and the lobby key don't change, and how far it may run ahead is capped at half the
audio buffer (40 ms). Time sync, rollback re-runs and Smooth Early Presentation pace from the
throttle reference, which it leaves alone; the pacer follows the earlier arrivals within about 50
frames. Not yet measured press to glass.

### Fewer rollbacks: pads sent as the game reads them

The game reads its pads through the SDK's `PADClamp` (`fn_800340E0` calls `PADRead`, then
`PADClamp` on the same buffer, `gInputState` at `0x802292C0`), which zeroes each stick axis within
15 of centre and each trigger at 30 or under, and pulls the sticks in to an octagon. A partner's
prediction repeats this player's last pad, so a resting stick wobbling by one, a brushed trigger or
a stick pushed along its rim was a rollback the game never saw. Each player now sends every analog
value at the one value the clamp turns into the same result (`Orca/Games/Lsw1/PadClamp.h`,
`Rollback.cpp` `SentPad`), and X+Y+Start no longer recalibrates the stick in a session.

- `PadClampTest` checks every stick pair and trigger value: the clamp reads the sent pad exactly as
  the pad it came from.
- In two recorded runs played to a simulated partner 6-9 frames away, rollbacks fell from 539 to 343
  and from 553 to 233, and re-run frames by the same share.
- Played with rounded pads, a recording's run keeps its game state: at frame 3400 MEM2 matches and
  MEM1 differs only in the SDK's raw SI buffer, thread stacks and a few timer values a few ticks
  apart (the clamp's other path takes a few more cycles). So its checksums no longer match the
  recording made with the raw pads, and replays and the link run the pads as sent.
- A two-machine link run over fuzzed co-op ends with the same RAM on both.

## First-run shaders and JIT warm-up

The GL5E4F pipeline UID seeds in `Data/Sys/Orca/ShaderUIDs` were recorded from a solo run
through startup and the Diner. A session uses them to populate a missing or incompatible
local UID cache, then compiles through the usual startup shader wait on the player's backend.
The seeds describe GX pipelines and EFB copies. To refresh them after a cache format change,
run the route again with a fresh user directory and collect the two GL5E4F UID files from
`Cache/`.

`Data/Sys/Orca/GL5E4F.jitwarm` seeds JIT warm-up (`Orca/JitWarm.cpp`) for cold starts: because
LSW1's DOL code is already in MEM1 from boot, sessions precompile the recorded PowerPC blocks
paced across the opening frames (~8 ms/frame) and reserve JIT tables up front, eliminating cold
JIT compile spikes entering the Diner and levels.

## Rollback snapshot slimming (GameCube)

Unlike Wii games (where ARAM is MEM2 and FakeVMEM is absent), GameCube sessions allocate
32 MB of FakeVMEM, 16 MB of ARAM, a 2 MB FIFO ring buffer, and (for LSW1) a 512 KB session
memory card. Ring snapshots keep all four out of full per-frame copies:

- **FakeVMEM (32 MB):** tracked copy-on-write alongside MEM1 in `Rollback::Cow` (excluded from
  `RamChecksum`), costing 0 bytes/frame while untouched.
- **ARAM (16 MB):** tracked via a software `Rollback::UndoLog` hooked on `DSPManager::Do_ARAM_DMA`
  and `DSPManager::WriteARAM`.
- **GPU FIFO (2 MB):** only the live `[read_ptr, write_ptr)` bytes are serialized in rollback
  snapshots.
- **Session memory card (512 KB):** content-hash-keyed snapshots in `MemoryCard::DoState`, copying
  0 bytes on frames that do not write to the card.
- **Rollback JIT invalidation:** uses `ValidBlockBitSet::AnyIn4KPage` to skip pure data pages and
  invalidates only changed 32-byte code lines on mixed code+data pages.

## Constraints from the upstream session

These are forced in every session (`Source/Core/Core/Orca/Profile.cpp`). Each may matter for LSW1:

- **Memory card.** Upstream turns the EXI slots off. The LSW1 profile sets `MemoryCard = A`:
  slot A gets a blank 59-block card that is built in memory the same way on both machines
  (formatted with the session's pinned RTC), never touches the player's own cards, and is saved
  in every rollback snapshot. Runs start from New Game on it.
- **Wii disc timing on the GameCube disc** by default, with a pinned RTC on both machines.
  **Fast loads** can be enabled for a room or solo run to skip emulated disc delays and the
  loader's wait after each file (see "Loading screens").
- **EFB and XFB copies stay on the GPU.** If LSW1 reads an EFB copy back into RAM for game logic,
  that would desync. Nothing suggests it does; the sync test will show it.
- **Two GameCube pads** by default; four ports online.

## Running

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DENABLE_QT=OFF -DENABLE_NOGUI=ON
ninja -C build dolphin-emu-nogui

# Headless sync test from boot to fuzzed co-op in the Diner (bring your own disc).
ORCA_SESSION=1 ORCA_MUSIC=off YG_INPUT=Tools/orca/inputs/lsw1-diner-coop.txt \
  YG_SYNCTEST=7 YG_SYNCTEST_FROM=60 YG_EXIT_AFTER=7200 \
  build/Binaries/dolphin-emu-nogui -p headless -u /tmp/lsw1-user -v Null \
  -C "Dolphin.DSP.Backend=No Audio Output" -C Logger.Logs.ROLLBACK=True \
  -C Logger.Options.Verbosity=2 -e "<LEGO Star Wars (USA)>.rvz"
```

## Requirements from the runners

- **Saving to the memory card mid-run**, and the **reset button**: runners save, then reset on the
  status screen of an episode's last level to skip that episode's ending cutscenes. Upstream turns
  off both in a session (EXI slots empty; `ProcessorInterfaceManager::ResetButton_Tap` drops the
  press), because each would reach one player's game only.
- **Reset.** LSW1 polls the reset button from a periodic OS alarm (`fn_800385D4`, set up by
  `fn_80038538` through `OSGetResetButtonState`). The per-frame flip (`fn_80038210`) then blacks
  out the screen, stops audio and calls `OSResetSystem`. The button is a PI register bit, so a press
  that both machines apply at the same frame boundary, as part of the synced inputs, stays
  deterministic.
- **Memory card.** A session card has to start identical on both machines and be part of every
  snapshot. Dolphin's `CEXIMemoryCard::DoState` stores card contents only while a movie plays,
  and a newly created card is formatted with the host's local time.

## Saving in the Diner

The GameCube version has no autosave. When the shop closes after a purchase, the game opens the
save menu: on a blank card it offers to create the file, then asks for a slot and a confirmation.
Script route (`Tools/orca/inputs/lsw1-diner-save.txt`): poke 100 studs into `gTotalStudsBalance`
(`0x803E049C`), walk into the floor rectangle in front of the shop, open Hints, move right three
times to a locked hint and buy it (20 studs), leave with **Y** (Back), then UP and A to create the
file, A for Game 1, UP and A to confirm. The game's card state (`0x8040A434`) goes 9 (create), 13
(write), 15 (set status) and back to 11 (idle).

Harness script lines added for this: `poke <frame> <address> <value>` writes a RAM word, and
`peek <from> <to> <address>` logs a RAM word whenever it changes.

## Synced reset

In a session, pressing reset (Dolphin's Reset hotkey or menu item, or the embed `reset` command)
does not touch the console directly. For the next half second this player's pad carries
`PAD_SYNCED_RESET` (`0x4000`, `PadCodec.h`), a bit outside every game button. At each frame
boundary, first runs and re-runs alike, `ApplySyncedReset` (`Rollback.cpp`) holds the PI reset line
while any port's pad for the next frame carries the bit, and the bit is stripped before the game
reads the pad. A predicted pad that turns out wrong is rolled back like any other input. LSW1 then
runs its own `OSResetSystem` hot reset back to the title. The controller's reset combo is off in
sessions, since every machine would see it.

Harness scripts press it with the `RESET` button, e.g. `4100 4130 1 RESET`
(`Tools/orca/inputs/lsw1-save-reset.txt` saves in the Diner, then resets).

## Transport

YouGame's room servers are not ours to use, so Podrace brings its own (`Launcher/`):

- **`podrace-server`**, a small WebSocket room server. It hands out four-letter room codes,
  relays lobby messages (names, versions, the disc check, ready, chat) and the link's ICE
  signalling, and starts both games together. It never carries game traffic. Anyone can run it, and
  the launcher can host one itself. `Launcher/cloudflare` is the same server as a Cloudflare Worker
  (one hibernating Durable Object, on the free plan) for a shared community server.
- **`podrace`**, the launcher (Rust, egui). It finds the partner, checks that both run the same
  Podrace version and disc, starts the emulator with the link's settings, and relays signalling
  between the emulator and the room server.
- **The link** (`Source/Core/Core/Rollback/LinkMatch.cpp`, `Orca/Session/DirectLink.cpp`). Both
  emulators boot the game at the same time and the session runs from frame 0, so no keyframe ever
  travels. Inputs go peer to peer over UDP through libjuice: ICE with STUN, an optional TURN
  relay, and a key derived from both players' halves and the room. The protocol between launcher
  and emulator is documented in `LinkMatch.h`.

In a run, the emulator's **Reset** hotkey (R by default) presses the synced reset button. The
launcher's **Stop** ends the match on both sides and returns both players to the lobby.
