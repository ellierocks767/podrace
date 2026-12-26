#!/usr/bin/env python3
"""Build Podrace's GameCube runtime with the same compiler as the mods, or --check the one in Data."""
import argparse
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from compiler import compiler  # noqa: E402

here = Path(__file__).resolve().parent
target = here.parents[2] / "Data/Sys/Orca/Mods/GL5E4F/runtime.bin"
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--check", action="store_true")
args = parser.parse_args()
zig = [compiler()]
with tempfile.TemporaryDirectory() as tmp:
    obj = Path(tmp) / "runtime.o"
    out = Path(tmp) / "runtime.bin"
    subprocess.run(zig + ["cc", "-target", "powerpc-freestanding-none", "-Oz", "-g0",
                          "-ffreestanding", "-fno-stack-protector", "-I../include",
                          "-c", "runtime.c", "-o", obj], cwd=here, check=True)
    subprocess.run(zig + ["ld.lld", "-m", "elf32ppc", "-T", "runtime.ld", "--oformat=binary",
                          obj, "-o", out], cwd=here, check=True)
    if args.check:
        if target.read_bytes() != out.read_bytes():
            sys.exit(f"Stale {target}")
    else:
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(out.read_bytes())
