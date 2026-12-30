#!/usr/bin/env python3
"""The signs that say PlayStation where the game's say GameCube: drawn here, then textures for ps3/os/signs.c.

Usage: python tools/signs.py render <browser>
       python tools/signs.py pack <out.bin> <blue.png> <red.png> <strip.png> <label.png>

render makes ps3/os/signs/*.png, which are in the repository, with a browser of the Chromium family.
pack is part of the build. Big-endian: for each picture u16 width, height, levels, 0 and u32 offset, 0; then the textures,
in CMPR with all their levels, each at 32 bytes. They are larger than the game's own. The label is a byte of light a pixel.
"""
import os
import struct
import subprocess
import sys
import tempfile
import zlib

HERE = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "ps3", "os", "signs")
# The letters as lines on a grid 4 wide and 6 high.
LETTERS = {
    "P": "0,6 0,0 3,0 4,1 4,2.5 3,3.5 0,3.5", "L": "0,0 0,6 4,6", "A": "0,6 0,1 1,0 3,0 4,1 4,6 M 0,3.8 4,3.8",
    "Y": "0,0 0,2 1,3 3,3 4,2 4,0 M 2,3 2,6", "S": "4,0 1,0 0,1 0,2 1,3 3,3 4,4 4,5 3,6 0,6",
    "T": "0,0 4,0 M 2,0 2,6", "I": "2,0 2,6", "O": "1,0 3,0 4,1 4,5 3,6 1,6 0,5 0,1 Z", "N": "0,6 0,0 4,6 4,0",
    "3": "0,0 3,0 4,1 4,2 3,3 1,3 M 3,3 4,4 4,5 3,6 0,6",
}
NEON = """<g fill="none" stroke-linejoin="round" stroke-linecap="round">
<g filter="url(#glow)" stroke="%(glow)s" stroke-width="%(wide)s">%(shape)s</g>
<g stroke="%(edge)s" stroke-width="%(line)s">%(shape)s</g>
<g stroke="%(core)s" stroke-width="%(thin)s">%(shape)s</g></g>"""
# A tube along the outline of thick letters: a wide line with a narrower black one on it.
OUTLINE = """<g fill="none" stroke-linejoin="round" stroke-linecap="round">
<g filter="url(#glow)" stroke="%(glow)s" stroke-width="16">%(shape)s</g>
<g stroke="%(edge)s" stroke-width="13">%(shape)s</g><g stroke="%(core)s" stroke-width="10.5">%(shape)s</g>
<g stroke="%(edge)s" stroke-width="8">%(shape)s</g><g stroke="#000" stroke-width="6">%(shape)s</g></g>"""
BLUE = {"glow": "#0048ff", "edge": "#0a7cf0", "core": "#35c8ff"}
RED = {"glow": "#ff0a00", "edge": "#e01408", "core": "#ff6a50"}
# A P that stands on an S that lies.
MARK = """<path d="M 196,50 V 318 L 254,337 V 112 C 254,101 259,94 266,96 C 275,99 277,108 277,119 V 207
C 313,225 342,207 342,160 C 342,111 325,89 276,72 C 256,65 220,54 196,50 Z"/>
<path d="M 265,298 L 361,263 C 372,259 374,253 365,250 C 356,247 340,248 329,252 L 265,275 V 239
C 290,230 336,221 392,237 C 420,246 423,259 416,268 C 409,277 391,284 391,284 L 265,331 Z"/>
<path d="M 185,263 L 121,286 C 110,290 108,296 117,299 C 126,302 142,301 153,297 L 185,285 V 317
C 150,324 112,322 84,313 C 55,305 50,288 63,278 C 75,269 96,262 96,262 L 185,230 Z"/>"""


def write(text, x, y, width, height, gap):
    out = []
    for c in text:
        if c in LETTERS:
            at, points = "M", LETTERS[c].split()
            for p in points:
                if "," in p:
                    a, b = p.split(",")
                    at += " %.1f,%.1f" % (x + float(a) * width / 4, y + float(b) * height / 6)
                else:
                    at += " " + p
            out.append('<path d="%s"/>' % at)
        x += (width if c != " " else width * 0.5) + gap
    return "".join(out)


def sign(words):
    body = NEON % dict(BLUE, wide=9, line=5, thin=2.4, shape=MARK)
    body += OUTLINE % dict(words, shape=write("PLAYSTATION", 26, 384, 30, 36, 13))
    body += OUTLINE % dict(words, shape=write("3", 236, 446, 42, 46, 0))
    return """<svg xmlns="http://www.w3.org/2000/svg" width="512" height="512"><rect width="512" height="512"/>
<filter id="glow" x="-20%%" y="-20%%" width="140%%" height="140%%"><feGaussianBlur stdDeviation="6"/></filter>%s</svg>""" % body


STRIP = """<svg xmlns="http://www.w3.org/2000/svg" width="1024" height="128"><rect width="1024" height="128" fill="#183d5f"/>
<filter id="soft"><feGaussianBlur stdDeviation="3"/></filter>
<g font-family="Bahnschrift, 'DIN Alternate', sans-serif" font-weight="600" font-size="66" font-style="italic">
<text id="a" x="40" y="86" textLength="944" lengthAdjust="spacingAndGlyphs" fill="#082c52" stroke="#082c52" stroke-width="8"
filter="url(#soft)">f-zero grand prix PlayStation 3 version</text>
<text x="40" y="86" textLength="944" lengthAdjust="spacingAndGlyphs" fill="#ffffd5">f-zero grand prix PlayStation 3 version</text>
</g></svg>"""

# The small print of the interview's screens.
LABEL = """<svg xmlns="http://www.w3.org/2000/svg" width="320" height="16"><rect width="320" height="16"/>
<text x="16" y="11.5" textLength="288" lengthAdjust="spacingAndGlyphs" fill="#fff" font-size="13" font-weight="600"
font-family="Bahnschrift, 'DIN Alternate', sans-serif">grand prix PlayStation 3 version</text></svg>"""


def render(browser):
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as folder:
        for name, svg, w, h in (("blue", sign(BLUE), 512, 512), ("red", sign(RED), 512, 512), ("strip", STRIP, 1024, 128),
                                ("label", LABEL, 320, 16)):
            page = os.path.join(folder, name + ".html")
            with open(page, "w", encoding="utf-8") as f:
                f.write("<body style='margin:0'>" + svg)
            subprocess.run([browser, "--headless", "--disable-gpu", "--hide-scrollbars", "--force-device-scale-factor=1",
                            "--user-data-dir=" + os.path.join(folder, "profile"), "--window-size=%d,%d" % (w, h),
                            "--screenshot=" + os.path.join(HERE, name + ".png"), "file:///" + page.replace("\\", "/")],
                           check=True, stderr=subprocess.DEVNULL)


def read_png(path):
    """The width and the rows of an RGB or RGBA picture, as (r, g, b)."""
    data = open(path, "rb").read()
    at, idat = 8, b""
    while at < len(data):
        n, kind = struct.unpack_from(">I4s", data, at)
        if kind == b"IHDR":
            width, height, depth, colour, _, _, laced = struct.unpack_from(">IIBBBBB", data, at + 8)
            assert depth == 8 and colour in (2, 6) and not laced, path
            size = 3 if colour == 2 else 4
        elif kind == b"IDAT":
            idat += data[at + 8:at + 8 + n]
        at += n + 12
    raw, rows, stride = zlib.decompress(idat), [], width * size
    last = bytearray(stride)
    for y in range(height):
        kind = raw[y * (stride + 1)]
        line = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for i in range(stride) if kind else ():
            a, b, c = (line[i - size], last[i], last[i - size]) if i >= size else (0, last[i], 0)
            if kind == 4:
                p = a + b - c
                near = min((abs(p - a), 0, a), (abs(p - b), 1, b), (abs(p - c), 2, c))[2]
            else:
                near = (0, a, b, (a + b) // 2)[kind]
            line[i] = (line[i] + near) & 255
        rows.append([tuple(line[i:i + 3]) for i in range(0, stride, size)])
        last = line
    return rows


def halved(rows):
    """Half as large each way, down to one pixel."""
    down = rows[1::2] or rows
    return [[tuple((up[i][k] + up[j][k] + low[i][k] + low[j][k] + 2) // 4 for k in range(3))
             for i in range(0, max(1, len(up) - 1), 2) for j in (min(i + 1, len(up) - 1),)]
            for up, low in zip(rows[::2], down)]


def block(pixels, cache={}):
    """4 x 4 pixels between the two of them that are furthest apart in brightness."""
    key = tuple(pixels)
    if key not in cache:
        light = [r * 2 + g * 5 + b for r, g, b in pixels]
        ends = [pixels[light.index(max(light))], pixels[light.index(min(light))]]
        a, b = sorted((((r * 31 + 127) // 255) << 11 | ((g * 63 + 127) // 255) << 5 | (b * 31 + 127) // 255
                       for r, g, b in ends), reverse=True)
        bits = 0
        if a != b:
            p, q = ((v >> 11 << 3, (v >> 5 & 63) << 2, (v & 31) << 3) for v in (a, b))
            four = (p, q, tuple((2 * x + y) // 3 for x, y in zip(p, q)), tuple((x + 2 * y) // 3 for x, y in zip(p, q)))
            for c in pixels:
                bits = bits << 2 | min(range(4), key=lambda i: sum((x - y) ** 2 for x, y in zip(c, four[i])))
        cache[key] = struct.pack(">HHI", a, b, bits)
    return cache[key]


def texture(rows):
    out, height, width = bytearray(), len(rows), len(rows[0])
    for y in range(0, height, 8):
        for x in range(0, width, 8):
            for by, bx in ((0, 0), (0, 4), (4, 0), (4, 4)):
                out += block([rows[min(y + by + j, height - 1)][min(x + bx + i, width - 1)]
                              for j in range(4) for i in range(4)])
    return out


def pack(out, *names):
    at, head, body = (len(names) * 16 + 31) & ~31, bytearray(), bytearray()
    for name in names:
        rows = read_png(name)
        width, height = len(rows[0]), len(rows)
        levels = min(width, height).bit_length() if height > 16 else 0
        head += struct.pack(">HHHHII", width, height, levels, 0, at + len(body), 0)
        for _ in range(levels):
            body += texture(rows)
            rows = halved(rows)
        if levels == 0:
            body += bytes(g for row in rows for _, g, _ in row)
    with open(out, "wb") as f:
        f.write(head.ljust(at, b"\0") + body)


if __name__ == "__main__":
    {"render": render, "pack": pack}[sys.argv[1]](*sys.argv[2:])
