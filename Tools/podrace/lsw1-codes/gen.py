#!/usr/bin/env python3
"""Run gen.py to update the three GL5E4F Gecko codes or gen.py --check to verify them.
Requires clang and ld.lld. Add --levels PATH to check the door hashes against extracted
Levels directories as well as the shared room table. Only the table affects the output.
"""
import argparse
import re
import struct
import subprocess
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
INI = ROOT / "Launcher/podrace/assets/codes.ini"
ROOMS = ROOT / "Launcher/pc/mods/room-timer/rooms.h"
LIMIT = 0x3000 - 0x1800 - 2880
CODES = {
    "Room Timer": ("Shows this room's time and the last one, bottom right.",
                   [("timer", 0x800D8060)]),
    "Room Retry": ("Hold Y and press Start with A, B and X up to retry the room.",
                   [("retry", 0x8009F9FC), ("studs", 0x800A1064)]),
    "Input Display": ("Shows each player's stick and buttons, bottom left.",
                      [("input", 0x800D8644)]),
}


def rules(levels):
    macros = '''
    #include "rooms.h"
    CHAPTERS(chapter)
    OUTROS(outro)
    ROOMS(enter,leave,level)
    END_SCENES(scene)
    lap(LAP_CHAPTER,LAP_DOOR,LAPS_TIMED)
    '''
    text = subprocess.check_output(["clang", "-E", "-P", "-I", ROOMS.parent, "-"],
                                   input=macros, text=True)
    chapters = {}
    rows = [[] for _ in range(21)]
    ends = [0] * 16
    hashes = {}
    # Non-chapter episode endings occupy the three gaps in CHAPTERS.
    for i in (51, 84, 85, 116, 117, 118):
        ends[i >> 3] |= 1 << (i & 7)

    def door(name):
        value = 0
        for c in name.encode("ascii"):
            value = (value * 3 + c) & 0x3fff
        if value < 128 or hashes.setdefault(value, name) != name:
            raise ValueError(f"door hash collision: {name} and {hashes.get(value, value)}")
        return value

    for path in levels:
        if not path.is_dir():
            raise ValueError(f"No Levels directory at {path}")
        for file in path.rglob("*"):
            if file.suffix.lower() == ".txt":
                for block in re.findall(r"(?ims)^\s*door_start\b(.*?)^\s*door_end\b",
                                        file.read_text(encoding="latin1")):
                    for name in re.findall(r'(?im)^\s*spline\s*=\s*"([^"]+)"', block):
                        door(name[:16])
    for kind, args in re.findall(r"(\w+)\(([^)]+)\)", text):
        first, *args = [a.strip(' "') for a in args.split(",")]
        first = int(first)
        if kind in ("chapter", "outro"):
            if kind == "chapter":
                # The game's area numbers also include three episode endings.
                chapters[first] = len(chapters) + sum(first > n for n in (51, 84, 116))
                first = int(args[0])
            ends[first >> 3] |= 1 << (first & 7)
        else:
            key = int(args[0]) if kind == "level" else door(args[0])
            key |= {"scene": 0x8000, "leave": 0x4000}.get(kind, 0)
            rows[chapters[first]].extend([key] * (int(args[1]) if kind == "lap" else 1))
    print(f"{len(hashes)} distinct door hashes")
    offset = [0]
    for row in rows:
        assert len(row) < 32
        offset.append(offset[-1] + len(row))
    return "".join(f".{k} = {{{', '.join(map(str, v))}}},\n"
                   for k, v in [("ends", ends), ("offset", offset), ("rules", sum(rows, []))])


def build(tmp, name, address):
    flags = ["--target=powerpc-unknown-eabi", "-mcpu=750", "-Oz", "-ffreestanding",
             "-fno-builtin", "-nostdlib", "-fno-asynchronous-unwind-tables", "-fno-ident",
             "-Wall", "-Werror", "-I", tmp]
    objects = []
    for ext in ["c", "S"]:
        source = HERE / f"{name}.{ext}"
        if source.exists():
            obj = tmp / f"{name}.{ext}.o"
            subprocess.run(["clang", *flags, "-c", source, "-o", obj], check=True)
            objects.append(obj)
    ld = tmp / "code.ld"
    ld.write_text("""SECTIONS {
      .code : { *(.start) *(.inline) . = ALIGN(4); *(.text*) *(.finish) }
      .unexpected : { *(.rodata*) *(.data*) *(.bss*) }
      ASSERT(SIZEOF(.unexpected) == 0, "absolute data in relocatable C2")
    }""")
    subprocess.run(["ld.lld", "-T", ld, "--oformat=binary", "-o", tmp / "code.bin",
                    *objects], check=True)
    body = (tmp / "code.bin").read_bytes()
    if len(body) % 8 == 0:
        body += bytes.fromhex("60000000")
    body += bytes(4)
    code = struct.pack(">II", 0xC2000000 | (address & 0xffffff), len(body) // 8) + body
    return "".join(f"{a:08X} {b:08X}\n" for a, b in struct.iter_unpack(">II", code))


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--check", action="store_true")
    p.add_argument("--levels", type=Path, action="append", default=[])
    args = p.parse_args()
    old = new = INI.read_text()
    with tempfile.TemporaryDirectory() as directory:
        tmp = Path(directory)
        (tmp / "rules.h").write_text(rules(args.levels))
        for title, (note, hooks) in CODES.items():
            block = f"${title} [ellie]\n# {note}\n" + "".join(build(tmp, *h) for h in hooks)
            new, n = re.subn(rf"(?ms)^\${title} .*?(?=^\$|\Z)", lambda m: block, new)
            if not n:
                new += block
    total = 16
    for block in re.split(r"(?m)^\$", new)[1:]:
        size = 8 * len(re.findall(r"(?im)^\s*[0-9a-f]{8}\s+[0-9a-f]{8}\s*$", block))
        print(f"{block.split(' [')[0]}: {size} bytes")
        total += size
    print(f"Total including header and terminator: {total}/{LIMIT} bytes")
    if total > LIMIT:
        raise SystemExit("Bundled codes exceed Dolphin's code space")
    if args.check:
        if old != new:
            raise SystemExit("codes.ini is out of date")
    else:
        INI.write_text(new)


if __name__ == "__main__":
    main()
