# SPDX-License-Identifier: GPL-2.0-or-later
"""Names from lsw1-decomp, bytes from the player's own copy of GL5E4F."""
import functools
import hashlib
import os
import shutil
import struct
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / "Launcher/target/gc-mods"
DOL_SHA256 = "9f9e6fda861f80a74a05be73036fe67585f7df31057d28993ef743a51d39c5cc"


@functools.cache
def known():
    rows = {}
    for line in (ROOT / "docs/gc-functions.tsv").read_text(encoding="utf-8").splitlines():
        if not line.startswith(("#", "kind\t")):
            kind, name, address = line.split("\t")
            rows[int(address, 16)] = kind, name
    return rows


def function(address):
    if known().get(address, ("",))[0] != "func":
        raise ValueError(f"{address:#x} isn't a known function. Check its start with modkit.py find.")


def branch(word):
    # b, bc, bclr and bcctr (the latter two share opcode 19 with nonbranches).
    op = word >> 26
    return op in (16, 18) or (op == 19 and (word >> 1 & 1023) in (16, 528))


def disc_dol(path):
    with path.open("rb") as disc:
        if disc.read(6) == b"GL5E4F":
            disc.seek(0x420)
            offset, = struct.unpack(">I", disc.read(4))
            disc.seek(offset)
            header = struct.unpack(">54I", disc.read(216))
            size = max(a + b for a, b in zip(header[:18], header[36:]))
            if size > 0x1800000:
                raise ValueError("Invalid main.dol size")
            disc.seek(offset)
            return disc.read(size)
    # DolphinTool's --single only extracts ordinary files, not sys/main.dol.
    key = f"{path}:{path.stat().st_size}:{path.stat().st_mtime_ns}"
    cache = OUT / (hashlib.sha256(key.encode()).hexdigest() + ".dol")
    if cache.is_file():
        return cache.read_bytes()
    tool = os.getenv("DOLPHIN_TOOL") or shutil.which("dolphin-tool") or shutil.which("DolphinTool")
    if not tool:
        raise ValueError("Compressed discs need DolphinTool, which comes with Dolphin (dolphin-tool on Linux). "
                         "Set DOLPHIN_TOOL to its path, or use an .iso or main.dol.")
    print("Reading main.dol with DolphinTool. The first time needs 1 GB of temporary space.", flush=True)
    OUT.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=OUT) as tmp:
        subprocess.run([tool, "extract", "-q", "-i", path, "-o", tmp], check=True)
        dol = Path(tmp) / "sys/main.dol"
        data = dol.read_bytes()
        if hashlib.sha256(data).hexdigest() == DOL_SHA256:
            dol.replace(cache)
        return data


class Game:
    def __init__(self, path):
        self.path = Path(path).expanduser().resolve()
        if self.path.is_dir():
            self.path /= "sys/main.dol"
        if not self.path.is_file():
            raise ValueError(f"{self.path} isn't there")
        data = self.path.read_bytes() if self.path.suffix.lower() == ".dol" else disc_dol(self.path)
        if hashlib.sha256(data).hexdigest() != DOL_SHA256:
            raise ValueError(f"{self.path} doesn't have the stock US game (GL5E4F)")
        header = struct.unpack_from(">54I", data)
        self.sections = [(address, data[offset:offset + size], i < 7)
                         for i, (offset, address, size) in enumerate(zip(header, header[18:], header[36:])) if size]

    def read(self, address, size):
        for base, data, _ in self.sections:
            if base <= address < base + len(data):
                return data[address - base:address - base + size]
        return b""
