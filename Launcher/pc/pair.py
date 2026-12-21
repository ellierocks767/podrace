#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Run from agent-computer launch with a stock JP exe and the build.sh output directory."""

import argparse
import hashlib
import json
import math
import os
import re
import secrets
import selectors
import shutil
import subprocess
import tempfile
import time
from pathlib import Path

JP = "e224197c7ca58891d8bc0f3da6a3d29ed9ff213f9b8ef52e3708ec0db2f0921b"


def walk(seat):
    # Start a new game, join P2 in the diner, walk through Episode I and
    # Chapter 1, confirm Story, then walk both players across Negotiations.
    # Records are frame number and local action mask before input delay.
    if not seat:
        for frame in range(30, 721, 30):
            yield frame, 16
            yield frame + 3, 0
        yield 1220, 2
        yield 1290, 0
    else:
        yield 1320, 256
        yield 1325, 0
    yield 1360, 4
    yield 1570, 0
    yield 1720, 2
    yield 1820, 0
    yield 1850, 4
    yield 1990, 0
    if not seat:
        for frame in range(2010, 6500, 30):
            yield frame, 16
            yield frame + 3, 0
    yield 6500, 2
    yield 6810, 0


def pair(args, root):
    ids = [secrets.token_hex(8) for _ in range(2)]
    run = secrets.token_hex(8)
    games = []
    streams = selectors.DefaultSelector()
    checked = [0, 0]
    initial = [None, None]
    moved = [False, False]
    wine = os.getenv("PODRACE_WINE", "wine")
    env = dict(
        os.environ,
        WINEPREFIX=str(args.prefix),
        WINEDEBUG="-all",
        WINEDLLOVERRIDES="winemenubuilder.exe=d;mscoree,mshtml=;wineusb.sys=d",
    )
    if not (args.prefix / "system.reg").exists():
        subprocess.run([wine, "wineboot", "--init"], env=env, check=True, timeout=120)
    try:
        for seat in range(2):
            folder = root / str(seat)
            folder.mkdir()
            shutil.copyfile(args.exe, folder / "LegoStarwars.exe")
            shutil.copyfile(args.exe.parent / "binkw32.dll", folder / "binkw32.dll")
            (folder / "lego_data").symlink_to(args.exe.parent / "lego_data")
            (folder / "input.txt").write_text("".join(f"{f} {m:x}\n" for f, m in walk(seat)))
            settings = dict(
                env,
                PODRACE_PC_LINK="1",
                PODRACE_PC_RUN=run,
                PODRACE_PC_ME=ids[seat],
                PODRACE_PC_PEER=ids[1 - seat],
                PODRACE_PC_SEAT=str(seat),
                PODRACE_PC_DELAY=str(args.delay),
                PODRACE_PC_SCRIPT="input.txt",
                PODRACE_PC_INPUT="00414457534a4b4c491b00252726286162636571",
                PODRACE_PC_TRACE="1",
                PODRACE_WINDOWED="1",
                PODRACE_PC_RESOLUTION="640x480",
            )
            game = subprocess.Popen(
                [wine, args.runner],
                cwd=folder,
                env=settings,
                stdin=subprocess.PIPE,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                bufsize=0,
            )
            games.append(game)
            for stream in (game.stdout, game.stderr):
                streams.register(stream, selectors.EVENT_READ, seat)
        start = time.monotonic()
        while min(checked) < 6780:
            if time.monotonic() - start >= args.timeout:
                raise RuntimeError("Timed out before reaching Negotiations")
            for key, _ in streams.select(1):
                seat = key.data
                line = key.fileobj.readline()
                if not line:
                    raise RuntimeError(f"Seat {seat} exited before the walk completed")
                if line.startswith(b"lk "):
                    msg = json.loads(line[3:])
                    if "signal" in msg:
                        # Re-serialize the opaque signal like the launcher.
                        games[1 - seat].stdin.write(f"lk {json.dumps(msg)}\n".encode())
                        continue
                elif not line.startswith((b"PC ", b"Podrace PC:")) or b"actions" in line:
                    continue
                text = line.decode().strip()
                print(seat, text, flush=True)
                if text.startswith("PC desync") or "desync=1" in text:
                    raise RuntimeError("Game state diverged")
                if text.startswith("PC checked"):
                    checked[seat] = int(text.split()[2])
                if "level=2 cut=0" in text:
                    pos = [
                        tuple(map(float, xyz.split(",")))
                        for xyz in re.findall(r"p[12]=([-.,0-9]+)", text)
                    ]
                    if len(pos) == 2:
                        if initial[seat] is None:
                            initial[seat] = pos
                        if all(math.dist(a, b) > 1 for a, b in zip(initial[seat], pos)):
                            moved[seat] = True
        if not all(moved):
            raise RuntimeError("Both players must move in Negotiations")
    finally:
        for game in games:
            try:
                game.stdin.write(b'lk {"stop":"pair complete"}\n')
            except BrokenPipeError:
                pass
            game.stdin.close()
        for game in games:
            try:
                game.wait(5)
            except subprocess.TimeoutExpired:
                game.kill()
                game.wait()
        streams.close()
    for seat, game in enumerate(games):
        if game.returncode or not any(b'"status":"ended"' in line for line in game.stdout):
            raise RuntimeError(f"Seat {seat} failed to stop cleanly")
    print(
        f"Negotiations completed the walk with {min(checked)} checked frames and 0 differences",
        flush=True,
    )


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("exe", type=Path)
    parser.add_argument("build", type=Path)
    parser.add_argument("--prefix", type=Path)
    parser.add_argument("--delay", type=int, choices=range(7), default=0)
    parser.add_argument("--timeout", type=int, default=600)
    args = parser.parse_args()
    args.exe = args.exe.resolve()
    args.runner = (args.build / "podrace-pc.exe").resolve()
    if hashlib.sha256(args.exe.read_bytes()).hexdigest() != JP:
        parser.error("Expected the stock Japanese 1.0 executable")
    with tempfile.TemporaryDirectory() as temp:
        args.prefix = (args.prefix or Path(temp) / "wine").resolve()
        pair(args, Path(temp))
