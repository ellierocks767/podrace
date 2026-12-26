# SPDX-License-Identifier: GPL-2.0-or-later
"""The same PowerPC compiler and linker on every host."""
import hashlib
import platform
import shutil
import tempfile
import urllib.request
import zipfile
from pathlib import Path

VERSION = "0.14.1"
WHEELS = {
    ("Linux", "x86_64"): (
        ("9d/ef/494f128ea7ec3345850bbd75d2cb7b987006fb5601c37543e8fa83e5e3d4/"
         "ziglang-0.14.1-py3-none-manylinux_2_12_x86_64.manylinux2010_x86_64.musllinux_1_1_x86_64.whl"),
        "6eb9d4d759b292c83810dbee2e9e8e3fbfbf01d864e6e9811bae711fd74e1c2f"),
    ("Linux", "arm64"): (
        ("94/84/2ca431d4f7984a260b5115a5ab130c1459d0b0ed08c5ae7d4093e52cb4a3/"
         "ziglang-0.14.1-py3-none-manylinux_2_17_aarch64.manylinux2014_aarch64.musllinux_1_1_aarch64.whl"),
        "7994b27f3cbfcedea43f9b7552e38b45857bdf0e9a45065474092dd74e7048cf"),
    ("Darwin", "arm64"): (
        ("16/a8/6989b2d0f61f6b33ec7f711b48089fc9d1a53787ce657e81b0b941d22f59/"
         "ziglang-0.14.1-py3-none-macosx_12_0_arm64.whl"),
        "eae7d46746b8e80a4d1a8369b09f7a6aace973ee39207b1b63cfb6bb086e84dc"),
    ("Darwin", "x86_64"): (
        ("fa/15/ff2df54335b247df74776a65904a704402904fd503fc185d386e0b03f27c/"
         "ziglang-0.14.1-py3-none-macosx_12_0_x86_64.whl"),
        "7b880229c41e822c0388318de89dffe034a146ce44a7342b7e74b167329a67b9"),
    ("Windows", "x86_64"): (
        ("9d/53/b15661c6f4442c0e1ec1223c17f7a47e5cc108cb171bbdadbc675479582d/"
         "ziglang-0.14.1-py3-none-win_amd64.whl"),
        "e4f7e089a44d5ce34181853a90cdb8456e63c6640f5d44b844a117055326c375"),
    ("Windows", "arm64"): (
        ("83/55/ba6235dfcaf5c64524615786031b69af2323ac55242433fc01089badf7bf/"
         "ziglang-0.14.1-py3-none-win_arm64.whl"),
        "f9e13d3e3778a850acf20115b0193a9ae0569c5ca2f71c8e690c4110746b6993"),
}


def compiler():
    system, machine = platform.system(), platform.machine().lower()
    arch = {"amd64": "x86_64", "aarch64": "arm64"}.get(machine, machine)
    if (system, arch) not in WHEELS:
        raise ValueError(f"No ziglang {VERSION} for {system} {arch}. Use x86-64 or ARM64.")
    package, digest = WHEELS[system, arch]
    target = Path(__file__).resolve().parents[1] / "target"
    directory = target / f"ziglang-{VERSION}-{system}-{arch}"
    binary = directory / ("zig.exe" if system == "Windows" else "zig")
    if not binary.exists():
        print(f"Downloading ziglang {VERSION} into {target} ...", flush=True)
        target.mkdir(exist_ok=True)
        with tempfile.TemporaryDirectory(dir=target) as tmp:
            wheel = Path(tmp) / "zig.whl"
            url = "https://files.pythonhosted.org/packages/" + package
            with urllib.request.urlopen(url, timeout=60) as src, wheel.open("wb") as out:
                shutil.copyfileobj(src, out)
            if hashlib.sha256(wheel.read_bytes()).hexdigest() != digest:
                raise ValueError("The downloaded compiler has the wrong SHA-256. Try again.")
            with zipfile.ZipFile(wheel) as archive:
                archive.extractall(tmp)
            zig = Path(tmp) / "ziglang"
            (zig / binary.name).chmod(0o755)
            try:
                zig.rename(directory)
            except OSError:
                if not binary.exists():  # Another build may have finished first.
                    raise
    return binary
