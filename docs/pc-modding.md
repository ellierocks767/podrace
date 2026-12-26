# Making a mod for the PC version

Podrace's mods for the Japanese 1.0 PC release of LEGO Star Wars are small C programs, or pictures, that ship
inside Podrace and stay off until a player ticks them. A mod can also be [passed around as a file](#share-it)
before it's part of Podrace, or without ever being. This guide goes from an idea to a pull request. An agent can
follow it with nothing but this repository and a copy of the game. The GameCube version has [its own](gc-modding.md).

A mod is one folder in [`Launcher/pc/mods`](../Launcher/pc/mods). Its name is the mod's id.

| File | What it is |
| --- | --- |
| `mod.json` | Name, author, version, one line on what it does, and whether it changes the game or only its look |
| `README.md` | What it does and the evidence: every address the code uses and what is there |
| `mod.c` | The code |
| `textures/` | Pictures that replace the game's own |

`Launcher/pc/modkit.py` does the rest. `modkit.py --help` lists its commands.

## What you need

- 64-bit Linux with Python 3 and Wine. modkit downloads the compiler the first time, about 100 MB (600 unpacked), into
  `Launcher/target`. On another system put [llvm-mingw](https://github.com/mstorsjo/llvm-mingw/releases) on
  `PATH` yourself; only Linux has been tried.
- Your own copy of the game: the stock Japanese 1.0 `LegoStarwars.exe` with its files around it. modkit checks it
  and never changes it. Tests run on copies.
- A graphical desktop for the tests. They open two game windows and play no sound.
- Pillow (`pip install pillow`), only for textures.

```sh
export PODRACE_PC_GAME="/path/to/LegoStarwars.exe"
cd Launcher/pc
python3 modkit.py build
```

## Choose the kind of change

Take the first one that fits.

| What you want | Use | Example |
| --- | --- | --- |
| Show something, or react to buttons | `step`, `draw`, the mod's own memory | [practice-hud](../Launcher/pc/examples/practice-hud), [nametags](../Launcher/pc/mods/nametags) |
| Change what one of the game's functions does | `MOD_WRAP`, or `MOD_CALL` for a single caller | [moon-gravity](../Launcher/pc/examples/moon-gravity) |
| Turn on or off something the game already has | `MOD_BYTES`, when one instruction or value is all there is to it | [endless-hearts](../Launcher/pc/examples/endless-hearts) |
| Change how something looks | Pictures in `textures/` | [test-card](../Launcher/pc/examples/test-card) |

Prefer real code to changed bytes. C that wraps a named function can be read, checked and changed later.
[baby-menu](../Launcher/pc/mods/baby-menu) is a finished mod that uses three of these.

## Find the place in the game

[`pc-functions.tsv`](pc-functions.tsv) lists the functions and data that
[lsw1-decomp](https://github.com/ellierocks767/lsw1-decomp) has matched between the GameCube and PC versions.

```sh
python3 modkit.py find gravity          # by part of a name, or by an address of either version
python3 modkit.py code ApplyGravity     # the function's code
python3 modkit.py uses ApplyGravity     # what calls it, or reads it if it's data
python3 modkit.py code 0x4312df --near 8 # a few lines around one place in a long function
python3 modkit.py data 0x773f68 0x34    # a table or a constant: as numbers, text and addresses
```

Each match has a confidence. `confirmed` and `strong` can be relied on for **which** function it is. For
`partial` and `unverified`, read the code first and make sure it does what the name says. Then write in your
README what you read, with the confidence `read`.

If nothing has the name you want:

- Look for its neighbours. Start from a function that must be involved, and follow `code` and `uses`.
- Look for its text. `modkit.py text "LEGO Options"` shows where the program keeps those words, and `uses` on that
  address shows the code that needs them.
- Read the function in lsw1-decomp's source, which has GameCube addresses, then find those with `find`.
- Look at the values Podrace already knows: [`pc-determinism.md`](pc-determinism.md), `Launcher/pc/hooks.c` and
  `Launcher/pc/audit.c`.
- `uses` finds only fixed addresses. A function that nothing calls is often in a table, or handed to
  another function: `uses` then says what names it.

These are the ones that most mods start from. All of them have been read in the PC game:

| Data | PC | What it is |
| --- | --- | --- |
| The level | `0x7731fc` | A pointer, or null between rooms. The room's number is at `+0x198`. |
| Players who are in | `0x78b2b4`, `0x78b2b8` | Pointers to the objects of those who have joined, the first of them first. **If only Player 2 has joined, the first one is Player 2's.** Null where there is nobody, and between rooms. |
| Player 1 and Player 2 | `0x78b294`, `0x78b298` | Always in that order. Each can be there without having joined: bit `0x80` of the object's `+0x204` says who has. Use these when it matters which player it is. |
| An object | | Position at `+0x68`, three floats with height in the middle. Upward speed at `+0x78`. Hearts at `+0x1071`, and the most it can have at `+0x1070`. |
| The open menu | `0x77b248` | 0 when there is none. |
| Paused | `0x78b348` | 0 when it isn't. |
| Cutscene | `0x32a02e8` | 0 when there is none. |
| Length of a step | `0x32956a4` | A float, in seconds. |

**A name isn't a signature.** The decomp has the function's name, but its arguments can be guesses. Before you
wrap one, check these in the PC code:

- How many arguments it takes. `code` counts what the callers put on the stack.
- Whether it takes any in registers. Look for one that is read before it is set. C can't pass those, so
  wrap another function or use `MOD_CALL` elsewhere.
- What each argument is, and whether it can be null. Look at two or three callers.
- Whether anything jumps back into its first few instructions. `MOD_WRAP` moves those, and can't notice.

## Write it

```sh
python3 modkit.py new low-ceiling                      # from the template
python3 modkit.py new low-ceiling --from moon-gravity  # or from an example
```

Fill in `mod.json`:

```json
{
  "name": "Low ceiling",
  "author": "You",
  "version": "1.0",
  "about": "One line for the Mods page on what the player will notice.",
  "changes_game": true
}
```

`changes_game` is `false` only if the game plays out exactly the same with the mod on. The test checks that.
In a room, both players need the same mods that change the game, and each chooses the others alone.

The build checks each folder, and says what is wrong:

- It holds only `.c`, `.h`, `.json` and `.md` files, and PNGs in `textures/`. Keep a script that draws your
  textures somewhere else.
- `name` has up to 40 characters, `author` 60 and `about` 200, without quotes, backslashes or line breaks. `version` is
  like 1.0 or 1.0.2.
- `mod.c` calls only what is in `mod.h`, and the C functions for memory and text that `CALLS` in
  [`mods.py`](../Launcher/pc/mods.py) lists. For maths use what the compiler has built in, such as `__builtin_sqrtf`
  and `__builtin_fabsf`.

[`mod.h`](../Launcher/pc/mod.h) is the whole interface, with a comment on each part. In short:

- **Changes** go in an array. `modkit.py code` prints the finished `MOD_WRAP` line for a function. Podrace checks the
  stock bytes at every place, and names the mod if they don't match or if another mod changes them too.
  If `code` says that the function takes its arguments off the stack itself, both the hook and the `MOD_ORIGINAL` need
  `__attribute__((stdcall))`, or `thiscall` if the first argument is in `ecx`.
- **`step`** runs just before each step of the game, with both players' buttons. There are 60 steps a second. Menus and pauses have
  steps too. Loading screens have none, so frame numbers can skip. `MOD_L` and `MOD_R` are Free Play's switch left
  and right.
- **`draw`** runs each time a step is shown, in levels and in the diner. `mod_text` uses the game's font, which lacks
  some characters: é shows as `?`, and a `~` before a digit is a colour code. The screen is always 640 by 480.
  To draw at a character, project its place in the world as [nametags](../Launcher/pc/mods/nametags) does, after
  `mod_drawn_at`, so it doesn't shake in a room.
- **`mod_player_name`** gives the players' names in a room or a replay, and P1 and P2 without one. To see names in a
  test, set `PODRACE_PC_NAME_P1` and `PODRACE_PC_NAME_P2`.
- **Memory** is one struct, named with `MOD_KEEP`. It starts out zeroed.
- **`MOD_VALUE` and `MOD_GAME`** read or write a value of the game's, and call one of its functions.

### What keeps co-op working

In a room both PCs run the whole game and only send each other buttons. When the other player's buttons
arrive late, Podrace goes back some steps and runs them again. So the same step has to give the same
result every time, on both PCs:

- Everything the mod remembers goes in its `MOD_KEEP` struct, which Podrace puts back together with the
  game. The build refuses any other variable. Tables that never change can be `static const`.
- Don't keep pointers to anything of the mod's own in it.
- No clocks, files or outside random numbers. Count steps for time. The build refuses calls to anything but
  a few plain C functions, such as `memcpy` and `snprintf`.
- `draw`, and any mod with `changes_game` set to `false`, must change nothing in the game. That includes calling a
  function of the game's that uses its random numbers.
- Objects come and go. The pointers to both players are null between rooms.

### Evidence

`README.md` has a table of every address the code uses: the name in the decomp, the PC address, the confidence,
and what you read there. The build stops if one is missing. Include offsets into the game's structs too.
Write it so that a reviewer can check each line with `modkit.py code`.

## Test it

```sh
python3 modkit.py test low-ceiling
```

That builds everything and plays the mod in two linked games, about two minutes in all:

- A scripted game through the diner, *Negotiations* and *Invasion of Naboo*, where every step is taken back and run again.
- The same with a slow connection that loses packets, recorded as a replay and played back.
- For a mod that changes the game, random buttons in rooms 2 and 8. `--rooms` picks other rooms.

A mod that only changes the look is on for Player 2 alone, so the test fails if it changes anything. Name several mods
to test them together.

**Look at the pictures** whose folder it prints. For a mod that only changes the look, Player 1's show the stock
game. For one that changes the game, `--stock` takes the same pictures without it. `--shots` picks the frames:

| Frame | Shows | Frame | Shows |
| --- | --- | --- | --- |
| 900 | The title menu | 2000 | The opening crawl |
| 1400 | The diner | 3300 | *Negotiations* |
| 1480 | Walking in the diner | 3650 | Later in *Negotiations* |
| 3475 | The pause menu | 4000 | *Invasion of Naboo* |

If your mod matters somewhere else, name that room. The game numbers them:

| Rooms | Where | Rooms | Where |
| --- | --- | --- | --- |
| 0–6 | Negotiations | 79–83 | Count Dooku |
| 7–13 | Invasion of Naboo | 84–85 | Episode II ending |
| 14–22 | Escape from Naboo | 86–87 | Battle over Coruscant |
| 23–32 | Mos Espa Podrace | 88–97 | Chancellor in Peril |
| 33–43 | Retake Theed Palace | 98–99 | General Grievous |
| 44–50 | Darth Maul | 100–104 | Defense of Kashyyyk |
| 51 | Episode I ending | 105–110 | Ruin of the Jedi |
| 52–61 | Discovery on Kamino | 111–115 | Darth Vader |
| 62–71 | Droid Factory | 116–118 | Episode III ending |
| 72–75 | Jedi Battle | 119–122 | Bonus |
| 76–78 | Gunship Cavalry | 123 | The diner |

### Prove that it works

**A passing test means the mod is safe, not that it does anything.** The first moon-gravity in this
repository passed every test while changing nothing, because it wrapped the right function with the wrong
arguments.

If the pictures can't show the effect, measure it. The example [probe](../Launcher/pc/examples/probe) writes values to
the log before each step. Copy it, write the values your mod should change, and run it with and without
your mod in the same room. The random buttons are the same each time.

```sh
python3 modkit.py new probe-it --from probe
python3 modkit.py test probe-it --rooms 2 && cp ../target/pc-mods/tests/probe-it-rooms.log stock.log
python3 modkit.py test probe-it low-ceiling --rooms 2
```

Compare the `probe` lines in the two logs, and put what you measured in the README. If the random buttons never
get to what your mod changes, let the probe bring it about: write a value, or call the game's function with
`MOD_GAME`. The probe then changes the game, so set that in its `mod.json`. Delete the copy afterwards.

### Play it

Any Podrace launcher can run your build. Set `PODRACE_PC_RUNNER` to the file that `modkit.py build` prints
and start Podrace. Your mod is on the **Mods** page.

```sh
PODRACE_PC_RUNNER="$PWD/../target/pc-mods/podrace-pc.exe" podrace
```

### Share it

```sh
python3 modkit.py pack low-ceiling
```

That makes `Launcher/target/pc-mods/low-ceiling-1.0.zip`, or the file that `-o` names, which holds your folder and
the compiled code. **Add a mod** on the launcher's
**Mods** page takes it, on Windows and Linux. It starts off, and is marked **Added by you**.

- **In a room, everyone needs the same file** of a mod that changes the game. Send them yours: one that someone
  else packs can differ, even from the same source. **Folder** on the Mods page opens the folder with the file.
- A mod's code can do anything on a player's PC that the player can, and Podrace can't check it. The launcher says so
  before it adds one. Only add files from people you trust. Yours has its source in the file, so people can read it
  first.
- Podrace never sends mods to other players or downloads them.
- Replays list an added mod with its version and the start of its file's SHA-256, and say that it was added from a file.
- A file works in later versions of Podrace too, until `MOD_INTERFACE` in `mod.h` goes up. Then pack it again.
- The id of a mod that ships with Podrace is taken. When yours is merged, the one that ships replaces the file.

## Textures

A mod can replace any plain texture that the game loads from its packed scenes. Each is known by its size and the start of a hash of
its image, so one picture replaces it wherever the game uses it.

```sh
python3 modkit.py textures /tmp/art --only map_e --number
```

That saves the textures from the game's files whose path has `map_e` in it, the diner's here. Levels are in folders
such as `Levels/Episode_I/Chapter_01/Negotiations_a`, and characters in `Chars`. `sheets/` shows
them side by side with their names, and `textures.tsv` says which files have each. `--number` also makes a mod called
`numbers`, which puts a number on every texture so you can see which is where. Run `modkit.py test numbers`, look at the pictures and find
the number in `numbers.tsv`. When you have what you need, delete `Launcher/target/pc-mods/more/numbers`: until then
every build has that mod too.

Then start a mod with `modkit.py new my-floor --from test-card`, take out the example's pictures, draw your own
and save them in `textures/` under the names of those they replace, for example `64x64-1faab1576d8b2030.png`. A mod with only pictures has no `mod.c`, and `changes_game` is `false`.

- PNG with 8 bits for each colour. Each side is a power of two up to 2048, and can be larger than the original's.
- Up to 16 MB for each mod. In a file to share, also up to 4096 textures with 67 million pixels in all, which is about
  1,000 of 256 by 256.
- Transparency works as in the original, so keep it where the original has it.
- Two mods that replace the same texture can't be on together.
- The sky boxes' cube maps, and pictures that the game keeps as separate `.bmp` or `.tga` files, can't be replaced.
- **Put nothing of the game's in the repository**, not even edited. The mod holds only what its author made.
  The README names each texture and says who made the new one and how.
- To share one, `modkit.py pack` works, and so does any program that makes a `.zip` of the mod's folder. It has to hold
  the folder itself, with `mod.json` and `textures/` in it. A mod without code gets no warning.

`modkit.py test` fails if none of the runs shows the texture. Name a room that has it with `--rooms`.

## Send it

1. Run `python3 modkit.py test` once more on the finished mod, and look at the pictures.
2. Commit only your folder in `Launcher/pc/mods`, as `feat(pc): add the NAME mod`. A mod alone needs no change to
   `LINK_COMPAT`: rooms compare mods one by one. If you had to change anything else in `Launcher/pc`, follow
   [AGENTS.md](../AGENTS.md).
3. Open a pull request against `main` with:
   - what it does and who it's for;
   - the last lines that `modkit.py test` printed. GitHub has no copy of the game, so it only checks that the mod
     builds and that its evidence is complete;
   - a picture, or what you measured;
   - anything you read in the PC game that lsw1-decomp doesn't have: the address, what it does and how you
     know. Findings go back there, so the next mod can start from them.

When you change a mod later, raise its version. Players in a room need the same build of it, and replays list the
version. Once it's merged, the next beta has it.

What a reviewer looks for: the evidence is right, the change is as small as it can be, nothing is skipped
or shortened in the game without the mod's description saying so, and with the mod off nothing differs from stock.
Podrace doesn't rule on whether a mod may be used in a run. Every replay lists the mods that were on, and
the moderators decide.
