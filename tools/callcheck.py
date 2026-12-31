#!/usr/bin/env python3
"""Find calls between the game's files that only work with the GameCube's compiler and calling convention.

The decompilation declares functions again in each file, and some declarations differ from the definition. On the
GameCube a missing argument was still in its register, and floats did not take the place of integers. On the PS3
neither holds: the PPC64 ABI skips one integer register for each float argument. The GameCube's compiler also extended
an 8-bit or 16-bit argument in the function and a result in the caller; on the PS3 each side trusts the other to do it.
A pointer of 4 bytes is extended with zeros and an int with its sign, so a pointer passed as an int goes wrong where its
top bit is set: the PS3's stacks are at 0xD0000000.

Usage, in docker/ps3 with the repository at /r:
    python3 /r/tools/callcheck.py [--all]

It compiles each file of decomp/src with ps3dev's GCC, and compares the declarations and calls with the definitions.
--all lists every place, not the first few. It leaves out a missing argument that the function never reads, and the
places in HARMLESS. A pointer passed as an int is harmless below 0x80000000, where the heaps and variables are: look
for the address of a local variable. It cannot see calls through a pointer cast to a function without parameters, or a
structure passed instead of its address where the declaration names no parameters.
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
# The SDK files that ps3/os replaces, as in ps3/Makefile.
REPLACED = {"dol/os/" + f + ".c" for f in ("OSCache", "OSContext", "OSError", "OSInterrupt", "OSLink", "OSThread")}
# The rest, looked at by hand against the original's instructions: function, or file:caller of a function, and why.
HARMLESS = {
    "cvFsTell": "only copied to a value that an error path overwrites",
    "fn_1_2C688": "only returned, and the caller ignores the result",
    "fn_80006CE4": "only returned for a file that is not from the disc; every open sets it to one from the disc",
    "fn_80068BFC": "overwritten before it is read",
    "fn_1_6E62C": "overwritten before it is read",
    "mode_reset_camera_window": "its callers ignore the result",
    "fn_1_E78": "passed to a function without parameters",
    "fn_1_924": "its callers ignore the result",
    "fn_1_407C": "passed to a function without parameters",
    "fn_1_484CC": "passed to a function without parameters",
    "fn_1_627C": "passed to a function without parameters",
    "fn_1_53C9C": "returned by a task callback, whose result nothing reads",
    "fn_1_EBE4": "its callers ignore the result",
    "fn_800075AC": "its callers ignore the result",
    "fn_80005660": "overwritten before it is read",
    "fn_800058D8": "overwritten before it is read",
    "LSC_CallErrFunc": "the result of a call with a null handle or a bad value, after the error report",
    "PPCHalt": "does not return",
    "GXInitTexObj": "kept in a variable that nothing reads (boot_picture.c)",
}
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
    aliases = re.findall(r"\btypedef\s+(\w+)\s+(\w+)\s*;", text)
    for _ in range(3):
        names.update(new for old, new in aliases if old in names)
    return names


NARROW = {"char": "s8", "signed char": "s8", "s8": "s8", "unsigned char": "u8", "u8": "u8", "short": "s16", "s16": "s16",
          "unsigned short": "u16", "u16": "u16", "GXBool": "u8", "BOOL8": "u8"}


def narrow(t):
    """The 8-bit or 16-bit integer type that a type is, or None."""
    words = re.sub(r"\b(const|volatile|register|extern|static|inline|int)\b", "", t).split()
    if re.search(r"[*\[(]", t):
        return None
    return NARROW.get(" ".join(words[:2])) or NARROW.get(" ".join(words[:1]))


def signed(t):
    """Whether a type is a 32-bit integer that the ABI extends with its sign."""
    return re.search(r"[*\[(]|\bunsigned\b", t) is None and re.search(r"\b(int|s32|BOOL|long)\b", t) is not None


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
    r = subprocess.run(["ppu-gcc", *FLAGS, *incs, "-Wunused-parameter", "-aux-info", base + ".aux", "-fdump-tree-gimple=" + base + ".gimple",
                        "-S", "-o", "/dev/null", src], cwd=os.path.join(DECOMP, "src"), capture_output=True, text=True,
                       errors="replace", env={**os.environ, "LC_ALL": "C"})
    pre = subprocess.run(["ppu-gcc", *FLAGS, *incs, "-E", "-P", src], cwd=os.path.join(DECOMP, "src"),
                         capture_output=True, text=True, errors="replace").stdout
    structs = struct_names(pre)
    undeclared = set(re.findall(r"implicit declaration of function .(\w+)", r.stderr))

    unread, function = collections.defaultdict(set), ""
    for line in r.stderr.split("\n"):
        m = re.search(r"In function '(\w+)'", line)
        function = m.group(1) if m else function
        m = re.search(r"unused parameter '(\w+)'", line)
        if m:
            unread[function].add(m.group(1))

    def read(ext):
        try:
            with open(base + ext, errors="replace") as f:
                return f.read().split("\n")
        except OSError:
            return []

    decls, defs, calls, narrows = [], [], [], {}
    for line in read(".aux"):
        m = re.match(r"/\* .*?:\d+:([NO])([CF]) \*/ (extern|static) (.*?)(\w+) \((.*?)\);", line)
        if m and m.group(3) == "extern" and (m.group(1) == "N" or m.group(2) == "F"):
            args = split(m.group(6))
            sig = [kind(a, structs) for a in args]
            narrows[m.group(5), m.group(2) == "F"] = (narrow(m.group(4)), [narrow(a) for a in args],
                                                         [signed(a) for a in args])
            (defs if m.group(2) == "F" else decls).append((m.group(5), kind(m.group(4), structs), sig))
    # A declaration that the file never uses does no harm.
    used_names = set(re.findall(r"\w+", "\n".join(read(".gimple"))))
    decls = [d for d in decls if d[0] in used_names]
    lines, cur = read(".gimple"), None
    local, variables, needed = {}, set(), {}
    for i, line in enumerate(lines[:-1]):
        if line and not line[0].isspace() and lines[i + 1] == "{":
            m = re.match(r"(?:__attribute__\(\(.*?\)\)\s*)?(.*?)\b(\w+) \((.*)\)$", line)
            if m:
                cur = m.group(2)
                params = split(m.group(3))
                local[cur] = (kind(m.group(1), structs), [kind(a, structs) for a in params])
                variables = {v for a in params for v in re.findall(r"\w+", a)[-1:]}
                # How many arguments a call has to pass: up to the last one that the function reads.
                read_ones = [k + 1 for k, a in enumerate(params)
                             if not any(re.search(r"\b" + p + r"\b", a) for p in unread[cur])]
                needed[cur] = max(read_ones, default=0)
        elif cur:
            m = re.match(r"\s+[^=]*\b(\w+);$", line)
            if m and "(" in line and " = " not in line:
                variables.add(m.group(1))
            m = re.match(r"\s+(?:(\S.*?) = )?(\w+) \((.*)\);$", line)
            if m and m.group(2) not in variables and m.group(2) not in ("if", "switch", "return"):
                calls.append((cur, m.group(1) is not None, m.group(2), len(split(m.group(3)))))
    return src, r.returncode, undeclared, decls, defs, calls, local, needed, narrows


def main():
    os.chdir(os.path.join(DECOMP, "src"))
    srcs = sorted(os.path.relpath(os.path.join(d, f)) for d, _, fs in os.walk(".") for f in fs
                  if f.endswith(".c") and "dol/trk" not in d)
    srcs = [s for s in srcs if s not in REPLACED]
    srcs += ["../../ps3/math/mathutil.c"]  # the C versions of the assembly functions
    found = collections.defaultdict(lambda: collections.defaultdict(set))
    with tempfile.TemporaryDirectory() as tmp:
        # 4-byte pointers and long, as ps3/Makefile has them.
        plugin = os.path.join(tmp, "ptr4.so")
        headers = subprocess.run(["ppu-gcc", "-print-file-name=plugin"], capture_output=True, text=True, check=True).stdout.strip()
        subprocess.run(["g++", "-O1", "-fPIC", "-shared", "-fno-rtti", "-I" + headers + "/include",
                        os.path.join(ROOT, "tools", "ptr4", "ptr4.cc"), "-o", plugin], check=True)
        FLAGS.extend(["-fplugin=" + plugin, "-fplugin-arg-ptr4-long"])
        with open(os.path.join(DECOMP, "config/GFZE01/ldscript.tpl")) as f, \
                open(os.path.join(tmp, "sdk_addresses.h"), "w") as out:
            for m in re.finditer(r"^\s*(\w+)\s*=\s*(0x[0-9A-Fa-f]+)\s*;", f.read(), re.M):
                out.write(f"#define FZGX_ADDR_{m.group(1)} {m.group(2)}\n")
        incs = ["-I" + p for p in (os.path.join(ROOT, "ps3/include"), os.path.join(DECOMP, "include"), tmp)]
        with concurrent.futures.ThreadPoolExecutor(os.cpu_count()) as pool:
            files = list(pool.map(compile_one, [(s, tmp, incs) for s in srcs]))
    defs = {}
    all_needed, def_narrows = {}, {}
    for src, _, _, _, ds, _, _, needed, narrows in files:
        for name, _, _ in ds:
            all_needed.setdefault(name, needed.get(name, 99))
        for name, ret, sig in ds:
            defs.setdefault(name, (src, ret, sig))
            def_narrows.setdefault(name, narrows[name, True])
    for src, _, undeclared, decls, _, calls, local, needed, narrows in files:
        for name in undeclared:
            found["undeclared"][name].add(src)
        for name, ret, sig in decls:
            if name not in defs or name in local:
                continue
            _, dret, dsig = defs[name]
            pairs = list(zip(sig, dsig))
            # Variable arguments are read from the integer registers, and only a caller that knows of them puts floats there.
            if ("." in sig) != ("." in dsig):
                found["variable arguments on one side"][name].add(src)
            pairs = [(a, b) for a, b in pairs if "." not in (a, b)]
            if any((a == "F") != (b == "F") for a, b in pairs):
                found["floats in another order"][name].add(src)
            elif any((a == "S") != (b == "S") for a, b in pairs):
                found["structure against another kind"][name].add(src)
            if "V" not in (ret, dret) and (ret == "S") != (dret == "S"):
                found["structure result against another kind"][name].add(src)
            if "V" not in (ret, dret) and (ret == "F") != (dret == "F"):
                found["float result against integer"][name].add(src)
            (nret, nargs, sargs), (dnret, dnargs, _) = narrows[name, False], def_narrows[name]
            if any(is_signed and b == "P" for is_signed, b in zip(sargs, dsig)):
                found["pointer passed as an int"][name].add(src)
            wrong = [(i, d) for i, (a, b, n, d) in enumerate(zip(sig, dsig, nargs, dnargs)) if a in "IL" and d and n != d]
            if wrong:
                found["another width of an argument"][name].add(src + "".join(f",{i}={d}" for i, d in wrong))
            if nret and nret != dnret and dret in "IL":
                found["another width of the result"][name].add(f"{src},{nret}")
        for cur, used, name, n in calls:
            if name in local:
                ret, sig = local[name]
                least = needed.get(name, 99)
            elif name in defs:
                _, ret, sig = defs[name]
                least = all_needed[name]
            else:
                continue
            if name in HARMLESS or cur in HARMLESS:
                continue
            if "." not in sig and n < min(least, len(sig)):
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
