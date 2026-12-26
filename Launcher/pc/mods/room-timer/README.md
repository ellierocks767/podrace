Times the level and each room. A level here is a whole chapter to a player, and one of its maps to the game. The level
counts at the top left, under Player 1's portrait and hearts. The room being played is in line with it on the right,
under Player 2's, with the time of the one before below it, smaller and white.

The level's time runs from the first room until the outro or status screen is asked for, through every room, door, death
and retry. Only a restart before the first door starts it over. Then it stays up until the next chapter or the title.

While this mod is on, the game's bottom tutorial hints are skipped at draw time while hint state, timers, seen flags,
sounds and the status-screen Episode II/III unlock message stay untouched. The rules are in
[`docs/practice-tools.md`](../../../../docs/practice-tools.md), and `rooms.h` lists where rooms begin, from the
autosplitters.

It changes nothing in the game, so each player chooses it alone.

It counts the game's own steps, 60 a second. Loading screens have none, so a time is the same on every PC, and in a
replay as in play.

## Evidence

Confidence is lsw1-decomp's for its match with the GameCube version. "Read" means the decomp has no
match there, so the code was read in the PC version.

| Function or data | PC | Confidence | What it does |
| --- | --- | --- | --- |
| Level | `0x772434` | read | The number of the level loaded. The main loop (`0x458cbc`) copies the asked level here. |
| Asked level | `0x772438` | confirmed | The level to load next, or -1 (`lbl_804093B0`). |
| Asked restart | `0x76b028` | confirmed | The door to start this level again from, or -1 (`lbl_8040913C`). The main loop reads it at `0x458c3a` and goes back to `0x458430`, without loading. |
| Whole restart | `0x78b360` | read | 1 while a restart resets the whole room (`lbl_80409158`). Pause -> LEGO Options -> Restart (`0x45cf50`) and escort/Vader death (`0x42fe91`) set it; `0x458514` clears it. |
| Reset bits | `0x78b364` | read | Bitmask of what a restart resets, cleared at `0x4267b6` in `CheckResetBits`. `0x45cf50` sets bit `0x1`, while death at `0x42fe80` sets `0x77` (bits in `0x70`). |
| `fn_8009E620` | `0x455920` | strong | Called once from the main loop (`0x458bb3`) as every level load or restart begins, before `before_switch` (`0x458c8b`), `LEVEL = TARGET` (`0x458cbc`), and before `DOOR`, `TARGET`, `RESTART` and `WHOLE` are cleared. Takes no arguments. |
| Door | `0x7993a0` | read | The name of the door passed last, a 64-byte C string buffer (`0x7993a0` to `0x7993df`). The PC autosplitter reads it too. |
| Scene that holds up the game | `0x32a02e8`, `0x32a02ec` | confirmed | 1 while one plays, and the scene or null (`lbl_8040AFAC`, `lbl_8040AFB0`). The scene's header is at `+8`, with its music, -1 for none, in the short at `+4` (`0x41dab1`). |
| Draw bottom hint | `0x4803c0`, `0x480b36` | read | `0x4803c0` (`fn_800D8B70`, 0 args, pure draw with no global writes) has two callers: `0x480b31` (return address `0x480b36`) in the HUD draw `0x480760` (`fn_800D8038`) for in-level/diner tutorial hints, and `0x490a72` in the status screen (`0x4909f0`) for text `682` (`0x2aa`, Episode II/III unlock notice after finishing Negotiations in Story mode). Wrapping `0x4803c0` and skipping only when `__builtin_return_address(0) == 0x480b36` hides bottom hints without conflicting with `input-display`'s `MOD_CALL` at `0x480b31` and keeps `0x490a72` working. |

## Checked

Checked on the stock Japanese 1.0 PC game on Wine (`--no-sound`, hidden desktop) with `modkit.py`, `pair.py` and an external probe wrapping `room-timer`'s `step()` and `leaving()`:

- `python3 modkit.py test input-display room-timer --rooms 2,27,45` (Player 2 only): passed all 3 runs with 0 desyncs and 0 drift.
- Hints, on the same frames of Mos Espa Podrace (room 27, frames 3400 and 3700, `--synctest 4`): the stock game shows its hint, and there is none with only `room-timer`, only `input-display` or both.
- The status screen's line `0x2aa` still draws with both mods on: a temporary probe called the status screen's own drawing (`0x4909f0`) with a made-up record that asks for the line, over a tutorial hint that stayed hidden. The real status screen after Negotiations wasn't reached.
- `python3 modkit.py test room-timer --rooms 2,8,27,49` (Player 2 only): passed all 3 runs (tour with `--synctest 8`, slow/lossy room with `--latency 60 --loss 1` recorded and played back, and random buttons in rooms 2, 8, 27, 49 with `--synctest 4`).
- `pair.py --tour --synctest 8 --mods room-timer` (both players): passed 4200 checked frames with 0 differences and 6 rollbacks.
- `pair.py --tour --synctest 8 --mods nocuts-noships --guest-mods room-timer`: passed 4200 checked frames with 0 differences and 9 rollbacks.
- `pair.py --tour --synctest 8 --mods room-retry --guest-mods room-timer`: passed 4200 checked frames with 0 differences and 23 rollbacks.
- Solo probes covering:
  - Negotiations (`2 -> door_to_hangar -> 4`): splits at 139 steps, starts room 2 at 0, same-level reload (`TARGET = 4, FADE = 1`) and Pause -> Restart (`RESTART` + `WHOLE = 1` + `RESET_BITS |= 1`) reset to 0 while keeping `previous`, P1 death keeps counting, `TARGET = 5` (`FailedNeg_Outro`) splits at 280 and stops, Diner (`123`) keeps `previous`.
  - Invasion (`8 -> door_into_ruins1 -> 9 -> door_into_ruins2 -> 10 -> door_swamp -> 11`): splits on each door, Pause -> Restart in `Gungan_C` (`door_into_ruins2`) resets to 0 without a false `LEAVE` split, real `room-retry` (Tag + Pause) in `Gungan_B` resets to 0 while keeping `previous`, pausing in `Gungan_B` keeps counting (30 steps over 30 paused frames), Free Play completion (`0x445450 -> 13`) splits and stops, quitting to Diner mid-room from `door_into_ruins2` does not false-split, re-entering chapter 7 after leaving re-arms `door_into_ruins1`, and Title (`124`) clears everything.
  - Mos Espa Podrace (`27 -> 29 -> door_B -> 27` x2, then `door_B + TARGET = 30`): splits laps 1->2 and 2->3 and stops on `PodRace_Outro1` (`30`).
  - Gunship Cavalry (`76 -> GunshipA_mid` same-level restart, P1 vehicle death, `GunshipA_B -> 77`): splits on `GunshipA_mid` and `GunshipA_B`, waits through the 28-frame fade-out, keeps counting through vehicle death.
  - End scenes with music (`Maul_F` `49` `door_8` scene 37, `Vader_C` `114` `door_fight` scene 89, `Bonus_A` `120` `door_from_room2` scene 95): split at the exact same step count both without and with `nocuts-noships` (50, 50 and 149 steps).
  - Nocuts Noships interactions: `Escape_E` (`20 -> 21`) skips Podrace to `Retake_A` (`36`) with `Escape_E`'s split preserved in `previous`; `Dooku_C` (`81`) cutscene-skip restart keeps counting and `TARGET = 83` splits to Diner; `Dogfight_A` (`86`) skips directly to `Cruiser_A` (`88`) at 0.
  - Vader (`112`) death whole-restart (`RESTART` + `WHOLE = 1` + `RESET_BITS |= 0x77`) keeps counting; `Cruiser_E` (`92`) 21-byte door `door_main_hanger_out1` clears `door_changed()` after one step and `Cruiser_F` (`93`) triggers its `LEVEL` split.
- The level's time, in three solo runs of a probe that wraps `step()` and `leaving()`, asks for levels, and restarts with
  the functions that the pause menu's Restart calls:
  - Negotiations (`2 -> door_to_hangar -> 4 -> 5 -> 6 -> 123`): Restart twice and a room retry in the first room each took
    it to 0 with the room's time. After the split a Restart, a room retry and a restart for a lost vehicle left it running,
    and it counted every step. It stopped as `5` was asked for and stayed at 549 steps through `5`, `6` and the diner.
  - A New Hope (`120 -> 121`): a Restart in `120` took it to 0. After a door that doesn't split, two Restarts and a room
    retry in `121` left it running, as did a Restart in `120` after a door inside it. A made-up end scene at
    `door_from_room2` stopped only the room's time, and asking for `122` stopped the level's.
  - The next chapter starts at 0, leaving one unfinished for the diner hides the time, the title clears it, and entering
    at an outro or status level shows none.
- Pictures after a split, with all three times: in a room with and without `input-display`, with 0 differences, and in one
  player from a replay, which ended verified.
