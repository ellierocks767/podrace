#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise the GameCube kit and its examples without a copy of the game."""
import argparse
import hashlib
import io
import json
import os
import shutil
import struct
import subprocess
import tempfile
import unittest
import zipfile
from pathlib import Path
from unittest.mock import patch

import game
import image
import inspect_game
import modkit
import mods
import play
from compiler import compiler

CODE = '#include "mod.h"\nconst Mod mod = {.made_for = MOD_INTERFACE};\n'


class Kit(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="mod kit ")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        for module, key, value in [(mods, "MODS", "mods"), (mods, "SHIPPED", "Sys"), (modkit, "OUT", "out")]:
            change = patch.object(module, key, self.root / value)
            change.start()
            self.addCleanup(change.stop)

    def make(self, name="tiny", code=CODE, notes="", **files):
        folder = mods.MODS / name
        shutil.rmtree(folder, ignore_errors=True)
        shutil.copytree(mods.HERE / "examples/template", folder)
        for path, data in {"mod.c": code, "README.md": notes, **files}.items():
            (folder / path).write_bytes(data.encode())
        return folder

    def test_folders(self):
        for name in ("A_Mod", "nul", "a--b", "../bad", "x" * 41):
            with self.assertRaises(ValueError):
                mods.check_id(name)
        for filename in ("art.png", "other.c", "mod.gcm", "mod.h", "stdio.h"):
            with self.assertRaisesRegex(ValueError, "can't be in a mod"):
                mods.read(self.make(**{filename: "x"}))
        folder = self.make()
        (folder / "README.md").unlink()
        with self.assertRaisesRegex(ValueError, "README.md is missing"):
            mods.read(folder)
        modkit.new("fresh", "template")
        with self.assertRaisesRegex(ValueError, "already exists"):
            modkit.new("fresh", "moon-gravity")

    def test_example_named(self):
        with self.assertRaisesRegex(ValueError, "new YOUR-ID --from practice-hud"):
            modkit.build(["practice-hud"], None)

    def test_manifest(self):
        good = json.loads(mods.read(self.make())["mod.json"])
        for invalid in ({"name": "x" * 41}, {"author": ""}, {"version": "v2"}, {"changes_game": 1},
                        {"extra": False}, {"about": "a\nb"}):
            with self.assertRaisesRegex(ValueError, "mod.json"):
                mods.manifest(json.dumps(good | invalid))

    def test_evidence_and_includes(self):
        literal = "enum { LEVEL = 0x804093AcU };\n"
        mods.read(self.make(code=CODE + "// " + literal))
        with self.assertRaisesRegex(ValueError, "0x804093ac"):
            mods.read(self.make(code=CODE + literal, notes="0x804093ac"))
        with self.assertRaisesRegex(ValueError, "0x804093ac"):
            mods.read(self.make(**{"local.h": literal}))
        mods.read(self.make(code=CODE + literal, notes="## Evidence\n\n| 0x804093ac | level |"))
        with self.assertRaisesRegex(ValueError, "0x80408e9c, 0x804093ac"):
            mods.read(self.make(code=CODE + literal + "enum { STEP = 0x80408e9c };\n"))
        for directive in ('#include "../outside.h"', '#   include <stdlib.h>', '#include HEADER',
                          '#/**/include "/etc/outside.h"', '#embed "other.c"', '#inc\\\nlude "more.h"'):
            with self.assertRaisesRegex(ValueError, "include only"):
                mods.read(self.make(**{"local.h": directive}))
        with self.assertRaisesRegex(ValueError, "dates"):
            mods.read(self.make(code=CODE + "const char *const today = __DATE__;"))

    def test_refused_code(self):
        for reason, text in [
            (".bss", "int count;"), (".data", "int count = 2;"),
            ("can't use unknown", "void unknown(void); void f(void) { unknown(); }"),
            ("known function", "void f(void) { MOD_GAME(void, 0x80012344, (void))(); }"),
            ("known function", "void f(void (*p)(void)) { p(); }"),
        ]:
            with self.subTest(reason=reason), self.assertRaisesRegex(ValueError, reason):
                files = mods.read(self.make(code=CODE + text, notes="## Evidence\n| 0x80012344 | unknown |"))
                mods.compile_mod(files)
        with self.assertRaisesRegex(ValueError, "MOD_INTERFACE"):
            mods.compile_mod(mods.read(self.make(code=CODE.replace("MOD_INTERFACE", "0"))))
        with self.assertRaisesRegex(ValueError, "65536"):
            mods.compile_mod(mods.read(self.make(code='''#include "mod.h"
typedef struct { char bytes[65537]; } State;
MOD_KEEP(State, state);
const Mod mod = {.made_for = MOD_INTERFACE, MOD_MEMORY(state)};
''')))

    def test_format(self):
        tiny, changed = mods.compile_mod(mods.read(self.make()))
        self.assertEqual(changed, [])
        self.assertEqual(len(tiny), 64 + 32)  # No library or unused API pointer.
        for example in sorted((mods.HERE / "examples").iterdir()):
            raw, _ = mods.compile_mod(mods.read(example))
            magic, fmt, api, disc, size, count, mod, slot, whole = struct.unpack_from(">4sII8s5I", raw)
            self.assertEqual((magic, fmt, api, disc), (b"PGCM", 1, 1, b"GL5E4F\0\0"))
            self.assertEqual(raw[40:64], bytes(24))
            self.assertEqual(whole, len(raw))
            self.assertEqual(whole, 64 + size + 8 * count)
            self.assertEqual(size % 32, 0)
            self.assertEqual(raw[64 + mod:68 + mod], struct.pack(">I", 1))
            end = 0
            for tag, target in struct.iter_unpack(">II", raw[64 + size:]):
                kind, at = tag >> 24, tag & 0xffffff
                self.assertIn(kind, range(1, 5))
                self.assertLess(target, size)
                self.assertGreaterEqual(at, end)
                end = at + (4 if kind == 1 else 2)
                self.assertLessEqual(end, size)
            if example.name == "practice-hud":
                self.assertGreater(size, 3264)
                self.assertLess(slot, size)
        bad = image.Section(".rela", 4, 0, 0, struct.pack(">IIi", 0, 42, 0), 0, 0)
        with self.assertRaisesRegex(ValueError, "unsupported PowerPC relocation"):
            list(image.relocations([bad], [("", 0, 0, 0)], 32))

    def test_stock_and_overlap(self):
        code = '''#include "mod.h"
static void hook(void) {}
static const ModChange changes[] = {
    MOD_WORDS(0x80004000, (1, 2), (3, 4)),
    MOD_CALL(0x80004008, 0x800e6638, hook),
    MOD_POINTER(0x8000400c, 5, "hello"),
};
const Mod mod = {.made_for = MOD_INTERFACE, MOD_CHANGES(changes)};
'''
        notes = "## Evidence\n| 0x80004000 | 0x80004004 | 0x80004008 | 0x800e6638 | 0x8000400c |"
        folder = self.make("one", code, notes)
        fake = object.__new__(game.Game)
        fake.sections = [(0x80004000, struct.pack(">4I", 1, 2, 0x48000000 + 0xe6638 - 0x4008, 5), True)]
        _, changes = mods.compile_mod(mods.read(folder), fake)
        self.assertEqual(changes, list(range(0x80004000, 0x80004010, 4)))
        fake.sections = []
        with self.assertRaisesRegex(ValueError, "stock word"):
            mods.compile_mod(mods.read(folder), fake)
        self.make("two", code.replace("0x80004000, (1, 2), (3, 4)", "0x80004004, (2), (4)"), notes)
        with self.assertRaisesRegex(ValueError, "0x80004004, already changed by one"):
            modkit.build([], None)
        for addr, callback in [(0x800a137c, "step"), (0x800a1464, "draw")]:
            reserved = f'''#include "mod.h"
static const ModChange changes[] = {{ MOD_WORDS({addr:#x}, (0x48000001), (0x60000000)) }};
const Mod mod = {{.made_for = MOD_INTERFACE, MOD_CHANGES(changes)}};
'''
            with self.subTest(addr=hex(addr)), self.assertRaisesRegex(ValueError, f"{addr:#x}.*runtime.*{callback}"):
                mods.compile_mod(mods.read(self.make("rt", reserved, f"## Evidence\n| {addr:#x} | runtime |")))
        dup = '''#include "mod.h"
static const ModChange changes[] = {
    MOD_WORDS(0x80004000, (1, 2), (3, 4)),
    MOD_WORDS(0x80004004, (2), (5)),
};
const Mod mod = {.made_for = MOD_INTERFACE, MOD_CHANGES(changes)};
'''
        with self.assertRaisesRegex(ValueError, "0x80004004 more than once"):
            mods.compile_mod(mods.read(self.make("dup", dup, "## Evidence\n| 0x80004000 | 0x80004004 |")))
        known_call = ('#include "mod.h"\n'
                      'static void step(const ModStep *s) { (void)s; MOD_GAME(void, 0x800e6638, (void))(); }\n'
                      'const Mod mod = {.made_for = MOD_INTERFACE, .step = step};\n')
        raw_a, _ = mods.compile_mod(mods.read(self.make("repro-a", known_call, "## Evidence\n| 0x800e6638 | ok |")))
        raw_b, _ = mods.compile_mod(mods.read(self.make("repro-b", known_call, "## Evidence\n| 0x800e6638 | ok |")))
        self.assertEqual(raw_a, raw_b)

    def test_pack_check_and_handover(self):
        args = argparse.Namespace(command="pack", shipped=True, id=None, output=None, game=None)
        folder = self.make(code='#include "local.h"\n' + CODE, **{"local.h": "/* local */\n"})
        modkit.run(args)
        path = mods.SHIPPED / "tiny.zip"
        first = path.read_bytes()
        with zipfile.ZipFile(io.BytesIO(first)) as archive:
            self.assertEqual(set(archive.namelist()), {"tiny/" + f for f in
                             ["mod.json", "mod.c", "mod.gcm", "README.md", "local.h"]})
            self.assertEqual(archive.read("tiny/mod.gcm"), (modkit.OUT / "tiny/mod.gcm").read_bytes())
        source = folder / "mod.c"
        source.write_bytes(source.read_bytes().replace(b"\n", b"\r\n"))
        args.command = "check"
        modkit.run(args)
        self.assertEqual(first, path.read_bytes())
        path.write_bytes(first[:-1])
        with self.assertRaisesRegex(ValueError, "out of date"):
            modkit.run(args)
        path.write_bytes(first)
        (mods.SHIPPED / "old.zip").write_bytes(first)
        with self.assertRaisesRegex(ValueError, "no source"):
            modkit.run(args)
        listing = self.root / "mods.txt"
        play.handover({"z": {"mod.gcm": b"z"}, "a": {"mod.gcm": b"a"}}, listing)
        self.assertEqual(listing.read_bytes(), "".join(
            f"{n} {hashlib.sha256(n.encode()).hexdigest()} {self.root / n / 'mod.gcm'}\n" for n in "az").encode())

    def test_references(self):
        self.assertEqual(inspect_game.address_of("ApplyGravity"), 0x800e6638)
        raw = struct.pack(">4I", 0x4bfffffd, 0x3c608041, 0x80639004, 0x806d95c4)
        self.assertEqual([target for _, target, _ in inspect_game.references(0x80004000, raw)],
                         [0x80003ffc, 0x80409004, 0x80409004])

    def test_lib(self):
        binary = self.root / ("lib-test.exe" if os.name == "nt" else "lib-test")
        subprocess.run([compiler(), "cc", "-Wall", "-Wextra", "-Werror", "-ffreestanding", "-fno-builtin",
                        "-Iinclude", "lib.c", "lib-test.c", "-o", binary], cwd=mods.HERE, check=True)
        subprocess.run([binary], check=True)


if __name__ == "__main__":
    unittest.main()
