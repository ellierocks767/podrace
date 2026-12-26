# SPDX-License-Identifier: GPL-2.0-or-later
"""Look up GL5E4F functions and data and follow PowerPC references to them."""
import bisect
import functools
import re
import shutil
import struct
import subprocess

from game import ROOT, branch, known


@functools.cache
def pc():
    rows = {}
    for line in (ROOT / "docs/pc-functions.tsv").read_text(encoding="utf-8").splitlines():
        if not line.startswith(("#", "kind\t")):
            _, _, gc, _, address, _, tier = line.split("\t")
            rows[int(gc, 16)] = int(address, 16), tier
    return rows


def name(address):
    return known().get(address, ("", "unnamed"))[1]


def address_of(what):
    if re.fullmatch(r"(?:0[xX])?[\da-fA-F]{8}", what):
        return int(what, 16)
    matches = [a for a, (_, n) in known().items() if n.lower() == what.lower()]
    if len(matches) != 1:
        raise ValueError(f"Give a GameCube address like 0x800e6638 or one exact name from modkit.py find {what}")
    return matches[0]


def find(what):
    if re.fullmatch(r"(?:0[xX][\da-fA-F]+|[\da-fA-F]{8})", what):
        address = int(what, 16)
        found = [a for a, (other, _) in pc().items() if address == other and a in known()]
        if address >= 0x80000000:
            found = [a for a in known() if a <= address][-1:]
    else:
        found = [a for a, (_, n) in known().items() if what.lower() in n.lower()]
    if not found:
        raise ValueError(f"No match for {what}. Try part of a name or modkit.py text.")
    for a in found:
        other = ""
        if a in pc():
            address, tier = pc()[a]
            other = f"  (PC {address:#x}, {tier})"
        print(f"{a:#x}  {known()[a][0]:<5} {name(a)}{other}")


@functools.cache
def functions():
    return sorted(a for a, (kind, _) in known().items() if kind == "func")


def bounds(at):
    starts = functions()
    i = bisect.bisect_right(starts, at)
    return starts[i - 1], starts[i] if i < len(starts) else 0x8018cb00


def references(base, data):
    """Direct branches, small data via r2/r13, and nearby lis + low-half pairs."""
    # GL5E4F's startup values from config/GL5E4F/ldscript.ld.
    sda = {2: 0x8041fa40, 13: 0x8040fa40}
    high = sda.copy()
    for i, (word,) in enumerate(struct.iter_unpack(">I", data)):
        at = base + 4 * i
        if at in known() and known()[at][0] == "func":
            high = sda.copy()
        op, rd, ra = word >> 26, word >> 21 & 31, word >> 16 & 31
        low = (word & 0xffff) - ((word & 0x8000) << 1)
        if op in (16, 18):
            mask = 0x03fffffc if op == 18 else 0xfffc
            sign = (mask + 4) >> 1
            offset = ((word & mask) ^ sign) - sign
            yield at, offset if word & 2 else at + offset, "calls" if word & 1 else "branches to"
        elif op == 15 and not ra:
            high[rd] = (word & 0xffff) << 16
            continue
        elif op == 24 and rd in high:
            yield at, high[rd] | (word & 0xffff), "forms"
        elif (op == 14 or 32 <= op < 56) and ra and ra in high:
            yield at, high[ra] + low, "forms" if op == 14 else "accesses"
        if op in (14, 15, 32, 33, 34, 35, 40, 41, 42, 43):
            high.pop(rd, None)
        if op in (24, 25, 26, 27, 28, 29):
            high.pop(ra, None)


def uses(game, what):
    address = address_of(what)
    found = []
    for base, data, executable in game.sections:
        if executable:
            for at, target, kind in references(base, data):
                if target == address:
                    start, _ = bounds(at)
                    found.append((at, f"{kind} it in {name(start)} ({start:#x})"))
        for match in re.finditer(re.escape(struct.pack(">I", address)), data):
            if not match.start() % 4:
                found.append((base + match.start(), "names it"))
    for at, description in sorted(found):
        print(f"{at:#x}  {description}")
    print(f"{len(found)} found. Check fixed addresses with modkit.py code. Indirect calls can be missed.")


def instructions(data):
    tool = shutil.which("llvm-mc")
    if not tool:
        raise ValueError("modkit.py code needs LLVM's llvm-mc on PATH for PowerPC disassembly")
    source = "".join(" ".join(f"0x{v:02x}" for v in data[i:i + 4]) + "\n" for i in range(0, len(data), 4))
    result = subprocess.run([tool, "--disassemble", "--triple=powerpc", "--show-encoding"], input=source,
                            capture_output=True, text=True, check=True)
    # Unsupported instructions (e.g. Gekko paired singles) don't get a line from LLVM.
    decoded = {}
    for line in result.stdout.splitlines():
        if "# encoding:" in line:
            instruction, raw = line.split("# encoding:")
            key = bytes(int(v, 16) for v in re.findall(r"0x([\da-fA-F]+)", raw))
            decoded[key] = " ".join(instruction.split())
    for i in range(0, len(data), 4):
        word = data[i:i + 4]
        yield decoded.get(word, f".long 0x{word.hex()}")


def code(game, what, near):
    address = address_of(what)
    if address % 4 or not any(x and b <= address < b + len(d) for b, d, x in game.sections):
        raise ValueError(f"{address:#x} isn't the start of an instruction. For a table or constant, use modkit.py data.")
    start, end = bounds(address)
    raw = game.read(start, end - start)
    print(f"{start:#x} {name(start)}, {len(raw):#x} bytes")
    refs = {at: target for at, target, _ in references(start, raw)}
    first = raw[:4]
    if near is not None:
        if near < 0:
            raise ValueError("--near needs a positive number or zero")
        left = max(address - 4 * near, start)
        raw = raw[left - start:address + 4 * (near + 1) - start]
    else:
        left = start
    for i, instruction in enumerate(instructions(raw)):
        at = left + i * 4
        note = ""
        if at in refs:
            target = refs[at]
            note = f"  ; {target:#x}" + (f" {name(target)}" if target in known() else "")
        print(f"{'>' if at == address else ' '} {at:08x}  {raw[4*i:4*i+4].hex()}  {instruction}{note}")
    if branch(int.from_bytes(first, "big")):
        print("It starts with a branch. Use MOD_CALL at a caller from modkit.py uses.")
    else:
        print(f"MOD_WRAP({start:#x}, hook, &original, 0x{first.hex()}),")


def data(game, what, size):
    address = address_of(what)
    raw = game.read(address, size)
    if size <= 0 or not raw:
        raise ValueError(f"No bytes here in main.dol at {address:#x}. The game may fill it in as it runs.")
    print(f"{address:#x} {name(address)}")
    for i in range(0, len(raw), 4):
        part = raw[i:i + 4]
        letters = "".join(chr(b) if 32 <= b < 127 else "." for b in part)
        line = f"  {address+i:08x} +{i:<4x} {part.hex(' '):<12} {letters:<4}"
        if len(part) == 4:
            value = int.from_bytes(part, "big")
            number, = struct.unpack(">f", part)
            line += f" {int.from_bytes(part, 'big', signed=True):>11} {number:>13.6g}"
            if value in known():
                line += f"  {name(value)}"
        print(line)


def text(game, words):
    found = 0
    for base, raw, executable in game.sections:
        if executable:
            continue
        for match in re.finditer(rb"[ -~]+", raw):
            if words.lower().encode() in match[0].lower():
                print(f"{base+match.start():#x}  {match[0][:200].decode()!r}")
                found += 1
    if not found:
        raise ValueError("No such text in main.dol. Most text on screen comes from the game's other files.")
