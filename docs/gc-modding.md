# Making a mod for the GameCube version

Podrace's mods for the US GameCube release of LEGO Star Wars (`GL5E4F`) are small C programs compiled to
PowerPC code. They ship inside Podrace and stay off until a player ticks them on the launcher's **Mods**
page, alongside Gecko codes. A mod can also be [packed into one file](#share-it) that players import on
the **Mods** page, without waiting for a release and without the 3,264-byte Gecko code limit.

GameCube mods work only in Podrace, not on a GameCube console or in other Dolphin builds. Podrace loads
them into an extra 1 MiB region of its snapshot memory so rollback, save states and replays keep them in
sync. GameCube mods cannot replace textures yet. **Put nothing of the game's code, data or files in a mod
or pull request.**

This guide goes from an idea to a packed file or a pull request. Someone who has never seen this
repository, or an agent, can follow it with nothing else and a copy of the game.

A mod is one folder in `Launcher/gc/mods`. Its folder name is the mod's id.

| File | What it is |
| --- | --- |
| `mod.json` | Name, author, version, one line on what it does, and whether it changes gameplay |
| `README.md` | What it does and the evidence: every game address the code uses and what is there |
| `mod.c` | The code |
| `*.h` | Optional local header files in the same folder |

[`Launcher/gc/modkit.py`](../Launcher/gc/modkit.py) does the rest. `python3 modkit.py --help` lists its
commands.

## What you need

- Python 3 on 64-bit Linux, Windows or macOS (x86-64 or ARM64). No devkitPPC or system clang is needed.
  The first build downloads a pinned `ziglang` 0.14.1 compiler wheel into `Launcher/target` and checks its
  SHA-256. The same source produces the exact same bytes on every platform and in any folder.
- Your own copy of the stock US GameCube game (`GL5E4F`), as a disc image (`.iso` or `.rvz`) or an
  extracted `main.dol`; `modkit.py test` needs the disc image. A compressed disc (`.rvz`) needs
  `DolphinTool`, which comes with [Dolphin](https://dolphin-emu.org/download/) and is called `dolphin-tool`
  on Linux. Put it on `PATH` or set `DOLPHIN_TOOL` to its path. It runs once, with 1 GB of temporary space,
  to extract `main.dol` into a local cache under `Launcher/target/gc-mods`. `modkit.py` checks `main.dol`'s
  SHA-256 and never changes your disc.
- LLVM's `llvm-mc` on `PATH`, only for `modkit.py code` (PowerPC disassembly).
- Podrace's emulator, only for `modkit.py test`: `podrace-emu`, beside the launcher in a
  [release](https://github.com/ellierocks767/podrace/releases) that has GameCube mods, or
  `dolphin-emu-nogui` from [your own build](../Launcher/README.md#building). Point `--emulator` or
  `PODRACE_GC_EMULATOR` at it.
  Tests run headless and play no sound (`Dolphin.DSP.Backend=No Audio Output`).

```sh
export PODRACE_GC_GAME="/path/to/LEGO Star Wars - The Video Game (USA).rvz"
export PODRACE_GC_EMULATOR="/path/to/podrace-emu"
cd Launcher/gc
python3 modkit.py build
```

## Choose the kind of change

Take the first one that fits.

| What you want | Use | Example |
| --- | --- | --- |
| Show something, or react to buttons | `step`, `draw`, the mod's own memory | [practice-hud](../Launcher/gc/examples/practice-hud) |
| Change what one of the game's functions does | `MOD_WRAP`, or `MOD_CALL` for a single caller | [moon-gravity](../Launcher/gc/examples/moon-gravity) |
| Change a few instructions or constants | `MOD_WORDS`, when a few words are all there is to it | `mod.h` |
| Point a game table entry at data in your mod | `MOD_POINTER` | `mod.h` |

Prefer real C code wrapping a named function over raw `MOD_WORDS`. C can be read, reviewed and changed
later. To build or change an example, [copy it](#write-it) first.

## Find the place in the game

[`gc-functions.tsv`](gc-functions.tsv) lists the functions and data from
[lsw1-decomp](https://github.com/ellierocks767/lsw1-decomp) (`config/GL5E4F/symbols.txt`): names and
addresses only, with no bytes from the game. You do not need a checkout of `lsw1-decomp` to search them.

```sh
python3 modkit.py find gravity           # by part of a name, a GameCube address, or a PC address
python3 modkit.py code ApplyGravity      # the function's PowerPC code and a ready MOD_WRAP line
python3 modkit.py uses ApplyGravity      # what calls it, reads it, or stores its address
python3 modkit.py code 0x800e6b2c --near 8  # a few lines around one instruction
python3 modkit.py data 0x80409410 0x20   # a table or constant as hex, text, ints, floats and names
python3 modkit.py text "Gravity"         # find ASCII text inside main.dol
```

When `find` sees an address that [`pc-functions.tsv`](pc-functions.tsv) matches between GameCube and PC,
it prints the PC address and match confidence alongside the GameCube entry.

If nothing has the name you want:

- Look for its neighbours. Start from a function that must be involved, and follow `code` and `uses`.
- Look for its text with `modkit.py text`, then follow `uses` on that address. Most on-screen text comes
  from files on the disc rather than `main.dol`.
- Read the matching source in `lsw1-decomp`, which uses the same `GL5E4F` addresses.
- Read the Evidence tables of the mods in [`Launcher/gc/mods`](../Launcher/gc/mods). They cover the HUD,
  menus, fades and room changes.
- Look at what Podrace already uses in `Launcher/gc/runtime/runtime.c`,
  `Source/Core/Core/Orca/Games/Lsw1/DropOut.cpp` and `Tools/podrace/lsw1-nametags/nametags.c`.
- `uses` finds direct branches, small-data accesses through `r2` and `r13`, nearby `lis` + low-half pairs,
  and 4-byte pointer tables. Indirect calls through a register or vtable can be missed.

These are the values most mods start from. All of them have been checked in `GL5E4F`:

| Data | GameCube | What it is |
| --- | --- | --- |
| The level | `0x80409410` | A pointer, or null between rooms. The room's number is at `+0x198`. |
| Players who are in | `0x80409004`, `0x80409008` | Pointers to the objects of players who have joined, the first of them first. **If only Player 2 has joined, `0x80409004` is Player 2's.** Null when nobody is in or between rooms. |
| Player 1 and Player 2 | `0x801d5338`, `0x801d533c` | `gPlayer1Pointer[2]`, always in that order. Each can exist without having joined: bit `0x01000000` of the `uint32_t` at `+0x20c` says who has. Use these when it matters which player it is. |
| An object | | Position at `+0x6c`, three floats with height in the middle. Upward speed at `+0x7c`. |
| A player's hearts | | On the player's object: a signed byte at `+0x1085`, and the most they can have at `+0x1084`. |
| The room asked for | `0x804093b0` | A room number, or -1. Writing one here goes to that room. |
| The open menu | `0x80408a24`, `0x803d906c` | `gMenuDepth` (index into `gMenuStack`, entry size `0xe0`). The `int16_t` at `+0x14` is `-1` when no menu is open. |
| Paused | `0x8040912c` | 0 when it isn't. |
| Cutscene | `0x8040afac` | 0 when there is none. |
| Length of a step | `0x80408e9c` | A float, in seconds. |

**A name isn't a signature.** PowerPC passes integer and pointer arguments in `r3` through `r10`, and
floats and doubles in `f1` through `f8`. Return values go in `r3` or `f1`. Before wrapping a function,
check these with `modkit.py code` and `modkit.py uses`:

- Which registers (`r3`..`r10`, `f1`..`f8`) the function reads before setting them.
- What each argument holds and whether pointers can be null, by checking two or three callers.
- That its first instruction is not a branch and that nothing jumps back to its first instruction.
  `MOD_WRAP` moves the first instruction to a trampoline; both `modkit.py` and the loader refuse a branch
  there. Use `MOD_CALL` at a caller instead.

## Write it

```sh
python3 modkit.py new low-gravity                      # from the template
python3 modkit.py new low-gravity --from practice-hud  # or from an example
python3 modkit.py new low-gravity --from moon-gravity
```

Fill in `mod.json`:

```json
{
  "name": "Low gravity",
  "author": "You",
  "version": "1.0",
  "about": "One line for the Mods page on what the player will notice.",
  "changes_game": true
}
```

Set `changes_game` to `false` only if the mod does not change gameplay. In a room it runs for both players
either way (see [How GameCube co-op works](#how-gamecube-co-op-works)).

The build checks each folder and explains what is wrong:

- The folder id has up to 40 lowercase letters, digits and hyphens, like `moon-gravity`.
- Keep only `mod.json`, `README.md`, `mod.c` and optional local `.h` files, all flat in the folder. No
  subfolders, PNGs, extra `.c` files, symlinks, or built `mod.gcm` files. Local header names must differ
  even case-insensitively on Windows and cannot shadow kit headers (`mod.h`, `stdio.h`, `string.h`,
  `stdint.h`, `stddef.h`, `stdarg.h`).
- `name` has up to 40 characters, `author` 60 and `about` 200, without quotes, backslashes or line breaks.
  `version` is like `1.0` or `1.0.2`. `mod.json` must be under 64 KiB.
- `mod.c` is compiled as freestanding C11 with `-Wall -Wextra -Werror`. No inline assembly, no headers
  outside the folder and the kit's headers, and no `__DATE__`, `__TIME__` or `__TIMESTAMP__`.
- Available C routines (declared in [`Launcher/gc/include`](../Launcher/gc/include) and linked in from
  `lib.c` only when used): `memcpy`, `memmove`, `memset`, `memcmp`, `memchr`, `strlen`, `strcmp`,
  `strncmp`, `strncpy`, and `snprintf` (`%d %i %u %x %X %c %s %f %%` with width, precision, `-` and `0`).
  For maths, `__builtin_fabsf` works. `__builtin_sqrtf` does not, as there is no `sqrtf` to link; write your own as input-display does.

[`Launcher/gc/mod.h`](../Launcher/gc/mod.h) is the whole interface, with a comment on each part. In short:

- **Changes** go in a `static const ModChange changes[]` array passed to `MOD_CHANGES(changes)`. Every
  address and size is a multiple of 4 in `0x80003100`..`0x81800000`. `modkit.py code` prints a ready
  `MOD_WRAP` line. `modkit.py build --game ...` checks every stock word against `main.dol` and refuses two
  mods that change the same word.
- **Reserved addresses:** `modkit.py` refuses changes to `0x800a137c` and `0x800a1464`, because Podrace's
  runtime takes those two calls to drive `step()` and `draw()`. At boot, Podrace also refuses any mod that
  clashes with its own patches (`Data/Sys/Orca/GL5E4F.patches`, `GL5E4F.fastloads.patches`, `0x80025c0c`,
  and nametags), another mod, or an enabled Gecko code.
- **`start`** runs once just before the first step, after the game has loaded and your memory is zeroed.
- **`step`** runs just before each step of the game, with both players' pads (`ModStep`). On a GameCube
  controller, `MOD_JUMP` is A, `MOD_ATTACK` is B, `MOD_SPECIAL` is X, `MOD_TAG` is Y and `MOD_PAUSE` is
  Start (with `MOD_L`, `MOD_R` and `MOD_Z` for the triggers and Z).
- **`draw`** runs after the game draws its HUD, on a 640 by 480 virtual screen from the top-left corner.
  `mod_text` uses the game's font (UTF-8; characters missing from the font show as `?`, and `~` before a
  digit changes colour). It also has the game's coloured button prompts: `MOD_GLYPH_A`, `MOD_GLYPH_B`,
  `MOD_GLYPH_X` and `MOD_GLYPH_Y`. Use those, and copy no game art into a mod. `mod_box` draws a flat translucent
  rectangle. `mod_text_width` measures text in that 640-wide coordinate space. `draw` must not change game
  state.
  As a pause starts, the game keeps one picture as the menu's backdrop, and `0x80407f5c` is nonzero while
  it draws that one. Return from `draw` then if your mod shows something that moves or counts, or the old
  picture shows through behind it.
  The game writes hints across the bottom of the screen, from about 369 to 463 down. `0x80409570` is nonzero
  from the start of a hint's fade in to the end of its fade out, so keep clear of
  them or move what you draw there while it is set. input-display hides them instead, by skipping the call
  that draws them, at `0x800d85c4`. room-timer hides them too. Two mods can't change the same word, so it wraps
  the function, `0x800d8b70`, and returns early only when `__builtin_return_address(0)` is `0x800d85c8`, just
  after that call. The function has one other caller, for a line on the save screen, which should still draw.
  Something beside the portraits should come and go with them. The float at `0x8040a6bc` goes from 0 to 1
  as they slide in, and [input-display](../Launcher/gc/mods/input-display)'s Evidence table says when the
  game draws them.
- **`mod_player_name`** returns the players' room names (0 for Player 1, 1 for Player 2), or `"P1"` and
  `"P2"` without names.
- **`mod_log`** writes a line to Podrace's rollback log (`GameCube mod: ...`). Lines written during a
  re-simulated rollback frame are dropped automatically.
- **Memory** is one struct declared with `MOD_KEEP(State, state)` and hooked up with `MOD_MEMORY(state)`.
  Maximum size is 64 KiB (`MOD_MEMORY_MAX`). All enabled mods and Podrace's runtime share a 1 MiB region.
- **`MOD_VALUE` and `MOD_GAME`** read or write game memory and call known game functions. `modkit.py`
  refuses calls to addresses that are not functions in `gc-functions.tsv`, and refuses indirect function
  pointers other than `MOD_ORIGINAL` and `mod_api`.

### How GameCube co-op works

In a GameCube room, Podrace runs the full emulated console on both sides and checks all of RAM against
checksums.

- **Both players run the mods the host has on,** even those with `changes_game` set to `false`. On PC,
  look-only mods are each player's own choice. The guest ticks nothing but needs the same build of each mod.
- Everything a mod remembers must live in its `MOD_KEEP` struct. Podrace snapshots and restores it with
  every rollback, save state and replay. `modkit.py` refuses mutable globals (`.data` and `.bss`).
  Read-only tables can be `static const`.
- Do not store absolute pointers inside `MOD_KEEP` that assume a fixed load address. A mod's load address
  changes depending on which other mods are enabled.
- `draw` must change nothing in game memory, including anything that advances the game's RNG.
- Objects come and go. Player and level pointers are null between rooms, so check them before reading.

### Evidence

`README.md` must have a `## Evidence` section containing a Markdown table that names every game address
(`0x80000000`..`0x817fffff`) used anywhere in `mod.c` or your local `.h` files. `modkit.py build` stops if
any address is missing. Include struct offsets and what you checked with `modkit.py code` or `data` so a
reviewer can verify every line.

## Porting between PC and GameCube

`Launcher/gc/mod.h` mirrors [`Launcher/pc/mod.h`](../Launcher/pc/mod.h) so a mod's logic can move between
the two versions with minimal changes. See [`docs/pc-modding.md`](pc-modding.md) for the PC side.

What changes when porting:

- **Addresses:** Look up the matching address with `python3 modkit.py find <name-or-pc-address>`. For any
  `partial` or `unverified` match, read the PowerPC code with `modkit.py code` to confirm it is the same
  function or global.
- **Struct offsets:** Fields can sit at different offsets between GameCube and PC. For example, an object's
  position is `+0x6c` on GameCube (`+0x68` on PC), upward speed is `+0x7c` on GameCube (`+0x78` on PC),
  and the joined flag is bit `0x01000000` at `+0x20c` on GameCube (bit `0x80` at `+0x204` on PC). Always
  verify offsets in the GameCube code instead of copying them from PC.
- **Big-endian PowerPC:** GameCube is 32-bit big-endian, whereas PC is little-endian x86. Byte-swapped
  bitfields or byte-array reads need care, and every PowerPC instruction is a 4-byte aligned word. Use
  `MOD_WORDS` instead of PC's `MOD_BYTES`.
- **Wraps and calling conventions:** PC uses x86 `cdecl`, `stdcall` and `thiscall`; GameCube uses PowerPC
  EABI (`r3`..`r10`, `f1`..`f8`), so no calling-convention attribute is needed on hooks. `MOD_WRAP` takes
  the single 4-byte stock instruction word instead of a byte count and byte list, and cannot wrap a function
  whose first instruction is a branch (use `MOD_CALL` at its callers instead).
- **Drawing and rooms:** `mod_drawn_at` is provided as a no-op on GameCube so shared drawing code compiles.
  In a GameCube room, both players run the host's mods, even when `changes_game` is `false`.
  GameCube mods do not support `textures/` yet.

## Test it

Build first (with `--game` so stock words are checked against your `main.dol`):

```sh
python3 modkit.py build low-gravity
```

Then run it headlessly in Podrace's emulator:

```sh
python3 modkit.py test low-gravity
```

That builds the named mod (or several mods named together), writes a private `ORCA_GAME_MODS` list (see
[`Launcher/gc/FORMAT.md`](../Launcher/gc/FORMAT.md)), and runs two checks with no audio output:

1. **Solo with rollback sync testing** (`--mode solo`): plays through the scripted pad file while
   re-running rollback windows (`YG_SYNCTEST=2`), failing if RAM differs on any re-run frame.
2. **Two-player linked room** (`--mode pair`): runs both ends of a local loopback link through
   `Tools/podrace/rollback-benchmark.py` with the same mods, verifying both players stay in sync on every
   confirmed frame and RAM checksum.

By default `--mode both` runs one after the other. To save time, run `--mode solo` and `--mode pair` at once
in two terminals. Both use `Tools/orca/inputs/lsw1-diner-coop.txt` for 2,400 frames (booting into Dexter's
Diner around frame 1,350, then pressing random buttons from frame 1,800) and save screenshots at frames
1,500, 2,000 and 2,250. **Player 2 never joins in it.** If your mod shows or changes anything for Player 2,
or matters outside the diner, [write your own pads](#play-your-own-pads).

Useful options:

- `--stock`: also run solo without mods so you can compare screenshots side by side.
- `--shots 1500,1995` or `--shots none`: choose which frames to capture, or skip screenshots.
- `--input path/to/pads.txt`: run your own scripted pad file to reach a specific room or action.
- `--frames 3000`: extend or shorten the run (at least 120 frames).
- `--backend Null`: use the Null video backend with `--shots none` on a headless machine without Vulkan.

### Play your own pads

Copy `Tools/orca/inputs/lsw1-diner-coop.txt`, add lines, and name the copy with `--input`. This line has
Player 2 join in the diner:

```text
1900 1903 2 START          # frames 1900 to 1903, port 2
```

These go to room 4, in *Negotiations*, where both players soon lose hearts. Use `--frames 3900` and
`--shots 3380,3500,3700`:

```text
poke 1550 0x804093b0 4     # ask for room 4
mash 2900 3130 1 40 START  # leave the opening crawl
3400 3403 2 START          # Player 2 joins
peek 3400 99999 0x801d533c # log this word in run.log whenever it changes
```

The PC guide [lists the room numbers](pc-modding.md#test-it). `poke` and `peek` take a word's address, and
`poke` is a quick way to set up what you want to test. The top of
[`Harness.h`](../Source/Core/Core/Rollback/Harness.h) explains every kind of line.

### Prove that it works

**A passing sync test proves determinism, not that the mod had any effect.** Always verify the change
itself:

- Look at the screenshots in the folder that `modkit.py test` prints, comparing with `--stock` when the
  change is visible.
- For changes that pictures cannot show, add temporary `mod_log(...)` lines, run `--mode solo`, inspect
  `GameCube mod:` lines in `solo/run.log`, and remove the debug logging before packing or committing.

## Share it

```sh
python3 modkit.py pack low-gravity
```

That writes `Launcher/target/gc-mods/low-gravity.zip` (or the file named by `-o`), containing
`low-gravity/{mod.json,mod.c,<headers>,README.md,mod.gcm}`.

Players add the `.zip` on the [launcher](https://github.com/ellierocks767/podrace/releases)'s GameCube
**Mods** page, with **Add → Full mod from a file…**. Do that yourself before you share it: check the name and
description, tick the mod and play. It must be off until ticked.

- **Reproducible builds:** `modkit.py pack` writes an uncompressed ZIP with fixed timestamps and normalized
  line endings, built by the pinned compiler. Two people packing the same source get the exact same `.zip`
  and `mod.gcm` SHA-256.
- **Rooms:** The host's mods run for both players. The other player doesn't turn them on, but needs the
  exact same `.zip`: the launcher compares the whole file. Send them yours, or let them pack the same source.
- Podrace never sends mods to other players or downloads them.
- The `.zip` includes `mod.c` and `README.md`, so anyone can read what a mod does before importing it.
  GameCube mods run inside the emulated GameCube, not as native code on the host PC.
- A packed file keeps working across Podrace releases until `MOD_INTERFACE` in `mod.h` goes up. Then pack
  it again.
- If your mod later ships with Podrace under the same id, the shipped copy replaces the imported file.

## Send it

To add a mod to Podrace itself, work on a branch, in your own fork if you can't push here:

1. Check stock words and cross-mod conflicts against your disc, and pack every shipped mod:

   ```sh
   python3 modkit.py pack --shipped
   ```

   That updates `Data/Sys/Orca/Mods/GL5E4F/<id>.zip` for every folder in `Launcher/gc/mods`.

2. Run the exact checks that CI runs, from `Launcher/gc`:

   ```sh
   python3 mods-test.py
   python3 modkit.py check
   ```

3. Run `python3 modkit.py test <id>` (both solo and two-player pair) and verify the screenshots or
   measurements.
4. Commit your folder in `Launcher/gc/mods/<id>/` and its packed file `Data/Sys/Orca/Mods/GL5E4F/<id>.zip`
   as `feat(gc): add the NAME mod`. Put nothing of the game's in the commit.
5. Run `Tools/podrace/check-link-compat.sh` from the top of the repository. It only sees what is committed,
   and a packed mod counts as a co-op change. If it asks, raise `LINK_COMPAT` in `Launcher/proto/src/lib.rs`
   by one and commit that too.
6. Open a pull request against `main` containing:
   - what the mod does and who it is for;
   - the `modkit.py test` output (solo re-run frames matched and two-player confirmed frames in sync).
     GitHub CI has no copy of the game, so CI runs `mods-test.py` and `modkit.py check`, while disc and
     sync checks happen locally;
   - a screenshot or measurement proving the mod works;
   - complete `Evidence` in `README.md`, plus any newly verified addresses or struct offsets to contribute
     back to `lsw1-decomp`.

When you change a shipped mod later, raise `version` in `mod.json`, re-run `modkit.py pack --shipped` and
`modkit.py check`, and test again.

What a reviewer looks for: the evidence is verified against `main.dol`, the change is as small as it can
be, nothing is skipped or altered outside what the mod describes, nothing from the game is included, and
with the mod off nothing differs from stock. Podrace does not rule on whether a mod is allowed in a run;
replays record which mods were on, and the moderators decide.
