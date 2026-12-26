Times each room of a chapter. The room being played counts at the bottom right, with the time of the one before
above it. The rules are in [`docs/practice-tools.md`](../../../../docs/practice-tools.md), and `rooms.h` lists where rooms
begin, from the autosplitters.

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
| `0x428bf0` | `0x458499` | read | The main loop's call, each time a level starts or starts again, that puts the pickups back. A level that loads while it's the one already there was asked for by Room retry: doors within a level ask for a restart instead. The mod notes that, then makes the call. Its argument is 0. |
| Door | `0x7993a0` | read | The name of the door passed last, a C string. The PC autosplitter reads it too. |
| Scene that holds up the game | `0x32a02e8`, `0x32a02ec` | confirmed | 1 while one plays, and the scene or null (`lbl_8040AFAC`, `lbl_8040AFB0`). The scene's header is at `+8`, with its music, -1 for none, in the short at `+4` (`0x41dab1`). |
