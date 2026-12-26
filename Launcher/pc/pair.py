#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Run two linked JP 1.0 games (Wine on Linux, natively on Windows) and check 0 desyncs.

Default runs both seats on this machine. For cross-machine runs (e.g. Windows vs Wine),
run one side with --seat 0 --relay-listen 0.0.0.0:PORT and the other with
--seat 1 --relay-connect HOST:PORT (matching --run, --me, --peer or auto-exchanged over the relay).
"""

import argparse
import atexit
import hashlib
import heapq
import ipaddress
import json
import math
import os
import queue
import random
import re
import secrets
import shutil
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
import zlib
from pathlib import Path

JP = "e224197c7ca58891d8bc0f3da6a3d29ed9ff213f9b8ef52e3708ec0db2f0921b"

FIRST_ROOM, ROOM_FRAMES = 3250, 1500  # As in tour.c.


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


def resume(seat):
    # With a save in the first slot, the title's cursor is already on loading it, but the question
    # after it is on No. Then join Player 2, cross the diner and carry on as the tour does.
    if not seat:
        for frame, mask in ((570, 16), (660, 16), (760, 16), (860, 4), (900, 16), (1150, 16)):
            yield frame, mask
            yield frame + 3, 0
    else:
        yield 1440, 256
        yield 1445, 0
    yield 1500, 2
    yield 1645, 0
    for frame, mask in tour(seat):
        if frame >= 3200:
            yield frame, mask


def tour(seat):
    # Enter the diner and drop in, then take the test doors to the first
    # playable rooms of Negotiations and Invasion of Naboo. Each room has a
    # pause; P2's in Negotiations stops both mid-walk.
    for f, mask in walk(seat):
        if f >= 1360:
            break
        yield f, mask
    yield 1360 + seat * 5, 2
    yield 1445 + seat * 5, 4
    yield 1490 + seat * 5, 20
    yield 1495 + seat * 5, 4
    yield 1550, 0
    pause = lambda frame, held=0: ((frame, 256 | held), (frame + 4, held))
    menu = lambda frame: ((frame, 8), (frame + 4, 0), (frame + 14, 4), (frame + 18, 0))
    if not seat:
        for start in (1556, 2700):
            yield from pause(start)
            yield from menu(start + 26)
            yield from pause(start + 60)
    for start in (3200, 3500, 3800):
        for i in range(6):
            frame = start + 42 * i + seat * 5
            direction = (2, 4, 1, 8)[i % 4]
            yield frame, direction
            yield frame + 12, direction | (16 if i % 2 else 32)
            yield frame + 16, direction
            yield frame + 38, 0
        if start == 3200:
            yield 3454, 2
            if seat:
                yield from pause(3462, 2)
                yield from pause(3484, 2)
            yield 3495, 0
    if not seat:
        yield from pause(4050)
        yield 4080, 16
        yield 4084, 0
    yield 4090, 2
    yield 4190, 0


def stick(x, y):
    # A stick position as pad-word.h packs it: 22 steps each way, right and down positive.
    if x % 22 == 0 and y % 22 == 0:
        return (x < 0) | (x > 0) << 1 | (y < 0) << 2 | (y > 0) << 3
    cell = 16 + (x + 22) * 45 + y + 22
    return cell >> 4 << 9 | cell & 15


def gait(seat):
    # Player 1 crosses the diner and back at each tilt, so the state lines show its speed: a round
    # gate's corner as the game itself takes it, the same corner shaped, a little off it, half
    # tilt, and keys.
    for f, mask in walk(seat):
        if f >= 1360:
            break
        yield f, mask
    if not seat:
        for i, (x, y) in enumerate(((16, 16), (22, 22), (22, 18), (12, 12), (22, 0), (16, 0))):
            start = 1381 + 240 * i
            yield start, stick(x, -y)
            yield start + 60, 0
            yield start + 120, stick(-x, y)
            yield start + 180, 0


def soak(seat, seed, frames, analog=False):
    # Use the normal title/new game/drop-in sequence. Leave both pads
    # neutral through room loads and pair Start presses around each pause.
    for frame, mask in walk(seat):
        if frame >= 1360:
            break
        yield frame, mask
    rng = random.Random(2 * seed + seat)
    for start, end in ((1360, 4750), (6600, 12850), (13000, frames)):
        frame = start
        pause = start + 900
        while frame < end:
            if frame >= pause and frame + 130 < end:
                yield frame, 0
                if not seat:
                    yield frame + 10, 256
                    yield frame + 13, 0
                    yield frame + 70, 256
                    yield frame + 73, 0
                frame += 130
                pause += 2400
                continue
            if analog and rng.random() < 0.8:
                direction = stick(rng.randint(-22, 22), rng.randint(-22, 22))
            else:
                direction = rng.choice((0, 1, 2, 4, 8, 5, 6, 9, 10))
            action = rng.choice((0, 0, 16, 32, 32, 64, 128))
            yield frame, direction | action
            frame += rng.randint(3, 8)
        yield end, 0


def visit(seat, seed, rooms, room_frames=ROOM_FRAMES):
    # Random pads in one room after another, let go while each door opens.
    for frame, mask in walk(seat):
        if frame >= 1360:
            break
        yield frame, mask
    rng = random.Random(2 * seed + seat)
    for i in range(len(rooms)):
        frame = FIRST_ROOM + room_frames * i + 50
        end = frame + room_frames - 80
        while frame < end:
            # Hold a direction for a while: short steps only shuffle on the spot.
            yield frame, rng.choice((1, 2, 4, 8, 5, 6, 9, 10)) | rng.choice((0, 0, 16, 32, 32, 64, 128))
            frame += rng.randint(5, 40)
        yield end, 0


def room_list(text):
    # "2-4,8" is rooms 2, 3, 4 and 8 of the game's own list.
    rooms = []
    for part in text.split(","):
        first, _, last = part.partition("-")
        rooms += range(int(first), int(last or first) + 1)
    if not rooms or min(rooms) < 0 or max(rooms) > 123:
        raise ValueError(text)
    return rooms


def link_data_dir(src, dst):
    if os.name == "nt":
        subprocess.run(
            ["cmd", "/c", "mklink", "/J", str(dst), str(src)],
            check=True,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
    else:
        dst.symlink_to(src)


def pump_stream(stream, seat, kind, out_queue):
    try:
        while True:
            line = stream.readline()
            if not line:
                out_queue.put((seat, kind, None))
                return
            if kind == "stderr" and not line.startswith((b"PC ", b"Podrace PC:", b"lk ", b"SHIM")):
                # Xlib and Wine say here why a game died before the link could report anything.
                print(seat, line.decode(errors="replace").rstrip(), flush=True)
            out_queue.put((seat, kind, line))
    except (OSError, ValueError):
        out_queue.put((seat, kind, None))


def write_png(path, bmp):
    """Turns a picture that shot.c saved, 32 bits a pixel from the top down, into a PNG."""
    data = bmp.read_bytes()
    width, height = struct.unpack_from("<ii", data, 18)
    height, start = -height, struct.unpack_from("<I", data, 10)[0]
    rgb = bytearray(width * height * 3)
    for channel in range(3):
        rgb[channel::3] = data[start + 2 - channel::4]
    rows = b"".join(b"\0" + rgb[y * width * 3:(y + 1) * width * 3] for y in range(height))
    chunk = lambda kind, body: struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">2I5B", width, height, 8, 2, 0, 0, 0))
                     + chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


def keep_shots(args, root):
    """Whatever became of the run, the pictures taken in it show why."""
    if not args.shots:
        return
    args.shots_to.mkdir(parents=True, exist_ok=True)
    for bmp in sorted(root.glob("?/shot-*.bmp"), key=lambda p: (p.parent.name, int(p.stem[5:]))):
        shot = args.shots_to / f"player{int(bmp.parent.name) + 1}-{bmp.stem[5:]}.png"
        write_png(shot, bmp)
        print(f"Picture {shot}", flush=True)


def launch_seat(args, root, seat, run, me, peer, base_env, extra_env=None):
    folder = root / str(seat)
    folder.mkdir()
    shutil.copyfile(args.exe, folder / "LegoStarwars.exe")
    shutil.copyfile(args.exe.parent / "binkw32.dll", folder / "binkw32.dll")
    if args.d3d9:
        shutil.copyfile(args.d3d9, folder / "d3d9.dll")
    link_data_dir(args.exe.parent / "lego_data", folder / "lego_data")
    if args.resume:
        shutil.copytree(args.saves, folder, dirs_exist_ok=True)
        script = resume(seat)
    elif args.rooms:
        script = visit(seat, args.soak or 0, args.rooms, args.room_frames)
    elif args.soak is not None:
        script = soak(seat, args.soak, args.frames, args.stick)
    else:
        script = (gait if args.gait else tour if args.tour else walk)(seat)
    (folder / "input.txt").write_text("".join(f"{f} {m:x}\n" for f, m in script))
    settings = dict(
        base_env,
        PODRACE_PC_LINK="1",
        PODRACE_PC_RUN=run,
        PODRACE_PC_ME=me,
        PODRACE_PC_PEER=peer,
        PODRACE_PC_SEAT=str(seat),
        PODRACE_PC_DELAY=str(args.delay),
        PODRACE_PC_SCRIPT="input.txt",
        PODRACE_PC_TEST_FAST=str(int(args.fast)),
        PODRACE_PC_INPUT="00414457534a4b4c491b5145002527262861626365716466",
        PODRACE_PC_ROOMS=",".join(map(str, args.rooms or ())),
        PODRACE_PC_ROOM_FRAMES=str(args.room_frames),
        PODRACE_PC_TOUR="3" if args.rooms else "2" if args.soak is not None else str(int(args.tour)),
        PODRACE_PC_SYNCTEST=str(args.synctest),
        PODRACE_PC_TRACE="1",
        PODRACE_WINDOWED="1",
        PODRACE_PC_RESOLUTION="640x480",
    )
    if args.shots:
        settings["PODRACE_PC_TEST_SHOTS"] = ",".join(map(str, sorted(args.shots)))
    if args.fullscreen:
        del settings["PODRACE_WINDOWED"], settings["PODRACE_PC_RESOLUTION"]
    if seat and args.guest_mods:
        settings["PODRACE_PC_MODS"] = ",".join(filter(None, (args.mods, args.guest_mods)))
    if extra_env:
        settings.update(extra_env)
    if os.name == "nt":
        cmd = [str(args.runner)]
    else:
        cmd = [os.getenv("PODRACE_WINE", "wine"), str(args.runner)]
    return subprocess.Popen(
        cmd,
        cwd=folder,
        env=settings,
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        bufsize=0,
    )


def silence(env):
    """Send the games' sound to an output of their own that nobody hears.

    It keeps time like a real one, so the games run as they would with speakers.
    """
    if subprocess.run(["pactl", "info"], capture_output=True).returncode:
        return  # no sound server to play through
    sink = f"podrace_test_{os.getpid()}"
    module = subprocess.run(
        ["pactl", "load-module", "module-null-sink", f"sink_name={sink}"],
        check=True,
        capture_output=True,
        text=True,
    ).stdout.strip()
    # The games have stopped by then, so none can move to the real output.
    atexit.register(subprocess.run, ["pactl", "unload-module", module])
    env["PULSE_SINK"] = sink


def prepare_env(args):
    if os.name == "nt":
        return dict(os.environ, PODRACE_PC_MODS=args.mods)
    wine = os.getenv("PODRACE_WINE", "wine")
    env = dict(
        os.environ,
        WINEPREFIX=str(args.prefix),
        PODRACE_PC_MODS=args.mods,
        WINEDEBUG="-all",
        WINEDLLOVERRIDES="winemenubuilder.exe=d;mscoree,mshtml=;wineusb.sys=d"
        + (";d3d9=n" if args.d3d9 else ""),
        # Wine's SDL would take a plugged-in GameCube adapter from whoever is playing with it.
        SDL_JOYSTICK_HIDAPI="0",
        SDL_HIDAPI_LIBUSB="0",
    )
    if not (args.prefix / "system.reg").exists():
        subprocess.run([wine, "wineboot", "--init"], env=env, check=True, timeout=120)
    silence(env)
    if args.no_sound:
        driver = [wine, "reg", "{}", r"HKCU\Software\Wine\Drivers", "/v", "Audio", "/f"]
        driver_set = [a.format("add") for a in driver] + ["/d", ""]
        subprocess.run(driver_set, env=env, check=True, capture_output=True)
        atexit.register(subprocess.run, [a.format("delete") for a in driver], env=env, capture_output=True)
    return env


def stop_game(game):
    try:
        game.stdin.write(b'lk {"stop":"pair complete"}\n')
        game.stdin.flush()
    except OSError:
        pass
    try:
        game.stdin.close()
    except OSError:
        pass
    try:
        game.wait(5)
    except subprocess.TimeoutExpired:
        game.kill()
        game.wait()


class Progress:
    def __init__(self, expect_desync=False, expect_drift=False, diverge=(), refused=False):
        self.reached = set()
        self.initial = {}
        self.moved = set()
        self.tested = set()
        self.states = set()
        self.expect_desync = expect_desync
        self.expect_drift = expect_drift
        self.drifted = set()
        self.diverge = diverge  # Frames where P2's game is changed, for a repair.
        # Everything has been checked again long before this many frames have passed. The tour's
        # opening crawl has to end first.
        self.wait = 1200 if any(1650 < test < 2760 for test in diverge) else 64
        self.repairs = []
        self.gave_up = False
        self.refused = refused
        self.corrected = 0
        self.checked = 0

    def update(self, seat, line):
        if not line.startswith((b"PC ", b"Podrace PC:", b"lk ", b"SHIM")) or b"actions" in line:
            return
        text = line.decode(errors="replace").strip()
        print(seat, text, flush=True)
        if not self.expect_desync and (text.startswith("PC desync") or "desync=1" in text):
            raise RuntimeError("Game state diverged")
        if text.startswith("PC desync") and self.diverge:
            self.near_test(int(text.split()[3]))
        if text.startswith("PC audit") and self.diverge:
            self.near_test(int(text.split()[3]))
        elif text.startswith("PC audit"):
            if not self.expect_drift:
                raise RuntimeError("Part of the level drifted")
            self.drifted.add(text.split()[4])
        if text.startswith("Podrace PC: repaired desync"):
            self.repairs.append(text)
        if text.startswith("Podrace PC: desync at frame"):
            self.gave_up = True
        if text.startswith("PC checked"):
            self.checked = int(text.split()[2])
        if text.startswith("PC rollback switching"):
            raise RuntimeError("Unexpected fallback to lockstep")
        if text.startswith("PC rollback frame="):
            self.corrected = int(re.search(r"corrected=(\d+)", text)[1])
        if text.startswith("PC sync "):
            self.tested.add(int(re.search(r"level=(\d+)", text)[1]))
            self.states.add(text.split("in=")[1])
        match = re.search(r"level=(\d+) cut=", text)
        if match:
            self.reached.add(int(match[1]))
        match = re.search(r"level=(\d+) cut=0", text)
        if match:
            level = int(match[1])
            pos = [
                tuple(map(float, xyz.split(",")))
                for xyz in re.findall(r"p[12]=([-.,0-9]+)", text)
            ]
            if len(pos) == 2:
                first = self.initial.setdefault(level, pos)
                if all(math.dist(a, b) > 1 for a, b in zip(first, pos)):
                    self.moved.add(level)

    def near_test(self, frame):
        if not self.refused and not any(test <= frame <= test + self.wait for test in self.diverge):
            raise RuntimeError(f"The games differed again at frame {frame}")

    def verify(self, args, folder):
        if args.rooms:
            # Random pads can walk out of a door before both have moved, so that only gets a mention.
            missing = set(args.rooms) - self.reached
            print(
                "Rooms",
                *(f"{r}={'missing' if r in missing else 'ok' if r in self.moved else 'left'}" for r in args.rooms),
                flush=True,
            )
            if missing:
                raise RuntimeError(f"Never reached rooms {sorted(missing)}")
            if args.synctest and not set(args.rooms) <= self.tested:
                raise RuntimeError(f"Missing sync test coverage in {set(args.rooms) - self.tested}")
            return
        levels = {123, 2, 8} if args.tour else {2}
        if args.frames < (4200 if args.tour else 6780):
            return
        if not levels <= self.moved:
            raise RuntimeError(f"Both players must move in {levels}, got {self.moved}")
        if args.synctest and not levels <= self.tested:
            raise RuntimeError(f"Missing sync test coverage in {levels}, got {self.tested}")
        states = {"play", "pause", "cutscene", "fade", "save"}
        if "nocuts-noships" in (args.mods or "").split(","):
            states.remove("cutscene")  # It ends each one before the test can see it.
        if args.tour and args.synctest and not states <= self.states:
            raise RuntimeError(f"Missing sync test coverage in {states}, got {self.states}")
        # A soak shares the tour's checks but never asks for a save.
        if args.tour and args.soak is None and not (folder / "lsw_0" / "LSW.BIN").is_file():
            raise RuntimeError("The test save was not written")


class NatProxy:
    """Two-socket loopback NAT proxy for simulating link blackouts and peer port rebinds."""

    def __init__(self, args, hosts=("127.0.0.1", "127.0.0.1")):
        # hosts[idx] is where the peer of seat `idx` reaches its proxy socket.
        self.latency = float(args.latency) / 1000.0
        self.jitter = float(args.jitter) / 1000.0
        self.jitter_seed = int(args.jitter_seed)
        self.loss = float(args.loss) / 100.0
        self.received = self.dropped = 0
        self.lock = threading.Lock()
        self.blackout = False
        self.mute = None  # The seat whose own packets go nowhere.
        self.closed = False
        self.real_addr = [None, None]
        self.socks = [self._bind(host) for host in hosts]
        self.ports = [s.getsockname()[1] for s in self.socks]
        self.threads = []
        for idx in range(2):
            t = threading.Thread(target=self._loop, args=(idx,), daemon=True)
            t.start()
            self.threads.append(t)

    @staticmethod
    def _bind(host="127.0.0.1"):
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.bind((host, 0))
        s.settimeout(0.05)
        return s

    @staticmethod
    def make_jitter_rng(seed, idx):
        return random.Random(2 * seed + idx)

    @staticmethod
    def sample_delay(latency, jitter, rng):
        if jitter <= 0.0:
            return latency
        return max(0.0, latency + rng.uniform(-jitter, jitter))

    def rewrite_signal(self, from_seat, msg):
        """Intercept pc1 signals so only the proxy's loopback port is offered to the peer."""
        sig = msg.get("signal")
        if not isinstance(sig, str):
            return None
        parts = sig.split()
        if len(parts) != 7 or parts[0] != "pc1":
            return None
        if parts[5].lower() != "7f000001":
            return None
        port = int(parts[6])
        with self.lock:
            self.real_addr[from_seat] = ("127.0.0.1", port)
            proxy_port = self.ports[from_seat]
        parts[6] = str(proxy_port)
        return {"signal": " ".join(parts)}

    def rewrite_remote(self, from_seat, msg, game_host, proxy_host):
        """Like rewrite_signal, for games on two machines. Drops STUN offers, which would go around."""
        parts = msg["signal"].split()
        if len(parts) != 7 or parts[0] != "pc1" or ipaddress.ip_address(int(parts[5], 16)).is_global:
            return None
        with self.lock:
            self.real_addr[from_seat] = (game_host, int(parts[6]))
        parts[5] = f"{int(ipaddress.ip_address(proxy_host)):08x}"
        parts[6] = str(self.ports[from_seat])
        return {"signal": " ".join(parts)}

    def rebind_seat(self, seat):
        """Simulate a NAT port rebind for `seat`: close its proxy port and bind a new one."""
        with self.lock:
            old_sock = self.socks[seat]
            old_port = self.ports[seat]
            new_sock = self._bind()
            while new_sock.getsockname()[1] == old_port:
                alt = self._bind()
                new_sock.close()
                new_sock = alt
            self.socks[seat] = new_sock
            self.ports[seat] = new_sock.getsockname()[1]
            old_sock.close()
            return old_port, self.ports[seat]

    def _loop(self, idx):
        # socks[idx] represents seat `idx` as seen by peer `1 - idx`.
        pending = []
        seq = 0
        loss_rng = random.Random(170 + idx)
        jitter_rng = self.make_jitter_rng(self.jitter_seed, idx)
        while not self.closed:
            with self.lock:
                sock = self.socks[idx]
                if self.blackout:
                    pending.clear()
                target = self.real_addr[idx]
                out_sock = self.socks[1 - idx]
            now = time.monotonic()
            while pending and pending[0][0] <= now:
                _, _, data = heapq.heappop(pending)
                if target:
                    try:
                        out_sock.sendto(data, target)
                    except OSError:
                        pass
            if pending:
                wait = pending[0][0] - time.monotonic()
                if wait <= 0.0:
                    continue
                timeout = min(wait, 0.05)
            else:
                timeout = 0.05
            try:
                # Wake up for the next delivery even if both games are waiting.
                sock.settimeout(timeout)
                data, _ = sock.recvfrom(2048)
            except OSError:
                continue
            recv_at = time.monotonic()
            with self.lock:
                if self.blackout or self.closed:
                    continue
                self.received += 1
                if self.mute is not None and idx == 1 - self.mute:
                    self.dropped += 1
                    continue
                if loss_rng.random() < self.loss:
                    self.dropped += 1
                    continue
                delay = self.sample_delay(self.latency, self.jitter, jitter_rng)
            heapq.heappush(pending, (recv_at + delay, seq, data))
            seq += 1

    def close(self):
        self.closed = True
        with self.lock:
            for s in self.socks:
                try:
                    s.close()
                except OSError:
                    pass
        for t in self.threads:
            t.join(timeout=0.5)


def needs_net_proxy(args):
    return bool(args.latency or args.jitter or args.loss)


def keep_saves(root, folder):
    """Both games must have written the same saves. Keep them in folder."""
    saves = [{f.relative_to(root / seat): f.read_bytes() for f in (root / seat).glob("lsw_*/*")} for seat in "01"]
    if not saves[0] or saves[0] != saves[1]:
        raise RuntimeError(f"The saves differ or are missing: {[sorted(map(str, s)) for s in saves]}")
    for name, data in saves[0].items():
        (folder / name).parent.mkdir(parents=True, exist_ok=True)
        (folder / name).write_bytes(data)
    print(f"Both games saved the same {len(saves[0])} files", flush=True)


def pair_local(args, root):
    ids = [secrets.token_hex(8) for _ in range(2)]
    run = secrets.token_hex(8)
    env = prepare_env(args)
    use_proxy = args.blackout_secs > 0 or args.address_change or args.timeout_test
    proxy = NatProxy(args) if use_proxy or needs_net_proxy(args) else None
    extra_env = {"PODRACE_PC_TIMEOUT_MS": "5000"} if args.timeout_test else None
    games = []
    events = queue.Queue()
    checked = [0, 0]
    diverge = args.repair_test or []
    progress = [
        Progress(args.desync_test or diverge, args.desync_test or args.drift_test, diverge,
                 args.repair_refused) for _ in range(2)
    ]
    repaired = [0, 0]
    ended = [0, 0]
    ended_details = [[], []]
    desynced = [0, 0]
    reconnecting_seen = [False, False]
    reconnected_seen = [False, False]
    reoffered_during_blackout = [0, 0]
    blackout_started = None
    blackout_lifted = False
    rebound_ports = None
    try:
        for seat in range(2):
            seat_env = dict(extra_env or {})
            if args.record and seat == 0:
                seat_env["PODRACE_PC_RECORD"] = str(args.record.resolve())
            if args.record_guest and seat == 1:
                seat_env["PODRACE_PC_RECORD"] = str(args.record_guest.resolve())
            if seat == 1 and args.unlike:
                seat_env.update(PODRACE_PC_RESOLUTION="1280x720", PODRACE_PC_TEST_PLAIN_D3DX="1")
            if args.lose_device:
                # Not on the same frame, as only one player leaves the game at a time.
                seat_env["PODRACE_PC_TEST_LOSE"] = str(args.lose_device + 7 * seat)
            if args.desync_test or args.repair_refused:
                seat_env["PODRACE_PC_REPAIR"] = "0"
            if args.door_test is not None:
                seat_env["PODRACE_PC_TEST_DOOR"] = str(args.door_test)
            if seat == 1 and args.desync_test:
                seat_env["PODRACE_PC_TEST_DESYNC"] = "300"
            if seat == 1 and diverge:
                seat_env["PODRACE_PC_TEST_DIVERGE"] = ",".join(map(str, diverge))
            if seat == 1 and args.drift_test:
                seat_env["PODRACE_PC_TEST_DRIFT"] = "1000"
            game = launch_seat(
                args, root, seat, run, ids[seat], ids[1 - seat], env, seat_env or None
            )
            games.append(game)
            for kind, stream in (("stdout", game.stdout), ("stderr", game.stderr)):
                threading.Thread(
                    target=pump_stream, args=(stream, seat, kind, events), daemon=True
                ).start()
        start = time.monotonic()
        while True:
            if not args.timeout_test and min(checked) >= args.frames:
                break
            if args.timeout_test and all(g.poll() is not None for g in games):
                break
            if time.monotonic() - start >= args.timeout:
                raise RuntimeError(f"Timed out before completion (checked={checked})")
            now = time.monotonic()
            if use_proxy and blackout_started is None and min(checked) >= args.blackout_frame:
                with proxy.lock:
                    proxy.blackout = True
                blackout_started = now
                print(
                    f"Simulated blackout started at checked={checked} "
                    f"({'permanent timeout test' if args.timeout_test else f'{args.blackout_secs:.1f}s'})",
                    flush=True,
                )
                if args.address_change and not args.timeout_test:
                    old_p, new_p = proxy.rebind_seat(1)
                    rebound_ports = (old_p, new_p)
                    print(f"Simulated seat 1 NAT port change: {old_p} -> {new_p}", flush=True)
            if (
                proxy
                and not args.timeout_test
                and blackout_started is not None
                and not blackout_lifted
                and now - blackout_started >= args.blackout_secs
            ):
                with proxy.lock:
                    proxy.blackout = False
                blackout_lifted = True
                print(
                    f"Simulated blackout lifted after {now - blackout_started:.2f}s",
                    flush=True,
                )
            try:
                seat, kind, line = events.get(timeout=0.1)
            except queue.Empty:
                continue
            if line is None:
                if kind == "stdout" and not args.timeout_test:
                    raise RuntimeError(f"Seat {seat} exited before the walk completed")
                continue
            if kind == "stdout" and line.startswith(b"lk "):
                msg = json.loads(line[3:])
                if "signal" in msg:
                    if blackout_started is not None and not blackout_lifted:
                        reoffered_during_blackout[seat] += 1
                    forwarded = proxy.rewrite_signal(seat, msg) if proxy else msg
                    if forwarded is not None:
                        try:
                            games[1 - seat].stdin.write(
                                f"lk {json.dumps(forwarded)}\n".encode()
                            )
                            games[1 - seat].stdin.flush()
                        except OSError:
                            pass
                    continue
                status = msg.get("status")
                detail = msg.get("detail", "")
                if status == "connecting" and blackout_started is not None:
                    reconnecting_seen[seat] = True
                if status == "playing" and blackout_started is not None:
                    reconnected_seen[seat] = True
                if status == "desync":
                    desynced[seat] += 1
                if status == "repaired":
                    repaired[seat] += 1
                if status == "ended":
                    ended[seat] += 1
                    ended_details[seat].append(detail)
            progress[seat].update(seat, line)
            checked[seat] = progress[seat].checked
        if not args.timeout_test:
            for seat, result in enumerate(progress):
                result.verify(args, root / str(seat))
            if args.saves:
                keep_saves(root, args.saves)
            if (
                args.latency >= 60
                and args.tour and args.frames >= 4200
                and not args.delay
                and not any(result.corrected for result in progress)
                and env.get("PODRACE_PC_ROLLBACK") != "0"
            ):
                raise RuntimeError("No incorrect predictions were corrected")
            if args.blackout_secs > 0:
                if not all(reconnecting_seen):
                    raise RuntimeError(f"Expected both seats to report reconnecting: {reconnecting_seen}")
                if not all(reconnected_seen):
                    raise RuntimeError(f"Expected both seats to report reconnected: {reconnected_seen}")
                if not all(c > 0 for c in reoffered_during_blackout):
                    raise RuntimeError(
                        f"Expected both seats to re-offer signals during blackout: {reoffered_during_blackout}"
                    )
            if repaired != [0 if args.repair_refused else len(diverge)] * 2:
                raise RuntimeError(f"Unexpected repairs: {repaired}")
            if [result.gave_up for result in progress] != [args.repair_refused] * 2 and not args.desync_test:
                raise RuntimeError("Both games must say when a desync isn't repaired")
            if desynced != [int(args.desync_test or args.repair_refused)] * 2:
                raise RuntimeError(f"Unexpected desync reports: {desynced}")
            if args.drift_test and not all(len(p.drifted) == 8 for p in progress):
                raise RuntimeError(f"Expected both games to report drift: {[p.drifted for p in progress]}")
            if args.address_change and not rebound_ports:
                raise RuntimeError("Expected NAT address change to trigger")
    finally:
        if not args.timeout_test:
            for game in games:
                stop_game(game)
        else:
            for game in games:
                try:
                    game.wait(5)
                except subprocess.TimeoutExpired:
                    game.kill()
                    game.wait()
        if proxy:
            proxy.close()
            print(f"UDP dropped {proxy.dropped}/{proxy.received} packets")
    # Drain any final stdout lines flushed on exit.
    deadline = time.monotonic() + 0.5
    while time.monotonic() < deadline:
        try:
            seat, kind, line = events.get(timeout=0.05)
        except queue.Empty:
            break
        if kind == "stdout" and line and line.startswith(b"lk "):
            msg = json.loads(line[3:])
            if msg.get("status") == "ended":
                ended[seat] += 1
                ended_details[seat].append(msg.get("detail", ""))
        elif kind == "stderr" and line and line.startswith(b"Podrace PC: "):
            print(seat, line.decode(errors="replace").strip(), flush=True)
    if args.timeout_test:
        if not all(reconnecting_seen):
            raise RuntimeError(f"Expected both seats to enter reconnecting: {reconnecting_seen}")
        for seat, game in enumerate(games):
            if game.returncode == 0:
                raise RuntimeError(f"Seat {seat} exited 0 on timeout instead of failing cleanly")
            if ended[seat] != 1 or ended_details[seat] != ["the other player stopped answering"]:
                raise RuntimeError(
                    f"Seat {seat} unexpected ended status: count={ended[seat]} details={ended_details[seat]}"
                )
        print(
            f"Timeout test passed: both seats reconnected then gave up cleanly with "
            f"'the other player stopped answering' (checked={checked})",
            flush=True,
        )
        return
    for seat, game in enumerate(games):
        if game.returncode or ended[seat] != 1:
            raise RuntimeError(
                f"Seat {seat} failed to stop cleanly (rc={game.returncode}, ended={ended[seat]} {ended_details[seat]})"
            )
    outcome = "0 differences"
    if args.desync_test or args.repair_refused:
        outcome = "the test desync reported by both"
    elif diverge:
        outcome = f"{repaired[0]} test desyncs repaired on both"
    summary = f"Pair completed the walk with {min(checked)} checked frames and {outcome}"
    if args.blackout_secs > 0:
        summary += f" (recovered from {args.blackout_secs:.1f}s blackout"
        if rebound_ports:
            summary += f" + port change {rebound_ports[0]}->{rebound_ports[1]}"
        summary += ")"
    print(summary, flush=True)


# What each seat must be told when the games can't link.
CONNECT_TESTS = {
    "silent": ("hasn't started", "hasn't started"),  # Neither gets the other's addresses.
    "blocked": ("", ""),  # Nothing arrives. The reason depends on this machine's network.
    "one-way": ("yours can't reach theirs", ""),  # Only P2's packets arrive.
}


def connect_test(args, root):
    """Keep the games from linking, and expect each to say why, early and when it gives up."""
    ids = [secrets.token_hex(8) for _ in range(2)]
    run = secrets.token_hex(8)
    env = prepare_env(args)
    proxy = NatProxy(args)
    proxy.blackout = args.connect_test == "blocked"
    proxy.mute = 0 if args.connect_test == "one-way" else None
    events = queue.Queue()
    games, hints, ended = [], [[], []], [[], []]
    try:
        for seat in range(2):
            game = launch_seat(args, root, seat, run, ids[seat], ids[1 - seat], env,
                               {"PODRACE_PC_TIMEOUT_MS": "18000"})
            games.append(game)
            for kind, stream in (("stdout", game.stdout), ("stderr", game.stderr)):
                threading.Thread(target=pump_stream, args=(stream, seat, kind, events), daemon=True).start()
        deadline = time.monotonic() + args.timeout
        streams = 4
        while streams:
            if time.monotonic() >= deadline:
                raise RuntimeError("The games didn't give up in time")
            try:
                seat, kind, line = events.get(timeout=0.1)
            except queue.Empty:
                continue
            if line is None:
                streams -= 1
            elif kind == "stderr" and line.startswith(b"Podrace PC: no link yet"):
                print(seat, line.decode(errors="replace").strip(), flush=True)
            elif kind == "stdout" and line.startswith(b"lk "):
                msg = json.loads(line[3:])
                if "signal" in msg:
                    forwarded = proxy.rewrite_signal(seat, msg)
                    if forwarded and args.connect_test != "silent":
                        try:
                            games[1 - seat].stdin.write(f"lk {json.dumps(forwarded)}\n".encode())
                            games[1 - seat].stdin.flush()
                        except OSError:
                            pass
                    continue
                print(seat, msg.get("status"), msg.get("detail"), flush=True)
                if msg.get("status") == "ended":
                    ended[seat].append(msg["detail"])
                elif msg.get("detail", "").startswith("No link yet. "):
                    hints[seat].append(msg["detail"])
                elif msg.get("status") == "playing":
                    raise RuntimeError("The games linked")
    finally:
        for game in games:
            stop_game(game)
        proxy.close()
    for seat, says in enumerate(CONNECT_TESTS[args.connect_test]):
        if not hints[seat] or len(ended[seat]) != 1 or not ended[seat][0].startswith("couldn't connect. "):
            raise RuntimeError(f"Seat {seat} didn't say why: hints={hints[seat]} ended={ended[seat]}")
        if says not in hints[seat][-1] or says not in ended[seat][0]:
            raise RuntimeError(f"Seat {seat} gave another reason than {says!r}: {ended[seat][0]}")
    print(f"Connection test passed: both seats said why they couldn't connect ({args.connect_test})", flush=True)


def play(args, root):
    """Play a replay to its end, and report what the game said of it."""
    extra = {
        "PODRACE_PC_REPLAY": str(args.play.resolve()),
        "PODRACE_PC_REPLAY_FAST": "1",
        "PODRACE_PC_REPLAY_STATES": "" if args.untrusted else "1",
        "PODRACE_PC_LINK": "",
        "PODRACE_PC_SCRIPT": "",
        "PODRACE_PC_ROOMS": ",".join(map(str, args.rooms or ())),
        "PODRACE_PC_ROOM_FRAMES": str(args.room_frames),
        "PODRACE_PC_TOUR": "3" if args.rooms else "2" if args.soak is not None else "1" if args.tour else "",
    }
    game = launch_seat(args, root, 0, "", "", "", prepare_env(args), extra)
    events = queue.Queue()
    for kind, stream in (("stdout", game.stdout), ("stderr", game.stderr)):
        threading.Thread(target=pump_stream, args=(stream, 0, kind, events), daemon=True).start()
    deadline = time.monotonic() + args.timeout
    ended, streams = None, 2
    try:
        while streams:
            if time.monotonic() >= deadline:
                raise RuntimeError("The replay didn't end in time")
            try:
                _, kind, line = events.get(timeout=0.5)
            except queue.Empty:
                continue
            if line is None:
                streams -= 1
                continue
            text = line.decode(errors="replace").strip()
            if '"status":"playing"' not in text:
                print(text, flush=True)
            if kind == "stdout" and text.startswith("lk ") and '"status":"ended"' in text:
                ended = json.loads(text[3:])
        game.wait(10)
    finally:
        if game.poll() is None:
            game.kill()
            game.wait()
    if not ended:
        raise RuntimeError(f"The replay never ended (rc={game.returncode})")
    if game.returncode != args.expect:
        raise RuntimeError(f"Expected exit code {args.expect}, not {game.returncode}")
    print(f"Replay ended: {ended.get('detail')}", flush=True)


def solo(args, root):
    """Play the script alone while recording it, as a solo run is."""
    extra = {
        "PODRACE_PC_LINK": "",
        "PODRACE_PC_RECORD": str(args.record.resolve()),
        "PODRACE_PC_TEST_QUIT": str(args.frames),
    }
    game = launch_seat(args, root, 0, "", "", "", prepare_env(args), extra)
    events = queue.Queue()
    for kind, stream in (("stdout", game.stdout), ("stderr", game.stderr)):
        threading.Thread(target=pump_stream, args=(stream, 0, kind, events), daemon=True).start()
    deadline = time.monotonic() + args.timeout
    reached, recorded, streams = 0, None, 2
    try:
        while streams:
            if time.monotonic() >= deadline:
                raise RuntimeError(f"The solo run only got to frame {reached}")
            try:
                _, _, line = events.get(timeout=0.5)
            except queue.Empty:
                continue
            if line is None:
                streams -= 1
                continue
            text = line.decode(errors="replace").strip()
            if text.startswith("PC solo frame="):
                reached = int(text.split()[2].split("=")[1])
                continue
            print(text, flush=True)
            if text.startswith("Podrace PC: replay recorded"):
                recorded = text
        game.wait(10)
    finally:
        if game.poll() is None:
            game.kill()
            game.wait()
    if reached + 60 <= args.frames or not recorded or "INCOMPLETE" in recorded:
        raise RuntimeError(f"The solo recording is incomplete: frame {reached}, {recorded}")
    print(f"Solo run recorded to frame {reached}", flush=True)


def open_relay(args):
    if args.relay_listen:
        host, port = args.relay_listen.rsplit(":", 1)
        srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        srv.bind((host, int(port)))
        srv.listen(1)
        srv.settimeout(args.timeout)
        conn, addr = srv.accept()
        conn.settimeout(None)
        srv.close()
        print(f"Relay accepted peer from {addr}", flush=True)
        return conn
    host, port = args.relay_connect.rsplit(":", 1)
    deadline = time.monotonic() + args.timeout
    while True:
        try:
            conn = socket.create_connection((host, int(port)), timeout=5)
            conn.settimeout(None)  # The relay is idle for most of the run.
            return conn
        except OSError:
            if time.monotonic() >= deadline:
                raise
            time.sleep(0.2)


def pair_remote(args, root):
    conn = open_relay(args)
    rfile = conn.makefile("rb")
    wfile = conn.makefile("wb")
    if args.seat == 0:
        ids = [secrets.token_hex(8), secrets.token_hex(8)]
        run = secrets.token_hex(8)
        hello = {"run": run, "ids": ids, "delay": args.delay, "frames": args.frames}
        wfile.write((json.dumps(hello) + "\n").encode())
        wfile.flush()
    else:
        hello = json.loads(rfile.readline().decode())
        run = hello["run"]
        ids = hello["ids"]
        args.delay = hello["delay"]
        args.frames = hello["frames"]

    env = prepare_env(args)
    events = queue.Queue()
    checked = [0, 0]
    progress = [Progress(), Progress()]
    ended = False
    peer_done = threading.Event()
    # One machine can simulate a poor connection for both. Its own game is reached over loopback.
    here, there = conn.getsockname()[0], conn.getpeername()[0]
    proxy = None
    if needs_net_proxy(args):
        proxy = NatProxy(args, [here if seat == args.seat else "127.0.0.1" for seat in range(2)])
    game = launch_seat(args, root, args.seat, run, ids[args.seat], ids[1 - args.seat], env)

    def relay_reader():
        try:
            for raw in rfile:
                msg = json.loads(raw.decode())
                if "signal" in msg:
                    if proxy:
                        msg = proxy.rewrite_remote(1 - args.seat, msg, there, "127.0.0.1")
                        if msg is None:
                            continue
                    game.stdin.write(f"lk {json.dumps(msg)}\n".encode())
                    game.stdin.flush()
                elif msg.get("done"):
                    peer_done.set()
        except OSError:
            pass

    threading.Thread(target=relay_reader, daemon=True).start()
    for kind, stream in (("stdout", game.stdout), ("stderr", game.stderr)):
        threading.Thread(
            target=pump_stream, args=(stream, args.seat, kind, events), daemon=True
        ).start()

    try:
        start = time.monotonic()
        while checked[args.seat] < args.frames:
            if time.monotonic() - start >= args.timeout:
                raise RuntimeError(f"Seat {args.seat} timed out at frame {checked[args.seat]}")
            try:
                seat, kind, line = events.get(timeout=1.0)
            except queue.Empty:
                continue
            if line is None:
                if kind == "stdout":
                    raise RuntimeError(f"Seat {args.seat} exited before the walk completed")
                continue
            if kind == "stdout" and line.startswith(b"lk "):
                msg = json.loads(line[3:])
                if "signal" in msg:
                    if proxy:
                        msg = proxy.rewrite_remote(args.seat, msg, "127.0.0.1", here)
                        if msg is None:
                            continue
                    wfile.write((json.dumps(msg) + "\n").encode())
                    wfile.flush()
                    continue
                if msg.get("status") == "ended":
                    ended = True
            progress[seat].update(seat, line)
            checked[seat] = progress[seat].checked
        progress[args.seat].verify(args, root / str(args.seat))
        wfile.write(b'{"done":true}\n')
        wfile.flush()
        peer_done.wait(30)
    finally:
        stop_game(game)
        if proxy:
            print(f"Simulated link: {proxy.received} packets, {proxy.dropped} dropped", flush=True)
            proxy.close()
        try:
            conn.close()
        except OSError:
            pass
    while not events.empty():
        seat, kind, line = events.get_nowait()
        if kind == "stdout" and line and b'"status":"ended"' in line:
            ended = True
        elif kind == "stderr" and line and line.startswith(b"Podrace PC: "):
            print(seat, line.decode(errors="replace").strip(), flush=True)
    if game.returncode or not ended:
        raise RuntimeError(
            f"Seat {args.seat} failed to stop cleanly (rc={game.returncode}, ended={ended})"
        )
    print(
        f"Seat {args.seat} completed the walk with {checked[args.seat]} checked frames and 0 differences",
        flush=True,
    )


def build_parser():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("exe", type=Path)
    parser.add_argument("build", type=Path)
    parser.add_argument("--prefix", type=Path)
    parser.add_argument("--delay", type=int, choices=range(7), default=0)
    parser.add_argument("--frames", type=int)
    parser.add_argument("--fast", action="store_true",
                        help="unpaced local simulation check, never for timing or display tests")
    parser.add_argument("--timeout", type=int, default=600)
    parser.add_argument("--seat", type=int, choices=(0, 1))
    parser.add_argument("--relay-listen")
    parser.add_argument("--relay-connect")
    parser.add_argument("--blackout-secs", type=float, default=0.0)
    parser.add_argument("--blackout-frame", type=int, default=1200)
    parser.add_argument("--address-change", action="store_true")
    parser.add_argument("--timeout-test", action="store_true")
    parser.add_argument(
        "--connect-test", choices=CONNECT_TESTS, help="keep the games from linking and expect each to say why"
    )
    parser.add_argument("--latency", type=float, default=0.0, help="one-way UDP delay in ms")
    parser.add_argument(
        "--jitter",
        type=float,
        default=0.0,
        help="one-way UDP delay jitter in ms (+/- range, uniform, clamped at 0)",
    )
    parser.add_argument(
        "--jitter-seed",
        type=int,
        default=0,
        help="RNG seed for deterministic UDP jitter",
    )
    parser.add_argument("--loss", type=float, default=0.0, help="UDP packet loss in percent")
    parser.add_argument(
        "--unlike",
        action="store_true",
        help="run P2 as another machine: widescreen, and D3DX maths for another CPU",
    )
    parser.add_argument(
        "--desync-test", action="store_true", help="send one wrong hash and expect both games to report it"
    )
    parser.add_argument(
        "--repair-test",
        type=lambda text: [int(frame) for frame in text.split(",")],
        metavar="FRAMES",
        help="change P2's game on these frames of play, such as 2000,3600, and expect each to be repaired",
    )
    parser.add_argument(
        "--repair-refused",
        action="store_true",
        help="turn repairs off, and expect both games to report the --repair-test desync",
    )
    parser.add_argument(
        "--door-test",
        type=int,
        choices=(0, 1),
        metavar="SEAT",
        help="with --tour --repair-test 1649, only this player reaches the next room until the repair",
    )
    parser.add_argument(
        "--drift-test", action="store_true", help="change P2's level behind the state hash and expect only the audit to see it"
    )
    parser.add_argument(
        "--lose-device", type=int, metavar="FRAMES", help="lose the Direct3D device this often, as alt-tab does"
    )
    parser.add_argument("--synctest", type=int, choices=range(9), default=0)
    parser.add_argument("--mods", metavar="IDS", default="", help="mods to turn on, with commas between")
    parser.add_argument("--guest-mods", metavar="IDS", default="", help="more of them, only in P2's game")
    parser.add_argument("--fullscreen", action="store_true", help="exclusive fullscreen, as on Windows")
    parser.add_argument("--tour", action="store_true", help="test diner, Negotiations and Invasion of Naboo")
    parser.add_argument("--soak", type=int, metavar="SEED", help="random pads across three rooms")
    parser.add_argument("--rooms", type=room_list, metavar="LIST", help="random pads in each of these rooms, as in 2-4,8")
    parser.add_argument("--room-frames", type=int, default=ROOM_FRAMES, help="how long --rooms gives each room")
    parser.add_argument("--saves", type=Path, help="continue from the saves in this folder, or fill it if there are none")
    parser.add_argument("--stick", action="store_true", help="with --soak, mostly analog directions")
    parser.add_argument("--gait", action="store_true", help="show Player 1's speed at several stick tilts")
    parser.add_argument("--d3d9", type=Path, help="d3d9.dll to put beside the game, such as DXVK's")
    parser.add_argument("--no-sound", action="store_true", help="run in Wine without a sound device")
    parser.add_argument("--record", type=Path, help="record seat 0's confirmed inputs to a .podrace-pc replay")
    parser.add_argument("--record-guest", type=Path, help="the same for seat 1")
    parser.add_argument("--solo", action="store_true", help="play P1's script alone, recording it to --record")
    parser.add_argument("--play", type=Path, metavar="FILE", help="play a replay to its end instead, unpaced")
    parser.add_argument("--untrusted", action="store_true", help="with --play, don't load the file's game states")
    parser.add_argument("--expect", type=int, default=0, help="the exit code --play must end with")
    parser.add_argument("--shots", type=lambda text: [int(frame) for frame in text.split(",")], metavar="FRAMES",
                        help="save a picture of both games at these frames, such as 1400,1590,3300")
    parser.add_argument("--shots-to", type=Path, default=Path("."), metavar="DIR", help="where --shots puts them")
    return parser


def validate_args(parser, args):
    if args.rooms:
        args.tour = True
        args.frames = FIRST_ROOM + args.room_frames * len(args.rooms)
    args.resume = bool(args.saves and any(args.saves.glob("lsw_*")))
    if args.saves:
        args.tour = True
    if args.soak is not None:
        args.tour = True
        if args.frames is None:
            args.frames = 20400
    if (
        not math.isfinite(args.loss)
        or not 0 <= args.loss < 100
        or not math.isfinite(args.latency)
        or args.latency < 0
        or not math.isfinite(args.jitter)
        or args.jitter < 0
    ):
        parser.error("Expected finite nonnegative latency and jitter, and loss below 100 percent")
    if args.fast and (
        args.seat is not None or args.solo or args.play or args.connect_test or needs_net_proxy(args)
        or args.blackout_secs or args.address_change or args.timeout_test or args.soak is not None
        or args.lose_device or args.fullscreen or args.shots or args.gait
        or os.getenv("PODRACE_PC_TEST_HITCH") or os.getenv("PODRACE_PC_TEST_VBLANK_HZ")
    ):
        parser.error("--fast requires a local pair without timing, soak or display tests")
    if args.solo and not args.record:
        parser.error("--solo needs --record")
    if args.frames is None:
        args.frames = 4200 if args.tour else 6780
    if args.seat is not None and args.synctest:
        parser.error("Sync tests require local two-seat mode")
    if (args.seat is not None) != bool(args.relay_listen or args.relay_connect):
        parser.error("Use --seat with --relay-listen or --relay-connect for cross-machine runs")
    if args.seat is not None and (args.blackout_secs > 0 or args.address_change or args.timeout_test or args.connect_test):
        parser.error("Blackout/timeout simulation requires local two-seat mode")
    if args.timeout_test and args.blackout_frame == 1200:
        args.blackout_frame = 120
    return args


def main(argv=None):
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(143))  # stop the games on the way out
    parser = build_parser()
    args = parser.parse_args(argv)
    validate_args(parser, args)
    if args.soak is not None:
        print(f"Soak seed={args.soak} frames={args.frames}", flush=True)
    args.exe = args.exe.resolve()
    args.runner = (args.build / "podrace-pc.exe").resolve()
    if hashlib.sha256(args.exe.read_bytes()).hexdigest() != JP:
        parser.error("Expected the stock Japanese 1.0 executable")
    if not args.play:
        # The game continues a recording that is already there.
        for old in filter(None, (args.record, args.record_guest)):
            old.unlink(missing_ok=True)
    with tempfile.TemporaryDirectory() as temp:
        args.prefix = (args.prefix or Path(temp) / "wine").resolve()
        try:
            if args.play:
                play(args, Path(temp))
            elif args.connect_test:
                connect_test(args, Path(temp))
            elif args.solo:
                solo(args, Path(temp))
            elif args.seat is None:
                pair_local(args, Path(temp))
            else:
                pair_remote(args, Path(temp))
        finally:
            keep_shots(args, Path(temp))
    return 0


if __name__ == "__main__":
    sys.exit(main())
