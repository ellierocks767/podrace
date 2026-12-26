#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Name and sum a YG_GUESTPROF file with a decompilation's symbols.txt.

Prints each function's share of emulated time, with (total) and without (self) what it calls.
--under NAME prints the tree below one function instead.
"""
import argparse
import bisect
import collections
import re

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("profile")
parser.add_argument("symbols")
parser.add_argument("--top", type=int, default=60)
parser.add_argument("--under", help="print the call tree below this function")
parser.add_argument("--min", type=float, default=0.5, help="smallest share in the tree, in percent")
args = parser.parse_args()

functions = []
for line in open(args.symbols):
    if match := re.match(r"(\S+) = \S+?:0x([0-9A-F]+);.*type:function(?:.*size:0x([0-9A-F]+))?", line):
        functions.append((int(match[2], 16), match[1], int(match[3] or "4", 16)))
functions.sort()
starts = [f[0] for f in functions]


def name(address):
    i = bisect.bisect_right(starts, address) - 1
    if i < 0 or address >= functions[i][0] + functions[i][2]:
        return None
    return functions[i][1]


own, total, tree = collections.Counter(), collections.Counter(), collections.Counter()
samples = 0
for line in open(args.profile):
    count, *stack = line.split()
    count = int(count)
    samples += count
    leaf, link, *frames = (int(a, 16) for a in stack)
    names = [name(leaf) or f"{leaf:08x}"]
    frames = [name(a) for a in frames]
    # The link register is the caller only in a leaf that made no call and saved nothing.
    if (caller := name(link)) and caller != names[0] and caller not in frames[:2]:
        names.append(caller)
    names += [f for f in frames if f]
    own[names[0]] += count
    for function in set(names):
        total[function] += count
    names.reverse()
    if args.under in names:
        path = names[names.index(args.under):]
        for depth in range(len(path)):
            tree[tuple(path[: depth + 1])] += count

print(f"{samples} samples")
if args.under:
    for path, count in sorted(tree.items()):
        if 100 * count / samples >= args.min:
            print(f"{100 * count / samples:6.2f}% {'  ' * (len(path) - 1)}{path[-1]}")
else:
    print("  total    self")
    for function, count in total.most_common(args.top):
        print(f"{100 * count / samples:6.2f}% {100 * own[function] / samples:6.2f}% {function}")
