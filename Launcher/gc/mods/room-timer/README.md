Times each room in minutes, seconds and milliseconds. The current room is gold on the right, with
the previous split above it. A retry starts the current time over and keeps the previous split.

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

## Checked

Compiled for PowerPC 750 with Clang.
