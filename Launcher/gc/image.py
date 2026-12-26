# SPDX-License-Identifier: GPL-2.0-or-later
"""Convert zig ld.lld's big-endian ELF32 output to FORMAT.md."""
import struct
from typing import NamedTuple

from game import branch, function

RUNTIME = {0x800a137c: "step", 0x800a1464: "draw"}


class Section(NamedTuple):
    name: str
    kind: int
    flags: int
    address: int
    data: bytes
    link: int
    info: int


def string(data, at):
    return data[at:data.index(b"\0", at)].decode()


def sections(path):
    elf = path.read_bytes()
    if not elf.startswith(b"\x7fELF\x01\x02"):
        raise ValueError("Expected a big-endian ELF32 file")
    offset, = struct.unpack_from(">I", elf, 32)
    size, count, names = struct.unpack_from(">3H", elf, 46)
    heads = [struct.unpack_from(">10I", elf, offset + i * size) for i in range(count)]
    table = heads[names][4]
    return [Section(string(elf, table + name), kind, flags, addr, elf[pos:pos + length], link, info)
            for name, kind, flags, addr, pos, length, link, info, _, _ in heads]


def symbols(parts):
    table = next(s for s in parts if s.kind == 2)  # SHT_SYMTAB
    names = parts[table.link].data
    return [(string(names, name), value, size, index)
            for name, value, size, _, _, index in struct.iter_unpack(">IIIBBH", table.data)]


def check_object(path):
    # Check before --gc-sections can hide a variable or an unresolved name.
    parts = sections(path)
    for s in parts:
        if s.flags & 3 == 3 and s.data and s.name != ".modptr" and not s.name.startswith(".data.rel.ro"):
            raise ValueError(f"{s.name} has a variable outside MOD_KEEP. Put it in the mod's memory or make it const.")
    for name, _, _, index in symbols(parts):
        if name and not index and name not in {"memcpy", "memmove", "memset", "memcmp", "memchr", "strlen",
                                             "strcmp", "strncmp", "strncpy", "snprintf"}:
            raise ValueError(f"a mod can't use {name}. See mod.h and include/ for what it can call.")


def relocations(parts, syms, size):
    records = []
    for s in parts:
        if s.kind != 4:  # SHT_RELA
            continue
        for at, info, addend in struct.iter_unpack(">IIi", s.data):
            target = syms[info >> 8][1] + addend
            if not 0 <= target < size:
                raise ValueError(f"relocation at {at:#x} points outside the image")
            kind = info & 255
            if kind in (10, 26):  # R_PPC_REL24 and REL32 stay relative when moved.
                continue
            tag = {1: 1, 4: 2, 5: 3, 6: 4}.get(kind)  # ADDR32, ADDR16_LO, HI and HA
            if not tag:
                raise ValueError(f"unsupported PowerPC relocation {kind} at {at:#x}")
            records.append((at, tag, target))
    end = 0
    for at, tag, target in sorted(records):
        width = 4 if tag == 1 else 2
        if at < end or at % width or at + width > size:
            raise ValueError(f"invalid or unaligned relocation at {at:#x}")
        end = at + width
        yield at, tag, target


def changes(data, mod, pointers, game):
    """Read the linked Mod and ModChange tables. A pointer to offset zero isn't NULL."""
    interface, table, count, memory, size, *callbacks = struct.unpack_from(">8I", data, mod)
    if interface != 1:
        raise ValueError("set .made_for = MOD_INTERFACE in const Mod mod")
    if size > 65536 or bool(size) != (mod + 12 in pointers) or (memory and not size):
        raise ValueError("use MOD_MEMORY for up to 65536 bytes")
    if table + count * 32 > len(data) or bool(count) != (mod + 4 in pointers) or (table and not count):
        raise ValueError("use MOD_CHANGES for the changes array")
    for i, callback in enumerate(callbacks):
        if callback and mod + 20 + 4 * i not in pointers:
            raise ValueError("start, step and draw must be functions of the mod")
    seen = set()
    for i in range(count):
        p = table + 32 * i
        kind, at, target, stock, words, length, _hook, original = struct.unpack_from(">8I", data, p)
        if at % 4 or not 0x80003100 <= at < 0x81800000 or length % 4 or at + length > 0x81800000:
            raise ValueError(f"{at:#x} needs a game address and size in whole words")
        if kind in (1, 3):
            if p + 12 not in pointers or not length or stock + length > len(data):
                raise ValueError(f"missing stock words at {at:#x}")
            if kind == 1 and (p + 16 not in pointers or words + length > len(data)):
                raise ValueError(f"missing replacement words at {at:#x}")
            if kind == 3:
                function(at)
                if length != 4 or branch(int.from_bytes(data[stock:stock + 4], "big")):
                    raise ValueError(f"MOD_WRAP can't move a branch at {at:#x}. Try MOD_CALL.")
                if original and p + 28 not in pointers:
                    raise ValueError("use &original from MOD_ORIGINAL, or NULL")
            expected = data[stock:stock + length]
        elif kind == 2:
            if length:
                raise ValueError(f"invalid MOD_CALL at {at:#x}")
            function(target)
            expected = struct.pack(">I", 0x48000001 | ((target - at) & 0x03fffffc))
        elif kind == 4:
            if length != 4:
                raise ValueError(f"invalid MOD_POINTER at {at:#x}")
            expected = struct.pack(">I", target)
        else:
            raise ValueError(f"unknown change at {at:#x}. Use a macro from mod.h.")
        if kind != 1 and p + 24 not in pointers:
            raise ValueError(f"{at:#x} needs a hook or data in the mod")
        for j in range(0, len(expected), 4):
            word_at = at + j
            if word_at in RUNTIME:
                raise ValueError(
                    f"{word_at:#x} is used by Podrace's runtime. Use {RUNTIME[word_at]}() in Mod instead."
                )
            if word_at in seen:
                raise ValueError(f"changes {word_at:#x} more than once")
            seen.add(word_at)
            word = expected[j:j + 4]
            if game:
                actual = game.read(word_at, 4)
                if kind == 2 and actual:
                    actual = actual[:3] + bytes([actual[3] | 1])  # A tail jump is fine too.
                if actual != word:
                    raise ValueError(f"stock word 0x{word.hex()} doesn't match main.dol at {word_at:#x}. "
                                     "Check it with modkit.py code or data.")
            yield word_at


def build(path, game):
    parts = sections(path)
    syms = symbols(parts)
    names = {name: value for name, value, _, _ in syms}
    if not any(name == "mod" and size == 32 for name, _, size, _ in syms):
        raise ValueError("define const Mod mod as in the template")
    data = bytearray()
    for s in parts:
        if s.flags & 2 and s.data:
            if s.name not in (".text", ".rodata", ".modptr") or s.kind != 1:
                raise ValueError(f"unsupported section {s.name}")
            if s.address + len(s.data) > 1 << 20:
                raise ValueError("the image exceeds Podrace's 1 MiB for all mods")
            data.extend(bytes(s.address - len(data)))
            data.extend(s.data)
    data.extend(bytes(-len(data) % 32))
    records = list(relocations(parts, syms, len(data)))
    pointers = {at for at, tag, _ in records if tag == 1}
    changed = list(changes(data, names["mod"], pointers, game))
    header = struct.pack(">4sII8s5I24x", b"PGCM", 1, 1, b"GL5E4F", len(data), len(records), names["mod"],
                         names.get("mod_api", 0xffffffff), 64 + len(data) + 8 * len(records))
    return header + data + b"".join(struct.pack(">II", tag << 24 | at, target)
                                    for at, tag, target in records), changed
