#!/usr/bin/env python3
"""Merge Dolphin/Podrace shader UID caches into one deduplicated file.

Handles both kinds the game writes to User/Cache:
  <GameID>.uidcache          GX pipelines: u32 magic "PUID", u32 version, then fixed-size records
  <GameID>.efbcopy.uidcache  EFB copies:   u32 magic "ECPY", u32 version, u32 record size, records

Records keep first-seen order, so merging runners' caches into the shipped seed
(Data/Sys/Orca/ShaderUIDs) only appends what the seed is missing:

  Tools/podrace/merge-uidcache.py -o Data/Sys/Orca/ShaderUIDs/GL5E4F.uidcache \\
      Data/Sys/Orca/ShaderUIDs/GL5E4F.uidcache runner1/GL5E4F.uidcache runner2/GL5E4F.uidcache
"""
import argparse
import struct
import sys

PUID = 0x44495550
ECPY = 0x59504345
# sizeof(SerializedGXPipelineUid) at GX_PIPELINE_UID_VERSION 9.
GX_RECORD_SIZE = {9: 566}


def read(path):
    data = open(path, "rb").read()
    if len(data) < 8:
        sys.exit(f"{path}: too short")
    magic, version = struct.unpack_from("<II", data)
    if magic == PUID:
        size = GX_RECORD_SIZE.get(version)
        if size is None:
            sys.exit(f"{path}: unknown pipeline UID version {version}")
        header = data[:8]
    elif magic == ECPY:
        if len(data) < 12:
            sys.exit(f"{path}: too short")
        size = struct.unpack_from("<I", data, 8)[0]
        header = data[:12]
    else:
        sys.exit(f"{path}: not a UID cache (magic {magic:#x})")
    body = data[len(header):]
    whole = len(body) - len(body) % size
    if whole != len(body):
        print(f"{path}: dropping a torn {len(body) - whole}-byte tail", file=sys.stderr)
    return header, [body[i : i + size] for i in range(0, whole, size)]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("-o", "--output", required=True)
    ap.add_argument("inputs", nargs="+")
    args = ap.parse_args()

    header = None
    seen = set()
    records = []
    for path in args.inputs:
        h, recs = read(path)
        if header is None:
            header = h
        elif h != header:
            sys.exit(f"{path}: header differs from {args.inputs[0]} (other kind or version)")
        new = 0
        for r in recs:
            if r not in seen:
                seen.add(r)
                records.append(r)
                new += 1
        print(f"{path}: {len(recs)} records, {new} new")

    with open(args.output, "wb") as f:
        f.write(header)
        f.writelines(records)
    print(f"{args.output}: {len(records)} records")


if __name__ == "__main__":
    main()
