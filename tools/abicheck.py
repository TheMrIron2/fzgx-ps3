#!/usr/bin/env python3
"""Find structures and variables that differ between files compiled with 4-byte and with 8-byte pointers or long.

The game's files have 4-byte pointers and long, the platform layer 4-byte pointers, and its *_cell.c files neither (see
ps3/Makefile). A structure or a variable that two kinds share must have one layout. This reads the debug information of
each object, and compares each definition from the port's headers, and each global variable, between the files.

Usage, from ps3/Makefile ("make abicheck"): abicheck.py <directory of objects compiled with -g> <readelf>
"""
import concurrent.futures
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DIE = re.compile(r" *<(\d+)><([0-9a-f]+)>: Abbrev Number: \d+ \(DW_TAG_(\w+)\)")
ATTR = re.compile(r" *<[0-9a-f]+> +DW_AT_(\w+) *: (?:\(indirect[^)]*\): )?(.*)")
KINDS = ("structure_type", "union_type")


def read(job):
    path, readelf = job
    text = subprocess.run([readelf, "-wi", path], capture_output=True, text=True, errors="replace").stdout
    dies, stack, cur = {}, [], None
    for line in text.split("\n"):
        m = DIE.match(line)
        if m:
            depth = int(m[1])
            cur = {"tag": m[3], "kids": [], "depth": depth}
            dies[m[2]] = cur
            del stack[depth:]
            if stack:
                stack[-1]["kids"].append(cur)
            stack.append(cur)
            continue
        m = ATTR.match(line)
        if m and cur is not None:
            cur[m[1]] = m[2].strip()

    def ref(die):
        return dies.get(die.get("type", "")[3:-1])

    def size(die):
        while die is not None:
            if die["tag"] == "array_type":
                n = 1
                for k in die["kids"]:
                    if "upper_bound" not in k and "count" not in k:
                        return None
                    n *= int(k["count"], 0) if "count" in k else int(k["upper_bound"], 0) + 1
                inner = size(ref(die))
                return None if inner is None else n * inner
            if "byte_size" in die:
                return int(die["byte_size"], 0)
            if die["tag"] == "pointer_type":
                return 8
            die = ref(die)
        return None

    names = {id(ref(d)): d["name"] for d in dies.values() if d["tag"] == "typedef" and ref(d) is not None and "name" in d}
    out = []
    for d in dies.values():
        if d["tag"] in KINDS and "byte_size" in d:
            name = d.get("name") or names.get(id(d))
            if name:
                members = tuple(k.get("name", "") for k in d["kids"] if k["tag"] == "member")
                offsets = tuple(int(k.get("data_member_location", "0").split()[0], 0) for k in d["kids"] if k["tag"] == "member")
                out.append((("struct", name, d.get("decl_line"), members), (int(d["byte_size"], 0), offsets)))
        elif d["tag"] == "variable" and "external" in d and "name" in d and d["depth"] == 1:
            n = size(ref(d))
            if n is not None:
                out.append((("variable", d["name"]), (n,)))
    return path, set(out)


def main():
    top, readelf = sys.argv[1:3]
    objects = [os.path.join(d, f) for d, _, fs in os.walk(top) for f in fs if f.endswith(".o")]
    headers = ""
    for sub in ("ps3", "decomp/include"):
        for d, _, fs in os.walk(os.path.join(ROOT, sub)):
            for f in fs:
                if f.endswith(".h"):
                    headers += open(os.path.join(d, f), encoding="utf-8", errors="replace").read()
    shared = set(re.findall(r"\w+", headers))
    # The game's files declare some variables of their own as they like; what counts is the layer against each other file.
    seen = {}
    with concurrent.futures.ProcessPoolExecutor() as pool:
        for path, items in pool.map(read, [(o, readelf) for o in objects], chunksize=4):
            layer = "/decomp/" not in path.replace(os.sep, "/")
            for key, layout in items:
                if key[1] in shared or key[0] == "variable":
                    seen.setdefault(key, {}).setdefault(layout, []).append((layer, os.path.relpath(path, top)))
    bad = 0
    for key, layouts in sorted(seen.items(), key=lambda x: (x[0][0], x[0][1])):
        if len(layouts) < 2 or not any(layer for files in layouts.values() for layer, _ in files):
            continue
        bad += 1
        print("%s %s:" % (key[0], key[1]))
        for layout, files in layouts.items():
            print("  %d bytes in %d files: %s" % (layout[0], len(files), ", ".join(sorted(f for _, f in files)[:3])))
    print("%d objects, %d shared definitions, %d differ" % (len(objects), len(seen), bad))
    return bad != 0


if __name__ == "__main__":
    sys.exit(main())
