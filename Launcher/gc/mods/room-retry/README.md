Hold Y and press Start with A, B and X up. Either player can retry where the game lets them pause
in a chapter. In the diner and on a refused combination, Start still works as usual. The first
port's L + R + Z + Start shortcut stays available to Nocuts Noships.

A retry loads the level again from the last door. It puts the chapter records and the party back
as they were on entry. This also brings back pickups and breakable objects, restores hearts and
studs, and lets the opening scene play again.

## Evidence

| Function or data | GameCube | Confidence | What it does |
| --- | --- | --- | --- |
| `Menu_ResetAndReturn` call to `fn_8009EC80` | `0x8009f9fc`, `0x8009ec80` | confirmed | Pause for the player who pressed Start after the menu, fade, player and scene tests. Other pause paths stay intact. |
| `PADStatus` | `0x802292c0` | confirmed | First port buttons. Mask `0x1070` tests Start, L, R and Z. |
| `lbl_8040AFAC` | `0x8040afac` | confirmed | A blocking scene is playing. |
| `lbl_804093AC`, `lbl_804093B0`, `lbl_8040913C` | `0x804093ac`, `0x804093b0`, `0x8040913c` | confirmed | Loaded level, requested level and requested door restart. No request is -1. |
| `lbl_80408F00` | `0x80408f00` | confirmed | Fade, 1 for black. `Menu_FullReset` waits for the fade and the stream at `0x800a15b8`. |
| `lbl_804093A8`, `lbl_804093C8` | `0x804093a8`, `0x804093c8` | confirmed | Level info and chapter index. Flags at info `+4` include no pause (0x1000) and status screen (0x4000). |
| `Menu_FullReset` call to `Menu_ResetStack` | `0x800a1aa8`, `0x80078e40` | confirmed | After the outgoing record and party have been saved and before the game decides whether to keep the level buffers. |
| `lbl_804090E0`, `lbl_804093BC` | `0x804090e0`, `0x804093bc` | confirmed | Setting the first sends the game through its unload at `0x800a1afc`, including clearing the second (a streamed level is ready) at `0x800a1b48`. The game clears the first at `0x800a0e38`. |
| `Menu_FullReset` call to `fn_800CB8F0` | `0x800a0e30`, `0x800cb8f0` | confirmed | Loaded level setup, including positioning the party with `fn_800C8E38` and creating it with `fn_800A489C`. |
| `lbl_801DC9A4`, `lbl_804093DC` | `0x801dc9a4`, `0x804093dc` | confirmed | Entry spline name (32 bytes) and door selector. The last door name stays with the game. |
| `lbl_80409014` | `0x80409014` | confirmed | Party mode. `fn_800A489C` selects the carried party or level defaults. |
| `lbl_8040B024`, `lbl_8040B02C`, `lbl_8040B034`, `lbl_8040B03C` | `0x8040b024`, `0x8040b02c`, `0x8040b034`, `0x8040b03c` | confirmed | Eight bytes each for characters, human players and two weapon states, written by `fn_800A45BC`. |
| `lbl_803E04D0`, `lbl_8040AFBC` | `0x803e04d0`, `0x8040afbc` | confirmed | Eight stud counts (words) and hearts (bytes) in the same order. |
| `Menu_FullReset` call to `fn_8010B5F0` | `0x800a0f48`, `0x8010b5f0` | confirmed | Starts the level after chapter setup. A door restart still has a restart request here. |
| `lbl_803EB190` | `0x803eb190` | confirmed | All 18 room records, 0x1d8 bytes each. `fn_800C910C` resets the whole table. |
| `lbl_803EACC4` | `0x803eacc4` | confirmed | Scene marks, 0x60 bytes cleared by `fn_800C9238` and checked by the scene code. |
| `lbl_803E02A8`, `lbl_803E03A8` | `0x803e02a8`, `0x803e03a8` | confirmed | Story marks (128 shorts) and saved chapter progress (eight bytes per chapter, minikits at `+4`). See `fn_800C910C` and `0x80141770`. |
| `gMinikitTotal`, `gTrueJediTotal`, `gPlayerTotalStuds` | `0x8040b1a4`, `0x8040b1a8`, `0x8040b1ac` | confirmed | Minikits, True Jedi flag and combined studs. |
| `lbl_8040B108`, `lbl_8040B068` | `0x8040b108`, `0x8040b068` | confirmed | Podrace lap, advanced at `0x800c991c`, and section, written by the race code. |
| `lbl_8040B188`, `lbl_8040B18C`, `lbl_804093D0` | `0x8040b188`, `0x8040b18c`, `0x804093d0` | read | Script, scene and race state reset with the lap in `fn_800C9238`. |

## Checked

Run in Podrace's headless emulator on the USA disc, silent. Before each retry the run changed hearts,
studs, story progress and scene marks. Then the entry record, story, scene marks, minikits, studs, hearts,
party and positions were compared with the first entry. All matched.

- Levels 2, 3, 4, 27, 45, 49, 86, 101 and 114, entered by their doors where they have one, and most of
  them retried twice.
- A door passed within level 45: both retries return to that door.
- A retry before, during and after the next level streams in, and one with carried hearts and studs.
- Player 2's retry, and none from a second controller that hasn't joined.
- Refused during opening scenes and with another button held, then accepted afterwards.
- The mod alone, and with the other practice mods, Nocuts Noships, Fast loads and nametags.
- Two linked players at about 130 ms round trip with all three practice mods, Nocuts Noships, Fast loads
  and nametags, including a retry by Player 2: 4,400 frames, 73 matching checksums and identical
  screenshots from both sides.

Not run on a GameCube.
