# Nametags

Each player's name over their character, as in Podrace's GameCube version. It shows in rooms, in local co-op as
P1 and P2, and in replays with the names of those who played. The names hide with the game's own panel and under
menus, fade at the edges of the picture and over the hearts and studs, and stack when they meet. When a player's
portrait floats over their character, the name goes over that.

It changes nothing in the game, so each player chooses it alone.

Ported from [`nametags.c`](../../../../Tools/podrace/lsw1-nametags/nametags.c), whose comments and behaviour it keeps.
The game's own text functions take the place of that mod's drawing.

## Evidence

Confidence is lsw1-decomp's for its match with the GameCube version. "Read" means the decomp has no
match there, so the code was read in the PC version.

| Function or data | PC | Confidence | What it does |
| --- | --- | --- | --- |
| Players | `0x78b294` | read | Player 1's object, then Player 2's, whether they have joined or not, or null. Used here: position `+0x68`, character `+0x64`, joined bit 0x80 of `+0x204`, the place of the floating portrait `+0x8c` / `+0x194` (0.1 higher) / `+0x94`, more state `+0xed8` with the portrait's seconds left at `+0x6f4`. |
| Height of a character | `0x401811` | read | How the camera aims at a character (`fn_800ACAF8`): the extents at the object's `+0x1000` and `+0x1004`, times the scale at the character's `+0x54`. |
| Clip matrix | `0x79cbd8` | read | Sixteen floats that take a place in the world to the picture, for row vectors. The game projects its floating messages with it. |
| Floating messages | `0x3291400` | read | 64 of `0x9c` bytes: projected place `+0x48`, scale `+0x60`, kind `+0x7c` (0x87 for portraits), id `+0x86` (0xc9 for Player 1, 0xc8 for Player 2), in use `+0x8b`, behind the camera `+0x8e`. |
| `fn_800D5EC8` | `0x47df80` | read | Projects those messages. The panel's function `0x480760` (`fn_800D8038`) calls it first, so in `draw` they belong to this picture. |
| Level | `0x7731fc` | read | The level, or null. Its info is at `+0x1a8`, with flags at that `+4`: 0x2 when the level has the panel. The portraits are handles of `0x10` bytes from `+0x76c`: scene, then special. |
| Drawing of a portrait | `0x4bd2a0` | read | Draws the model that the special (`+0x40`, then a short at `+0x40`) picks from the scene's list at `+0x14`. The top of a model's bounds is at `+0x2c`. The GameCube version takes it from a display, which the PC version doesn't draw (`0x51e5b0` is empty). |
| Half height of the picture | `0x3293b20` | read | In the units the portraits are drawn in. Set at `0x47f730`. |
| Panel fade | `0x7732d0` | read | -0.1 while the panel shows. |
| Panel slide | `0x79a748` | read | From 0 to 1 as the hearts slide in. The game takes a sine of it. |
| Menu depth | `0x77b248` | read | The menu that is open, as a place in the stack of menus. |
| Menu ids | `0x33397b4` | read | `+0x14` of the first of the stack's entries, `0xe0` bytes each. -1 for none. |
| Time of a step | `0x32956a4` | read | Seconds. |

## Checked

In a two-player run through the diner, *Negotiations* and the start of *Invasion of Naboo*, compared with pictures of
the GameCube version:

- The projected places and bubble scales match the ones the game works out for its own messages, to 5 digits.
- A line of the font at size 1 measures 64.3 of the screen's 480, and the widths match the game's own measuring.
- The names stack, fade over the hearts, stay put while the portrait blinks, and hide under the pause menu.
- They show the same in a replay, also after skipping ahead in it.
