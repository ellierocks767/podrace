<img src="assets/header-podrace-menu.jpg" alt="Podrace, a Dolphin fork for rollback co-op in LEGO Star Wars: The Video Game. Two players in Dexter’s Diner have blue ellie and green P2 nametags above their characters.">

Podrace is a rollback netplay Dolphin fork and launcher for **LEGO Star Wars: The Video Game**
(GameCube), built for solo and co-op speedruns. Both players run the game on their own computer,
inputs go peer to peer, and rollback keeps the two games frame-for-frame identical. There is no
8-frame buffer and no streaming: Auto delay starts at 2 frames.

**[Download the latest release](https://github.com/ellierocks767/podrace/releases/latest)** for
Windows (`.msi` installer or zip) or Linux x86-64. Bring your own USA GameCube disc (`GL5E4F`).

## Features

**Co-op the way runs need it**

- A fresh shared memory card in slot A for each run, so you can save in Dex's Diner as on a console.
- A synced reset (**R**): both games reset on the same frame, for episode-end skips.
- Optional player names above each character.

**Timing you can compare**

- Disc loading matches a Wii playing the GameCube disc, with Emulate Disc Speed left on, so
  emulator runs are neither faster nor slower to load than official hardware.
- Lower input latency than stock Dolphin. An earlier frame hook and a moved v-sync wait take a
  press to the frame that shows it from 32 ms to under 5 ms (emulated time, before input delay).

**Lobbies**

- Four-letter room codes, with no port forwarding for most home connections.
- The lobby checks that both players have the same disc, Gecko codes and co-op version before
  **I'm ready** turns on.
- Included Gecko codes: Baby Menu, Cutscene Pausing, Nocuts Noships 2.2 and Only Barrel (all off at
  first). You can import your Dolphin controller mappings and codes.
- The GameCube Controller Adapter is port 1 by default.

**Replays and solo**

- Every run saves as a compressed `.podrace` replay: controller inputs, not video, so a run is a
  small file that always plays back in sync.
- Replays split into attempts and chapters the way the Any% autosplitter does, with chapter and
  room golds and seeking inside the game window.
- **Play solo** runs on one machine with no added input delay, saved to Replays like a co-op run.
  A second player can join on the adapter's port 2.
- An optional in-game room timer.

**Updates**

- The launcher updates itself from GitHub releases. A launcher-only update is about 15 MB, and
  updating never touches your settings, codes or replays.

## Requirements

- **Game:** your own disc image of the USA GameCube release, `GL5E4F` (ISO, RVZ, WIA or CISO).
  Podrace never downloads or shares it.
- **Windows:** Windows 10 or later, x86-64.
- **Linux:** x86-64 with glibc 2.35 or newer (Ubuntu 22.04, Debian 12, SteamOS 3 and later).
- **Controller:** a GameCube controller on an adapter, or any controller or keyboard Dolphin
  supports.
- **Network:** most home connections link directly. See
  [connecting](Launcher/README.md#connecting) for strict NAT.

## Quick start

1. **Windows:** run the `.msi` (no administrator needed). **Linux:** unzip the release and start
   `podrace`.
2. Enter your name and choose your disc image.
3. One player clicks **Open a room** and sends the four-letter code. The other enters it and clicks
   **Join**.
4. Both click **I'm ready**. The host clicks **Start the run**.

The first start compiles the game's shaders, which takes about a minute. To run alone, click
**Start** under **Play solo** instead.

[Launcher/README.md](Launcher/README.md) is the full guide: input delay, saving, room servers,
Gecko codes, replays and every setting.

## Troubleshooting

- **Stuck on "Finding a path to your partner…"**: you're both behind strict NAT (CGNAT, some mobile
  and campus networks). Connect through [Tailscale](https://tailscale.com) or another VPN, or set a
  TURN relay under *Settings → Network*.
- **The lobby says you can't run together**: one of you is on an older release. Restart Podrace to
  update.
- **I'm ready stays off**: your discs or Gecko codes differ. The lobby shows which.
- **The game stutters on a long-distance link**: raise the input delay from Auto to a fixed number.
- **The run ends with a desync**: turn off any Gecko code that rewrites the game's code while it
  runs. Codes that set values, such as studs or unlocks, are safe.

Bugs and questions go in [issues](https://github.com/ellierocks767/podrace/issues).

## How it works

Podrace is built on [YG Dolphin](https://github.com/yougame-co/yg-dolphin) (Orca), YouGame's
rollback core for Brawl and Project+. At one point in every frame it snapshots the whole emulated
console. Each player's pad goes in at the controller hardware, and when a partner's input arrives
late, the emulator rewinds and re-runs the frames without drawing them. LSW1's drop-in co-op is
already two controllers on one console, so co-op needs only a disc profile with the game's frame
boundary.

- **The link** is direct UDP between the two emulators (ICE and STUN through libjuice), with IPv4
  and TURN fallbacks and a key both players derive.
- **The room server** only swaps room codes and connection details; it never carries game traffic.
  Podrace's own runs on Cloudflare, and you can host one on your computer, run `podrace-server`, or
  [deploy a free Worker](Launcher/cloudflare).
- **The launcher** (Rust, egui) runs the lobby and starts both emulators together, from the same
  frame on a blank card.

[LSW1.md](LSW1.md) covers the game profile, the latency work, saving, the synced reset and the
transport. [ORCA_ARCHITECTURE.md](ORCA_ARCHITECTURE.md) and [ORCA.md](ORCA.md) cover the rollback
core. Building from source is in [Launcher/README.md](Launcher/README.md#building).

## License

GPL-2.0-or-later, like Dolphin ([COPYING](COPYING), [LICENSES/](LICENSES)). Podrace is an
unofficial fan project, not affiliated with YouGame, the Dolphin project, TT Games, LucasArts, LEGO
or Nintendo. The launcher's lettering is [Podrace Menu](assets/fonts/README.md), based on the
game's menu font, whose letterforms belong to LEGO and Lucasfilm and are outside the GPL.
