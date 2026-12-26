#!/usr/bin/env python3
"""Regenerate Podrace's GameCube runtime with python -m pip install ziglang==0.14.1."""
import argparse
from pathlib import Path
import subprocess
import sys
import tempfile

here = Path(__file__).resolve().parent
target = here.parents[2] / "Data/Sys/Orca/Mods/GL5E4F/runtime.bin"
zig = [sys.executable, "-m", "ziglang"]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--check", action="store_true")
args = parser.parse_args()
if subprocess.check_output(zig + ["version"]).strip() != b"0.14.1":
    sys.exit("Install ziglang==0.14.1")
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
