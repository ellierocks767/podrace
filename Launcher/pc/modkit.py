#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Everything it takes to write a mod for the PC game. docs/pc-modding.md explains how.

    modkit.py find NAME                where the game's functions and data are
    modkit.py text WORDS               where the game's text is, to look for what uses it
    modkit.py code ADDRESS             a function's code, and the line that wraps it
    modkit.py uses ADDRESS             what calls a function or reads a value
    modkit.py data ADDRESS             the numbers and addresses in a table or a constant
    modkit.py textures DIRECTORY       the game's textures as PNG, under the names mods replace them by
    modkit.py new ID                   a new mod in mods/ID, from the template
    modkit.py build                    Podrace's runner and hooks with every mod in them
    modkit.py test ID                  build, then play the mod in a test room and check that nothing drifts
    modkit.py pack ID                  the mod as one file, to add on the launcher's Mods page or give to others

All but find, new, build and pack need your own copy of the Japanese 1.0 PC release. Name its LegoStarwars.exe
with --game or PODRACE_PC_GAME.
"""
import argparse
import bisect
import concurrent.futures
import fnmatch
import hashlib
import os
import platform
import re
import shutil
import struct
import subprocess
import sys
import time
from pathlib import Path

import mods

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
OUT = HERE.parent / "target" / "pc-mods"
EXAMPLES = HERE / "examples"
NUMBERS = OUT / "more" / "numbers"
GAME_SHA256 = "e224197c7ca58891d8bc0f3da6a3d29ed9ff213f9b8ef52e3708ec0db2f0921b"


# --- The game's code --------------------------------------------------------------------------------


GAMECUBE = 0x80000000  # Where that version's addresses start.


def known():
    """The functions and data that lsw1-decomp has matched, by PC address."""
    rows = {}
    for line in (ROOT / "docs" / "pc-functions.tsv").read_text(encoding="utf-8").splitlines():
        if line.startswith(("#", "kind\t")):
            continue
        kind, name, gc, _, pc, _, tier = line.split("\t")
        rows[int(pc, 16)] = (kind, name, int(gc, 16), tier)
    return rows


class Game:
    def __init__(self, path):
        path = path or os.environ.get("PODRACE_PC_GAME")
        if not path:
            sys.exit("Name the game's LegoStarwars.exe with --game or PODRACE_PC_GAME")
        self.exe = Path(path).expanduser().resolve()
        if self.exe.is_dir():
            self.exe /= "LegoStarwars.exe"
        if not self.exe.is_file():
            sys.exit(f"{self.exe} isn't there")
        self.data = self.exe.read_bytes()
        if hashlib.sha256(self.data).hexdigest() != GAME_SHA256:
            sys.exit(f"{self.exe} isn't the stock Japanese 1.0 game")
        pe = struct.unpack_from("<I", self.data, 0x3C)[0]
        count, optional = struct.unpack_from("<H", self.data, pe + 6)[0], struct.unpack_from("<H", self.data, pe + 20)[0]
        base = struct.unpack_from("<I", self.data, pe + 52)[0]
        self.sections = []  # Address, bytes.
        for i in range(count):
            at = pe + 24 + optional + 40 * i
            size, address, stored, offset = struct.unpack_from("<4I", self.data, at + 8)
            self.sections.append((base + address, self.data[offset:offset + min(size, stored)]))
        self.text, self.code = self.sections[0]
        self.known = known()
        self.starts = self.functions()

    def functions(self):
        """Where functions start: the known ones, and what follows the end of another and is called or lined up."""
        found = {a for a in self.known if self.text <= a < self.text + len(self.code)}
        for match in re.finditer(rb"\xe8", self.code):
            to = self.target(match.start())
            if to is not None and (self.code[to - 1] in b"\x90\xcc\xc3" or self.code[to - 3:to - 2] == b"\xc2"):
                found.add(self.text + to)
        # What fills the gap up to a multiple of 16. Nothing need call what comes next: it can be in a table.
        for match in re.finditer(rb"(?:\xc3|\xc2..|\xe9....|\xeb.|\xcc)\xcc+(?=[^\xcc])", self.code, re.S):
            if (self.text + match.end()) % 16 == 0:
                found.add(self.text + match.end())
        return sorted(found)

    def target(self, at):
        """Where the call or jump whose last opcode byte is at this offset goes, as an offset."""
        if at + 5 > len(self.code):
            return None
        to = at + 5 + struct.unpack_from("<i", self.code, at + 1)[0]
        return to if 3 <= to < len(self.code) else None

    def function(self, address):
        """The start and end of the function around an address."""
        i = bisect.bisect_right(self.starts, address)
        end = self.starts[i] if i < len(self.starts) else self.text + len(self.code)
        return (self.starts[i - 1] if i else self.text), end

    def tables(self, start, end):
        """Where the tables of a function's switches start: they come after its code."""
        code = self.code[start - self.text:end - self.text]
        found = [struct.unpack("<I", m[1])[0] for m in re.finditer(rb"\xff\x24[\x85\x8d\x95\x9d\xb5\xbd](.{4})", code, re.S)]
        return min((a for a in found if start < a < end), default=end)

    def bytes_at(self, address, size):
        """What the program's file has there, or nothing if the game only fills it in as it runs."""
        for base, data in self.sections:
            if base <= address < base + len(data):
                return data[address - base:address - base + size]
        return b""

    def name(self, address):
        if address in self.known:
            _, name, _, tier = self.known[address]
            return f"{name} ({tier})"
        return "unnamed"

    def instructions(self, start, end):
        """Address, bytes and text of each one."""
        text = subprocess.run(["llvm-objdump", "-d", "--x86-asm-syntax=intel", f"--start-address={start:#x}",
                               f"--stop-address={end:#x}", str(self.exe)], check=True, stdout=subprocess.PIPE,
                              text=True).stdout
        for line in text.splitlines():
            match = re.match(r"\s*([0-9a-f]+): ((?:[0-9a-f]{2}[ \t])+)\s*(.*)", line)
            if match:
                yield int(match[1], 16), bytes.fromhex(match[2]), re.sub(r"\s+", " ", match[3].split(" <")[0])


def address_of(text, names):
    """An address, or the address of a known name."""
    if re.fullmatch(r"0x[0-9a-fA-F]+", text):
        return int(text, 16)
    found = [a for a, row in names.items() if row[1].lower() == text.lower()]
    if len(found) != 1:
        sys.exit(f"{text} isn't an address such as 0x471f90, or a name that modkit.py find lists")
    return found[0]


def find(args):
    wanted = args.what.lower()
    rows = known()
    if re.fullmatch(r"0x[0-9a-f]+", wanted):
        # By either version's address. For one in this version, the last one before it if none is there.
        number = int(wanted, 16)
        found = [a for a, row in rows.items() if number in (a, row[2])]
        if not found and number < GAMECUBE:
            found = [max((a for a in rows if a <= number), default=None)]
        found = [a for a in found if a is not None]
    else:
        found = [a for a, row in rows.items() if wanted in row[1].lower()]
    if not found:
        sys.exit(f"lsw1-decomp has matched nothing called {args.what}. docs/pc-modding.md says how to look further.")
    for address in sorted(found):
        kind, name, gc, tier = rows[address]
        print(f"{address:#x}  {tier:<11} {kind:<5} {name}  (GameCube {gc:#x})")


def text(args):
    """The strings in the game that have these words in them."""
    game = Game(args.game)
    count = 0
    for base, data in game.sections[1:]:
        for match in re.finditer(rb"[^\0]*" + re.escape(args.words.encode("utf-8")) + rb"[^\0]*", data, re.I):
            count += 1
            print(f"{base + match.start():#x}  {match[0][:200].decode('utf-8', 'replace')!r}")
    if not count:
        sys.exit("The program has no such text. Most of what the game shows comes from its own files instead.")


def code(args):
    compiler()
    game = Game(args.game)
    address = address_of(args.what, game.known)
    if not game.text <= address < game.text + len(game.code):
        sys.exit(f"{address:#x} isn't code")
    start, end = game.function(address)
    if start != address:
        print(f"{address:#x} is inside the function at {start:#x}.")
    while end > start and game.code[end - 1 - game.text] == 0xCC:  # What fills the gap to the next one.
        end -= 1
    print(f"{start:#x} {game.name(start)}, {end - start:#x} bytes")
    first, relative, last = b"", False, game.tables(start, end)
    lines = list(game.instructions(start, last))
    here = max((i for i, line in enumerate(lines) if line[0] <= address), default=0)
    for i, (at, data, text) in enumerate(lines):
        if len(first) < 5:
            first += data
            relative |= bool(re.match(r"(j|call|ret|loop)", text))
        if args.near is not None and abs(i - here) > args.near:
            continue
        notes = {game.name(n) for n in (int(n, 16) for n in re.findall(r"0x[0-9a-f]{6,7}", text)) if n in game.known}
        print(f"{'>' if i == here and start != address else ' '} {at:06x}  {data.hex(' '):<30} {text}" +
              (f"  ; {', '.join(sorted(notes))}" if notes else ""))
    if last < end:
        print(f"  {last:06x}  the tables of its switches, up to {end:#x}: modkit.py data {last:#x} {end - last}")
    print(f"\n{arguments(game, start, last)}")
    if relative or len(first) < 5:
        print("It starts with a jump or a call, or is too short, so MOD_WRAP can't take it. Use MOD_CALL at the "
              f"places that call it: modkit.py uses {start:#x}")
    else:
        print(f"MOD_WRAP({start:#x}, hook, &original, {', '.join(f'0x{b:02x}' for b in first)}),")


def arguments(game, start, end):
    """How many arguments the function's callers put on the stack, by what they take off it afterwards."""
    own = re.search(rb"\xc2(..)[\x90\xcc]*$", game.code[start - game.text:end - game.text], re.S)
    if own:
        return f"It takes {struct.unpack('<H', own[1])[0]} bytes of arguments off the stack itself (__stdcall or __thiscall)."
    taken = {}
    for match in re.finditer(rb"\xe8", game.code):
        at = match.start()
        if game.target(at) == start - game.text and game.code[at + 5:at + 7] == b"\x83\xc4":
            count = game.code[at + 7] // 4
            taken[count] = taken.get(count, 0) + 1
    if not taken:
        return "Its callers don't show how many arguments it takes: read them with modkit.py uses."
    count = min(taken)  # A caller can take several calls' arguments off at once, but never too few.
    return (f"Its callers put {count} argument{'' if count == 1 else 's'} of 4 bytes on the stack ({taken[count]} "
            "show it). It may take more in registers: look for one that it reads before setting.")


def uses(args):
    game = Game(args.game)
    address = address_of(args.what, game.known)
    found = []
    for match in re.finditer(rb"\xe8|\xe9|\x0f[\x80-\x8f]", game.code):
        to = game.target(match.end() - 1)
        if to is not None and game.text + to == address:
            kind = {b"\xe8": "calls it", b"\xe9": "jumps to it"}.get(match[0], "branches to it")
            found.append((game.text + match.start(), kind))
    for base, data in game.sections:
        for match in re.finditer(re.escape(struct.pack("<I", address)), data):
            found.append((base + match.start(), "names it"))
    for at, kind in sorted(found):
        where = ""
        if game.text <= at < game.text + len(game.code):
            start, _ = game.function(at)
            where = f"in {start:#x} {game.name(start)}"
        print(f"{at:#x}  {kind:<14} {where}".rstrip())
    print(f"{len(found)} found. A few bytes can look like a use by chance: check with modkit.py code.")


def data(args):
    """Four bytes to a line, as each thing they could be."""
    game = Game(args.game)
    address = address_of(args.what, game.known)
    found = game.bytes_at(address, args.size)
    if not found:
        sys.exit(f"The program's file has nothing at {address:#x}: the game fills it in as it runs. Log it from a mod, "
                 "as the example probe does.")
    print(f"{address:#x} {game.name(address)}")
    for i in range(0, len(found), 4):
        part = found[i:i + 4]
        line = f"  {address + i:06x} +{i:<4x} {part.hex(' '):<12} {''.join(chr(b) if 32 <= b < 127 else '.' for b in part):<4}"
        if len(part) == 4:
            number, decimal = struct.unpack("<i", part)[0], struct.unpack("<f", part)[0]
            line += f"  {number:>11}  {f'{decimal:.6g}' if 1e-6 < abs(decimal) < 1e9 else '':<12}"
            to = number & 0xFFFFFFFF
            words = re.match(rb"[\x20-\x7e]{3,60}(?=\0)", game.bytes_at(to, 61))
            if to in game.known:
                line += f"  ; {game.name(to)}"
            elif game.text <= to < game.text + len(game.code):
                start, _ = game.function(to)
                line += f"  ; {'in ' if start != to else ''}{start:#x} {game.name(start)}"
            elif words:
                line += f"  ; {words[0].decode()!r}"
        print(line.rstrip())
    if len(found) < args.size:
        print("The program's file has no more here.")


# --- Textures ---------------------------------------------------------------------------------------


def images(data):
    """The DDS pictures in a file of the game's, as textures.c names them."""
    at = data.find(b"DDS \x7c\0\0\0")
    while at >= 0:
        header = struct.unpack_from("<32I", data, at) if at + 128 <= len(data) else None
        if header and not header[28]:  # Not a cube map or a volume.
            height, width, levels, bits = header[3], header[4], header[7] or 1, header[22]
            if 0 < width <= 4096 and 0 < height <= 4096 and levels <= 13:
                size = 128
                for i in range(levels):
                    w, h = max(width >> i, 1), max(height >> i, 1)
                    if header[20] & 4:  # Compressed, in blocks of 4 by 4.
                        size += (w + 3) // 4 * ((h + 3) // 4) * (8 if data[at + 84:at + 88] == b"DXT1" else 16)
                    else:
                        size += w * h * bits // 8
                if at + size <= len(data):
                    picture = data[at:at + size]
                    yield f"{width}x{height}-{hashlib.sha256(picture).hexdigest()[:16]}", picture
        at = data.find(b"DDS \x7c\0\0\0", at + 4)


def extract(job):
    """One file's textures: each as a PNG, and all of them on sheets to look through."""
    import io

    from PIL import Image, ImageDraw

    file, label, out = job
    found = dict(images(file.read_bytes()))
    if not found:
        return label, []
    cell, across, down = (180, 160), 8, 8
    names = list(found)
    for page in range(0, len(names), across * down):
        shown = names[page:page + across * down]
        sheet = Image.new("RGB", (cell[0] * across, cell[1] * ((len(shown) + across - 1) // across)), (90, 90, 90))
        draw = ImageDraw.Draw(sheet)
        for i, name in enumerate(shown):
            x, y = i % across * cell[0], i // across * cell[1]
            try:
                picture = Image.open(io.BytesIO(found[name])).convert("RGBA")
            except (OSError, NotImplementedError, ValueError):
                draw.text((x + 4, y + 60), "can't be read", fill=(255, 200, 200))
            else:
                if not (out / f"{name}.png").exists():
                    # Two files can share a texture, and be read at once.
                    part = out / f"{name}.{os.getpid()}.part"
                    picture.save(part, "PNG")
                    part.replace(out / f"{name}.png")
                picture.thumbnail((cell[0] - 8, cell[1] - 34))
                sheet.paste(picture, (x + 4, y + 2), picture)
            size, digest = name.split("-")
            draw.text((x + 4, y + cell[1] - 30), f"{size}\n{digest}", fill=(255, 255, 255))
        number = f"-{page // (across * down) + 1}" if len(names) > across * down else ""
        sheet.save(out / "sheets" / f"{label.replace('/', '.')}{number}.png")
    return label, names


def textures(args):
    try:
        import PIL  # noqa: F401
    except ImportError:
        sys.exit("This needs Pillow: pip install pillow")
    folder = Game(args.game).exe.parent
    files = []
    for file in sorted(folder.rglob("*")):
        label = file.relative_to(folder).as_posix()
        if file.suffix.lower() in (".nup", ".hgp", ".dds") and file.is_file():
            if not args.only or args.only.lower() in label.lower() or fnmatch.fnmatch(label.lower(), args.only.lower()):
                files.append((file, label, args.directory))
    if not files:
        sys.exit("No file of the game's matches")
    (args.directory / "sheets").mkdir(parents=True, exist_ok=True)
    where = {}
    with concurrent.futures.ProcessPoolExecutor() as pool:
        for label, names in pool.map(extract, files, chunksize=4):
            for name in names:
                where.setdefault(name, []).append(label)
    with open(args.directory / "textures.tsv", "w", encoding="utf-8") as out:
        out.write("texture\tfiles\n")
        for name, labels in sorted(where.items()):
            out.write(f"{name}\t{' '.join(l.replace(' ', '%20') for l in labels)}\n")
    if args.number:
        number(args.directory, sorted(where))
    print(f"{len(where)} textures from {len(files)} files in {args.directory}\n"
          "Look through sheets/ to find one. textures.tsv says which files each is in.\n"
          "They are the game's own art: keep them out of the repository, and draw a mod's yourself.")


def number(directory, names):
    """A mod that puts a number on every texture, to see where in the game each one is."""
    import colorsys

    from PIL import Image, ImageDraw, ImageFont

    shutil.rmtree(NUMBERS, ignore_errors=True)
    (NUMBERS / "textures").mkdir(parents=True)
    listed = []
    for name in names:
        with Image.open(directory / f"{name}.png") as picture:
            alpha = picture.convert("RGBA").getchannel("A")
        if min(alpha.size) < 32 or max(alpha.size) > 2048 or any(n & (n - 1) for n in alpha.size):
            continue
        colour = tuple(int(255 * c) for c in colorsys.hsv_to_rgb(len(listed) * 0.381 % 1, 0.8, 0.9))
        made = Image.new("RGB", alpha.size, colour)
        ImageDraw.Draw(made).text((alpha.width * 0.06, alpha.height * 0.2), str(len(listed)), fill="white",
                                  font=ImageFont.load_default(min(alpha.size) * 0.5), stroke_width=2,
                                  stroke_fill="black")
        made.putalpha(alpha)
        made.save(NUMBERS / "textures" / f"{name}.png", "PNG")
        listed.append(name)
    (NUMBERS / "mod.json").write_text('{"name": "Numbers", "author": "modkit.py", "version": "1.0", '
                                      '"about": "Puts a number on textures.", "changes_game": false}\n', encoding="utf-8")
    text = "".join(f"{i}\t{name}\n" for i, name in enumerate(listed))
    (NUMBERS / "README.md").write_text(text, encoding="utf-8")
    (directory / "numbers.tsv").write_text(text, encoding="utf-8")
    print(f"The mod numbers has {len(listed)} of them numbered as in {directory / 'numbers.tsv'}. To see them: "
          f"modkit.py test numbers\nEvery build has it until you delete {NUMBERS}")


# --- Making, building and testing a mod -------------------------------------------------------------


def new(args):
    source, folder = EXAMPLES / args.example, HERE / "mods" / args.id
    if not re.fullmatch(r"[a-z0-9]+(-[a-z0-9]+)*", args.id) or len(args.id) > 40:
        sys.exit("A mod's id is a short name of lowercase letters, digits and hyphens")
    if not source.is_dir():
        sys.exit(f"The examples are {', '.join(sorted(p.name for p in EXAMPLES.iterdir() if p.is_dir()))}")
    if folder.exists():
        sys.exit(f"{folder} is already there")
    shutil.copytree(source, folder)
    rest = "write the change in mod.c" if (folder / "mod.c").is_file() else "put your own pictures in textures/"
    print(f"Made {folder}. Fill in its mod.json and README.md, and {rest}.")


def compiler():
    """Puts the compiler that Podrace's releases use on PATH, unless there is one."""
    if shutil.which(mods.COMPILER) and shutil.which("llvm-objdump"):
        return
    if platform.system() != "Linux" or platform.machine() != "x86_64":
        sys.exit("Put llvm-mingw's bin folder on PATH: https://github.com/mstorsjo/llvm-mingw/releases")
    folder = subprocess.run([ROOT / "Tools/podrace/fetch-llvm-mingw.sh", OUT.parent / "llvm-mingw"], check=True,
                            stdout=subprocess.PIPE, text=True).stdout.strip()
    os.environ["PATH"] = folder + os.pathsep + os.environ["PATH"]


def with_more():
    """Adds the examples and the numbered textures, so that they can be tried. They aren't in a release."""
    more = [p for p in os.environ.get("PODRACE_PC_MOD_FOLDERS", "").split(os.pathsep) if p]
    for folder in (EXAMPLES, NUMBERS.parent):
        if folder.is_dir() and str(folder) not in more:
            more.append(str(folder))
    os.environ["PODRACE_PC_MOD_FOLDERS"] = os.pathsep.join(more)


def build(args=None):
    compiler()
    with_more()
    if subprocess.run(["bash", HERE / "build.sh", OUT], check=False).returncode:
        sys.exit("It didn't build")
    print(f"Built {OUT / 'podrace-pc.exe'}", flush=True)


def test(args):
    game = Game(args.game)
    build()
    found = {folder.name: (folder, manifest) for folder, manifest in mods.checked()}
    for name in args.ids:
        if name not in found:
            sys.exit(f"There is no mod {name}. There are {', '.join(found)}")
    ids = ",".join(args.ids)
    # A mod that only changes the look has to leave the game exactly as it is, so only Player 2 has it.
    shared = [name for name in args.ids if found[name][1]["changes_game"]]
    looks = [name for name in args.ids if name not in shared]
    chosen = ["--mods", ",".join(shared), "--guest-mods", ",".join(looks)]
    replay = OUT / "tests" / f"{args.ids[0]}.podrace-pc"
    pictures = OUT / "tests" / f"{args.ids[0]}-pictures"
    replay.parent.mkdir(parents=True, exist_ok=True)
    plain = OUT / "tests" / "stock-pictures"
    for folder in (pictures, plain) if args.stock else (pictures,):
        shutil.rmtree(folder, ignore_errors=True)
        folder.mkdir()
    # Every step is taken back and run again from eight steps before, and has to come out the same.
    runs = {
        "tour": [["--tour", "--synctest", "8", *chosen, "--shots", args.shots, "--shots-to", pictures]],
        "room": [["--tour", "--latency", "60", "--loss", "1", *chosen,
                  "--record-guest" if looks else "--record", replay],
                 ["--tour", "--mods", ids, "--play", replay]],
    }
    if args.stock:
        # Taken back like the tour, so that each picture is of the same step.
        runs["stock"] = [["--tour", "--synctest", "8", "--shots", args.shots, "--shots-to", plain]]
    # The tour never uses the Force or changes character. Random buttons do.
    rooms = args.rooms or ("2,8" if shared else None)
    if rooms:
        runs["rooms"] = [["--rooms", rooms, "--soak", "1", "--synctest", "4", *chosen]]
    what = {
        "tour": "a scripted game with every step taken back and run again",
        "room": "a room with a slow connection, recorded and played back",
        "stock": "the scripted game without mods",
        "rooms": f"random buttons in rooms {rooms} with every step taken back and run again",
    }

    def play(name):
        log = OUT / "tests" / f"{args.ids[0]}-{name}.log"
        with open(log, "w", encoding="utf-8") as out:
            for options in runs[name]:
                command = [sys.executable, HERE / "pair.py", game.exe, OUT, "--no-sound",
                           "--prefix", OUT / f"wine-{name}", *options]
                if subprocess.run(list(map(str, command)), stdout=out, stderr=subprocess.STDOUT, check=False).returncode:
                    return name, log, False, time.monotonic() - began
        return name, log, True, time.monotonic() - began

    print(f"Testing {ids} in {len(runs)} runs at once, about two minutes", flush=True)
    began = time.monotonic()
    good, said, shown = True, [], set()
    with concurrent.futures.ThreadPoolExecutor(len(runs)) as pool:
        for name, log, passed, took in pool.map(play, runs):
            text = log.read_text(encoding="utf-8", errors="replace")
            print(f"{'passed' if passed else 'FAILED'}: {what[name]}, in {took:.0f} seconds ({log})", flush=True)
            good &= passed
            if not passed:
                print("".join(f"    {line}\n" for line in text.splitlines()[-15:]), end="")
            said += [line for line in dict.fromkeys(re.findall(r"Podrace PC: (can't show texture .*|mod .*)", text))
                     if line not in said]
            shown |= set(re.findall(r"showing texture (\S+)", text))
    print("".join(f"{line}\n" for line in said), end="")
    for name in args.ids:
        for file in mods.textures(found[name][0]):
            if name != NUMBERS.name and file.stem not in shown:
                print(f"No run showed {file.stem}. Name a room that has it with --rooms.")
                good = False
    print(f"Pictures of both players' games are in {pictures}: look at them")
    if looks:
        print(f"Only player2's have {', '.join(looks)}. Compare them with player1's.")
    if args.stock:
        print(f"The same without mods are in {plain}")
    elif shared:
        print(f"Both players' have {', '.join(shared)}. To compare them with the stock game, add --stock.")
    if not good:
        sys.exit("The mod isn't ready")


def pack(args):
    with_more()
    folder = next((f for f in mods.folders() if f.name == args.id), None)
    if not folder:
        sys.exit(f"There is no mod {args.id}. There are {', '.join(f.name for f in mods.folders())}")
    if (folder / "mod.c").is_file():
        compiler()
    try:
        out = args.output or OUT / f"{args.id}-{mods.read(folder)['version']}.zip"
        out.parent.mkdir(parents=True, exist_ok=True)
        manifest = mods.pack(folder, out)
    except mods.Wrong as error:
        sys.exit(f"The mod {args.id}: {error}")
    print(f"Packed {out.resolve()}. Add it on the Mods page of the launcher." +
          (" Everyone in a room needs this same file." if manifest["changes_game"] else ""))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True, metavar="COMMAND")

    def command(run, text, game=True):
        made = commands.add_parser(run.__name__, help=text, description=text)
        made.set_defaults(run=run)
        if game:
            made.add_argument("--game", metavar="EXE", help="your LegoStarwars.exe, or set PODRACE_PC_GAME")
        return made

    command(find, "find a function or data by part of its name, or by address", False).add_argument("what")
    command(text, "find text in the program").add_argument("words")
    made = command(code, "show a function's code")
    made.add_argument("what", metavar="ADDRESS")
    made.add_argument("--near", type=int, metavar="LINES", help="only this many lines on each side of the address")
    command(uses, "show what uses a function or data").add_argument("what", metavar="ADDRESS")
    made = command(data, "show the numbers and addresses in a table or a constant")
    made.add_argument("what", metavar="ADDRESS")
    made.add_argument("size", type=lambda text: int(text, 0), nargs="?", default=64, metavar="BYTES",
                      help="how much of it (default: %(default)s)")
    made = command(textures, "save the game's textures as PNG")
    made.add_argument("directory", type=Path)
    made.add_argument("--only", metavar="PATTERN", help="only from the game's files whose path has this in it")
    made.add_argument("--number", action="store_true", help="also make the mod numbers, which numbers them in the game")
    made = command(new, "start a mod", False)
    made.add_argument("id")
    made.add_argument("--from", dest="example", default="template", metavar="EXAMPLE", help="copy this example instead")
    command(build, "build Podrace's runner and hooks with every mod", False)
    made = command(test, "build, then test mods in a room")
    made.add_argument("ids", nargs="+", metavar="ID")
    made.add_argument("--rooms", metavar="LIST", help="test these rooms of the game too, as in 2-4,8")
    made.add_argument("--shots", metavar="FRAMES", default="1400,1480,3300,3650,4000",
                      help="take pictures at these frames (default: %(default)s)")
    made.add_argument("--stock", action="store_true", help="take the same pictures without mods too, to compare")
    made = command(pack, "pack a mod into one file for the launcher", False)
    made.add_argument("id", metavar="ID")
    made.add_argument("-o", "--output", type=Path, metavar="FILE", help="where to put it (default: ID-VERSION.zip in Launcher/target/pc-mods)")
    args = parser.parse_args()
    try:
        args.run(args)
        sys.stdout.flush()
    except BrokenPipeError:  # What it was piped to, such as head, has seen enough.
        os.dup2(os.open(os.devnull, os.O_WRONLY), sys.stdout.fileno())


if __name__ == "__main__":
    main()
