#!/usr/bin/env python3
"""Find calls between the game's files that only work with the GameCube's compiler and calling convention.

The decompilation declares functions again in each file, and some declarations differ from the definition. On the
GameCube a missing argument was still in its register, and floats did not take the place of integers. On the PS3
neither holds: the PPC64 ABI skips one integer register for each float argument.

Usage, in docker/ps3 with the repository at /r:
    python3 /r/tools/callcheck.py [--all]

It compiles each file of decomp/src with ps3dev's GCC, and compares the declarations and calls with the definitions.
--all lists every place, not the first few.
"""
import collections
import concurrent.futures
import os
import re
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DECOMP = os.path.join(ROOT, "decomp")
FLAGS = ["-std=gnu11", "-O0", "-DTARGET_PS3", "-DVERSION_GFZE01", "-DBUILD_VERSION=0"]


def split(args):
    """The arguments of a list, at its top-level commas."""
    out, depth, quote, i = [""], 0, False, 0
    while i < len(args):
        c = args[i]
        if quote and c == "\\":
            out[-1] += args[i:i + 2]
            i += 2
            continue
        if c == '"':
            quote = not quote
        elif not quote:
            depth += (c in "([{") - (c in ")]}")
        if c == "," and depth == 0 and not quote:
            out.append("")
        else:
            out[-1] += c
        i += 1
    out = [x.strip() for x in out]
    return [] if out in ([""], ["void"]) else out


def struct_names(text):
    """The typedef names of structures and unions in preprocessed source."""
    names, stack = set(), []
    for m in re.finditer(r"[{}]", text):
        if m.group(0) == "{":
            head = text[max(0, m.start() - 160):m.start()]
            stack.append(re.search(r"\btypedef\s+(struct|union)\b[^;{}]*$", head) is not None)
        elif stack and stack.pop():
            tail = re.match(r"[^;{}]*;", text[m.end():m.end() + 300])
            if tail:
                names.update(n.strip() for n in tail.group(0)[:-1].split(",") if re.fullmatch(r"\s*\w+\s*", n))
    names.update(re.findall(r"\btypedef\s+(?:struct|union)\s+\w+\s+(\w+)\s*;", text))
    return names


def kind(t, structs=()):
    """How the ABI passes a type: Float, Pointer, Long, Struct, Integer, Void, or '.' for varargs."""
    if "..." in t:
        return "."
    if re.search(r"[*\[(]", t):
        return "P"
    t = re.sub(r"\b(const|volatile|register|extern|static|inline)\b", "", t).strip()
    if re.match(r"(float|f32|double|f64)\b", t):
        return "F"
    if t == "void":
        return "V"
    if re.match(r"(struct|union)\b", t) or t.split(" ")[0] in structs:
        return "S"
    return "L" if re.search(r"\blong\b|\b[su]64\b|\bOSTime\b|\bsize_t\b", t) else "I"


def compile_one(job):
    src, tmp, incs = job
    base = os.path.join(tmp, src.replace("/", "@"))
    r = subprocess.run(["ppu-gcc", *FLAGS, *incs, "-aux-info", base + ".aux", "-fdump-tree-gimple=" + base + ".gimple",
                        "-S", "-o", "/dev/null", src], cwd=os.path.join(DECOMP, "src"), capture_output=True, text=True,
                       errors="replace")
    pre = subprocess.run(["ppu-gcc", *FLAGS, *incs, "-E", "-P", src], cwd=os.path.join(DECOMP, "src"),
                         capture_output=True, text=True, errors="replace").stdout
    structs = struct_names(pre)
    undeclared = set(re.findall(r"implicit declaration of function .(\w+)", r.stderr))

    def read(ext):
        try:
            with open(base + ext, errors="replace") as f:
                return f.read().split("\n")
        except OSError:
            return []

    decls, defs, calls = [], [], []
    for line in read(".aux"):
        m = re.match(r"/\* .*?:\d+:([NO])([CF]) \*/ (extern|static) (.*?)(\w+) \((.*?)\);", line)
        if m and m.group(3) == "extern" and (m.group(1) == "N" or m.group(2) == "F"):
            sig = [kind(a, structs) for a in split(m.group(6))]
            (defs if m.group(2) == "F" else decls).append((m.group(5), kind(m.group(4), structs), sig))
    # A declaration that the file never uses does no harm.
    used_names = set(re.findall(r"\w+", "\n".join(read(".gimple"))))
    decls = [d for d in decls if d[0] in used_names]
    lines, cur = read(".gimple"), None
    local = {}
    for i, line in enumerate(lines[:-1]):
        if line and not line[0].isspace() and lines[i + 1] == "{":
            m = re.match(r"(?:__attribute__\(\(.*?\)\)\s*)?(.*?)\b(\w+) \((.*)\)$", line)
            if m:
                cur = m.group(2)
                local[cur] = (kind(m.group(1), structs), [kind(a, structs) for a in split(m.group(3))])
        elif cur:
            m = re.match(r"\s+(?:(\S.*?) = )?(\w+) \((.*)\);$", line)
            if m and m.group(2) not in ("if", "switch", "return"):
                calls.append((cur, m.group(1) is not None, m.group(2), len(split(m.group(3)))))
    return src, r.returncode, undeclared, decls, defs, calls, local


def main():
    os.chdir(os.path.join(DECOMP, "src"))
    srcs = sorted(os.path.relpath(os.path.join(d, f)) for d, _, fs in os.walk(".") for f in fs
                  if f.endswith(".c") and "dol/trk" not in d)
    found = collections.defaultdict(lambda: collections.defaultdict(set))
    with tempfile.TemporaryDirectory() as tmp:
        with open(os.path.join(DECOMP, "config/GFZE01/ldscript.tpl")) as f, \
                open(os.path.join(tmp, "sdk_addresses.h"), "w") as out:
            for m in re.finditer(r"^\s*(\w+)\s*=\s*(0x[0-9A-Fa-f]+)\s*;", f.read(), re.M):
                out.write(f"#define FZGX_ADDR_{m.group(1)} {m.group(2)}\n")
        incs = ["-I" + p for p in (os.path.join(ROOT, "ps3/include"), os.path.join(DECOMP, "include"), tmp)]
        with concurrent.futures.ThreadPoolExecutor(os.cpu_count()) as pool:
            files = list(pool.map(compile_one, [(s, tmp, incs) for s in srcs]))
    defs = {}
    for src, _, _, _, ds, _, _ in files:
        for name, ret, sig in ds:
            defs.setdefault(name, (src, ret, sig))
    for src, _, undeclared, decls, _, calls, local in files:
        for name in undeclared:
            found["undeclared"][name].add(src)
        for name, ret, sig in decls:
            if name not in defs or name in local:
                continue
            _, dret, dsig = defs[name]
            pairs = list(zip(sig, dsig))
            if "." in sig or "." in dsig:
                continue
            if any((a == "F") != (b == "F") for a, b in pairs):
                found["floats in another order"][name].add(src)
            elif any((a == "S") != (b == "S") for a, b in pairs):
                found["structure against another kind"][name].add(src)
            if "V" not in (ret, dret) and (ret == "S") != (dret == "S"):
                found["structure result against another kind"][name].add(src)
            if "V" not in (ret, dret) and (ret == "F") != (dret == "F"):
                found["float result against integer"][name].add(src)
        for cur, used, name, n in calls:
            if name in local:
                ret, sig = local[name]
            elif name in defs:
                _, ret, sig = defs[name]
            else:
                continue
            if "." not in sig and n < len(sig):
                found["fewer arguments"][name].add(f"{src}:{cur}")
            if used and ret == "V":
                found["result of a void function"][name].add(f"{src}:{cur}")
    failed = [f[0] for f in files if f[1] != 0]
    print(f"{len(files)} files, {len(failed)} do not compile: {' '.join(failed)}")
    for what, names in found.items():
        print(f"== {what}: {len(names)} functions, {sum(map(len, names.values()))} places")
        for name, places in sorted(names.items()):
            shown = sorted(places) if "--all" in sys.argv else sorted(places)[:3]
            more = len(places) - len(shown)
            print(f"  {name} [{defs[name][0] if name in defs else '?'}]: {' '.join(shown)}{f' +{more}' if more else ''}")


main()
