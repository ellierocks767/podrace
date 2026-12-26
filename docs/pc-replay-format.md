# PC replay format

A `.podrace-pc` file is the record of one run of the Japanese 1.0 PC release of *LEGO Star Wars*, solo
or co-op. It holds everything needed to play the run again, the game's state at many points along
the way, and a summary that any program can read without the game.

This page is the specification. The code is
[pc_replays.rs](../Launcher/podrace/src/pc_replays.rs) in the launcher, and
[replay-format.h](../Launcher/pc/replay-format.h),
[replay-write.c](../Launcher/pc/replay-write.c) and [replay.c](../Launcher/pc/replay.c) in the game.

## What won't change

- Every later Podrace opens every file from 1.0 on, and versions 1 to 3 from the betas before it.
- A chunk's tag never changes its meaning, and its fields never move. New information gets a new
  tag. A reader skips tags it doesn't know.
- The version rises only when the framing below changes.
- An update never deletes or rewrites a replay.

Opening a file and playing it back exactly are different things. Playback runs the game with today's
Podrace, so a change to how Podrace runs the game can make an old run differ. The states in the file
then carry playback past the difference. The file names the release that made it, and that release
plays it exactly.

## Framing

All numbers are little endian. `u16` and `u32` are unsigned. Time in **frames** counts the game's
steps, 60 a second, from 1. Time in **ms** is real time since recording began.

| Bytes | Header |
|---|---|
| 4 | `PODP` (a GameCube replay starts with `PODR`) |
| 2 | Version, now 4 |
| 2 | Flags, 0 |

Chunks follow until the end of the file:

| Bytes | Chunk |
|---|---|
| 1 | Tag |
| 4 | Payload length, at most 64 MB |
| length | Payload |
| 4 | Checksum, from version 4 on |

The checksum is CRC-32 as in zip and PNG (`123456789` gives `cbf43926`), over the chunk's tag, length
and payload. It continues from the checksum of the chunk before, and the first continues from the
CRC-32 of the 8 header bytes. A changed byte, or a chunk removed or moved, therefore shows at that
point, and the last checksum covers the whole file.

The smallest whole file, with metadata of `{}` and no frames:

```
50 4f 44 50 04 00 00 00                header, version 4
01 02 00 00 00 7b 7d 62 71 31 b6       META "{}"
04 00 00 00 00 90 34 e5 94             FOOTER with an empty payload
```

(A real footer has a payload. This one only shows the framing.)

Versions 1 to 3 have no checksums and only tags 1 to 5. Version 3 is version 2 for a run whose games
desynced.

## Order and endings

META is first, SAVES second and MODS third. The launcher writes them before the game starts, and the
game adds the rest as it runs. FRAMES chunks are in order with no gaps, and each SUMMARY follows the FRAMES
with the same hashes. Other chunks can come between, so go by the frame number in each. FOOTER is
last.

| The file | What it means |
|---|---|
| Ends with FOOTER, and its counts match | Whole |
| Ends without FOOTER, or in the middle of a chunk | Recording stopped early, such as in a crash. Everything before that is good |
| A checksum is wrong | Damaged. Everything before that chunk is good; ignore the rest |

## Chunks

| Tag | Name | Holds |
|---:|---|---|
| 1 | META | Who, when, which Podrace and which settings |
| 2 | SAVES | The save files and the game's options at the start |
| 3 | FRAMES | Both players' inputs, and hashes of the state |
| 4 | FOOTER | Totals, only if the run ended normally |
| 5 | DESYNC | A difference between the two games in co-op, and its repair |
| 6 | STATE | The game's state at one frame |
| 7 | ROOM | The start of a room |
| 8 | SUMMARY | What each hash covers, readable without the game |
| 9 | EVENT | Loads and waits, in real time |
| 10 | MODS | Every mod that was on |
| 11 | ROOMS | Per-room splits, room times, and Any% start/end markers |
| 12 | END_SAVES | SHA-256 digests of the save slots when the run closed |
| 13 | SWITCHES | Free Play's switch left and right |

### META (1)

A JSON object in UTF-8. Unknown fields are ignored, and a missing one is empty, 0 or false unless the
table says otherwise.

| Field | Meaning |
|---|---|
| `game` | `pc-jp-1.0` |
| `version`, `commit` | The Podrace that recorded it. `commit` is empty for a build made by hand |
| `link_compat` | Changes whenever a Podrace release changes how the game runs. Files with today's number should play exactly |
| `started` | Seconds since 1970, UTC, by the player's clock |
| `solo` | One machine, no link |
| `room`, `me`, `partner` | The room code and the players' names |
| `seat` | Who recorded it: 0 the host (player 1), 1 the guest (player 2) |
| `baby_menu` | The mod `baby-menu` was on. Files with a MODS chunk list it there too |
| `all_effects` | The game's full effects were on. True if missing |
| `delay` | Input delay asked for: 0 for Auto, else 1 to 6 frames |
| `exe_sha256` | SHA-256 of the game's executable |

### SAVES (2)

`u16` count, then for each file: `u16` name length, the name in UTF-8, `u32` data length, the data.

### FRAMES (3)

| Type | Field |
|---|---|
| `u32` | First frame |
| `u16` | Number of frames, *n* |
| `u16` | Number of hashes, *h* |
| *n* × 2 × `u16` | Pads for each frame: player 1, player 2 |
| *h* × (`u32`, `u32`) | A frame, and the hash of the state then |

A pad is 16 bits:

| Bits | Meaning |
|---|---|
| 4 to 8 | Jump, attack, special, tag, start |
| 0 to 3 | Left, right, up, down, if bits 9 to 15 are 0 |
| 9 to 15 and 0 to 3 | Otherwise a stick position. Take bits 9 to 15 as the high part and 0 to 3 as the low four bits, and subtract 16. That is a cell in a 45 by 45 grid: `cell / 45 - 22` is right and `cell % 45 - 22` is down, each from -22 to 22 |

Switch left and right don't fit in it, so they are in a SWITCHES chunk.

There is a hash at frame 1, every 30 frames, and whenever the level, cutscene, menu or pause
changes. It is 32-bit FNV-1a (start 2166136261, prime 16777619) over the 72 bytes of the state words
listed under SUMMARY. If a mod that changes the game keeps any memory, the hash goes on over that,
taking four bytes at a time.

### FOOTER (4)

`u32` frames, `u32` hashes, then `ENDP`.

### DESYNC (5)

Six `u32`:

| Field | Meaning |
|---|---|
| Kind | 1 found, 2 repaired, 3 gave up |
| Seat | Who recorded it |
| First | The first frame known to differ |
| At | Found: the same as First. Repaired: the frame the host's state was from. Gave up: the frame the game had reached |
| Through | Repaired: the last frame affected. Otherwise 0 |
| Cause | Repaired: which state words differed, bit 0 for the first word under SUMMARY, up to bit 17. Bit 18 is a mod's memory, and bits 24 and up are parts of the level. Gave up: a number for the reason, below. Found: 0 |

The reasons for giving up: 1 rollback or repair is off, 2 a load or save since the games last agreed,
3 the difference is older than the room, 4 too much differs, 5 an address with no match, 6 bad repair
data, 7 the frame was too old, 8 the repaired games still differed, 9 it took too long, 10 too many
repairs.

The host's game is the one that counts, so a repair changes only the guest's. The host's file is
therefore the better one to verify.

### STATE (6)

The game's state at the start of a frame, stored as what has changed since the room began. It is
written a second after a room starts, every 30 seconds, when a room ends, and after a repair.

Eleven `u32` come first:

| Field | Meaning |
|---|---|
| Frame | The state is from the start of this frame |
| Base | The frame the room began. Changes are from the start of this one |
| Reason | 1 during play, 2 leaving a room, 3 after a repair |
| Level | The game's number for the level |
| Hash | As in FRAMES |
| Flag | The argument the game's update was called with |
| Arena, arena size | Where the room's memory was, and its length |
| Layout | A hash of the shape of the collision memory |
| Runs | How many `u32` the runs take |
| Fixes | How many fixes there are |

Each **run** is a place, a count and that many new `u32` values. Each **fix** is three `u32`: a place,
a kind and a source, for an address that is different in every process:

| Kind | The word at that place |
|---:|---|
| 1 | Points at the place given by the source |
| 2 | Holds what the word at the source held when the room began |
| 3 | Is a system object, such as a sound or texture. Keep the one already there. The source is 0 |

Places don't depend on where a process put its memory:

| Place | Where |
|---|---|
| Below `0x20000000` | That address in the game's executable |
| From `0x20000000` | The room's memory, from its start |
| From `0x80000000` | Collision memory. Each block has `0x01000000`, in order |

Loading a state needs the game to have loaded the same room first. If the shape of its memory is
different, playback carries on without it.

### ROOM (7)

Nine `u32`: the frame, the ms, flags (1: Podrace set the random numbers, because the two games had
come apart before the room), and the game's
six random numbers, at `0x76b024`, `0x77a51c`, `0x77a624`, `0x789db0`, `0x798d5c` and
`0x2c1b588`.

### SUMMARY (8)

Entries of 80 bytes, one for each hash:

| Type | Field |
|---|---|
| `u32` | Frame |
| `u32` | ms |
| `u32` | Level, `0xffffffff` for none |
| `u32` | Cutscene |
| `u32` | Menu |
| `u32` | Paused |
| `u32` × 2 | Two of the random numbers |
| 24 bytes × 2 | For each player: `u32` flags, `u32` action, `u32` health, then x, y and z as 32-bit floats |

Health is `0x10000` plus the game's 16-bit value. It is 0 when that player isn't there. The words
after ms are the 18 the hash covers.

### EVENT (9)

Three `u32`: the kind, the frame and the ms. The kinds are 1 load started, 2 load finished, 3 started
waiting for the partner, 4 finished waiting, 5 a room's memory is ready. Frames don't count while the
game loads, so use ms to time a run.

### MODS (10)

A JSON object in UTF-8. `mods` holds one object for each mod that either player had on, and is empty
when there were none. Unknown fields are ignored.

| Field | Meaning |
|---|---|
| `id` | The mod's folder in `Launcher/pc/mods` |
| `name`, `author`, `version` | As its author wrote them |
| `hash` | The start of a SHA-256 of its source. Two mods with the same version and different hashes are different |
| `changes_game` | False for one that only changes how the game looks |
| `seats` | Whose game had it on: 0 the host's, 1 the guest's. `[0]` for a solo run. A mod that changes the game is always on for both |

A file from before 0.9 has no MODS chunk. The only mod then was the baby menu, and META says whether
that was on.

### ROOMS (11)

A sequence of variable-length records written before FOOTER (the same layout as GameCube tag 9):

| Type | Field |
|---|---|
| `u32` | Start frame |
| `u32` | End frame (`0` for a point marker such as New Game or Run End) |
| `i32` | Level ID |
| `u8` | Kind: `1` room split, `2` chapter end, `3` New Game start, `4` Any% end (Darth Maul last hit), `5` Continue |
| `u8` | Flags: bit `0` (`1`) Any% split, bit `1` (`2`) Darth Maul outro end |
| `u8` | Name length (`0`–`63`) |
| `u8` | Reserved (`0`) |
| `u8[name_len]` | UTF-8 room or marker name |

Older files without ROOMS fall back to room spans derived from SUMMARY level changes.

### END_SAVES (12)

A JSON object in UTF-8 written right before FOOTER with the SHA-256 hex digest of each save slot
file (`lsw_*/LSW.BIN`, `lsw_*/CODE.BIN`) present when recording ended:

```json
{"slots":{"lsw_0/LSW.BIN":"…","lsw_0/CODE.BIN":"…"}}
```

Used to prove save continuity when combining save-and-reset replay segments into one full run.

### SWITCHES (13)

Comes right after a FRAMES chunk in which someone holds switch left or right, with 5 bytes for each such
frame:

| Type | Field |
|---|---|
| `u32` | Frame |
| `u8` | Bits 0 and 1: player 1's left and right. Bits 2 and 3: player 2's |

## Playback

Playback starts from the file's saves and options, feeds the game the recorded inputs, and compares
the hash wherever there is one. If one differs, it says where and in what. It then loads the next
state in the file and carries on, if it may.

A state is written straight into the game's memory, so one made to do harm could run code. **Watch**
therefore loads states only from a file this PC recorded and nobody has changed since. **Watch with
corrections…** loads them from any file, after a warning.

Playback turns on the mods that change the game, and the ones the recording player had for looks. If
this Podrace lacks one that changes the game, it names it and doesn't start. If it has another build
of one that ships with Podrace, it says so and plays. One that was added from a file has to be the same
file. A mod that only changed looks, and changes the game in this Podrace's version, stays off.

A co-op repair also reseeds both random generators, and the ROOM chunk marks it with flag 1. Playback
follows that flag only if the file has a DESYNC and the seeds are the ones a repair sets at that frame.

| Result | Meaning |
|---|---|
| **Verified** | The inputs alone gave the recorded state at every hash |
| **Played with corrections** | It differed, and states from the file put it right. For watching, never proof |
| **Failed** | It differed, and there was no later state, or the file isn't trusted to load one |
| **Played, but the file has nothing to check it with** | It holds no hash, because it is too short or too damaged |

The result also says when the recording stopped early, is damaged, or had a desync.

## What it proves

- Checksums catch accidental damage. They don't stop someone from editing a file and writing new ones.
- Playback catches inputs that don't produce the recorded run, however the file was made.
- Nothing in the file shows whether a person made the inputs. Judge that as with any run.
- **Verified** says the run is what the game does with those inputs in this Podrace. Check
  the mods in MODS and `exe_sha256` too.

## Size

A 50-second solo run takes 183 KB. A 70-second co-op tour of three rooms with seven states takes 0.6 to
0.73 MB. Nearly all of it is states, so expect roughly 10 to 20 MB an hour.
