Shows each player's stick and buttons in the bottom corners, matching the game's HUD: the game's own blue/green
portrait ring with a shaded concave stick cap in a recessed well, Pause beside it, and smooth glossy round action
buttons with a large Jump (`J`) and Attack (`A`), Tag (`T`) and Special (`S`) around it. Player 2's mirrors Player 1's
on the bottom right, leaving room above it for the room timer. Each player's cluster shows only while that player is in
the game (or Player 1's when neither is in a level), and both hide during cutscenes. It shows what the game got in the
step on screen, so it matches in replays and for the other player in a room too.

It changes nothing in the game, so each player chooses it alone.

## Evidence

Confidence is lsw1-decomp's for its match with the GameCube version. "Read" means the decomp has no match there, so the
code was read in the PC version.

| Function or data | PC | Confidence | What it does |
| --- | --- | --- | --- |
| Players | `0x78b294` | read | Player 1's object, then Player 2's, or null. Bit 0x80 of `+0x204` is set while the player is in the game. |
| Cutscene | `0x32a02e8` | confirmed | 1 while a cutscene holds up the game (`lbl_8040AFAC`). |
| Level | `0x7731fc` | confirmed | Current level struct (`lbl_80409410`), or null. HUD icon handles of 16 bytes sit from `+0x76c`: index 200 is `icon_back_green` and 201 is `icon_back_blue` (`0x76b788`, `0x76b790`). |
| Icon handle valid | `0x4bd2f0` | read | Returns 1 when a HUD icon handle has a special (`+4`) or display (`+8`) loaded (`fn_800130F4`). |
| HUD half extents | `0x32913e0`, `0x3293b20` | read | Half width and half height in the units HUD icons are drawn in (`0x47d5c0`). |
| Camera view matrix | `0x338f7e0` | read | Matrix returned by `0x4b19e0` (`NuCameraGetViewMtx`), used by `0x47d5c0`. |
| Matrix multiply | `0x4965f0` | read | Multiplies two 4x4 matrices (`fn_8000D134`, `out = a * b`). |
| Draw HUD icon | `0x4b6040` | read | Draws a HUD icon handle with a transform matrix and alpha (`fn_800272A0`, called at `0x47d6ba`). |

## Checked

- `python3 modkit.py build` and `python3 mods.py check`: passed with no warnings.
- `python3 modkit.py test input-display room-timer --rooms 2 --shots 1480,3300,3475,3650,4000`: all three runs passed
  with 0 desyncs and 0 drift (scripted tour with `--synctest 8`, slow-link room recorded and played back, and random
  buttons in room 2 with `--synctest 4`).
- Visual and pair checks at true 4:3 `640x480` and `1280x960` (both `--guest-mods` and `--mods` enabled on both games):
  verified both players active with different inputs at once, full and partial diagonals, off-axis tilt, all four face
  buttons held together, Pause held, idle states, bright (Dexter's Diner, Invasion of Naboo) and dark (Negotiations,
  Chancellor in Peril) rooms, pause menu clearance, two-line room timer clearance (`previous` and current time),
  cutscene hiding (while the timer stays up), Player 1 only, and Player 2 only after Player 1 drops out.
- Draw cost: 154 `mod_box` calls per player idle (176 typical with 2 buttons held, 200 max with all buttons and Pause
  held), plus 4 `mod_text` calls and 1 native `hud_icon` call per player (308-400 boxes for both players). Measured
  isolated pair frame times (seat 0 stock vs seat 1 with `input-display,room-timer`): `present_ms` median 22.1 ms vs
  21.8 ms at `640x480` and `frame_ms` median 16.62 ms vs 16.77 ms at `1280x960` (within noise, under 0.2 ms overhead).
