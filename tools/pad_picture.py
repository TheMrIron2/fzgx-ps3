#!/usr/bin/env python3
"""The DualShock 3 picture behind the list of controls: from ps3/pad/ds3/ds3.svg to textures for ps3/pad/ds3.c.

Usage: python tools/pad_picture.py render <browser>
       python tools/pad_picture.py pack <out.bin> <pad.png> <lit.png>

render makes ps3/pad/ds3/pad.png and lit.png, which are in the repository, with a browser of the Chromium family.
pack is part of the build. Big-endian: for each picture a header of u16 x, y, width, height and u32 offset, format;
then the textures, each at 32 bytes. The first two are the pad, whole and at half size, in RGBA8; the others are what
lights up of it, those of PARTS, in IA8.
"""
import os
import struct
import subprocess
import sys
import tempfile
import zlib

WIDTH, HEIGHT = 896, 576
HERE = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "ps3", "pad", "ds3")
RGBA8, IA8 = 6, 3
SCALE = WIDTH / 167.48  # pixels in a millimetre
# The controls in the order of glyphs.h: where they are in the drawing, in millimetres.
PARTS = (
    (45, 6, 59, 20), (32, -7, 46, 7), (58, -7, 72, 7), (45, -20, 59, -6),  # cross, square, circle, triangle
    (39.5, -31.5, 70, -20), (-67, -41, -42.5, -31.4), (42.5, -41, 67, -31.4), (7.5, -4, 18.5, 3),  # R1, L2, R2, START
    (-39.5, 11, -15.5, 35), (15.5, 11, 39.5, 35), (-68.8, -16.8, -35.2, 16.8),  # the sticks, the d-pad
)
# The controls alone, light grey where they are dark, for the game's blinking colour.
LIT = """<style>#body, #front, #l1 { display: none } .control { filter: url(#lit) }
#l2, #r2 { clip-path: url(#above) }</style><clipPath id="above"><rect x="-84" y="-42" width="168" height="10.6"/></clipPath>
<filter id="lit" color-interpolation-filters="sRGB"><feColorMatrix values="%s 0 0 0 1 0"/></filter>""" % (
    ".8 .8 .8 0 .04 " * 3)


def render(browser):
    svg = open(os.path.join(HERE, "ds3.svg"), encoding="utf-8").read()
    for name, extra in (("pad", ""), ("lit", LIT)):
        with tempfile.TemporaryDirectory() as folder:
            page = os.path.join(folder, "page.html")
            with open(page, "w", encoding="utf-8") as f:
                f.write("<!DOCTYPE html><style>body { margin: 0 } svg { display: block }</style>"
                        + svg.replace("</defs>", "</defs>" + extra, 1))
            subprocess.run([browser, "--headless", "--disable-gpu", "--hide-scrollbars", "--force-device-scale-factor=1",
                            "--default-background-color=00000000", "--user-data-dir=" + os.path.join(folder, "profile"),
                            "--window-size=%d,%d" % (WIDTH, HEIGHT), "--screenshot=" + os.path.join(HERE, name + ".png"),
                            "file:///" + page.replace("\\", "/")], check=True, stderr=subprocess.DEVNULL)


def read_png(path):
    """The rows of an RGBA picture, 4 bytes a pixel."""
    data = open(path, "rb").read()
    at, idat = 8, b""
    while at < len(data):
        n, kind = struct.unpack_from(">I4s", data, at)
        if kind == b"IHDR":
            assert struct.unpack_from(">IIBBBBB", data, at + 8) == (WIDTH, HEIGHT, 8, 6, 0, 0, 0), path
        elif kind == b"IDAT":
            idat += data[at + 8:at + 8 + n]
        at += n + 12
    raw, rows, stride = zlib.decompress(idat), [], WIDTH * 4
    last = bytearray(stride)
    for y in range(HEIGHT):
        kind = raw[y * (stride + 1)]
        line = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for i in range(stride) if kind else ():
            a, b, c = (line[i - 4], last[i], last[i - 4]) if i >= 4 else (0, last[i], 0)
            if kind == 4:
                p = a + b - c
                near = min((abs(p - a), 0, a), (abs(p - b), 1, b), (abs(p - c), 2, c))[2]
            else:
                near = (0, a, b, (a + b) // 2)[kind]
            line[i] = (line[i] + near) & 255
        rows.append(line)
        last = line
    return rows


def halved(rows):
    out = []
    for y in range(0, len(rows), 2):
        up, down, line = rows[y], rows[y + 1], bytearray()
        for i in range(0, len(up), 8):
            four = (up[i:i + 4], up[i + 4:i + 8], down[i:i + 4], down[i + 4:i + 8])
            a = sum(p[3] for p in four)
            line += bytes([(sum(p[k] * p[3] for p in four) + a // 2) // a if a else 0 for k in range(3)] + [(a + 2) // 4])
        out.append(line)
    return out


def texture(rows, form):
    """Blocks of 4x4 pixels: RGBA8 has first their alpha and red, then their green and blue; IA8 alpha and grey."""
    out = bytearray()
    for ty in range(0, len(rows), 4):
        for tx in range(0, len(rows[0]), 16):
            block = [rows[ty + y][tx + x:tx + x + 4] for y in range(4) for x in range(0, 16, 4)]
            out += b"".join(bytes((p[3], p[0])) for p in block)
            if form == RGBA8:
                out += b"".join(bytes(p[1:3]) for p in block)
    return out


def pack(out, pad, lit):
    pad, lit = read_png(pad), read_png(lit)
    pictures = [(0, 0, pad, RGBA8), (0, 0, halved(pad), RGBA8)]
    for x0, y0, x1, y1 in PARTS:
        # On whole blocks.
        x0, y0 = (int((v + half) * SCALE) & ~3 for v, half in ((x0, 83.74), (y0, 41.5)))
        x1, y1 = (int((v + half) * SCALE + 3) & ~3 for v, half in ((x1, 83.74), (y1, 41.5)))
        pictures.append((x0, y0, [line[x0 * 4:x1 * 4] for line in lit[y0:y1]], IA8))
    at, head, body = (len(pictures) * 16 + 31) & ~31, bytearray(), bytearray()
    for x, y, rows, form in pictures:
        head += struct.pack(">HHHHII", x, y, len(rows[0]) // 4, len(rows), at + len(body), form)
        body += texture(rows, form)
        body += bytes(-len(body) & 31)
    with open(out, "wb") as f:
        f.write(head.ljust(at, b"\0") + body)


if __name__ == "__main__":
    {"render": render, "pack": pack}[sys.argv[1]](*sys.argv[2:])
