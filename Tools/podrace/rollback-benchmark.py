#!/usr/bin/env python3
"""Run two Podrace emulators over local ICE with scripted LSW1 inputs.

Use --backend Vulkan --platform x11 for windowed presentation metrics on Linux.
Run the same command with a second build and --reference <first output> to check
confirmed pads and any common recorded RAM checkpoints. See summary.json for each peer's
frame pacing, rollback counts, and snapshot timings.
"""

import argparse
import json
import os
import re
import subprocess
import sys
import threading
import time
from contextlib import ExitStack
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def compare_recordings(host, guest, end_frame):
    records = []
    for path in (host, guest):
        rows = {}
        for line in path.read_text(encoding="utf-8").splitlines():
            frame, *pad_and_hash = line.split()
            rows[int(frame)] = pad_and_hash
        records.append(rows)

    frames = sorted(records[0].keys() & records[1].keys())
    if not frames or frames[0] != 0 or frames != list(range(frames[-1] + 1)):
        raise RuntimeError("Missing frames in the shared recording")
    if frames[-1] < end_frame - 60:
        raise RuntimeError(f"Recording ended early at frame {frames[-1]}")
    checksums = 0
    for frame in frames:
        *host, host_hash = records[0][frame]
        *guest, guest_hash = records[1][frame]
        if host != guest:
            raise RuntimeError(f"Confirmed pads differ at frame {frame}")
        if int(host_hash, 16) and int(guest_hash, 16):
            if host_hash != guest_hash:
                raise RuntimeError(f"RAM checksums differ at frame {frame}")
            checksums += 1
    return {"confirmed_frames": len(frames), "matching_checksums": checksums}


def run(args):
    output = args.output.resolve()
    output.mkdir()
    env = {key: value for key, value in os.environ.items() if not key.startswith(("ORCA_", "YG_"))}
    settings = {
        "ORCA_SESSION": "1",
        "ORCA_LINK": "1",
        "ORCA_LINK_ROOM": "local-benchmark",
        "ORCA_DIRECT_LOOPBACK": "1",
        "ORCA_LINK_STUN": "127.0.0.1:9",
        "ORCA_NO_LOCAL_INPUT": "1",
        "ORCA_LINK_DELAY": str(args.input_delay),
        "ORCA_LINK_PERF": "detailed",
        "ORCA_TEST_NET_DELAY_MS": str(args.hold_ms),
        "ORCA_TEST_NET_JITTER_MS": str(args.jitter_ms),
        "ORCA_DIRECT_LOSS": str(args.loss),
        "YG_INPUT": str(args.input.resolve()),
        "YG_THROTTLE": "1",
        "YG_EXIT_AFTER": str(args.frames),
        "YG_FRAMETIME": str(args.measure_from),
        "YG_SNAPTIME": "1",
    }
    settings |= dict(pair.split("=", 1) for pair in args.env)
    if args.game_mods:
        settings["ORCA_GAME_MODS"] = str(args.game_mods.resolve())
    if args.shots:
        settings["YG_SHOT_AT"] = args.shots
    processes = []
    threads = []
    linking = set()
    playing = set()
    pending = [[], []]
    lock = threading.Lock()
    errors = []

    def send(seat, line):
        stream = processes[seat].stdin
        try:
            stream.write(line)
            stream.flush()
        except BrokenPipeError:
            pass

    def relay(seat, log):
        try:
            with processes[seat].stdout as stream:
                for line in stream:
                    if not line.startswith("lk "):
                        log.write(line)
                        continue
                    message = json.loads(line[3:])
                    with lock:
                        if "signal" in message:
                            peer = 1 - seat
                            if peer in linking:
                                send(peer, line)
                            else:
                                pending[peer].append(line)
                            continue
                        status = message.get("status")
                        if status == "linking":
                            linking.add(seat)
                            for queued in pending[seat]:
                                send(seat, queued)
                            pending[seat].clear()
                        if status == "playing":
                            playing.add(seat)
                        if status == "error":
                            errors.append(f"Seat {seat} reported a link error")
                    log.write(line)
        except (OSError, ValueError) as error:
            with lock:
                errors.append(f"Seat {seat} relay failed: {error}")

    with ExitStack() as stack:
        try:
            for seat in range(2):
                config = settings | {
                    "ORCA_LINK_SEAT": str(seat),
                    "ORCA_LINK_ME": f"local-{seat}",
                    "ORCA_LINK_PEER": f"local-{1 - seat}",
                    "ORCA_LINK_RECORD": str(output / f"seat{seat}.pads"),
                    "ORCA_PROFILE_OUT": str(output / f"seat{seat}.csv"),
                }
                for name in ("CONFIG", "CACHE", "DATA", "STATE"):
                    directory = output / f"seat{seat}-xdg" / name.lower()
                    directory.mkdir(parents=True)
                    config[f"XDG_{name}_HOME"] = str(directory)
                command = [
                    str(args.dolphin.resolve()),
                    "-p",
                    args.platform,
                    "-v",
                    args.backend,
                    "-u",
                    str(output / f"user{seat}"),
                    "-C",
                    "Dolphin.DSP.Backend=No Audio Output",
                    "-C",
                    "Logger.Logs.ROLLBACK=True",
                    "-C",
                    "Logger.Options.Verbosity=2",
                    "-e",
                    str(args.disc.resolve()),
                ]
                if args.cpu:
                    command = ["taskset", "-c", args.cpu[seat], *command]
                (output / f"seat{seat}.json").write_text(
                    json.dumps({"argv": command, "settings": config}, indent=2) + "\n",
                    encoding="utf-8",
                )
                stderr = stack.enter_context(
                    (output / f"seat{seat}.stderr").open("w", encoding="utf-8")
                )
                processes.append(
                    subprocess.Popen(
                        command,
                        env=env | config,
                        stdin=subprocess.PIPE,
                        stdout=subprocess.PIPE,
                        stderr=stderr,
                        text=True,
                    )
                )
            for seat in range(2):
                stdout = stack.enter_context(
                    (output / f"seat{seat}.stdout").open("w", encoding="utf-8", buffering=1)
                )
                thread = threading.Thread(target=relay, args=(seat, stdout))
                thread.start()
                threads.append(thread)
            deadline = time.monotonic() + args.timeout
            while any(child.poll() is None for child in processes):
                with lock:
                    if errors:
                        raise RuntimeError(errors[0])
                if any(child.returncode for child in processes):
                    raise RuntimeError("A peer exited unsuccessfully")
                if time.monotonic() >= deadline:
                    raise RuntimeError("Timed out waiting for both peers")
                time.sleep(0.1)
        finally:
            for child in processes:
                if child.poll() is None:
                    child.kill()
                child.wait()
            for thread in threads:
                thread.join()
            for child in processes:
                child.stdin.close()
                child.stdout.close()
    if any(child.returncode for child in processes) or errors or len(playing) != 2:
        raise RuntimeError("Both peers must finish a linked run successfully")
    summary = compare_recordings(output / "seat0.pads", output / "seat1.pads", args.frames)
    if args.reference:
        summary["reference"] = compare_recordings(
            args.reference / "seat0.pads", output / "seat0.pads", args.frames
        )
    summary["seats"] = []
    live_checksums = []
    for seat in range(2):
        stdout = (output / f"seat{seat}.stdout").read_text(encoding="utf-8").splitlines()
        stderr = (output / f"seat{seat}.stderr").read_text(encoding="utf-8").splitlines()
        live_checksums.append(
            max(
                (
                    int(match[1])
                    for line in stderr
                    if (match := re.search(r"Link: frame .*?, (\d+) checksums matched", line))
                ),
                default=0,
            )
        )
        summary["seats"].append(
            {
                "perf": [
                    json.loads(line.removeprefix("orca perf "))
                    for line in stdout
                    if line.startswith("orca perf ")
                ],
                "diagnostics": [
                    line.partition("N[ROLLBACK]: ")[2]
                    for line in stderr
                    if "N[ROLLBACK]: Diag " in line or "N[ROLLBACK]: Link: frame " in line
                ],
            }
        )
    summary["live_checksums"] = live_checksums
    if not (summary["matching_checksums"] or all(live_checksums)):
        raise RuntimeError("No matching RAM checksums in the recordings or live link")
    (output / "summary.json").write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")
    return {key: value for key, value in summary.items() if key != "seats"}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("dolphin", type=Path)
    parser.add_argument("disc", type=Path)
    parser.add_argument("output", type=Path, help="new directory for logs and pad recordings")
    parser.add_argument(
        "--input", type=Path, default=ROOT / "Tools/orca/inputs/lsw1-diner-coop.txt"
    )
    parser.add_argument(
        "--reference", type=Path, help="prior output to check for pad and RAM parity"
    )
    parser.add_argument("--game-mods", type=Path, help="ORCA_GAME_MODS list for both players")
    parser.add_argument(
        "--env",
        action="append",
        default=[],
        metavar="NAME=VALUE",
        help="another setting for both players, such as ORCA_LINK_EARLY=0 or PODRACE_FAST_LOADS=2",
    )
    parser.add_argument("--shots", help="comma-separated frames to capture for both players")
    parser.add_argument("--backend", default="Null")
    parser.add_argument("--platform", default="headless")
    parser.add_argument("--hold-ms", type=int, default=28, help="hold applied on send and receive")
    parser.add_argument("--jitter-ms", type=int, default=10)
    parser.add_argument("--loss", type=int, choices=range(101), metavar="0–100", default=3)
    parser.add_argument("--input-delay", type=int, default=2)
    parser.add_argument("--frames", type=int, default=3900)
    parser.add_argument("--measure-from", type=int, default=1800)
    parser.add_argument("--timeout", type=float, default=100)
    parser.add_argument("--cpu", nargs=2, metavar=("HOST", "GUEST"), help="Linux taskset masks")
    args = parser.parse_args()
    if not 0 <= args.measure_from < args.frames or args.timeout <= 0:
        parser.error("require 0 <= --measure-from < --frames and a positive timeout")
    if min(args.hold_ms, args.jitter_ms) < 0 or not 0 <= args.input_delay <= 6:
        parser.error("require nonnegative packet delays and input delay in 0–6 frames")
    try:
        summary = run(args)
    except (OSError, RuntimeError, ValueError) as error:
        parser.exit(1, f"{error}. See {args.output} for logs.\n")
    if args.reference and not summary["reference"]["matching_checksums"]:
        print(
            "Reference run matched confirmed pads but has no shared recorded RAM checkpoints.",
            file=sys.stderr,
        )
    print(json.dumps(summary))


if __name__ == "__main__":
    main()
