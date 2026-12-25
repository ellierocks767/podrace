#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Checks and builds the PC game's mods, for build.sh.

    mods.py check             the manifests and evidence of every mod
    mods.py build DIRECTORY   an object for each mod, and catalogue.c, which lists them
"""
import argparse
import hashlib
import json
import os
import re
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
COMPILER = "i686-w64-mingw32-clang"
FLAGS = ["-O2", "-Wall", "-Wextra", "-Werror", "-std=gnu11", "-fno-math-errno"]
# Longest text for each field the launcher shows.
TEXT = {"name": 40, "author": 60, "version": 12, "about": 200}
# The launcher finds the list in the DLL by this line. Keep it the same as in podrace/src/pc_mods.rs.
MARKER = "PODRACE-PC-MODS\n"

SECTIONS = re.compile(r"\.(text|rdata|modptr|debug|eh_frame|drectve|llvm|xdata|pdata)")
# What a mod may call besides mod.h: nothing that can differ between two PCs, or from one run to the next.
CALLS = {
    "memcpy", "memmove", "memset", "memcmp", "memchr", "strlen", "strcmp", "strncmp", "strcpy", "strncpy",
    "strcat", "strchr", "strrchr", "strstr", "snprintf", "__mingw_vsnprintf", "__mingw_snprintf",
    "_vsnprintf", "vsnprintf", "__chkstk_ms", "_alloca", "__divdi3", "__moddi3", "__udivdi3", "__umoddi3",
}
ADDRESS = re.compile(r"\b0x([0-9a-f]{6,7})\b", re.I)
IMAGE = range(0x401000, 0x33B2000)


class Wrong(Exception):
    pass


def folders():
    """The mods that ship, and any folders of mods named in PODRACE_PC_MOD_FOLDERS."""
    roots = [HERE / "mods"]
    roots += [Path(p).resolve() for p in os.environ.get("PODRACE_PC_MOD_FOLDERS", "").split(os.pathsep) if p]
    return [f for root in roots for f in sorted(root.iterdir()) if f.is_dir() and not f.name.startswith((".", "_"))]


def read(folder):
    """The manifest, checked, with the mod's id and hash."""
    if not re.fullmatch(r"[a-z0-9]+(-[a-z0-9]+)*", folder.name) or len(folder.name) > 40:
        raise Wrong("a mod's folder has a short name of lowercase letters, digits and hyphens")
    for name in ("mod.json", "mod.c", "README.md"):
        if not (folder / name).is_file():
            raise Wrong(f"{name} is missing")
    try:
        manifest = json.loads((folder / "mod.json").read_text(encoding="utf-8"))
    except ValueError as error:
        raise Wrong(f"mod.json: {error}") from error
    if not isinstance(manifest, dict) or set(manifest) != {*TEXT, "changes_game"}:
        raise Wrong(f"mod.json needs exactly these: {', '.join([*TEXT, 'changes_game'])}")
    for field, longest in TEXT.items():
        value = manifest[field]
        if not isinstance(value, str) or not value.strip() or value != value.strip():
            raise Wrong(f'"{field}" in mod.json must be text')
        if len(value) > longest:
            raise Wrong(f'"{field}" in mod.json is longer than {longest} characters')
        if not value.isprintable() or '"' in value or "\\" in value:
            raise Wrong(f'"{field}" in mod.json can\'t have quotes, backslashes or line breaks')
    if not re.fullmatch(r"\d+(\.\d+){1,2}", manifest["version"]):
        raise Wrong('"version" in mod.json must be like 1.0 or 1.0.2')
    if not isinstance(manifest["changes_game"], bool):
        raise Wrong('"changes_game" in mod.json must be true or false')

    # The evidence: every place in the game that the code names is explained.
    explained = {int(a, 16) for a in ADDRESS.findall((folder / "README.md").read_text(encoding="utf-8"))}
    digest = hashlib.sha256()
    for file in sorted(p for p in folder.rglob("*") if p.is_file() and p.suffix != ".md"):
        data = file.read_bytes()
        name = file.relative_to(folder).as_posix().encode()
        digest.update(b"%d %d " % (len(name), len(data)) + name + data)
        if file.suffix in (".c", ".h"):
            code = re.sub(r"//[^\n]*|/\*.*?\*/", "", data.decode("utf-8"), flags=re.S)
            for address in sorted({int(a, 16) for a in ADDRESS.findall(code)} - explained):
                if address in IMAGE:
                    raise Wrong(f"README.md doesn't say what {address:#x} is")
    return {"id": folder.name, **manifest, "hash": digest.hexdigest()[:16]}


def tool(name, *arguments):
    return subprocess.run([name, *map(str, arguments)], check=True, stdout=subprocess.PIPE, text=True).stdout


def compile_mod(folder, out):
    symbol = "mod_" + folder.name.replace("-", "_")
    obj = out / f"{symbol}.o"
    result = subprocess.run([COMPILER, *FLAGS, f"-Dmod={symbol}", "-I", str(HERE), "-c", str(folder / "mod.c"),
                             "-o", str(obj)], check=False)
    if result.returncode:
        raise Wrong("it doesn't compile")
    for line in tool("llvm-size", "-A", obj).splitlines():
        parts = line.split()
        if len(parts) == 3 and parts[0].startswith(".") and parts[1] != "0" and not SECTIONS.match(parts[0]):
            raise Wrong("it has a variable outside its memory: put it in the MOD_KEEP struct, or make it const "
                        f"({parts[0]} isn't empty)")
    for line in tool("llvm-nm", "--undefined-only", "--format=just-symbols", obj).split():
        name = line.removeprefix("_")
        if name not in CALLS and name not in ("mod_text", "mod_box", "mod_log"):
            raise Wrong(f"a mod can't use {name}")
    return symbol


def c_string(text):
    return '"' + text.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n") + '"'


def build(out):
    out.mkdir(parents=True, exist_ok=True)
    listed, entries, declared = [], [], []
    for folder, manifest in checked():
        try:
            symbol = compile_mod(folder, out)
        except Wrong as error:
            sys.exit(f"The mod {folder.name}: {error}")
        listed.append(manifest)
        declared.append(f"extern const Mod {symbol};\n")
        entries.append("    {&%s, %s, %s, %d},\n" % (symbol, c_string(manifest["id"]), c_string(manifest["name"]),
                                                    manifest["changes_game"]))
    (out / "catalogue.c").write_text(
        "// Written by mods.py.\n#include \"mods.h\"\n" + "".join(declared) +
        "const ModEntry mod_entries[] = {\n" + "".join(entries) + "    {0},\n};\n"
        "__attribute__((used)) const char mod_catalogue[] =\n    " + c_string(MARKER) + "\n    " +
        c_string(json.dumps(listed)) + ";\n", encoding="utf-8")


def checked():
    found, ids = [], set()
    for folder in folders():
        try:
            manifest = read(folder)
            if manifest["id"] in ids:
                raise Wrong("another mod has this name")
        except Wrong as error:
            sys.exit(f"The mod {folder.name}: {error}")
        ids.add(manifest["id"])
        found.append((folder, manifest))
    return found


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser("check")
    commands.add_parser("build").add_argument("directory", type=Path)
    args = parser.parse_args()
    if args.command == "build":
        build(args.directory)
    else:
        for _, manifest in checked():
            print(f"{manifest['id']} {manifest['version']} {manifest['hash']}")


if __name__ == "__main__":
    main()
