#!/usr/bin/env python3
"""Pack button pictures as GameCube textures for ps3/pad/glyphs.c.

Usage: python tools/glyphs.py <out.bin> <picture.png>...

Each picture is a 128x128 PNG with a palette or in RGBA. It gets a dark backing, one of the game's units wide around it
and behind its clear symbol, as the game's own button characters have, and becomes a 64x64 RGBA8 texture with the levels
32x32 and 16x16 behind it.
"""
import struct
import sys
import zlib

SIZE = 128
CROP = 12      # of each side: the art keeps 16 pixels clear
EDGE = 4       # the backing's width, about one of the 24 units that a character of the game is wide
BACKING = (12, 12, 40)
LEVELS = (64, 32, 16)


def read_png(path):
    """Rows of (r, g, b, a)."""
    data = open(path, "rb").read()
    assert data[:8] == b"\x89PNG\r\n\x1a\n", path
    at, idat, palette, alpha = 8, b"", b"", b""
    while at < len(data):
        n, kind = struct.unpack_from(">I4s", data, at)
        body = data[at + 8:at + 8 + n]
        at += n + 12
        if kind == b"IHDR":
            w, h, depth, color, _, _, interlaced = struct.unpack(">IIBBBBB", body)
        elif kind == b"PLTE":
            palette = body
        elif kind == b"tRNS":
            alpha = body
        elif kind == b"IDAT":
            idat += body
    assert (w, h, interlaced) == (SIZE, SIZE, 0) and (color == 3 or (color, depth) == (6, 8)), path
    bpp = 4 if color == 6 else 1
    stride = w * 4 if color == 6 else (w * depth + 7) // 8
    raw, last, rows = zlib.decompress(idat), bytearray(stride), []
    for y in range(h):
        kind = raw[y * (stride + 1)]
        line = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for i in range(stride):
            a = line[i - bpp] if i >= bpp else 0
            b = last[i]
            c = last[i - bpp] if i >= bpp else 0
            if kind == 4:
                p = a + b - c
                near = min((abs(p - a), 0, a), (abs(p - b), 1, b), (abs(p - c), 2, c))[2]
            else:
                near = (0, a, b, (a + b) // 2)[kind]
            line[i] = (line[i] + near) & 255
        last = line
        if color == 6:
            rows.append([tuple(line[x * 4:x * 4 + 4]) for x in range(w)])
        else:
            index = [line[x * depth // 8] >> (8 - depth - x * depth % 8) & ((1 << depth) - 1) for x in range(w)]
            rows.append([tuple(palette[i * 3:i * 3 + 3]) + (alpha[i] if i < len(alpha) else 255,) for i in index])
    return rows


def backed(rows):
    """The picture over its backing, as rows of (r, g, b, a) with the colour already multiplied by a / 255."""
    disc = [(x, y) for y in range(-EDGE, EDGE + 1) for x in range(-EDGE, EDGE + 1) if x * x + y * y <= EDGE * EDGE + 1]
    cover = [[0] * SIZE for _ in range(SIZE)]
    for y in range(SIZE):
        for x in range(SIZE):
            a = rows[y][x][3]
            if a:
                for dx, dy in disc:
                    if 0 <= x + dx < SIZE and 0 <= y + dy < SIZE and cover[y + dy][x + dx] < a:
                        cover[y + dy][x + dx] = a
    # What the outside does not reach is behind the symbol.
    outside, todo = set(), [(0, 0)]
    while todo:
        x, y = todo.pop()
        if (x, y) not in outside and 0 <= x < SIZE and 0 <= y < SIZE and cover[y][x] < 255:
            outside.add((x, y))
            todo += [(x + 1, y), (x - 1, y), (x, y + 1), (x, y - 1)]
    out = []
    for y in range(SIZE):
        line = []
        for x in range(SIZE):
            r, g, b, a = rows[y][x]
            c = cover[y][x] if (x, y) in outside else 255
            line.append(tuple((v * a + k * (c - a)) / 255 for v, k in zip((r, g, b), BACKING)) + (c,))
        out.append(line)
    return out


def scaled(rows, size):
    """The cropped picture at size x size, each pixel the mean of what it covers."""
    step = (SIZE - 2 * CROP) / size

    def spans(n):
        lo, hi = CROP + n * step, CROP + (n + 1) * step
        return [(i, min(hi, i + 1) - max(lo, i)) for i in range(int(lo), min(SIZE, int(hi) + 1)) if min(hi, i + 1) > max(lo, i)]

    out = []
    for y in range(size):
        line = []
        for x in range(size):
            total = [0.0] * 4
            for j, wy in spans(y):
                for i, wx in spans(x):
                    for k in range(4):
                        total[k] += rows[j][i][k] * wx * wy
            a = total[3] / (step * step)
            rgb = [min(255, round(t / total[3] * 255)) for t in total[:3]] if total[3] else BACKING
            line.append((*rgb, min(255, round(a))))
        out.append(line)
    return out


def rgba8(rows):
    """GX_TF_RGBA8: blocks of 4x4 pixels, first their alpha and red, then their green and blue."""
    out = bytearray()
    for ty in range(0, len(rows), 4):
        for tx in range(0, len(rows), 4):
            block = [rows[ty + y][tx + x] for y in range(4) for x in range(4)]
            for r, _, _, a in block:
                out += bytes((a, r))
            for _, g, b, _ in block:
                out += bytes((g, b))
    return out


def main():
    out = bytearray()
    for path in sys.argv[2:]:
        rows = backed(read_png(path))
        for size in LEVELS:
            out += rgba8(scaled(rows, size))
    with open(sys.argv[1], "wb") as f:
        f.write(out)


if __name__ == "__main__":
    main()
