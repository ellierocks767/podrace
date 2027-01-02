#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Run a named set of co-op checks with pair.py, and print only what fails.

    python3 pc/checks.py /path/to/LegoStarwars.exe BUILD quick rooms1
    python3 pc/checks.py /path/to/LegoStarwars.exe BUILD rooms1 --rooms 40-43     only these rooms of it
    python3 pc/checks.py --list

Two pairs run at once. With agent-computer and heavy installed, as on Star, they run on a hidden desktop in one
heavy slot. Each failure comes with the command that repeats it, and only its log and the pictures that were wrong
are kept, in ~/.cache/podrace-checks.
"""

import argparse
import bisect
import itertools
import os
import queue
import random
import shlex
import shutil
import signal
import subprocess
import sys
import threading
import time
from pathlib import Path

from pair_inputs import room_list

HERE = Path(__file__).resolve().parent
KEEP = Path(os.getenv("PODRACE_CHECKS_DIR") or Path.home() / ".cache/podrace-checks")
FAST = "--fast --synctest 4"
EPISODES = {"1": range(0, 52), "2": range(52, 84), "3": range(86, 116)}


# The last room of each chapter, its status screen. Opening another chapter's room plays its opening text first,
# which takes as long as a room's turn does.
CHAPTER_ENDS = (6, 13, 22, 32, 43, 51, 61, 71, 75, 78, 83, 87, 97, 99, 104, 110, 115)


def groups(rooms, size, ends=CHAPTER_ENDS):
    """Rooms a few at a time from one chapter, so that starting the games costs less."""
    for _, chapter in itertools.groupby(rooms, lambda room: bisect.bisect_left(ends, room)):
        yield from itertools.batched(chapter, size)


def sweep(name, rooms, size, options):
    for part in groups(rooms, size):
        listed = ",".join(map(str, part))
        yield f"{name}:{listed}", f"--rooms {listed} {options}"


def quick(_):
    yield "tour", "--fast --tour --synctest 8"
    yield "wrong-hash", "--fast --tour --desync-test"
    yield "drift", "--fast --tour --drift-test"
    yield "repair-p1", "--fast --tour --repair-test 3250,3580 --repair-seat 0"
    yield "repair-p2", "--fast --tour --repair-test 3250,3580"
    yield "repair-refused", "--fast --tour --repair-test 3250 --repair-refused"
    yield "door-p1", "--fast --tour --repair-test 1649 --door-test 0"
    yield ("replay", "--fast --tour --record SAVES/run.podrace-pc", "--play SAVES/run.podrace-pc --tour --untrusted",
           "--play SAVES/run.podrace-pc --tour --seeks 3000,500,2500 --expect 6",
           "--play SAVES/run.podrace-pc --tour --watch --repair-test 1000,3000 --expect 6",
           # A room that begins differently after a jump, which a state of the recording would make a mix of.
           "--play SAVES/run.podrace-pc --tour --seeks 2500,2000 --repair-test 2764 --expect 6",
           # In each room, its pauses and wipes, and a step or a few on and back from there.
           "--play SAVES/run.podrace-pc --tour --expect 6 --pictures --seeks "
           "3300,1570,4060,700,1600,3470,2704,2703,2710,1650,3250,1449,1452,4150,2735,1445,3495,1100,4062,3488,2000",
           # Parts of a video, some of which begin in a pause or a wipe. Two begin so late in one that it froze before the
           # steps which lead to them.
           "--play SAVES/run.podrace-pc --tour --films 1100-1140,1452-1492,2710-2750,2826-2850,3189-3215,3495-3535,4062-4102")
    yield "delay", "--frames 3000 --latency 10 --latency-change 900:140,1500:10"
    yield "door-p2", "--fast --tour --repair-test 1649 --door-test 1"


def saves(_):
    # Player 2's press on a status screen starts a load that Player 1's game has already run past.
    yield "late-press", ("--rooms 44,45,46,49,50 --fast --latency 5 --repair-test 3950,5450,6950,8450,9950 "
                         "--repair-seat 1")
    # The tour asks for a save at frame 1450.
    yield "save-then-load", f"{FAST} --saves SAVES", f"{FAST} --saves SAVES"
    for seat in (0, 1):
        for into in (1440, 1449, 1451, 1470):
            yield f"repair-save-p{seat + 1}:{into}", f"--fast --tour --repair-test {into} --repair-seat {seat}"
        yield (f"repair-load-p{seat + 1}", "--fast --saves SAVES",
               f"--fast --saves SAVES --repair-test 1450,3300 --repair-seat {seat}")


def cuts(_):
    for late, loss in ((0, 0), (35, 1), (90, 3)):
        far = f"--frames 3600 --latency {late} --loss {loss}"
        for seat in (0, 1):
            yield f"one-way-p{seat + 1}:{late}", f"{far} --blackout-secs 5 --blackout-seat {seat}"
        yield f"both-ways:{late}", f"{far} --blackout-secs 12"
        yield f"moved:{late}", f"{far} --address-change"


def soaks(_):
    for seed, late, jitter, loss in ((20, 15, 3, 0), (171, 50, 5, 2), (1, 30, 25, 5), (77, 100, 15, 3)):
        yield (f"soak:{seed}", f"--soak {seed} --frames 36000 --latency {late} --jitter {jitter} --jitter-seed {seed} "
                               f"--loss {loss} --timeout 900")
    yield "tour-far", "--tour --latency 60 --loss 1"
    yield "tour-far-sync", "--tour --latency 60 --loss 1 --synctest 8"


def rooms(only):
    yield from sweep("rooms", only, 6, f"{FAST} --roam")


def ends(only):
    yield from sweep("ends", only, 4, f"{FAST} --room-end 300 --room-frames 1800")


def repairs(only):
    """A repair in each room, from each seat: a while in, just after it begins, and just before the next load."""
    # These pads also finish room 81, which ends its chapter, so that the next room would begin with the opening text.
    for part in groups([room for room in only if room not in CHAPTER_ENDS], 5, sorted((*CHAPTER_ENDS, 81))):
        listed = ",".join(map(str, part))
        for seat in (0, 1):
            # The delay makes a pad several steps late, as online, such as the press in a menu that starts a load.
            for name, into, late in (("in", 700, 3), ("start", 20, 0), ("load", 1490, 3)):
                frames = ",".join(str(3250 + 1500 * i + into) for i in range(len(part)))
                yield (f"repair-{name}-p{seat + 1}:{listed}",
                       f"--rooms {listed} --fast --latency {late} --repair-test {frames} --repair-seat {seat}")
    # Nothing can be repaired on a status screen, so that waits for the next room, after its opening text.
    # The first one leaves for the diner by itself.
    for room in only:
        if room in CHAPTER_ENDS:
            for seat in (0, 1):
                yield (f"repair-status-p{seat + 1}:{room}",
                       f"--rooms {room}{'' if room == 6 else ',2'} --room-frames 3400 --fast --repair-test 3400 "
                       f"--repair-seat {seat}")


def pictures(only):
    """A replay of each room, gone through in no order: as the room begins, in the middle of it, and by its end."""
    for part in groups(only, 6):
        listed = ",".join(map(str, part))
        places = [3250 + 1500 * i + into for i in range(len(part)) for into in (20, 700, 1480)]
        random.Random(len(places)).shuffle(places)
        yield (f"pictures:{listed}", f"--rooms {listed} --roam --fast --record SAVES/run.podrace-pc",
               f"--rooms {listed} --roam --play SAVES/run.podrace-pc --expect 6 --pictures "
               f"--seeks {','.join(map(str, places))}")


SETS = {"quick": (quick, "the tour with the sync test, and that a wrong hash, a drift and repairs are noticed")}
SETS["saves"] = (saves, "a save, going on from it, and repairs around both")
SETS["cuts"] = (cuts, "a connection that stops one way, both ways, or moves to another address, as played")
SETS["soaks"] = (soaks, "ten minutes each over good and bad connections, as played")
for number, numbers in EPISODES.items():
    SETS[f"rooms{number}"] = (rooms, f"every room of Episode {number}, with its opponents fought", numbers)
    SETS[f"ends{number}"] = (ends, f"leaving each room of Episode {number}, and what comes after it", numbers)
    SETS[f"repairs{number}"] = (repairs, f"a repair in each room of Episode {number}, from each seat", numbers)
    SETS[f"pictures{number}"] = (pictures, f"a replay of each room of Episode {number} shows the same after a jump", numbers)


def chosen(args):
    for name in args.sets:
        make, _, *numbers = SETS[name]
        only = [room for room in (numbers[0] if numbers else ()) if not args.rooms or room in args.rooms]
        for check, *steps in make(only):
            if args.seed is not None:
                steps = [step + f" --soak {args.seed}" if "--rooms" in step else step for step in steps]
            yield check, steps


def run(args, checks):
    KEEP.mkdir(parents=True, exist_ok=True)
    todo = queue.Queue()
    for check in checks:
        todo.put(check)
    failed, say = [], threading.Lock()

    def work(number):
        # A prefix each, as the first start of one takes a while and two games in one share its registry.
        scratch = KEEP / f"tmp{number}"
        scratch.mkdir(exist_ok=True)
        while True:
            try:
                name, steps = todo.get_nowait()
            except queue.Empty:
                return
            title = name.replace(":", "-").replace(",", "+")
            log, folder = KEEP / f"{title}.log", KEEP / f"{title}-saves"
            shutil.rmtree(folder, ignore_errors=True)
            folder.mkdir()
            commands = [[sys.executable, str(HERE / "pair.py"), str(args.exe), str(args.build), "--timeout", "150",
                         "--shots-to", str(KEEP), *(word.replace("SAVES", str(folder)) for word in step.split())]
                        for step in steps]
            for command in commands:
                with log.open("w") as out:
                    code = subprocess.run([*command, "--prefix", str(KEEP / f"prefix{number}")],
                                          stdout=out, stderr=subprocess.STDOUT,
                                          env=dict(os.environ, TMPDIR=str(scratch))).returncode
                if code:
                    break
            shutil.rmtree(folder, ignore_errors=True)
            if not code:
                log.unlink()
                continue
            lines = log.read_text(errors="replace").strip().splitlines()
            wrong = next((l for l in lines if l[2:].startswith(("PC desync", "PC audit", "Podrace PC: crash: "))), "")
            with say:
                failed.append(name)
                print(f"FAILED {name}: {lines[-1] if lines else code}", *filter(None, [wrong[:200]]),
                      " && ".join(map(shlex.join, commands)), log, sep="\n    ", flush=True)

    start = time.monotonic()
    workers = [threading.Thread(target=work, args=(number,)) for number in range(args.jobs)]
    for worker in workers:
        worker.start()
    for worker in workers:
        worker.join()
    print(f"{len(checks) - len(failed)} of {len(checks)} checks passed in {time.monotonic() - start:.0f} s", flush=True)
    return bool(failed)


def hidden(argv):
    """The same command on a hidden desktop, in a heavy slot there. heavy has to be inside, as launch returns at once."""
    KEEP.mkdir(parents=True, exist_ok=True)
    out, done, group = (KEEP / f"{name}-{os.getpid()}" for name in ("out", "done", "group"))
    out.touch()
    inside = shlex.join([sys.executable, str(HERE / "checks.py"), *argv, "--here"])
    script = f"echo $$ > {group}; heavy {inside} > {out} 2>&1; echo $? > {done}"
    subprocess.run(["agent-computer", "launch", "setsid", "sh", "-c", script], check=True, stdout=subprocess.DEVNULL)
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(143))
    over = ""
    try:
        with out.open() as lines:
            while True:
                over = done.exists() and done.read_text().strip()
                print(lines.read(), end="", flush=True)
                if over:
                    return int(over)
                time.sleep(0.5)
    finally:
        if not over and group.exists():
            os.killpg(int(group.read_text()), signal.SIGTERM)  # Stopped early, so its games stop too.
            time.sleep(8)
        for file in (out, done, group):
            file.unlink(missing_ok=True)
        if not list(KEEP.glob("out-*")):  # Otherwise another run is still on that desktop.
            subprocess.run(["agent-computer", "close"], stdout=subprocess.DEVNULL)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("exe", type=Path, nargs="?")
    parser.add_argument("build", type=Path, nargs="?")
    parser.add_argument("sets", nargs="*", metavar="SET")
    parser.add_argument("--list", action="store_true", help="show the sets and how many checks each has")
    parser.add_argument("--rooms", type=room_list, metavar="LIST", help="only these rooms of the sets, as in 2-4,8")
    parser.add_argument("--seed", type=int, help="other random pads for the sets that go through rooms")
    parser.add_argument("--jobs", type=int, default=2, help="how many pairs run at once")
    parser.add_argument("--here", action="store_true", help="run on this desktop, not a hidden one")
    args = parser.parse_args()
    if args.list:
        for name, (make, about, *numbers) in SETS.items():
            print(f"{name:10} {len(list(make(numbers[0] if numbers else ()))):3}  {about}")
        return 0
    if not args.exe or not args.build or not args.sets or set(args.sets) - set(SETS):
        parser.error("Name the game, the build and at least one set: " + ", ".join(SETS))
    if not args.here and shutil.which("agent-computer") and shutil.which("heavy"):
        args.exe, args.build = args.exe.resolve(), args.build.resolve()
        return hidden([str(args.exe), str(args.build), *args.sets, "--jobs", str(args.jobs)]
                      + (["--rooms", ",".join(map(str, args.rooms))] if args.rooms else [])
                      + (["--seed", str(args.seed)] if args.seed is not None else []))
    return run(args, list(chosen(args)))


if __name__ == "__main__":
    sys.exit(main())
