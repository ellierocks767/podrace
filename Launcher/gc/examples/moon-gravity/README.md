# Moon gravity

Let the game apply gravity. For a player, give back half the upward speed it took away.
Jump in the diner to see the difference.

## Evidence

| Function or data | GameCube | What to check |
| --- | --- | --- |
| `ApplyGravity` | `0x800e6638` | The first instruction makes a stack frame. The calls at `0x800fcd8c` in `Move_JEDI` and `0x800fdb4c` in `Move_YODA` set r3, r4, r5, f1 and f2. The function saves the three pointers in r31, r30 and r29 and the floats in f31 and f30. The last two pointers can be null. |
| Upward speed | object `+0x7c` | `ApplyGravity` reads this float at `0x800e6b2c`, adds gravity times the length of the step and stores it at `0x800e6b4c`. |
| Joined players | `0x80409004`, `0x80409008` | Pointers to their objects, or null. See `modkit.py uses 0x80409004` and the matches to PC at `0x78b2b4` and `0x78b2b8`. |

## Checked

In a solo test, use the diner pad script up to the two `mash` lines. Replace the fuzz rules
with `1910 1913 2 START` and `1970 1973 2 A`. With `--stock --shots 1995`, Player 2 was
about 60 pixels higher in the modded picture on the same jump.
