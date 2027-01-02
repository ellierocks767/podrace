# Replays

Podrace saves every run as one small file with the inputs of both players. It plays the run again in the game itself, so you
can watch it from anywhere, see your splits, save it as a video, or have somebody else check it. The GameCube and PC
versions share all of this, and the few differences are named.

## The Replays page

Your best finished run is at the top. It's the fastest Any%, or the first other category you've finished. Runs with fast
loads, or with codes or mods that the rules may not allow, don't count for it.

Below are all your runs, the newest first, and [every attempt](#what-counts-as-an-attempt) has a row of its own. **Watch** plays
one. Click a run for its splits and details. **…** beside it has the rest: **Check**, **Save as video…**, **Export…**, **Open
folder** and **Delete…**.

- **Find a run** by chapter, player, date or filename, or type `practice`. **Finished only** hides the ones that no category
  counts as complete.
- **What's saved:** **More** has **Save co-op runs**, which counts for both games, and **Save solo runs**, which GameCube and
  PC each have their own: switch games to set the other. **Save a replay** under **Solo** is the same switch as the second.
  For practice, see [below](#practice).
- **Share a run:** **Export…** saves its file, and another player adds it with **Import…**.
- **Resets** between two runs share one row, for example **12 resets**. They are the attempts that you gave up within five
  minutes, before you finished a chapter. **Show** opens them, and each can be watched and saved like any other.
- **Refresh** under **More** reads the replays folder again, for example after you put a file in it yourself.

A recording that was cut short, by a crash for example, still plays up to that point. On PC you can also close Podrace during a
solo run and play on: the game goes on recording, and Podrace finishes the file once both the game has closed and Podrace is
open again.

### What counts as an attempt

**New Game** starts an attempt, and going back to the title screen ends it. Podrace goes by the same steps of the game as the
[autosplitter](https://github.com/ellierocks/autosplitters/tree/main/lsw1).

- **Its start:** up to 10 seconds of the title screen before **New Game**, which is where speedrun.com starts the time. If you
  chose it within a minute of starting the game, the attempt has all of that.
- **Its end:** 5 seconds of the title screen after you go back to it, or until you choose **New Game** again. Nothing of another
  attempt is in it.
- **Save, reset and Load Game** go on in the same attempt. A save from another run starts one of its own.

How they are kept is different:

- **GameCube:** each attempt has its own file. Before Podrace 1.2, one could have several.
- **PC:** a recording goes from starting the game to closing it, so it can have several attempts. The game starts again on a
  reset, and Podrace puts those files together, with the resets and loads in real time. If you save, close the game and come
  back to that save within 20 minutes, the attempt goes on. After a longer break you get a new row, so the break isn't in
  its time.
- **Wii:** a recording has every attempt since the Wii was turned on. See [Recording on a Wii](podrace-wii.md), or
  [with Swiss](podrace-dol.md).

If a recording has several, **Watch the whole recording** under **…** plays all of them. **Delete…** takes one attempt off the
list, and the file goes with the last one. **Export…** on PC saves the whole file, because one attempt can't be cut out of it.

### Practice

Turn on **Practice**, beside **Save a replay** on **Play**, before you start the game. The replay then says **Practice** and isn't
taken for a run:

- **It's one replay** for as long as the game is open, and not a row for each attempt. On GameCube, **New Game** still starts
  another file, and those of one sitting share a row, for example **4 replays**.
- **Its chapters aren't your best times**, though you still see how they compare.
- **It isn't joined with a run**, even if you load that run's save.

It stays on until you turn it off or close Podrace. In a room it's under **Change** beside **This run**, and is only about your own
replay.

If you forget it, Podrace still sees two kinds of practice, also in the replays you already have:

- **A jump** from the middle of a chapter to another one that doesn't come next, as the Baby menu mod does.
- **A start from a save** (PC) that isn't the run you just played, and isn't Free Play.

A run that finishes a category is **Complete** and has its own row, even with **Practice** on.

## Watch a replay

Leave your room first. You need the same game as the recording: on GameCube also the same disc revision. **Watch** turns on
the mods and codes that the run used.

The controls appear along the bottom when you move the mouse, pause or jump, and leave after 2.5 seconds. They never cover
the picture. To keep them away, for a clean recording, press `H` or click **Hide**. `H` brings them back.

A PC replay takes the keyboard, the mouse and the first Xbox controller, but not a GameCube controller.

| | Keys | GameCube controller | Xbox controller |
|---|---|---|---|
| Play, pause, or watch again at the end (GameCube) | `Space` or `K` | A or Start | A or Start |
| 5 seconds back, forward | `Left`, `Right` | D-pad | D-pad |
| 10 seconds back, forward | `J`, `L` | | |
| One frame back, forward | `,`, `.` | X, Y | X, Y |
| Previous, next room | `P`, `N` or `Page Up`, `Page Down` | L, R | LB, RB |
| Slower, faster, from `0.25x` to `8x` | `-`, `+` or `[`, `]` | Z goes through them | Back goes through them |
| Normal speed | `0` | | |
| Start, end | `Home`, `End` | | |
| Hide the controls, or bring them back | `H` | B | B |
| Full screen (GameCube) | `F` | | |
| Close | `Esc` or `Q` | | |

**The timeline** has a part for each chapter, with a character's portrait. Click a portrait for the start of its chapter.
Point at it to see the time, room and split, or drag it to see the run go by. Loads are gold and pauses purple. A tall green
line is New Game, gold the end of the run, white a restart and red a desync.

**Jumping** is instant on PC and takes about a tenth of a second on GameCube, wherever the timeline is filled in. Podrace fills
it in by playing the recording unseen after a run, after an import or while you watch. An hour of a PC run takes a minute or two
and an hour of a GameCube run six to eight. An update to Podrace starts that over. On PC it then begins when you open **Replays**,
with your best run and the newest ones. This uses up to half a gigabyte of disk for GameCube and 800 MB for PC, and makes room by itself.
Half an hour of a PC run takes about 400 MB at first. Once you close the replay, Podrace packs that to about 50 MB, which
takes half a minute.
When Podrace starts, it deletes what other versions of it stored, and with a recording goes what was stored for that. On PC
a recording keeps this for one resolution and one version of its mods: after a change there, it plays unseen once more. Your recordings
are never touched by this.

Where the timeline isn't filled in yet, a jump ahead first plays everything up to there, as fast as it can. You see pictures from
the way, and the timeline's blue part and a percentage show how far it is.

## Splits

Click a run for each chapter's time, the difference to your best and the time in the run. **Watch** beside a chapter plays
from there. Click a chapter for its rooms, or type a time (`m:ss` or `h:mm:ss`) and click **Watch from time**.

Your best chapters come from the replays you have, and only from runs of the same kind: GameCube, Wii or PC, solo or co-op,
with or without fast loads.

## Save it as a video

**Save as video…** under **…** makes an MP4 of a run, so nobody has to record while they play. It works for both games and
needs nothing installed. The video has that attempt only, from the title screen before its **New Game**.

1. Pick how sharp it should be, from 480p to 4K.
2. Pick what to save: **All of it**, one chapter, or **From a time** to another.
3. Look at how large it gets, then click **Save video…** and choose where.

Until it's done, a video needs about twice its own size on the drive. If the drive you choose has less free, Podrace asks before
it starts. An hour takes roughly:

| Sharpness | PC | GameCube |
|---|---|---|
| 480p | 3.5 GB | 2 GB |
| 720p | 5.5 GB | 3 GB |
| 1080p | 9 GB | 4.5 GB |
| 1440p | 12.5 GB | 6.5 GB |
| 4K | 20 GB | 10 GB |

For **From a time**, enter times from the start of the selected attempt as `m:ss` or `h:mm:ss`. On PC, count
loads and resets in that time. A cut during a wait goes to the next game step. If both cuts land on the same
step, choose a longer stretch.

Podrace plays the run again out of sight, faster than it was played, and saves what you would see and hear at 60 pictures a
second on PC and about 59.94 on GameCube. Loads and resets are in it at the speed they happened. A long run is shared between several hidden games: up to
eight, as many as your processor has room for and your graphics card can keep up with. They and the encoder give way to whatever else you do on the computer, so you
can go on using it, and the video takes longer while another program is busy. The run's card shows the encoder, speed and estimated time left to
render. Podrace then joins the video and sound. **Stop** cancels the export. When it's ready, click **Play video**
or **Show in folder**.

**The mods that were on during the run are in the picture,** and you can't take them out afterwards. On GameCube that includes
**Nametags**, which is on at first. Turn off what you don't want to see on **Mods** before the run. A GameCube video is 4:3, or 16:9
if *Settings → Game → Aspect ratio* is **Force 16:9**.

On PC each of those games starts right at its own part once the run's timeline is filled in, as for
[jumping](#watch-a-replay), so one chapter of a long run is ready in seconds wherever it is. Before that, a game first has to
play up to its part unseen, which takes a second or two for every minute of the run that comes before it.

A chapter's video starts two seconds before it and ends three seconds after. When a PC run was made of several recordings, the
time that the game was closed between them is black. Resets within a sitting keep the whole wait. Between separate
sittings the video keeps up to 15 seconds of the break. This doesn't change the run's recorded time. A combined run has **Video…** in its row, which saves all of it at the
sharpness you chose last. On GameCube its recordings follow each other with nothing between them.

It uses the encoder of an NVIDIA or AMD graphics card if there is one, and the processor otherwise, also with Intel's graphics.

## Whether a run is complete

A run you click says **Complete**, **Not complete** with what's missing, [**Practice**](#practice) with how Podrace knows, or
**Can't tell** with the reason. It follows the categories on [speedrun.com](https://www.speedrun.com/lsw).

| Category | Complete when |
|---|---|
| Any% | All 17 chapters of Episodes I, II and III ended after its New Game, in any order |
| All Levels | A New Hope ended too |
| All Minikits | The game's save has all 17 minikits |
| 100% NSR | Every level, minikit and True Jedi. A recording doesn't show what was bought, so it can't tell whether a run is 100% Normal too |
| Free Play | The category's 14 levels ended in Free Play. The time starts when the picture wipes from the first one's intro text to the level |

A complete run's time is green. It goes from **New Game** to losing control in the last chapter, in real time, through resets,
movies and loads. Other runs show how long the recording is.

**Loadless (PC).** A complete PC run also has its time without loads, and its splits have one for each chapter. It stops where
LiveSplit's Game Time does with the [PC autosplitter](https://github.com/ellierocks/autosplitters/tree/main/lsw1#load-removal): on
the black screen between levels, on the intro text until Start can end it, and for up to 10 seconds when the game is closed and
started again. Runs are still sorted and compared by real time. Recordings you already have show it too. It's worked out from the
recording, so it can be a little off from LiveSplit's.

**With Nocuts Noships** a run says **Not complete**, as no category here allows leaving out the vehicle chapters. It counts the chapters
you played, and says which ones were skipped. Those have no split and no best time. A vehicle chapter that ends within 30 seconds
counts as skipped, as in the autosplitter.

**Can't tell** means that the recording doesn't begin with its New Game, loads a save that it didn't make, or is from an older
Podrace that didn't keep what's needed. For GameCube and Wii recordings, **Check** plays it unseen and finds out more. Podrace
does that by itself for the runs you copy from a Wii.

**Moderators still verify runs.** A replay can't show glitches or codes from the diner, so Podrace never says whether a run fits
No OoB or Glitchless. It does say when fast loads, Gecko codes or a mod that changes the game were on.

## What each result means

When a replay reaches the end, Podrace says how it went.

| Result | What it means |
|---|---|
| **Verified** | It played from start to end without a jump, and matched the recording all the way. On PC the unseen playback counts too, so you can jump around and still get it |
| **Matched all console samples from start to end** (Wii) | Every check in a recording from a real Wii matched |
| **Not verified** (GameCube), or **Unverified** in the controls (PC) | You jumped, started from a chapter, or the recording has a part that can't be checked. Watch from the start without jumping |
| **Played with 1 correction**, or more (PC) | It differed somewhere, and a state saved in the file put it right. The places are listed. Fine for watching, but not verified |
| **Played, but the file has nothing to check it with** (PC) | The recording is too short, or has no checks in it |
| **Not verified**, as the games were matched again (GameCube co-op) | The two games came apart during the run, and Podrace [put that right](../LSW1.md#recovering-a-gamecube-co-op-run). You can watch on past that |
| **Stopped**, with a desync (GameCube) | From that frame on it no longer matched. You can still jump back and watch everything before |
| **Failed** (PC) | It differed and couldn't go on |

A file that is cut short or damaged plays up to there, and the result says so. That is not a clean **Verified**.

**Watch with corrections…**, under **…** on PC, also uses the states in a file that isn't yours, or that an older Podrace made.
**A file made to do harm could take over your PC that way,** so only use it if you trust whoever made it. Plain **Watch** never
loads them.

**Replays from before Podrace 1.0 aren't supported.** They stay in the list with their times, and **Get Podrace** under one
opens the version that recorded it, which still plays it. Recordings from a real Wii aren't affected.

## Join a run made of several files

On GameCube, a run that you saved, quit and came back to is several files. Podrace offers **Combine into run** when it sees one,
or pick them yourself under **More → Combine…**. On PC, a run already shows as one, and **Export…** saves it as one file. Only a
run with a break of more than 20 minutes needs **Combine…**.

A combined run is one `.podrace-run` file, with the splits and time of the whole run. **Rooms…** jumps to any room in it, and
**Video…** saves it as one video.

Each step from one recording to the next is checked:

| | |
|---|---|
| **Save verified** | The save that one ended with is the one the next started from (PC) |
| **Sequence checked** | The order, players, mods and codes fit. There's no save to compare |
| **Check transition** | It plays, but something changed in between, such as the mods or a long gap |
| **Mismatch** | The save is different, the times go backwards, or it's another game or mode |

## The files

GameCube runs are `.podrace` files and PC runs `.podrace-pc` files, in `Replays` and `Replays/PC` in
[Podrace's data folder](TROUBLESHOOTING.md#where-podrace-keeps-things). An update never deletes them. An hour of play takes about
10 MB on PC and 1 MB on GameCube, so you can keep them all and save a video whenever you want one. A PC file
opens in every later Podrace too, and its [format](pc-replay-format.md) is written down.

PC files from 1.0.0 to 1.2.1 took four times as much. Podrace packs those while nothing else runs, and only once it has
compared all of the packed file with yours. Nothing in the recording changes, but only Podrace 1.2.2 and later can open it then.
A file that you've made read-only stays as it is.
