#!/usr/bin/env python3
"""The DualShock 3 picture behind the list of controls: from the drawing in ps3/pad/ds3 to textures for ps3/pad/ds3.c.

Usage: python tools/pad_picture.py render <browser>
       python tools/pad_picture.py pack <out.bin> <pad.png> <lit.png>

render makes ps3/pad/ds3/pad.png and lit.png, which are in the repository, with a browser of the Chromium family.
pack is part of the build. Big-endian: for each picture a header of u16 x, y, width, height and u32 offset, format;
then the textures, each at 32 bytes. The first two are the pad, whole and at half size, in RGBA8; the others are what
lights up of it, those of PARTS, in IA8.
"""
import os
import re
import struct
import subprocess
import sys
import tempfile
import zlib

WIDTH, HEIGHT = 896, 576
HERE = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "ps3", "pad", "ds3")
RGBA8, IA8 = 6, 3
# The part of the drawing that is shown, in the units and from the origin of its layer.
LEFT, TOP, SCALE = 258.64, 466.79, HEIGHT / 158
# lit.png has L2 and R2 this much lower, apart from R1.
LOWER = 474 / SCALE
# The controls in the order of glyphs.h: where they are in the drawing.
PARTS = (
    (443.9, 538.2, 462.5, 556.8), (426.2, 520.5, 444.8, 539.1),  # cross, square
    (461.6, 520.5, 480.2, 539.1), (443.9, 502.8, 462.5, 521.4),  # circle, triangle
    (430.4, 476.2, 473.8, 505), (292.4, 467, 327.1, 484.4), (434.8, 467, 469.4, 484.4),  # R1, L2, R2
    (396.4, 529.2, 408, 538),  # START
    (329.2, 549.7, 363.1, 583.6), (399.3, 549.7, 433.2, 583.6), (290, 509.7, 329.2, 549),  # the sticks, the d-pad
)
SHOULDER = """M {0},483.74 L {1},483.74 L {2},472.6 C {3},468.6 {4},467.3 {5},467.3 C {6},467.3 {7},468.6 {8},472.6 Z"""
L2, R2 = (SHOULDER.format(*(x + v for v in (0, 33.15, 31.2, 30, 24.4, 16.57, 8.7, 3.1, 1.9))) for x in (293.16, 435.52))
STYLE = """#path3234 { d: path("%s") } #path3258 { d: path("%s") }
#text3336, #text3340 { display: none }""" % (L2, R2)
# The controls alone, in light grey for the game's blinking colour, without what is behind another part.
LIT = """#layer1 * { visibility: hidden }
#path3234, #path3258, #path3260, #path3210, #path3293, #rect3238, #g5204 path, #path3244, #path3246, #path3248, #path3250,
#path3307, #path3309, #path3311, #path3313, #rect3307 { visibility: visible }
#path3234, #path3258, #path3260, #path3210, #path3293, #rect3238 { fill: #cfcfcf !important; fill-opacity: 1 !important }
#g5204 path { fill: #dedede !important; stroke: #808080 !important }
#path3244, #path3246, #path3248, #path3250 { fill: #909090 !important; stroke: #606060 !important }
#rect3307, #path3309, #path3311, #path3313 { stroke: #ffffff !important; stroke-opacity: 1 !important }
#path3234, #path3258 { transform: translateY(%fpx); mask: url(#behind) } #path3260 { mask: url(#behind-disc) }""" % LOWER
MASKS = """<mask id="behind" maskUnits="userSpaceOnUse" x="250" y="460" width="260" height="180">
<rect x="250" y="460" width="260" height="180" fill="#fff"/>%s</mask>
<mask id="behind-disc" maskUnits="userSpaceOnUse" x="250" y="460" width="260" height="180">
<rect x="250" y="460" width="260" height="180" fill="#fff"/><circle cx="453.21" cy="529.76" r="38.41"/></mask>"""


def render(browser):
    svg = open(os.path.join(HERE, "playstation3-gamepad.svg"), encoding="utf-8").read()
    svg = svg[svg.index("<svg"):]
    head = svg.index(">")
    # L1 and R1, which hide the lower parts of L2 and R2.
    shapes = [re.search(r'<path[^>]*?\bd="([^"]*)"', next(p for p in re.findall(r"<path[^>]*>", svg) if 'id="%s"' % name
                                                           in p)).group(1) for name in ("path3229", "path3260")]
    masks = MASKS % "".join('<path d="%s" stroke="#000"/>' % d for d in shapes)
    tag = re.sub(r'\b(width|height)="[^"]*"', "", svg[:head]) + ' width="%d" height="%d" viewBox="%f %f %f %f"' % (
        WIDTH, HEIGHT, LEFT - 260.34243, TOP - 473.69226, WIDTH / SCALE, HEIGHT / SCALE)
    for name, style in (("pad", STYLE), ("lit", STYLE + LIT)):
        with tempfile.TemporaryDirectory() as folder:
            page = os.path.join(folder, "page.html")
            with open(page, "w", encoding="utf-8") as f:
                f.write("<!DOCTYPE html><meta charset=utf-8><style>body { margin: 0 } svg { display: block }\n%s</style>%s><defs>%s"
                        "</defs>%s" % (style, tag, masks, svg[head + 1:]))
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
    for i, box in enumerate(PARTS):
        # On whole blocks.
        x0, y0 = (max(0, int((v - o) * SCALE)) & ~3 for v, o in zip(box[:2], (LEFT, TOP)))
        x1, y1 = (int((v - o) * SCALE + 3) & ~3 for v, o in zip(box[2:], (LEFT, TOP)))
        lower = round(LOWER * SCALE) if i in (5, 6) else 0
        pictures.append((x0, y0, [line[x0 * 4:x1 * 4] for line in lit[y0 + lower:y1 + lower]], IA8))
    at, head, body = (len(pictures) * 16 + 31) & ~31, bytearray(), bytearray()
    for x, y, rows, form in pictures:
        head += struct.pack(">HHHHII", x, y, len(rows[0]) // 4, len(rows), at + len(body), form)
        body += texture(rows, form)
        body += bytes(-len(body) & 31)
    with open(out, "wb") as f:
        f.write(head.ljust(at, b"\0") + body)


if __name__ == "__main__":
    {"render": render, "pack": pack}[sys.argv[1]](*sys.argv[2:])
