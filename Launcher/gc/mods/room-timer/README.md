Times the level and each room in minutes, seconds and milliseconds. The level is on the left in gold, under
Player 1's portrait and hearts. The current room is in line with it on the right, under Player 2's, with
the previous split below it, smaller and white. A retry starts the room's time over and keeps the previous
split.

The level's time runs from the first room until the outro or status screen starts, through every room,
door, death and retry. Only a restart before the first door starts it over. Then it stays up until the next
level or the title.

The game's hints at the bottom of the screen are hidden while this mod is on. The line on the save screen
after a chapter still shows.

The timer counts game steps at 60 per second. Pauses and walking while the next level streams count.
Loading screens have no steps. The first two crossings of `door_B` split the podrace into laps.
[rooms.h](rooms.h) lists the room boundaries from the GameCube autosplitter.
[Practice tools](../../../../docs/practice-tools.md) describes the split rules.

## Evidence

| Function or data | GameCube | Confidence | What it does |
| --- | --- | --- | --- |
| `lbl_804093AC`, `lbl_804093B0` | `0x804093ac`, `0x804093b0` | confirmed | Current level and requested level, or -1 for no request. `Menu_FullReset` copies the request into the current level at `0x800a1724`. |
| `lbl_8040913C` | `0x8040913c` | confirmed | Requested restart within a level, or -1 for none. |
| `lbl_801DC964` | `0x801dc964` | confirmed | Last door name, a string of up to 64 bytes, also read by the autosplitter. |
| `lbl_8040AFAC`, `lbl_8040AFB0` | `0x8040afac`, `0x8040afb0` | confirmed | Playing flag and most recent scene. The scene points at a header at `+8`. Its signed short at `+4` is the music track, -1 for none. See `fn_8011D6A4` and `fn_8006CF50`. |
| `lbl_80409158`, `lbl_8040915C` | `0x80409158`, `0x8040915c` | confirmed | Whether a restart resets the whole room, and what it resets. The pause menu's Restart sets 1 and bit 1 at `0x800b30e0`. A lost vehicle or escort sets 1 and `0x77` at `0x800d363c`. |
| `Menu_FullReset` call to `fn_8009E620` | `0x800a1618`, `0x8009e620` | confirmed | Runs once as each level load or restart begins, before the door, requested level and restart are cleared. A load of the level already loaded is a retry, as doors within a level ask for a restart. |
| `fn_800D8B70` | `0x800d8b70` | confirmed | Draws the hint at the bottom of the screen, if there is one. It changes nothing that the game reads elsewhere: `fn_800D88B8` keeps the hint's time and fade, and `fn_800D875C` starts it and marks it as shown. |
| `fn_800D8038` after its call to `fn_800D8B70` | `0x800d85c8` | confirmed | Where the function returns to when the HUD draws the hint. The only other caller, at `0x800dd088`, writes line `0x2aa` on the save screen after a chapter. |
| `lbl_80407F5C` | `0x80407f5c` | confirmed | The picture being drawn will be kept as the still behind the pause menu. `fn_80037170` sets it as a pause starts, and `fn_80036858` copies the picture and clears it. |

## Checked

The level's time, compared with the loader's count of game steps:

- Negotiations through the hangar to its outro: 965 steps, the same as the count.
- Pause menu restart and room-retry in the first room: both times start over. In the hangar only the
  room's does, and the level's ends at 1263 and 1556 steps, the same as the count.
- A lost vehicle's restart, in the first room and in a later one, changes neither time.
- The end scenes of levels 49, 114 and 120 stop the room's time. The level's runs on to the status screen,
  the same as the count.
- It stays as it was through the status screen and the diner, starts at 0 in the next level, and the title
  clears it. Leaving for the diner without finishing hides it.
- A New Hope, from level 120 through a door that doesn't split to 121: there both restarts start only the
  room's time over. In 120, before the door, they start both over, also the second time in a row.
- Clear of the HUD at native resolution in levels 2, 27, 40, 49, 76, 81 and 120, with one player and
  with two, and as wide as 600 minutes. A minikit being picked up wasn't seen.
- Two linked players with all three practice mods, Nocuts Noships, Fast loads and nametags: 4,000 frames, 66
  matching checksums and identical screenshots from both sides.

The rooms' times:

Run in Podrace's headless emulator on the USA disc, silent, reading the timer's memory every frame. Most
rooms were started and ended by writing the game's own door, level, restart or scene request. Each split
was compared with the loader's count of game steps, and none was a step over or under.

- Negotiations to the hangar, by a slow fade and by an instant one: both split at 370 steps. Loading the
  hangar again starts the time over and keeps the previous split.
- Every kind of chapter ending, asked for inside a step: 4 to 5, 4 to 6, 11 to 12, 20 to 21, 29 to 30,
  41 to 42, 49 to 50, 58 to 59, 73 to 74, 81 to 82 and 94 to 95. With Nocuts Noships each splits at the
  same step, by a slow or an instant fade, except 81. There Nocuts Noships skips the opening scene by
  restarting the room, which takes two steps fewer.
- The end scenes of levels 49, 114 and 120, started by the game's scene request: 427, 423 and 396 steps,
  the same with and without Nocuts Noships.
- Podrace laps through `door_B` over instant loads and within a level. A third crossing doesn't split.
- `door_main_hanger_out1` in level 92 doesn't split, and level 93 then does.
- A restart with the pause menu's flags starts the time over. One with a lost vehicle's flags doesn't.
  The flags were written, as the levels tried don't offer Restart in their menu.
- Quitting to the diner through the pause menu from a room entered by `door_into_ruins2` doesn't split.
- Pauses count, and room-retry starts the time over and keeps the previous split.
- The mod alone, and with the other practice mods, Nocuts Noships and Fast loads.
- Two linked players at about 130 ms round trip with all three practice mods, Nocuts Noships, Fast loads
  and nametags, including a retry by Player 2: 4,400 frames, 73 matching checksums and identical
  screenshots from both sides.
- Clear of the rest of the HUD, including the podrace's laps and the bosses, in levels 27, 40, 49, 76, 81
  and 120.
- The podrace's hint at the start (level 27) with this mod, with input-display and with both: hidden each
  time. The hint, its time, its fade, its wait to show again and its shown mark were read on every frame,
  and match a run without mods. A forced hint of three lines is hidden too, and still shows when asked for
  from any other place in the game. The save screen itself wasn't seen.

Not run on a GameCube, or through a whole story.
