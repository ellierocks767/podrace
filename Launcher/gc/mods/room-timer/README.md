Times each room in minutes, seconds and milliseconds. The current room is gold on the right, with
the previous split above it. A retry starts the current time over and keeps the previous split.

While the game shows a hint at the bottom of the screen, the times move up along with input-display.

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
| `lbl_80407F5C` | `0x80407f5c` | confirmed | The picture being drawn will be kept as the still behind the pause menu. `fn_80037170` sets it as a pause starts, and `fn_80036858` copies the picture and clears it. |
| `lbl_80409570` | `0x80409570` | confirmed | The hint being shown at the bottom of the screen, or null. `fn_800D88B8` clears it once it has faded out. |

## Checked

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
- Above the podrace's own hint and a three-line one, with input-display. The two together stay clear of it.

Not run on a GameCube, or through a whole story.
