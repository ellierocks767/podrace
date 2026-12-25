#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Checks and builds the PC game's mods, for build.sh.

    mods.py check             the manifests and evidence of every mod
    mods.py build DIRECTORY   an object for each mod, and catalogue.c, which lists them

modkit.py pack makes a mod into a file for the launcher's Mods page.

It takes the mods in mods/, and those in any folders of mods that PODRACE_PC_MOD_FOLDERS names.
"""
import argparse
import hashlib
import json
import os
import re
import subprocess
import sys
import tempfile
import zipfile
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
PODRACE = {"mod_text", "mod_text_width", "mod_box", "mod_drawn_at", "mod_player_name", "mod_log"}
# A replaced texture: the size and hash of the game's own, which "modkit.py textures" names.
TEXTURE = re.compile(r"[1-9]\d*x[1-9]\d*-[0-9a-f]{16}")
TEXTURES_MAX = 16 << 20
# The most that the launcher takes in one file: podrace/src/pc_mod_files.rs has these too.
PACKED_TEXTURES, PACKED_PIXELS = 4096, 64 << 20
ADDRESS = re.compile(r"\b0x([0-9a-f]{6,7})\b", re.I)
IMAGE = range(0x401000, 0x33B2000)


class Wrong(Exception):
    pass


def folders():
    """The mods that ship, and any folders of mods named in PODRACE_PC_MOD_FOLDERS."""
    roots = [HERE / "mods"]
    roots += [Path(p).resolve() for p in os.environ.get("PODRACE_PC_MOD_FOLDERS", "").split(os.pathsep) if p]
    return [f for root in roots for f in sorted(root.iterdir()) if f.is_dir() and not f.name.startswith((".", "_"))]


def read_png(file):
    """Checks a texture, which has to be one that the game's own Direct3D can load."""
    data = file.read_bytes()
    if not TEXTURE.fullmatch(file.stem) or file.suffix != ".png":
        raise Wrong(f"{file.name} isn't the name of one of the game's textures, as in 256x256-0123456789abcdef.png")
    if data[:16] != b"\x89PNG\r\n\x1a\n\0\0\0\rIHDR":
        raise Wrong(f"{file.name} isn't a PNG")
    width, height = int.from_bytes(data[16:20], "big"), int.from_bytes(data[20:24], "big")
    if any(n > 2048 or n < 1 or n & (n - 1) for n in (width, height)):
        raise Wrong(f"{file.name} is {width}x{height}: each side has to be 1, 2, 4 and so on up to 2048")
    if data[24] != 8:
        raise Wrong(f"{file.name} needs 8 bits for each colour")
    return len(data)


def textures(folder):
    return sorted((folder / "textures").glob("*"))


def read(folder):
    """The manifest, checked, with the mod's id and hash."""
    if not re.fullmatch(r"[a-z0-9]+(-[a-z0-9]+)*", folder.name) or len(folder.name) > 40:
        raise Wrong("a mod's folder has a short name of lowercase letters, digits and hyphens")
    if re.fullmatch(r"con|prn|aux|nul|(com|lpt)[0-9]", folder.name):
        raise Wrong(f"Windows can't have a file called {folder.name}, so the mod's folder needs another name")
    for name in ("mod.json", "README.md"):
        if not (folder / name).is_file():
            raise Wrong(f"{name} is missing")
    pictures = textures(folder)
    if not (folder / "mod.c").is_file() and not pictures:
        raise Wrong("it needs a mod.c, or pictures in textures/")
    for file in folder.rglob("*"):
        if file.is_file() and file not in pictures and file.suffix not in (".c", ".h", ".json", ".md"):
            raise Wrong(f"{file.relative_to(folder)} can't be in a mod")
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

    if manifest["changes_game"] and not (folder / "mod.c").is_file():
        raise Wrong('textures only change how the game looks, so "changes_game" in mod.json has to be false')

    # The evidence: every place in the game that the code names is explained, and every texture.
    readme = (folder / "README.md").read_text(encoding="utf-8")
    if sum(map(read_png, pictures)) > TEXTURES_MAX:
        raise Wrong(f"its textures are more than {TEXTURES_MAX >> 20} MB")
    for file in pictures:
        if file.stem not in readme:
            raise Wrong(f"README.md doesn't say what {file.stem} is and who made the new one")
    explained = {int(a, 16) for a in ADDRESS.findall(readme)}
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


def symbol_of(folder):
    return "mod_" + folder.name.replace("-", "_")


def compile_mod(folder, out):
    symbol = symbol_of(folder)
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
        if name not in CALLS and name not in PODRACE:
            raise Wrong(f"a mod can't use {name}")


def texture_list(folder):
    """The C for a mod's textures, or nothing."""
    symbol, pictures = symbol_of(folder), textures(folder)
    code = "".join(f"static const BYTE {symbol}_{i}[] = {{\n#embed {c_string(str(file))}\n}};\n"
                   for i, file in enumerate(pictures))
    rows = ""
    for i, file in enumerate(pictures):
        size, digest = file.stem.split("-")
        rows += "    {%s, {%s}, %s, %s_%d, sizeof(%s_%d)},\n" % (
            size.replace("x", ", "), ", ".join(f"0x{b:02x}" for b in bytes.fromhex(digest)), c_string(file.stem),
            symbol, i, symbol, i)
    return code + (f"static const ModTexture {symbol}_textures[] = {{\n{rows}}};\n" if rows else "")


def c_string(text):
    return '"' + text.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n") + '"'


def build(out):
    out.mkdir(parents=True, exist_ok=True)
    listed, entries, declared = [], [], []
    for folder, manifest in checked():
        symbol, pictures = symbol_of(folder), len(textures(folder))
        if (folder / "mod.c").is_file():
            try:
                compile_mod(folder, out)
            except Wrong as error:
                sys.exit(f"The mod {folder.name}: {error}")
            declared.append(f"extern const Mod {symbol};\n")
        else:
            declared.append(f"static const Mod {symbol} = {{.made_for = MOD_INTERFACE}};\n")
        declared.append(texture_list(folder))
        listed.append(manifest)
        entries.append("    {&%s, %s, %s, %d, %s, %d},\n" % (
            symbol, c_string(manifest["id"]), c_string(manifest["name"]), manifest["changes_game"],
            f"{symbol}_textures" if pictures else "0", pictures))
    (out / "catalogue.c").write_text(
        "// Written by mods.py.\n#include \"mods.h\"\n#pragma clang diagnostic ignored \"-Wc23-extensions\" // #embed\n" + "".join(declared) +
        "const ModEntry mod_entries[] = {\n" + "".join(entries) + "    {0},\n};\n"
        "__attribute__((used)) const char mod_catalogue[] =\n    " + c_string(MARKER) + "\n    " +
        c_string(json.dumps(listed)) + ";\n"
        "const ModCall mod_calls[] = {\n" + "".join(f"    {{{c_string(n)}, (void *){n}}},\n" for n in sorted(PODRACE)) +
        "    {0},\n};\n", encoding="utf-8")


# What a packed mod has besides its own code. added.c calls podrace_mod, which gets the functions of mod.h
# from the Podrace that is running, so that the file also works with later ones.
PACKED = """#include "mod.h"
%s
__declspec(dllexport) const Mod *podrace_mod(void *(*find)(const char *)) {
    (void)find;
%s    return &mod;
}
"""


def compiled(folder, out):
    """The mod's code as a DLL that Podrace can load."""
    compile_mod(folder, out)
    symbol = symbol_of(folder)
    obj, stub, dll = out / f"{symbol}.o", out / "packed.c", out / "mod.dll"
    used = {line.removeprefix("_") for line in tool("llvm-nm", "--undefined-only", "--format=just-symbols", obj).split()}
    calls = sorted(used & PODRACE)
    stub.write_text(PACKED % (
        "".join(f'void *at_{n} __asm__("at_{n}");\n'
                f'__asm__(".globl _{n}\\n_{n}: jmp *at_{n}");\n' for n in calls),
        "".join(f'    if (!(at_{n} = find("{n}")))\n        return 0;\n' for n in calls)), encoding="utf-8")
    tool(COMPILER, *FLAGS, f"-Dmod={symbol}", "-I", HERE, "-shared", "-s", "-Wl,--no-insert-timestamp", stub, obj,
         "-o", dll)
    return dll.read_bytes()


def pack(folder, file):
    """Writes the mod as one file that the launcher's Mods page takes. Returns its manifest."""
    manifest = read(folder)
    pictures = textures(folder)
    if len(pictures) > PACKED_TEXTURES:
        raise Wrong(f"a file can hold {PACKED_TEXTURES} textures, and it has {len(pictures)}")
    pixels = sum(int.from_bytes(size[:4], "big") * int.from_bytes(size[4:], "big")
                 for size in (p.read_bytes()[16:24] for p in pictures))
    if pixels > PACKED_PIXELS:
        raise Wrong(f"a file can hold {PACKED_PIXELS // 1_000_000} million pixels of textures, and it has "
                    f"{pixels / 1_000_000:.0f} million")
    contents = {p.relative_to(folder).as_posix(): p.read_bytes() for p in sorted(folder.rglob("*")) if p.is_file()}
    if "mod.c" in contents:
        with tempfile.TemporaryDirectory() as out:
            contents["mod.dll"] = compiled(folder, Path(out))
    with zipfile.ZipFile(file, "w", zipfile.ZIP_DEFLATED) as packed:
        for name, data in contents.items():
            packed.writestr(zipfile.ZipInfo(f"{folder.name}/{name}"), data, zipfile.ZIP_DEFLATED)
    return manifest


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
