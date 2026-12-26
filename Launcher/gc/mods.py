# SPDX-License-Identifier: GPL-2.0-or-later
"""Check a mod folder, build its PowerPC code and pack it for the launcher."""
import io
import json
import os
import re
import subprocess
import tempfile
import zipfile
from pathlib import Path

import image
from compiler import compiler
from game import function

HERE = Path(__file__).resolve().parent
MODS = HERE / "mods"
SHIPPED = HERE.parents[1] / "Data/Sys/Orca/Mods/GL5E4F"
TEXT = {"name": 40, "author": 60, "version": 12, "about": 200}
HEADERS = {"mod.h", "stdint.h", "stddef.h", "stdio.h", "string.h", "stdarg.h"}
ADDRESS = re.compile(r"\b(0x[0-9a-f]+|[1-9][0-9]{9})[ul]*\b", re.IGNORECASE)


def check_id(name):
    if len(name) > 40 or not re.fullmatch(r"[a-z0-9]+(-[a-z0-9]+)*", name):
        raise ValueError("a mod's id is up to 40 lowercase letters, digits and hyphens, as in moon-gravity")
    if re.fullmatch(r"con|prn|aux|nul|(com|lpt)[0-9]", name):
        raise ValueError(f"Windows can't have a folder called {name}")


def manifest(raw):
    try:
        fields = json.loads(raw)
    except ValueError as error:
        raise ValueError(f"mod.json: {error}") from error
    if not isinstance(fields, dict) or set(fields) != {*TEXT, "changes_game"}:
        raise ValueError(f"mod.json needs exactly these fields: {', '.join(TEXT)}, changes_game")
    for key, limit in TEXT.items():
        value = fields[key]
        if not isinstance(value, str) or not value or value != value.strip() or len(value) > limit:
            raise ValueError(f'"{key}" in mod.json needs 1 to {limit} characters without spaces at either end')
        if not value.isprintable() or '"' in value or "\\" in value:
            raise ValueError(f'"{key}" in mod.json can\'t have quotes, backslashes or line breaks')
    if not re.fullmatch(r"[0-9]+(\.[0-9]+){1,2}", fields["version"]):
        raise ValueError('"version" in mod.json must be like 1.0 or 1.0.2')
    if not isinstance(fields["changes_game"], bool):
        raise ValueError('"changes_game" in mod.json must be true or false')  # noqa: TRY004


def source(name, code, headers, explained):
    # Follow C's line splicing and skip comments, keeping quoted header names intact.
    code = re.sub(r"\\[ \t]*\n", "", code)
    code = re.sub(r"""//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\])*"|'(?:\\.|[^'\\])*'""",
                  lambda m: " " if m[0].startswith("/") else m[0], code, flags=re.DOTALL)
    for line in code.splitlines():
        directive = re.match(r"\s*(?:#|%:)\s*(include\w*|import|embed)\b(.*)", line)
        if directive:
            header = re.fullmatch(r'\s*[<"]([\w.-]+)[>"]\s*', directive[2])
            if directive[1] != "include" or not header or header[1] not in headers:
                raise ValueError(f"{name}: include only mod.h, the kit's C headers and .h files in this folder")
    if re.search(r"\b(?:__has_include\w*|__has_embed|asm|__asm__?|__DATE__|__TIME__|__TIMESTAMP__)\b|\?\?=", code):
        raise ValueError(f"{name}: use plain C without assembly, header probes, dates or times")
    missing = [f"{a:#x}" for a in sorted({int(a, 0) for a in ADDRESS.findall(code)} - explained)
               if 0x80000000 <= a < 0x81800000]
    if missing:
        raise ValueError(f"README.md's Evidence table doesn't explain {', '.join(missing)}")


def read(folder):
    check_id(folder.name)
    if folder.is_symlink():
        raise ValueError("a mod folder can't be a symbolic link")
    files = {}
    for file in sorted(folder.iterdir()):
        if (file.is_symlink() or not file.is_file() or
                file.name not in ("mod.json", "mod.c", "README.md") and
                (not re.fullmatch(r"[a-zA-Z0-9_-]+[.\w-]*\.h", file.name, re.ASCII)
                 or file.name.lower() in HEADERS)):
            raise ValueError(f"{file.name} can't be in a mod. Keep only mod.json, README.md, mod.c and local .h files.")
        if file.name.lower() in {n.lower() for n in files}:
            raise ValueError("header names must differ even on Windows")
        files[file.name] = file.read_text(encoding="utf-8").encode()
    for name in ("mod.json", "mod.c", "README.md"):
        if name not in files:
            raise ValueError(f"{name} is missing")
    if len(files["mod.json"]) > 64 << 10:
        raise ValueError("mod.json exceeds the launcher's 64 KiB limit")
    manifest(files["mod.json"])
    evidence = re.search(r"^##+\s+Evidence\s*$(.*?)(?=^##? |\Z)", files["README.md"].decode(),
                         re.MULTILINE | re.IGNORECASE | re.DOTALL)
    rows = (line for line in evidence[1].splitlines() if "|" in line) if evidence else ()
    explained = {int(a, 0) for line in rows for a in ADDRESS.findall(line)}
    headers = HEADERS | {name for name in files if name.endswith(".h")}
    for name, data in files.items():
        if name.endswith((".c", ".h")):
            source(name, data.decode(), headers, explained)
    return files


def check_calls(ir):
    # At this point clang has resolved macros, constants and casts. Besides direct
    # calls, accept only known game functions, MOD_ORIGINAL and mod_api callbacks.
    slots = set(re.findall(r'^(@[\w.]+) = .*section "\.modptr"', ir, re.MULTILINE))
    allowed = set()
    api = set()
    for line in ir.splitlines():
        if line.startswith("define "):
            allowed.clear()
            api.clear()
        load = re.match(r"  (%\w+) = load ptr, ptr ([@%][\w.]+),", line)
        if load:
            if load[2] == "@mod_api":
                api.add(load[1])
            elif load[2] in slots or load[2] in api:
                allowed.add(load[1])
        field = re.match(r"  (%\w+) = getelementptr .*ptr (%\w+), i32 (4|8|12|16|20)\b", line)
        if field and field[2] in api:
            api.add(field[1])
        if " call " not in line:
            continue
        absolute = re.search(r"inttoptr \(i32 (-?\d+) to ptr\)\(", line)
        if absolute:
            function(int(absolute[1]) & 0xffffffff)
        indirect = re.search(r" (%\w+)\(", line)
        if indirect and indirect[1] not in allowed:
            raise ValueError("call a known function with MOD_GAME, or the wrapped one with MOD_ORIGINAL")


def compile_mod(files, game=None):
    zig = compiler()
    flags = ["cc", "-target", "powerpc-freestanding-none", "-Oz", "-g0", "-ffreestanding", "-fno-builtin",
             "-fno-stack-protector", "-fno-sanitize=all", "-fno-pic", "-ffunction-sections", "-fdata-sections",
             "-fno-common", "-fno-ident", "-fno-asynchronous-unwind-tables"]
    c = [*flags, "-std=c11", "-Wall", "-Wextra", "-Werror", "-Wdate-time", "-fno-trigraphs", "-I."]
    with tempfile.TemporaryDirectory() as tmp:
        out = Path(tmp)
        for name, data in files.items():
            (out / name).write_bytes(data)
        for file in [HERE / "mod.h", HERE / "lib.c", HERE / "mod.ld", *(HERE / "include").glob("*.h")]:
            (out / file.name).write_bytes(file.read_bytes())

        def run(*args):
            env = {k: v for k, v in os.environ.items() if k not in ("CPATH", "C_INCLUDE_PATH")}
            subprocess.run([zig, *args], cwd=out, env=env, check=True)

        run(*c, "-S", "-emit-llvm", "mod.c", "-o", "mod.ll")
        check_calls((out / "mod.ll").read_text(encoding="utf-8"))
        run(*flags, "-c", "mod.ll", "-o", "mod.o")
        image.check_object(out / "mod.o")
        run(*c, "-c", "lib.c", "-o", "lib.o")
        run("ld.lld", "-m", "elf32ppc", "-T", "mod.ld", "--emit-relocs", "--gc-sections", "-e", "mod",
            "-o", "mod.elf", "mod.o", "lib.o")
        return image.build(out / "mod.elf", game)


def pack(name, files):
    out = io.BytesIO()
    with zipfile.ZipFile(out, "w") as archive:
        for path, data in sorted(files.items()):
            entry = zipfile.ZipInfo(f"{name}/{path}")
            entry.create_system = 3
            entry.external_attr = 0o100644 << 16
            archive.writestr(entry, data)
    if out.tell() > 32 << 20 or len(files) > 10000:
        raise ValueError("the launcher takes up to 32 MiB and 10000 files in a zip")
    return out.getvalue()
