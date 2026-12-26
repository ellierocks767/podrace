# Nocuts Noships

coolestto's Nocuts Noships for the PC game: LEGO Star Wars without its cutscenes and without its three vehicle
chapters. **It skips parts of the game on purpose.** Podrace has had it for the GameCube version for a while, and
this does what version 3.9 of that code does.

- Cutscenes end at once. The game puts everyone where the scene would have left them and carries on.
- The opening crawl and the intros of the chapters are never loaded.
- In Story, *Mos Espa Podrace*, *Gunship Cavalry* and *Battle over Coruscant* are completed when you would start them. You get
  75,000 studs for the first and 70,000 for each of the others, once. In Free Play they end as soon as they load.
- In Story, the end of a chapter goes straight to the next one, without the outro and the status screen. Studs, minikits,
  characters and progress count as usual. After *Darth Maul*, *Count Dooku* and *Darth Vader* you're in the diner.
- **Nothing asks you to save in between.** The diner's shop asks on the way out, as it always has.
- Status screens in Free Play and after the bonus level count up at once.
- Count Dooku's opening scene is skipped by restarting the room, as on GameCube. He then stands near the
  doorway where you come in, has no phases to his fight and shows no hearts, and falls after ten hits.
- *Jedi Battle*'s arena starts with the same random numbers each time you come from the diner.
- Rooms that load the next one as you walk show the game's own "Loading" text.
- Player 1 opens the map room by holding Pause, Jump, Attack and Special together.

In a room, both players need it.

Ported from [`nocuts.s`](../../../podrace/assets/nocuts.s), which explains each rule and where it comes from.

## Different from the GameCube version

- That one hides the button press that would have skipped a scene from the game. Nothing was pressed here, so there is
  nothing to hide.
- The random numbers of *Jedi Battle* start from the same value, but the two versions don't use them in the same
  order. Don't expect the same fight as on GameCube.
- The PC game goes to the credits after the bonus level each time, not only the first. This always goes to the diner.
- That one marks Dooku's room as restarted in the number of the previous room. This keeps its own note.

## Evidence

Confidence is lsw1-decomp's for its match with the GameCube version. "Read" means the decomp has no
match there, so the code was read in the PC version.

| Function or data | PC | Confidence | What it does |
| --- | --- | --- | --- |
| `fn_8011D78C`, the cutscene update | `0x41cde0` | read | Runs the cutscene that holds up the game. At `0x41d35c` it asks whether the scene (its only argument) has finished, and if so does what the scene ends with, such as loading a room. |
| Has a cutscene finished | `0x4accc0` | read | Takes a scene and returns bit 0x1000 of its `+0x84`, which means it's at its end. |
| `NuAnimDataFixPtrs` | `0x4b0350` | strong | Despite the name, seeks the scene it's given to its end, sets bit 0x1000, and puts everything in its last pose. |
| `lbl_8040AFB4` | `0x32a0314` | confirmed | 1 while a scene waits for its music. |
| `lbl_8040A770` | `0x78b2f4` | read | Whether there is music to wait for. The scene update tests it before that flag and clears both together. |
| `Menu_FullReset`, the level switch | `0x457f90` | strong | At `0x458c8b` it calls the next function, then reads the target, moves area to previous and target to area, and chapter to previous chapter. A restart from a door doesn't get there. |
| `fn_800CCAFC` | `0x450bc0` | read | Clears up the level it's given, its only argument, before the next. |
| Area | `0x772434` | read | The number of the room the game is in. |
| `lbl_804093B0` | `0x772438` | confirmed | The room to load next, or -1. |
| Previous area | `0x77243c` | read | The room before this one. |
| Next area | `0x772440` | read | The room this one leads to, from its level data (`+0x46`), or -1. |
| Chapter | `0x7731a8` | read | From the level table, for the room in area. -1 for none. The switch keeps the old one, and the diner puts you at that chapter's door. |
| `lbl_8040913C` | `0x76b028` | confirmed | The door to restart the room from, or -1. |
| `lbl_8040912C` | `0x78b348` | confirmed | 0 when the game isn't paused. |
| Free Play | `0x7992f8` | read | 0 in Story, 1 in Free Play. |
| Free Play for a new start | `0x7992fc` | read | The switch copies it to Free Play when the next flag is set. |
| `lbl_804090E0` | `0x79a038` | read | 1 while a chapter is started afresh, from a door in the diner. |
| Status init, `fn_800D9BB8` | `0x48f300` | read | Takes the chapter and 0. Writes the chapter's progress, opens the next one and lists the steps of the screen. The switch calls it at `0x458d1d` for rooms that are status screens. |
| Status state, `lbl_801DCF5C` | `0x79b070` | read | Players, a byte, 0 if there are fewer than two. The rows below are parts of it. |
| Its chapter | `0x79b075` | read | A byte. 20 is the bonus level. |
| Its next chapter | `0x79b076` | read | A signed byte, -1 for none. |
| Its studs | `0x79b088`, `0x79b08c` | read | What each player collected in the chapter, to be added to the total. |
| Its steps | `0x79b0a0` | read | Bytes, ending with -1. 3 adds the studs, 4 the minikit bonus, 5 the characters, 10 is the menu, and 11 to 13 come after it. |
| Its minikit bonus | `0x79b0c3` | read | A byte, 1 when the last minikit was found just now: 50,000 studs. |
| New characters, `lbl_8040A6CC` | `0x79ad78` | read | Their ids, ending with 0xff. |
| `fn_800AAE44` | `0x418270` | read | Unlocks the character it's given. |
| Status exit, `fn_800DF0D0` | `0x492ba0` | read | Its argument is 0 for Continue Story and 1 for the diner. Sets the target to the next chapter's first room, to the diner (`0x7b`), or after the bonus level to the credits (`0x7d`). |
| Credits flags | `0x799590`, `0x799594` | read | Set by the exit only on the way to the credits, and read by the switch and the title. |
| Chapter table | `0x7728b8` | read | `0x68` bytes for each. The flags are at `+0x32`, so `0x7728ea` for the first, and 4 marks the endings of the episodes. |
| Status update, `fn_800DA478` | `0x492c40` | read | At `0x492e0a` it starts to check for the first screen of the game, where Jump can't skip, and for Jump held. The change goes from there to `0x492e40`, where a held Jump goes. At `0x493c37` it sets the wait after the menu, a float at `0x79b0b8`, to 1 second. |
| Progress, `lbl_803E0298` | `0x329c120` | read | The save. `0x329c122`, a byte, is in how many chapters you are a True Jedi. |
| Chapter records | `0x329c230` | read | 8 bytes for each of 19: open, completed, True Jedi (`0x329c232` for the first) and all minikits, each 0 or 1, then how many minikits at `+4`. The byte at `+8` is the next chapter's first. |
| `gTotalStudsBalance` | `0x329c324` | read | The studs in the save, 32 bits. |
| `lbl_80409118` | `0x79a050` | confirmed | 1 while the picture wipes after leaving a chapter from the pause menu. The players can't move until it's 0. |
| `gDebugStreamingDisplayEnabled` | `0x799624` | read | The debug menu switches it at `0x45d247`. The panel (`0x480760`) then shows the name of the room that is loading. |
| `lbl_80407B48` | `0x77a0ec` | read | The state of the game's random numbers: `NuRand` (`0x4c3ad0`) uses it when it's given no other. |

The room numbers in the code are the same in both versions: the level table at `0x76d0d8` (`0xa8` bytes each) and the
lists of rooms in the chapter table were compared with the GameCube's.
