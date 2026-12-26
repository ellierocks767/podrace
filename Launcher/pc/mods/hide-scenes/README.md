Leaves cutscenes, intros, outros, endings and status screens out of Go To Scene in the developers' menu, so only
levels to play are left. It doesn't open that menu: turn on [Baby menu](../baby-menu) too.
The rules are in [`docs/practice-tools.md`](../../../../docs/practice-tools.md).

The menu's functions get shorter lists while they run, and the game's own are back before anything else reads them.

## Evidence

| Function or data | PC | Confidence | What it does |
| --- | --- | --- | --- |
| Go To Scene, as it opens | `0x45c960` | confirmed | Puts the cursor on the level being played, if its chapter lists it, and gives the menu columns 0 to 0x15. |
| Go To Scene, each step | `0x45d740` | confirmed | Keeps the cursor on a level that is there, and goes to it or back. |
| `Menu_Unknown9_BuildOptions` | `0x45d800` | strong | Draws the chapters and their levels. |
| Chapters | `0x7728b8` | confirmed | 0x68 bytes for each, filled as the game starts. First is the list of its levels, shorts ended by -1, and at `+0x3a` how many there are. A chapter can have no list. |
| Flags of a level | `0x76d0dc` | read | 0xa8 bytes for each level. 0x1000 for a cutscene, which intros, outros and endings are too, and 0x4000 for a status screen. |
