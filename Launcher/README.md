# Podrace

Rollback co-op for **LEGO Star Wars: The Video Game**, made for co-op speedruns. It runs the GameCube
disc (USA, `GL5E4F`) in a Dolphin fork, or the Japanese 1.0 PC release ([PC version](#pc-version)). Each
player runs the game on their own computer. Inputs travel straight between the two machines, and
rollback hides the delay, so both games stay frame-for-frame identical.

- Two players, P1 and P2, as in the game's own drop-in co-op.
- A shared memory card in slot A (GameCube). You can save as on a console.
- A synced **Reset** button (GameCube): either player presses it and both games reset on the same
  frame, which skips episode-end cutscenes. On PC the same keys restart both games.
- A launcher that finds your partner through a room code, checks that you both have the same
  game and version, then starts both games together.
- Replays of every run as a single compact file, to watch again in the game.
- **Play solo** for runs on one machine: no added input delay, saved to Replays like a co-op run.

## What you need

- Your own copy of the game, either one. Podrace never downloads or shares it.
  - **GameCube:** a disc image of the USA release, `GL5E4F` (ISO, RVZ, WIA or CISO).
  - **PC:** the Japanese 1.0 release, installed. On Linux it also needs Wine.
- Windows 10 or later, or Linux on x86-64 (glibc 2.35 or newer: Ubuntu 22.04, Debian 12, SteamOS 3
  and later).
- A controller or the keyboard. Your Dolphin mappings can be imported for the GameCube version.

The PC version has its own [section](#pc-version). From [Playing a run](#playing-a-run) on, this guide
covers both, and says where something is GameCube only: Gecko codes, the memory
card, **Player names**, **Fast loads** and TURN relays.

## PC version

New to it? Start with the [short guide](https://github.com/ellierocks767/podrace/blob/main/docs/PC-GUIDE.md).

Podrace also supports the **Japanese 1.0 PC release** of *LEGO Star Wars: The Video Game*
(`LegoStarwars.exe`, the one PC build without SecuROM) for solo play and online co-op. Release
zips (Windows and Linux) and the Windows installer include `podrace-pc.exe` and `podrace-pc.dll`
beside the launcher; the same 32-bit binaries run natively on Windows and through Wine on Linux.

Choose **PC** at the top of the sidebar. On **Play**, select **Browse…** and choose the folder containing `LegoStarwars.exe`. Podrace
checks the executable's SHA-256 and changes nothing inside the game folder except the options
file, `SWLEGO.BIN`, after a co-op run you host. It starts a private copy of the game that can use
up to 4 GB of address space, and on a processor with fast and slow cores it keeps the game on the fast
ones. Neither needs setting up, so don't patch the game or set its affinity yourself. Then start a solo run, open a PC room or join one. On Linux, install Wine first: Podrace keeps its own prefix
under its data directory in `pc-wine` (override with `PODRACE_WINEPREFIX` or `PODRACE_WINE`), and
sets it up automatically on the first start.

**Resolution** sets how sharply the game draws, from the first frame. It offers the game's own sizes,
from 640×480 to 1600×1200 (**Game default** uses the one saved in the game's video options). The game
is made for 4:3, so its picture is always 4:3 with black bars, never stretched: at 1280×1024 it draws
1280×960. Fullscreen keeps the desktop's
resolution, so nothing changes modes at start or on Alt+Tab, and a saved size your display doesn't
list no longer stops the game. Fullscreen is exclusive, on Wine too, where it falls back to a
borderless window if the display refuses. **Windowed** makes the game draw in a normal window. The launcher saves
these settings separately from Dolphin's graphics settings. They're under
*Settings → Display* and apply in rooms too: each player picks their own, and they don't have to match. Only the guest's
default size comes from the host's game. The frame limit is 60 fps in either mode
(the game can still run slower during movies and menus).

**VSync** in fullscreen stops the picture tearing. Off, a frame goes to the screen as soon as it's
drawn, which feels a little quicker but may tear. It's on by default on Windows and off on Linux. Leave it off
there for the lowest delay with variable refresh. Whether the picture can tear is also up to the
desktop: Hyprland needs `general:allow_tearing` and an `immediate` rule for the game.

On Windows, fullscreen also has:

- **Refresh rate:** leave it on **Automatic**. The game runs at 60 fps, which only divides evenly
  into rates such as 60, 120 or 240 Hz. Automatic picks one that does. With G-Sync or FreeSync
  on, or when it can't tell, it may keep the display's highest rate instead. If motion stutters at 75,
  144 or 165 Hz, choose 60 Hz, or 120 or 240 if your display has it.

On Linux the game draws through [DXVK](https://github.com/doitsujin/dxvk) (`podrace-dxvk.dll`), which
runs its Direct3D 9 on Vulkan. Frames arrive more evenly than with Wine's own Direct3D. If the file
is missing or the graphics driver can't run it, Podrace uses the system's Direct3D and says so in the
game's log. `PODRACE_PC_DXVK=0` turns it off. Windows always uses its own Direct3D, which can show
frames without the desktop's compositor. An update leaves an older version's `podrace-dxvk.dll` in the
Windows folder. It's never loaded and can be deleted.
`PODRACE_PC_DESKTOP_MODE=0` lets the game change the display's resolution again.

The game's special graphics effects are open on any GPU whose Direct3D 9 shaders support them. Stock
JP 1.0 asks DxDiag for the display card at every boot and shows these options only on NVIDIA
cards from its own list. Podrace skips that slow query, so the game also starts faster. Set the
effects in the game's video options. In co-op both games use the host's options, and level music and
ambience are off. Cutscenes and sound effects still play.

With **PC** chosen, the **Controls** page lists the keyboard and each connected controller, by name. Press a button on a
controller to see which one it is. Pick one for each player, then click an action and press the key
or button for it, or use **Set all in order** to go through every action. Esc cancels, and
right-clicking an action picks from a list instead. A key or button another action had swaps with
this one's. Keyboard and controller bindings are saved separately.

The list comes from the game's own runner, so it shows what the game can read:

- **Xbox-style (XInput) controllers.**
- **DualSense and DualShock 4**, over USB or Bluetooth, on Windows. If Steam Input or DS4Windows
  also presents one as an Xbox controller, it's listed twice: pick either.
- **A GameCube adapter in Wii U mode**, on Windows, with the WinUSB driver Dolphin uses (the
  **Controls** page sets it up). Only one program can use the adapter, so close Dolphin and pause
  gc2sdl. Each port's stick center is captured when the controller connects (if near neutral), so an
  off-center stick keeps symmetric reach and heading.

On Linux the list is what Wine gives the game, and the first look sets up Wine. A GameCube adapter
works there through gc2sdl, which presents Xbox controllers. All three controller types are read on
high-priority background threads that latch brief button taps between frames, so a tap shorter than
a frame is caught without stretching held inputs or stalling the game when a pad is unplugged.

The stick is analog, as in the original game, but its shape is corrected. The original takes the
larger of the stick's two axes for how far it's pushed and runs from 80%. A round stick reaches only
71% of each axis on a diagonal, so a full push there walks. Podrace stretches the circle to the
square the game expects and keeps the angle, so the same push gives the same speed in every
direction, no faster than the keyboard's. No Steam Input or DS4Windows gate setting is needed.
By default Player 1 moves with WASD, jumps and confirms with J, attacks with K, uses the
Force with L, tags with I and pauses with Esc. Player 2 uses the arrow keys and numpad
1, 2, 3 and 5. In Free Play, **Switch left** and **Switch right** change characters: Q and E for
Player 1, numpad 4 and 6 for Player 2, and the shoulder buttons on a controller. Press F2 or the second controller's Start button to join during play.
These local controls are independent of Dolphin and the game's own binding menu.

In a PC room both players must select the Japanese 1.0 PC install on **Play** (a room
won't mix GameCube and PC players). The host uses Player 1's bindings and the guest uses Player
2's. The room shows the guest which controls those are. Press Start to join as Player 2 in the diner.

Both games in a room boot from the host's saves. The host's launcher sends them just before the
run starts, and each launcher runs the linked game from `pc-link` in Podrace's data folder. That
folder holds a copy of the executable, the game's data linked in, and the saves. The host's
co-op story slots live in `pc-host-saves`, which is filled from the game folder on the first
co-op run and kept apart from solo play after that. The options come from the host's game folder
each run and go back to it afterwards. If the folder is read-only, Podrace keeps the options in
`pc-host-saves` instead. Only one PC room can use the same Podrace data folder at a time.
If the launcher closes before copying a host's saves back, the next PC room recovers them
before it reuses `pc-link`.

Press **Ctrl+Shift+R** in the game window to restart quickly. On its own the game closes and
reopens. In a room both games close and reopen, linked again, from the host's saves.

### Playing the PC version on Linux

Podrace runs the 32-bit Windows PC binaries (`podrace-pc.exe`, `podrace-pc.dll` and
`LegoStarwars.exe`) through Wine and draws Direct3D 9 through the bundled 32-bit DXVK 3.2.1
(`podrace-dxvk.dll`).

#### Requirements by distribution

DXVK 3.2.1 requires **Wine 10.1 or newer** and a matching Vulkan loader and hardware Vulkan driver.
With an older Wine or without Vulkan, the game still runs by falling back to Wine's slower built-in
Direct3D.

- **Arch Linux:** `sudo pacman -S wine vulkan-icd-loader` plus your GPU driver (`vulkan-radeon`
  for AMD, `vulkan-intel` for Intel, or `nvidia-utils` for NVIDIA). Arch's `wine` package uses
  WoW64 and runs 32-bit Windows games through the 64-bit Vulkan stack. If you use a classic
  multi-arch Wine build instead, enable `multilib` in `/etc/pacman.conf` and install
  `lib32-vulkan-icd-loader` plus `lib32-vulkan-radeon`, `lib32-vulkan-intel` or `lib32-nvidia-utils`.
- **Debian:** enable 32-bit packages (`sudo dpkg --add-architecture i386 && sudo apt update`), then
  install `wine`, `wine32`, `libvulkan1:i386` and `mesa-vulkan-drivers:i386` (AMD/Intel) or
  `nvidia-vulkan-icd:i386` (NVIDIA, `non-free`). Debian 12 ships Wine 8.0 and Debian 13 ships
  Wine 10.0; install `winehq-stable` from WineHQ (or point `PODRACE_WINE` at Wine 10.1+) to use
  DXVK.
- **Ubuntu:** enable 32-bit packages (`sudo dpkg --add-architecture i386 && sudo apt update`), then
  install `wine`, `wine32`, `libvulkan1:i386` and `mesa-vulkan-drivers:i386` (AMD/Intel) or
  `libnvidia-gl-<version>:i386` matching your NVIDIA driver branch. Ubuntu 22.04 ships Wine 6.0.3
  and Ubuntu 24.04 ships Wine 9.0; install `winehq-stable` from WineHQ (or set `PODRACE_WINE`) for
  Wine 10.1+ and DXVK.
- **Fedora:** `sudo dnf install wine vulkan-loader.i686 mesa-vulkan-drivers.i686` (or
  `xorg-x11-drv-nvidia-libs.i686` from RPM Fusion for NVIDIA). Fedora's `wine` meta-package pulls
  both 64-bit and 32-bit Wine.
- **SteamOS:** SteamOS preinstalls 32-bit and 64-bit Vulkan drivers on its read-only root
  filesystem, but has no system `wine`. Install **Proton 11.0** or **Proton - Experimental**
  in Steam (Proton 10.0 is too old for DXVK 3.2.1) and set `PODRACE_WINE` to its Wine binary, for example:
  `PODRACE_WINE="$HOME/.local/share/Steam/steamapps/common/Proton 11.0/files/bin/wine"`.
- **Fedora Atomic** (Bazzite, Silverblue, Kinoite): the system image is read-only, so use Proton's Wine
  as on SteamOS, or layer Wine with `rpm-ostree install wine` and restart.

#### First start and Podrace's Wine prefix

When you open **Play** with **PC** chosen on Linux, Podrace checks for Wine, its version, 32-bit support and
Vulkan drivers in the background. Missing Wine stops a launch; older Wine, missing 32-bit Wine or
missing Vulkan drivers show a warning banner with the packages for your distribution without
blocking setups that still work.

If no game folder is chosen yet, Podrace checks common Wine (`$WINEPREFIX`, `~/.wine`), Lutris
(`~/Games` and `~/.config/lutris/games/*.yml`), Bottles and Steam/Proton prefixes for Japanese 1.0
and offers **Use found install** when it finds one. You can also choose any folder with **Browse…**.

Podrace keeps its own Wine prefix in `~/.local/share/podrace/pc-wine` (override with
`PODRACE_WINEPREFIX`, and override the Wine binary with `PODRACE_WINE`). It never modifies the
prefix where the game is installed, and refuses to start if `PODRACE_WINEPREFIX` contains the game
folder. On the first launch (or the first click of **Look for controllers**), Podrace runs
`wineboot --init` to create `pc-wine` and marks it ready with `.podrace-ready`. Unless you already
set them in your environment, Podrace passes `WINEDEBUG=-all,err+all` and
`WINEDLLOVERRIDES="winemenubuilder.exe=d;mscoree,mshtml=;wineusb.sys=d"` so Wine skips desktop
shortcuts, Mono/Gecko prompts and slow USB passthrough probes.

#### Controllers and Linux troubleshooting

On Linux, **Controls** shows whatever Wine exposes to the game: Xbox-style pads through XInput,
and DualSense or DualShock 4 either through Wine's `hidraw` (when `/dev/hidraw*` is readable by
your user, such as with `steam-devices` udev rules) or through Wine's SDL XInput mapping. If Steam
Input is also running, a PlayStation controller can appear twice (as an Xbox controller and a
PlayStation controller); pick either. Because `wineusb.sys` is disabled, use `gc2sdl` for a
GameCube adapter in Wii U mode. When binding keyboard keys on Linux, right-click an action to pick
Numpad keys (`Num 0`–`Num 9`) or Caps Lock explicitly.

For missing Wine, DXVK fallback, prefix resets or controller issues, see
[Troubleshooting: PC version on Linux](../docs/TROUBLESHOOTING.md#pc-version-on-linux).

Podrace records every co-op run, and solo runs when **Save solo runs** is on under **Replays**, as `.podrace-pc` files
in the `Replays/PC` folder. Each holds the run's inputs, starting saves and settings, and the game's state
in every room and every 30 seconds. **Watch** plays one back and compares it with the recording:

- **Verified:** the inputs alone gave the recorded run from start to end.
- **Played with corrections:** it differed somewhere, and a state from the file put it right. That is
  good for watching, not for verifying.
- **Failed:** it differed, and there was no later state to go on from.
- **Played, but the file has nothing to check it with:** the recording is too short or too damaged.

**Watch** never loads the game states in a file that isn't yours, so one of those that differs ends as
**Failed**. **Watch with corrections…** loads them. A file made to do harm could take over your PC that
way, so only use it if you trust whoever made it. Replays from Podrace versions before 0.7.55 count as
someone else's.

A recording that stopped early or is damaged still plays up to that point, and the result says so.
[The format](../docs/pc-replay-format.md) is written down, and later releases keep opening these files.

**Auto** uses one frame of input delay during rollback.
Each game repeats the last remote input for up to eight steps and replays from the first
wrong prediction when the real input arrives. A fixed delay of 1–6 frames still works.
The link uses direct IPv4 UDP with STUN and hole punching. There is no relay.

The pause menu, saves, cutscenes and the fades between rooms are predicted too. Both games wait for
real inputs only on the last step out of a room and while the next one loads. When a wrong prediction
is corrected, characters and the camera slide and turn to their real place over a few frames.
Linked games skip the opening movies and load assets synchronously. Set `PODRACE_PC_ROLLBACK=0`
on either seat for delay-based lockstep throughout the run. In that mode **Auto** chooses 1–6 frames
from the round-trip time.

The initial connection waits up to two minutes for first-time Wine setup and firewall prompts. From
20 seconds on, each player's launcher says what seems to be in the way and what to try: a partner whose
game hasn't started, a firewall or VPN, or a network that doesn't allow direct connections. For the last
one, [Tailscale](https://tailscale.com) on both PCs helps, or another network. If the games never link,
the run ends with that reason. The log counts what arrived but holds no addresses.

A short drop stalls both games. After 1.5 s of silence the link reports reconnecting, re-offers local and STUN addresses, and resumes from the last
confirmed frame once packets return (even if a peer's address changed). If nothing arrives for
30 s, the run ends cleanly. On Windows, allow **`LegoStarwars.exe`** (normally in `%LOCALAPPDATA%\Podrace\pc-jp-laa`) through Windows Defender Firewall when
prompted on the first online run so UDP packets from your partner aren't blocked. Solo output goes to
`pc-game.log` and linked output to `pc-run.log` in Podrace's data folder. The ten runs before are
kept as `pc-game.N.log`, the highest N the newest, and so on. *Settings → Help and logs → Export logs…*
includes them all.

The log always ends with how the game ended and how long it ran. If it crashes, `Podrace PC: crash`
lines give the exception, the registers and the calls on the stack as module and offset. If no new
picture comes for 5 s, `Podrace PC: freeze` lines give the same for the main thread, say whether it's
loading, waiting for the partner or in the background, and later how long it lasted. Podrace never
closes a frozen game. On Windows a small minidump goes beside the log, such as `pc-game.dmp`. None of
this holds folder paths.

Every solo and linked run writes lightweight run statistics to its normal log (`pc-game.log` or
`pc-run.log`) without needing `PODRACE_PC_TRACE=1`: one `Podrace PC: startup` line with OS or Wine
version, CPU, GPU, display mode, refresh rate, vblank pacing and build version (never user names,
paths or IP addresses), one cumulative `Podrace PC: stats` line about every 60 s, and a final
`Podrace PC: summary` line on exit. The lines report steps shown, caught up and dropped,
present-to-present and input-to-present percentiles, >25 ms and >50 ms frame intervals split into
gameplay and menu/cutscene/load (`other`), and for linked runs RTT, estimated packet loss, active
delay, rollbacks, replayed steps, replay time, partner wait and longest stall, reconnects,
desync frame and `drift`: which parts of the level first differed between the players, and when.
`replay_mean` and `replay_slowest` split a rollback's time, in milliseconds, into the restore (`load`),
the saves (`watch` asks the system which pages were written, `written` keeps them, `compared` finds
changed globals), the game's `steps`, the rest of its loop (`draw`), the hashes (`check`) and `other`.
The slowest also gives its frame.

To time the stock game on Windows, close Podrace. In the release folder type `cmd` in
Explorer's address bar, press Enter, then run `set PODRACE_PC_STOCK=1` followed by
`podrace.exe`. Choose **PC**, then **Start** under **Play solo**. Stock keeps the game's own controls,
display settings, renderer, movies, loads and game clock. The switch only applies to solo
play. Quit the game normally, export logs, quit Podrace and close that command window.
Launch normally for the Podrace comparison. Keep the same display, resolution, refresh
rate and route. [The Windows checklist](../docs/pc-windows-check.md) covers both runs.

Check `run=stock` or `run=solo` in the startup line. In each summary, `frame_ms` and
`play_input_ms` give approximate p50/p99 and the measured maximum in milliseconds for
continuous gameplay. Input starts at pad sampling and ends when Direct3D Present returns.
It excludes physical input polling before the sample and the display queue and scanout
afterwards. `within1ms` counts intervals within 1 ms of 16.667 ms out of `gameplay`.
This measures software cadence, not alignment with a monitor refresh. Room lines measure
the gap from the last ready presentation in one room to the first ready presentation in
another, including fades and loading screens, with partner wait reported separately.
`max_play_wait_ms` counts time blocked on partner packets between frames in gameplay.

For a development build, put LLVM-MinGW on `PATH` and run `pc/build.sh target/debug` from
`Launcher/` after building the launcher. On Linux, run `../Tools/podrace/fetch-dxvk.sh target/debug`
once to put DXVK beside them. Set `PODRACE_PC_TRACE=1` to record display, pacing,
input, and linked state-hash diagnostics in `pc-game.log` or `pc-run.log`. The trace includes mean
bytes per snapshot, save and restore times and wall time per replayed step, including restoration.
To test packet history, the STUN decoder, repair messages, replay files, snapshots, input, pacing,
stats, mods and the crash and freeze reports without a game, run these commands from `Launcher/`.

```sh
cc -O2 -Wall -Wextra -Werror pc/link-test.c -o target/link-test && target/link-test
cc -O2 -Wall -Wextra -Werror pc/repair-test.c -o target/repair-test && target/repair-test
cc -O2 -Wall -Wextra -Werror pc/pacing-test.c -lm -o target/pacing-test && target/pacing-test
cc -O2 -Wall -Wextra -Werror pc/stats-test.c -lm -o target/stats-test && target/stats-test
cc -O2 -Wall -Wextra -Werror pc/replay-test.c -o target/replay-test && target/replay-test
cc -O2 -Wall -Wextra -Werror pc/code-test.c -o target/code-test && target/code-test
python3 pc/mods-test.py
i686-w64-mingw32-clang -O2 -Wall -Wextra -Werror pc/pacing-test.c pc/pacing.c -lgdi32 -lwinmm \
  -o target/pacing-test.exe && wine target/pacing-test.exe
# build.sh makes these four.
wine target/debug/game-start-test.exe
wine target/debug/snapshot-test.exe
wine target/debug/input-test.exe
wine target/debug/watch-test.exe
```

To check a linked pair under Wine, run
`python3 pc/pair.py /path/to/LegoStarwars.exe target/debug` on a graphical desktop.
It uses a temporary prefix and two separate game directories, relays the runners' signals,
and checks both players move in Episode I's first level with matching hashes. Pass
`--delay 3` to test a fixed delay. `--latency 53.5` adds 107 ms round trip.
`--jitter 5 --jitter-seed 171` varies each one-way delay by up to 5 ms with independent
random streams in each direction. Run `python3 pc/pair-test.py` to check the proxy options.

For local simulation checks, add `--fast` to run without frame pacing and show two pictures per second.
For example, `--fast --tour --synctest 8` keeps every scripted step, rollback check and save
assertion. Use regular speed for network, display, timing and soak tests. A fast tour does
not replace the two network runs below.

For the rollback test, use the stock Japanese 1.0 executable. The tour starts a new game,
joins Player 2 and uses scripted room requests to reach Negotiations and Invasion of Naboo
from the diner. It checks movement and confirmed hashes in all three areas, and that the run
predicted through a pause, a cutscene, a fade and a save. The UDP proxy
adds 60 ms **each way** and drops 1% of packets. Run both commands to exercise ordinary
prediction and the more expensive rolling sync test.

```sh
python3 pc/pair.py /path/to/LegoStarwars.exe target/debug --tour --latency 60 --loss 1
python3 pc/pair.py /path/to/LegoStarwars.exe target/debug --tour --latency 60 --loss 1 --synctest 8
```

`--synctest 8` sets `PODRACE_PC_SYNCTEST=8`. On every eligible step with eight snapshots
in the current room, each game restores eight steps back and verifies every intermediate
hash against the original inputs before applying corrections. It runs the game's draw and
swap code for RNG and pad state while skipping redundant GPU draws and presentation.
Replayed frames also put off device state until the next shown frame, which
`PODRACE_PC_STATE_FILTER=0` turns off to check a wrong picture.
The check covers both RNG streams, room and mode flags, and each player's position, flags,
action and health. A sync test mismatch fails the test. After a confirmed peer mismatch in a normal
game both log their full state for that frame, so the two logs show which value differs, and
[the guest is repaired from the host](#repairing-a-desync). When that can't be done, both games show
`DESYNC` at the bottom right, stop predicting and play on apart. `--desync-test` turns repairs off
and sends one wrong hash to check this.
Behind that check, each frame of play also hashes one of eight parts of the level in turn: scenery,
force, AI, characters, lights, triggers, pickups and counters. A difference there is only logged,
as `PC audit frame N PART`, since it may never reach the players; it names what drifted first when a
desync follows. The pair test fails on one. `--drift-test` changes every part for Player 2 and
expects both logs to say so. The sync test compares these parts after each replay too, and draws all
characters out of place so that it fails if the game ever reads back a smoothed position.
`--lose-device FRAMES` loses both Direct3D devices that often, as leaving fullscreen does on Windows,
and again twice while the game recovers.
`--unlike` runs Player 2 in widescreen with D3DX's plain maths, standing in for a different PC.
`--soak SEED` plays random inputs across the three areas for `--frames`.
`--rooms 2-4,8` opens those rooms of the game one after another and plays random inputs in each for 25
seconds, with `--soak SEED` picking the inputs. The numbers are the game's own, up to 123, and the
test fails if a room is never seen. Random inputs sometimes walk straight back out of one, so try it
again by itself before looking for a bug. Add `--synctest 4` to check every step of them.
`--room-frames 4500` stays in each for 75 seconds instead, long enough for an intro or outro to play and
lead to the next room by itself.
`--saves DIR` checks that both games wrote the same saves and keeps them in `DIR`. When `DIR` already has
some, the games continue from them through the title menu instead of starting a new game.
`--mods IDS` turns on those mods in both games, and `--guest-mods IDS` only in Player 2's.
[The guide to making mods](../docs/pc-modding.md) covers `pc/modkit.py`, which runs all this for a mod.
`--shots 1400,3300 --shots-to DIR` saves pictures of both games at those frames.
`--d3d9 FILE` puts a `d3d9.dll` beside the game, to test another Direct3D.
To test two machines, run `--seat 0 --relay-listen ADDRESS:PORT` on one and
`--seat 1 --relay-connect ADDRESS:PORT` on the other, with the same test options on both.

### Repairing a desync

Both games start a room from the same state. `pc/repair.c` keeps a copy of every page the game
writes to, as it was when the room began: about 150 pages, or 0.6 MB, and 1.6 MB of globals. When a
confirmed hash differs, the host sends each word that has changed since then, for its newest
confirmed frame, in packets beside the inputs at up to 4 Mbit/s. The guest checks the whole message,
puts the words over its own copy of the room's beginning, and replays to the present on both
players' real pads. The host never stops. The host's game sends the guest's own addresses (Direct3D objects, heap blocks)
as references, which the guest matches to its own. That keeps two honest games apart, but it isn't a
guard: the guest trusts the host, so a changed game could send anything (see
[Connecting](#connecting)). After three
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
`PODRACE_PC_REPAIR=0` turns repairs off. [pc-determinism.md](../docs/pc-determinism.md) lists what keeps
the games the same in the first place.

`--tour --repair-test 3250,3580` changes Player 2's place, the random numbers and one word in every audited
part of the level on those frames, and expects both games to report each repair and nothing to differ
again. Add `--loss 5` to test it on a bad link. Frame 1649 is just before a load: with `--door-test 0` or
`--door-test 1` only that player reaches the next room until the repair. `--repair-refused` turns
repairs off and expects both to report a desync. With `PODRACE_PC_TEST_DUMP=300`, each game writes
its whole image on every 300th confirmed frame, for `pc/image-diff.py` to compare.

## Playing a run

1. Get Podrace from the [latest release](https://github.com/ellierocks767/podrace/releases/latest).
   On Windows, run the `.msi` installer: it needs no administrator and adds Podrace to the Start
   menu and desktop. Otherwise unzip the zip for your system and start **podrace** (`podrace.exe`
   on Windows).
2. Enter your name and choose your disc image.
3. Choose who hosts the room (see [Connecting](#connecting)).
4. One player clicks **Open a room** and sends the four-letter room code. The other enters the
   code and clicks **Join**.
5. The host can click **Swap ports** to switch who plays as Player 1 and Player 2, and can
   change shared room settings for both players. Changing them clears both Ready buttons.
   **Fast loads** defaults to off in every new room, which uses Wii disc timing for the GameCube
   disc. The host can turn it on to skip emulated disc delays, and the game's wait for a screen
   refresh after each file it loads, for NoCuts runs that allow it.
   The room server needs Fast loads support to offer the toggle.
6. Both players click **I'm ready**. The host can change the input delay (Auto by default) and clicks **Start the run**.

Both players need releases that run the same co-op. A newer release that only changes the launcher
still plays with the one before it. The lobby says when you and your partner can't run together;
updating both copies fixes it.

### Updates

Podrace checks for updates at startup and verifies downloads against the release's
`SHA256SUMS`. Compatible launcher hotfixes install silently when you close Podrace. For other
updates, **Restart for X.Y.Z** in the sidebar installs the update now, or you can close Podrace
to install it.

ZIP and writable MSI installs can use the small update ZIP when their emulator files match the
release. A full update to an MSI install runs the next installer. If Podrace can't write to its
folder, it links to the new release. Turn off automatic updates under *Settings → Updates*.
Updates preserve your settings, codes and replays.

Every change goes out first as a beta. Podrace updates to the stable release unless you turn on
**Beta releases** under *Settings → Updates*, which takes each beta as soon as it's built. Both
players need the same co-op version to play together, so a beta player may need their partner on
the beta too. Turning betas off keeps your beta until a newer stable release comes out.

The first start compiles the game's shaders, which takes about a minute. The launcher shows
progress. Later starts are quick.

In the game:

| Key | Does |
|---|---|
| **Ctrl+Shift+R** | Reset both games (the console's reset button). Hold it briefly. |
| Your controller | P1 or P2, as the lobby shows |

Each player's game window shows only their own controller. Your partner's inputs come over the link.

To end a run, click **Stop the game** in the launcher or close the game window. Your partner's
game stops too, and you both return to the lobby to start the next one.

### If the connection drops

A short drop doesn't end the run. If the link between the two games drops, the game waits for
your partner, showing **Waiting for** and then **Reconnecting to** their name, and carries on once
the link is back. If your launcher loses the room server, the run carries on over its own link
while the launcher gets back into the room; the room server holds your seat for two minutes.

A run ends if nothing arrives from the other game for a minute. The launcher then says
**Run over: the other player stopped answering**. [Troubleshooting](../docs/TROUBLESHOOTING.md)
explains this and the launcher's other messages.

### Playing solo

**Play solo** on the Play page starts a run on this machine, with no room and no partner. It has no
link to wait on, so the game reads your controller on the frame it runs: no added input delay and
no rollback. It uses your settings, mods, Gecko codes and a fresh memory card, as a co-op run does, and the
**Ctrl+Shift+R** resets the game the same way.

Port 1 is your controller, as in a co-op run. Port 2 is the GameCube adapter's port 2 when a controller
is plugged in there. Otherwise it's the keys or gamepad set for Port 2 on the **Controls** page.

**Fast loads** defaults to off, which uses Wii disc timing for the GameCube disc. Turn it on under
**Play solo**, or as the host in a room, to skip emulated disc delays and the game's wait after each file it loads, and to
run loading screens at full speed (muted), for NoCuts runs that allow it.

Solo runs are saved to **Replays** too. Click **Stop** or close the game window to end one.

### Saving

Runs start from New Game on a blank shared card in slot A. It is a fresh card for each run and
never touches your own Dolphin cards. To save quickly, buy something in the Diner. After a
purchase the game opens its save menu.

### Input delay

**Auto** (the default) starts at 2 frames, and each game raises or lowers its own delay to suit
the link as you play, up to 6. Picking a number holds the delay there for both players. With lower
delay the game is more responsive but rolls back more; raise it if the game stutters on a
long-distance link.

## Connecting

The launcher needs a **room server** to swap room codes and set up the link. The game itself then
connects **directly** between the two computers, peer to peer over UDP, with NAT traversal (ICE
and STUN). The room server never carries any game traffic.

**Only play with people you trust.** Your partner's computer can see your IP address. In a PC room the
host's game also corrects the guest's when the two differ, so a host with a changed game could take over
the guest's PC. Joining a stranger's room is like running a program they gave you.

Pick one:

- **Podrace's own room server**, `podrace.podrace-room-server.workers.dev`. The launcher uses it
  unless you enter another under *Settings → Network → Room server*, so there is nothing to set up.
- **A community room server.** Everyone enters its address under *Room server*. A group can run one
  for free on Cloudflare: see [Launcher/cloudflare](cloudflare).
- **The host runs it.** Turn on *Host on this computer*, under *More…* in the **Host a room** card. Your partner enters your address
  as their room server. They have to reach TCP port 47800 on your computer: on the same network,
  through a VPN like [Tailscale](https://tailscale.com), or with that port forwarded on your router.
- **Run `podrace-server` yourself** on any small server (`podrace-server 0.0.0.0:47800`). Put it
  behind a TLS proxy such as Caddy and give players a `wss://` address, so the link's key
  exchange is encrypted.

[Hosting your own room server](../docs/SELF-HOSTING.md) covers each of these step by step.

The launcher reads a room server address like this:

- A domain name such as `podrace.example.workers.dev` is tried over `wss://` first, then on port
  47800.
- An IP address, a one-word computer name, or `host:port` connects on port 47800 or the port you
  give, without TLS.
- A full `wss://` or `ws://` address is used as it is.

### When the direct link won't connect

Most home connections link directly. Two players who are both behind strict NAT (some mobile
networks, CGNAT, campus networks) can't, and the launcher stays on "Finding a path to your partner…". Then:

- Connect through Tailscale or another VPN. The games then see each other on the VPN's addresses.
- Or, for the GameCube version only, set a TURN relay under *Settings → Advanced*. Game traffic then
  goes through the relay. The PC version has no relay.

Once the run is going, the launcher shows the path: "Connected directly" or "Connected through a relay",
with the round trip.

## Mods

Both versions have a **Mods** page, each with its own mods: one made for the GameCube version doesn't run in the PC
version, or the other way round. It lists the mods that come with Podrace, all off at first, and the ones you tick run
in every game. Podrace says which mod is missing, doesn't fit the game or clashes with another, and doesn't start the
run.

For the GameCube version the page also has your Gecko codes, and says under each name whether it is a full mod or a
Gecko code. Both work, and you can have both on.

In a room, both players need the same build of each mod that both games run:

- **GameCube:** the host picks every mod, also one that only changes how the game looks, because Podrace compares the
  whole memory of the two games. The guest's own choice stays saved for their other games.
- **PC:** the host picks the mods that change the game. Mods that only change how it looks are each player's own choice.

**Add a mod** (for the GameCube version, **Add**, then **Full mod from a file…**) takes a mod's `.zip` file from you or
another player, for one that isn't part of Podrace. The launcher checks that the file is whole and fits, but nobody has
checked what its code does, so it asks before it adds one that has code. Code in a PC mod can do anything on your PC.
Code in a GameCube mod runs inside the emulated console, which isn't meant to let it out, but it can still crash the
game, damage your saves or misuse a mistake in the emulator. Podrace keeps the files in `gc-mods` and `pc-mods` in its
data folder, and never sends or downloads any. In a room both players need the same file.

A replay lists the mods that were on for both players, with their versions, and says which were added from a file. For
the GameCube version it also lists the Gecko codes. **Watch** turns on the same ones.

Anyone can make one, and [the guide for the PC version](../docs/pc-modding.md) and [the one for the GameCube
version](../docs/gc-modding.md) go from the idea to a pull request. A PC mod can also replace textures. A GameCube one
can't yet.

A room server older than 0.9.0 passes on only the PC version's baby menu. With any other mod on that both games run, the
launcher asks you to turn it off or use a newer server.

### Gecko codes

GameCube only. Podrace comes with Baby Menu, Cutscene Pausing, No Title Movie, Nocuts Noships 3.9 and Only Barrel, all
off at first. **Add** on the **Mods** page also adds your own codes: write one, paste them in Dolphin's format (`$Name`,
then the code lines), pick a Dolphin game INI, or pick up the codes your Dolphin install already has for the game.
**Edit** changes or deletes a code. Podrace never touches your own Dolphin's codes.

In a room with shared settings support, the host's enabled codes apply automatically to both players, who don't both
need to have them, and the guest keeps their saved codes. Older room servers may require both players to enable the same
codes. A code that rewrites the game's own code while you play can make the two games drift apart and end the run.

## Replays

Each run is saved as a single compressed `.podrace` file containing controller inputs, metadata, the
names of the mods and any Gecko codes used, flushed once a second so even an abrupt close keeps the recording intact. To
share a run, copy its `.podrace` file to another player's Replays folder. Updating to this replay
format clears older replay files and folders automatically on first launch.

Runs are separated into a new `.podrace` file only when you start a **New Game** (matching the
LSW1 autosplitter's start/NG+ reset trigger), so mid-run resets and save loads for categories like
All Episodes or 100% stay together in one full-run replay while multi-hour sessions still produce
one file per run.

**Watch** opens the replay in a window with **Pause**, **Stop** and a seekable timeline. Leave your
room before watching, and use the same game disc revision as the recording.

The Replays page has **Save co-op runs** and **Save solo runs** switches for both games. Turn off the one
you don't want before a practice run.

On Play or in a room, **Player names** shows each name over the character, in that player's color. It's
on at first. In co-op, the host chooses for both players.

## Settings

Everything a run needs is in the launcher. See the [performance guide](../Readme.md#performance-and-input-latency)
for graphics, system and connection settings.

The switch at the top of the sidebar picks the GameCube or PC version, and every page follows it. Options
that change a run, such as player names, fast loads and dual core, are on Play and in the room. Recording is on Replays. The rest is in Settings:

- **Display:** for GameCube, the graphics backend, internal resolution, aspect ratio, anti-aliasing, texture
  filtering and fullscreen. For PC, resolution, VSync, windowed mode and, on Windows, refresh rate.
- **On screen** (GameCube): connection stats, a frame meter and on-screen messages. The PC
  version's **Show ping** is in the room.
- **Sound and input** (GameCube): game volume and background input.
- **Network:** the room server.
- **Updates:** automatic updates and betas.
- **Help and logs:** **Export logs…** for a bug report and, for the GameCube version on Linux and macOS,
  sharing shader lists.
- **Advanced:** the hosting port. For GameCube, also STUN and TURN servers, shader mode (Hybrid
  ubershaders or Skip drawing), GPU texture decoding, CPU culling, backend multithreading, a custom
  emulator path, debug logs, the emulator's data and log folders, and **Open Podrace Dolphin**, the
  emulator's full settings window. It opens with the launcher’s settings on Podrace's own emulator data.
  Change launcher-controlled options in Podrace, and use Dolphin for the rest. Close it before you get
  ready for a run.

The **Controls** page sets both players' controllers and the GameCube hotkeys, and can copy your own
Dolphin's GameCube controller setup.

### GameCube adapter

The adapter polls at 125 Hz out of the box. *Controls → GameCube adapter* shows its rate and, on
Windows, overclocks it to 250, 500 or 1000 Hz. Pick a rate and choose **Apply**; Windows asks for
administrator permission, and the launcher installs [hidusbf](https://github.com/LordOfMice/hidusbf),
SweetLow's signed USB rate filter, and restarts the adapter. Choosing 125 Hz takes the filter off the
adapter again. If you already use hidusbf, the card shows its version and your adapter's rate, and
offers to update an older copy (a patching build you run for a mouse is left as it is). The adapter
needs WinUSB first. Select **Install WinUSB** in the GameCube adapter card to download and run
Slippi's driver installer. The Windows MSI also offers this at the end of a fresh install.
Driver setup requires internet access and can prompt for administrator permission. Use
**Reinstall WinUSB** to repair the adapter's driver binding. Windows Update services WinUSB itself.

On Linux, overclock with the [gcadapter-oc-kmod](https://github.com/HannesMann/gcadapter-oc-kmod)
kernel module; the card shows the rate the kernel polls the adapter at and whether the module is
loaded. If the module is installed but not for the running kernel, the card says so: restart after a
kernel update, or reinstall the module.

Changes apply from the next run. Settings and codes live in `%APPDATA%\Podrace\config` on Windows and
`~/.config/podrace` on Linux. The emulator's folder, with controller mappings, logs and the shader
cache, is `%APPDATA%\Podrace\data\User` or `~/.local/share/podrace/User`. The buttons under
*Settings → Advanced* open the emulator’s folders.

## Building

```sh
# Emulator, and Podrace Dolphin (needs Qt 6)
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DENABLE_QT=ON -DENABLE_NOGUI=ON
ninja -C build dolphin-emu-nogui dolphin-emu
# Launcher and room server
cargo build --release --manifest-path Launcher/Cargo.toml
```

A debug launcher finds the emulator in `build/Binaries`. `Tools/podrace-package-linux.sh` builds the
release zip. [LSW1.md](../LSW1.md) covers how the rollback works for this game.

### Releases

Every push to `main` that changes more than docs builds the Linux and Windows zips and the Windows
installer (`Tools/podrace/podrace.wxs`, WiX 5) to keep compiler caches warm. When
`Tools/podrace/release-gate.py` finds a releasable commit since the last tag,
`.github/workflows/podrace-release.yml` tags the commit with the
next version (`Tools/podrace/release-version.sh`: the newest `podrace-v*` tag's patch number up by
one) and publishes both platforms together as a prerelease, which launchers with *Beta releases* on update to
(`podrace/src/update.rs`). `Tools/podrace/promote-release.sh [VERSION]` makes a beta with both
platforms' packages the stable (Latest) release, which every other launcher updates to, with
`docs/releases/VERSION.md` as its notes. A pushed
`podrace-vX.Y.Z` tag is published as stable directly.
To start a new series, raise the version in `Launcher/Cargo.toml` and `Launcher/Cargo.lock` in a
`chore(release):` commit, and deploy the [room server Worker](cloudflare) from it before promoting. The package names and `SHA256SUMS` are what the updater looks for.

A release whose emulator sources haven't changed since the last one (only `Launcher/`,
`Tools/podrace/`, `Data/Sys` or docs did) doesn't build the emulator: both platforms copy the last
release's emulator part (the emulator, Podrace Dolphin, Qt and the runtime libraries) unchanged, and
only the launcher compiles. Each zip lists that part's files and SHA-256s in `emulator.sha256`, and
comes with a `-update.zip` without them, which launchers whose emulator part matches download instead
of the whole package. `PODRACE_EMULATOR_FROM=<an unzipped release's podrace folder>` does the same for
`Tools/podrace-package-linux.sh` locally.

A change to what the games run in co-op (the emulator, `Data/Sys`, `Launcher/pc` or `Launcher/podrace/src/game.rs`)
bumps `LINK_COMPAT` in `Launcher/proto/src/lib.rs` in the same pull request; the release build stops
otherwise (`Tools/podrace/check-link-compat.sh`, which you can run before merging).

Pull requests to `main` run `.github/workflows/podrace-checks.yml` before they can merge: the
`LINK_COMPAT` check, the launcher's tests, and, when the emulator's sources changed, a Linux build of
the emulator and its unit tests with the release's switches. The sync tests need the game's disc, so
they run locally (`LSW1.md`). A pull request that only changes docs runs just the `LINK_COMPAT` check.

## License

GPL-2.0-or-later. Podrace's emulator is built on [YG Dolphin](https://github.com/yougame-co/yg-dolphin)
(Orca), a rollback fork of the [Dolphin](https://dolphin-emu.org) emulator. Podrace is an
unofficial fan project, not affiliated with YouGame, the Dolphin team, LEGO, Lucasfilm or
Nintendo.

The launcher's game logo and character portraits belong to LEGO and Lucasfilm. Podrace ships neither: it
reads them from your own disc image or PC install each time it opens (`podrace/src/game_art.rs`), and
shows plain stars when it can't. Disc images are read with [nod](https://github.com/encounter/nod)
(MIT or Apache-2.0).

The launcher headings use [Podrace Menu](../assets/fonts/README.md), a
scalable version of the game's menu lettering. The original letterforms belong to LEGO and
Lucasfilm and are outside the GPL. Podrace Dolphin's window uses [Qt](https://www.qt.io) under the
LGPL v3 (`LICENSES/LGPL-3.0-only.txt`). The zips ship its unmodified libraries. The Barlow fonts are
under the SIL Open Font License (`LICENSES/barlow-fonts.txt`).

The packages' `LICENSES` folder also has the licences of the Rust crates, the emulator's libraries and
the MinGW-w64 runtime (`Launcher/licenses` in the source). After changing `Launcher/Cargo.lock` or a
library in `Externals`, run `Tools/podrace/third-party-licenses.py`.

The Windows launcher bundles [hidusbf](podrace/assets/hidusbf/README.md) by SweetLow, unmodified
and signed with Battle Beaver Customs' help, to overclock the GameCube adapter. It isn't covered by
Podrace's GPL; the `hidusbf` folder beside `podrace.exe` holds its readme and credits.
