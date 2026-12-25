#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Checks what mods.py refuses. With the PC compiler on PATH it also tries code that a mod can't have."""
import json
import os
import shutil
import struct
import tempfile
import zlib
from pathlib import Path

import mods

GOOD = {"name": "A mod", "author": "Someone", "version": "1.0", "about": "Does a thing.", "changes_game": True}
CODE = '#include "mod.h"\nconst Mod mod = {.made_for = MOD_INTERFACE};\n'
TEXTURE = "64x64-0123456789abcdef.png"


def png(width, height, depth=8):
    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">2I5B", width, height, depth, 2, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(b"\0" * (width * 3 * depth // 8 + 1) * height)) + chunk(b"IEND", b""))


def make(root, name="a-mod", manifest=None, **files):
    folder = root / name
    shutil.rmtree(folder, ignore_errors=True)
    files = {"mod.json": json.dumps({**GOOD, **(manifest or {})}), "README.md": f"{TEXTURE}\n", "mod.c": CODE,
             **{key.replace("__", "/"): value for key, value in files.items()}}
    for path, data in files.items():
        if data is not None:
            (folder / path).parent.mkdir(parents=True, exist_ok=True)
            (folder / path).write_bytes(data if isinstance(data, bytes) else data.encode())
    return folder


def refused(run, expected):
    try:
        run()
    except (mods.Wrong, SystemExit) as error:
        assert expected in str(error), f"{expected!r} isn't in {str(error)!r}"
    else:
        raise AssertionError(f"it was allowed, not refused with {expected!r}")


def manifests(root):
    looks = {"changes_game": False}

    def wrong(expected, *args, **files):
        refused(lambda: mods.read(make(root, *args, **files)), expected)

    first = mods.read(make(root))
    assert first["id"] == "a-mod" and len(first["hash"]) == 16
    assert mods.read(make(root, **{"README.md": "Other words"}))["hash"] == first["hash"], "notes aren't the mod"
    assert mods.read(make(root, **{"mod.c": CODE + "\n"}))["hash"] != first["hash"]
    assert mods.read(make(root, **{"more.h": "\n"}))["hash"] != first["hash"]

    wrong("short name", "A_Mod")
    wrong("README.md is missing", **{"README.md": None})
    wrong("needs exactly these", manifest={"licence": "x"})
    wrong("longer than 40", manifest={"name": "x" * 41})
    wrong("must be like 1.0", manifest={"version": "1.0-beta"})
    wrong("true or false", manifest={"changes_game": "no"})
    wrong("can't have quotes", manifest={"about": 'a "thing"'})
    wrong("can't be in a mod", **{"tool.exe": "MZ"})
    wrong("doesn't say what 0x471f90 is", **{"mod.c": CODE + "enum { AT = 0x471f90 };\n"})
    mods.read(make(root, **{"mod.c": CODE + "enum { AT = 0x471f90 };\n", "README.md": "| `0x471F90` |"}))
    mods.read(make(root, **{"mod.c": CODE + "// Not 0x471f90.\n"}))

    art = {"mod.c": None, f"textures__{TEXTURE}": png(128, 128)}
    mods.read(make(root, manifest=looks, **art))
    wrong("needs a mod.c, or pictures", manifest=looks, **{"mod.c": None})
    wrong("has to be false", **art)
    wrong("isn't the name of one", manifest=looks, **{"mod.c": None, "textures__floor.png": png(64, 64)})
    wrong("isn't a PNG", manifest=looks, **{**art, f"textures__{TEXTURE}": b"DDS " + bytes(200)})
    wrong("each side has to be", manifest=looks, **{**art, f"textures__{TEXTURE}": png(100, 64)})
    wrong("8 bits", manifest=looks, **{**art, f"textures__{TEXTURE}": png(64, 64, 16)})
    wrong("who made the new one", manifest=looks, **{**art, "README.md": "A floor"})


def together(root):
    first, second = root / "first", root / "second"
    make(first)
    make(second)
    os.environ["PODRACE_PC_MOD_FOLDERS"] = os.pathsep.join([str(first), str(second)])
    refused(mods.checked, "another mod has this name")
    os.environ["PODRACE_PC_MOD_FOLDERS"] = ""


def code(root):
    out = root / "out"
    out.mkdir()

    def wrong(expected, text):
        refused(lambda: mods.compile_mod(make(root, **{"mod.c": text + CODE}), out), expected)

    mods.compile_mod(make(root), out)
    wrong("doesn't compile", "int x\n")
    wrong("outside its memory", "int count; int next(void) { return ++count; }\n")
    wrong("can't use rand", "#include <stdlib.h>\nint any(void) { return rand(); }\n")
    wrong("can't use fopen", "#include <stdio.h>\nvoid *file(void) { return fopen(\"x\", \"r\"); }\n")


def main():
    with tempfile.TemporaryDirectory() as folder:
        root = Path(folder)
        manifests(root)
        together(root)
        if shutil.which(mods.COMPILER):
            code(root)
            print("mods.py refuses what it should")
        else:
            print(f"mods.py refuses what it should. There is no {mods.COMPILER}, so no code was tried")


if __name__ == "__main__":
    main()
