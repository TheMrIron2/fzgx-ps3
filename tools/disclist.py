#!/usr/bin/env python3
"""List files of a GameCube disc image as "path size crc32" lines, for ps3/tests/dvd_test.c.

Usage: python tools/disclist.py <image.iso> [--mb N]

--mb N takes an even sample of the files, about N MB in all. The output names files of the game: do not commit it.
"""
import argparse
import struct
import zlib

ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
ap.add_argument("image")
ap.add_argument("--mb", type=int)
args = ap.parse_args()

with open(args.image, "rb") as f:
    f.seek(0x424)
    fst_at, fst_size = struct.unpack(">II", f.read(8))
    f.seek(fst_at)
    fst = f.read(fst_size)
    count = struct.unpack_from(">I", fst, 8)[0]
    files, dirs = [], [("", count)]
    for i in range(1, count):
        while i >= dirs[-1][1]:
            dirs.pop()
        kind_name, a, b = struct.unpack_from(">III", fst, i * 12)
        at = count * 12 + (kind_name & 0xFFFFFF)
        path = dirs[-1][0] + "/" + fst[at:fst.index(b"\0", at)].decode("shift-jis")
        if kind_name >> 24:
            dirs.append((path, b))
        else:
            files.append((path, a, b))
    if args.mb:
        files.sort(key=lambda x: x[2])
        step = max(1, sum(x[2] for x in files) // (args.mb << 20))
        files = files[::step]
    for path, at, size in files:
        f.seek(at)
        if " " not in path:
            print(path, size, f"{zlib.crc32(f.read(size)):08x}")
