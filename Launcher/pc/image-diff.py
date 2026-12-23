#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check what a desync repair relies on, with the images of two linked games.

PODRACE_PC_TEST_DUMP=N makes each game write image-F.bin for every Nth confirmed frame F. Given the
two folders and two frames of the same room, this does what repair.c does: it puts the words that
changed in the host's game since the first frame over the guest's image of that frame. Whatever then
differs from the guest's own image of the second frame would be wrong after a repair. In a pair with
--unlike, that includes numbers for drawing that follow each game's resolution, which are harmless.

  image-diff.py HOST_FOLDER GUEST_FOLDER BASE_FRAME FRAME [FRAME...]
"""

import struct
import sys
from pathlib import Path

PAGE = 4096
# As in repair.c: the debug console, and pieces of 2D drawing.
CONSOLE = range(0x79B170, 0x79B578)
PIECES = range(0x338CF60, 0x338F7A0)
EXE = range(0x400000, 0x33CC000)


class Image:
    def __init__(self, folder, frame):
        data = (Path(folder) / f"image-{frame}.bin").read_bytes()
        count, self.flag = struct.unpack_from("<Ii", data)
        self.places = list(struct.iter_unpack("<II", data[8 : 8 + 8 * count]))
        self.data = memoryview(data)[8 + 8 * count :]
        if len(self.data) != count * PAGE:
            raise SystemExit(f"image-{frame}.bin is incomplete")

    def page(self, i):
        return self.data[i * PAGE : (i + 1) * PAGE]

    def words(self, i):
        return struct.unpack("<1024I", self.page(i))


def moved(value, host, guest):
    """A host address inside a collision block, as the guest has it."""
    for (ours, size), (theirs, _) in zip(host.places, guest.places):
        if ours not in EXE and ours < 0x20000000 and ours <= value < ours + size:
            return theirs + value - ours
    return None


def compare(host_base, guest_base, host, guest):
    if not len(host_base.places) == len(guest_base.places) == len(host.places) == len(guest.places):
        raise SystemExit("The frames aren't from one room")
    changed = pages = moves = console = pieces = 0
    wrong = []
    for i, (start, _) in enumerate(host.places):
        same_host = host.page(i) == host_base.page(i)
        if same_host and guest.page(i) == guest_base.page(i):
            continue
        before, now = host_base.words(i), host.words(i)
        own, want = guest_base.words(i), guest.words(i)
        pages += not same_host
        for word in range(1024):
            address = start + word * 4
            new = now[word] != before[word]
            changed += new
            built = now[word] if new else own[word]
            if built == want[word]:
                continue
            if address in CONSOLE:
                console += 1
            elif new and moved(built, host, guest) == want[word]:
                moves += 1
            elif new and address in PIECES:
                pieces += 1
            else:
                wrong.append((address, built, want[word]))
    print(
        f"{changed} words in {pages} pages; {moves} collision addresses, {pieces} drawing objects and "
        f"{console} console words handled; {len(wrong)} wrong; flags {host.flag},{guest.flag}"
    )
    for address, built, want in wrong[:40]:
        print(f"  {address:08x} would be {built:08x}, is {want:08x}")
    return len(wrong)


def main(argv):
    if len(argv) < 5:
        raise SystemExit(__doc__)
    host_folder, guest_folder, base, *frames = argv[1:]
    host_base, guest_base = Image(host_folder, base), Image(guest_folder, base)
    total = 0
    for frame in frames:
        print(f"{base} to {frame}: ", end="")
        total += compare(host_base, guest_base, Image(host_folder, frame), Image(guest_folder, frame))
    return bool(total)


if __name__ == "__main__":
    sys.exit(main(sys.argv))
