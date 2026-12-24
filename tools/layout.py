#!/usr/bin/env python3
"""Puts the game's variables back at the distances from each other that they have on the GameCube.

The game reads past the end of one variable into the next one at some 275 places. GCC and the linker keep neither the
order nor the distance of variables, so this gives each one a place of its own.

  layout.py table <build/GFZE01 of the matching build>
      writes ps3/layout.txt, the original's offset and size of each variable. Only for a new version of the decompilation.
  layout.py place <layout.txt> <objcopy prefix> <out dir> <object>... [--libc <object of the game's C library>...]
      copies the objects to <out dir>. There, each variable has a section named after its original place, and the names of
      the game's C library start with msl_, as the program has the system's C library too. Writes <out dir>/layout_data.ld
      and layout_bss.ld, which ps3/melee.ld includes; layout.ld, which adds the same to the linker's own script; and
      layout.map for check.
  layout.py imports <objcopy prefix> <name,name...> <object of the game>... --layer <object of the layer>...
      fails if the game uses a function of the system's C library other than the named ones. The linker says nothing then,
      but such a function can differ from the game's own: GCC makes calls to some that the source does not have.
  layout.py check <layout.map> <objcopy prefix> <program>
      fails if a variable is not at its place in the linked program.
"""
import collections
import concurrent.futures
import os
import re
import subprocess
import sys

MODULES = """dol main_rel car_colchg customize interview movie movie_module option pilotpoint profile replay sel story title
winning""".split()
BSS = (".bss", ".sbss", ".sbss2")


def readelf(tool, files):
    """The sections {number: (name, type, address, size)} and the symbols of each file."""
    out = subprocess.run([tool, "-SsW", *files], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, check=True,
                         text=True).stdout
    result = {}
    name = files[0]
    result[name] = ({}, [])
    for line in out.splitlines():
        if line.startswith("File: "):
            name = line[6:].strip()
            result[name] = ({}, [])
            continue
        m = re.match(r"\s+\[\s*(\d+)\] (\S+)\s+([A-Z_]+)\s+([0-9a-f]+) [0-9a-f]+ ([0-9a-f]+)", line)
        if m:
            result[name][0][int(m[1])] = (m[2], m[3], int(m[4], 16), int(m[5], 16))
            continue
        p = line.split()
        if len(p) == 8 and p[0][-1] == ":" and p[0][:-1].isdigit():
            result[name][1].append((p[7], int(p[1], 16), int(p[2], 0), p[3], p[4], p[6]))
    return result


def make_table(build):
    with open(os.path.join(os.path.dirname(__file__), "../ps3/layout.txt"), "w", newline="\n") as out:
        out.write("# The game's variables in the original, written by tools/layout.py table: offset in the section, size,\n"
                  "# name and, for a static variable, its source file.\n")
        for module in MODULES:
            path = os.path.join(build, "main.elf" if module == "dol" else f"{module}/{module}.plf")
            sections, symbols = readelf("readelf", [path])[path]
            entries = collections.defaultdict(list)
            source = "-"
            for name, value, size, kind, bind, section in symbols:
                if kind == "FILE":
                    source = name
                elif kind == "OBJECT" and section.isdigit() and not name.startswith("@"):
                    s = sections[int(section)]
                    if not s[0].startswith((".text", ".init", ".ctors", ".dtors")):
                        entries[s[0]].append((value - s[2], size, name, source if bind == "LOCAL" else ""))
            for section, variables in entries.items():
                out.write(f"@ {module} {section}\n")
                for offset, size, name, source in sorted(variables):
                    out.write(f"{offset:X} {size:X} {name} {source}".rstrip() + "\n")


def read_table(path):
    table = {m: collections.defaultdict(list) for m in MODULES}
    for line in open(path):
        p = line.split()
        if p[0] == "@":
            module, section = p[1:]
        elif p[0] != "#":
            table[module][p[2]].append((section, int(p[0], 16), int(p[1], 16), p[3] if len(p) > 3 else None))
    return table


def module_of(path):
    m = re.search(r"/src/rel/(\w+)/", path)
    return m[1] if m else "dol"


def find(table, path, name, sources=()):
    """The original places of a variable: a static one has GCC's .N or the original compiler's $N after its name.

    sources: the module's other files. A static variable of one of them is not this file's, whatever its name."""
    base = re.sub(r"\.\d+$", "", name)
    names = table[module_of(path)]
    # A variable inside a function is static, so a global one with its name is another.
    found = names.get(name) or [v for v in names.get(base, []) if v[3] or name == base] or \
        [v for k, vs in names.items() if k.startswith(base + "$") for v in vs]
    source = os.path.basename(path)[:-2]
    found = [v for v in found if not v[3] or v[3].rsplit(".", 1)[0] == source or v[3].rsplit(".", 1)[0] not in sources]
    if len(found) > 1:
        found = [v for v in found if v[3] and v[3].rsplit(".", 1)[0] == source] or found
    return found


def place(args):
    table = read_table(args[0])
    prefix, out = args[1:3]
    objects = args[3:]
    libc = []
    if "--libc" in objects:
        i = objects.index("--libc")
        objects, libc = objects[:i], objects[i + 1:]
    elves = readelf(prefix + "readelf", objects + libc)

    renames = ""
    for path in libc:
        for name, _, _, kind, bind, section in elves[path][1]:
            if bind != "LOCAL" and section.isdigit() and kind in ("FUNC", "OBJECT", "NOTYPE"):
                bare = name.lstrip(".")
                renames += f"{name} {'.' if name != bare else ''}msl_{bare}\n"
    os.makedirs(out, exist_ok=True)
    with open(f"{out}/msl.syms", "w") as f:
        f.write(renames)

    sources = collections.defaultdict(set)
    for path in objects + libc:
        sources[module_of(path)].add(os.path.basename(path)[:-2])
    places = {m: collections.defaultdict(dict) for m in MODULES}
    unplaced = []
    commands = []
    for path in objects + libc:
        module = module_of(path)
        sections, symbols = elves[path]
        options = []
        renamed = set()
        for name, value, size, kind, _, section in symbols:
            if kind != "OBJECT" or not section.isdigit():
                continue
            old, section_type, _, section_size = sections[int(section)]
            if old in renamed or not re.match(r"\.(data|bss|rodata|sdata|sbss)", old):
                continue
            found = find(table, path, name, sources[module])
            if len(found) != 1:
                unplaced.append(f"{path} {name} {size}: " + ("not in the original" if not found else "several"))
                continue
            where, offset, original_size, _ = found[0]
            if value != 0 or size != section_size or size > original_size:
                sys.exit(f"{path}: {name} has {size} bytes at {value:#x} of {old}, and {original_size} in the original")
            if where in BSS and section_type != "NOBITS":
                sys.exit(f"{path}: {name} has a first value, and none in the original")
            if offset in places[module][where]:
                sys.exit(f"{path}: {name} has the place of {places[module][where][offset][0]}")
            new = f"gv.{module}{where}.{offset:X}"
            places[module][where][offset] = (name.split(".")[0] if name[0] != "." else name, size, new)
            options += ["--rename-section", f"{old}={new}"]
            renamed.add(old)
        # The rest has no place, but os/module.c must reset a module's part of it. The game writes to its strings too, which
        # the original has in .data, so nothing of the game stays read-only.
        for old, section_type, _, size in sections.values():
            if size and old not in renamed and re.match(r"\.(data|bss|rodata)", old):
                kind = "bss" if section_type == "NOBITS" else "data"
                rest = f".{kind}.game" if module in ("dol", "main_rel") else f"gv.{module}.{kind}"
                options += ["--rename-section", f"{old}={rest}"]
        target = os.path.join(out, re.sub(r"^.*?/src/", "", path))
        os.makedirs(os.path.dirname(target), exist_ok=True)
        with open(target + ".args", "w") as f:
            f.write("\n".join([f"--redefine-syms={out}/msl.syms", *options]))
        commands.append([prefix + "objcopy", f"@{target}.args", path, target])
    with concurrent.futures.ThreadPoolExecutor(os.cpu_count()) as pool:
        for r in pool.map(lambda c: subprocess.run(c, stderr=subprocess.PIPE, text=True), commands):
            if r.returncode or r.stderr:
                sys.exit(r.stderr or "objcopy failed")

    # SUBALIGN(1): GCC asks for more alignment than the original gave. The PPU's loads and stores need none.
    script = {False: "", True: ""}
    with open(f"{out}/layout.map", "w") as f:
        for module in MODULES:
            for where in [".rodata", ".data", ".sdata", ".sdata2", *BSS]:
                variables = places[module][where]
                rest = module not in ("dol", "main_rel") and where in (".data", ".bss")
                if not variables and not rest:
                    continue
                name = f"mod_{module}{where.replace('.', '_')}"
                text = f"\t{name} : ALIGN(128) SUBALIGN(1)\n\t{{\n\t\t__start_{name} = .;\n"
                for offset, (variable, size, section) in sorted(variables.items()):
                    text += f"\t\t. = {offset:#x}; KEEP(*({section}))\n"
                    f.write(f"{name} {offset:X} {size:X} {variable}\n")
                if rest:
                    text += f"\t\t. = ALIGN(16); KEEP(*(gv.{module}{where}))\n"
                script[where in BSS] += text + f"\t\t__stop_{name} = .;\n\t}}\n"
    for bss, name in ((False, "data"), (True, "bss")):
        with open(f"{out}/layout_{name}.ld", "w") as f:
            f.write(script[bss])
    with open(f"{out}/layout.ld", "w") as f:
        f.write(f"SECTIONS\n{{\n{script[False]}}}\nINSERT AFTER .data;\n")
        f.write(f"SECTIONS\n{{\n{script[True]}}}\nINSERT AFTER .bss;\n")
    with open(f"{out}/unplaced.txt", "w") as f:
        f.write("\n".join(unplaced) + "\n")
    print(f"{sum(len(v) for m in places.values() for v in m.values())} variables placed, {len(unplaced)} without a place"
          f" of their own ({out}/unplaced.txt)")


def imports(args):
    prefix, allowed = args[0], set(args[1].split(","))
    split = args.index("--layer")
    elves = readelf(prefix + "readelf", args[2:split] + args[split + 1:])
    defined = {s[0].lstrip(".") for _, symbols in elves.values() for s in symbols if s[5] != "UND"}
    foreign = collections.defaultdict(list)
    for path in args[2:split]:
        for name, *_, section in elves[path][1]:
            if section == "UND" and name.lstrip(".") not in defined | allowed | {"", "TOC."}:
                foreign[name.lstrip(".")].append(path)
    for name, paths in foreign.items():
        print(f"{name}: not the game's own, but {' '.join(paths[:3])} uses it")
    return 1 if foreign else 0


def check(args):
    sections, symbols = readelf(args[1] + "readelf", [args[2]])[args[2]]
    starts = {name: address for name, _, address, _ in sections.values()}
    found = collections.defaultdict(set)
    for name, value, size, kind, _, _ in symbols:
        if kind == "OBJECT":
            found[re.sub(r"\.\d+$", "", name)].add((value, size))
    count = wrong = 0
    for line in open(args[0]):
        section, offset, size, name = line.split()
        want = (starts.get(section, 0) + int(offset, 16), int(size, 16))
        count += 1
        if want not in found[name] and want not in found["msl_" + name]:
            wrong += 1
            print(f"{name}: not at {section} + {offset}")
    print(f"{args[2]}: {count} variables, {wrong} not at their original place")
    return 1 if wrong or not count else 0


if __name__ == "__main__":
    command, *rest = sys.argv[1:] or ["help"]
    if command == "table" and len(rest) == 1:
        make_table(rest[0])
    elif command == "place" and len(rest) > 3:
        place(rest)
    elif command == "imports" and "--layer" in rest:
        sys.exit(imports(rest))
    elif command == "check" and len(rest) == 3:
        sys.exit(check(rest))
    else:
        sys.exit(__doc__)
