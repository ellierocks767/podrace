Shows the stick and buttons the game received on each step. Player 1 has a blue panel on the left and
Player 2 a green one on the right. Each panel appears while its player is in the game.

The knob follows the analogue stick. The small round button between the stick and the face buttons is
Start. A jumps, B uses the special ability, X attacks and Y tags. Held buttons light up.

## Evidence

| Function or data | GameCube | Confidence | What it does |
| --- | --- | --- | --- |
| `gPlayer1Pointer`, `gPlayerPointers` | `0x801d5338`, `0x801d533c` | confirmed | Player objects, four bytes apart, or null. Bit `0x01000000` of the word at `+0x20c` means the player is in. See `fn_8009ED84` and `fn_800B203C`. |
| `fn_800D8038` | `0x800d8038` | confirmed | The game's panel uses blue for Player 1 and green for Player 2. |

## Checked

Compiled for PowerPC 750 with Clang.
