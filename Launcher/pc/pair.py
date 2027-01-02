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
import itertools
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

from pair_inputs import (FIRST_ROOM, ROOM_FRAMES, after_movie, gait, resume, room_list, soak, tour, visit, walk)
from pair_net import NatProxy, needs_net_proxy
from pair_profile import profile

JP = "e224197c7ca58891d8bc0f3da6a3d29ed9ff213f9b8ef52e3708ec0db2f0921b"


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


def wine():
    """The Wine that players get, where the launcher has put it. The system's can behave differently: only Proton's
    called the launcher's pipe something else, and then no replay opened."""
    data = Path(os.getenv("XDG_DATA_HOME") or Path.home() / ".local/share")
    own = data / "podrace/wine/current/bin/wine"
    return os.getenv("PODRACE_WINE") or (str(own) if own.exists() else "wine")


def recorded_saves(path):
    """Each save and options file a recording began with (docs/pc-replay-format.md, SAVES)."""
    data, at = path.read_bytes(), 8
    while at + 5 <= len(data):
        tag, size = struct.unpack_from("<BI", data, at)
        if tag == 2:
            break
        at += 9 + size
    else:
        return
    at += 5
    files, at = struct.unpack_from("<H", data, at)[0], at + 2
    for _ in range(files):
        length, at = struct.unpack_from("<H", data, at)[0], at + 2
        name, at = data[at:at + length].decode(), at + length
        size, at = struct.unpack_from("<I", data, at)[0], at + 4
        yield name, data[at:at + size]
        at += size


def for_game(path, root):
    """A recording as the game reads it. Podrace packs its own once they're over: docs/pc-replay-format.md#packed."""
    data = path.read_bytes()
    if data[:8] != b"PODP\5\0\0\0":
        return path
    from compression import zstd  # Python 3.14

    meta = 17 + struct.unpack_from("<I", data, 9)[0]
    (unpacked := root / path.name).write_bytes(b"PODP\4\0\0\0" + data[8:meta] + zstd.decompress(data[meta:]))
    return unpacked


def launch_seat(args, root, seat, run, me, peer, base_env, extra_env=None):
    folder = root / str(seat)
    folder.mkdir()
    shutil.copyfile(args.exe, folder / "LegoStarwars.exe")
    shutil.copyfile(args.exe.parent / "binkw32.dll", folder / "binkw32.dll")
    if args.d3d9:
        shutil.copyfile(args.d3d9, folder / "d3d9.dll")
    link_data_dir(args.exe.parent / "lego_data", folder / "lego_data")
    if args.options:
        # Co-op loads the host's options so the two games stay the same. Each seat still
        # hears its own Music setting from --options.
        host = Path(args.options[0]).resolve()
        own = Path(args.options[seat]).resolve()
        shutil.copyfile(host, folder / "SWLEGO.BIN")
        extra_env = dict(extra_env or {}, PODRACE_PC_OPTIONS=str(own))
    for name, data in recorded_saves(args.play) if args.play else ():
        file = folder / name
        file.parent.mkdir(exist_ok=True)
        file.write_bytes(data)
    if args.resume:
        shutil.copytree(args.saves, folder, dirs_exist_ok=True)
        script = resume(seat)
    elif args.rooms:
        script = visit(seat, args.soak or 0, args.rooms, args.room_frames)
    elif args.soak is not None:
        script = soak(seat, args.soak, args.frames, args.stick)
    else:
        script = (gait if args.gait else tour if args.tour else walk)(seat)
    if args.movie:
        script = after_movie(seat, script)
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
        **({"PODRACE_PC_ROAM": "1"} if args.roam else {}),
        PODRACE_PC_ROOM_END=str(args.room_end or 0),
        PODRACE_PC_TOUR="3" if args.rooms else "2" if args.soak is not None else str(int(args.tour)),
        PODRACE_PC_SYNCTEST=str(args.synctest),
        PODRACE_PC_SYNCTEST_EVERY=str(args.sync_every),
        PODRACE_PC_TRACE="1",
        PODRACE_WINDOWED="1",
        PODRACE_PC_RESOLUTION="640x480",
    )
    if args.movie:
        settings["PODRACE_PC_TEST_MOVIE"] = "1"
    if args.shots:
        settings["PODRACE_PC_TEST_SHOTS"] = ",".join(map(str, sorted(args.shots)))
    if args.fullscreen:
        del settings["PODRACE_WINDOWED"], settings["PODRACE_PC_RESOLUTION"]
    if seat and args.guest_mods:
        settings["PODRACE_PC_MODS"] = ",".join(filter(None, (args.mods, args.guest_mods)))
        settings["PODRACE_PC_MOD_OPTIONS"] = ",".join(filter(None, (args.mod_options, args.guest_mod_options)))
    if extra_env:
        settings.update(extra_env)
    if os.name == "nt":
        cmd = [str(args.runner)]
    else:
        cmd = [wine(), str(args.runner)]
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

    It keeps time like a real one, so the games run as they would with speakers. A prefix always gets the same
    name: Wine remembers every output it has seen, and with hundreds of them a game takes minutes to start.
    """
    if subprocess.run(["pactl", "info"], capture_output=True).returncode:
        return  # no sound server to play through
    sink = f"podrace_test_{hashlib.sha256(env['WINEPREFIX'].encode()).hexdigest()[:12]}"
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
        return dict(os.environ, PODRACE_PC_MODS=args.mods, PODRACE_PC_MOD_OPTIONS=args.mod_options)
    program = wine()
    env = dict(
        os.environ,
        WINEPREFIX=str(args.prefix),
        PODRACE_PC_MODS=args.mods,
        PODRACE_PC_MOD_OPTIONS=args.mod_options,
        WINEDEBUG="-all",
        WINEDLLOVERRIDES="winemenubuilder.exe=d;mscoree,mshtml=;wineusb.sys=d"
        + (";d3d9=n" if args.d3d9 else ""),
        # Wine's SDL would take a plugged-in GameCube adapter from whoever is playing with it.
        SDL_JOYSTICK_HIDAPI="0",
        SDL_HIDAPI_LIBUSB="0",
    )
    if not (args.prefix / "system.reg").exists():
        subprocess.run([program, "wineboot", "--init"], env=env, check=True, timeout=120)
    silence(env)
    if args.no_sound:
        driver = [program, "reg", "{}", r"HKCU\Software\Wine\Drivers", "/v", "Audio", "/f"]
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
    def __init__(self, expect_desync=False, expect_drift=False, diverge=(), refused=False, loads=0):
        self.reached = set()
        self.initial = {}
        self.moved = set()
        self.tested = set()
        self.states = set()
        self.expect_desync = expect_desync
        self.expect_drift = expect_drift
        self.drifted = set()
        self.diverge = diverge  # Frames where a game is changed, for a repair.
        # Everything has been checked again long before this many frames have passed. The tour's
        # opening crawl has to end first, and so does what --rooms has at that frame: a load, or a status
        # screen that stays for the whole of its turn, with the next chapter's opening text after it.
        self.wait = max(1200, loads + 1700 if loads > ROOM_FRAMES else 0) if loads or any(1650 < test < 2760 for test in diverge) else 64
        self.repairs = []
        self.gave_up = False
        self.refused = refused
        self.corrected = 0
        self.checked = 0
        self.delays = []  # Each change, as (step, in play, in loads).
        self.histories = []  # Where each began. Nothing can be repaired unless both games' are the same.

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
        if match := re.match(r"Podrace PC: input delay \d+->(\d+), in loads \d+->(\d+), from step (\d+)", text):
            self.delays.append((int(match[3]), int(match[1]), int(match[2])))
        if text.startswith("PC history from "):
            self.histories.append(int(text.split()[3]))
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
        # They can walk out again before a state line, but the change of room is always logged.
        match = re.match(r"Podrace PC: room from=\d+ to=(\d+) ", text)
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
        if args.soak is not None:
            states.remove("save")  # A soak never asks for one.
        if args.tour and args.synctest and not states <= self.states:
            raise RuntimeError(f"Missing sync test coverage in {states}, got {self.states}")
        # A soak shares the tour's checks but never asks for a save.
        if args.tour and args.soak is None and not (folder / "lsw_0" / "LSW.BIN").is_file():
            raise RuntimeError("The test save was not written")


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
                 args.repair_refused, args.room_frames if args.rooms else 0) for _ in range(2)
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
    latency_changes = list(args.latency_change)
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
            if seat == args.repair_seat and diverge:
                seat_env["PODRACE_PC_TEST_DIVERGE"] = ",".join(map(str, diverge))
                if args.repair_keep_level:
                    seat_env["PODRACE_PC_TEST_KEEP_LEVEL"] = "1"
            if seat == 1 and args.drift_test:
                seat_env["PODRACE_PC_TEST_DRIFT"] = "1000"
            if args.music and args.music[seat] == "off":
                seat_env["PODRACE_PC_MUSIC"] = "0"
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
            while latency_changes and min(checked) >= latency_changes[0][0]:
                _, latency = latency_changes.pop(0)
                proxy.latency = latency / 1000
                print(f"Simulated link: {latency:g} ms each way from checked={checked}", flush=True)
            if use_proxy and blackout_started is None and min(checked) >= args.blackout_frame:
                with proxy.lock:
                    if args.blackout_seat is None:
                        proxy.blackout = True
                    else:
                        proxy.mute = args.blackout_seat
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
                    proxy.mute = None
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
                    if args.ipv6 and len(msg["signal"].split()[5]) != 32:
                        forwarded = None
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
            if args.latency_change and (
                not progress[0].delays or progress[0].delays != progress[1].delays[: len(progress[0].delays)]
            ):
                raise RuntimeError(f"The delays didn't follow the link: {[p.delays for p in progress]}")
            if repaired != [0 if args.repair_refused else len(diverge)] * 2:
                raise RuntimeError(f"Unexpected repairs: {repaired}")
            if [result.gave_up for result in progress] != [args.repair_refused] * 2 and not args.desync_test:
                raise RuntimeError("Both games must say when a desync isn't repaired")
            if desynced != [int(args.desync_test or args.repair_refused)] * 2:
                raise RuntimeError(f"Unexpected desync reports: {desynced}")
            if not (args.desync_test or args.repair_refused or args.door_test is not None):
                for frames in zip(*(result.histories for result in progress)):
                    if frames[0] != frames[1]:
                        raise RuntimeError(f"The histories to repair from began on different frames: {frames}")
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


def go_on(recording, path, speed, game):
    """Write a recording as a watcher's launcher does while the run is still going: in uneven pieces, and with
    nothing for a while when the connection drops. It ends without a FOOTER, as after a crash."""
    data, at, frames, dropped = recording.read_bytes(), 8, 0, False
    uneven = random.Random(1)
    start = time.monotonic()
    with path.open("ab", buffering=0) as file:
        file.write(data[:3])
        held = data[3:8]
        while at < len(data):
            tag, size = data[at], struct.unpack_from("<I", data, at + 1)[0]
            if tag == 4:
                break
            if tag == 3:
                frames = struct.unpack_from("<I", data, at + 5)[0]
                while time.monotonic() < start + frames / 60 / speed:
                    time.sleep(0.02)
                if not dropped and frames > 1500:
                    dropped = True
                    time.sleep(12 / speed)
            held += data[at:at + 9 + size]
            at += 9 + size
            cut = uneven.randrange(len(held) + 1)
            file.write(held[:cut])
            held = held[cut:]
        file.write(held)
    game.stdin.write(b'lk {"over":true}\n')
    game.stdin.flush()


def play(args, root, more=None, expect=None):
    """Play a replay to its end, and report what the game said of it. Returns how often it went to a stored moment."""
    expect = args.expect if expect is None else expect
    extra = {
        "PODRACE_PC_REPLAY": str(args.play.resolve()),
        "PODRACE_PC_REPLAY_FAST": "0" if args.seeks or args.watch else "1",
        "PODRACE_PC_REPLAY_SPEED": "5" if args.seeks or args.watch else "",  # 8 times.
        "PODRACE_PC_REPLAY_FROM": str(args.seeks[0]) if args.seeks else "",
        "PODRACE_PC_TEST_SEEKS": ",".join(map(str, args.seeks[1:])) if args.seeks else "",
        "PODRACE_PC_REPLAY_STATES": "" if args.untrusted else "1",
        "PODRACE_PC_TEST_DIVERGE": ",".join(map(str, args.repair_test or ())),
        "PODRACE_PC_TEST_KEEP_LEVEL": "1",  # It stays different for longer than in co-op.
        "PODRACE_PC_LINK": "",
        "PODRACE_PC_SCRIPT": "",
        "PODRACE_PC_ROOMS": ",".join(map(str, args.rooms or ())),
        "PODRACE_PC_ROOM_FRAMES": str(args.room_frames),
        "PODRACE_PC_TOUR": "3" if args.rooms else "2" if args.soak is not None else "1" if args.tour else "",
    }
    if not args.live and os.name != "nt":
        extra["PODRACE_PC_LOCAL_PIPE"] = "1"  # As the launcher does (prepare_command in podrace/src/pc.rs).
    if args.live:
        live = root / "live.podrace-pc"
        live.touch()
        extra |= {"PODRACE_PC_REPLAY": str(live), "PODRACE_PC_REPLAY_LIVE": "1",
                  "PODRACE_PC_REPLAY_FAST": str(int(args.live > 1))}
    extra |= more or {}
    jumps = bool(extra["PODRACE_PC_TEST_SEEKS"])
    game = launch_seat(args, root, 0, "", "", "", prepare_env(args), extra)
    if args.profile:
        profiler = threading.Thread(target=profile, args=(args, root / "0", root / "perf.data"), daemon=True)
        profiler.start()
    if args.live:
        threading.Thread(target=go_on, args=(args.play, live, args.live, game), daemon=True).start()
    events = queue.Queue()
    for kind, stream in (("stdout", game.stdout), ("stderr", game.stderr)):
        threading.Thread(target=pump_stream, args=(stream, 0, kind, events), daemon=True).start()
    deadline = time.monotonic() + args.timeout
    ended, streams = None, 2
    reached, restored, clean, corrected = [], 0, False, 0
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
            if text.startswith("Podrace PC: restored frame "):
                restored += 1
            corrected += text.startswith("Podrace PC: replay corrected ")
            if jumps:
                if match := re.match(r"Podrace PC: replay reached frame (\d+)", text):
                    reached.append(int(match[1]))
                if text.startswith("Podrace PC: replay seeked "):
                    clean = (" mismatches=0 " in text) is not bool(args.repair_test) and " hashes=0 " not in text
            if kind == "stdout" and text.startswith("lk ") and '"status":"ended"' in text:
                ended = json.loads(text[3:])
        game.wait(10)
    finally:
        if game.poll() is None:
            game.kill()
            game.wait()
    if not ended:
        raise RuntimeError(f"The replay never ended (rc={game.returncode})")
    if game.returncode != expect:
        raise RuntimeError(f"Expected exit code {expect}, not {game.returncode}")
    if jumps and (reached != args.seeks or not clean or not restored):
        raise RuntimeError(f"Seek check failed: reached={reached}, restored={restored}, clean={clean}")
    if jumps and args.repair_test and corrected:
        raise RuntimeError(f"States of the recording were put on top of a room that began differently: {corrected}")
    print(f"Replay ended: {ended.get('detail')}", flush=True)
    if args.profile:
        profiler.join()
    return restored


def pack(args, root):
    """Pack what a hidden game prepared, as the launcher does afterwards. None without a launcher beside the DLL."""
    launcher = args.build / "podrace"
    if not launcher.exists():
        print(f"There is no launcher in {args.build}, so nothing is checked with a packed file", flush=True)
        return None
    # It stops once it has no more input.
    with subprocess.Popen([launcher, "--pack-jumps", args.exe.parent, root / "cache.seek"], stdin=subprocess.PIPE) as work:
        if work.wait(args.timeout):
            raise RuntimeError("What the hidden game prepared couldn't be packed")
    return {"PODRACE_PC_REPLAY_CACHE": str(root / "cache.packed")}


def frozen_places(path):
    """Steps that show what the game froze for a pause or a wipe, from a file that a hidden game made (replay-cache.c). The
    launcher leaves those pictures out, so the game makes them again, and it keeps the last few. So first come the last
    steps that show each, from the latest on back, then the first ones."""
    data, at, frozen, in_view = path.read_bytes(), 4, [], set()
    while at < struct.unpack_from("<I", data, 32)[0]:
        _, units, state, _ = struct.unpack_from("<4I", data, at * 16)
        words = struct.unpack_from("<51I", data, (at + state) * 16)
        pictures = (at + state) * 16 + 51 * 4 + (words[2] + words[3]) * 8
        frozen += [struct.unpack_from("<I", data, pictures + i * 8)[0] for i in range(words[4])]
        in_view.update(words[0] - i for i in range(128) if words[10 + i // 32] >> i % 32 & 1)
        at += units
    frozen.sort(reverse=True)
    until = [next(step for step in itertools.count(at + 1) if step + 1 not in in_view or step in frozen) for at in frozen]
    return until + [at + 1 for at in frozen]


def same_pictures(args, root):
    """Go to places in a replay as someone watching does, once a hidden game has prepared it. Each has to show what it
    does when the replay is played to there."""
    straight = {"PODRACE_PC_REPLAY_FAST": "1", "PODRACE_PC_REPLAY_FROM": "", "PODRACE_PC_TEST_SEEKS": ""}
    cache = {"PODRACE_PC_REPLAY_CACHE": str(root / "cache.seek")}
    landings = {"PODRACE_PC_TEST_SHOTS": "landings"}

    def go(name, more, expect):
        (root / name).mkdir()
        play(args, root / name, more, expect)

    go("prepared", straight | cache | {"PODRACE_PC_REPLAY_PREPARE": "1"}, 0)
    args.seeks += [place for place in frozen_places(root / "cache.seek") if place not in args.seeks]
    go("played", straight | {"PODRACE_PC_TEST_SHOTS": ",".join(map(str, sorted(set(args.seeks))))}, 0)
    go("jumped", cache | landings, args.expect)
    jumps = ["jumped"]
    if packed := pack(args, root):
        jumps.append("packed")
        go("packed", packed | landings, args.expect)
    wrong = []
    for name, frame in itertools.product(jumps, args.seeks):
        played, jumped = (root / name / "0" / f"shot-{frame}.bmp" for name in ("played", name))
        if not played.exists() or not jumped.exists() or played.read_bytes() != jumped.read_bytes():
            wrong.append(frame)
            for shot in filter(Path.exists, (played, jumped)):
                args.shots_to.mkdir(parents=True, exist_ok=True)
                write_png(args.shots_to / f"{frame}-{shot.parent.parent.name}.png", shot)
    if wrong:
        raise RuntimeError(f"These don't show the same after a jump (pictures in {args.shots_to}): {wrong}")
    print(f"All {len(args.seeks)} places show the same after a jump, {' and '.join(jumps)}", flush=True)


def film(args, root, more):
    """Play a replay as a game does that makes a part of a video (video.h). Returns its pictures by their time, where
    its sound begins, that sound, and how often it went to a stored moment."""
    pictures, begins, sound = {}, [], bytearray()

    def take(listener):
        with listener, listener.accept()[0] as launcher, launcher.makefile("rb") as data:
            data.read(24)
            while len(head := data.read(16)) == 16:
                kind, size, ns = struct.unpack("<BxxxIQ", head)
                body = data.read(size)
                if kind == 1:
                    pictures.setdefault(ns, []).append(hashlib.sha256(body).hexdigest())
                elif kind == 2:
                    begins.append(ns)
                    sound.extend(body[8:])
                else:
                    break
            launcher.shutdown(socket.SHUT_RDWR)

    root.mkdir()
    listener = socket.create_server(("127.0.0.1", 0))
    taking = threading.Thread(target=take, args=(listener,), daemon=True)
    taking.start()
    restored = play(args, root, more | {"PODRACE_VIDEO": f"{listener.getsockname()[1]}:640x480"}, 0)
    taking.join(10)
    return pictures, round(begins[0] * 48000 / 10**9) if begins else 0, bytes(sound), restored


def same_films(args, root):
    """Make parts of a video with games that start at a stored moment, once a hidden game has prepared the replay. Each has
    to be the same as in a video by one game that plays all of it."""
    whole, whole_begins, whole_sound, _ = film(args, root / "whole", {})
    cache = {"PODRACE_PC_REPLAY_CACHE": str(root / "cache.seek")}
    (root / "prepared").mkdir()
    play(args, root / "prepared", cache | {"PODRACE_PC_REPLAY_PREPARE": "1"}, 0)
    wrong = []
    for stored, (first, end) in itertools.product(filter(None, (cache, pack(args, root))), args.films):
        part = {"PODRACE_PC_VIDEO_FROM": str(first), "PODRACE_PC_VIDEO_TO": str(end)}
        name = Path(stored["PODRACE_PC_REPLAY_CACHE"]).suffix[1:]
        pictures, begins, sound, restored = film(args, root / f"{name}-{first}", stored | part)
        if not restored or not pictures:
            raise RuntimeError(f"The part from {first} didn't start at a stored moment")
        there = {ns: shown for ns, shown in whole.items() if min(pictures) <= ns <= max(pictures)}
        different = sum(there.get(ns) != pictures.get(ns) for ns in there.keys() | pictures.keys())
        at = (begins - whole_begins) * 4
        heard = bool(sound) and sound == whole_sound[at:at + len(sound)]
        if different or not heard:
            wrong.append(f"{first}-{end}, {name}: {different} of {len(there)} pictures" + ("" if heard else ", and the sound"))
    if wrong:
        raise RuntimeError(f"These differ in a video whose games start at a stored moment: {'; '.join(wrong)}")
    print(f"All {len(args.films)} parts of a video are the same from a stored moment", flush=True)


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
    parser.add_argument("--blackout-seat", type=int, choices=(0, 1), help="only this seat's own packets go nowhere")
    parser.add_argument("--blackout-frame", type=int, default=1200)
    parser.add_argument("--address-change", action="store_true")
    parser.add_argument("--timeout-test", action="store_true")
    parser.add_argument(
        "--connect-test", choices=CONNECT_TESTS, help="keep the games from linking and expect each to say why"
    )
    parser.add_argument("--latency", type=float, default=0.0, help="one-way UDP delay in ms")
    parser.add_argument(
        "--latency-change",
        type=lambda text: [(int(at), float(ms)) for at, ms in (part.split(":") for part in text.split(","))],
        default=[],
        metavar="FRAME:MS,...",
        help="change --latency during the run, as in 1500:100,3000:15, and expect both games' delays to follow",
    )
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
        "--ipv6",
        action="store_true",
        help="offer the games only each other's IPv6 addresses; needs a PC with IPv6 internet",
    )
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
        help="change one game on these frames of play, such as 2000,3600, and expect each to be repaired",
    )
    parser.add_argument(
        "--repair-seat", type=int, choices=(0, 1), default=1, help="whose game --repair-test changes: P2's (1) unless set"
    )
    parser.add_argument(
        "--repair-keep-level",
        action="store_true",
        help="have --repair-test leave the level's own tables alone, as the game can crash on what it changes there",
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
    parser.add_argument("--sync-every", type=int, metavar="STEPS",
                        help="go back on every one of this many steps: each (1), or with --fast as many as --synctest, "
                             "so that every step is still played again once")
    parser.add_argument("--mods", metavar="IDS", default="", help="mods to turn on, with commas between")
    parser.add_argument("--guest-mods", metavar="IDS", default="", help="more of them, only in P2's game")
    parser.add_argument("--mod-options", metavar="LIST", default="",
                        help="their options as the game gets them (mods.h), which modkit.py test --set makes")
    parser.add_argument("--guest-mod-options", metavar="LIST", default="", help="the same for --guest-mods")
    parser.add_argument("--fullscreen", action="store_true", help="exclusive fullscreen, as on Windows")
    parser.add_argument("--movie", action="store_true",
                        help="play the opening movie, which scripts leave out, and let Player 2 skip it")
    parser.add_argument("--tour", action="store_true", help="test diner, Negotiations and Invasion of Naboo")
    parser.add_argument("--soak", type=int, metavar="SEED", help="random pads across three rooms")
    parser.add_argument("--rooms", type=room_list, metavar="LIST", help="random pads in each of these rooms, as in 2-4,8")
    parser.add_argument("--room-frames", type=int, default=ROOM_FRAMES, help="how long --rooms gives each room")
    parser.add_argument("--roam", action="store_true",
                        help="with --rooms, take both players to everyone else in the room in turn, bosses too, and hit them")
    parser.add_argument("--room-end", type=int, metavar="FRAMES",
                        help="with --rooms, leave each room by a door after this long, or end the chapter if it has none")
    parser.add_argument("--saves", type=Path, help="continue from the saves in this folder, or fill it if there are none")
    parser.add_argument("--stick", action="store_true", help="with --soak, mostly analog directions")
    parser.add_argument("--gait", action="store_true", help="show Player 1's speed at several stick tilts")
    parser.add_argument("--d3d9", type=Path, help="d3d9.dll to put beside the game, such as DXVK's")
    parser.add_argument("--no-sound", action="store_true", help="run in Wine without a sound device")
    parser.add_argument(
        "--music",
        type=lambda text: text.split(","),
        metavar="P1,P2",
        help="each seat's co-op music output, on or off, such as on,off",
    )
    parser.add_argument(
        "--options",
        type=lambda text: text.split(","),
        metavar="P1,P2",
        help="each seat's SWLEGO.BIN, so co-op music can follow different Music settings",
    )
    parser.add_argument("--record", type=Path, help="record seat 0's confirmed inputs to a .podrace-pc replay")
    parser.add_argument("--record-guest", type=Path, help="the same for seat 1")
    parser.add_argument("--solo", action="store_true", help="play P1's script alone, recording it to --record")
    parser.add_argument("--play", type=Path, metavar="FILE", help="play a replay to its end instead, unpaced")
    parser.add_argument("--live", type=float, default=0, metavar="SPEED",
                        help="with --play, as someone watching while it's played, this many times as fast (1: paced)")
    parser.add_argument("--untrusted", action="store_true", help="with --play, don't load the file's game states")
    parser.add_argument("--expect", type=int, default=0, help="the exit code --play must end with")
    parser.add_argument("--seeks", type=lambda text: [int(frame) for frame in text.split(",")], metavar="FRAMES",
                        help="with --play --expect 6, seek to these frames in order, then play to the end. With "
                             "--repair-test on a room's first frame, none of the recording's states may be used after it")
    parser.add_argument("--watch", action="store_true",
                        help="with --play, play it as for someone watching, 8 times as fast. With --repair-test and "
                             "--expect 6, the recording has to put each of those changes right")
    parser.add_argument("--pictures", action="store_true",
                        help="with --seeks, compare each place's picture with the one from playing to there. Any that "
                             "differ go to --shots-to")
    parser.add_argument("--films", type=lambda text: [tuple(map(int, part.split("-"))) for part in text.split(",")],
                        metavar="FIRST-END,...", help="with --play, make these parts of a video from stored moments, and "
                                                      "compare them with one that is played from the start")
    parser.add_argument("--profile", type=lambda text: tuple(map(float, text.split("-"))), metavar="FROM-TO",
                        help="with --play, print what the game does between these seconds, such as 10-16")
    parser.add_argument("--shots", type=lambda text: [int(frame) for frame in text.split(",")], metavar="FRAMES",
                        help="save a picture of both games at these frames, such as 1400,1590,3300")
    parser.add_argument("--shots-to", type=Path, default=Path("."), metavar="DIR", help="where --shots puts them")
    return parser


def validate_args(parser, args):
    if args.seeks and (not args.play or args.expect != 6 or min(args.seeks) <= 1 or len(args.seeks) < 2):
        parser.error("--seeks needs --play --expect 6 and at least two frames after the first")
    if args.pictures and not args.seeks:
        parser.error("--pictures needs --seeks")
    if args.films and (not args.play or args.seeks or args.watch or args.live):
        parser.error("--films needs --play, without --seeks, --watch or --live")
    if args.profile and (not args.play or len(args.profile) != 2 or not 0 <= args.profile[0] < args.profile[1]):
        parser.error("--profile needs --play, and two seconds such as 10-16")
    if args.live and (not args.play or args.seeks):
        parser.error("--live needs --play, without --seeks")
    if args.watch and (not args.play or args.seeks or args.live):
        parser.error("--watch needs --play, without --seeks or --live")
    if (args.roam or args.room_end) and not args.rooms:
        parser.error("--roam and --room-end need --rooms")
    if args.room_end and not 0 < args.room_end < args.room_frames:
        parser.error("--room-end comes before the end of --room-frames")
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
        args.seat is not None or args.solo or args.play or args.connect_test or args.jitter or args.loss
        or args.latency > 10 or args.blackout_secs or args.address_change or args.timeout_test or (args.soak is not None and not args.rooms)
        or args.lose_device or args.fullscreen or args.shots or args.gait
        or os.getenv("PODRACE_PC_TEST_HITCH") or os.getenv("PODRACE_PC_TEST_VBLANK_HZ")
    ):
        parser.error("--fast requires a local pair without timing, soak or display tests, and at most --latency 10")
    if args.solo and not args.record:
        parser.error("--solo needs --record")
    if args.movie and (args.tour or args.gait):
        parser.error("--movie needs the plain script, as the others count from a start without it")
    if args.sync_every is None:
        args.sync_every = max(1, args.synctest) if args.fast else 1
    if args.sync_every < 1:
        parser.error("--sync-every counts from 1")
    if args.frames is None:
        args.frames = 4200 if args.tour else 6920 if args.movie else 6780
    if args.seat is not None and args.synctest:
        parser.error("Sync tests require local two-seat mode")
    if (args.seat is not None) != bool(args.relay_listen or args.relay_connect):
        parser.error("Use --seat with --relay-listen or --relay-connect for cross-machine runs")
    if args.seat is not None and (args.blackout_secs > 0 or args.address_change or args.timeout_test or args.connect_test):
        parser.error("Blackout/timeout simulation requires local two-seat mode")
    if args.timeout_test and args.blackout_frame == 1200:
        args.blackout_frame = 120
    if args.music and (len(args.music) != 2 or any(v not in ("on", "off") for v in args.music)):
        parser.error("--music wants two values, on or off, such as on,off")
    if args.options and (len(args.options) != 2 or not all(Path(p).is_file() for p in args.options)):
        parser.error("--options wants two existing SWLEGO.BIN files, such as p1.bin,p2.bin")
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
                args.play = for_game(args.play, Path(temp))
                (same_pictures if args.pictures else same_films if args.films else play)(args, Path(temp))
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
