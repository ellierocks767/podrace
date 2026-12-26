Leaves cutscenes, intros, outros, endings and status screens out of Go To Scene in the developers' menu, so only
levels to play are left. It doesn't open that menu: turn on the Baby Menu code too.
The rules are in [`docs/practice-tools.md`](../../../../docs/practice-tools.md).

The menu's functions get shorter lists while they run, and the game's own are back before anything else reads them.

## Evidence

| Function or data | GameCube | Confidence | What it does |
| --- | --- | --- | --- |
| `Menu_Unknown9_Enter` | `0x800b2fd8` | confirmed | Puts the cursor on the level being played, if its chapter lists it, and gives the menu columns 0 to 0x15. Its first instruction, `0x808d996c`, loads the level. |
| `Menu_Unknown9_HandleSelection` | `0x800b1b74` | confirmed | Keeps the cursor on a level that is there, and goes to it or back. |
| `Menu_Unknown9_BuildOptions` | `0x800b1ca4` | confirmed | Draws the chapters and their levels. |
| `lbl_801DC074` | `0x801dc074` | confirmed | The chapters, 0x68 bytes for each, filled as the game starts. First is the list of its levels, shorts ended by -1, and at `+0x3a` how many there are. A chapter can have no list. |
| `lbl_801D68E4` | `0x801d68e4` | confirmed | Flags of a level, 0xa8 bytes for each. 0x1000 for a cutscene, which intros, outros and endings are too, and 0x4000 for a status screen. |
