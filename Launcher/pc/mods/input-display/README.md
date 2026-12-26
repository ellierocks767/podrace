Shows each player's stick and buttons in the bottom corners, matching the game's HUD: the game's own blue/green
portrait ring with a shaded concave stick cap in a recessed well, Pause beside it, and smooth glossy round action
buttons with a large Jump (`J`) and Attack (`A`), Tag (`T`) and Special (`S`) around it with equal edge-to-edge gaps.
Player 2's mirrors Player 1's on the bottom right, leaving room above it for the room timer. Each player's cluster
shows only while that player is in the game and the game's own HUD is up, sliding with the top HUD and hiding during
cutscenes, fades, non-HUD levels and in-level HUD-hidden scenes. While this mod is on, the game's bottom tutorial
hints are skipped at draw time so they never cover the input display, while hint state, timers, seen flags and sounds
run untouched. It shows what the game got in the step on screen, so it matches in replays and for the other player in
a room too.

It changes nothing in the game, so each player chooses it alone.

## Evidence

Confidence is lsw1-decomp's for its match with the GameCube version. "Read" means the decomp has no match there, so the
code was read in the PC version.

| Function or data | PC | Confidence | What it does |
| --- | --- | --- | --- |
| Players | `0x78b294` | read | Player 1's object, then Player 2's, or null. Bit 0x80 of `+0x204` is set while the player is in the game. |
| Cutscene | `0x32a02e8` | confirmed | 1 while a cutscene holds up the game (`lbl_8040AFAC`). |
| Fade | `0x7732d0` | confirmed | Screen fade, -0.1 when at rest (`lbl_80408F00`). Checked by `0x47fe40` (`fn_800D756C`) before drawing the HUD. |
| HUD slide | `0x79a748` | read | 0 to 1 as the top HUD slides in (`0x47fe40`, mapped through a quarter sine). Driven by `0x47e3d0` (`fn_800D64B0`), which lowers it to 0 during fades, cutscenes and in-level HUD-hidden scenes (`0x79a050`, `lbl_80409118`). |
| Draw bottom hint | `0x480b31`, `0x4803c0` | read | `0x480760` (`fn_800D8038`) calls `0x4803c0` (`fn_800D8B70`, 0 args, pure draw with no global writes) at `0x480b31` to render the active in-level/diner hint text and icon. Skipping only this call hides bottom hints while leaving hint state (`0x79a770`), timers (`0x3293b18`, `0x79a778`), seen flags (`0x329c328`), sounds (`0x47f930`/`0x47fa80`), status-screen hints (`0x490a72`), pause menus, joining prompts and minikit text untouched. |
| Level | `0x7731fc` | confirmed | Current level struct (`lbl_80409410`), or null. Level info sits at `+0x1a8` with flags at `+4` (`0x47fe40` draws the HUD only when `(flags & 0x4002) == 2`). HUD icon handles of 16 bytes sit from `+0x76c`: index 200 is `icon_back_green` and 201 is `icon_back_blue` (`0x76b788`, `0x76b790`). |
| Icon handle valid | `0x4bd2f0` | read | Returns 1 when a HUD icon handle has a special (`+4`) or display (`+8`) loaded (`fn_800130F4`). |
| HUD half extents | `0x32913e0`, `0x3293b20` | read | Half width and half height in the units HUD icons are drawn in (`0x47d5c0`). |
| Camera view matrix | `0x338f7e0` | read | Matrix returned by `0x4b19e0` (`NuCameraGetViewMtx`), used by `0x47d5c0`. |
| Matrix multiply | `0x4965f0` | read | Multiplies two 4x4 matrices (`fn_8000D134`, `out = a * b`). |
| Draw HUD icon | `0x4b6040` | read | Draws a HUD icon handle with a transform matrix and alpha (`fn_800272A0`, called at `0x47d6ba`). |

## Checked

- `python3 modkit.py build` and `python3 mods.py check`: passed with no warnings.
- `python3 modkit.py test input-display room-timer --rooms 2,27,45` (Player 2 only, Player 1 stock): all three runs
  passed with 0 desyncs and 0 drift (scripted tour with `--synctest 8`, slow-link room recorded and played back, and
  random buttons in rooms 2, 27 and 45 with `--synctest 4`), including frames where bottom hints appeared on stock
  Player 1 while Player 2 suppressed them.
- Visual and pair checks at true 4:3 `640x480`: verified same-frame before/after hint hiding at the start of Mos Espa
  Podrace (room 27, frame 3400, `--synctest 4`) and on foot in Negotiations (room 2, frame 3300), HUD-matched hiding
  across all three short letterboxed scenes in Gunship Cavalry (room 76, frames 3400, 3700, 4000) and reappearance when
  the HUD returns (frame 4300), bright (Diner, Podrace, Invasion of Naboo) and dark (Negotiations) rooms, pause menu
  clearance (frame 3475), even 5.0 px face-button edge gaps and 6.0 px stick/pause/cluster gaps mirrored across both
  players, and the plain shaded grey Pause circle.
- Draw cost: 152 `mod_box` calls per player idle (174 typical with 2 buttons held, 198 max with all buttons and Pause
  held), plus 4 `mod_text` calls and 1 native `hud_icon` call per player (304-396 boxes for both players).
