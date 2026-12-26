# SPDX-License-Identifier: GPL-2.0-or-later
"""Run a mod in a private user directory, then on both ends of a local link."""
import hashlib
import json
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

from game import OUT, ROOT

BENCHMARK = ROOT / "Tools/podrace/rollback-benchmark.py"
INPUT = ROOT / "Tools/orca/inputs/lsw1-diner-coop.txt"


def options(parser):
    parser.add_argument("ids", nargs="+", metavar="ID")
    parser.add_argument("--emulator", type=Path, default=os.getenv("PODRACE_GC_EMULATOR") or
                        ROOT / ("build/Binaries/DolphinNoGUI.exe" if os.name == "nt"
                                else "build/Binaries/dolphin-emu-nogui"),
                        help="podrace-emu from a release, or dolphin-emu-nogui from a build")
    parser.add_argument("--input", type=Path, default=INPUT, help="scripted pads (default: diner co-op)")
    parser.add_argument("--frames", type=int, default=2400, help="last frame (default: %(default)s)")
    parser.add_argument("--shots", default="1500,2000,2250", help="frames for pictures, or none (default: %(default)s)")
    parser.add_argument("--backend", default="Metal" if sys.platform == "darwin" else "Vulkan",
                        help="video backend (default: %(default)s)")
    parser.add_argument("--mode", choices=["solo", "pair", "both"], default="both")
    parser.add_argument("--stock", action="store_true", help="also play solo without mods for comparison")


def handover(built, path):
    lines = []
    for name, files in sorted(built.items()):
        data = files["mod.gcm"]
        # Keep this run's binaries. Another build can replace the ones under OUT.
        file = path.parent / name / "mod.gcm"
        file.parent.mkdir()
        file.write_bytes(data)
        lines.append(f"{name} {hashlib.sha256(data).hexdigest()} {file}\n")
    path.write_bytes("".join(lines).encode())


def verify(folder, log, shots, modded=True):
    if modded and "GameCube mods: installed" not in log:
        raise ValueError(f"No mod installation in {folder}. Check that this is Podrace's emulator, "
                         "from a version with GameCube mods.")
    for frame in shots:
        if not any(p.stat().st_size for p in folder.rglob(f"f{frame:06d}*.png")):
            raise ValueError(f"Missing picture at frame {frame} in {folder}. Check the video backend or use --shots none.")


def solo(args, disc, folder, listing, shots):
    folder.mkdir()
    env = {k: v for k, v in os.environ.items() if not k.startswith(("ORCA_", "YG_", "PODRACE_"))}
    env.update(ORCA_SESSION="1", ORCA_MUSIC="off", YG_INPUT=str(args.input.resolve()), YG_EXIT_AFTER=str(args.frames),
               YG_SHOT_AT=",".join(map(str, shots)), YG_SYNCTEST="2", YG_SYNCTEST_FROM="60")
    if listing:
        env["ORCA_GAME_MODS"] = str(listing)
    command = [args.emulator, "-p", "headless", "-v", args.backend, "-u", folder / "user",
               "-C", "Dolphin.DSP.Backend=No Audio Output", "-C", "Logger.Logs.ROLLBACK=True",
               "-C", "Logger.Options.Verbosity=2", "-e", disc]
    path = folder / "run.log"
    print(f"Playing {folder.name} with rollback. Log in {path}", flush=True)
    with path.open("wb") as log:
        result = subprocess.run(command, env=env, stdout=log, stderr=subprocess.STDOUT,
                                timeout=120 + args.frames / 5, check=False)
    log = path.read_text(encoding="utf-8", errors="replace")
    match = re.search(r"Harness done at frame (\d+): (\d+) re-run frames checked, 0 RAM mismatches \(PASS\)", log)
    if result.returncode or not match or int(match[1]) < args.frames or not int(match[2]):
        raise ValueError(f"{folder.name} didn't finish in sync. See {path}")
    verify(folder, log, shots, bool(listing))
    print(f"{folder.name} kept in sync. RAM matched on {match[2]} re-run frames.", flush=True)


def pair(args, disc, folder, listing, shots):
    print(f"Playing both sides of a room. Logs in {folder}", flush=True)
    command = [sys.executable, BENCHMARK, args.emulator, disc, folder, "--input", args.input,
               "--game-mods", listing, "--shots", ",".join(map(str, shots)), "--backend", args.backend,
               "--frames", str(args.frames), "--measure-from", "60", "--timeout", str(120 + args.frames / 10)]
    if subprocess.run(command, check=False).returncode:
        raise ValueError(f"The pair didn't finish in sync. See {folder}")
    for seat in range(2):
        log = (folder / f"seat{seat}.stderr").read_text(encoding="utf-8", errors="replace")
        verify(folder / f"user{seat}", log, shots)
    summary = json.loads((folder / "summary.json").read_text(encoding="utf-8"))
    print(f"Both players kept in sync for {summary['confirmed_frames']} confirmed frames.", flush=True)


def test(args, game, built):
    if not game or game.path.suffix.lower() == ".dol":
        raise ValueError("Testing needs the disc. Name it with --game or PODRACE_GC_GAME.")
    if not args.emulator.is_file():
        raise ValueError(f"No emulator at {args.emulator}. Name Podrace's podrace-emu or dolphin-emu-nogui with "
                         "--emulator or PODRACE_GC_EMULATOR.")
    if not args.input.is_file():
        raise ValueError(f"No pad script at {args.input}")
    if args.frames < 120:
        raise ValueError("Give the game at least 120 frames.")
    shots = [] if args.shots == "none" else [int(n) for n in args.shots.split(",")]
    if any(n <= 0 or n >= args.frames for n in shots):
        raise ValueError("Choose --shots before the last frame, or use --shots none.")
    folder = Path(tempfile.mkdtemp(prefix="test-", dir=OUT))
    listing = folder / "mods.txt"
    handover(built, listing)
    if args.mode != "pair":
        solo(args, game.path, folder / "solo", listing, shots)
    if args.stock:
        solo(args, game.path, folder / "stock", None, shots)
    if args.mode != "solo":
        pair(args, game.path, folder / "pair", listing, shots)
    if shots:
        print(f"Look at the pictures under {folder}.")
