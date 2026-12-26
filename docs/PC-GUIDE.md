# Playing the PC version

A short guide to playing the PC release of *LEGO Star Wars: The Video Game* with Podrace, alone or in
online co-op. [The README](../Launcher/README.md#pc-version) has the details behind each setting.

## You need

- **The Japanese 1.0 PC release**, already installed. Podrace only accepts that `LegoStarwars.exe`,
  because the other PC releases have SecuROM copy protection. It never downloads or shares the game.
- **Windows 10 or later**, or **Linux** with Wine. Wine 10.1 or newer and a Vulkan driver work best.
  [Packages for each distribution](../Launcher/README.md#requirements-by-distribution).
- For co-op, a partner with the same game and a Podrace version that runs the same co-op. The room says
  if yours don't match. Updating both fixes it.

You can play a Windows and a Linux PC together, but not the PC and GameCube versions.

**Only join people you trust.** The two PCs connect directly, so your partner can see your IP address. The
host's game also corrects the guest's when the two differ, so a host with a changed game could take over
your PC. Joining a stranger's room is like running a program they gave you.

## Set up

1. Get Podrace from the [releases page](https://github.com/ellierocks767/podrace/releases). On Windows
   run the `.msi`; on Linux unzip the `linux-x64` zip and start `podrace`.
2. Choose **PC** at the top of the sidebar and open **Play**. Click **Browse…** and choose the folder with
   `LegoStarwars.exe`.
3. Open **Controls** and pick a keyboard or controller for each player. **Set all in order** goes
   through every action.
4. Click **Start** under **Play solo** to check that the picture, sound and controls are right. On Linux the first
   start takes longer, while Podrace sets up its own Wine folder.

### Controls

| | Player 1 | Player 2 |
|---|---|---|
| Move | WASD | Arrow keys |
| Jump, confirm | J | Numpad 1 |
| Attack | K | Numpad 2 |
| Force | L | Numpad 3 |
| Tag | I | Numpad 5 |
| Pause | Esc | |
| Join | | F2, or Start on the second controller |

These are the defaults. Online, the host uses their Player 1 controls and the guest uses their Player 2
controls, so the guest should set up Player 2. The room shows which controls you'll play with.

| Controller | Windows | Linux |
|---|---|---|
| Xbox and other XInput | Works | Works |
| DualSense, DualShock 4 | Works by USB or Bluetooth | Works, through Wine |
| GameCube adapter (Wii U mode) | Needs the WinUSB driver, which **Controls** can install. Close Dolphin first. | Through gc2sdl |

If Steam Input or DS4Windows is running, a PlayStation controller can be listed twice. Pick either.

## Play online

1. One player clicks **Open a room** on **Play** and sends the four-letter code. The other
   enters it and clicks **Join**.
2. Both click **I'm ready**, then the host clicks **Start the run**. Leave the input delay on **Auto**.
3. **Windows asks about the firewall the first time.** Allow `LegoStarwars.exe`, or your partner can't
   reach you.
4. When the game reaches the diner, the guest presses Start to join.

Resolution, VSync and Windowed are under *Settings → Display*, and **Show ping** is in the room. They're each
player's own and don't have to match your partner's.

The run uses the **host's** saves and game options, and the host keeps the progress. Your solo saves
stay separate.

**Ctrl+Shift+R** in the game restarts it. Online, both games restart together.

### If you can't connect

The two PCs connect directly and there is no relay for the PC version, so a few networks can't reach
each other. The launcher says what seems to be wrong. Try these in order:

1. Allow `LegoStarwars.exe` through Windows Defender Firewall on both PCs, and turn off any VPN.
2. Install [Tailscale](https://tailscale.com) on both PCs and share the connection.
3. Try another network. Mobile hotspots, schools and workplaces are the usual problem.

## What's different from the original

Levels, cutscenes and gameplay are the original game's. Podrace changes how it runs:

- **The picture** is always 4:3 with black bars, never stretched, at a steady 60 fps.
- **Special effects** can be turned on with any graphics card, not only the original's list.
- **The control stick** gives the same speed in every direction. In the original, a full diagonal push
  on a round stick only walks.
- **Short taps count**, even ones shorter than a frame.
- **Starting is faster**, because the slow graphics card check is skipped.
- **Online only:** the opening movies are skipped, and level music and ambience are off. Cutscenes and
  sound effects still play.

## Mods

The **Mods** page lists the mods that come with Podrace, all off at first. Tick one to have it on in every
game. **Baby menu**, the developers' debug menu, is there for practice. **Nametags** puts each player's name over
their character, and you can have it on without the other player.

Four are for practice. **Room timer** times each room, **Input display** shows what each player presses,
**Room retry** starts the room again when you hold Tag and press Pause, and **Hide scenes** leaves cutscenes and
status screens out of Baby menu's Go To Scene list.

- **Changes the game:** in a room the host picks these for both of you. You both need the same build of
  each, and the room names one that doesn't match.
- **Looks only:** each player picks their own.

**Add a mod** takes a mod's `.zip` file that you [made](pc-modding.md) or got from another player. Mods that you add
aren't checked by anyone at Podrace, and one with code could do harm to your PC, so only add files from people you
trust. In a room you both need the same file of a mod that changes the game.

A mod that doesn't fit your game stops it from starting, and the launcher names it. Replays list the mods
that were on, for both players, and **Watch** turns on the same ones.

## Replays

Co-op runs are saved to **Replays**. Turn on **Save solo runs** to save solo ones too. **Watch** plays a
run back and says whether its inputs alone reproduce it:

- **Verified:** they do, from start to end.
- **Played with corrections:** it differed somewhere and was put right. Fine for watching.
- **Failed:** it differed and couldn't go on.

**Watch with corrections…** also uses the game states saved in a file you got from someone else, or from
an older Podrace. A file made to do harm could take over your PC that way, so only use it if you trust
whoever made it.

## If something goes wrong

- **It feels slow to respond:** turn **VSync** off. The picture may tear.
- **It stutters on a 75, 144 or 165 Hz screen:** set **Refresh rate** to 60 Hz, or to 120 or 240 Hz if
  your screen has it. The game runs at 60 fps, which doesn't divide evenly into the others. With G-Sync or
  FreeSync, leave it on **Automatic**.
- **Solo ends at once with `code 1` on Windows:** `LegoStarwars.exe` may be set to run as administrator.
  Turn that off in its *Properties → Compatibility*.
- **The game froze:** wait 10 seconds before closing it, so the log can say where.
- **`REPAIRED` shows on screen:** the two games differed and the guest's was corrected. You can play on,
  but please report it.
- **`DESYNC` shows on screen:** the games no longer match. Stop and restart the run.

To report a problem, use *Settings → Help and logs → Export logs…* **before** starting many more runs, and
have your partner do the same. Attach both zips to an
[issue](https://github.com/ellierocks767/podrace/issues) with what happened and roughly when.
[What the zip contains](TROUBLESHOOTING.md#reporting-a-bad-run), which includes your player name.
