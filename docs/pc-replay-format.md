# PC replay format

A `.podrace-pc` file is the record of one run of the Japanese 1.0 PC release of *LEGO Star Wars*, solo
or co-op. It holds everything needed to play the run again, the game's state at many points along
the way, and a summary that any program can read without the game.

This page is the specification. The code is
[pc_replays](../Launcher/podrace/src/pc_replays/format.rs) in the launcher, and
[replay-format.h](../Launcher/pc/replay-format.h),
[replay-write.c](../Launcher/pc/replay-write.c) and [replay-file.h](../Launcher/pc/replay-file.h) in the game.

## What won't change

- Every later Podrace opens every file from 1.0 on, and versions 1 to 3 from the betas before it.
- A chunk's tag never changes its meaning, and its fields never move. New information gets a new
  tag. A reader skips tags it doesn't know.
- The version rises only when the framing below changes.
- An update never deletes a replay or changes what is in it. [Packing](#packed) one keeps every byte.

Opening a file and playing it back exactly are different things. Playback runs the game with today's
Podrace, so a change to how Podrace runs the game can make an old run differ. The states in the file
then carry playback past the difference. The file names the release that made it, and that release
plays it exactly, unless a later one has [packed](#packed) it since.

## Framing

All numbers are little endian. `u16` and `u32` are unsigned. Time in **frames** counts the game's
steps, 60 a second, from 1. Time in **ms** is real time since recording began.

| Bytes | Header |
|---|---|
| 4 | `PODP` (a GameCube replay starts with `PODR`) |
| 2 | Version: 4 as the game writes it, 5 once it's [packed](#packed) |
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

## Packed

The game writes version 4. Once the run is over, the launcher packs the file in its place, to about a
quarter of its [size](#size). 1.2.2 was the first to do that. Recordings from 1.0.0 to 1.2.1 are packed once
nothing else runs, but for those that are cut off, damaged or read-only. What is packed has to give back every
byte before it takes the recording's place.

| Bytes | Packed file |
|---|---|
| 8 | The header, with version 5 |
| 9 + length | The first chunk, META, as it was |
| the rest | Everything after it, in [zstd](https://www.rfc-editor.org/rfc/rfc8878) frames with a window of up to 16 MB. Podrace writes one, with a checksum |

To read one, unpack the frames, put what they hold after META and set the version to 4. That is the file
the game wrote, byte for byte, so its checksums count from a header with version 4. Podrace does this each
time the game plays the file. META isn't packed, so a program that can't unpack the rest can still say whose
run it is.

What comes before damage is still good, as in a file that isn't packed. Where one was cut off, up to
128 KB of the recording before that is gone as well.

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
| 14 | PROGRESS | The game's save table and Free Play, wherever they change |
| 15 | BEGAN | The date and time recording began |
| 16 | STICKS | The sticks' exact positions |

### META (1)

A JSON object in UTF-8. Unknown fields are ignored, and a missing one is empty, 0 or false unless the
table says otherwise.

| Field | Meaning |
|---|---|
| `game` | `pc-jp-1.0` |
| `version`, `commit` | The Podrace that recorded it. `commit` is empty for a build made by hand |
| `link_compat` | Changes whenever a Podrace release changes how the game runs. Files with today's number should play exactly |
| `started` | Seconds since 1970, UTC, by the player's clock, when the launcher started the game |
| `session` | `started` of the first recording since the game was last closed. A reset starts a new file with the same number. 0 in files from before 0.9.2 |
| `solo` | One machine, no link |
| `room`, `me`, `partner` | The room code and the players' names |
| `seat` | Who recorded it: 0 the host (player 1), 1 the guest (player 2) |
| `all_effects` | The game's full effects were on. True if missing |
| `delay` | Input delay asked for: 0 for Auto, else 1 to 6 frames |
| `exe_sha256` | SHA-256 of the game's executable |
| `start` | The save that the run started from: `Free Play and Minikit Rush`, which comes with Podrace, or `Continued Free Play`, what the game saved in the last run from it. Missing for the player's own |
| `practice` | `true` when the player had **Practice** on. Missing otherwise |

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

The game reads a stick as two bytes, and since STICKS a recording has both of them. The 16 bits here
then hold the nearest cell of that grid, and a STICKS chunk has the position itself. Read a frame's stick
from STICKS if it is there, and from the cell if it isn't.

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
| 3 | Looks like a system object, such as a sound or texture. Keep the one already there. The source is what the word was, and goes there if that place holds a number instead. It is 0 in older files, which means to keep the word |

Places don't depend on where a process put its memory:

| Place | Where |
|---|---|
| Below `0x20000000` | That address in the game's executable |
| From `0x20000000` | The room's memory, from its start |
| From `0x80000000` | Collision memory. Each block has `0x01000000`, in order |

Loading a state needs the game to have loaded the same room first. If the shape of its memory is
different, playback carries on without it. It also does if it already differed when the room began: a state only
has what changed since then, and on top of a different start it can crash the game.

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
waiting for the partner, 4 finished waiting, 5 a room's memory is ready, 6 the opening movie started, 7 it ended or
was skipped. Files from before 0.9.3 don't have the movie, which the game left out then, so playback of them leaves
it out too. The movie's frames have inputs like any other. Frames don't count while the
game loads, so use ms to time a run. Podrace does: the time of a frame that no SUMMARY entry has is that of the
last entry or event before it, plus a 60th of a second for each frame since.

**Without loads**, a run's time leaves out what the
[PC autosplitter](https://github.com/ellierocks/autosplitters/tree/main/lsw1#load-removal)'s load remover does. A load goes from a frame
to the next, up to the last kind 2 in that one, where SUMMARY's level changes, to or from none too, or where there's a kind 5 between them that isn't inside a kind 1 and 2.
Chapters' intro texts and the legal screens have frames of their own, with no level, so they count as play. So do loads
within a level (1 and 2), which don't stop the game's steps for longer than one. Between two recordings of a run, up to 10 seconds
from the last frame of one to the first of the next are a load. A level that starts over without loading anything has no event, so
its fraction of a second isn't left out.

### MODS (10)

A JSON object in UTF-8. `mods` holds one object for each mod that either player had on, and is empty
when there were none. Unknown fields are ignored.

| Field | Meaning |
|---|---|
| `id` | The mod's folder in `Launcher/pc/mods` |
| `name`, `author`, `version` | As its author wrote them |
| `hash` | The start of a SHA-256 of its source. Two mods with the same version and different hashes are different |
| `changes_game` | False for one that only changes how the game looks |
| `options` | What each option was set to, by id, if the mod has any. For a mod that only changes the look, the recording player's |
| `changed` | The options that weren't at their default, as text to show |
| `seats` | Whose game had it on: 0 the host's, 1 the guest's. `[0]` for a solo run. A mod that changes the game is always on for both |

A file from before 0.9 has no MODS chunk, and is read as one without mods.

### ROOMS (11)

A sequence of variable-length records (the same layout as GameCube tag 9). A file can have several of these
chunks, which follow on from each other: from 0.9.0 on, the game adds each room when it's over, so a crash
only loses the one being played. Before that there was one, just before FOOTER.


| Type | Field |
|---|---|
| `u32` | Start frame |
| `u32` | End frame (`0` for a point marker such as New Game or Run End) |
| `i32` | Level ID |
| `u8` | Kind: `1` room split, `2` chapter end, `3` New Game start, `4` end of a run's last fight (Darth Maul, Darth Vader or A New Hope), `5` Continue |
| `u8` | Flags: bit `0` (`1`) Any% split, bit `1` (`2`) Darth Maul outro end |
| `u8` | Name length (`0`–`63`) |
| `u8` | Reserved (`0`) |
| `u8[name_len]` | UTF-8 room or marker name |

A chapter ends where the player loses control: when the game asks for the outro level, or for the status
screen if there is none. Before 0.9.0, chapters that don't end with a fight's last hit ended at the status
screen, after the outro. In co-op, those files could also have a room from a step that a rollback then undid.

The [PC LiveSplit script](https://github.com/Joeyfordayz/LSW1-PC-Assets/blob/main/LSW1-Autosplitter.asl)
starts on the title screen's start flag rising in scene 124. In a Japanese PC recording of loading a save,
that happened too. What tells New Game and Continue apart is the save slot at
`0x77be74`, which New Game empties. Before 0.9.0 loading a save was written as a New Game too. In those files it
is a load if SUMMARY has the menu coming back to 1 in the two frames before.

Older files without ROOMS fall back to room spans derived from SUMMARY level changes.

### END_SAVES (12)

A JSON object in UTF-8 written right before FOOTER with the SHA-256 hex digest of each save slot
file (`lsw_*/LSW.BIN`, `lsw_*/CODE.BIN`) present when recording ended:

```json
{"slots":{"lsw_0/LSW.BIN":"…","lsw_0/CODE.BIN":"…"}}
```

Used to prove save continuity when combining save-and-reset replay segments into one full run.

A crash can also split a run, as in [this verified PC run](https://www.speedrun.com/lsw/runs/m32k6pdy).
If the game stops before writing END_SAVES, the launcher notes the slots' hashes locally against the recording's
SHA-256. That lets it join a matching Continue on this PC. The recording is unchanged, so a shared archive
cannot claim a verified save from that local note.

### SWITCHES (13)

Comes right after a FRAMES chunk in which someone holds switch left or right, with 5 bytes for each such
frame:

| Type | Field |
|---|---|
| `u32` | Frame |
| `u8` | Bits 0 and 1: player 1's left and right. Bits 2 and 3: player 2's |

One 0 byte follows the last frame. A chunk without it is from 1.1.0 or older, where the sticks got into the same
bits: bit 2 is also set while STICKS has a position for player 1, and bit 3 is also set if its second byte is odd.
Bits 4 and 5 are the same for player 2, and mean nothing else. Podrace takes a switch of player 2 that player 1's
stick hides to be as on the frame before.

### STICKS (16)

Comes right after a FRAMES chunk in which someone's stick is pushed, after its SWITCHES chunk if it has one,
with 8 bytes for each such frame:

| Type | Field |
|---|---|
| `u32` | Frame |
| 2 × `u8` | Player 1's stick: right, then down. Each is the byte the game reads, 0 to 255 with 128 in the middle |
| 2 × `u8` | Player 2's, the same |

A player whose direction on that frame comes from keys, a D-pad or nothing has 128 and 128, and FRAMES says
which. A stick held all the way along an axis or a diagonal is recorded as keys, in FRAMES only. For a cell
of the grid in a file without this chunk, the bytes are `128 + steps × 127 / 22` to the right or down and
`128 + steps × 128 / 22` to the left or up, rounded towards 128, with steps from -22 to 22.

Files from before this chunk have a stick only as a cell, which was all the game was given then, so they
play back as they were recorded. An older Podrace skips the chunk and plays the cells, which isn't what was
played: it will report differences.

### PROGRESS (14)

What the game's own save table has for each chapter, and whether a level is being played in Free Play. The first
of these chunks has all 22 places and Free Play as they were at frame 1. After that there is an entry for
each change. Entries take 8 bytes:

| Type | Field |
|---|---|
| `u32` | Frame |
| `u8` | Kind: `1` the save table, `2` Free Play, `3` wipe to a level |
| `u8` | For the save table, the place in it. Otherwise 0 |
| `u16` | For the save table, bit 0 the chapter is open, 1 completed, 2 True Jedi, 3 its minikit is built, and from bit 8 on how many canisters. For Free Play, 1 in a level played that way, else 0. For a wipe, the level number |

The places are the six chapters and the ending of Episode I (0 to 6), the five and the ending of Episode II (7
to 12), the six and the ending of Episode III (13 to 19), A New Hope (20) and Dexter's Diner (21). In the game
they are 8 bytes each from `0x329c230`, and Free Play is at `0x7992f8`.

[Free Play](https://www.speedrun.com/lsw) starts at the first wipe, after the intro text, as shown by
[the timer in this run](https://www.speedrun.com/lsw/runs/zpeolgxy). The PC LiveSplit script tests for an
empty door. Podrace records the first step when the level request at `0x772438` clears into a chapter.

Only steps that both players' inputs are final for are in here, so a rollback leaves nothing behind and both
players' files say the same. Files from before 0.9.0 don't have this chunk, so they can't tell minikits, True Jedi
or Free Play.

### BEGAN (15)

A `u64`: milliseconds since 1970, UTC, by the player's clock, at the moment that every time in ms counts from.
META's `started` is a few seconds earlier, from when the launcher started the game. Together with SUMMARY's
times this gives how long a runner was between two recordings of one run. Files from before 0.9.0 don't have it.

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
file. A mod that only changed looks, and changes the game in this Podrace's version, stays off. The mods get the
recorded options, and defaults for those the file doesn't have, never the player's own.

A co-op repair also reseeds both random generators, and the ROOM chunk marks it with flag 1. Playback
follows that flag only if the file has a DESYNC and the seeds are the ones a repair sets at that frame.

| Result | Meaning |
|---|---|
| **Verified** | The inputs alone gave the recorded state at every hash |
| **Played with corrections** | It differed, and states from the file put it right. For watching, never proof |
| **Failed** | It differed, and there was no later state, or the file isn't trusted to load one |
| **Played, but the file has nothing to check it with** | It holds no hash, because it is too short or too damaged |

The result also says when the recording stopped early, is damaged, or had a desync.

## Seeking and continuing a run

A second, hidden game plays each recording unseen and keeps moments of it in a file: one every 120
frames, one as each room starts and one right after each correction. Each precedes its numbered
input. A jump in either direction goes to the last moment before the requested frame, in any room,
and plays the remaining inputs unseen. A short jump forward continues from the current picture.
A jump that takes longer than 0.4 seconds draws one of those steps every 0.2 seconds, so that the
viewer sees the way.
Without a hidden game the one being watched keeps moments of its own. If it has none from before
the requested frame, it starts again from the recorded inputs, keeping the speed and pause setting.

The launcher starts hidden games after a run, after an import and for a recording that someone watches.
When the Replays page opens, and again when its list changes, they go on with the best run and then the
newest ones, as an update makes all earlier moments useless. These runs are at least 2 minutes long and
2 hours together, and everything else comes before them.

A game that makes a part of a video starts at one of these moments too, with the sound that was playing then. It counts
as an exact play: every hash in its part still has to match, or the video is given up.

The hidden game writes the file in a hurry, as the viewer reads along. Once it's complete and nobody watches or plays, the
launcher [packs it](../Launcher/podrace/src/jump_pack.rs) to about an eighth in a process of its own at the lowest priority:

- What is in the game's own files is only referred to, by file and place, where at least 128 KB of a file is used together. A
  hard disk would need too long to go to hundreds of smaller places. Those files have to keep their size and time, or the
  moments are made again.
- Pages that change are kept as the difference from the moment before, and in full for that at every 32nd moment.
- Other pictures, such as what shiny characters reflect, are kept as the difference from a guess by the pixels around each.
- The picture that the game froze for a pause or a wipe takes as much as ten moments, so it isn't kept. The file only says at which
  frame that was, and at which frames something frozen may be in view. A jump to one of those first goes to the last moment before
  the picture's frame, where the game makes it again, and then on to the place. In a room with HDR, where each picture depends on
  all before it, they're kept.
- All of that is in zstd, up to 64 pages together.

On a slow disk the game reads what a jump needs in the order that it has there. Where the disk is slow it also reads, once and with
half of the disk's time, all that the recording has in the game's own files, so that later jumps find it in memory.

The launcher reads the new file back and compares every byte that comes out with the old one before that goes. The game reads
both kinds ([`replay-packed.h`](../Launcher/pc/replay-packed.h)).

The file of moments fits only the same version of Podrace, mods, names and resolution, and never leaves the computer.
A video can have another resolution. Everything in it is checked as it's read, and a damaged one is made again. It
works with untrusted recordings too. File states keep their trust checks. One only fits a game that played its room
from the start, so after a jump the moment from that frame is used in its place. A jump, even to the first frame of
another part of a combined run, makes that viewing ineligible for verification. Play from the beginning without
seeking to check the recording.

Menus, pauses and soft resets stay in the input stream. When a later recording continues a
changed story save, Podrace can bundle consecutive local recordings in a separate
`.podrace-run` archive. It keeps the originals. The players, mode, mods and save digests
must agree. A missing ending digest after a crash leaves the recordings separate.

The combined timeline is in real time, by BEGAN and the ms in each segment. It includes the time between two
segments, the boot, the movie and the loads. During the boot the viewer shows its own game's boot pictures at
the recorded times, and it shows at most 15 seconds of a longer time between segments, while the clock counts all
of it. Each segment verifies separately and the gap remains unverified.

## What it proves

- Checksums catch accidental damage. They don't stop someone from editing a file and writing new ones.
- Playback catches inputs that don't produce the recorded run, however the file was made.
- Nothing in the file shows whether a person made the inputs. Judge that as with any run.
- **Verified** says the run is what the game does with those inputs in this Podrace. Check
  the mods in MODS and `exe_sha256` too.

## Size

An hour of play takes about 10 MB, [packed](#packed). The game writes about 40 to 55 MB, nearly all of it
states. Runs that change rooms more often take more. [Measurements](pc-measurements.md#packed-recordings)
