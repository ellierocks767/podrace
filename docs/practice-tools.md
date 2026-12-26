# Practice tools

The room timer, room retry and input display exist twice: as PC mods in `Launcher/pc/mods/`
(`room-timer`, `room-retry`, `input-display`) and as GameCube codes built from
`Tools/podrace/lsw1-codes/`. Both follow the rules here. All are off by default.

## No mod framework for GameCube

GameCube codes don't need one. The launcher already lists and checks codes, and each room uses one
set for both players. Codes written in C reach the game's functions, its text and its pads. What the
PC framework adds, such as memory that follows a rollback, comes for free there: a code and its state
live in the console's memory, which every rollback restores. The one real limit is size. All enabled
codes share 3,264 bytes, so the build reports how much the bundled ones use together.

To port a tool, keep its rules in a header both can include, like
[`rooms.h`](../Launcher/pc/mods/room-timer/rooms.h), and write the drawing and addresses twice.

## Room timer

- Bottom right: the current room's time, and above it, smaller, the time of the room before.
  `M:SS.mmm`, at 60 frames a second.
- `rooms.h` says where rooms begin. A split puts the current time in the upper line and starts over.
- The new time starts at 0 on the first frame where no level (`804093B0`) and no restart (`8040913C`)
  is asked for. So the load into a room isn't counted, and a retry compares with walking in. Where a
  room begins without a load, it starts at once. Loads that don't begin a room do count.
- Asking for an outro or status level ends the chapter: split, then stop until a level of another
  chapter, or of this one again after a level outside it. So does an end scene; only the first of the two counts.
- Coming into a chapter any other way starts at 0 with nothing to split. Rooms can be reached again
  after the chapter changes.
- A whole restart of the room (`8040913C` set while `80409158`, "fresh", is set) starts the time over and
  leaves the upper line. A normal door inside a level leaves "fresh" at 0 and changes nothing.
- In the diner, outros and status screens only the upper line shows. The title clears everything.
- It changes nothing in the game.

## Room retry

- Hold Tag and press Pause, either player, with Jump, Attack and Special up. The game doesn't pause.
- Works when the game would let you pause (`fn_8009F0B8`), in a level of a chapter that isn't a status
  screen or outro. Never in the diner.
- It's the game's own restart, from its unused Confirm menu: work out the start positions
  (`fn_800C8E38(level)`), ask for the restart (`fn_800B9D2C(8040AFF4)`), set "fresh" (`80409158` = 1) and
  the whole-reset bit (`8040915C |= 1`). That menu also clears the door passed last. This doesn't, so you come back at the
  door you came in by. No files load again.
- Studs go back to what they were when the room began, so retrying can't farm them.

## Input display

- Bottom left: a row for Player 1, and one above it for Player 2 while that player is in the game.
- It shows the direction and the game's five buttons (GameCube: the pad's buttons), bright while held.
- It shows what the game got that frame and changes nothing.
