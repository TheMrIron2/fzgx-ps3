#!/usr/bin/env python3
"""The profile that ps3/Makefile gives GCC (-fprofile-use): how often each branch of the game and the layer ran.

  profile.py add <profile.tar.xz> <folder>...
      adds up the .gcda files that runs of a game_host built with PROFILE_RECORD=1 left in each folder
      (FZGX_HOST_PROFILE, ps3/tests/profile.c), each run with the same weight, and writes them as one file.
  profile.py extract <profile.tar.xz> <folder> <folder that GCC runs in>
      writes them under the names that GCC 13 looks for.
"""
import io
import os
import struct
import sys
import tarfile

COUNTERS = 0x01A10000
WEIGHT = 10**12  # each run's counts add up to this


def read(path):
    """The words before the functions' records, and {(ident, line checksum, flow checksum): [counts]}."""
    data = open(path, "rb").read()
    w = struct.unpack(f">{len(data) // 4}I", data)
    functions, i, key = {}, 8, None
    while i < len(w) and w[i] != 0:
        n = w[i + 1] // 4
        body = w[i + 2:i + 2 + n]
        if w[i] == 0x01000000:
            key = body
        elif w[i] == COUNTERS:
            functions[key] = [body[k] | body[k + 1] << 32 for k in range(0, n, 2)]
        i += 2 + n
    return w[:8], functions


def add(out, folders):
    total = {}
    for folder in folders:
        files = {f: read(os.path.join(folder, f)) for f in sorted(os.listdir(folder)) if f.endswith(".gcda")}
        run = sum(sum(c) for _, fs in files.values() for c in fs.values())
        print(f"{folder}: {len(files)} files, {run} counts")
        for f, (head, functions) in files.items():
            old_head, old = total.setdefault(f.replace("#", "/"), (head, {}))
            if old_head[1] != head[1]:
                sys.exit(f"{folder}: {f} is of another GCC")
            for key, counts in functions.items():
                was = old.setdefault(key, [0] * len(counts))
                # A branch that ran at all keeps a count.
                old[key] = [a + (c and max(1, c * WEIGHT // run)) for a, c in zip(was, counts)]
    with tarfile.open(out, "w:xz", preset=9) as tar:
        for name, (head, functions) in sorted(total.items()):
            most = max((max(c, default=0) for c in functions.values()), default=0)
            words = [*head[:6], len(folders), min(most, 0xFFFFFFFF)]
            for key, counts in functions.items():
                words += [0x01000000, 12, *key, COUNTERS, 8 * len(counts)]
                for c in counts:
                    words += [c & 0xFFFFFFFF, c >> 32]
            data = struct.pack(f">{len(words) + 1}I", *words, 0)
            info = tarfile.TarInfo(name)
            info.size = len(data)
            tar.addfile(info, io.BytesIO(data))
    print(f"{out}: {len(total)} files, {os.path.getsize(out)} bytes")


if sys.argv[1:2] == ["add"] and len(sys.argv) > 3:
    add(sys.argv[2], sys.argv[3:])
elif sys.argv[1:2] == ["extract"] and len(sys.argv) == 5:
    with tarfile.open(sys.argv[2]) as tar:
        for info in tar:
            with open(os.path.join(sys.argv[3], f"{sys.argv[4]}/{info.name}".replace("/", "#")), "wb") as f:
                f.write(tar.extractfile(info).read())
else:
    sys.exit(__doc__)
