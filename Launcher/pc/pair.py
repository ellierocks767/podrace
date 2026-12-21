#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Run two linked JP 1.0 games (Wine on Linux, natively on Windows) and check 0 desyncs.

Default runs both seats on this machine. For cross-machine runs (e.g. Windows vs Wine),
run one side with --seat 0 --relay-listen 0.0.0.0:PORT and the other with
--seat 1 --relay-connect HOST:PORT (matching --run, --me, --peer or auto-exchanged over the relay).
"""

import argparse
import hashlib
import json
import math
import os
import queue
import re
import secrets
import shutil
import socket
import subprocess
import tempfile
import threading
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
            out_queue.put((seat, kind, line))
    except Exception:
        out_queue.put((seat, kind, None))


def launch_seat(args, root, seat, run, me, peer, base_env):
    folder = root / str(seat)
    folder.mkdir()
    shutil.copyfile(args.exe, folder / "LegoStarwars.exe")
    shutil.copyfile(args.exe.parent / "binkw32.dll", folder / "binkw32.dll")
    link_data_dir(args.exe.parent / "lego_data", folder / "lego_data")
    (folder / "input.txt").write_text("".join(f"{f} {m:x}\n" for f, m in walk(seat)))
    settings = dict(
        base_env,
        PODRACE_PC_LINK="1",
        PODRACE_PC_RUN=run,
        PODRACE_PC_ME=me,
        PODRACE_PC_PEER=peer,
        PODRACE_PC_SEAT=str(seat),
        PODRACE_PC_DELAY=str(args.delay),
        PODRACE_PC_SCRIPT="input.txt",
        PODRACE_PC_INPUT="00414457534a4b4c491b00252726286162636571",
        PODRACE_PC_TRACE="1",
        PODRACE_WINDOWED="1",
        PODRACE_PC_RESOLUTION="640x480",
    )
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


def prepare_env(args):
    if os.name == "nt":
        return dict(os.environ)
    wine = os.getenv("PODRACE_WINE", "wine")
    env = dict(
        os.environ,
        WINEPREFIX=str(args.prefix),
        WINEDEBUG="-all",
        WINEDLLOVERRIDES="winemenubuilder.exe=d;mscoree,mshtml=;wineusb.sys=d",
    )
    if not (args.prefix / "system.reg").exists():
        subprocess.run([wine, "wineboot", "--init"], env=env, check=True, timeout=120)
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


def check_progress(seat, line, checked, initial, moved):
    if not line.startswith((b"PC ", b"Podrace PC:", b"lk ")) or b"actions" in line:
        return
    text = line.decode(errors="replace").strip()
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


def pair_local(args, root):
    ids = [secrets.token_hex(8) for _ in range(2)]
    run = secrets.token_hex(8)
    env = prepare_env(args)
    games = []
    events = queue.Queue()
    checked = [0, 0]
    initial = [None, None]
    moved = [False, False]
    ended = [False, False]
    try:
        for seat in range(2):
            game = launch_seat(args, root, seat, run, ids[seat], ids[1 - seat], env)
            games.append(game)
            for kind, stream in (("stdout", game.stdout), ("stderr", game.stderr)):
                threading.Thread(
                    target=pump_stream, args=(stream, seat, kind, events), daemon=True
                ).start()
        start = time.monotonic()
        while min(checked) < args.frames:
            if time.monotonic() - start >= args.timeout:
                raise RuntimeError("Timed out before reaching Negotiations")
            try:
                seat, kind, line = events.get(timeout=1.0)
            except queue.Empty:
                continue
            if line is None:
                if kind == "stdout":
                    raise RuntimeError(f"Seat {seat} exited before the walk completed")
                continue
            if kind == "stdout" and line.startswith(b"lk "):
                msg = json.loads(line[3:])
                if "signal" in msg:
                    games[1 - seat].stdin.write(f"lk {json.dumps(msg)}\n".encode())
                    games[1 - seat].stdin.flush()
                    continue
                if msg.get("status") == "ended":
                    ended[seat] = True
            check_progress(seat, line, checked, initial, moved)
        if args.frames >= 6780 and not all(moved):
            raise RuntimeError("Both players must move in Negotiations")
    finally:
        for game in games:
            stop_game(game)
    while not events.empty():
        seat, kind, line = events.get_nowait()
        if kind == "stdout" and line and b'"status":"ended"' in line:
            ended[seat] = True
    for seat, game in enumerate(games):
        if game.returncode or not ended[seat]:
            raise RuntimeError(
                f"Seat {seat} failed to stop cleanly (rc={game.returncode}, ended={ended[seat]})"
            )
    print(
        f"Negotiations completed the walk with {min(checked)} checked frames and 0 differences",
        flush=True,
    )


def open_relay(args):
    if args.relay_listen:
        host, port = args.relay_listen.rsplit(":", 1)
        srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        srv.bind((host, int(port)))
        srv.listen(1)
        srv.settimeout(args.timeout)
        conn, addr = srv.accept()
        srv.close()
        print(f"Relay accepted peer from {addr}", flush=True)
        return conn
    host, port = args.relay_connect.rsplit(":", 1)
    deadline = time.monotonic() + args.timeout
    while True:
        try:
            return socket.create_connection((host, int(port)), timeout=5)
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
    initial = [None, None]
    moved = [False, False]
    ended = False
    peer_done = threading.Event()
    game = launch_seat(args, root, args.seat, run, ids[args.seat], ids[1 - args.seat], env)

    def relay_reader():
        try:
            for raw in rfile:
                msg = json.loads(raw.decode())
                if "signal" in msg:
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
                    wfile.write((json.dumps(msg) + "\n").encode())
                    wfile.flush()
                    continue
                if msg.get("status") == "ended":
                    ended = True
            check_progress(seat, line, checked, initial, moved)
        if args.frames >= 6780 and not moved[args.seat]:
            raise RuntimeError(f"Seat {args.seat} did not move in Negotiations")
        wfile.write(b'{"done":true}\n')
        wfile.flush()
        peer_done.wait(30)
    finally:
        stop_game(game)
        try:
            conn.close()
        except OSError:
            pass
    while not events.empty():
        _, kind, line = events.get_nowait()
        if kind == "stdout" and line and b'"status":"ended"' in line:
            ended = True
    if game.returncode or not ended:
        raise RuntimeError(
            f"Seat {args.seat} failed to stop cleanly (rc={game.returncode}, ended={ended})"
        )
    print(
        f"Seat {args.seat} completed the walk with {checked[args.seat]} checked frames and 0 differences",
        flush=True,
    )


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("exe", type=Path)
    parser.add_argument("build", type=Path)
    parser.add_argument("--prefix", type=Path)
    parser.add_argument("--delay", type=int, choices=range(7), default=0)
    parser.add_argument("--frames", type=int, default=6780)
    parser.add_argument("--timeout", type=int, default=600)
    parser.add_argument("--seat", type=int, choices=(0, 1))
    parser.add_argument("--relay-listen")
    parser.add_argument("--relay-connect")
    args = parser.parse_args()
    if (args.seat is not None) != bool(args.relay_listen or args.relay_connect):
        parser.error("Use --seat with --relay-listen or --relay-connect for cross-machine runs")
    args.exe = args.exe.resolve()
    args.runner = (args.build / "podrace-pc.exe").resolve()
    if hashlib.sha256(args.exe.read_bytes()).hexdigest() != JP:
        parser.error("Expected the stock Japanese 1.0 executable")
    with tempfile.TemporaryDirectory() as temp:
        args.prefix = (args.prefix or Path(temp) / "wine").resolve()
        if args.seat is None:
            pair_local(args, Path(temp))
        else:
            pair_remote(args, Path(temp))
