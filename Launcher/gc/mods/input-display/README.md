Shows the stick and buttons each player holds, on each step of the game. Each player's display is
under their portrait and appears while they are in the game. Player 2's is mirrored as a block, with
the buttons still laid out as they are on the pad.

The stick moves in a ring like the portrait's, in the player's colour. A, B, X and Y are the game's own
button prompts. Pause, L, R and Z have no prompts, so the mod draws those to match. What a player holds
is bright and larger.

While the game shows a hint at the bottom of the screen, both displays move up to clear it, and drop back
once it has faded out. The room timer moves with them.

## Evidence

| Function or data | GameCube | Confidence | What it does |
| --- | --- | --- | --- |
| `gPlayer1Pointer`, `gPlayerPointers` | `0x801d5338`, `0x801d533c` | confirmed | Player objects, four bytes apart, or null. Bit `0x01000000` of the word at `+0x20c` means the player is in. See `fn_8009ED84` and `fn_800B203C`. |
| `fn_800D8038` | `0x800d8038` | confirmed | Draws the HUD. The portraits are 72 from the sides, with a blue ring for Player 1 and a green one for Player 2. |
| `lbl_8040AFAC` | `0x8040afac` | confirmed | Whether a scene is holding up the game. `fn_800D8038` leaves out the HUD then, at `0x800d8060`, and so does the mod. |
| `fn_800D756C`, `lbl_80408F00` | `0x800d756c`, `0x80408f00` | confirmed | Draws the portraits, hearts and studs. It does nothing unless the fade is at its rest of -0.1, or when the flags at `+4` of the level's info (`+0x1a8` of the level) have `0x4000` or lack `2`. |
| `fn_80025C38`, `lbl_8040A638` | `0x80025c38`, `0x8040a638` | confirmed | Draws a flat box with the menu's material, setting the material up at `0x80024cd4` when its byte at `+0xc0` isn't 1. The next five are the calls it makes. |
| `fn_800374C8`, `fn_80037864` | `0x800374c8`, `0x80037864` | confirmed | Start and end a shape. The first argument is the kind, and 1 is a strip of triangles (GX `0x98`). The second is what each corner has: 7 is colour and texture place. |
| `fn_8003777C`, `fn_80037788`, `fn_800377AC` | `0x8003777c`, `0x80037788`, `0x800377ac` | confirmed | The texture place, colour (ABGR) and position of a corner. The position adds the corner. |
| `lbl_80409410` | `0x80409410` | confirmed | The level being played. Its loaded HUD objects are at `+0x76c`, 16 bytes each, in the order of the names at `lbl_801D5AA0`: 200 is `icon_back_green`, 201 `icon_back_blue`, 202 `icon_back_neutral`. See `fn_800D6968`. |
| `fn_800D6968` | `0x800d6968` | confirmed | Draws a portrait: the ring, then the face. The mod makes the same calls for a ring of its own. |
| `fn_800130F4` | `0x800130f4` | confirmed | Whether an object was found in the level. |
| `lbl_8040B098`, `lbl_8040B094` | `0x8040b098`, `0x8040b094` | confirmed | Half the width and height of the HUD's view one unit away. |
| `fn_8000D134`, `NuCameraGetViewMtx` | `0x8000d134`, `0x80313268` | confirmed | Multiplies two matrices, and the view matrix the getter returns. |
| `fn_800272A0` | `0x800272a0` | confirmed | Draws an object with a matrix and an opacity. |
| `lbl_80407F5C` | `0x80407f5c` | confirmed | The picture being drawn will be kept as the still behind the pause menu. `fn_80037170` sets it as a pause starts, and `fn_80036858` copies the picture and clears it. |
| `lbl_80409570` | `0x80409570` | confirmed | The hint being shown, an entry of the table at `lbl_801DCB5C`, or null. `fn_800D875C` sets it. `fn_800D88B8` clears it once its time is up, after the half second it takes to fade out. |
| `fn_800D8B70` | `0x800d8b70` | confirmed | Draws the hint, centred on 416 down the screen. It takes one to three lines. |

## Checked

Run in Podrace's headless emulator on the USA disc, silent, and judged from screenshots.

- Both players idle and with sticks tilted and buttons held, in a dark room (level 2) and a bright one
  (level 40). One player in level 14.
- With the timer on, and behind the pause menu, where the stick and buttons stay live. They blink for the
  one frame that the game keeps as the menu's backdrop.
- The pause menu and the minikit count don't touch the displays.
- Drawing both displays takes 3.4% of a frame.
- The mod alone, and with the other practice mods, Nocuts Noships, Fast loads and nametags.
- Two linked players at about 130 ms round trip with all three practice mods, Nocuts Noships, Fast loads
  and nametags, including a retry by Player 2: 4,400 frames, 73 matching checksums and identical
  screenshots from both sides.
- All 28 hints forced on screen. The tallest are three lines, and the displays clear them with buttons held
  and through both fades. The game's own hints in the podrace (level 27) and on foot (level 4), and a
  forced one in the Gunship Cavalry (level 77).
- Two linked players through the podrace's hint at the start, with the same mods and options: 4,000 frames,
  66 matching checksums and five identical screenshots from before, during and after it.

Not run on a GameCube.
