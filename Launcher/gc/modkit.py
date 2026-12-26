#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Make a mod for LEGO Star Wars on GameCube (GL5E4F). See docs/gc-modding.md."""
import argparse
import os
import shutil
import subprocess
import sys
from pathlib import Path

import inspect_game
import mods
import play
from game import OUT, Game


def folders():
    return sorted(f for f in mods.MODS.glob("*") if f.is_dir() and not f.name.startswith("."))


def build(ids, game):
    found = {f.name: f for f in folders()}
    changed, result = {}, {}
    for name in sorted(ids or found):
        if name not in found and (mods.HERE / "examples" / name / "mod.c").is_file():
            raise ValueError(f"{name} is an example. Copy it with modkit.py new YOUR-ID --from {name}, then build that.")
        if name not in found:
            raise ValueError(f"No mod {name} in {mods.MODS}. Start one with modkit.py new.")
        if name in result:
            raise ValueError(f"{name} was named twice")
        try:
            files = mods.read(found[name])
            files["mod.gcm"], addresses = mods.compile_mod(files, game)
            for at in addresses:
                if at in changed:
                    raise ValueError(f"also changes {at:#x}, already changed by {changed[at]}")
                changed[at] = name
        except (ValueError, subprocess.CalledProcessError) as error:
            reason = "it doesn't compile. See the message above." if isinstance(error, subprocess.CalledProcessError) else error
            raise ValueError(f"The mod {name}: {reason}") from error
        path = OUT / name / "mod.gcm"
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(files["mod.gcm"])
        print(f"Built {path} ({path.stat().st_size} bytes)")
        result[name] = files
    return result


def new(name, example):
    mods.check_id(name)
    examples = mods.HERE / "examples"
    if example not in {d.name for d in examples.iterdir() if d.is_dir()}:
        raise ValueError(f"No example {example}. See {examples}")
    path = mods.MODS / name
    if path.exists():
        raise ValueError(f"{path} already exists. Choose another id.")
    shutil.copytree(examples / example, path)
    print(f"Created {path}. Edit mod.json, mod.c and README.md, then run modkit.py build {name}.")


def run(args):
    if args.command == "new":
        return new(args.id, args.example)
    if args.command == "find":
        return inspect_game.find(args.what)
    game = Game(args.game) if args.game else None
    if args.command in ("text", "uses", "data", "code"):
        if not game:
            raise ValueError("Name your disc or main.dol with --game or PODRACE_GC_GAME")
        if args.command == "data":
            return inspect_game.data(game, args.what, args.size)
        if args.command == "code":
            return inspect_game.code(game, args.what, args.near)
        if args.command == "uses":
            return inspect_game.uses(game, args.what)
        return inspect_game.text(game, args.what)
    if args.command == "test":
        return play.test(args, game, build(args.ids, game))
    if args.command == "build":
        build(args.ids, game)
        return
    check = args.command == "check"
    if not check and (bool(args.id) == args.shipped or (args.shipped and args.output)):
        raise ValueError("Use pack ID [-o FILE] or pack --shipped")
    built = build([] if check or args.shipped else [args.id], game)
    for name, files in built.items():
        data = mods.pack(name, files)
        path = mods.SHIPPED / f"{name}.zip"
        if check:
            if not path.exists() or path.read_bytes() != data:
                raise ValueError(f"{path} is missing or out of date. Run modkit.py pack --shipped.")
        else:
            if not args.shipped:
                path = args.output or OUT / f"{name}.zip"
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data)
            print(f"Packed {path.resolve()}")
    if check:
        for path in mods.SHIPPED.glob("*.zip"):
            if path.stem not in built:
                raise ValueError(f"{path.name} has no source in {mods.MODS}")
        print(f"Checked {len(built)} shipped mods.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)

    def command(name, help):
        made = commands.add_parser(name, help=help)
        made.add_argument("--game", default=os.getenv("PODRACE_GC_GAME"), help="disc or main.dol for stock checks")
        return made

    made = commands.add_parser("new", help="start a mod in mods/ID")
    made.add_argument("id", metavar="ID")
    made.add_argument("--from", dest="example", choices=["template", "practice-hud", "moon-gravity"], default="template")
    commands.add_parser("find", help="find a function or data by name or address").add_argument("what")
    command("text", "find text in the program").add_argument("what", metavar="WORDS")
    command("uses", "show what uses a function or data").add_argument("what", metavar="ADDRESS")
    made = command("code", "show a function's code and the line that wraps it")
    made.add_argument("what", metavar="ADDRESS")
    made.add_argument("--near", type=int, metavar="LINES", help="only this many lines on each side")
    made = command("data", "show the numbers and addresses in a table or a constant")
    made.add_argument("what", metavar="ADDRESS")
    made.add_argument("size", type=lambda n: int(n, 0), nargs="?", default=64, metavar="BYTES")
    play.options(command("test", "play a mod solo and in a two-player room and check sync"))
    command("build", "build one or more mods, or every mod").add_argument("ids", nargs="*", metavar="ID")
    made = command("pack", "pack a mod into one file for the launcher")
    made.add_argument("id", nargs="?", metavar="ID")
    made.add_argument("-o", "--output", type=Path, metavar="FILE")
    made.add_argument("--shipped", action="store_true", help="pack all mods into Data/Sys/Orca/Mods/GL5E4F")
    command("check", "build all mods and compare with the shipped files")
    try:
        run(parser.parse_args())
        sys.stdout.flush()
    except BrokenPipeError:
        os.dup2(os.open(os.devnull, os.O_WRONLY), sys.stdout.fileno())
    except (ValueError, OSError, subprocess.SubprocessError) as error:
        sys.exit(str(error))


if __name__ == "__main__":
    main()
