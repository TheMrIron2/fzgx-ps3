#!/usr/bin/env python3
"""Tables from the benchmark's lines in a console log (ps3/os/bench.h).

  python tools/bench.py build/logs/<log> [an older log to compare with]

Only the last run in each log counts. Times are milliseconds a picture; 60 pictures a second leave 16.7."""
import re
import sys

NAMES = {1: "Mute City: Twist Road", 3: "Mute City: Serial Gaps", 5: "Aeropolis: Multiplex", 7: "Port Town: Aero Dive",
         8: "Lightning: Loop Cross", 9: "Lightning: Half Pipe", 10: "Green Plant: Intersection",
         11: "Green Plant: Mobius Ring", 13: "Port Town: Long Pipe", 14: "Big Blue: Drift Highway",
         15: "Fire Field: Cylinder Knot", 16: "Casino Palace: Split Oval", 17: "Fire Field: Undulation",
         21: "Aeropolis: Dragon Slope", 24: "Cosmo Terminal: Trident", 25: "Sand Ocean: Lateral Shift",
         26: "Sand Ocean: Surface Slide", 27: "Big Blue: Ordeal", 28: "Phantom Road: Slim-line Slits",
         29: "Casino Palace: Double Branches"}
KINDS = {"whole": "whole", "main thread works": "main", "GP thread works": "GP", "GP waits for the RSX": "RSX"}


def read(path):
    runs = [{}]
    for line in open(path, encoding="utf-8", errors="replace"):
        if re.search(r"bench: \d+ courses", line):
            runs.append({})
        m = re.search(r"bench: course (\d+): (.*)", line)
        if m is None:
            continue
        c = runs[-1].setdefault(int(m.group(1)), {})
        text = m.group(2)
        if m2 := re.match(r"the first \d+ pictures took (\d+) ms", text):
            c["start"] = int(m2.group(1))
        elif m2 := re.match(r"(\d+) pictures in \d+ retraces, (\d+) late, slowest second ([\d.]+) fps from picture (\d+)",
                            text):
            c["pictures"], c["late"] = int(m2.group(1)), int(m2.group(2))
            c["slowest"], c["at"] = float(m2.group(3)), int(m2.group(4))
        elif m2 := re.match(r"(.*), us a picture: mean (\d+), median (\d+), 99% (\d+), most (\d+)", text):
            c[KINDS.get(m2.group(1), m2.group(1))] = [int(v) / 1000 for v in m2.groups()[1:]]
    runs = [r for r in runs if any("whole" in c for c in r.values())]
    return runs[-1] if runs else {}


def main():
    now = read(sys.argv[1])
    old = read(sys.argv[2]) if len(sys.argv) > 2 else {}
    print(f"{'course':34} {'slowest':>8} {'at':>5} {'late':>5} {'median':>7} {'99%':>6} {'most':>6}  "
          f"{'main':>6} {'99%':>6}  {'GP':>6} {'99%':>6}  {'RSX':>5}  {'start':>6}" + ("  median before" if old else ""))
    for n, c in now.items():
        if "whole" not in c:
            continue
        w, m, g, r = c["whole"], c["main"], c["GP"], c["RSX"]
        print(f"{n:3} {NAMES.get(n, ''):30} {c['slowest']:8.1f} {c['at']:5} {c['late']:5} {w[1]:7.2f} {w[2]:6.1f} "
              f"{w[3]:6.1f}  {m[1]:6.2f} {m[2]:6.1f}  {g[1]:6.2f} {g[2]:6.1f}  {r[1]:5.2f}  {c.get('start', 0):6}" +
              (f"  {old[n]['whole'][1]:7.2f}" if "whole" in old.get(n, {}) else ""))


main()
