#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Run from agent-computer launch with a stock JP exe and the build.sh output directory."""

import argparse
import collections
import hashlib
import json
import math
import os
import random
import re
import secrets
import selectors
import shutil
import socket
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


def tour(seat):
    # Enter the diner and drop in, then take the test doors to the first
    # playable rooms of Negotiations and Invasion of Naboo.
    for f, mask in walk(seat):
        if f >= 1360:
            break
        yield f, mask
    yield 1360 + seat * 5, 2
    yield 1445 + seat * 5, 4
    yield 1490 + seat * 5, 20
    yield 1495 + seat * 5, 4
    yield 1550, 0
    for start in (3200, 3500, 3800):
        for i in range(6):
            frame = start + 42 * i + seat * 5
            direction = (2, 4, 1, 8)[i % 4]
            yield frame, direction
            yield frame + 12, direction | (16 if i % 2 else 32)
            yield frame + 16, direction
            yield frame + 38, 0
    yield 4060, 2
    yield 4170, 0


class Network:
    """Offer only the proxy. Both games send real UDP through one loopback socket."""

    def __init__(self, streams, args):
        self.socket = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.socket.bind(("127.0.0.1", 0))
        streams.register(self.socket, selectors.EVENT_READ, None)
        self.ports = [None, None]
        self.queue = collections.deque()
        self.delay = args.latency / 1000
        self.loss = args.loss / 100
        self.random = random.Random(170)
        self.received = self.dropped = 0

    def offer(self, seat, msg):
        fields = msg["signal"].split()
        if self.ports[seat] or fields[-2] != "7f000001":
            return False
        self.ports[seat] = int(fields[-1])
        fields[-1] = str(self.socket.getsockname()[1])
        msg["signal"] = " ".join(fields)
        return True

    def receive(self):
        data, (_, port) = self.socket.recvfrom(2048)
        if port not in self.ports:
            return
        self.received += 1
        if self.random.random() < self.loss:
            self.dropped += 1
            return
        target = self.ports[1 - self.ports.index(port)]
        if target:
            self.queue.append((time.monotonic() + self.delay, data, target))

    def flush(self):
        while self.queue:
            deadline, data, target = self.queue[0]
            remaining = deadline - time.monotonic()
            if remaining > 0:
                return min(1, remaining)
            self.socket.sendto(data, ("127.0.0.1", target))
            self.queue.popleft()
        return 1


def pair(args, root):
    ids = [secrets.token_hex(8) for _ in range(2)]
    run = secrets.token_hex(8)
    games = []
    streams = selectors.DefaultSelector()
    network = Network(streams, args) if args.latency or args.loss else None
    checked = [0, 0]
    target = 4200 if args.tour else 6780
    script = tour if args.tour else walk
    levels = {123, 2, 8} if args.tour else {2}
    tested = [set(), set()]
    corrected = [0, 0]
    initial = [{}, {}]
    moved = [set(), set()]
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
            (folder / "input.txt").write_text("".join(f"{f} {m:x}\n" for f, m in script(seat)))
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
                PODRACE_PC_SYNCTEST=str(args.synctest),
                PODRACE_PC_TOUR=str(int(args.tour)),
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
        while min(checked) < target:
            if time.monotonic() - start >= args.timeout:
                raise RuntimeError("Timed out during the walk")
            for key, _ in streams.select(network.flush() if network else 1):
                if key.data is None:
                    network.receive()
                    continue
                seat = key.data
                line = key.fileobj.readline()
                if not line:
                    raise RuntimeError(f"Seat {seat} exited before the walk completed")
                if line.startswith(b"lk "):
                    msg = json.loads(line[3:])
                    if "signal" in msg:
                        # Re-serialize the opaque signal like the launcher.
                        if network and not network.offer(seat, msg):
                            continue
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
                if text.startswith("PC rollback switching"):
                    raise RuntimeError("Unexpected fallback to lockstep")
                if text.startswith("PC rollback frame="):
                    corrected[seat] = int(re.search(r"corrected=(\d+)", text)[1])
                if text.startswith("PC sync "):
                    tested[seat].add(int(re.search(r"level=(\d+)", text)[1]))
                match = re.search(r"level=(\d+) cut=0", text)
                if match and (level := int(match[1])) in levels:
                    pos = [
                        tuple(map(float, xyz.split(",")))
                        for xyz in re.findall(r"p[12]=([-.,0-9]+)", text)
                    ]
                    if len(pos) == 2:
                        first = initial[seat].setdefault(level, pos)
                        if all(math.dist(a, b) > 1 for a, b in zip(first, pos)):
                            moved[seat].add(level)
        if moved != [levels, levels]:
            raise RuntimeError(f"Both players must move in {levels}, got {moved}")
        if args.synctest and not all(levels <= seen for seen in tested):
            raise RuntimeError(f"Missing sync test coverage in {levels}, got {tested}")
        if (
            network
            and args.latency >= 60
            and not args.delay
            and not sum(corrected)
            and env.get("PODRACE_PC_ROLLBACK") != "0"
        ):
            raise RuntimeError("No incorrect predictions were corrected")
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
        if network:
            print(f"UDP dropped {network.dropped}/{network.received} packets")
            network.socket.close()
        streams.close()
    for seat, game in enumerate(games):
        if game.returncode or not any(b'"status":"ended"' in line for line in game.stdout):
            raise RuntimeError(f"Seat {seat} failed to stop cleanly")
    print(
        f"Levels {sorted(levels)} completed the walk with {min(checked)} checked frames and 0 differences",
        flush=True,
    )


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("exe", type=Path)
    parser.add_argument("build", type=Path)
    parser.add_argument("--prefix", type=Path)
    parser.add_argument("--delay", type=int, choices=range(7), default=0)
    parser.add_argument("--timeout", type=int, default=600)
    parser.add_argument("--latency", type=int, default=0, help="one-way UDP delay in ms")
    parser.add_argument("--loss", type=float, default=0, help="UDP packet loss in percent")
    parser.add_argument("--synctest", type=int, choices=range(9), default=0)
    parser.add_argument("--tour", action="store_true", help="test diner, Negotiations and Gungan A")
    args = parser.parse_args()
    if not 0 <= args.loss < 100 or args.latency < 0:
        parser.error("Expected nonnegative latency and loss below 100 percent")
    args.exe = args.exe.resolve()
    args.runner = (args.build / "podrace-pc.exe").resolve()
    if hashlib.sha256(args.exe.read_bytes()).hexdigest() != JP:
        parser.error("Expected the stock Japanese 1.0 executable")
    with tempfile.TemporaryDirectory() as temp:
        args.prefix = (args.prefix or Path(temp) / "wine").resolve()
        pair(args, Path(temp))
