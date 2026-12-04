# LSW1 Rollback

Rollback netplay for co-op speedruns of **LEGO Star Wars: The Video Game** (GameCube, NTSC-U
`GL5E4F`), built on [YG Dolphin](https://github.com/yougame-co/yg-dolphin) (codename Orca),
YouGame's rollback fork of Dolphin for Brawl and Project+.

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
| Memory card in a session (saving mid-run) | todo |
| Synced reset button (reset on an episode's status screen to skip its ending) | todo |
| Sync test into a story level and across an episode-end save and reset | todo |
| Two local instances, loopback (`YG_LOOPBACK`) with simulated lag | todo |
| Our own transport (see open questions) | todo |
| Rebrand: no YouGame or YG Dolphin names in what we ship | todo |

## The frame boundary

`Data/Sys/Orca/GL5E4F.ini` sets `FrameHook = 0x80025C20` (`li r3,1`). That is the end of the
game's per-frame swap at `0x80025A70`, which the decomp currently names `NuRndrFootPrints`. That
name is a placeholder: the function signals the render semaphore, flushes, flips (`fn_80036D50`,
`fn_80036858`), bumps the frame counter at `0x80407D70` and waits on the semaphore again. Every
game loop calls it once per frame: `game/main.s` (title, menus, Dex's Diner, levels), `levels.s`,
`podrace.s`.

**Loading screens.** The disc loader (`nucore/ngc/nufile_ngc_1.s`) draws loading frames by calling
the flip functions directly, not through the swap. No frame boundary fires during a load, so no
rollback or input happens there either. Both machines load the same data from the same disc
timings, so this should stay in sync. The sync test has to prove that.

**To verify:** that the hook fires exactly once per displayed frame in each loop, and that the sync
test passes across a level load. If it fails, try the main loop's own end in `game/main.s` (the
loop that reads the pending level, `0x804093B0`), as Brawl's profile does.

## Constraints from the upstream session

These are forced in every session (`Source/Core/Core/Orca/Profile.cpp`). Each may matter for LSW1:

- **No memory cards** (EXI slots off). Runs start from New Game. Categories that need a save
  file need a seeded, hashed card image, which is not built yet.
- **Real disc speed** (`FastDiscSpeed` off) and a pinned RTC, the same on both machines.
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

## Transport

Upstream rooms run on YouGame's servers, which are not ours to use. The plan:

1. **Direct host/join by address** (UDP, no server) first, for testing on a LAN or over a VPN.
2. **Direct links with NAT traversal** through libjuice (ICE with STUN), which is already in the
   tree, with a small self-hosted signalling server for room codes.
3. **Relay fallback** (TURN, or a relay on the same server) for players whose networks block a
   direct path.

## Open questions

1. **Save files.** Do co-op runs start from a blank card, or from a specific save?
2. **Speedrun rules.** Input delay (upstream fixes it at 2-3 frames), and whether timing uses
   the host's frames or wall time.
