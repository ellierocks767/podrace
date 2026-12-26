Hold Y and press Start with A, B and X up. Either player can retry where the game lets them pause
in a chapter. In the diner and on a refused combination, Start still works as usual. The first
port's L + R + Z + Start shortcut stays available to Nocuts Noships.

A retry loads the level again from the last door.

- Characters, hearts and weapons are as they were at that door, including a door inside the level.
- Studs, minikits, True Jedi and the room's record are as they were when the level loaded, so
  retrying after a door inside the level can't farm studs.
- Players stay as they are now. If Player 2 joined or left since, a retry doesn't undo it.
- Pickups and breakable objects come back, and the opening scene can play again.

A death is not a door, so it doesn't change what a retry puts back.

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
| `lbl_801DC9A4`, `lbl_804093DC` | `0x801dc9a4`, `0x804093dc` | confirmed | Spline name (32 bytes) of the door's camera shot, used up by the load, and door selector. The last door name stays with the game. |
| `lbl_803E83FC`, `lbl_8040B080`, `lbl_8040B084`, `lbl_8040B090` | `0x803e83fc`, `0x8040b080`, `0x8040b084`, `0x8040b090` | confirmed | The door shot's two end points (24 bytes), time left, blend and length, written by `fn_800C9648`. |
| `lbl_80409094`, `lbl_80409098` | `0x80409094`, `0x80409098` | confirmed | Door shot waiting to play, and whether it holds. `Menu_FullReset` clears the first at `0x800a1844`. |
| `fn_800C9648` call to `fn_800B9D2C` | `0x800c992c`, `0x800b9d2c` | confirmed | A door that leads back into its own level asks for a restart. Deaths ask from `0x800d35e0` and `0x800d3638`. |
| `lbl_80409014` | `0x80409014` | confirmed | Party mode. `fn_800A489C` uses the carried party for 1 and level defaults otherwise. Mode 0 makes only the first player human. |
| `lbl_8040AF98` | `0x8040af98` | confirmed | Chapter before this one. `fn_800A489C` carries studs, hearts and weapons only within a chapter. |
| `fn_800A45BC` | `0x800a45bc` | confirmed | Saves the party to the tables below and returns its size. |
| `lbl_80409018` | `0x80409018` | read | Free Play party waiting to be saved, cleared by `fn_800A45BC`. |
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
- Doors inside levels 3, 4 and 45, walked through after changing hearts, studs and minikits, in level 3
  also the character: two retries each return to that door with its characters, hearts and weapons, no
  studs and the minikits of the level load. Level 4's door plays its camera shot again.
- Two doors in a row, a restart like a death's after the door, and a level entered with 300 studs: the
  party is the last door's, and studs go back to none or to the 300.
- Player 2 joining after entry stays in through two retries. Player 1 or 2 dropping out stays out. The
  same characters keep the same players. A party cut down to one member stays at one.
- A retry before, during and after the next level streams in, and one with carried hearts and studs.
- Player 2's retry, and none from a second controller that hasn't joined.
- Refused during opening scenes and with another button held, then accepted afterwards.
- The mod alone, and with the other practice mods, Nocuts Noships, Fast loads and nametags.
- Two linked players at about 130 ms round trip with all three practice mods, Nocuts Noships, Fast loads
  and nametags, including a retry by Player 2: 4,400 frames, 73 matching checksums and identical
  screenshots from both sides.
- The same linked setup in level 3 with Player 2 joining, two doors inside the level, a retry by each player,
  Player 2 dropping out and a third retry: 4,749 frames with rollbacks, 79 matching checksums, and identical
  party values and screenshots from both sides.

Not run on a GameCube.
