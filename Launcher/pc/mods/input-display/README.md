Shows each player's stick and buttons in the bottom corners, under the portraits: the game's own portrait ring with
a stick cap in it, a plain grey Start, and A, B, X, Y, L and R as on a GameCube controller. It looks like the GameCube
mod of the same name. PC players choose their own keys, so each button stands for what it does on GameCube:

| Shown | Does |
| --- | --- |
| A, large and green | Jump |
| B, red | Attack |
| X, grey | Special |
| Y, grey | Tag |
| The plain grey circle (Start) | Pause |
| L | Previous character in Free Play |
| R | Next character in Free Play |

The PC game has no pictures of buttons. The mod draws its own from shapes, lit from the upper left with a dark
outline like the game's art. Nothing in them comes from the GameCube game.

A button is at its brightest on the first step it is held, and pops in size. It fades back over 8 steps after it is
let go, so a tap of a single step can be seen. Each player's display slides in and out as they join and leave, and
with the portraits when the game puts those away. The game's hints, which cover the same place, aren't drawn while this
is on. They keep their time, state and sounds. It shows what the game got in the step on screen, so it matches in
replays and for the other player in a room too.

It changes nothing in the game, so each player chooses it alone. The drawings go in parts of the texture that holds
the game's font which none of its characters use, from the code in `mod.c`. That is outside the memory that Podrace
keeps for each step, and drawing them there again changes nothing. If the sheet isn't the one that the Japanese 1.0
game loads, the mod leaves it alone.

## Evidence

Confidence is lsw1-decomp's for its match with the GameCube version. "Read" means the decomp has no match there, so the
code was read in the PC version.

| Function or data | PC | Confidence | What it does |
| --- | --- | --- | --- |
| Players | `0x78b294` | read | Player 1's object, then Player 2's, or null. Bit 0x80 of `+0x204` is set while the player is in the game. |
| Cutscene | `0x32a02e8` | confirmed | 1 while a cutscene holds up the game (`lbl_8040AFAC`). |
| Fade | `0x7732d0` | confirmed | Screen fade, -0.1 when at rest (`lbl_80408F00`). Checked by `0x47fe40` (`fn_800D756C`) before drawing the HUD. |
| HUD slide | `0x79a748` | read | 0 to 1 as the top HUD slides in (`0x47fe40`, mapped through a quarter sine). Driven by `0x47e3d0` (`fn_800D64B0`), which lowers it to 0 during fades, cutscenes and in-level HUD-hidden scenes (`0x79a050`, `lbl_80409118`). |
| Font | `0x2ee6304` | read | The font that the game writes with, whose material is at `+0x40`. The number of a material's texture is the short at `+0x78`. |
| Textures | `0x32ee194` | read | The Direct3D 9 texture of each number, 48 bytes apart (`0x51a32f`). The font's is 1024 by 1024, A4R4G4B4. No character in `JAP_LEGO_FONT_01.QFN` reaches x 706 to 847 of y 0 to 47, or y 1008 to 1023, and both are empty. |
| Draw a picture | `0x4f6920` | read | Queues a part of a material's texture: x, y, width and height in sixteenths of 640 by 224, the corners in the texture, a colour with 128 as full and red lowest, and the material. The pause backdrop is drawn with it (`0x455a40`). |
| Draw bottom hint | `0x480b31`, `0x4803c0` | read | `0x480760` (`fn_800D8038`) calls `0x4803c0` (`fn_800D8B70`, 0 args, pure draw with no global writes) at `0x480b31` to render the active in-level/diner hint text and icon. Skipping only this call hides bottom hints while leaving hint state (`0x79a770`), timers (`0x3293b18`, `0x79a778`), seen flags (`0x329c328`), sounds (`0x47f930`/`0x47fa80`), status-screen hints (`0x490a72`), pause menus, joining prompts and minikit text untouched. |
| Level | `0x7731fc` | confirmed | Current level struct (`lbl_80409410`), or null. Level info sits at `+0x1a8` with flags at `+4` (`0x47fe40` draws the HUD only when `(flags & 0x4002) == 2`). HUD icon handles of 16 bytes sit from `+0x76c`: index 200 is `icon_back_green` and 201 is `icon_back_blue` (`0x76b788`, `0x76b790`). |
| Icon handle valid | `0x4bd2f0` | read | Returns 1 when a HUD icon handle has a special (`+4`) or display (`+8`) loaded (`fn_800130F4`). |
| HUD half extents | `0x32913e0`, `0x3293b20` | read | Half width and half height in the units HUD icons are drawn in (`0x47d5c0`). |
| Camera view matrix | `0x338f7e0` | read | Matrix returned by `0x4b19e0` (`NuCameraGetViewMtx`), used by `0x47d5c0`. |
| Matrix multiply | `0x4965f0` | read | Multiplies two 4x4 matrices (`fn_8000D134`, `out = a * b`). |
| Draw HUD icon | `0x4b6040` | read | Draws a HUD icon handle with a transform matrix and alpha (`fn_800272A0`, called at `0x47d6ba`). |

## Checked

Checked on the stock Japanese 1.0 PC game on Wine (`--no-sound`, hidden desktop), mostly in Player 2's game only, so that
a difference between the two games would show:

- Beside pictures of the GameCube mod, at rest and held: the same places, and A and B are 26 and 17.5 wide at rest and
  31.5 and 21.5 held in both, in the same colours.
- Scripted presses of every button and direction, with Player 1 on L and Player 2 on R: each lit while held and faded
  once let go. A, B, X and Y were at full brightness in the picture of their first step.
- Bright and dark rooms (2 and 8), at 640 by 480 and 1280 by 960, and with the pause menu open, which it doesn't touch.
- With the Direct3D device lost every 700 frames: the drawings came back.
- One player, in a replay of a solo run: only Player 1's is there.
- Hints, on the same frames of Mos Espa Podrace (room 27, frames 3400 and 3700, `--synctest 4`): the stock game shows its
  hint, and there is none with this mod alone or with `room-timer` too.
- `python3 modkit.py test input-display room-timer --rooms 2,27,45` (Player 2 only): passed all 3 runs with 0 differences.
