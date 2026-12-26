Starts the room again, for practice: hold Tag and press Pause, with Jump, Attack and Special up. Either player can.
You come back at the door you came in by, and the room and the players are as they were when you did: pickups and
minikits, studs, hearts, who you were, and the opening scene. After a door inside the level, studs, pickups and minikits
go back to how they were when the level loaded, so a retry can't farm them. The load takes about a tenth or two of a
second on a fast PC. The rules are in
[`docs/practice-tools.md`](../../../../docs/practice-tools.md).

It works wherever the game would pause, in the levels of a chapter. Anywhere else, Tag and Pause does what it always did.

It asks the game to load the level that is already there. The game has a restart too, which its unused Confirm menu
(`0x45cf50`) asks for, but that leaves behind what a level sets up only as it loads: boss phases, the podrace's lap,
floors that fell. Loading again would keep what you picked up and broke, so the mod notes the game's own record of the
room as it first loads, and puts it back.

## Evidence

Confidence is lsw1-decomp's for its match with the GameCube version. "Read" means the decomp has no
match there, so the code was read in the PC version.

| Function or data | PC | Confidence | What it does |
| --- | --- | --- | --- |
| `fn_8009EC80` | `0x456210` | strong | Pauses, for the player it's given. |
| Its call for a press of Pause | `0x456fa1` | read | In `0x456960`, after every test of whether the game may pause: nothing asked for, no fade, no menu, no scene that forbids it, and the player is in. The other calls, for a pad that is unplugged, stay. |
| Asked level | `0x772438` | confirmed | The level to load next, or -1 (`lbl_804093B0`). |
| Asked restart | `0x76b028` | confirmed | The door to start this level again from, or -1 (`lbl_8040913C`). |
| Fade | `0x7732d0` | confirmed | How black the picture is, 1 for all of it and -0.1 for none (`lbl_80408F00`). The main loop leaves a level at 1 (`0x458702`). |
| Level number | `0x772434` | read | The number of the level loaded. |
| Level | `0x7731fc` | confirmed | The level, or null. Its info is at `+0x1a8`, with flags at that `+4`: 0x4000 for a status screen. The chapter is in the byte at `+0x44`, 0 to 18 in the story, and the main loop reads it at `0x458cb0`. The game's record of the room is at `+0x1b4`, 0x1d8 bytes, or null (`0x453e5b`). |
| Last note of a level | `0x4954e0` | read | The last of the five functions that the game calls as it leaves a level (`0x450bc0`). They write who was beaten, what was picked up, and what is open or broken to the room's record. |
| Its call | `0x450bdd` | read | The mod puts the record back right after it. |
| Note the party | `0x4138c0` | read | Writes the party to the tables below, for up to as many as it's given. The next level in the chapter reads them at `0x41aaf0`. |
| Its calls | `0x458d43`, `0x458d6d`, `0x458d8e` | read | The main loop's three, for a chapter that goes on, for the diner and for a new chapter. The mod puts the party back after each. |
| Party table | `0x32a0388` | read | The character of each of 8, or 0xff. |
| Its studs | `0x32a0360` | read | An int for each. |
| Its hearts | `0x32a0338` | read | A byte for each. |
| Its weapons | `0x32a0380` | read | A byte for each: whether it's drawn. |
| Its players | `0x32a03a0` | read | A byte for each: whether a player has it. The mod leaves these. |
| Party | `0x78b294` | read | 8 objects or nulls. Player 1's is first and Player 2's second. The character is at `+0x1060` and hearts at `+0x1071`. More is at `+0xed8`, with studs at its `+0x140` and whether the weapon is drawn at `+0x7b0`. |
| `0x4fb7b0` | `0x458f91` | read | The main loop's call once the last level is done with, before it decides what to keep of it. The mod makes the call, then empties the two places for a level, as the game does there for a new chapter (`0x458fce`). |
| Places for a level | `0x3295d60`, `0x3297b78` | read | The game loads the next level into one while you play in the other. |
| Hold a level | `0x453cf0` | read | Empties a place unless it holds the level it's given. With -1 it always does. |
| Loaded ahead | `0x799388` | read | 1 once the next level has loaded behind the one you play. The main loop then takes that one, whatever level was asked for (`0x458348`). The GameCube version's is `0x804093bc`. |
| Chapter flags | `0x7728ea` | read | A byte for each chapter, 0x68 apart. 8 for a chapter that holds one level at a time and uses the first place for it (`0x458fe8`). |
| Chapter number | `0x7731a8` | read | The chapter of the level asked for, or -1. |
| `fn_800B9D2C` | `0x425b60` | unverified | Asks to start this level again from a door. Its call at `0x45120c`, in `fn_800C9648` (`0x4510b0`, strong), is for a door that leads back into its own level, and the mod notes the party again after it. The calls at `0x42fe2f` and `0x42fe79` are for a death, and stay. |
| `0x4124a0` | `0x45842a` | read | The main loop's call once a level has loaded and before it starts, but not when it starts again. A new chapter has been reset by then (`0x450bf0`). The mod notes the record, or puts it back, then makes the call. |
| Scenes played | `0x32956e0` | read | 0x60 bytes. `0x41df80` plays a level's opening scene unless it's marked here. |
| True Jedi | `0x3293b14` | read | 1 once the players had enough studs together (`0x47e728`). |
| Minikits | `0x3293cd0` | read | How many were found in this chapter. |
| Minikits in the save | `0x329c234` | read | A byte for each chapter, 8 bytes apart. A minikit adds to both (`0x45ff29`). |
| Lap | `0x3299994` | read | The podrace's lap, from 1. |
| Part of the race | `0x3291268` | read | 1 to 9. |
| Chapter state | `0x3295a50`, `0x3299990`, `0x799394`, `0x792c00` | read | Reset with the four above as a chapter starts (`0x450d5f` to `0x450de1`), and never as a level loads, so the mod keeps them too. |

## Checked

Retried twice each in rooms 4, 10, 27, 28, 29, 45, 46, 47, 48, 49, 73, 76, 81, 89, 92, 101, 108 and 114, and compared
with the way the room was first: the level, where you stand, characters, hearts, studs, minikits and the game's record
of the room. Nine of those were after a door inside the level, and it came back to that door each time. In four of
them a test mod had also given a minikit and True Jedi and changed the record, and the retry took all of it back. In
rooms 45, 46, 48 and 114, studs and hearts were changed before the door inside and again after it: the hearts came
back as at the door and the studs as the level loaded. In 45 and 114 the level was also started again
as a death does it, and the retry gave back the party as it came in. Also with the next level already loaded behind, after a change
of level, with Nocuts Noships, and in rooms of two with a slow or lossy connection, retried by either player and by
both at once.

It does nothing while the game wouldn't pause, such as in an opening scene or in the first seconds of a boss.
