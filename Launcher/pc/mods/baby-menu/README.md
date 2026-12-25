# Baby menu

The game still has its developers' debug menu, "LEGO Options", but only lists it in the pause menu when
three debug flags are set. This lists it always, as the last entry and under the name runners know it by,
ベビー メニュー. Cutscenes can also be paused, which the game allows only for some of them.

## Evidence

Confidence is lsw1-decomp's for its match with the GameCube version. "Read" means the decomp has no
match there, so the code was read in the PC version.

| Function or data | PC | Confidence | What it does |
| --- | --- | --- | --- |
| Whether a cutscene can pause | `0x41cd00` | read | Takes the cutscene and returns 0 or 1. Starts by comparing the float at `0x7732d0` with -0.1. |
| `PauseMenu_BuildOptions` | `0x45ece0` | strong | Draws the entries of the pause menu. At `0x45eda9` a jump leaves out "LEGO Options" unless its flags are set, and the push at `0x45edbe` names its text, `0x650254`. |
| What the chosen entry of the pause menu opens | `0x45ecbc` | read | Checks the same flags. At `0x45ecc4` a jump leaves out the debug menu. |
| `DebugMenu_BuildOptions` | `0x45d0c0` | strong | The menu itself, unchanged. |
| `lbl_80408FE0` | `0x799628` | confirmed | One of the flags. |

The three places in the menu are byte changes because one jump, or one address, is all each of them is.
The label is drawn at once and its address isn't kept, so it can be the mod's own text.
