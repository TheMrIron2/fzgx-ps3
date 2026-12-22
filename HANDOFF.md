# F-Zero GX on PlayStation 3: handoff

Date: 2026-12-21. The work board is [plan/board.html](plan/board.html): open it in a browser. The same
tasks are in [plan/PROJECT_PLAN.md](plan/PROJECT_PLAN.md).

## 1. Summary

**Goal:** a native PS3 port of F-Zero GX (USA, `GFZE01`), built from the decompilation. It runs as homebrew with the
open-source PSL1GHT SDK. The player supplies their own disc image.

**Verdict:** the port is very doable. The game code already compiles with the PS3 compiler, and the Melee PS3 port
supplies most of the platform layer.

**State (2026-12-22):** the whole game links for the PS3 and for the PC. On the PC it starts and stops when the sound starts.
On the PS3, only the graphics test and the compiler tests have run. The text below is from the study, before the port's code.

**Next step:** task GXP-8 on the board.

**Biggest unknown:** speed with 30 machines on screen. Phase 6 measures it before any polish work starts.

## 2. Where everything is

| Item | Location | Version studied |
|---|---|---|
| F-Zero GX decompilation | <https://github.com/karamzov123/fzero-gx-decomp>. On the original PC: `D:\Repos\fzero-gx-decomp` | `8da551c26` |
| Melee PS3 port | <https://github.com/Mayo1970/melee-ps3>, port code in `ps3/`. On the original PC: `D:\Repos\Misc\melee` | `401e6a2ac` plus uncommitted local changes |
| This handoff and the board | `D:\Repos\fzero-gx-ps3` | |
| PS3 compiler | Docker image `ps3dev-latest:latest` | `ppu-gcc` 7.2.0 |
| Host test tools | Docker image `ppc64-qemu-test:6` (`docker/host`) | GCC 13.3, QEMU 8.2.2, and ps3dev's GCC 13.2 |

If you do not have the two source repositories, get them with these commands:

```sh
git clone https://github.com/karamzov123/fzero-gx-decomp.git
git clone https://github.com/Mayo1970/melee-ps3.git
```

The commands in this file use the folders of the original PC. Change them to your own folders.

The uncommitted Melee changes exist only on the original PC. They are small, and this port does not depend on them.

The decompilation project does not write ports. Keep the port in its own repository.

**Update, 2026-12-21:** the decompilation is in `decomp/`, merged from `8da551c26` with its history. To take newer commits:

```sh
git fetch https://github.com/karamzov123/fzero-gx-decomp.git HEAD
git subtree merge --prefix=decomp FETCH_HEAD
```

After each update, check that the original build still ends with "16 files OK". `decomp/CLAUDE.md`, `decomp/AGENTS.md` and
`decomp/.claude/` are the decompilation project's own rules. Their permission to commit and publish does not apply here.

## 3. What was measured

All 505 GX source files were compiled one by one with `ppu-gcc`.

| Check | Result |
|---|---|
| Files that compile | 503 of 505 |
| `src/dol/av/boot_picture.c` | Fails: needs a boot image extracted from the disc |
| `src/dol/dsp/dsp_task.c` | Fails: line 31 has a parameter with no name |
| Symbols that no file defines | 84. Most are hardware registers and linker symbols |
| Maths functions with no C version | 24 of those 84. They are extra entry points inside assembly in `src/dol/av/mathutil.c` |
| Names defined more than once | 14. The game ones are only `_prolog` and `_epilog` |
| Pointer/integer cast warnings | 3,689 in 214 files |

These are the numbers at the start. Since then every file compiles or is replaced by `ps3/`, the maths functions are in C,
and each module has entry points of its own; see the activity in `plan/`.

A file that compiles can still be wrong at run time. These numbers show that the start is good, not that the game works.

## 4. How the port works

The main rule comes from Melee: **replace the GameCube hardware, not the game.**

1. The game calls the GameCube SDK, as it always did.
2. The SDK graphics code writes GameCube GPU commands. A PS3 thread reads them and draws with the RSX (the PS3 GPU).
3. The SDK audio code sends work to the GameCube sound chip. An SPU (a PS3 helper processor) does that work.
4. Disc, pad, memory card, video and threads get PS3 versions.

### What to take from Melee's `ps3/` folder

| Folder | Job | Reuse |
|---|---|---|
| `gx/` | GPU commands, shaders, textures, RSX | High. Some effects are missing (section 5) |
| `os/`, `dvd/`, `pad/`, `vi/` | Threads, alarms, disc, input, video | High. Check against GX's SDK headers |
| `sdk/` | Memory card, matrix maths, trig | High. GX also has its own maths library |
| `audio/` | Sound on an SPU | High. One filter is missing (section 5) |
| `tests/`, `tools/` | Host tests and log tools | High for the platform tests |
| `net/`, `pad/menu.c` | Netplay and the PS3 menu | Partial. Not needed for a first release |
| `dat/`, `tools/datgen/` | Melee file formats | None |

## 5. Main risks

1. **64-bit pointers.** A GameCube pointer uses 4 bytes. A pointer in this PS3 toolchain uses 8 bytes. GX loads models
   and courses, then writes pointers over 4-byte values in the loaded file. With 8-byte pointers the layout breaks.
   - Start with `fn_80078DA8` in `src/dol/av/avdisp.c` and the `OFFSET_TO_PTR` code in `src/rel/main_rel/stcoli.c`.
   - **Done on 2026-12-22:** the whole game is compiled with 4-byte pointers (`-mptr32`), so no field needs a mark.
   - First proposal, not used: mark those fields with `__attribute__((mode(SI)))`, which gives a 4-byte pointer. A small test struct
     kept its GameCube size with `ppu-gcc`. It is not tested on game structs yet.
   - PS3 user addresses are below 4 GB, so a pointer survives a cast through `u32`. It does not survive a cast through
     `s32` at `0x80000000` or above.
2. **Speed.** Melee first ran at about 12 frames a second in matches. It reached 60 after a lot of tuning. GX has more
   machines and larger courses. Nobody has measured it.
3. **Missing graphics effects.** Melee's backend does not draw indirect textures, logic operations, constant destination
   alpha or TEV compare stages. GX has code for the first three. It also reads pixels and depth back from the screen.
4. **Replays.** A replay stores controller input, not positions. Small float differences can send the replay off course.
5. **Audio filter.** GX USA uses DSP program `07f88145`. Melee uses `4e8a8b21`. The port now matches
   `07f88145` bit for bit (`ps3/tests/ax_test.c`). Its low-pass filter never runs in the USA game.
6. **Movies and streamed music.** The CRI ADX and Sofdec code compiles. Its speed on the PS3 is unknown.

One thing is easier than on a PC: the PS3 and the GameCube use the same byte order, so assets need no byte swap.

## 6. Docker for this project

### What Docker is

A Docker **image** is a frozen toolbox. It holds a small Linux system with an exact compiler and exact libraries.
A **container** is one use of that toolbox. You open it, run a command, and throw it away. Your source files stay on
your own disk.

### Why it gives better results

| Problem without Docker | What Docker does |
|---|---|
| "It builds on my PC but not on yours" | Everyone uses the same compiler, so a failure means the code is wrong, not the PC |
| The PS3 tools are hard to install on Windows | They are already in the image |
| An old file hides a build error | Each container starts clean. A clean copy of the source shows the real result |
| A script damages the source tree | Mount the source as read-only (`:ro`). The container then cannot change it |
| Different tools need different versions | Each tool set has its own image. They never mix |
| Testing on a PS3 is slow | The second image runs much of the game on the PC first |

The largest gain is the **fast loop**. Most mistakes show up on the PC in minutes. The PS3 is then only for the
questions that need a real PS3.

> **Update, 2026-12-21:** use `fzgx-ps3dev:4` instead of `ps3dev-latest`, which is about 3 months old. It has GCC 13.2 and
> PSL1GHT `4c139d963`. Build both images with `docker build -t fzgx-ps3dev:4 --build-context upstream=upstream docker/ps3` and
> `docker build -t ppc64-qemu-test:6 docker/host`, in that order. `ps3/Makefile` starts with the commands to compile the
> layer, compile the game's files and run the host tests. ps3dev's GCC compiles the game's files for the host tests too,
> because only it has 4-byte pointers (`-mptr32`, from `upstream/ps3toolchain/`). The start of `ps3/Makefile` says which
> files have them; `make abicheck` checks what the two kinds share. `make eboot` links the game for the PS3, and
> `make TOOLCHAIN=linux game_host` for the PC: `qemu-ppc64 -R 0x100000000 game_host <disc image>`, with the settings in
> `ps3/tests/sys_host.c`.
> `python3 tools/callcheck.py`, in `fzgx-ps3dev:4`, lists the calls that only work on the GameCube (GXP-49).

### The two images

| Image | Use it for | It cannot tell you |
|---|---|---|
| `ps3dev-latest:latest` | Compile for the PS3 and make the `.pkg` file | If the game runs |
| `ppc64-qemu-test:2` | Build the same code as a Linux program and run it in QEMU, with 64-bit pointers and PS3 byte order | Real speed, RSX behaviour or SPU timing |

**Docker does not replace the PS3.** A step that needs hardware is done only after it works on a real console.

### First use

1. Install Docker Desktop and start it. Wait until it says that the engine is running.
2. Open **Git Bash**. The commands below are for Git Bash, not PowerShell.
3. Get the PS3 image. Skip this step if `docker images` already lists `ps3dev-latest`.

   ```sh
   docker pull mayo2853/ps3dev-latest:latest
   docker tag mayo2853/ps3dev-latest:latest ps3dev-latest:latest
   ```

4. Check it:

   ```sh
   docker run --rm ps3dev-latest:latest bash -c '$PS3DEV/ppu/bin/ppu-gcc --version'
   ```

   The first line must say `ppu-gcc (GCC) 7.2.0`.

The host test image is only on the original PC. To make it on another PC, save this text as `Dockerfile` in an empty
folder. Then run `docker build -t ppc64-qemu-test:2 .` in that folder.

```dockerfile
FROM ubuntu:24.04
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends gcc-powerpc64-linux-gnu \
    libc6-dev-ppc64-cross g++-powerpc64-linux-gnu qemu-user make binutils-powerpc64-linux-gnu \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /src
```

### How to read a Docker command

```sh
MSYS_NO_PATHCONV=1 docker run --rm --name gxcheck \
  -v "D:/Repos/fzero-gx-decomp:/gx:ro" \
  -v "D:/Repos/fzero-gx-ps3/work:/w" \
  ps3dev-latest:latest bash /w/check.sh src/dol/gx
```

| Part | Meaning |
|---|---|
| `MSYS_NO_PATHCONV=1` | Stops Git Bash from changing `/w` into a Windows path |
| `docker run` | Starts a container |
| `--rm` | Deletes the container when it ends. Your files stay |
| `--name gxcheck` | Gives it a name, so you can stop it |
| `-v "A:/path:/gx:ro"` | Shows a Windows folder as `/gx` inside. `ro` means read-only |
| `-v "...work:/w"` | A second folder, which the container can write to. Results go here |
| `ps3dev-latest:latest` | The image to use |
| `bash /w/check.sh src/dol/gx` | The command to run inside |

### Try it: the compile check

This is a good first exercise. It checks the GX sources and changes nothing in them.

1. Run `mkdir -p /d/Repos/fzero-gx-ps3/work`.
2. Save this script as `D:\Repos\fzero-gx-ps3\work\check.sh`. Use Unix (LF) line ends.

   <!-- check.sh -->
   ```sh
   # Usage: check.sh FOLDER. Compiles each .c file in FOLDER of the GX tree with ppu-gcc.
   export CC=$PS3DEV/ppu/bin/ppu-gcc
   mkdir -p /b/obj /b/log /b/inc && cp -r /gx/src /gx/include /gx/config/GFZE01/ldscript.tpl /b/ && cd /b || exit 1
   # The decomp's configure.py makes this header from the same file.
   sed -nE 's/^\s*(\w+)\s*=\s*(0x[0-9A-Fa-f]+)\s*;.*/#define FZGX_ADDR_\1 \2/p' ldscript.tpl > inc/sdk_addresses.h
   one() {
       n=$(echo "$1" | tr / _)
       if $CC -std=gnu11 -O0 -mcpu=cell -mhard-float -fno-strict-aliasing -fno-common -mminimal-toc \
           -DBUILD_VERSION=0 -DVERSION_GFZE01 -Iinclude -Iinc -c "$1" -o "obj/$n.o" 2> "log/$n.log"
       then echo "OK $1"; else echo "FAIL $1"; fi
   }
   export -f one
   find "$1" -name '*.c' | sort | xargs -P 8 -I{} bash -c 'one {}' > result.txt
   cat log/*.log > /w/check.log; cp result.txt /w/check.txt
   cut -d' ' -f1 result.txt | sort | uniq -c; grep FAIL result.txt
   echo "cast warnings: $(grep -cE 'pointer-to-int-cast|int-to-pointer-cast' /w/check.log)"
   ```

3. Run the command from the section above. It checks only the `src/dol/gx` folder.
4. Read the result. `check.txt` lists each file. `check.log` has the errors and warnings.
5. To check the whole game, replace `src/dol/gx` with `src`. This takes a few minutes. Expect 503 `OK` and 2 `FAIL`.

### Build and run habits that work

1. **Change one thing, then build.** A small change makes a failure easy to find.
2. **Compile check first, host test second, PS3 last.** Do not skip a stage to save time.
3. **Save the log of each run.** Note the commit and the image with it.
4. **Never change tools inside a container.** `--rm` deletes the change. Edit the `Dockerfile` and build a new image tag.
5. **Do not change image and code in the same step.** You could not tell which one caused a new result.

### Common problems

| What you see | Cause and fix |
|---|---|
| `Cannot connect to the Docker daemon` | Docker Desktop is not running. Start it |
| A path starts with `C:/Program Files/Git/` | `MSYS_NO_PATHCONV=1` is missing |
| `$'\r': command not found` | The script has Windows line ends. Save it with LF |
| `Read-only file system` | A command writes to a `:ro` folder. Write to `/w` |
| The PC is slow after you stop a script | The container still runs. Closing the terminal or a timeout does not always end it. Run `docker ps`, then `docker stop NAME` |
| Strange errors in the middle of a run | You edited a script while a container used it. Wait for the end, then edit |
| The build is very slow | Reading thousands of files from a Windows folder is slow. Copy the source into the container first, as `check.sh` does |

## 7. First decisions

The owner approved all of these on 2026-12-21, and the number limits in the plan with them.

| Decision | Choice |
|---|---|
| Where the port lives | A new repository that starts from a fixed commit of the decompilation |
| Where port code goes | A `ps3/` folder. Change game files only inside `#ifdef TARGET_PS3`, so the original build stays byte-exact |
| Licence | GPL-2.0-or-later for `ps3/`, because Melee's `ps3/` code has that licence. Also check the terms of the decompilation |
| Game version | USA only at first |
| First release | Single player and split screen. No netplay |
| Resolution | 640x448 first, as the original renders (`decomp/src/dol/av/avsystem.c` line 254 takes 32 lines from the 480 of the video mode). That picture is the reference for correctness. Higher resolutions come only after it works well, most likely 1280x720 first |

## 8. Rules

1. Never commit or share game data, disc images or built packages that contain game data.
2. Use only PSL1GHT and other open-source tools. Never use Sony's SDK.
3. Keep the matching build of the decompilation intact.
4. A hardware task is done only when a person confirms it on a real PS3.
5. Record a measured result for each finished task.
