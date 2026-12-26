# Troubleshooting Podrace

This page covers what the launcher's messages mean, what to try for each, and what to send when
you report a bad run. For first steps with Podrace, see the [player guide](../Launcher/README.md).

## Before anything else

- **Both players should be on the latest release.** Restart Podrace and it updates itself. If you
turned on **Beta releases** under *Settings → Updates*, your partner may need betas on too.
- **Try a solo run.** If **Play solo** stutters too, the cause is this computer's settings rather
than the link. See the [performance guide](../Readme.md#performance-and-input-latency).
- **Turn on connection stats.** *Settings → On screen → Connection stats → Ping, delay and rollbacks*
shows the round trip, the path (direct or TURN), input delay and rollbacks per second in the
top left of the game.

## Reporting a bad run

After a run goes wrong, open *Settings → Help and logs → Export logs…*. It saves one
zip. Attach it to an [issue](https://github.com/ellierocks767/podrace/issues) with a line about
what happened and roughly when. If you can, have your partner export theirs too: each side's log
only shows its own half of the link.

The zip contains:

| File | What it holds |
|---|---|
| `about.txt` | The Podrace version, your OS, the emulator's path and the emulator's data folder. |
| `settings.json` | Your launcher settings. A TURN user and password are replaced by `(set, not exported)`. |
| `launcher.txt` | The launcher's own messages from this session, as shown under the lobby. |
| `Logs/` | The emulator's logs (`podrace-run.log`, `podrace-solo.log`, `podrace-replay.log`) and, if present, the PC game's logs (`pc-game.log`, `pc-run.log`, `pc-replay.log`), those of up to ten earlier runs of each (`pc-game.N.log`) and any small minidumps from a crash or freeze (`.dmp`). A log over 8 MB keeps its last 8 MB, since the end of a run explains how it ended. |
| `Config/Dolphin.ini`, `Config/GFX.ini` | The emulator options the run used. No other config files are included, because some hold logins. |

The zip does not include your disc image, your replays, your Gecko codes, the files of mods you added or your memory cards.
Your player name is in `settings.json` and in the logs.

### Reading a run log

Lines starting with `Link` in `podrace-run.log` describe the connection:

- `Link: match … as port N with …, input delay N` when the run starts.
- `Link: up, …` each time the link connects, with the path it took; `Link: lost; rebuilding`
when it drops.
- `Link at frame N: …` every 30 seconds, and `Link at the end: …` when the run ends. These lines
give the counts each way: packets this game sent and how many the other game got, packets
the other game sent and how many arrived here, recent loss each way, and how many times the
link was rebuilt. Loss in only one direction usually points at one player's upload or Wi-Fi.
- `Link: frame N: … rollbacks, … re-run frames, deepest …, … stalls, …` with rollback totals.
- `Link: match ended at frame N (reason): …` with the reason the run ended.

**Debug logs** under *Settings → Advanced* writes much more from the next game on. Turn it on only
when an issue asks for it, and turn it off for runs.

## Messages in the launcher

### Connecting and rooms

**Reaching the room server…** stays up, or **Couldn't reach the room server at …**

The launcher can't reach the room server. Check your internet connection. If you entered a
room server under *Settings → Network → Room server*, check the address, or clear it to use
Podrace's own server.

**There is no room ABCD. Check the code with the host.**

The code is wrong, or the host left and the room closed. Room codes are four letters. Both
players must use the same room server: a room on Podrace's server doesn't exist on a community
server.

**Room ABCD is full.**

A room holds two players. If a player dropped out of a run, the room server holds their seat
for two minutes so that player can get back in. See [Mid-run drops](#mid-run-drops).

**This room server speaks protocol N, your launcher M: update Podrace.**

The launcher and the room server are different generations. Restart Podrace to update it. If
you run your own room server, update it too: see [Self-hosting](SELF-HOSTING.md#updating).

**Your partner needs a newer version of Podrace** or the lobby says you can't run together

The two copies run different co-op versions. Both players restart Podrace to update. With
betas on for only one player, the beta player turns **Beta releases** off and waits for the
next stable release, or the other player turns betas on.

**Finding a path to your partner…** stays up

The room works, but the two games can't reach each other directly. This happens when both
players are behind strict NAT (CGNAT, some mobile, campus and office networks). Connect through
[Tailscale](https://tailscale.com) or another VPN. For the GameCube version you can also set a TURN
relay under *Settings → Advanced*; the PC version has no relay. See
[connecting](../Launcher/README.md#when-the-direct-link-wont-connect).

**Connecting… No link yet** in a PC room

The launcher says what seems to be in the way. On Windows, check that Windows Defender Firewall allows
`LegoStarwars.exe` on both PCs. The
[PC guide](PC-GUIDE.md#if-you-cant-connect) lists what to try next.

**I'm ready** stays off

Your partner hasn't joined yet, or the lobby shows a compatibility message. Close **Podrace
Dolphin** if you opened it from *Settings → Advanced*.

**The host closed the room.**

The host left. Open a new room.

### Mid-run drops

A run doesn't depend on the room server once it starts: the two games talk to each other
directly. The launcher keeps trying to get back into the room in the background.

**Lost the room server; reconnecting. The run carries on over its own link.**

Your connection to the room server dropped. Keep playing. The launcher retries for up to two
minutes and says **Back in the room.** when it gets in.

**Couldn't get back into the room. The run carries on; you'll leave the room when it ends.**

The launcher stopped trying. Finish the run; you go back to the Play page afterwards and can
open a new room.

**The room server no longer holds your seat.**

You were away for more than two minutes, so the room server gave your seat up. Open or join a
new room after the run.

**(name) lost the room server; the run carries on over the link.** / **(name) is back in the room.**

The same thing from your side, for your partner.

**Lost the link, reconnecting…** in the launcher, or **Reconnecting to (name)…** in the game

The link between the two games dropped and is rebuilding. The game waits for your partner
rather than running ahead. Most drops recover within a few seconds. The game shows
**Waiting for (name)…** first and switches to **Reconnecting to (name)…** after five seconds.

### How a GameCube run ended

When a run ends on its own, the launcher shows **Run over: (reason). Log: (path)**. The log
path is the run's `podrace-run.log`.

**the other player stopped answering**

Nothing arrived from the other game for a minute. Their game or computer closed, or their
connection went down for longer than a short drop. Start a new run.

**the other player's game didn't start**

The other game sent no input within a minute of the start. It may have failed to start or is still
compiling shaders after an update. Check that both players can start a solo run.

**Desync at frame N: … here, … there**

The two games stopped matching, so the run ends rather than carrying on as two different
games. Desyncs haven't been seen in normal play. The usual cause is a Gecko code that rewrites
the game's code while it runs, or a mod you added. Try the run with custom Gecko codes and added mods
off. If it still happens, export logs from both sides and open an issue.

**the emulator couldn't start the mods**

A mod that is on can't run, so the game didn't start. On the computer where it happened, the message goes on to say
which mod and why. Turn that mod off on the **Mods** page, or get its file again. For a mod that comes with Podrace,
update or reinstall Podrace.

**the emulator stopped (code N)** or **the emulator crashed**

The game's emulator closed unexpectedly on this computer. Export logs and open an issue.

**the game was closed**

Someone closed the game window. That ends the run for both players.

### How a PC run ended

The launcher shows **Run over: (reason). Log: (path)** too. The log is `pc-run.log`.

**couldn't connect. …**

The games never reached each other within two minutes. The rest of the message says what seems to be in
the way: a partner whose game didn't start, a firewall or VPN, or a network that blocks direct
connections. See the [PC guide](PC-GUIDE.md#if-you-cant-connect).

**the other player stopped answering**

Nothing arrived from the other game for 30 seconds.

**`REPAIRED`** or **`DESYNC`** in the corner of the game

These don't end the run. `REPAIRED` means the two games differed and the guest's was corrected: play on,
and please report it. `DESYNC` means they no longer match, so stop and start the run again.

**The PC game ended unexpectedly (code 1)** right after starting

Open the log it names. If it says `LegoStarwars.exe is set to run as administrator`, turn that off in
the file's *Properties → Compatibility*.

### Solo runs and replays

**The emulator isn't beside Podrace.**

The emulator is missing from Podrace's folder. Reinstall, or extract the whole zip again.
If you keep the emulator elsewhere, set it under *Settings → Advanced*.

**The replay stopped: it no longer matches the run (Desync at frame …)**

If it stops about a second in, it was recorded with an older Podrace. GameCube replays from 0.7.0 only
play in 0.7.0, because the game's data changed since. The files aren't damaged:
[that version](https://github.com/ellierocks767/podrace/releases/tag/podrace-v0.7.0) still plays them.
Take its zip, not the installer, and extract it into its own folder. It updates itself when you close
it, so keep the zip and extract it again next time.

Otherwise it was recorded with a different disc revision or with codes that rewrite the game. Use the
same disc image as the recording.

**Failed** after watching someone else's PC replay, or one Podrace has no record of making

**Watch** doesn't use the game states in a file Podrace doesn't know is yours, so it can't put a
difference right. That includes your own runs from an older beta, and ones you finished after closing
Podrace.
**Watch with corrections…** does. Only use it if you trust whoever made the file, because a file made to
do harm could take over your PC that way.

**Leave the room to watch a replay.**

Replays can't play while you're in a room. Leave the room first.

## PC version on Linux

For distribution package lists and first-time setup, see
[Playing the PC version on Linux](../Launcher/README.md#playing-the-pc-version-on-linux).

**Wine isn't installed** or **`PODRACE_WINE` couldn't be run**

Podrace runs the 32-bit PC game through Wine on Linux. Install Wine for your distribution (with
32-bit support where packaged separately, such as `wine32` on Debian and Ubuntu), or set
`PODRACE_WINE` to a Wine binary (such as the `files/bin/wine` of Proton 11.0 or Proton - Experimental on
SteamOS and Fedora Atomic). Click **Check
again** on **Play** once installed.

**Podrace's Wine prefix holds the game**

Podrace manages `~/.local/share/podrace/pc-wine` itself and refuses to use a prefix that contains
the game install. Unset `PODRACE_WINEPREFIX`, or point it at an empty directory outside your game
folder.

**Wine couldn't set up the PC game** or **Wine took too long to set up the PC game**

Open the log the message names for Wine's error output: `pc-game.log`, `pc-run.log` or, from the
**Controls** page, `pc-wineboot.log`, in `~/.local/share/podrace`. The cause is often a missing 32-bit
Wine package or a damaged prefix. Deleting `~/.local/share/podrace/pc-wine` lets
Podrace recreate the prefix on the next start without touching your saves, settings or replays.

**Game runs slowly or falls back to Wine's built-in Direct3D**

Open `pc-game.log` or `pc-run.log` and look for `Podrace PC: DXVK check failed, using system
Direct3D` or `Podrace PC: renderer system Direct3D`. DXVK 3.2.1 needs Wine 10.1+ and a matching
Vulkan loader and hardware GPU driver (32-bit Vulkan packages for classic multi-arch Wine; 64-bit
Vulkan packages for pure WoW64 Wine such as Arch's `wine`). If a Vulkan driver causes crashes, set
`PODRACE_PC_DXVK=0` to force Wine's built-in Direct3D.

**Controller doesn't show up, or shows up twice**

- Click **Look for controllers** on **Controls** if Podrace hasn't set up its Wine prefix yet.
- For **DualSense / DualShock 4**, Wine uses raw `/dev/hidraw*` access when your user has
  permission (install `steam-devices` or matching udev rules), and otherwise relies on SDL2 XInput
  mapping. If Steam Input is also active, one pad can appear once as an Xbox controller and once as
  a PlayStation controller: pick either.
- For a **GameCube adapter** in Wii U mode, Wine's `wineusb.sys` is disabled by default. Run
  `gc2sdl` so it appears as an Xbox controller.

**Exporting PC logs on Linux**

Open *Settings → Help and logs → Export logs…*. The zip includes `pc-game.log`,
`pc-run.log`, `pc-replay.log` and up to ten earlier runs of each from `~/.local/share/podrace`.
