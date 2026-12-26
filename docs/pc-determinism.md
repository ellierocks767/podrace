# Why two PC games stay the same

In co-op both PCs run the whole game and send each other only their controllers. That works if a game
step gives the same result on both, and if rollback puts back everything a step changed. This page
lists what a step reads and writes in the Japanese 1.0 `LegoStarwars.exe`, and what Podrace does
about each. Desync repair is the fallback for whatever the lists miss.

Addresses are the game's own. They come from a disassembly of the whole program and the PC symbol
map in lsw1-decomp (`build/pc_analysis/pc_jp_symbols.tsv`). A list made from the code finds what tests don't: the
`rand()` seed below was missing from rollback, and no automated run had ever shown it.

## What a step reads

| Input | Where the game reads it | How it is made the same |
|---|---|---|
| Frame time | `51f430`, called from `453be6`, `454f8b`, `4587ff`, `48ebd1` | Always 1/60 s (`fixed_step`) |
| `GetTickCount` | `4fe81c`, `4fe859`, `4fe8f0` (saving); `529080` and `5290a0` in the menus | Counted from game steps (`menu_clocks`) |
| `GetTickCount` | `529090`, only from the dialog for changing buttons (`4b4670`) | The dialog doesn't open in co-op (`synced_controls`) |
| `QueryPerformanceCounter` | `53a0e0` (sound, and the frame timing replaced above), `53a8a0` (starting Direct3D), `53df10` (movies) | Not read by the game's logic |
| Random numbers | Six seeds: `76b024`, `77a51c`, `77a624`, `789db0`, `798d5c`, `2c1b588` | Same start, and all saved for rollback |
| Controllers | `read_pad` | Both games get the pads they agreed on. Direct key reads at `41e7b2` and `45dbc0` are off |
| Loads in the background | One worker thread (`40120e`); `4188c5`, `41df4a`, `451c63`, `45382d` ask for files | Loaded on the frame that asks (`load_now`, `skip_worker`) |
| Character animation bytes | `4f5480` calls `NuFileLoadBuffer` | Reuse complete loose-file reads by exact path for this game process. Each load still fills the game’s own buffer on the requesting frame. As with rollback, keep the installed assets unchanged during play. |
| Whether a sound has loaded | `4e63e0` | Always yes (`stream_ready`). Level music doesn't open |
| Movies | `53cee1` | Skipped |
| Whether the window is active | `775aa0` | Always active (`keep_active`), because drawing uses random numbers |
| Addresses | Pointers in the game's own memory | The arena is at `0x20000000` in both |
| Who can be pushed | 64 flags that `432a80` passes to `4d2e10` and `4d38c0` without filling them in | Set to what the game usually finds there (`push_apart`); see below |
| Attachment points of some characters | 16 KB of joint matrices that `416a40` leaves on the stack without filling them all in | Cleared before each draw (`clear_joints`). Room 9, Invasion of Naboo's second, has such a character |
| Resolution, settings, graphics card | Drawing only | `all_effects` draws the same things on both; `--unlike` tests it |

The remaining clocks and sleeps are in the C runtime's start-up, D3DX, the sound thread and the movie
player. There is no `rdtsc` and no `timeGetTime`. The game has two threads of its own: the file worker and
sound.

`rand()` (`632399`, seed `789db0`) has one caller, `4c50af` in a function that moves particles
(`4c5050`). The seed sits among the C runtime's variables, which Podrace otherwise leaves alone.

### Who can be pushed

When two characters overlap, `4d2e10` moves them apart, and a flag for each says whether it stays put.
The caller, `432a80`, never sets those flags, and neither does the GameCube's (`80128D58`). The game
uses what earlier calls left on the stack. Logged over long runs in three rooms, that is the same almost
every time: the first and seventh characters can be pushed and the rest can't, so Player 1 gives way
and Player 2 doesn't.

The fifth depends on what was drawn and on what Podrace itself called. It was set in co-op and clear while
a replay played, so a recording of two linked games could drift from the run: a character was pushed in one and not in the
other. Podrace passes fixed flags with the usual values, in co-op, recordings and replays.

### Intel and AMD

Adding, multiplying, dividing and square roots are exact on both. The x87 functions such as `fsin` and
the approximate SSE and 3DNow! instructions are not, so every one in the program was looked up:

| Instruction | Where | Result |
|---|---|---|
| `fsin` | `4a5e28`, fills the sine table at `338fc20` | Podrace fills it instead (`trig_table`) |
| `fsin`, `fcos`, `fptan` | `4b29a2`, `4b29fc`, `4b2dae`, the camera | Replaced (`camera_math`) |
| `fyl2x` | `4a62ec`, `4e6e86`, `4e6ead` | Volume and movies only |
| The rest, and every `rcpps`, `rsqrtps`, `pfrcp` and `pfrsqrt` | D3DX, from `541000` up | Used for shadows, debris and screen drawing |
| `log` and `pow` in the C runtime (`632820`) | `4a63f0`, `4e7e60`, D3DX | The SSE2 version, which is exact arithmetic, on every PC |
| `cpuid` | `52be43` | One flag is read (`3017560`), by drawing code (`4b1f30`) |

`pin_fpu` sets the same rounding and precision before every step. This has **not** been confirmed by a
recorded run between an Intel and an AMD PC.

## What a step writes

The program has one writable section, and its heap. Every page of the heap arena is watched and saved
when written. `terrain.c`'s blocks outside the arena are saved too. For the section, `image[]` in
[snapshot.c](../Launcher/pc/snapshot.c) lists what is saved. The 623 variables between its ranges were
sorted by what uses them, and the unclear ones read by hand.

Four were missing, and are saved since `LINK_COMPAT` 87:

| Variable | What it is | What could go wrong |
|---|---|---|
| `789db0` | The seed of `rand()` | Particles move differently after a rollback |
| `2ee1a64` | The clock of one system of timed animations (`4f0240`) | An event fires twice or never, because a replay moved the clock twice |
| `2f53e08` | The same for a second system (`50fd40`) | The same |
| `2f53df4` | How many entries the table at `33237c0` has | The table goes back and its length doesn't |

The rest are left out for these reasons:

| Variables | Why |
|---|---|
| `7a5380` | Counts drawn frames. Only its difference is used, and that is saved (`799600`) |
| `2fca074` | Never read |
| `3385d20`, `3015040` | Written before they are read, every time |
| `2c006c0`, `2ee1a54`, `2ee6304`, `2ee6320`, `2f52100`, `2c13fec` | Set by a load, which rollback never crosses |
| `3014d54`, `3015070`–`3017560`, `2ee1838`–`2ee2238`, `3312700`–`331f82c`, `338f7e0`, `77c0d4`, `2fcb578`–`2fcbae4` | Drawing: Direct3D objects, texture animation, text and queues |
| `2c1c028`, `2e144c8`, `2e14cf0` | Sound |
| `300a000`–`300a0ff`, `2c005f8`–`2c00688` | Screen and device settings |
| `78afc0`, `2f519f8`, `77c2a8`–`77c2b8`, `3015000`–`301503f` | File loader, file parser and heap bookkeeping during loads |
| `775aa0` | Whether the window is active; see above |
| `3291400`–`3293aff`, `+30` of an entry | Where a collected stud flies to on the counter. It is worked out from the screen's size, so its last bits can differ between two PCs. Only drawing reads it |
| `789da0`–`78afc0` apart from `789db0`, `33afce0` up | The C runtime |

## When they differ anyway

[Repairing a desync](../Launcher/README.md#repairing-a-desync) covers how. In short: a difference in a room
is repaired in that room. Before a load or a save, both games first compare every step up to it. One
in a cutscene or the opening crawl, where there is nothing to repair from, is repaired as the next room
begins.

A repair in real play is a bug. File an issue with both logs, and add the cause here.

## What isn't covered

- `pair.py --rooms` has opened every playable room of all three episodes with random inputs and the sync
  test, about 25 seconds each. Later parts of a room, such as its boss or its ending, may not have run.
- With `--room-frames`, the intros, outros and endings of all three episodes have played through into the
  next room or the diner, with ordinary rollback but not the sync test.
- The variables were sorted from the disassembly, not from matched decomp source. Functions that
  lsw1-decomp hasn't named were read as machine code.
- Reads of memory that was never written were not searched for. Both games use the same addresses and
  load the same files in the same order, so such a read should see the same bytes, but that is an
  argument and not a check.
- No recorded Intel against AMD run.
