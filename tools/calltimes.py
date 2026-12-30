#!/usr/bin/env python3
"""The game's functions that made a picture late, as a tree.

  calltimes.py <log> <ppu-nm's output for the package's fzgx.elf> [least microseconds, 1000]

The package: make pkg BUILD=<a folder of its own> EXTRA_CFLAGS="-finstrument-functions -DCALL_TIMES=200 ..." (ps3/os/calltrace.c).
Each line: the time with the calls inside, the time without them, the name. Many short calls take longer than usual in such a build.
"""
import re
import sys


def main():
    names = {}
    for line in open(sys.argv[2], errors="replace"):
        w = line.split()
        if len(w) == 3:
            # A pointer is the function's descriptor; its code has the same name with a dot.
            if w[1] in "dD" or int(w[0], 16) not in names:
                names[int(w[0], 16)] = w[2]
    least = int(sys.argv[3]) if len(sys.argv) > 3 else 1000
    pictures = {}
    for line in open(sys.argv[1], errors="replace"):
        m = re.search(r"calls: (\d+) (\d+) ([0-9a-f]{8}) (\d+) (\d+)", line)
        if m:
            pictures.setdefault(int(m[1]), []).append((int(m[2]), names.get(int(m[3], 16), m[3]), int(m[4]), int(m[5])))
    for picture, calls in pictures.items():
        print(f"picture {picture}")
        # Inner calls are logged first; backwards, each comes after the one that holds it.
        base = min(c[0] for c in calls)
        lines = []
        for depth, name, us, own in reversed(calls):
            lines.append((depth - base, name, us, own))
        for depth, name, us, own in lines:
            if us >= least:
                print(f"{us:8} {own:8}  {'  ' * depth}{name}")


main()
