#!/usr/bin/env python3
"""Writes the licence texts the packages carry, into Launcher/licenses/.

  rust-crates.txt          every crate linked into podrace and podrace-server, on Linux and Windows
  emulator-libraries.txt   the libraries in Externals/ that the emulator links

Run it after changing Launcher/Cargo.lock or a library in Externals/, with the crates downloaded
(cargo fetch) and the submodules there (Tools/podrace/fetch-submodules.sh). --check only compares
the crate list with Cargo.lock, which needs no submodules.
"""

import json
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / "Launcher/licenses"
TARGETS = ("x86_64-unknown-linux-gnu", "x86_64-pc-windows-msvc")
NOTICE = re.compile(r"(?i)(un)?licen[sc]e|copying|notice|copyright|ofl|ufl")
# Built by neither package (Tools/podrace-package-linux.sh skips the same ones).
NOT_LINKED = {"Qt", "MoltenVK", "FFmpeg-bin", "discord-rpc", "gtest", "mGBA", "miniupnpc", "rcheevos",
              "libadrenotools", "OpenAL", "gettext", "libiconv"}
RULE = "=" * 80


def crates():
    """The crates linked into the two programs: {(name, version): package}."""
    found = {}
    for target in TARGETS:
        meta = json.loads(subprocess.run(
            ["cargo", "metadata", "--locked", "--format-version", "1", "--filter-platform", target,
             "--manifest-path", str(ROOT / "Launcher/Cargo.toml")],
            check=True, capture_output=True, encoding="utf-8").stdout)
        packages = {p["id"]: p for p in meta["packages"]}
        nodes = {n["id"]: n for n in meta["resolve"]["nodes"]}
        waiting, seen = list(meta["workspace_members"]), set()
        while waiting:
            id = waiting.pop()
            if id in seen:
                continue
            seen.add(id)
            waiting += [d["pkg"] for d in nodes[id]["deps"] if any(k["kind"] is None for k in d["dep_kinds"])]
        for id in seen - set(meta["workspace_members"]):
            found[packages[id]["name"], packages[id]["version"]] = packages[id]
    return dict(sorted(found.items()))


def heading(package):
    return f"{package['name']} {package['version']} ({package['license'] or 'see below'})"


def notices(folder, depth):
    files = [f for f in folder.rglob("*") if f.is_file() and len(f.relative_to(folder).parts) <= depth]
    return sorted(f for f in files if NOTICE.search(f.name) and f.suffix.lower() in ("", ".txt", ".md", ".mit"))


def text_of(file):
    return "\n".join(l.rstrip() for l in file.read_text(encoding="utf-8", errors="replace").splitlines()).strip()


def write(name, intro, entries):
    """Each distinct text once, after the names of everything it covers."""
    texts = {}
    for title, files in entries:
        for text in files:
            texts.setdefault(text, []).append(title)
    parts = [intro.strip()]
    for text, titles in texts.items():
        parts.append(f"{RULE}\n" + "\n".join(dict.fromkeys(titles)) + f"\n{RULE}\n\n{text}")
    OUT.mkdir(exist_ok=True)
    (OUT / name).write_text("\n\n".join(parts) + "\n", encoding="utf-8")
    print(f"{name}: {len(entries)} entries, {len(texts)} texts")


def rust(packages):
    apache = bsl = None
    for package in packages.values():
        for file in notices(Path(package["manifest_path"]).parent, 1):
            text = text_of(file)
            if not apache and "Apache License" in text and "APPENDIX" in text:
                apache = text
            if not bsl and text.startswith("Boost Software License"):
                bsl = text
    entries = []
    for package in packages.values():
        folder = Path(package["manifest_path"]).parent
        texts = [text_of(f) for f in notices(folder, 2 if package["name"] == "epaint_default_fonts" else 1)]
        if package["name"] == "epaint_default_fonts":
            # Its fonts' notices, one of them not named for a licence.
            texts.append(text_of(folder / "fonts/Hack-Regular.txt"))
            texts.append(apache)
        if not texts:
            # Published without the file: the text its Cargo.toml names.
            licence = package["license"] or ""
            texts = [apache] if "Apache-2.0" in licence else [bsl] if licence == "BSL-1.0" else []
        if not texts or None in texts:
            sys.exit(f"No licence text for {heading(package)}: add it by hand in {sys.argv[0]}.")
        entries.append((heading(package), texts))
    listing = "\n".join("  " + title for title, _ in entries)
    write("rust-crates.txt", f"""
Podrace's launcher (podrace) and room server (podrace-server) link these Rust crates. Their licence
texts follow. The source of each is at https://crates.io/crates/NAME/VERSION.

{listing}
""", entries)


def emulator():
    entries = []
    for folder in sorted((ROOT / "Externals").iterdir()):
        if not folder.is_dir() or folder.name in NOT_LINKED:
            continue
        files = [f for d in (folder, *sorted(p for p in folder.iterdir() if p.is_dir()))
                 for f in sorted(d.iterdir()) if f.is_file()
                 and re.match(r"(?i)(licen[sc]e|copying|copyright)(\W|$)", f.name)]
        if files:
            entries.append((folder.name, [text_of(f) for f in files]))
        else:
            print(f"no licence file in Externals/{folder.name}", file=sys.stderr)
    write("emulator-libraries.txt", """
Podrace's emulator (podrace-emu and podrace-dolphin) links these libraries. THIRD_PARTY.md, or
THIRD_PARTY/licenses.md on Linux, says where each comes from.
""", entries)


def main():
    packages = crates()
    if sys.argv[1:] == ["--check"]:
        have = (OUT / "rust-crates.txt").read_text(encoding="utf-8").split(RULE, 1)[0]
        listed = {line.strip() for line in have.splitlines() if line.startswith("  ")}
        wanted = {heading(p) for p in packages.values()}
        if listed != wanted:
            sys.exit("Launcher/licenses/rust-crates.txt doesn't match Launcher/Cargo.lock. Run "
                     "Tools/podrace/third-party-licenses.py.\n" + "\n".join(sorted(listed ^ wanted)))
        return
    rust(packages)
    emulator()


if __name__ == "__main__":
    main()
