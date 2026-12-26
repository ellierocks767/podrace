# Practice tools

The room timer, room retry, input display and hide scenes are mods in both versions of the game, with the
same ids: `room-timer`, `room-retry`, `input-display` and `hide-scenes`. The PC ones are in
`Launcher/pc/mods/` and the GameCube ones in `Launcher/gc/mods/`. Both follow the rules here. All are off
by default, and a replay lists the ones that were on.

They were going to be Gecko codes on GameCube. But all codes share 3,264 bytes, and the ones Podrace
comes with use 3,248 of them, so the GameCube game has mods of its own now.
[gc-modding.md](gc-modding.md) and [pc-modding.md](pc-modding.md) say how to make one.

## Room timer

- At the left, under Player 1's portrait and hearts: the level's time in gold. A level here is a whole
  chapter, like Negotiations, and not one of the game's numbered levels.
- At the right, under Player 2's portrait and hearts: the current room's time in the same gold, row and
  size, and below it, smaller and white, the time of the room before.
- All are `M:SS.mmm`, and the minutes run on past 59. They are there with or without the input display.
- It counts the game's steps, 60 a second. A load that stops the game takes no steps, so it isn't
  counted. A level that loads while you walk is, and so is a pause.
- `rooms.h` says where rooms begin. A split puts the current time in the lower line and starts over.
- The new time starts at 0 on the first frame where no level (`804093B0`) and no restart (`8040913C`)
  is asked for. So a retry compares with walking in. Where a room begins without a load, it starts at once.
- Asking for an outro or status level ends the chapter: split, then stop until a level of another
  chapter, or of this one again after a level outside it. So does an end scene; only the first of the two counts.
- Coming into a chapter any other way starts at 0 with nothing to split. Rooms can be reached again
  after the chapter changes.
- Restart in the pause menu (`8040913C` set while `80409158`, "fresh", is set) starts the time over and
  leaves the lower line. Losing a vehicle or an escort restarts the room too, with bits 0x70 of
  `8040915C` set, and there the time runs on. A normal door inside a level leaves "fresh" at 0 and
  changes nothing.
- The level's time starts at 0 on the same step as the first room's, and stops when an outro or status
  level is asked for. An end scene stops only the room's time.
- In between it counts every step, through splits, doors, deaths, lost vehicles and retries, including the
  steps where the room's time waits.
- Restart in the pause menu or a room retry before any door starts the level's time over with the room's.
  Once a door in the chapter has been passed, whether or not it splits, the level's time runs on.
- Once stopped, the level's time stays until the next chapter starts at 0 or the title clears it. Leaving a
  chapter unfinished for the diner hides it.
- In the diner, outros and status screens only the lower line and the stopped level's time show. The title
  clears everything.
- The game's hints at the bottom of the screen are hidden while it is on. Their state, time and sounds stay.
- It changes nothing in the game.

## Room retry

- Hold Tag and press Pause, either player, with Jump, Attack and Special up. The game doesn't pause.
- It works wherever the game would pause, in a level of a chapter that isn't a status screen or an outro.
  Never in the diner. Anywhere else, Tag and Pause does what it always did.
- You come back at the door you came in by. The room and the players are as they were then: pickups,
  minikits, studs, hearts, characters, the opening scene, the race's lap. So a retry can't farm anything.
- Some levels have more than one room. After a door inside a level you come back at that door, with the
  characters, hearts and weapons as they were there. What you broke or picked up earlier in the level is
  back too, so studs go back to what you had when the level loaded.
- If a player joined or left since, they stay in or out.
- It loads the level again. The game has a quicker restart, from its unused Confirm menu, but that keeps
  what a level only sets up as it loads: boss phases, laps, floors that fell. Loading keeps the game's
  own record of the room, so the mod notes that as the room first loads and puts it back.
- The game holds two levels at once, and would use the one it loaded ahead or an older copy of this
  one. The mod empties both first.
- A chapter that had ended starts again for the timer too.

## Input display

- One for each player who is in the game: Player 1's at the bottom left, Player 2's at the bottom right,
  in line with their hearts and portrait. It is drawn like the game's HUD, with no panel behind it.
- The stick sits in a ring in the player's colour, like the portrait's. Next to it are Start and then the
  other buttons, dim until held. Player 2's order from the edge is Player 1's mirrored, but the buttons
  keep the places they have on a controller.
- Both versions show the same A, B, X, Y, L, R and Start in the same places. GameCube draws A, B, X and Y with
  the game's own button prompts. PC has none, so its mod draws them to match. Players choose their own keys
  there, so a button stands for what it does: A is Jump, B is Attack, X is Special, Y is Tag, Start is Pause,
  and L and R are the previous and next character in Free Play. The game has no use for Z, so it isn't shown.
- A press is at full brightness on its first frame. Only its size moves after that: it pops, then settles.
  Letting go fades it out, so that a tap of one frame can be seen.
- It slides in with the portraits, and when a player joins.
- It shows what the game got that frame and changes nothing about how it plays.
- The game's hints at the bottom of the screen are hidden while it is on, as they cover the same place.

## Hide scenes

- Go To Scene in the developers' menu lists only levels to play. Cutscenes, which intros, outros and endings
  are too, and status screens are left out, by the game's own flags for a level (0x1000 and 0x4000).
- A chapter that has nothing else keeps its heading, with nothing under it to choose.
- It doesn't open the menu. On PC that takes Baby menu, and on GameCube the Baby Menu code.
- Only that list changes. The game still plays every scene and status screen, and Go To Level and Go To Door
  are as they were.
