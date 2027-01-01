# Project Plan: F-Zero GX on PlayStation 3

Project code: **GXP**
Plan date: 2026-12-21
Method: **Waterfall**, nominal 1-week sprints
Board tool: [board.html](board.html). Open it in a browser.
Handoff: [HANDOFF.md](../HANDOFF.md). Read it first.

---

## 1. How this plan works

1. The work runs in **phases**. Each phase must pass its exit gate before the next phase starts.
2. Each phase holds one or more **sprints**. The sprint dates and story points are placeholders, not a measured schedule.
3. Each phase ends at a **milestone** (`M0` to `M10`). A milestone is a hard checkpoint.
4. Work is cut into **tasks** (`GXP-1` to `GXP-52`). Every task has acceptance criteria (AC).
5. Story points use the scale 1, 2, 3, 5, 8, 13.
6. If a gate fails, go back to the phase that caused the failure and add a task there.

Status key: Backlog > To Do > In Progress > In Review > Done. **In Review** means that the work waits for its proof.
Use **Blocked** when a dependency stalls a task.

### Proof types

| Proof | Meaning |
|---|---|
| Doc | A written decision or file. |
| Host | A check on the PC, in Docker. |
| PS3 | A check on a real console. A person must confirm it. |

### How to use the board

1. Drag a card to a column, or open the card and choose its status.
2. Tick each criterion when it is true.
3. **The browser saves your changes only on your PC.** Other people do not see them.
4. To share progress, change this file. Then change `SEED_STATUS`, `SEED_AC` and `ACTIVITY` in `board.html`.
5. **Reset board** removes your local changes.

---

## 2. Ground rules

1. Target: PlayStation 3 homebrew, USA version of the game (`GFZE01`).
2. SDK: PSL1GHT and the ps3dev toolchain. Never use Sony's SDK. Record each shortcoming in
   [docs/PSL1GHT-fixes.md](../docs/PSL1GHT-fixes.md).
3. All builds run in Docker. See section 6 of the handoff.
4. Port code goes in `ps3/`. Game files are in `decomp/` and change only inside `#ifdef TARGET_PS3`.
5. Game data is never committed or shared. The player supplies the disc.
6. Keep no more than two tasks in progress.
7. Record a measured result for each finished task.

### Source repositories

| Repository | Use |
|---|---|
| <https://github.com/karamzov123/fzero-gx-decomp> | The game source |
| <https://github.com/Mayo1970/melee-ps3> | The PS3 platform layer |

---

## 3. Roadmap

| Phase | Name | Sprints | Milestone gate |
|---|---|---|---|
| P0 | Study | S1 | **M0**: Study passed: the port is possible |
| P1 | Setup | S2 | **M1**: Another person can follow the handoff and get the same compile result |
| P2 | Compile and link | S3–S4 | **M2**: The PS3 program and the PC host program both link from a clean container |
| P3 | Data and pointers | S5–S7 | **M3**: A loader test reads all game files in one run with 0 faults |
| P4 | Boot on the PC | S8–S9 | **M4**: Three title-to-race runs in a row have no fault |
| P5 | Boot on the PS3 | S10 | **M5**: The user goes from the PS3 menu to the title and back without a freeze |
| P6 | First race and speed | S11–S12 | **M6**: GO / NO-GO: a 30-machine race holds 60 FPS, or a measured plan shows how to reach it |
| P7 | Graphics | S13–S15 | **M7**: 0 unsupported features affect the picture, and the M6 speed is still met |
| P8 | Sound and movies | S16–S17 | **M8**: A full race has complete sound, and the M6 speed is still met |
| P9 | Full game | S18–S20 | **M9**: Every mode is complete, with no known crash |
| P10 | Release | S21 | **M10**: The owner approves the release |

### Speed targets

The owner set three targets on 2026-12-22. They come one after the other, and each has a task.

| Target | Resolution | Speed | Task |
|---|---|---|---|
| **T1** | 640x448, as the original | Sustained 60 FPS | GXP-50 |
| **T2** | 1280x720 | Sustained 60 FPS | GXP-51 |
| **T3** | 1920x1080, the final goal | Sustained 60 FPS | GXP-52 |

**When the port is finished** (the owner, 2026-12-30): at 1920x1080 with antialiasing on Auto, no dropped pictures in a benchmark and in one normal cup run. A perfect 4x MSAA is not part of it. Before that: the stutters while a scene loads, then a last check of the most demanding flyovers, Big Blue and Fire Field, whose effects may reduce themselves under load where that does not affect a race.

- "Sustained" means 60 pictures in every second of a race with 30 machines, in the console's log. Loading does not count.
- Only a real PS3 passes a target. RPCS3 compares builds while the console is off.
- When a target is not met: profile, find the cause, change one thing, and measure again on the same scene.

---

## 4. Tasks and acceptance criteria

### P0: Study (M0)

**GXP-1: Study the Melee port** · S1 · 3 pts · High · **Done**

Find what the Melee PS3 port gives this project. Proof: a written decision or file.

- AC1: Each platform part has a reuse level.

**GXP-2: Compile GX with the PS3 compiler** · S1 · 3 pts · Critical · **Done**

Compile each GX source file with ppu-gcc in Docker. Proof: a check on the PC, in Docker.

- AC1: Each source file has an OK or FAIL result.

**GXP-3: Find the main risks** · S1 · 2 pts · High · **Done**

Record what can stop or slow the port. Proof: a written decision or file. Depends on: GXP-1, GXP-2.

- AC1: Each risk names its cause and its code or data.

### P1: Setup (M1)

**GXP-4: Make the first decisions** · S2 · 2 pts · Critical · **Done**

Settle the decisions in section 7 of HANDOFF.md. Also review the number limits in this plan. They are proposals. Proof: a written decision or file. Depends on: GXP-3.

- AC1: Repository, licence, game version and first-release scope are written down.
- AC2: The number limits in this plan are approved or changed.

**GXP-5: Create the port repository** · S2 · 3 pts · Critical · **Done**

Start from a fixed commit of the decompilation. Port code goes in ps3/. Proof: a check on the PC, in Docker. Depends on: GXP-4.

- AC1: The repository starts from a recorded decompilation commit.
- AC2: It ignores game data and build output.
- AC3: The original build still ends with "16 files OK".

**GXP-6: Set up Docker** · S2 · 2 pts · Critical · **Done**

Follow section 6 of HANDOFF.md. Proof: a check on the PC, in Docker.

- AC1: Both images run.
- AC2: The compile check gives 503 OK and 2 FAIL for the whole tree.

**GXP-7: Set up the PS3** · S2 · 3 pts · Critical · **Done**

Prove the path from the PC to the console before any game code runs. Proof: a check on a real console. Depends on: GXP-6.

- AC1: A PSL1GHT sample package starts on the console.
- AC2: Its log reaches the PC.
- AC3: A person confirms it on a real PS3.

### P2: Compile and link (M2)

**GXP-8: Copy the Melee platform layer** · S3 · 8 pts · Critical · **Done**

Take ps3/ from https://github.com/Mayo1970/melee-ps3 and adapt it to GX's SDK. Proof: a check on the PC, in Docker. Depends on: GXP-5, GXP-6.

- AC1: gx, os, dvd, pad, vi, audio and sdk compile with GX's SDK headers.
- AC2: Licence notices are kept.

**GXP-9: Fix the last 2 source files** · S3 · 2 pts · High · **Done**

boot_picture.c needs a boot image. dsp_task.c has a parameter with no name on line 31. Proof: a check on the PC, in Docker. Depends on: GXP-5.

- AC1: 505 of 505 files compile.
- AC2: The boot image comes from the user's disc, and the program does not hold it.

**GXP-10: Write the 24 maths functions in C** · S3 · 8 pts · Critical · **Done**

They are extra entry points inside assembly in src/dol/av/mathutil.c. Proof: a check on the PC, in Docker. Depends on: GXP-5.

- AC1: Each function has a test against the behaviour of the original assembly, with normal and edge values.
- AC2: All tests pass.

**GXP-11: Join the RELs into one program** · S4 · 3 pts · High · **Done**

The game ships as one DOL and 15 REL modules. The port links them as one program. Proof: a check on the PC, in Docker. Depends on: GXP-5.

- AC1: Each module has its own _prolog and _epilog names.
- AC2: The loader calls them in the original order.

**GXP-12: Link the game** · S4 · 5 pts · Critical · **Done**

Make the first complete PS3 and PC host programs. Proof: a check on the PC, in Docker. Depends on: GXP-8, GXP-9, GXP-10, GXP-11, GXP-49.

- AC1: The link has 0 undefined symbols and 0 unintended duplicates.
- AC2: Each stub is in a list.
- AC3: .got is below 64 KB with 0 r2off stubs.

**GXP-49: Fix the calls that only work on the GameCube** · S4 · 5 pts · Critical · **Done**

Some game files call a function with missing arguments, use the result of a function that returns none, or declare its floats in another order. The GameCube's registers hid this; the PS3's calling convention does not. tools/callcheck.py lists the places. Proof: a check on the PC, in Docker. Depends on: GXP-5.

- AC1: tools/callcheck.py reports no call with missing arguments and no floats in another order.
- AC2: Each use of the result of a function that returns none is fixed, or is in a list with the reason that it is harmless.
- AC3: The matching build still passes.

### P3: Data and pointers (M3)

**GXP-13: List every file format that holds pointers** · S5 · 3 pts · Critical

GameCube pointers use 4 bytes. PS3 pointers in this toolchain use 8. Proof: a written decision or file. Depends on: GXP-12.

- AC1: Models, textures, courses, skeletons, motion and tables are listed, each with its loader.

**GXP-14: Test 4-byte pointers on one model struct** · S5 · 3 pts · Critical · **In progress**

Give the game 4-byte pointers with -mptr32, a new option of ps3dev's GCC. Proof: a check on the PC, in Docker. Depends on: GXP-13.

- AC1: The struct has its GameCube size.
- AC2: A model file loads with correct values.

**GXP-15: Convert models and textures** · S6 · 5 pts · Critical

Start with fn_80078DA8 in src/dol/av/avdisp.c. Proof: a check on the PC, in Docker. Depends on: GXP-14.

- AC1: Struct sizes have compile-time checks.
- AC2: Every model and texture file on the disc loads without a fault.

**GXP-16: Convert courses** · S6 · 5 pts · Critical

Start with the OFFSET_TO_PTR code in src/rel/main_rel/stcoli.c. Proof: a check on the PC, in Docker. Depends on: GXP-14.

- AC1: Every course file loads.
- AC2: All converted pointers are inside the loaded file.

**GXP-17: Convert skeletons, motion and tables** · S7 · 5 pts · Critical

The remaining file types from GXP-13. Proof: a check on the PC, in Docker. Depends on: GXP-14.

- AC1: Every file of these types loads without a fault.

**GXP-18: Review the pointer casts** · S7 · 8 pts · High

ppu-gcc reports 3,689 pointer and integer cast warnings in 214 files. Proof: a check on the PC, in Docker. Depends on: GXP-15, GXP-16, GXP-17.

- AC1: Each warning is fixed or marked safe with a reason.
- AC2: No pointer passes through s32.

### P4: Boot on the PC (M4)

**GXP-19: Start the main loop** · S8 · 5 pts · Critical · **Done**

Run the host program in ppc64-qemu-test:2. Proof: a check on the PC, in Docker. Depends on: GXP-18.

- AC1: The game starts and makes its memory heaps.
- AC2: It runs 1,000 frames without a fault.

**GXP-20: Read the disc** · S8 · 3 pts · Critical · **Done**

Read files from the user's disc image. Proof: a check on the PC, in Docker. Depends on: GXP-19.

- AC1: The game opens files from the disc image.
- AC2: Compressed files unpack correctly.

**GXP-21: Reach the title screen** · S9 · 5 pts · Critical · **Done**

Use scripted input and the software renderer. Proof: a check on the PC, in Docker. Depends on: GXP-20.

- AC1: Scripted input passes the boot screens.
- AC2: A saved image shows the title.

**GXP-22: Reach a race** · S9 · 8 pts · Critical · **Done**

Use scripted input to start a race with one machine. Proof: a check on the PC, in Docker. Depends on: GXP-21.

- AC1: The race runs for 60 seconds without a fault.

### P5: Boot on the PS3 (M5)

**GXP-23: Install and start the package** · S10 · 3 pts · Critical

The first run of the game on the console. Proof: a check on a real console. Depends on: GXP-7, GXP-22.

- AC1: The package starts.
- AC2: The log shows the boot and the free memory.
- AC3: A person confirms it on a real PS3.

**GXP-24: Show the title screen** · S10 · 5 pts · Critical

The first picture from the RSX. Proof: a check on a real console. Depends on: GXP-23.

- AC1: The title is visible and stays stable for 5 minutes.
- AC2: A person confirms it on a real PS3.

**GXP-25: Use the controller** · S10 · 2 pts · High

Map the DualShock 3 to the GameCube controller. Proof: a check on a real console. Depends on: GXP-24.

- AC1: All GameCube buttons, sticks and analog triggers work in the menus.
- AC2: A person confirms it on a real PS3.

**GXP-26: Exit cleanly** · S10 · 2 pts · High

Return to the PS3 menu. Proof: a check on a real console. Depends on: GXP-24.

- AC1: The game returns to the PS3 menu 5 times in a row.
- AC2: A person confirms it on a real PS3.

### P6: First race and speed (M6)

**GXP-27: Finish a race alone** · S11 · 8 pts · Critical

One machine, Time Attack, Mute City. Missing effects are allowed. Proof: a check on a real console. Depends on: GXP-25, GXP-26.

- AC1: The race runs from the start to the finish.
- AC2: A person confirms it on a real PS3.

**GXP-28: Measure a full race** · S11 · 3 pts · Critical

Log a race with 30 machines. Proof: a check on a real console. Depends on: GXP-27.

- AC1: The log shows frames per second.
- AC2: The log shows the time for game code, graphics thread, RSX and SPU.
- AC3: A person confirms it on a real PS3.

**GXP-29: Tune the largest costs** · S12 · 13 pts · Critical

Use the Melee tuning steps first: state tracking, draw batching, vertex cache, SPU work. Proof: a check on a real console. Depends on: GXP-28.

- AC1: Each change has a before and after measurement on the same course.
- AC2: A person confirms it on a real PS3.

**GXP-30: M6 gate: decide go or no-go** · S12 · 1 pts · Critical

If the speed is not met, accept a lower frame rate, reduce the scope, or end the project. Proof: a written decision or file. Depends on: GXP-29.

- AC1: A written decision is based on the measurements.

**GXP-50: T1: 60 FPS at 640x448** · S12 · 13 pts · Critical · **Done**

The original experience at its own resolution. Set by the owner. Proof: a check on a real console. Depends on: GXP-28.

- AC1: The console log shows 60 pictures in every second of a full race with 30 machines, from the countdown to the finish, on at least 3 courses.
- AC2: No seconds are left out but loading, and the log has no dropped draws.
- AC3: A person confirms it on a real PS3.

### P7: Graphics (M7)

**GXP-31: List the missing effects** · S13 · 3 pts · Critical

The Melee backend logs each GX feature that it does not draw. Proof: a check on a real console. Depends on: GXP-30.

- AC1: A run of all courses and menus logs each unsupported GX feature and where it occurs.
- AC2: A person confirms it on a real PS3.

**GXP-32: Add indirect textures** · S13 · 8 pts · Critical

GX uses them for distortion effects. Proof: a check on a real console. Depends on: GXP-31.

- AC1: Distortion effects match reference images from the original game.
- AC2: A person confirms it on a real PS3.

**GXP-33: Add logic operations and destination alpha** · S14 · 5 pts · High

The Melee backend does not draw them. Proof: a check on a real console. Depends on: GXP-31.

- AC1: Each case in the GXP-31 list matches its reference image.
- AC2: A person confirms it on a real PS3.

**GXP-34: Add screen reads and copies** · S14 · 8 pts · High

The game uses GXPeekZ, GXPeekARGB and GXCopyTex. Proof: a check on a real console. Depends on: GXP-31.

- AC1: Pixel and depth reads work.
- AC2: Shadows, reflections and screen effects are correct.
- AC3: A person confirms it on a real PS3.

**GXP-35: Check each course** · S15 · 5 pts · High

Compare the port with the original game. Proof: a check on a real console. Depends on: GXP-32, GXP-33, GXP-34.

- AC1: Each course is compared with the original.
- AC2: Each difference is fixed or accepted in writing.
- AC3: A person confirms it on a real PS3.

### P8: Sound and movies (M8)

**GXP-36: Play sound effects** · S16 · 5 pts · Critical · **In progress**

Use the Melee AX program on an SPU. Proof: a check on a real console. Depends on: GXP-35.

- AC1: Engine, boost and menu sounds play with correct pitch and position.
- AC2: A person confirms it on a real PS3.

**GXP-37: Find out if the game uses the low-pass filter** · S16 · 3 pts · High · **Done**

Not needed for the USA game: its DSP program 07f88145 has the filter's code but always jumps over it. Only the PAL library gives a voice filter data. Proof: the original program. Depends on: GXP-36.

- AC1: The original program shows whether the filter runs.

**GXP-38: Play streamed music and voices** · S17 · 5 pts · Critical

The game uses CRI ADX and AHX. Proof: a check on a real console. Depends on: GXP-36.

- AC1: Music loops correctly.
- AC2: A 30-minute session has no gaps.
- AC3: A person confirms it on a real PS3.

**GXP-39: Play movies** · S17 · 5 pts · High

The game uses CRI Sofdec. Its speed on the PS3 is unknown. Proof: a check on a real console. Depends on: GXP-38.

- AC1: All movies play to the end with sound in time with the picture.
- AC2: A person confirms it on a real PS3.

### P9: Full game (M9)

**GXP-40: Save and load** · S18 · 5 pts · Critical

Store the memory card on the PS3 disk. Proof: a check on a real console. Depends on: GXP-39.

- AC1: Progress, settings, ghosts and custom machines survive a restart.
- AC2: A failed write does not damage the old save.
- AC3: A person confirms it on a real PS3.

**GXP-41: Check replays** · S18 · 5 pts · High

A replay stores controller input, so small float differences can change it. Proof: a check on a real console. Depends on: GXP-40.

- AC1: 20 replays over 5 courses end with the same time and rank as the race.
- AC2: A person confirms it on a real PS3.

**GXP-42: Check physics against the original** · S19 · 8 pts · High

Compare the port with the original game. Proof: a check on a real console. Depends on: GXP-41.

- AC1: The same recorded input gives the same race time on the port and on the original game.
- AC2: A person confirms it on a real PS3.

**GXP-43: Play every mode** · S19 · 5 pts · Critical

Check the whole game. Proof: a check on a real console. Depends on: GXP-40.

- AC1: Grand Prix, Story, Time Attack, Versus, Customize, Replay and Options each run from start to end.
- AC2: A person confirms it on a real PS3.

**GXP-44: Test long sessions** · S20 · 3 pts · High

Find freezes and memory loss. Proof: a check on a real console. Depends on: GXP-43.

- AC1: A 2-hour session has no freeze and no steady memory loss.
- AC2: A person confirms it on a real PS3.

**GXP-51: T2: 60 FPS at 1280x720** · S20 · 13 pts · High · **Done**

High definition. Starts when T1 has passed. Proof: a check on a real console. Depends on: GXP-50.

- AC1: The game draws at 1280x720, not a scaled 640x448 picture.
- AC2: The T1 test passes at this resolution.
- AC3: A person confirms it on a real PS3.

**GXP-52: T3: 60 FPS at 1920x1080** · S20 · 13 pts · High · **Done**

The final goal. Starts when T2 has passed. Proof: a check on a real console. Depends on: GXP-51.

- AC1: The game draws at 1920x1080, not a scaled picture.
- AC2: The T1 test passes at this resolution.
- AC3: A person confirms it on a real PS3.

### P10: Release (M10)

**GXP-45: Build from clean** · S21 · 2 pts · Critical

Prove that the written steps are complete. Proof: a check on the PC, in Docker. Depends on: GXP-42, GXP-44.

- AC1: A new clone builds the package in Docker with only the written steps.

**GXP-46: Check the package** · S21 · 2 pts · Critical

Check what the release contains. Proof: a check on the PC, in Docker. Depends on: GXP-45.

- AC1: It has no game data.
- AC2: Licence files and credits are included.

**GXP-47: Test with other people** · S21 · 5 pts · High

Use consoles that did not take part in the work. Proof: a check on a real console. Depends on: GXP-46.

- AC1: At least 3 people test it on their own consoles.
- AC2: No crash report is open.
- AC3: A person confirms it on a real PS3.

**GXP-48: Write the player guide** · S21 · 2 pts · Medium

Write for a new player. Proof: a written decision or file. Depends on: GXP-46.

- AC1: It covers installation, disc image, controls, saves and known problems.
- AC2: A new user can follow it.

---

## 5. Activity

| Date | Task | Who | Note |
|---|---|---|---|
| 2026-12-21 | GXP-1 | Claude | Done: reuse levels set for the Melee platform layer (melee-ps3 401e6a2ac). See HANDOFF.md section 4. |
| 2026-12-21 | GXP-2 | Claude | Done: 503 OK, 2 FAIL (decompilation 8da551c26, image ps3dev-latest:latest). See HANDOFF.md section 3. |
| 2026-12-21 | GXP-3 | Claude | Done: 6 risks recorded. See HANDOFF.md section 5. |
| 2026-12-21 | GXP-4 | Claude | Toolchain decided by the owner: PSL1GHT and ps3dev only. Shortcomings go in docs/PSL1GHT-fixes.md. |
| 2026-12-21 | GXP-14 | Claude | Early test: mode(SI) pointers keep a 4-byte layout on GCC 7.2 and 13.2 in a small struct. Not tested on a game struct. |
| 2026-12-21 | GXP-7 | Claude | The owner confirms on a real PS3: the RSX test package (title ID FZGX00099, image fzgx-ps3dev:1) starts and draws the whole test frame correctly. AC1 and AC3 are met. Still open: AC2, the log on the PC. |
| 2026-12-21 | GXP-5 | Claude | Done: decompilation 8da551c26 is merged into decomp/ with its history. A clean clone of this repository still builds 16 files OK in WSL. Game data and build output are ignored. |
| 2026-12-21 | GXP-6 | Claude | Done: old image gives 503 OK, 2 FAIL as in the handoff. New image fzgx-ps3dev:1 (docker/ps3, GCC 13.2, PSL1GHT 939fba25e) gives 505 OK with the boot picture from the disc, 504 without it. ppc64-qemu-test:2 runs, and 8 Melee host tests pass in it. |
| 2026-12-21 | GXP-4 | Claude | Done: the owner approves USA only (GFZE01), single player and split screen without netplay, GPL-2.0-or-later for ps3/ (the root LICENSE is GPLv3, the decompilation is CC0), and the number limits of this plan, with the original 60 Hz target. |
| 2026-12-21 | GXP-7 | Claude | Done: the logging build of the RSX test package ran on the owner's PS3 and its log reached the PC over UDP port 18194: 1920x1080, 0 dropped draws, 0 unknown opcodes, 60 presents a second for 42 seconds. |
| 2026-12-21 | GXP-4 | Claude | The owner sets the bring-up resolution: 640x448, as the original renders, so its picture can serve as the reference. HD comes after that works well, most likely 1280x720 first. ps3/gx already renders 1:1 into a 640x528 surface, the size of the GameCube EFB, and scales only at presentation. |
| 2026-12-21 | GXP-8 | Claude | Done: the platform layer of melee-ps3 401e6a2ac is adapted to F-Zero's SDK headers. All 34 objects of gx, os, dvd, pad, vi, audio and sdk (with 2 game files) compile with no undeclared functions, and both SPU programs build. Threads are new: the SDK's priorities and run queues, one thread at a time, each on its own PS3 thread. Host tests pass: threads with the game's own ADX manager, alarms, the game's heap, shaders, and 355 disc files (116 MB) equal to an independent reader. Each test fails when its code is broken on purpose. The matching build still gives 16 files OK. LICENSE and the notices are unchanged. Not yet adapted: the Melee tests of GX, audio and pads. Nothing here has run on a PS3 yet. |
| 2026-12-21 | GXP-12 | Claude | Found for the link: 5 SDK files are left out because ps3/os replaces them (OSCache, OSContext, OSError, OSInterrupt, OSThread). The game still needs the locked cache calls (LCEnable, LCLoadBlocks, LCStoreBlocks, LCQueueWait) in avsystem.c and avcopy.c. Some game code calls functions without their arguments and relies on values left in registers: fixed in adx_mgc.c, still open for DVDOpen in avsupport.c. The THP functions fn_8003BCE4 and fn_8003BD78 are empty outside the original compiler. |
| 2026-12-21 | GXP-36 | Claude | Risk: the Melee SPU program copies DSP program 4e8a8b21, but F-Zero USA uses 07f88145. The mixer settings and the filter may have another layout, so compare them before using the Melee mixer. Not checked yet. |
| 2026-12-21 | GXP-24 | Claude | The game's GX library now draws through the PS3 renderer, in host tests only. All of its writes to the graphics pipe go through one hook, and the compiled game has no other write to the pipe's address. The test scene uses the game's NTSC mode, 640x448, and its picture is correct in the software renderer: colours, textures, a palette, lighting, skinning, blending, fog and an EFB copy. Three tests pass, and 8 deliberate faults are all found. The matching build still gives 16 files OK. Not run on a PS3 yet. |
| 2026-12-21 | GXP-24 | Claude | Still open in the renderer: the copy filter that softens the interlaced picture has no effect, reads of single EFB pixels (GXPeekARGB, GXPeekZ in background_c.c and enemy_ctrl_c.c) give black and the far plane, and the software renderer of the tests always uses mip level 0. |
| 2026-12-21 | GXP-13 | Claude | The GX library has pointers in its own objects too: the 8-byte user pointer in GXTexObj moved the fields after it and made GXInitTexObj write past the caller's 32 bytes, so palette textures were black. Fixed with PTR32 in types.h, a 4-byte pointer field, and size checks at compile time. So this list must cover structures that files declare in different ways, not only file formats. |
| 2026-12-21 | GXP-10 | Claude | Larger than planned: mathutil.c has about 56 empty functions outside the original compiler, not 24. Others are in mathutil_vec.c (fn_8006FC1C, fn_8006FC5C), avdisp.c (fn_80078538, the 8-weight skinning), the reverb effects and the THP video code. Seven graphics functions of avdisp.c and gxutil.c are now in C, with tests. |
| 2026-12-21 | GXP-49 | Claude | New task. tools/callcheck.py finds 135 calls with missing arguments (87 functions), 215 uses of a result that does not exist (62), 48 declarations with floats in another order (28) and 10 with a float result against an integer (4). Fixed so far: GXInitLightPos and GXInitLightDir. |
| 2026-12-21 | GXP-14 | Claude | The owner approves a 4-byte pointer mode for ps3dev's GCC as an upstream patch, if it is good for the toolchain. A prototype, -mptr32, is about 35 lines. Its test passes in QEMU at every optimisation level, 437 of the game's 500 files compile with it, and pointer cast warnings go from 3,942 to 62. Not done: C++, second builds of the libraries, PSL1GHT itself, and a run on a PS3. |
| 2026-12-21 | GXP-49 | Claude | In progress. 42 declarations with floats in another order are fixed with a macro that the original compiler does not see, and sin, acos, log, log10 and pow pass their arguments. The checker now also finds structures passed by value on one side and by pointer on the other: 54 places in 19 functions, and 9 places with such a result. Left: those, 131 calls with missing arguments, and 196 uses of a result that does not exist. The matching build still gives 16 files OK. The fixes compile, but no test runs these game functions yet. |
| 2026-12-22 | GXP-49 | Claude | All known call problems in the game's files are fixed, except where the called function is still empty (GXP-10). Fixed under TARGET_PS3: the 54 places with a structure on one side and a pointer on the other, the missing arguments that the called function reads, and results that a wrapper dropped. Each missing value was read from the original's instructions before the call. The checker now ignores arguments that are never read, and has a list of the harmless places with the reasons. With seven old faults put back in a copy, it reported six; the seventh did not compile. It now reports only 83 uses of a result from 6 empty maths functions. Matching build: 16 files OK. All host tests pass, but none of them runs most of the changed game functions, and nothing ran on a PS3. |
| 2026-12-22 | GXP-10 | Claude | __cvt_fp2unsigned, __div2i and __shl2i are in C. runtime_test compares the first and the last with the original's instructions, about 1 million cases, and __div2i with 3 values worked out by hand. It showed that a NaN converts to 0xFFFFFFFF, not 0 as ps3_msl_math.h had it (the header comes from melee-ps3). To check: game files that cast a negative float to an unsigned get 0 on the GameCube, but not from GCC. |
| 2026-12-22 | GXP-10 | Claude | Done. All empty maths and assembly functions of the game's files are in C, and a new kind of test checks them: ps3/tests/gekko.c interprets the original's machine code, read from the user's disc when the test runs, beside the port's code. mathutil_test: 110 functions, 484,000 calls, every result the same bit for bit, except that the GameCube replaces denormal results with 0 and a NaN can have other bits. kernels_test: both reverbs, cross talk, chorus, 8-weight skinning, the JPEG decoder and the movie player's two colour converters, which wrote rows and not GX tiles before. 16 of 17 faults put into copies were found; the last was in a function that the test does not run. A search for functions that are empty in the port and not in the original finds only hardware, debugger and unused ones. |
| 2026-12-22 | GXP-10 | Claude | Compiler settings that the game needs, found by these tests: signed char, wrapping integers, and a multiply and add fused within one expression but not across statements. GCC 13 does not have the last, so docker/ps3 now builds the C compiler with upstream/ps3toolchain/gcc-13.2.0-fp-contract-on.patch. Bugs found on the way and fixed: tan was wrong above 45 degrees (so the camera's projection too), acos and pow gave 0 and not NaN for a bad argument (long has 8 bytes), a shift by more than 31 was removed, and floats below 0 became a large unsigned number and not 0 (9 files use F32_TO_U32 now). |
| 2026-12-22 | GXP-10 | Claude | Kept as in the original: the hi reverb's delay is one sample whatever its setting, because the original stores its pointer in the wrong place, and the chorus takes its filter row from the wrong bits. Not the same: the GameCube replaces denormal results with 0 and the port does not; no effect is known. |
| 2026-12-22 | GXP-49 | Claude | Done. With the maths functions in C the checker found 5 more files with floats in another order: phys.c and effect_car.c (lbl_8006D5F0), accessory.c, bg_san.c and cloth.c (lbl_8006D118). They are fixed and tools/callcheck.py reports nothing. Matching build: 16 files OK. |
| 2026-12-22 | GXP-14 | Claude | For the decision on 4-byte pointers before P3: more code that only works with them. avdisp.c allocates its pointer table as count * 4 and THPDec.c uses fixed byte offsets into a structure with pointers. The ADX sound library uses long for 4-byte fields, which -mptr32 does not change. |
| 2026-12-22 | GXP-9 | Claude | Done. All 505 source files are accounted for: 498 compile and the port replaces 7 (6 SDK files, and the loader of the encrypted main module). dsp_task.c needed no change with GCC 13.2. Changed: the boot picture comes from main.dol on the user's disc each time the program starts, not at build time, so the program never holds it. module_test compares it with the disc, byte for byte. |
| 2026-12-22 | GXP-11 | Claude | Done. All modules are compiled into the program, each with entry points and variables of its own. The game's loader is unchanged: it still reads each module's file from the disc and calls OSLink, and ps3/os/module.c then resets that module's variables and returns its entry points. module_test loads all 13 module files from the disc with the game's own code, 12 modes and 3 rounds, and checks the order of the calls and that the variables are fresh each time. It found 6 of 6 faults put into copies. A PS3 link with ps3/melee.ld puts the variables in the right place. The modules' own code does not run in this test, and nothing ran on a PS3. |
| 2026-12-22 | GXP-12 | Claude | Found for the link: the game reads past the end of one variable into the next, at 275 places in 29 files (GCC's -Warray-bounds and -Wstringop warnings; car.c has 62, som.c 30, camera.c 25). It needs the original order and distance of the variables, which GCC and the linker do not keep. Most names hold their original offset (lbl_1_data_1F1D8), so a linker script can put each one back. That is only exact if variables keep their size, so it needs the 4-byte pointers of GXP-14 first. |
| 2026-12-22 | GXP-14 | Claude | More evidence for -mptr32 across the whole game: the 275 places in GXP-12 need the original distances between variables, and an 8-byte pointer in a table moves all that follows. Recommended: make -mptr32 complete enough for the game before P3. |
| 2026-12-22 | GXP-14 | Claude | In progress, with a better method than mode(SI). ps3dev's GCC now has -mptr32 (4-byte pointers and size_t) and -mlong32 (4-byte long), and the game's files and the layer that shares their structures use them. Compared with the same compiler's real 32-bit mode, every structure of the 498 files has the same layout; before, about 20 more differed because long has 8 bytes. The *_cell.c files keep 8-byte pointers for PSL1GHT, and tools/abicheck.py (make abicheck) finds a structure or variable that differs between the two kinds: none does, and it found 2 of 2 faults put into a copy. All host tests pass in the new mode, and the matching build gives 16 files OK. Left: load a model file (AC2), and a run on a PS3. |
| 2026-12-22 | GXP-14 | Claude | Testing the option with GCC's own tests (about 1,650 C programs, in QEMU) found faults in the prototype, now fixed: a compiler crash for 64-bit constants (123 tests at -O0), constructors, thread-local variables and their debug information. Two tests still fail only with -mptr32: they give __builtin_setjmp a buffer of 5 pointers, which is too small. The same tests showed that the patch for -Os, listed as ready, was wrong: a function that keeps a float over a call never returned. It is fixed too. build/gcc-tests.pkg runs the patches' tests on a PS3; it has not run yet. |
| 2026-12-22 | GXP-12 | Claude | ax/DSPCode.c, the program of the GameCube's sound chip, is left out: audio/ax_spu.c replaces it, and both defined axDspSlave. |
| 2026-12-22 | GXP-14 | Claude | On 2026-12-22 the user ran build/gcc-tests.pkg on a PS3 (CECHH00): all 8 tests of the -mptr32, -mlong32 and -Os patches passed. These three are ready to submit, and so is -ffp-contract=on, which only changes generated code and was checked in QEMU. The board has a Patches tab with the state of each upstream fix. |
| 2026-12-22 | GXP-12 | Claude | Done. make eboot (PS3) and make TOOLCHAIN=linux game_host (PC) link the whole game: 0 undefined symbols, 0 duplicates, .got 12 KB, 0 r2off stubs. sdk/stubs.c is the list of the calls that do nothing. The PS3 program has not run. |
| 2026-12-22 | GXP-12 | Claude | tools/layout.py puts 8,111 variables at their original distances from each other, and checks each linked program: 0 are elsewhere. ps3/layout.txt has the offsets, from the matching build. 90 have no place: 65 are not in the original (GCC's switch tables, for example), and 25 are local constants with the same name. Still open: GCC may assume that an access past the end of one variable does not reach the next one, and change the order of such accesses. |
| 2026-12-22 | GXP-12 | Claude | Found and fixed on the way: files had a copy of __OSBusClock and __OSCoreClock each, with the value 0; the game's strlen called itself; sinf with cosf, and malloc with memset, became calls to the system's library; som.c returned the address of a local variable, which GCC makes NULL; the game writes to a string (ja.gmo becomes en.gmo). The game's C library now has names of its own (msl_), and the build fails if the game uses another function of the system's than memcpy and memset. |
| 2026-12-22 | GXP-19 | Claude | First run of the whole game on the PC: it starts, draws 5 frames, loads the strings, the font, bmp_com.tpl.lz and cardata.lz, and stops when the sound starts (see GXP-36). |
| 2026-12-22 | GXP-36 | Claude | The mixer (audio/ax_spu.c, from Melee) reads a voice's parameters as 192 bytes, 16-byte aligned. F-Zero's AX has 236 bytes for each voice, so most are not aligned, and the SPU cannot read them that way. The rest of the structure needs a comparison too. This stops the start of the game, so it comes before GXP-19. |
| 2026-12-22 | GXP-6 | Claude | Development environment brought up to date. WSL: ps3dev nightly-2026-12-18 with PSL1GHT 4c139d963 in /usr/local/ps3dev (GCC 7.2 before, 13.2 now); all 45 samples build. Docker: fzgx-ps3dev:4 and ppc64-qemu-test:6 with the same PSL1GHT. All checks and both links give the same results as before. New upstream finding: entry 16 of docs/PSL1GHT-fixes.md. |
| 2026-12-22 | GXP-6 | Claude | The owner tested the msgdialog patch on a PS3 and opened PSL1GHT pull request 204. The Patches tab has buttons for the PS3 result and the pull request, and saves to plan/patches.js. |
| 2026-12-22 | GXP-36 | Claude | The mixer now does exactly what the game's own sound program does. tests/dsp.c runs that original program (after Dolphin's DSP interpreter, GPL-2.0-or-later), and tests/ax_test.c gives both the same random voices and commands: 120 cases of 12 frames in 13 groups, every buffer and voice the same bit for bit. The SPU program has 41 KB. Not heard on a PS3 yet. |
| 2026-12-22 | GXP-36 | Claude | What F-Zero's program does differently from Melee's: voices of 236 bytes, other mixer bits, samples between the two newest ones, a delay of up to 32 samples between the ears, a compressor for loud frames, and the Pro Logic 2 commands. The filter type of the resampler (type 0) is not there, as no call for it was found in the game. |
| 2026-12-22 | GXP-37 | Claude | Not needed. The original USA sound program has the filter's code but always jumps over it, and the USA library has no filter fields in a voice; only the PAL version has them. |
| 2026-12-22 | GXP-19 | Claude | Done. The whole game runs on the PC with sound: 2,397 frames in 110 seconds, no fault, 0 dropped draws, 200 sound command lists a second and no silent ones. The PC build now plays sound at real speed, and FZGX_HOST_SOUND=file saves it. |
| 2026-12-22 | GXP-20 | Claude | Done. The game opens its files from the disc image, and the compressed ones unpack: the logo, the menus and the name entry screen are drawn from them. |
| 2026-12-22 | GXP-21 | Claude | In progress. With scripted buttons the game passes the logo and the memory card questions and reaches the name entry screen, which looks right in the software renderer. The menu sounds play. Next: finish the name and reach the title. |
| 2026-12-22 | GXP-21 | Claude | Done. A saved image shows the title: the 3D scene, the logo and PRESS START. The name can be entered and registered, the save file is written, and a second start loads it without asking again. |
| 2026-12-22 | GXP-22 | Claude | Done. Scripted buttons go from the title through Grand Prix to Mute City: Twist Road, with 30 machines. One run stayed on the grid while the others raced: 109 seconds of race, 8,593 frames, no fault, 0 dropped draws. In another the player raced at 840 km/h and retired after 49 seconds. Pictures of the course view, the grid and the race look right, less the effects of GXP-24. All on the PC; nothing of this has run on a PS3 yet. |
| 2026-12-22 | GXP-22 | Claude | What stopped the race before: a colour passed as a structure where its address is expected (fn_1_49514, fn_800736C0), text and a float in another order (fn_1_52968, fn_1_4CF3C), and a wrong bit in the C version of the JPEG bit reader, which spoiled the pictures on the course's screens. kernels_test now decodes 6 of those pictures beside the original program: the same bit for bit. |
| 2026-12-22 | GXP-49 | Claude | tools/callcheck.py looks at more: functions with variable arguments, and 8-bit or 16-bit arguments and results. The GameCube's compiler extends these again on the other side; on the PS3 each side trusts the other. 281 declarations had another width than the definition and are fixed. It reports nothing now. Matching build: 16 files OK. |
| 2026-12-22 | GXP-24 | Claude | Still open, seen in the race: indirect texturing, a TEV compare stage and the constant destination alpha are not drawn as on the GameCube. The near plane does not clip on the RSX, as the depth is clamped; the GameCube clips there. |
| 2026-12-22 | GXP-24 | Claude | The three missing effects of the race are drawn: TEV compare stages, indirect texturing and the constant destination alpha. Machines now cast shadows in their own shape, and the machine select screen shows the machine in its dial, which was empty. On the title, in the menus and in a race the renderer reports nothing it cannot draw. prog_test compares 12,000 random TEV setups and 20,000 indirect ones with integer arithmetic; all match, and three deliberate faults are found. All on the PC; not run on a PS3 yet. |
| 2026-12-22 | GXP-24 | Claude | Cost to measure on the console: the RSX cannot blend by one alpha and write another, so a blended draw with a constant alpha is drawn twice, first the alpha alone. In a race that is up to 550 more RSX draws a frame, about a third of all. The heartbeat log counts them as alpha passes. |
| 2026-12-22 | GXP-32 | Claude | Drawn since the work on GXP-24, except the bump alpha and matrices taken from a texture coordinate, which the source does not use. The renderer says so in the log if one comes. Open: reference images and a real PS3. |
| 2026-12-22 | GXP-33 | Claude | The destination alpha is drawn since the work on GXP-24. Logic operations are not. Open: reference images and a real PS3. |
| 2026-12-22 | GXP-22 | Claude | For pictures from the PC build: textures the game copies from the screen once and keeps, such as the 30 shadows, need their frame drawn too. FZGX_HOST_ALSO=from-to does that; without it they show old memory. |
| 2026-12-22 | GXP-23 | Claude | The package is ready for the console. `make pkg LOG_IP=<address>` builds it with the network log. In the RPCS3 emulator it boots with 185 MB free (137 MB after the game's own memory), and a button script drives it from the save question through the menus into a race on Mute City. In 225 seconds there were 0 dropped draws, no silent audio and no crash. This is an emulator on a PC, not a PS3, so the task stays open. |
| 2026-12-22 | GXP-23 | Claude | The first start crashed at its first system call: the linker script was older than PSL1GHT's import tables. melee.ld follows them now, and the link fails if imports are left out. Entry 17 of PSL1GHT-fixes.md has a fix for everyone. |
| 2026-12-22 | GXP-23 | Claude | Speed in the emulator: 60 frames a second in the menus and about 33 at the start of the race with all 30 machines, where the thread that prepares the RSX's commands is busy 75% of the time. Loading converts about 10 MB of textures a second. A PS3 will differ, so its log comes before any work on speed. |
| 2026-12-22 | GXP-23 | Claude | Runs on a real PS3 (CECHH00), checked by the user: the game starts from the package and plays, looks correct, and lighter scenes run at full speed. The console's network log works too, but nobody was listening when it started, so the lines with the boot and the free memory are still to be seen from a console. |
| 2026-12-22 | GXP-23 | Claude | From the console's log, about a minute of play: mostly 50 to 60 pictures a second, with short drops, 0 dropped draws and no silent audio. |
| 2026-12-22 | GXP-23 | Claude | Fixed: music stuck on a short piece of sound while a new scene loaded. The game waited for the graphics in a loop with no system call, and the port can only change threads at one, so the music thread stood still: up to 3.3 seconds on the console. The wait sleeps now and lets the other threads run. In RPCS3 the longest wait went from 2.8 s to 0.05 s, and a search of the recorded sound finds the 0.19 s loop 5 and 6 times before and 0 times after. To be confirmed on the PS3. |
| 2026-12-22 | GXP-23 | Claude | The user first heard no music on the title screen, then it played on the same package. It also played in every emulator run that reached the title. Not treated as a fault. |
| 2026-12-22 | GXP-24 | Claude | On a real PS3 (CECHH00) the title screen shows, checked by the user. One fault: the Green Plant demo had no road. |
| 2026-12-22 | GXP-24 | Claude | Fixed: the missing Green Plant road. Two functions that choose models by distance read their constants from behind another table, where the original compiler had put them. In this build they read zeros, so every model that fades with distance was missing: the road and all the trees. A search of all 497 game objects found no other constant table read this way. Seen in RPCS3; a PS3 check is still needed. |
| 2026-12-22 | GXP-25 | Claude | On a real PS3 the user drove a whole race with the controller. |
| 2026-12-22 | GXP-23 | Claude | From the console's log of that race: 60 pictures a second for most of it, 39 to 53 at the start with 30 machines, and 41 to 43 where most of the course is visible in the final lap. No silent audio. 887 draws were counted as dropped after the finish; the log now separates draws that the game itself hides from real failures. |
| 2026-12-22 | GXP-23 | Claude | Less drawing for the same picture: at the start of the race 900 of 2,100 draws a frame were second passes that only wrote a fixed alpha. Opaque surfaces now need one pass, which removes about 80% of them in a race and 90% in the title demo. The host check drew 729 visible items both ways: no pixel differs in colour, alpha or depth. The gain on a PS3 is not measured yet. |
| 2026-12-22 | GXP-23 | Claude | Open: in a race, one draw a frame uses two textures at address 0. The music can still stop for up to 0.37 s in two places. |
| 2026-12-22 | GXP-50 | Claude | The owner set three speed targets, to be met in order: T1 is 640x448, T2 is 1280x720 and T3 is 1920x1080, each at a sustained 60 pictures a second. The owner calls them M1 to M3; the plan already uses those names. When a target is not met: profile, find the cause, change one thing, measure again. |
| 2026-12-22 | GXP-50 | Claude | Until the PS3 is available again, RPCS3 gives the figures. They compare two builds and find wasted work, but they do not pass a target. |
| 2026-12-22 | GXP-52 | Claude | Duskdega reaches 60 pictures a second at 1080p, but its game runs at 30 Hz and an SPU makes every second picture. F-Zero GX runs its game code 60 times a second, so only part of that method applies. |
| 2026-12-22 | GXP-50 | Claude | A benchmark plays the title demo's races one after the other (`bench.txt` in USRDIR: pictures a course, then the courses) and reports each course's times and slowest pictures. It covers 20 courses, among them both of Sand Ocean. The start of a race with 30 machines is measured apart, as the demo does not show it. |
| 2026-12-22 | GXP-50 | Claude | The next picture is now built while the graphics thread draws the last one. From the console's log before that change, the main thread needs about 16.8 ms a picture at the race start, so it is the limit there. `tools/ppeprof` estimates the PPE's cost of each function in QEMU. Its times are too low for a console: use it to compare two builds only. |
| 2026-12-22 | GXP-50 | Claude | Done to cut that work: textures kept in the RSX's own formats, one pass for additive blends (RPCS3: 5 to 18% less waiting for the RSX), and matrices loaded as floats (ppeprof: main thread 6.4 to 5.5 ms a picture at the race start). One pass for opaque textures gave no gain that RPCS3 can show. |
| 2026-12-22 | GXP-50 | Claude | GCC now lays out the game by counts from a real race and 20 courses (`ps3/profile.tar.xz`). ppeprof at the race start: main thread 5.47 to 4.83 ms a picture, graphics thread 7.12 to 6.37 ms. RPCS3 on courses 15, 10 and 26, two runs of each build: main thread 6 to 7% less, graphics thread 9 to 14% less. Record the counts again before a release: changed code has none. |
| 2026-12-22 | GXP-50 | Claude | The profile brought out seven local buffers in the game that are too small for what is written to them. They can overwrite saved registers, and two of them crashed the game. All seven have the right size in the port. A check of every saved register then found no more in a full race and on the 20 courses. |
| 2026-12-22 | GXP-50 | Claude | The graphics thread skips checks for registers that did not change (ppeprof at the race start: 6.4 to 5.6 ms a picture), and the game scales material colours in integers (main thread 5.07 to 4.96 ms). Four self checks found no difference over a race. |
| 2026-12-22 | GXP-50 | Claude | The game now uses three SPUs: sound, vertices, and a new one that reads the GX commands. That one passes on only the register writes that change something: 60% of them in the demo races. Random streams give the same draws both ways (210,000 compared), and so do 25 pictures on 4 courses. ppeprof: graphics thread 5.68 to 5.22 ms a picture at the race start. RPCS3 shows no gain: its graphics thread takes 3 to 7% longer with the reader. Only a console can decide. |
| 2026-12-22 | GXP-50 | Claude | For the next console session: the package is `build/fzgx.pkg`. The file `options.txt` in USRDIR takes `no-reader` (the graphics thread reads the commands) and `no-overlap` (the game waits for each picture's drawing). Run the benchmark (`bench.txt`: `900 15,10,26`) with no options, then with each one, and the race start once with and once without the reader. |
| 2026-12-22 | GXP-50 | Claude | The port has an options menu: SELECT, or Z and START on a GameCube pad. The game stands still while it is open, but its sound goes on. It has three options so far: the SPU command reader (off at first), frame overlap (on) and a panel with the frame rate and times. They change at once, also in a race, and are kept in `options.txt`. Checked in the host build and in RPCS3; not yet on a PS3. |
| 2026-12-22 | GXP-50 | Claude | The tests of the live switch found an old fault from the Melee port's code: the game could wait forever for room in the command ring if the graphics thread emptied it at the wrong moment. A test with an added delay hangs the old code each time, and not the new code. |
| 2026-12-22 | GXP-50 | Claude | For the next console session, in place of the earlier note (`no-reader` and `no-overlap` are gone): set the options in the SELECT menu. Run the benchmark (`bench.txt`: `900 15,10,26`) with the menu's first settings, then with SPE commands on, then with frame overlap off. Watch the race start with SPE commands off and on, with the times panel shown. |
| 2026-12-22 | GXP-50 | Claude | Materials are recorded once and replayed: the original setup ran for each of about 900 materials a picture. ppeprof: main thread 4.95 to 4.56 ms a picture at the race start, 3.80 to 3.31 ms in the race intro. RPCS3, main thread: 7 to 10% less on courses 15, 10 and 26. The registers at each draw are the same as before in 1,135 demo race pictures on 20 courses. Not yet on a PS3. |
| 2026-12-22 | GXP-50 | Claude | Open: course 25 of the benchmark does not always give the same pictures. In about 1 run of 7, the last part of its first picture has 44 fewer draws. The build before the material change does it too, so something in the game there depends on timing. The cause is not known. |
| 2026-12-23 | GXP-50 | Claude | GX writes that change nothing are left out: in a race 85% of the texture matrices, 54% of the position matrices and 87% of the TEV colours were already loaded. ppeprof, a picture: graphics thread 4.97 to 4.61 ms at the race start and 5.29 to 4.75 ms in the intro; main thread unchanged at the start (4.56 and 4.59 ms), 3.31 to 3.18 ms in the intro. The registers at each draw are the same as before in 1,135 demo race pictures; two self checks found no difference in 250,000 cases each. Not yet on a PS3. |
| 2026-12-23 | GXP-50 | Claude | For the next console session: build/fzgx.pkg has the options menu, the recorded materials and the skipped writes. First the race start with the times panel, with SPE commands off and then on. Then the benchmark (bench.txt: 900 15,10,26) with the menu's first settings, with SPE commands on, and with frame overlap off. |
| 2026-12-23 | GXP-50 | Claude | On the PS3, a race on Mute City runs at 59.94 FPS nearly throughout, seen by a person and in the log. The start with all 30 machines falls to 52 FPS for about two seconds (SPE commands on). There the main thread works 10.6 ms a picture and the graphics thread 13.6 ms on average, both under the 16.7 ms limit, so single long pictures are the likely cause. The averages cannot show them. T1 is not met yet. |
| 2026-12-23 | GXP-50 | Claude | The heartbeat now logs each picture that misses a retrace, with the time of each part of the game's frame and of the drawing (ps3/os/late.c). It works in RPCS3. For the next console session: the race start with SPE commands off, then on. |
| 2026-12-23 | GXP-50 | Claude | Correction to the note on the race start: the log of late pictures shows no long picture there. On the PS3 the game's thread works a steady 8.5 to 10 ms, but each picture takes about 19.2 ms, so it starts about 2.5 ms later after each retrace until it misses one: about every fifth retrace. It starts on time when the GP thread is idle at the retrace. So the wake-up seems to wait for the GP thread. The cause is not proven yet. |
| 2026-12-23 | GXP-50 | Claude | A test of that is in build/fzgx.pkg: the option FAST WAKE-UP (on at first) runs the interrupt threads and the game's thread before the GP thread. The log has the time from each retrace to the game. In RPCS3 it is about 0.1 ms with the option on and off, so only a console can decide. SPE commands are on at first now: on the PS3's starting grid the GP thread needs 6.0 us a draw with them and 7.1 us without. |
| 2026-12-23 | GXP-50 | Claude | PS3 and RPCS3 in matched scenes (Mute City, SPE commands on), ms a picture. Course introduction: main thread 4.7 to 6.4 and 1.1 to 1.5, GP thread 3.6 to 7.8 and 1.1 to 2.4. Starting grid: main thread 7.3 and 1.7, GP thread 11.1 and 3.4. So the PS3 takes 3 to 5 times as long. |
| 2026-12-23 | GXP-50 | Claude | Open: the course introduction on the PS3 has 2 or 3 stops of 30 to 60 ms, when a new view brings about 100 display lists to convert in one picture (0.6 ms each). A limit of 8 KB of lists a picture was tried on the host and taken out: it spreads the work over about a second, and the cost of the unconverted lists was not measured. Better: convert them while the course loads, or on an SPU. |
| 2026-12-23 | GXP-50 | Claude | For the next console session: the start of a Mute City race with FAST WAKE-UP on, then again with it off (SELECT menu), with the logger running. |
| 2026-12-23 | GXP-50 | Claude | Open: one host run in ten drew course 17 differently from picture 2453 on (61 fewer draws). Older builds did not in 12 runs, so a fault in the new code is not ruled out; it looks like the timing variation known from course 25. |
| 2026-12-23 | GXP-50 | Claude | The stops of 30 to 60 ms in the course introduction: found and fixed on the host. Once 4,096 display lists had been converted, each new one read the whole table of lists (500 KB) for entries that were not there to find. Modelled time of the list calls in that scene: 820 to 211 us a picture. This replaces the plan to convert the lists while the course loads. It needs a check on the PS3. |
| 2026-12-23 | GXP-50 | Claude | Drawing thread: the last 256 texture lookups are kept by their registers, and what a draw of a cached display list reads is in one cache line, with the next list's fetched ahead. Modelled: 3.50 to 3.23 us a draw on the starting grid, 3.37 to 3.08 us in the course introduction. The gain of the fetch ahead is not in the model, and none of this has run on a PS3. All 1,135 race pictures compared on 20 courses are the same as before. |
| 2026-12-23 | GXP-50 | Claude | Next console session, with build/fzgx.pkg: the Mute City start with FAST WAKE-UP on, then off (SELECT menu, about 15 s after GO each); whether the stops in the course introduction are gone; then the benchmark (bench.txt: 900 15,10,26). Look at reflections, shadows, the Green Plant road and the opening movie. |
| 2026-12-23 | GXP-50 | Claude | PS3 result, one lap of Mute City with FAST WAKE-UP on: the course introduction had no late pictures, so the stops of 30 to 60 ms are gone. After GO two seconds were at 56 and 58 FPS (6 late pictures); the rest of the lap was at 60. Before, the start fell to 52. The game's thread still starts up to 6.9 ms after the retrace in those two seconds, so the thread priorities are not the whole cause. FAST WAKE-UP off was not measured. |
| 2026-12-23 | GXP-50 | Claude | Fixed: Quit in the race's menu stopped the game with a black screen. Not caused by FAST WAKE-UP. The first picture of the menu module (sel) reads memory from before its course table, as no sub-mode is set yet. On the GameCube that is the module's block for its variables, which OSLink clears; the port's OSLink did not clear it, so data of the race was called as functions. It is cleared now, for every module, and module_test checks it. Race, quit, race, quit works on the host and in RPCS3. It needs a check on the PS3. |
| 2026-12-23 | GXP-50 | Claude | Quit in the race's menu works on the PS3: back to the menu, and a second race after it. Seen by a person, with nothing wrong in the picture or the behaviour. |
| 2026-12-23 | GXP-50 | Claude | PS3, FAST WAKE-UP on and off, one start of Mute City each: the slowest second after GO is 54 FPS on and 55 off, and both course introductions stay at 60. Off, the late pictures come when the game's thread starts 6 to 9 ms after its wake-up. On, it mostly starts in time, but the drawing thread needs 14.4 ms a picture, not 12.0, and the game waits about 7 ms for it. The order of the two threads only moves the delay, so the start needs less work in them. Next: the drawing thread's vertex and texture work, and the game's step of 9 to 10 ms. |
| 2026-12-23 | GXP-50 | Claude | SPE commands are no longer an option: an SPU always reads the graphics commands first. The GP thread still reads them if the SPU does not answer. An old options.txt with the setting is accepted, and the setting ignored. |
| 2026-12-23 | GXP-50 | Claude | FAST WAKE-UP is taken out, as it did not help: the threads have their earlier priorities again (interrupts and the GP thread 1001, the game's threads 1100). The log of late pictures stays. The options left are FRAME OVERLAP and PERFORMANCE. |
| 2026-12-23 | GXP-50 | Claude | The drawing thread writes the frequent RSX commands itself (gx/rsxcmd.h), not through librsx: about 20,000 calls a picture after GO, which the profiles on the PC did not show, as the test device there has none. A new host test, rsxcmd_test, compares 120,000 commands with librsx's own code, word for word: no difference. Their gain is only known after a PS3 test. |
| 2026-12-23 | GXP-50 | Claude | A draw with the vertex layout of the last one sends one base offset (RSX method 0x1738), not up to 16 attribute offsets. Modelled at the race start, per picture: 0.30 to 0.08 ms. The command buffer and the indices in the ring are cleared in the cache before they are written, so the PPE does not read their old contents from memory, and only one draw in 7 is timed. 752 race pictures on 16 courses equal the references, and 1.1 million attribute checks show no difference. (Full races differ from run to run, so they cannot be compared; two ran without an error.) Courses 25, 27, 28 and 29 took the known other variant in one run; three more runs equal the reference. A race runs in RPCS3. To check on the PS3. |
| 2026-12-23 | GXP-50 | Claude | PS3 result, one Mute City start with the direct RSX commands: a draw after GO takes 4.8 to 5.1 us, not 5.5 to 6.5. The slowest two seconds after GO are at 58 and 57 FPS in the log (56 seen on the screen), before 54 or 55. The rest of the drive is at 60, but for one late picture 17 seconds after GO. No fault was reported with the vertex base offset, so it works on the PS3. |
| 2026-12-23 | GXP-50 | Claude | Why the start still drops pictures, corrected: with the drawing thread first, the game's thread starts 6.6 to 8.5 ms after its wake-up, when the last picture is drawn. With FAST WAKE-UP it ran first and then waited 6.7 to 7 ms for the drawing. So the two take turns, as if on one hardware thread, although the PPE has two. Probably lv2 gives the woken thread the busy one; not proven. A new option, STAY AWAKE (on at first), lets the game's thread wait without sleep while the drawing thread works, and take the retrace itself. thread_test runs with it off, on and changing. It works in RPCS3, which does not show the problem. Next console session: a Mute City start with STAY AWAKE on, then off. |
| 2026-12-23 | GXP-50 | Claude | PS3 result, a Mute City start with STAY AWAKE on: no gain. The slowest seconds are at 59, 54 and 59 FPS, and the game still starts 6.4 to 7.3 ms after the retrace in late pictures. The idea that lv2 holds up the game's thread was wrong; STAY AWAKE is taken out. |
| 2026-12-23 | GXP-50 | Claude | The cause of the dip at the start: the video on the screens over the start line. The game decodes one JPEG of 128x128 for each picture, in a thread of low priority. The original interrupts that thread at any point. The port's scheduler (ps3/os/thread.c) switches only at an OS call, so the game waited for the end of the decoding, and this took it past the retrace once its own work grew long. Found with a new line in the log: how long each game thread waits for its turn, and how long it keeps it. |
| 2026-12-23 | GXP-50 | Claude | The video is now decoded on an SPU (ps3/gx/jpegspu.c, 136 KB with its buffers), with the game's own decoder compiled as it is but for one table that needs an aligned address. The thread remains for a console where the SPU does not answer. RPCS3, 361 pictures decoded on both sides: about 17 bytes of 65536 differ, by 2 at most, from the SPU's rounding. 720 pictures in two races with a quit between: all ready for the next frame. Not measured on the PS3 yet. Next console session: a Mute City start. |
| 2026-12-23 | GXP-50 | Claude | For later: nucleus-ps3 (ps3dev) runs its SPU work as short jobs on a libspumars queue, so that many kinds of work share the SPUs. The port gives each program an SPU of its own and so reserves 4 of 6, which is not the same as using them: the video's decoder works for about 7 seconds at the start of a race and only waits after that and in the menus. Its SPU is free for other work then, and is the first candidate for a shared queue. How busy the other three are is not measured. A queue is worth a try when more work moves there for T2 and T3. Its licence is MIT since 2026-12-23 (shagkur added it for this), so its code may be used in ps3/ with its copyright and licence text kept. |
| 2026-12-23 | GXP-50 | Claude | PS3 result with the start line's video on an SPU: the hitch at the start is gone, by the log and by the tester. Mute City, a full race with 30 machines: 60 pictures in each of 85 seconds and none late. Casino Palace, about one lap, until a fall off the course: 60 in each of 67 seconds and none late. The game's thread takes 10.9 ms at most in a second's mean, the drawing thread 10.3. All 840 pictures of the video were decoded; 2 were not ready for the next frame. Late pictures remain only at scene changes and loading. T1 has 1 of its 3 full races; two other courses are left, Sand Ocean among them. |
| 2026-12-23 | GXP-50 | Claude | T1 has passed. The owner played the five races of the Ruby Cup on the PS3 (CECHH00) and confirmed the speed. The console's log agrees: no dropped draws, and seconds below 60 pictures at loading, scene changes and course introductions. Beside those, a few single seconds of 59 were not traced one by one. |
| 2026-12-23 | GXP-50 | Claude | The game stopped on a black screen after the cup's results. The winner's interview asked for a texture file with a wrong name when the winner's machine has another colour than the first: the original leaves out an argument, and our build got a random number. Fixed, and checked in RPCS3 with the old and the new code. |
| 2026-12-23 | GXP-50 | Claude | Lightning's walls turned solid green. A material with both fog and texture distortion read the fog's values as the distortion's, and the reverse. Fixed, and checked in RPCS3. |
| 2026-12-23 | GXP-50 | Claude | Sand Ocean was blurry close to the machine. The game reads the depth of 66 points of the picture to limit the heat shimmer to the distance, and our function always answered "far away". The RSX now copies the depth to main memory while the game asks for it. In RPCS3 the picture is sharp in front of the machine. RPCS3 needs its option "Write Depth Buffer" for this. This needs a check on the PS3. |
| 2026-12-23 | GXP-50 | Claude | A cause of the short crackles in the sound is fixed. After a late moment the sound program could play the last 5 ms again and leave out the next 5 ms, as it did not wait for the game to name the next buffer. A new test of a plain tone had 720 breaks before and has none now. The log counts these moments, so a race on the PS3 can show whether other causes remain. |
| 2026-12-23 | GXP-51 | Claude | For T2 the short SPE jobs go to one shared queue with libspumars, part of our toolchain. An SPE is then free as soon as its job ends. The start line's video decoder is the first job. Sound and the command reader keep their own SPEs. The load of each SPE is measured first. |
| 2026-12-23 | GXP-51 | Claude | The SELECT menu has RESOLUTION: 640X448, the default, or 1280X720. At 1280x720 the RSX draws every pixel of that size; the picture is not enlarged. The game's own 16:9 mode goes on with it, for the views, the menus and the text, and the saved setting stays as it was. The change works during a race, in both directions. Copies of the picture to textures (shadows, heat shimmer) have the larger size too. |
| 2026-12-23 | GXP-51 | Claude | A picture in the game's own 16:9 mode, chosen in the game's options, now fills a 16:9 screen at 640x448 too. Before, it was shown at 4:3. |
| 2026-12-23 | GXP-51 | Claude | PERFORMANCE shows a third time, RSX: how long the graphics chip works on a picture, without its waits. The log and the benchmark have it as well. In RPCS3 the number includes the emulator's own work, so only the console's number counts. |
| 2026-12-23 | GXP-51 | Claude | Checked: all host tests, with the test scene at both sizes; in RPCS3 the menus, a Mute City race with the size changed in it, Sand Ocean and Lightning at 1280x720. Not checked: split screen at 1280x720, the 16:9 mode at 640x448, and anything of this on the PS3. |
| 2026-12-23 | GXP-51 | Claude | Next console session, with build/fzgx.pkg and PERFORMANCE on. First at 640x448, the four repairs: the end of a cup, Lightning's walls, Sand Ocean's shimmer, the sound. Then the same courses at 1280x720. An RSX time above 16.6 ms with GAME and DRAW below it means that the graphics chip is the limit. |
| 2026-12-23 | GXP-50 | Claude | The four repairs work on the PS3 (CECHH00). The owner played the whole Ruby Cup at 640x448: no wrong pictures, no slowdown, no crackle, and the interview led back to the main menu. The log of 14 minutes has no dropped draws and no silent sound periods. Seconds below 59 pictures are at loading and scene changes, and one hitch of about 0.1 s at each finish line, where the result screen's files load. |
| 2026-12-23 | GXP-51 | Claude | The RSX's time at 640x448 on the PS3, a picture: median 7.4 to 8.5 ms in the five races, most 11.8 ms (Sand Ocean; the mean of one second). The limit is 16.6 ms. 1280x720 has 3.2 times the pixels, so the graphics chip will probably be the limit in the heaviest places. The console shows 1920x1080, so the last step enlarges the 1280x720 picture there. |
| 2026-12-23 | GXP-51 | Claude | Also checked at 1280x720 in RPCS3, with test builds: the interview after a cup, and four players' views in one race. Both are right. A true game with several players is not tested yet. |
| 2026-12-23 | GXP-51 | User | The whole Ruby Cup at 1280x720 on the PS3, called flawless in performance. The RSX's time a picture: median 7.5 ms, 95% under 9.2 ms, most 11.6 ms. The run before had a median of 16.7 ms and up to 30.7 ms. Short shaders, tiled memory, ZCull and one full-screen copy less a picture made the difference. The dips left were at course loads. |
| 2026-12-23 | GXP-52 | User | First 1920x1080 on the PS3. Mute City stays at 60 (RSX median 9.3 ms, most 12.7 ms), Casino Palace too (11.8 and 15.4 ms). Sand Ocean loses one to three pictures a second in one dusty corner of each lap (up to 16.7 ms, the mean of one second). |
| 2026-12-23 | GXP-52 | User | Parked in that corner in a time trial, RSX a picture: 17.2 ms. With one thing off at a time: ZCull 17.7 ms, short shaders 22.3 ms, tiled memory 40 ms. So the memory's bandwidth is the limit there: pixels written and blended, more than the work on each. Quitting to the XMB with tiled memory in use is clean. |
| 2026-12-23 | GXP-52 | Claude | Lesson: the GameCube blends inside its chip, so the game draws even the track and walls with blending on, and it can write a constant to the picture's alpha while it blends. The RSX reads memory for each blend, and has no such constant, so we drew each sheet of dust twice. |
| 2026-12-23 | GXP-52 | Claude | SOLID DRAWS: no blending where a material's alpha is 1 at every pixel. The picture is the same bit for bit in the PC renderer. HAZE AND GLASS, the first choice of ORIGINAL or NATIVE: NATIVE mixes the constant in by the material's own alpha, in one pass. In a dusty picture 6.4 screens of pixels became 4.5 and the picture did not change; in Aeropolis a few pixels at the engines' glow did. |
| 2026-12-23 | GXP-52 | Claude | The SELECT menu has a GRAPHICS page for these. Checked: all host tests, and the menu and Sand Ocean at 1920x1080 in RPCS3. Not yet run on the PS3, so the time saved is not known. |
| 2026-12-23 | GXP-52 | User | ORIGINAL means the game's own picture, not its own method: a change that leaves the picture the same is in both modes. Native comes first: no work on making a GameCube interface faster where a native form is to replace it. |
| 2026-12-23 | GXP-52 | Claude | Whole Ruby Cup at 1920x1080 on the second PS3, a picture: game thread 8.5 ms (median), graphics thread 5 ms, about 800 RSX draws, of which some 520 are display lists. All lists come from the model functions of avdisp.c, so a native renderer can take over there. |
| 2026-12-23 | GXP-52 | Claude | docs/native-design.md: how the port is to use the PS3, and the order of the work. A converter on the PC makes a pack of native models, materials and textures from the user's disc image. SPEs share short jobs on one libspumars queue; sound keeps its own. The game's simulation stays on the PPE, as an SPE rounds numbers another way. |
| 2026-12-23 | GXP-52 | Claude | Step 1 is done: with PERFORMANCE on, the log has the RSX's time for each kind of work (solid, haze, clear, shimmer, flat, copies, show). It works in RPCS3, where the numbers do not count. SOLID DRAWS, SHORT SHADERS, TILED MEMORY and ZCULL are always on and no longer in the menu; options.txt can still turn them off to measure them. |
| 2026-12-23 | GXP-52 | User | Ambition after 1080p: a locked 60 with antialiasing on top, with a choice of ways in the GRAPHICS menu (MSAA, SSAA, FXAA or SMAA on SPEs, perhaps TAA). And a HUD at whole multiples of its size, by groups, so that it is sharp without larger textures. |
| 2026-12-23 | GXP-52 | Claude | Both are in docs/native-design.md, after the native renderer. First to try: MSAA 2x on the RSX, and MLAA or SMAA on the SPEs. The HUD is laid out on 640x480 units, 2.25 pixels each at 1080 lines; at exactly 2 it is sharp and 89% of its size. Nothing is measured yet. |
| 2026-12-23 | GXP-52 | Claude | GRAPHICS has two more choices. RACE DISPLAY draws the race's HUD at exactly 2x2 pixels a texel at 1920x1080, 89% of its size, smooth or sharp. ANISOTROPIC gives 2 to 16 samples; ORIGINAL now follows the game's own 4 on a few textures, which the port ignored. Both work in the PC renderer or RPCS3. Their cost needs the PS3. |
| 2026-12-23 | GXP-52 | Claude | A wish for later, in docs/native-design.md: 4:3 or 16:9 at any resolution from the overlay, with only that shape drawn (960x720, 1440x1080), and 480 lines at full width in 16:9. |
| 2026-12-23 | GXP-52 | Claude | PS3 at 1920x1080. Mute City with 16X anisotropic: RSX 9.6 ms median, 10.9 at 95%, never over 16.6 in the race. Sand Ocean, parked at a harder angle than before: 17.7 ms with 16X, 17.1 with NONE; the solid draws, which it is for, 2.4 against 1.6. HAZE AND GLASS: haze 0.35 ms ORIGINAL, 0.19 NATIVE. At that angle the see-through draws take 10.4 of the 17.7 ms, showing the finished picture 2.4, the game's copies 1.4, shimmer 1.0. |
| 2026-12-23 | GXP-52 | Claude | The screen shows the game's picture itself when it has the screen's size and shape, not a copy. All full-size pictures are from one pool, which never gives out one that the screen shows. RPCS3 at 1920x1080: 0.1 ms in place of 2.3 to 2.8. The PC renderer's picture is the same, and a race there never drew into a picture on the screen. On the PS3 the copy took 2.4 ms; this needs a check there. |
| 2026-12-24 | GXP-52 | User | The screen shows the pictures themselves on the PS3 without a fault. Showing one takes 0.1 to 0.5 ms, before 2.4. Parked in the dusty corner of Sand Ocean with 16X: about 16.2 ms and 55 to 59 FPS, of which see-through draws take 10.5. A saved replay of the cup race, in the game camera, is the test from now on: 7.0 ms median, 12.1 at 95%, 16.8 in the worst second (50 FPS, see-through draws 11.7), 15 late pictures. |
| 2026-12-24 | GXP-52 | Claude | The cost of that corner is up to 15 clouds of dust just in front of the camera, each often larger than the screen. They ignore depth, and their blend can be done in any order, so the RSX now joins them in a picture of a quarter of the size, across and down, and lays it over the screen once. In a dusty picture at 1920x1080 on the PC, the see-through draws without depth writes went from 7.7 screens of pixels to 0.5; 99.7% of the values are within 3 of 255. Not yet run on the PS3; RPCS3 shows no fault, but no thick dust was seen there. |
| 2026-12-24 | GXP-52 | User | PS3, the same replay at 1920x1080 with 16X, with the joined dust: the slowdown is gone and the dust looks natural. The dusty corner takes 8.2 ms, before 16.8 (see-through draws 2.6, before 11.7), at 60 FPS. Over the whole replay: 7.0 ms median, 12.4 in the worst second, and no late picture after the first two seconds (2 there). Two seconds had some 5 ms more for showing the picture, with none late; this is taken for a fault of the timer, not confirmed. |
| 2026-12-24 | GXP-52 | User | PS3 at 1920x1080 through the next cup. The machine settings menu takes 13.5 to 13.9 ms, Big Blue loses pictures (12.5 ms median, 16 late in the race), and Port Town Long Pipe falls to 14 to 17 FPS for 12 seconds on the grid. |
| 2026-12-24 | GXP-52 | Claude | Causes: the menu copies two large pictures (5.2 ms). The grid needs more than the 512 textures we kept, so about 100 were converted again each picture. Big Blue's water runs 35 instructions on up to a whole screen. Now: 4096 textures; a large copy that clears takes the memory itself, with nothing copied; the portraits of a race are copied once, not twice; fog in 6 instructions, not 10; the water in about 20. On the PC the pictures differ by 1 of 255 at most. Not yet run on the PS3. |
| 2026-12-24 | GXP-52 | Claude | A rare freeze is fixed: the command reader said it had read everything with its last registers half sent, and the GP thread then slept for good. Nearly half of the runs of fe_test hung on a loaded PC; now none of 48. |
| 2026-12-24 | GXP-52 | Claude | tools/drawaudit.py finds drawing that may be needless, over the demos of 20 courses. The most: layers of engine glow close to the camera (Sand Ocean Lateral Shift, 6 of 8.6 screens of pixels), the fences of Lightning (33 instructions), and Big Blue's sky, which the game draws twice. Pixels with an alpha of 0, 7 % of all, no longer touch memory. |
| 2026-12-24 | GXP-52 | Claude | The layers of an engine's flame, up to 21 behind each engine, are added up at a smaller size when they cover more than 1.5 screens, and laid over the picture once. Sand Ocean Lateral Shift at its worst: 6.5 screens of additive pixels, now about 3.8. The largest difference is 3 of 255. Not yet run on the PS3. |
| 2026-12-24 | GXP-52 | Claude | Big Blue has a sky for the camera above the water and one for below, and shows both near the start. Their dome is now drawn once: 0.4 screens less, and every pixel the same. Not yet run on the PS3. |
| 2026-12-24 | GXP-52 | Claude | A trial: GRAPHICS, TEXTURES IN puts the game's textures in 64 MB of main memory, so that the RSX's own memory is for the picture. Off at first. The PC renderer gives the same pictures, and RPCS3 runs it at 1920x1080. Whether it is faster only the PS3 can say. |
| 2026-12-24 | GXP-52 | Claude | What could be thrown away before the RSX sees it (tools/lostwork.py, 15 pictures of 8 courses' demos): 56 % of the draws, with 51 % of the vertices, shade no pixel. 40 % of the draws are not even hidden, but outside the picture, facing away or too small. Of the pixels, 14.5 % are solid ones that a later solid draw covers: 2.2 % in draws covered whole, 12.3 % in others, which drawing near things first would save. See-through draws that change nothing: 0.1 %. |
| 2026-12-24 | GXP-52 | User | PS3, a Sand Ocean Surface Slide replay at 1920x1080 with 16X, twice, compared second by second (114 s). RSX with the textures in its own memory: 7.04 ms mean, 10.1 at 95 %, 11.2 in the worst second. In main memory: 7.01, 9.9 and 11.1. No difference: reading textures is not what limits this course. Main memory can hold them at no cost, which leaves the RSX's own for antialiasing. |
| 2026-12-24 | GXP-52 | User | PS3 at 1920x1080 with 16X. Machine settings: 10.2 ms, before 13.5 to 13.9; copies 2.7, see-through 2.8, 2D 2.5, solid 2.1. Machine select: about 11 ms. Big Blue Drift Highway, a whole race: RSX 10.5 ms median (12.5 before), 12.0 at 95 %, 12.3 in the worst second, no late picture until the finish (one there). Its flyover before the race still has 48 late pictures in 13 seconds: 2,700 draws a picture, some 15 ms of the graphics thread, with 12 to 14 ms of the RSX. |
| 2026-12-24 | GXP-52 | User | PS3 at 1920x1080 with 16X, Port Town Long Pipe, a whole race: the fall to 14 to 17 FPS on the grid is gone. RSX 7.2 ms median, 9.2 at 95 %, 9.9 in the worst second. 3 late pictures in 172 seconds, all within 4 seconds of the start: there the game takes 11 to 13 ms a picture (once 23) and the graphics thread about 12, so the PPE is the limit, not the RSX. No visual faults seen there or on Big Blue. |
| 2026-12-24 | GXP-52 | Claude | An SPE now drops the parts of models that are outside the picture, before the graphics thread or the RSX sees them (ps3/gx/fe_unseen.h, fespu.c). The GP thread makes a box around each display list when it converts it; the SPE tests the box against the view, and draws as before when any memory behind it was written since. On the PC every list called unseen was drawn anyway in 8 courses' demos and the menus: none had a pixel. 200,000 random boxes: none wrong. Pictures with and without differ no more than two runs of the same setting. 13 to 66 % of the lists go, by course. RPCS3 at 1920x1080, Big Blue's demo: graphics thread 0.87 ms median, before 1.32; register writes 3,530 a picture, before 5,310; the SPE works about 0.5 ms more at most. Not yet run on the PS3. TEXTURES IN is no longer in the menu. |
| 2026-12-24 | GXP-52 | User | PS3 at 1920x1080 with 16X, with the parts outside the picture dropped on an SPE. Big Blue's flyover: 3 late pictures, before 48. Big Blue's race: one hitch, at the finish. Port Town Long Pipe: none late, before 3, and the dip at its start is gone. The cup's other two races: 1 to 3 single hitches each, where the game's own step takes 16 to 20 ms on the PPE. Machine settings still 10.2 ms, machine select 11.1. |
| 2026-12-24 | GXP-52 | Claude | Clears of the picture now wait until something is drawn or read there, and a later clear takes its place out of those that wait; the game's own full wipes are clears too, not quads. Machine settings: 6 smaller clears a picture, before about 10. The PC renderer gives the same pictures there and on two courses. RPCS3 runs the title and Green Plant at 1920x1080. Not yet run on the PS3. |
| 2026-12-24 | GXP-52 | Claude | 98 messages about the memory card now say HDD. Still to do: the pictures SLOT-A and SLOT-B in the garage's list of emblems, and hiding slot B, now called Unused. |
| 2026-12-24 | GXP-52 | Claude | Flat quads go to the RSX without the parts where their texture is clear, in any scene, where such pixels change nothing (ps3/gx/cut.c). The machine select screen at 1920x1080 on the PC: 4.8 screens of shaded pixels, before 7.2 (from an unfinished picture). At 640x448, menus and three courses are the same to 1 of 255, but for what differs between any two runs. RPCS3 runs it at 1920x1080. options.txt: cut=0 turns it off. Not yet run on the PS3. |
| 2026-12-24 | GXP-52 | Claude | Message boxes are drawn at exactly 2x2 pixels a unit at 1920x1080, whatever RACE DISPLAY says, and are no longer stretched wide: save messages, the pause menu and its question, "Save changes?", customize and shop questions. RPCS3 shows the save message, the pause menu, its question and "Save changes?" right; the others are not seen yet. |
| 2026-12-24 | GXP-52 | User | The boxes look better and much more natural at 89% of their size at 1080p, even apart from the whole pixels. |
| 2026-12-24 | GXP-52 | Claude | The race's map has its outline again. The port turned the address of the course's map texture into a pointer twice, so only P1 and COM were drawn. Seen on Mute City in RPCS3 at 1920x1080. |
| 2026-12-24 | GXP-52 | Claude | RACE DISPLAY is 2X SMOOTH by default, and now also covers the map, the company logos at the start and the title's logo, prompt and copyright line. Its key in options.txt is race_display, so an old saved choice does not hold it back. Seen in RPCS3 at 1920x1080. |
| 2026-12-24 | GXP-52 | User | 2X SMOOTH is to be the default at 1080p. The title at 2x is a win too: a comfortable size, and sharper. |
| 2026-12-24 | GXP-24 | User | To consider: PlayStation button pictures by default, and the GameCube's own when a GameCube controller is connected at the start or used. The design is in docs/native-design.md. |
| 2026-12-24 | GXP-24 | Claude | PlayStation button pictures, from Kenney's CC0 pack that the user found: prompts, messages and the controller options follow the pad used last, with BUTTONS in the port's menu to fix one set. Seen in RPCS3 at 1080p, with scripted DualShock 3 input and with the set fixed to GAMECUBE. Open: a real GameCube adapter, and the PS3. |
| 2026-12-24 | GXP-24 | Claude | The first splash was drawn at 640x448 and full size for its first moments, seen by the user: the boot program shows a picture of its own before the options are read. They are now read first, and the picture has the size of the logos that follow, measured the same from the first frame in RPCS3. |
| 2026-12-24 | GXP-24 | User | PS3: the button pictures and the first splash look good. The GameCube controller behind the list of controls is to be replaced next. |
| 2026-12-24 | GXP-52 | Claude | The user's Big Blue race on the PS3, 1080p and 16X: one late picture 6 seconds in and then none until the finish, RSX about 10 ms and 13.2 at worst. The menus take 4.4 to 8.3 ms. But the flyover before the race had about 24 late pictures, where the build of 10:34 had 1 to 3: the clear parts (fb0c9a85c) made each draw dearer for the graphics thread. |
| 2026-12-24 | GXP-52 | Claude | The cause was twofold: each draw read a table that was not in the cache, to learn that it had no clear parts, and the profile that GCC lays the code out by was older than much of the code. ppeprof in the flyover, a draw: 3.7 us before the clear parts, 4.1 with them, 4.0 with the table left alone, 3.5 with a new profile too. Not yet on a PS3. |
| 2026-12-24 | GXP-24 | Claude | A DualShock 3 of our own drawing is behind the list of controls while the PlayStation buttons are shown, and lights up what the chosen row uses. Seen in RPCS3 at all three resolutions, with every row's default control; the GameCube's pad stays with its own set. |
| 2026-12-24 | GXP-24 | Claude | The pad behind the list of controls is now the CC0 drawing "PlayStation 3 gamepad" by Grumbel that the user found, in place of my own, with L2 and R2 raised so that they can light up. Seen in RPCS3 at 1080p; the PS3 is open. |
| 2026-12-24 | GXP-52 | Claude | A test program, tools/aabench, has a whole MLAA filter for SPEs and times it at 1920x1080, with the RSX copies it needs. In RPCS3 a picture of a race takes 13.7 ms on one SPE and 4.9 on three, and looks right; the emulator's times prove nothing. The PS3 decides if MLAA is the way. It is not in the game yet. |
| 2026-12-24 | GXP-52 | User | The controller screen and all button pictures look good. |
| 2026-12-24 | GXP-52 | Claude | The Big Blue flyover on the PS3, 1080p and 16X, after the fix: one late picture, against 23 in the same seconds before it. The late ones at the scene changes on either side stay (3 and 4). |
| 2026-12-24 | GXP-52 | Claude | The antialiasing test on the PS3: the scene like a race takes 30.3 ms on one SPE, 10.9 on three and 6.8 on five, about twice the emulator's times. 25.7 of the 30.3 are reading and looking for edges, not blending. The RSX needs 2.80 ms to copy a picture to main memory and 3.62 back. Too slow as it is. |
| 2026-12-24 | GXP-52 | Claude | A second version of the test: edges as bits, 16 pixels at a time, in one pass; then tiles of 64x64, read only where there are edges, and only changed rows written, straight to video memory, so that the RSX copies nothing back. It also times the copy to main memory as a drawn quad. In RPCS3 the picture of Mute City takes 2.8 ms on three SPEs, against 4.9, and looks the same. The PS3 has not run it yet. |
| 2026-12-24 | GXP-52 | Claude | The second antialiasing test on the PS3: the scene like a race takes 17.7 ms on one SPE, 6.2 on three (10.9 before) and 4.0 on five. Looking for edges is 1.8 ms in all, from 25.7; the rest is smoothing the tiles. Writing to video memory costs the SPEs nothing extra, so the RSX need not copy back. Its copy to main memory is 2.80 ms, and 3.59 drawn as a quad: this is now the obstacle. |
| 2026-12-24 | GXP-52 | Claude | The test now times the parts of the smoothing, blends with fewer branches (same picture), writes to a tiled region as the game would, and times seven ways to copy the picture out, and whether a copy goes on beside drawing. For the PS3. |
| 2026-12-24 | GXP-52 | Claude | The third antialiasing test on the PS3. The RSX's blit (rsxSetTransferImage) takes a 1920x1080 picture to main memory in 1.02 ms, exact; the plain copy (rsxSetTransferData) 2.80, and drawing it 3.59. A plain copy does not go on beside drawing: 8.81 ms and 2.80 make 11.60. The scene like a race takes 5.75 ms on three SPEs, 5.70 into a tiled region, and that comes out right. Of its 14.4 ms in tiles, finding runs and weights is 8.2, blending 3.35, waiting for pixels 1.4. |
| 2026-12-24 | GXP-52 | Claude | GRAPHICS has ANTIALIASING: OFF, MLAA or MSAA 2X, off by default. MLAA: three SPEs smooth the 3D while the RSX draws on, so the 3D is one picture later and the 2D is not; what is not done after 13 ms stays as it was. MSAA 2X: an EFB of its own with two samples a pixel, 40 MB at 1920x1080, tiled, compressed, averaged by each copy; no delay. Tried in RPCS3 only: menus, a race, every switch between the ways and the sizes, four heavy courses without a shortage of memory. For the PS3: the look, the RSX's time, late pictures. |
| 2026-12-24 | GXP-52 | Claude | The course's name and the laps before a race are at two pixels a texel at 1920x1080, whatever RACE DISPLAY says. |
| 2026-12-24 | GXP-52 | Daniel | Antialiasing on the PS3: the same Sand Ocean replay at 1920x1080, 16X, three times, all smooth at 60. The RSX, mean and the most of a second: OFF 6.63 and 11.52 ms, MLAA 7.73 and 12.15, MSAA 2X 8.89 and 13.68. Late pictures in 162 to 176 s: 3, 2 and 4. MLAA had two SPEs, as the start line's video keeps one, and took 4 to 9 ms in most of the race; 11 to 13 in the first ten seconds, where about 1900 half rows of tiles in 600 pictures were left as they were. |
| 2026-12-24 | GXP-52 | Claude | MLAA is faster and always has three SPEs; the last also decodes the start line's video. The antialiasing test on the PS3, same picture bit for bit: a race 5.75 to 3.79 ms, the hard scene 28.93 to 7.42 ms. The game's benchmark on the PS3, started over the network, 600 pictures each of Sand Ocean (25) and Big Blue (27) at 1920x1080, 16X, mean RSX: OFF 5.04 and 10.26 ms, MLAA 6.17 and 11.33 ms, none late, no tiles left. MLAA NOW, which has no delay, 9.17 and 14.30 ms, with 19 late in Big Blue. Not yet judged by a person. |
| 2026-12-24 | GXP-52 | Claude | Open fault, on the PS3 only: with MSAA 2X already on when the game starts, a picture takes about 3 s, as the RSX's label comes late. Turned on from the menu it works. ZCull off does not help. In the run after two such starts the game stopped in rsxInit and the console restarted. |
| 2026-12-24 | GXP-52 | Claude | The cause of the 3.6 s a picture with MSAA 2X at the start, from two tests of Daniel's on the PS3: the RSX clears whole blocks of lines, so a clear of the 1273 lines went past the buffer's end and turned the fragment program of the copies to the clear's colour. With the screen's program instead, 40 pictures took 0.67 s. From the menu other memory lay there. The buffers now have a multiple of 64 lines. To be confirmed on the PS3. |
| 2026-12-24 | GXP-52 | Daniel | MSAA 2X already on at the start works on the PS3 now, and a run of Big Blue (course 14) at 1920x1080 was completed with it. The RSX: mean 12.6 ms in the race, 16.1 in the slowest second; 166 late pictures in 198 s, some at loads and scene changes, many where the RSX has 13 ms or more. |
| 2026-12-24 | GXP-52 | Claude | Where MSAA 2X's time goes, from Daniel's three runs of one Sand Ocean replay, mean ms a picture, OFF to MSAA: copies 1.10 to 2.76, solid 2.64 to 3.01, clear 1.00 to 1.30, shimmer 0.66 to 0.79, haze 0.85 to 0.97. Two thirds of the 2.5 ms are copies. |
| 2026-12-24 | GXP-52 | Daniel | The first load of each SPE on the PS3, Big Blue (course 14) at 1920x1080 with MLAA, 82 s of a race: sound 10.7% (longest piece of work, median of the seconds, 0.65 ms), vertices 2.7% (0.01 ms), command reader 44.6% (7.8 ms), antialiasing 15% on each of three (3.1 ms). The RSX, mean and slowest second: MLAA 11.48 and 15.27 ms, 16 late pictures; MLAA NOW, 87 s, 14.36 and 18.72 ms, 126 late, 100 half rows of tiles left. |
| 2026-12-24 | GXP-52 | Daniel | Fault: MSAA 2X turned on from the menu, then the machine settings at 16 pictures a second without the machine. The RSX's memory was full. Fixed by Claude, seen working in RPCS3 only: MSAA gives back the surfaces and depths it does not use. |
| 2026-12-24 | GXP-52 | Claude | Sound and vertices share one SPE, and MLAA has four. In RPCS3 at 1920x1080 all four work alike, up to 2,700 vertex jobs a second are done on the sound SPE and none on the PPE, and no sound is missing (200 command lists a second, 0 silent). The gain in MLAA's time, and that sound keeps its time, need the PS3. |
| 2026-12-24 | GXP-52 | Claude | What SPEs could throw away before the RSX draws, from traces of 4 courses at 640x448, one or two pictures each: draws hidden whole have 0 to 2% of the pixels, pixels painted over by later draws 6% (Sand Ocean), 10% (Port Town), 18% (Big Blue) and 24% (Casino Palace). In Big Blue 0.44 of the 0.69 screens are the sky, in Casino Palace 0.35 of 0.55 one background. Solid draws take 3.4 of the 11.5 ms of Big Blue on the PS3. So no search for hidden objects on SPEs. A race makes no copies for effects, or one that is half size already, so there is nothing to halve with MSAA. |
| 2026-12-24 | GXP-52 | Claude | The depths for lights that something may hide go to main memory with a scaling blit, one for each GameCube pixel: 0.35 MB a picture instead of 1.2. The old copy is nearly all of the 1.07 ms of copies without antialiasing on the PS3. RPCS3: the blit takes the middle pixel of each 3x8, not the first; 4 benchmark runs of Big Blue without antialiasing with 0 or 1 late. The time and the pixel on the PS3 are not known: tools/aabench measures both. One stall of the RSX at a course load, in RPCS3, with a test build that is not kept; its cause is not known and it did not come again. |
| 2026-12-24 | GXP-52 | Daniel | tools/aabench on the PS3. Depths for the game, from tiled memory: 0.41 ms the old way, 0.14 with the blit; from plain memory 0.41 and 0.06, with two samples 0.38 and 0.07. No value is wrong, and it is the first pixel of each 3x8, as before. So the row above is wrong that the old copy is nearly all of the 1.07 ms: it is about 0.4, and some 0.65 ms are not explained. The filter with 4 SPEs instead of 3: 3.16 ms instead of 3.79 for a scene like a race, 5.72 instead of 7.42 for a hard one. |
| 2026-12-24 | GXP-52 | Daniel | Big Blue (course 14) at 1920x1080 on the PS3 with build/fzgx-aa7.pkg. The RSX, mean and slowest second: MLAA 11.31 and 15.14 ms, 26 late pictures in 115 s (before: 11.48 and 15.27, 16 in 82 s); MLAA NOW 13.51 and 19.05 ms, 120 late in 118 s (before: 14.36 and 18.72, 126 in 87 s). The run meant for MSAA 2X had no antialiasing, as there was no memory for it: 10.26 and 14.23 ms, 27 late in 122 s. All vertices were converted on the sound's SPE. The faster depth copy does not show in the time of the copies: 2.34 ms before and 2.39 now with MLAA. |
| 2026-12-24 | GXP-52 | Claude | Fault: MSAA 2X turned on from the menu after MLAA was refused, as no 20 MB of the RSX's memory were left in one piece. The game went on without antialiasing. Giving back surfaces was not enough. Now its 40 MB are set aside at the start, and the depths and two surfaces use them while it is off; a switch waits up to a few pictures until those two are free. RPCS3: five switches during races and in the menus, none refused. The older build was not refused there either in the same steps, so the PS3 has to confirm it. |
| 2026-12-24 | GXP-52 | Daniel | MSAA 2X on the PS3 with build/fzgx-aa8.pkg, on from the start: Big Blue at 1920x1080, 124 s. The RSX's mean is 12.50 ms, slowest second 16.62, 76 late pictures; the run without antialiasing had 10.26, 14.23 and 27 in 122 s. No sound was missing. Turning MSAA on from the menu was not tried. The copies step up by 0.7 to 0.9 ms early in the race, without antialiasing and with MSAA; every second with depth reads in the log is after the step. That the depth copy costs this much in the game is a guess to test. |
| 2026-12-24 | GXP-52 | Daniel | On the PS3 with build/fzgx-aa8.pkg, MSAA 2X now turns on from the menu. This run is not in the log. |
| 2026-12-24 | GXP-52 | Daniel, Claude | Agreed how far the speed work goes. Now: the cause of the late pictures, the cost of the depth copy, and the courses and modes without a measurement. Only if those show a need: cheaper shimmer and haze, or Big Blue's background later. Not planned: a full native renderer (possible later research), supersampling, a sure 60 with MSAA on every course. Then the game itself: saves, replays, physics, every mode, long sessions, a clean build, other people's consoles. |
| 2026-12-24 | GXP-52 | Claude | What the late pictures that the log keeps waited for, on Big Blue at 1920x1080. Without antialiasing, 13 of 19: the game's step, 4 the graphics thread, 2 the RSX. MLAA, 8 of 13: the step, 3 the graphics thread, 2 the RSX. MSAA, 41 of 52: the RSX. The step takes about 8 ms, and 14 to 22 in these pictures. |
| 2026-12-24 | GXP-52 | Claude | The log now names the tasks of the game's step in each late picture, with their time and their usual time, and gives the RSX's time for the depth copy by itself. In RPCS3 on Big Blue, the drawing of the background takes up to 3 times its usual time in some pictures and the drawing of the machines up to 5 times; the PS3 has to show whether these are the long steps. For the next console session: build/fzgx-aa9.pkg with the benchmark `2700 15,17,8,9,5,21,24,28,16,29,1,3` at 1920x1080 with MLAA. In RPCS3, 11 of the 12 courses ran for 90 pictures; Serial Gaps (3) was not reached in the time. |
| 2026-12-24 | GXP-52 | Claude | The options menu has a BENCHMARK row, so that the PS3 needs no `bench.txt`: all 20 courses, 45 seconds each, those with the fewest measurements first. It begins at the title or the main menu, and waits for them elsewhere. The row stops it again, and so does START. build/fzgx-aa9.pkg has it, in place of the package of the same name before. Tried in RPCS3: asked for at the start, from the main menu and inside the title's race; stopped by the row and by START. It ran on the first course only there. |
| 2026-12-24 | GXP-52 | Claude | One run in RPCS3 slowed to about one picture a second in the title's race: the RSX waited for the flip each time, while the retraces, the game and the sound went on. The same steps ran at 60 the next time. The emulator or the PC's screen is the likely cause, not shown. The stall noted earlier may have been the same; that one has no log to compare. |
| 2026-12-24 | GXP-52 | Daniel | Big Blue at 1920x1080 with MLAA on the PS3 with build/fzgx-aa9.pkg. The depth copy takes 0.1 to 0.2 ms: the guess of 0.7 to 0.9 was wrong, and counting visible pixels instead has nothing to gain. In the late pictures in the middle of the race all of the game's tasks take 2 to 3 times as long at once, so no task is the cause; three of them came 39 s apart. What slows the processor is not known; the system's own programs are a guess. |
| 2026-12-24 | GXP-52 | Claude | A step of the game that ended just after a retrace slept until the next one, as the GameCube's loop does, and a picture was lost. Now such a picture goes to the screen at once and the next begins without a wait; not where the game waited for the RSX, as RPCS3 then repeated up to 10 pictures a second. RPCS3, Big Blue, with 17.5 ms added to a step every 120 pictures: before, 10 and 18 late in 1,200 pictures; now none in the one course run that ended. The log counts the retraces that showed a picture again. build/fzgx-aa10.pkg has it; not tried on the PS3. |
| 2026-12-24 | GXP-52 | Daniel | The whole benchmark on the PS3 with build/fzgx-aa9.pkg at 1920x1080, MLAA, 16X: 20 courses, 54,000 pictures, 96 late (0.18%). RSX mean 4.9 to 9.1 ms by course, the game's thread 6.7 to 8.5. Nine courses have none late. Late: Phantom Road (28) 19, Port Town Aero Dive (7) 16, Sand Ocean (25, 26) 12 each, Green Plant (10, 11) 12 and 7, Port Town Long Pipe (13) 9, Big Blue (14) 7, courses 15 and 1 one each. |
| 2026-12-24 | GXP-52 | Claude | Most late pictures of the last six courses have one cause: after about 15 minutes the 4096 textures we keep were full, and each new one then took 40 to 80 ms, before 0.6. The title stuttered about 4 times a second after the benchmark. The likely reason is that librsx keeps its heap's lists in the RSX's memory (docs/PSL1GHT-fixes.md, 20). Our lists are now in main memory. In RPCS3 four courses with only 350 textures kept, so about 5,000 thrown out, look right with MLAA and MSAA 2X. The gain needs the benchmark on the PS3 again, with build/fzgx-aa11.pkg. |
| 2026-12-24 | GXP-52 | Claude | Phantom Road's late pictures are lightning: nine arcs between a machine and the track, each with two glows and a ring, close to the camera and each up to 0.8 of the screen. See-through draws took some 14 ms on the PS3 there, 2 to 5 elsewhere. They only add light, so the RSX now adds the large ones up at a smaller size, as it does an engine's flame. On the PC at 640x448, where that size is a half: 9.3 screens of pixels, before 14; the largest difference is 20 of 255, on average 0.3. At 1920x1080 it is a quarter, so the gain should be larger. RPCS3 shows it right at 1920x1080; the time needs the PS3, with build/fzgx-aa11.pkg. |
| 2026-12-24 | GXP-52 | Daniel | The whole benchmark on the PS3 again, with build/fzgx-aa11.pkg, 1080p with MLAA: 46 late pictures of 54,000, before 96. Phantom Road none, before 19. A new texture takes 0.3 to 0.8 ms from the first minute to the last, before 5 to 10 at the end: the lists in main memory were the cure. Most of the rest: 22 in Sand Ocean (25), within a second, where up to 371 textures were made in one picture; 6 in Port Town Long Pipe (13); 6 in Fire Field (17), where the RSX took 13 to 16 ms for a third of a second. |
| 2026-12-24 | GXP-52 | Claude | That package was wrong: it kept 350 textures, not 4096, and never caught up after a long step. Both were left by test builds whose object files a later build took over. So it made some ten times as many textures as it should, the likely cause of the late pictures of courses 25 and 13. A build with changes now has a folder of its own. build/fzgx-aa12.pkg is made from nothing and its cache is checked to be of 4096; it also catches up with one flip still to come, and logs why a late picture did not. The catch-up is still untested on the PS3. |
| 2026-12-24 | GXP-52 | Claude | Open: the opening movie at the idle title loses about 12 to 16 pictures a second for stretches on the PS3, with build/fzgx-aa9.pkg and aa11, seen after the benchmark only. Every few frames, the movie's two textures take some 59 ms. No race shows this. The log now splits the time of any texture that takes more than 10 ms. |
| 2026-12-24 | GXP-52 | Claude | Correction to the row above: the movie's textures do not take 59 ms. The log times one draw in 16 and multiplies, so one upload of 3.5 ms shows as 56 ms. The cause of the lost pictures is the movie decoder: 21 ms a turn on average and 36 ms at most on the PS3, and the game waited for it at the retrace. GCC had built it for size, because no movie played in the recorded profile. The profile is recorded again with a movie in it, and the decoder now lets the game run at each macroblock. This needs a check on the PS3. |
| 2026-12-24 | GXP-39 | Claude | The title music was missing after 2 of 7 opening movies on the PS3: the player waited for good for its stream. ADXT_Stop stopped the stream before it took the lock, so the server thread could start it again in between. ADXT_Stop now holds the lock throughout. The fault did not show in RPCS3, so this needs several movies in a row on the PS3. |
| 2026-12-24 | GXP-52 | User | The whole benchmark on the PS3 with build/fzgx-aa13.pkg, 1080p with MLAA: 54,000 pictures on 20 courses, 12 late (96 with aa9, 46 with aa11). 17 courses have none. Fire Field (17) has 6, Big Blue Drift Highway (14) 5 and Big Blue Ordeal (27) 1. Sand Ocean (25) went from 22 to 0. Open: Fire Field's six are always at picture 1902, where see-through layers take the RSX 10 ms; and a title demo was late 5 to 11 times a second for 10 s, with the game and GP threads both near their limit. |
| 2026-12-24 | GXP-39 | User | The opening movies on the PS3 with build/fzgx-aa13.pkg: six in a row at the idle title, each with 4 or 5 late pictures in its 60 to 80 s (19 to 24 a second before). The decoder takes 11 ms a turn on average and 16 ms at most (21 and 36 before). The title music came back after all six. |
| 2026-12-24 | GXP-52 | Claude | Fire Field's six late pictures: the falls of lava cover the screen 2.2 times, at picture 1918 and at 1978 alike, but only at the first does the RSX take 10 ms for see-through layers. The difference is the angle, so the likely cause is the 16X anisotropic filter. Draws that only add light and write no depth now use 4X at most. RPCS3 shows no fault; the gain needs a run on the PS3 (course 17). |
| 2026-12-24 | GXP-40 | Claude | A save from another memory card or from Dolphin loads now. The game keeps the card's serial number in f_zero.dat and calls the file corrupted on any other card, so the port's card now gives the number that the save holds. Shown on the PC with one save under another number: refused before, loaded now. |
| 2026-12-24 | GXP-52 | User | build/fzgx-aa14.pkg on the PS3: Fire Field still has 4 late pictures (6 before) and see-through layers still take the RSX 10 ms there, so the filter was not the main cause. The PC trace behind that idea had missed pictures 1904 to 1914; with them, the layers cover the same area before and during the slow part. The log now times each see-through draw of such pictures, with and without the anisotropic filter. |
| 2026-12-24 | GXP-52 | User | The flyover before story chapter 2 ran at 30 pictures a second, with 5 ms of game and 10.6 ms of RSX work. The GP thread waited for a retrace to get a free surface, so each picture was ready 0.3 ms after its retrace, and the game then waited for the next one. The game now also begins the next picture at once after such a wait. In RPCS3, 118 pictures in two seconds were just late and one retrace repeated a picture. This needs a check on the PS3 with build/fzgx-aa15.pkg. |
| 2026-12-25 | GXP-52 | User | All nine story chapters played once on the PS3 with build/fzgx-aa14.pkg, 1080p with MLAA and 16X: no slowdown but the flyover before chapter 2 (fixed in aa15, not yet checked) and the hitches at loads. The log of chapters 2 to 9 agrees: outside that flyover, only single seconds at a load, a movie or the start of a chapter repeat a picture. |
| 2026-12-25 | GXP-52 | Claude | Entering the machine settings after nine story chapters ran at 0.5 FPS on the PS3 (`fzgx-aa14.pkg`, 1080p, MLAA). Old textures had filled the RSX's memory (238,046 KB in 5,483 blocks), so the menu could not get another screen buffer of 11 MB and waited 2 s for each picture. All 11 screen buffers are now taken at the start (nine, and two that the antialiasing lends), and no more are asked for later. A program that does not fit now also makes old textures leave; before, only a texture did. In RPCS3 the fault came back in a build with little memory. Freeing old textures was not enough: 16 MB were free, but not in one piece. With the fix, with four buffers taken away for good and the memory full, two courses ran without a wait. The package ran two courses each with MLAA, MLAA NOW and MSAA 2X without running out. All checks pass. To be confirmed on the PS3 (`fzgx-aa16.pkg`) |
| 2026-12-25 | GXP-52 | User | `fzgx-aa16.pkg` on the PS3: all nine story chapters sampled, no lock at 30 FPS, and no slowdown in the machine settings afterwards. This confirms the catch-up after a wait and the screen buffers taken at the start. New: the music repeats a short piece on the black screen between the mission preview and the machine settings |
| 2026-12-25 | GXP-52 | Claude | The repeated music: the game's file read (`fn_80006354`) polls a flag without an OS call, so the music's decoder got no turn while a sound bank loaded. The PS3 log has waits of 260 to 405 ms there, at each such change of screen. The loop now lets a more urgent thread run, and so does the decompression (74 to 76 ms). In RPCS3 with file reads slowed to about 5 MB/s, the longest wait fell from 92 to 7 ms. The log of long waits now covers all threads, not only the game's. All checks pass. To be confirmed on the PS3 (`fzgx-aa17.pkg`) |
| 2026-12-25 | GXP-52 | User | `fzgx-aa17.pkg` on the PS3: the music no longer repeats a piece before the machine settings; the longest wait for a thread was 13 ms in the session, before 405 ms. Benchmark at 1080p with MLAA and 16X: Fire Field (15) has no late picture of 2,700, Fire Field (17) has 5, all in pictures 1908 to 1922 |
| 2026-12-25 | GXP-52 | Claude | Fire Field (17) is understood, and two rows above are wrong. The PC trace counts pictures from the start of the program, the benchmark from the start of the course, so the pictures 1904 to 1978 compared there were of another scene. The slow moment is an eruption: about 280 see-through draws that cover the screen 3.5 times, some 7 million blended pixels at 1080p, for which 8.5 ms is an ordinary speed. The anisotropic filter makes no difference there (8.5 ms with 4X, 8.7 ms with none). The flares are in seven groups or more at different depths with other draws in between, so joining them at a smaller size would save only a part. Not done; the diagnostic log is removed. All checks pass |
| 2026-12-25 | GXP-52 | User | Decision: the speed of split screen does not block T3 or a release, as few will play it. It stays in the game, not measured |
| 2026-12-25 | GXP-52 | User | The whole benchmark on the PS3 with `fzgx-aa17.pkg`, 1080p with MLAA and 16X: 54,000 pictures on 20 courses, 4 late (12 with aa13, 46 with aa11, 96 with aa9), all four in Fire Field (17), at the eruption. The other 19 courses have none, both Big Blue courses included. No wait for memory; the longest wait for a thread was 12 ms. Two title demos after it (courses 9 and 5) repeated pictures only in their first second. The demo that was slow on 2026-12-24 was Port Town Aero Dive (7), nearly 3 minutes in, past what the benchmark covers; not seen again yet |
| 2026-12-25 | GXP-52 | Claude | GRAPHICS has FIRE AND GLOW, for the eruption in Fire Field (17) that dropped 4 pictures at 1080p: ORIGINAL (default), HALF IF BUSY, QUARTER IF BUSY, ALWAYS HALF, ALWAYS QUARTER. Draws that only add light are collected in a half or quarter size picture with its own depths, then laid over the 3D once. Blended models in between, such as machines, are drawn there too, so they hide the light behind them. IF BUSY starts when that light takes the RSX over 4.5 ms and stops after 30 pictures below 2.5 ms. It does nothing with MSAA 2X. In RPCS3 two frozen pictures of course 17 look the same in ORIGINAL, HALF and QUARTER; no RSX time is measured on a PS3 yet. Open: in RPCS3 the first second of the logos after a title demo can show a scrambled old picture, in ORIGINAL too. It comes and goes with where the 5 MB of new buffers lie (not with 0 or 8 MB), so probably RPCS3; to be watched on the PS3. Package: `build/fzgx-aa18.pkg`. |
| 2026-12-25 | GXP-52 | Claude | Found on the PS3 with aa17 after 40 minutes: 56-58 FPS on the machine settings screen of chapter 2, and no machine or pilot. The RSX's memory had 62 MB free, but no piece of 6 to 9 MB for the EFB's copies. Fragment programs and old copies stay for good and lay between the textures. Now programs have 2 MB of their own, copies go to the end of the memory, and copies whose data the game has since overwritten are freed when it is full. In RPCS3, over eight courses, with unused textures freed: before, 525 blocks grew to 727 and the largest free one was 52 MB of 67; now 62 or 63 blocks, and 56 to 63 MB. Not yet seen on the PS3. The memory is logged every 1800 pictures. |
| 2026-12-25 | GXP-52 | Claude | The scrambled old picture behind the logos after a title demo came with MLAA: the logos have a depth test, but nothing in perspective, and were smoothed. A picture without a draw in perspective is not smoothed now. In RPCS3 the same moment is clean. Why the blocks that the SPUs leave alone had old data is not known; the package for both is `build/fzgx-aa19.pkg`. |
| 2026-12-25 | GXP-52 | User | FIRE AND GLOW with `fzgx-aa19.pkg` on the PS3, parked in Fire Field: the RSX takes 7.6 ms with ORIGINAL, 12.7 ms with ALWAYS HALF, 11.5 ms with ALWAYS QUARTER. The small picture is slower: some 166 models between the lights were drawn a second time, about 22 us each with two changes of the target, and the copies cost 0.7 to 1.35 ms more. |
| 2026-12-26 | GXP-52 | Claude | FIRE AND GLOW is done another way: ORIGINAL (default) or HALF DETAIL. For draws in perspective that only add light, the RSX takes the same memory for a target of half the width and height with four samples in each pixel, so the program runs once for 2x2 pixels, whose depths and edges stay. No second picture, copies or repeated models. In RPCS3 the target changes 13 to 25 times a picture. The PC renderer gives the same files both ways, as it runs the program for each sample. RPCS3 smears some lines at 58% to 64% of the height, not explained. Speed and picture are to be measured on the PS3 with `fzgx-aa20.pkg`. |
| 2026-12-26 | GXP-52 | User | FIRE AND GLOW with `fzgx-aa20.pkg` on the PS3. Parked on course 15: the RSX takes 7.6 ms with ORIGINAL and 8.2 with HALF DETAIL, with 10 changes of the target a picture. Benchmark, courses 15 and 17: no late picture either way; in seconds with the same scene HALF DETAIL is 0.3 to 1.3 ms slower, also where the light is heaviest. So the cost of light is not mostly its programs. The option is removed, and Fire Field stays as it is. |
| 2026-12-26 | GXP-52 | User | SELECT MACHINE at 1920x1080 with every machine unlocked: 53 to 55 FPS all the time. Some 1,450 lists and 1,550 RSX draws a picture: the game 7 ms, the GP thread 11.8 ms of draws and then 4.6 to 5.3 ms of waiting for the RSX, which works 10.1 to 10.5 ms. |
| 2026-12-26 | GXP-52 | Claude | The GP thread goes on with the next picture while the RSX still draws the last one (GX_RSX_AHEAD). At the end of a picture it waits for the end of the one before, and what this or the last picture used counts as in use. When the screen falls a picture behind, the game waits one retrace to catch up. FRAME OVERLAP OFF keeps the full wait. In RPCS3 at 1920x1080 the wait for the RSX went from 15.7 to 10.2 ms a picture on course 17 and from 11.3 to 4.7 on course 5. HAZE AND GLASS is no option any more: drawn once at 1920x1080, twice as the GameCube at lower sizes. To be measured on the PS3 with `fzgx-aa21.pkg`: SELECT MACHINE first. |
| 2026-12-26 | GXP-52 | User | SELECT MACHINE with `fzgx-aa21.pkg` on the PS3: no better, 54 to 56 FPS, the GP thread still waits 4.4 ms a picture for the RSX. |
| 2026-12-26 | GXP-52 | Claude | The cause: the game asks for the end of its draws four times a picture, three of them tokens (GXSetDrawSync), and each waited for the one before it, in the same picture. Now only the first behind a display copy waits, for the one of the picture before. The mark also came before the last batched draws; it comes behind them now. The game catches up when it ended late with a picture still to come, too. RPCS3 at 1920x1080, old and new build one after the other: the wait for the RSX on course 17 from 13.3 ms a picture to 0, on course 5 from 12.8 to 8.5; 5 late pictures of 1,800, then 1. To be measured on the PS3 with `fzgx-aa22.pkg`. |
| 2026-12-26 | GXP-52 | User | SELECT MACHINE at 1920x1080 with every machine, `fzgx-aa22.pkg` on the PS3: 59.9 FPS, before 54. The GP thread waits 0 ms for the RSX, before 4.4. It works 14.4 ms a picture, 6.5 of them on vertices, and has 2.2 ms left; the RSX works 10.2 ms, the game 7.8. |
| 2026-12-26 | GXP-52 | Claude | A fault of aa22 in the same log: from the machine settings on, the count of flips to come was 2 instead of 1 in every second to the end, and the game waited a retrace for nothing 8 times by the first seconds of the race, each a picture shown twice. The likely cause: two flips before one retrace, which the screen reports once. A second one would stop the GP thread for good. Now the RSX notes how far it is (LABEL_FLIP), and the count is put right two retraces later; the log has the number never seen. A test build in RPCS3 that ignores every 100th report goes on, with 1 flip to come. To be confirmed on the PS3 with `fzgx-aa23.pkg`. |
| 2026-12-26 | GXP-52 | User | `fzgx-aa23.pkg` on the PS3 at 1920x1080 for 9.5 minutes: menus, Cosmo Terminal (24) and Sand Ocean (25). No complaint and no drop seen. In the log the two races have no late picture for 3 min 49 s and 2 min 48 s; the late ones are single, at loads and changes of the scene. Six flips were never seen, so the cause found for aa22 was right; the count of flips to come stayed at 1. The game waited a retrace to catch up twice, both outside the races. |
| 2026-12-26 | GXP-52 | User | The whole benchmark with `fzgx-aa23.pkg` on the PS3 at 1920x1080: 20 courses, 54,000 pictures, 3 of them late, all in Fire Field (17). In the whole session 7 flips were never seen, and the count of flips to come stayed at 1. |
| 2026-12-26 | GXP-52 | Claude | The first logos (Nintendo and SEGA) seemed skipped at the start. On the GameCube the boot picture stays while the disc loads, and the title only fades its own copy out, over 30 pictures. Here the load takes no time. At the first start the title now shows them as long as the second logo. Seen in RPCS3, not yet on the PS3. |
| 2026-12-26 | GXP-52 | Claude | The SELECT menu and the times have the look of the game's own menus: stone titles, rails, message windows, letters and race digits, read from the player's disc at the start (`ps3/pad/art.c`), so the package holds none of them. They are drawn at the TV's own pixels, from main memory. Seen in RPCS3 at 1920x1080 and 1280x720, and at 640x480 in a drawing test. Not yet on the PS3. |
| 2026-12-26 | GXP-52 | Claude | F-ZERO AX is in the SELECT menu. Nothing in GX sets the flag of its arcade mode (0x40000000 of RaceSelect); the menu does, then starts the selection. In RPCS3: seat belt warning, SELECT MODE, course, machine and settings, races at Mute City Sonic Oval and Port Town Cylinder Wave with 30 machines and AX's clock, running out of time, Select Course and Quit. Not tried: Time Attack, finishing a race, the other four courses. Left as on the disc: hints with the cabinet's wheel and pedals in Japanese, and made-up names for players 2 to 4. |
| 2026-12-26 | GXP-52 | User | `fzgx-aa24.pkg` on the PS3: the new look of the menu is liked, but its top and bottom should go; the menu is slow to answer; the frame rate is garbled for half a second after the menu closes. |
| 2026-12-26 | GXP-52 | Claude | The log agrees on the menu: standing still it cost a repeated picture 16 times a second, one for each step of the bar's light, and in a second with a button pressed 17 pictures were missing. All text was filtered anew each time. Now letters, digits, arrows and windows are made once at the start, and a change copies pixels: at most 1.6 ms in RPCS3 on the PC; the log has the time on the PS3 when the menu closes. Up and down repeat while held. The rails, titles and prompts are gone. |
| 2026-12-26 | GXP-52 | Claude | The frame rate had two faults: the first reading after the menu counted the time it was open, and the RSX's texture cache was not cleared when the overlay's pixels in main memory changed. Both fixed; only the PS3 can show the second. To be confirmed with `fzgx-aa25.pkg`. |
| 2026-12-26 | GXP-52 | User | FRAME OVERLAP OFF on the PS3 (`fzgx-aa24.pkg`, 1920x1080, MLAA, 16x): most of a race at full speed, but the machine select and the flyover of Big Blue in the high 40s. In the log: 45 to 51 pictures a second in the menus, 46 to 52 in the flyover, and 455 late pictures in 194 s of the race, spread over 109 of them. |
| 2026-12-26 | GXP-52 | Claude | FRAME OVERLAP is on for good and out of the menu. The GameCube overlaps too: its GP draws a picture while the CPU prepares the next, so off asks more than the original did. Off, the drawing (13 to 15 ms in those scenes) and the RSX (10 to 15 ms) have to end in the same 16.7 ms. The drawing does not depend on antialiasing, so off without it would drop there too; that was reasoned, not run. For measurements: `pictures_ahead=0` in `options.txt`. An earlier saved `frame_overlap=0` has no effect. |
| 2026-12-26 | GXP-52 | User | `fzgx-aa26.pkg` on the PS3: AX played at 1920x1080. Notes: the announcer names the wrong course (Lightning gives "Port Town!"), the order and difficulty of the courses are wrong, art is 4:3 only, the course panel, results and flyover text are not at 2x, made-up licence cards show, and the machines' descriptions are hard to read. MSAA 2x runs at a steady 60 FPS in Lightning and Green Plant. |
| 2026-12-26 | GXP-52 | Claude | The log of that session. The menu's drawings take 6.0 to 8.3 ms at most. RSX in AX's Lightning, mean / 95th percentile / most: MSAA 2x 10.5 / 12.7 / 13.7 ms (84 s) and 10.8 / 13.1 / 13.7 ms (71 s), MLAA 9.2 / 11.5 / 11.8 ms (75 s); no repeated picture in any. So MSAA costs 1.2 to 1.5 ms more there and fits. |
| 2026-12-26 | GXP-52 | Claude | AX's menus: the wrong names came from one lookup that found an AX course in a GX cup; the announcer, order, stars and records now use the AX row. Panels and results are at 2 pixels a unit, the art fills 16:9, hints are in English. The view of a race is the same in AX and GX (pictures of both starts, and the code). The turning machine in the menus is drawn about 7% too wide in both games, by the original's own numbers (`fn_1_8CED0`); left so. Seen in RPCS3; the announcer needs ears on the PS3. |
| 2026-12-26 | GXP-52 | Claude | AX reads the GX memory card, as the arcade machine did: the save, and the garage for the MEMORY CARD row of SELECT MACHINE. After a race the course and the arcade machine or parts used arrive in the GX shop. In RPCS3: "Sonic Oval" and "Pink Spider" arrived, the save was written, and after a restart Sonic Oval was not offered again. Not tried: a save with a garage, parts, and buying the items in GX. All 14 arcade machines can be chosen; before, only those the save had. |
| 2026-12-26 | GXP-52 | Claude | A fault of the port's card layer found on the way: a call that failed did not leave its error for `CARDGetResultCode`, so a missing file made the game try without end. Fixed, with a host test (`ps3/tests/card_test.c`), the first for the card. Package: `fzgx-aa27.pkg`. |
| 2026-12-27 | GXP-52 | User | T3 is met: 1920x1080 at 60 FPS, by the owner's decision. The measurement behind it is the benchmark with `fzgx-aa23.pkg` on the PS3: 20 courses, 54,000 pictures, 3 of them late. |
| 2026-12-27 | GXP-52 | Claude | The 3 late pictures are 1913, 1922 and 1939 of Fire Field (17), within half a second, at the eruption. In that second the RSX took 13.7 ms a picture on average, 9.3 of them for see-through layers, and 37 ms at most in that run. The game's code, loading and memory were not the cause. Left so. |
| 2026-12-27 | GXP-52 | User | The turning machines of the menus, 7% too wide in the original, now have their true shape in GX and AX, always. Decided from pictures of both at the same angle in RPCS3: 767 pixels wide before, 712 after, the same height. `fzgx-aa28.pkg` has it; not yet seen on the PS3. |
| 2026-12-27 | GXP-40 | Claude | GX's shop lists "AX Course Sonic Oval" for 40 tickets after the AX race that earned it, with the save that AX wrote, in RPCS3. Corrected the same day: the game itself writes a new file, deletes the old one, then renames, so a save is never written over in place. The port's card did not make sure the new file was on the disk first; it now does (fsync), and changes the name inside the file before the rename. AC2 still needs a check on the PS3. |
| 2026-12-27 | GXP-52 | Claude | 4:3 and 16:9 at any resolution, chosen in the overlay or in the game's Screen Mode: 640x448, 854x448, 960x720, 1280x720, 1440x1080, 1920x1080. Each is the true size of the framebuffer. 4:3 at 720p and 1080p, 16:9 at 480p, and changes while the game runs were seen in RPCS3; not yet on the PS3. |
| 2026-12-27 | GXP-52 | Claude | Defaults: 16:9, antialiasing Auto (MLAA at 1080p, MSAA 2x below), anisotropic filtering always 16x. The PS3 logs give the filtering 0.2 ms in Fire Field and 0.6 ms in the worst corner of Sand Ocean, so its option is gone, as is MLAA NOW. |
| 2026-12-27 | GXP-52 | Claude | Loading: the port reads ahead while it unpacks, in 64 KB pieces, and no longer waits for a retrace per piece. In RPCS3 the longest step on entering SELECT MACHINE went from 655 to 59 ms, an AX race's from 117 to 53 ms. All 605 packed files unpack to the same bytes as with the game's own code. The PS3 took 1.06 s and 450-600 ms before; not measured there since. The log has a new "files" line for it. |
| 2026-12-27 | GXP-52 | Claude | AX: L2 and R2 change the machine's colour; the GX menu shows its highlight again after an AX race is quit (AX left its own mode number as the last choice); Settings in the pause menu of an AX race no longer runs out of memory. All seen in RPCS3. |
| 2026-12-27 | GXP-40 | Claude | OPTIONS: the HDD rows are now "Manage Game Data" and "Save and Load". Rumble is wired from the game to the pad, and the log now names the pad's motors and the first shakes; a real pad has not been felt to shake yet. |
| 2026-12-27 | GXP-52 | User | The whole benchmark with `fzgx-aa29.pkg` on the PS3 at 1920x1080 with MSAA 2x: 20 courses, 54,000 pictures, 6 late (MLAA with an earlier build: 3). Five are in Fire Field (17), at least three of them at the eruption, and one in Green Plant (10), in a second where haze took the RSX 7.9 ms. RSX mean 8.2 ms (MLAA 7.4), 6.3 to 10.0 by course. The long pause of a race load is 213 to 257 ms; most were 450 to 580 before. |
| 2026-12-27 | GXP-52 | Claude | MSAA 2x is the default at every resolution, and the choice Auto is gone. SMAA is not built: an estimated 2 to 3 ms in every picture, more than MSAA adds. Open: Green Plant's burst of haze. |
| 2026-12-27 | GXP-51 | User | T2 is met: 1280x720 at 60 FPS, by the owner's decision, after flawless runs on the PS3. |
| 2026-12-27 | GXP-52 | User, Claude | A first start draws at the resolution and in the shape that the PS3 shows: 1080p, 720p or 480p, and 4:3 on a 4:3 display. The owner prefers this to an authentic 480p. Only settings that the player changes are saved, so the others follow the display. |
| 2026-12-27 | GXP-52 | Claude | Green Plant's burst of haze (course 10, picture 1148 of the benchmark) is in the title demo's trackside camera, which cuts between angles there and looks through the ribs of the track at the forest. The same second is the heaviest in the MLAA runs too (haze 5.2 and 5.8 ms, 7.9 with MSAA 2x), and was not late in them. In three traced pictures around it on the PC, see-through draws cover the screen 3.1 to 3.8 times: ribs, leaves and machines close to the camera, each with up to four textures. Only 0.25 to 0.4 screens of that change nothing. No single draw to blame, so nothing is changed. The late picture itself was not traced, and a player's own camera there is not measured. |
| 2026-12-27 | GXP-52 | User, Claude | Races with `fzgx-aa31.pkg` on the PS3 at 1920x1080 with MSAA 2x and AF 16x. The RSX's mean and worst second, ms a picture: Big Blue 11.9 and 15.8, Fire Field (17) 11.1 and 30.9, course 24 8.4 and 11.9, course 25 9.9 and 16.1. Fire Field's eruption is not at 60: two seconds took 30.9 and 19.2 ms, 25.4 of the first for see-through draws, and about 47 pictures were late. The benchmark does not show this, because it uses the title demo's cameras and not the player's. Open: a remedy for the eruption. |
| 2026-12-27 | GXP-52 | Claude | MSAA 4x is in the menu for 720p and 480p; at 1080p it means 2x. Seen in RPCS3 in menus, a race and after switches from the menu. Its speed is to be measured on the PS3. One picture right after a switch from 4x to MLAA was broken in blocks of 64 pixels, MLAA's tile size; five more switches were clean. Not explained; perhaps the SPUs read the picture before RPCS3 had copied it. |
| 2026-12-27 | GXP-52 | Claude | AX: the tuning screen began in a chance colour, as in the arcade, or in the colour of GX's last machine; this looked like L2 and R2 taken early. Now it begins in the machine's own colour, and Settings during a race keeps the colour that races. Seen in RPCS3. The pad of that session has no motors as far as the PS3 says (each request is refused with 0x80010037), so vibration still needs a check with a DualShock 3. |
| 2026-12-27 | GXP-52 | User, Claude | The owner doubted that 4x at 1080p cannot fit, and was right. The surfaces and the MSAA memory now share one block of 80 MB, and a surface has 1280 lines and not 1389. MSAA 4x works at every resolution in RPCS3. A race there used 5 to 8 MB of textures and copies within two seconds; some 60 MB more were only kept. The speed of 4x at 1080p is to be measured on the PS3. |
| 2026-12-27 | GXP-52 | Claude | Fire Field's eruption: while light takes the RSX over 8 ms of a picture over 14 ms, it is collected at half the size, with MSAA too. A PC trace shows layers of light over 3.3 screens at the peak, and 0.1 of other see-through draws. In RPCS3 a frozen picture of the eruption looks the same with and without it, by eye, and with lower limits it goes on and off once each. The gain is to be measured on the PS3. |
| 2026-12-27 | GXP-52 | User, Claude | The benchmark with `fzgx-aa33.pkg` on the PS3 at 1920x1080 with MSAA 4x: the RSX hung for good in the first picture of the third course (8), 2.5 minutes after the start. Sound and the game went on. The cause is not known: the log of a hang showed only what the RSX had read ahead. Before it, course 15 had 47 late pictures and Fire Field (17) 197 of 2700; the RSX took 12.1 and 14.2 ms a picture on average (MSAA 2x with aa29: 8.3 and 8.7), copies alone 4.1. |
| 2026-12-27 | GXP-52 | Claude | A hang of the RSX now logs its error interrupt, the last piece of work it began, the memory in use, all commands since the last label, and whether any fragment program was written over. Tried in RPCS3 with a command that jumps to itself: the log ends at that command. Courses 15, 17 and 8 with MSAA 4x do not hang there. |
| 2026-12-27 | GXP-52 | Claude | Light at half the size cost some 7 ms a picture by itself with MSAA 4x on the PS3, and the rule to leave it compared the wrong pictures: it stayed on for 10 s where the light took 2.2 ms without it. Now one picture at the full size is compared with the one before, and half the size stays only when it saves a fifth. Whether it gains anything in the eruption is to be read from the next log. |
| 2026-12-27 | GXP-52 | User, Claude | `fzgx-aa34.pkg` hung at the same place with MSAA 4x at 1920x1080, and its log names the command: the blit that brings depths to main memory, for lights that something may hide, with a source of 2160 lines and the RSX's error 0x106. With MSAA 2x it has 1080. The blit now goes in parts of at most 1920x1920 (PSL1GHT-fixes 22). To be confirmed on the PS3 with `fzgx-aa35.pkg`. |
| 2026-12-27 | GXP-52 | User, Claude | The same run: course 15 had 26 late pictures of 2700 and Fire Field (17) 31, the RSX's mean 11.2 and 11.8 ms. Light at half the size was slower in all six comparisons, 5.5 to 19.0 ms against 0.9 to 9.7. Likely cause: each start drew the depths with a program, up to three times a picture. Now the blit copies them, at most twice a picture, and a trial without a gain makes the next one wait longer. RPCS3 cannot tell the gain, as it takes this blit through main memory. The owner accepts effects at half or a quarter of the size for 4x at 1080p. |
| 2026-12-27 | GXP-52 | User, Claude | `fzgx-aa35.pkg` on the PS3 at 1920x1080 with MSAA 4x runs past the place of the hang: 10 courses done without one, 66 late pictures of 27,000. The most are in courses 9 (26), 28 (15), 15 (9) and 17 (8). In Lightning's (9) heaviest seconds the RSX takes about 17 ms: haze 3.5, bent textures 4, other clear draws 2.4, the copies 4.1. |
| 2026-12-27 | GXP-52 | Claude | Light at half the size is gone. It was slower in all six comparisons of this run too, 10.7 to 15.9 ms against 5.0 to 6.6, also with the depths copied by the blit; why is not known. The late pictures listed for course 15 came at its trials or some 60 pictures later. |
| 2026-12-27 | GXP-52 | Claude | The jets: a nozzle draws up to 20 sprites, and the player's machine up to 4 trails of them. At the start of a race in Mute City, from the player's camera, the draws of that kind cover 0.4 to 0.7 of the screen (PC trace). MSAA 4x at 1920x1080 needs some 3 ms for a whole screen of light, from the eruption, so an estimated 1 to 2 ms, half of it to be saved with half the sprites. Not measured at full speed or with a boost. |
| 2026-12-27 | GXP-52 | Claude | The benchmark on the PS3 at 1920x1080 with MSAA 4x (fzgx-aa35), all 20 courses, no hang: 138 of 54,000 pictures late, 0.26%. Most: course 14 with 35 (its slowest second 49.6 fps), 9 with 26, 27 with 20. The RSX's mean is 9.1 to 13.7 ms a picture. |
| 2026-12-27 | GXP-52 | Claude | Half the jets' sprites at 1920x1080 with MSAA 4x, each with the light of two, and a switch for it in the menu to judge it by (fzgx-aa37). All checks pass, and a race in RPCS3 draws them. Not yet measured or judged on the PS3. One of the two RPCS3 races with Half fell to one picture a second from a lost flip on; an RPCS3 run without this change had done so before, and the PS3 lost 63 flips in the benchmark at 59.5 pictures a second. The cause is not known. |
| 2026-12-27 | GXP-52 | User, Claude | `fzgx-aa37.pkg` on the PS3 at 1920x1080 with MSAA 4x and Half jets. The benchmark: 119 of 54,000 pictures late, the RSX's mean 11.3 ms. Races are harder than the demos. The mean RSX time and the seconds below 59 fps: Big Blue (14) 17.0 ms, 72 of 133; Port Town (7) 13.0 ms, 13 of 208; Green Plant (11) 13.1 ms, 28 of 320. In the seconds with the RSX over 9 ms, sound has its SPE 7% busy, vertices 2%, the command reader 31%, and the other SPEs have nothing to do. |
| 2026-12-27 | GXP-52 | Claude | Solid surfaces were blended to write a constant. Most of the track, the walls and the machines have an alpha of 1 and the game's constant destination alpha: `issue` left the blend on only to put that constant into the picture's alpha, so the RSX read all samples of each pixel. The program gives the constant now and there is no blend. In traced pictures of Big Blue 0.6 to 0.85 of the screen was so, in Lightning up to 0.85. The check that draws both ways found no pixel that differs, in four courses. It serves every resolution and antialiasing. Not yet measured on the PS3. |
| 2026-12-27 | GXP-52 | Claude | With MSAA 4x the copies take 4.1 ms a picture in the demos and 5.6 in races, on all three courses. The PC trace has no other copy there. The clears differ: a race first draws six portraits in a corner of the EFB, which used up the waiting clear of the depths and cut that of the colours into three, so the RSX cleared the picture in parts. The demos have one clear of both. A small draw now takes only its corner of a waiting clear, and parts that fit are joined again. The option "Race clear" (`fresh`) turns that off, to measure it on the PS3; whether it is the 1.5 ms is not proved. |
| 2026-12-27 | GXP-52 | Claude | What a locked 60 with MSAA 4x at 1920x1080 takes, worked out from the PS3's log of aa37 second by second (not measured). Big Blue: 89 of 121 s over 16.2 ms. The pilots' faces drawn with one sample: 37. Half the bent textures too: 12. A third off the haze too: 3. 4x or 2x by load, with the faces: none, 15.4 ms at the most. Green Plant 17 of 216 s, 9 with the faces, none by load. All 20 courses of the benchmark 24 of 859 s, none by load. That is for a change at once. The change comes some three pictures late: with its rule, 1 heavy stretch in Big Blue, 2 in Green Plant and 3 in the benchmark begin with late pictures. |
| 2026-12-27 | GXP-52 | Claude | `fzgx-aa39.pkg`: the faces with one sample, the antialiasing choices "2x + MLAA" and "4x or 2x", and the switch "Far parts last". Seen in RPCS3 in a race; "2x + MLAA" needs Write Color Buffers there, or the 3D is black at times. The renderer for tests on the PC now draws the samples, which it ignored before. Nothing of it is measured on the PS3 yet. |
| 2026-12-28 | GXP-52 | Daniel, Claude | aa39 on the PS3, Big Blue at 1920x1080 with MSAA 4x: no better than aa37. On the starting grid 18.6 ms for 18.5: copies 4.97 for 5.55, solid 8.09 for 7.38, the rest the same. So the faces' own memory gained nothing, nor did the blend and clear changes of aa38 show. "Far parts last" On for 45 s: 17.05 ms, against 17.16 before and 17.20 after. |
| 2026-12-28 | GXP-52 | Claude | `fzgx-aa40.pkg`: with 4x at 1920x1080 one of the pilots' faces a picture is drawn again. The menu's Graphics page wrote over the performance display's pixels, as its seventh row made the pages larger than their memory; fixed. In RPCS3 two races of three ran at 60, one had 17 s at a picture a second as the race began. That was seen once before this change too; the cause is unknown. |
| 2026-12-28 | GXP-52 | Daniel, Claude | `fzgx-aa41.pkg`: a menu row Shaders, Ours or rsx-cgc, to compare on the PS3; the row Far parts last, which gained nothing there, is out of the menu. TEV compares in a short form: one that covers a fifth of the screen in every race goes from 23 instructions to 9. All checks pass; in RPCS3 the switch works in a race and the picture is right. The PS3's times are still to come. |
| 2026-12-28 | GXP-52 | Daniel, Claude | aa41 on the PS3 at 1920x1080 with MSAA 4x: rsx-cgc's shaders gain 0.11 ms of 13.15 parked in Big Blue and nothing (11.93 ms both, 196 seconds) in a Fire Field replay. The switch and its table are out again. The same log: the screens before a race take the RSX 19.4 ms with 4x and run at about 51 pictures a second, over half of it copies. |
| 2026-12-28 | GXP-52 | Daniel, Claude | F-ZERO AX: all 14 machines can be chosen, in two rows; the options menu offers to return to GX, from the selection and from a race. Seen in RPCS3. |
| 2026-12-28 | GXP-52 | Claude | `fzgx-aa42.pkg`, for MSAA 4x at 1920x1080. The menus draw their flat part without samples and are shown without the average of them: on the PC the cup screen goes from 7.9 screens of samples, each blended or written, to 2.0 of single pixels. Pixels of light that are black are dropped: Fire Field's start, 5.0 to 3.4 screens and the same picture (at most 4 of 1.1 million values differ, by 1). Big Blue's two layers of rippling light are one. The last two have a switch, Empty light and Shimmer. All checks pass, and it was seen in RPCS3. Not yet measured on the PS3. Left as it is: Big Blue's haze, as its layers carry the scenery. |
| 2026-12-28 | GXP-52 | User, Claude | `fzgx-aa42.pkg` on the PS3, 1920x1080 with MSAA 4x. Machine select and settings hold 60. Fire Field's replay: 60 all through after the opening, 16.4 ms at the most in a second; one shot of the opening at 47, 20.8 ms, and 22.0 ms with black light drawn. Big Blue: 5 of 114 s of the race over 16.6 ms, and 11 of the 16 s of the opening, 20.0 ms at the most. Correction to the row above: Shimmer did nothing in this package, both layers were drawn. |
| 2026-12-28 | GXP-52 | User, Claude | The user's two replays, Fire Field and Big Blue, now play in RPCS3 and on the PC. `fzgx-aa43.pkg`: Shimmer works (1.18 to 0.58 screens of that light on the PC), faint light is dropped too, "4x or 2x" goes to 2x from 16.2 ms and no longer 15, and the list of saved replays after a race has the size of the other boxes and is right in 16:9. All checks pass. By the log of aa42 the race on Big Blue should be left with 3 s over 16.6 ms, and some shots of both openings too; not measured. |
| 2026-12-28 | GXP-52 | User, Claude | `fzgx-aa43.pkg` on the PS3, both replays at 1920x1080 with MSAA 4x, Shimmer Half and Skip faint; the user finds the look fine in motion. RSX, mean and slowest second in ms, against aa42: Big Blue's opening 16.9 and 19.8 (17.5 and 20.0), its race 14.4 and 18.0 (14.8 and 19.2, a race and not the replay), Fire Field's opening 15.0 and 19.0 (15.6 and 20.8), its race 11.4 and 16.4 (the same). Shimmer Half saves some 0.5 ms and not the 2 expected: in the opening most of the time counted as shimmer, 3.7 ms, is the hangar's reflecting walls, half the screen with 5 textures and 18 instructions a pixel (seen in the replay on the PC, whose trace now names the timer's kinds). "4x or 2x" was not tried. |
| 2026-12-28 | GXP-52 | User, Claude | `fzgx-aa44.pkg`: textures that are bent by another, and those that bend, have the game's own anisotropy in place of 16x, in every antialiasing mode; a print in a build for the PC shows it at work on the hangar walls' reflections, 16 to 1, and in RPCS3 the walls look the same. Shimmer Half and faint light are always on at 1920x1080 with MSAA 4x, their switches are gone. All checks pass. Not measured on the PS3. |
| 2026-12-29 | GXP-52 | User | `fzgx-aa44.pkg` on the PS3 at 1920x1080. With MSAA 4x, the opening of the Big Blue replay takes the RSX 16.1 ms, 19.0 in the slowest second, 6 of 14 s over 16.6 (aa43: 16.9, 19.8, 9), and its race 13.7 and 16.2, none over (aa43: 14.4, 18.0, 3). So the bent textures were worth 0.7 to 0.8 ms. With "4x or 2x" the same replay takes 12.2 and 14.3 in the opening and 11.5 and 15.4 in the race; Fire Field's takes 11.6 and 16.0, and 10.8 and 13.4. Every second is at 60 but those with a load or a change of scene. Nine changes of the samples in 5,400 pictures, 73% of the pictures with two. The user sees no switch and no drop, and wants it as Auto, with MLAA as a switch of its own. |
| 2026-12-29 | GXP-52 | Claude | `fzgx-aa45.pkg`: the menu has MSAA (Auto, Off, 2x, 4x) and MLAA (Off, On), in any combination; Auto is the default. Auto works at every resolution and has a third step, one sample, when two are too many. All checks pass. On the PC a race picture with that step is the same as with MSAA Off, pixel for pixel. MSAA with MLAA flickers in RPCS3, in aa44 too: 10 single pictures of 130 without the 3D, none with MLAA alone, and none when the SPUs write nothing back, so it is taken for the emulator's copy of a surface that an SPU writes to. The PC's renderer has the 3D in both pictures that were drawn. MSAA with MLAA has never been seen on the PS3 and has to be checked there. |
| 2026-12-29 | GXP-52 | User | `fzgx-aa45.pkg` on the PS3 at 1920x1080. MLAA over MSAA softens only the harshest edges a little, as those of the Blue Falcon's cockpit, so the user wants one choice again: Off, Auto, MLAA, MSAA 2x, MSAA 4x. By the log, 4x with MLAA took the RSX 17 to 21.6 ms in the opening of Fire Field, 46 to 58 pictures a second. Auto went to one sample 2.4 s into the opening of Big Blue and stayed there for 14 s, for 1 ms less than two samples take; the second before had 13.6 ms and nothing late. |
| 2026-12-29 | GXP-52 | Claude | `fzgx-aa46.pkg`: one Antialiasing choice with these five values, Auto by default. MSAA with MLAA and Auto's step to one sample are gone, with their code. All checks pass; in RPCS3 every value was switched to in a running race. Not tried on the PS3. |
| 2026-12-29 | GXP-52 | Claude | `fzgx-aa47.pkg`: the engine jets follow the RSX's load and are no longer in the menu, as the user asked. All checks pass, with a new `jets_test`; full, half and the fade between them were seen in an RPCS3 race. The saving is estimated, not measured, and it was not tried on the PS3. |
| 2026-12-29 | GXP-52 | User | `fzgx-aa46.pkg` on the PS3 at 1920x1080 with Auto: the whole benchmark, 20 courses and 54,000 pictures, had 4 late ones, 2 on Big Blue and 2 on course 10. The RSX's mean by course is 9 to 11.5 ms. |
| 2026-12-29 | GXP-52 | Claude | `fzgx-aa48.pkg`: machine shadows with all their pixels and a smoothed edge, and better models of machines farther away. All checks pass; seen in RPCS3 races, not on the PS3. Ambient occlusion and glow on the SPEs were tried on pictures only. |
| 2026-12-29 | GXP-52 | Claude | `fzgx-aa49.pkg`: the SPEs that antialiasing does not use convert large textures with the PPU. All checks pass, with a new test of 240 textures against the PPU's own; in RPCS3 the real SPE program's 960 were right too. The time on the PS3 is to be measured. |
| 2026-12-29 | GXP-52 | Claude | Motion blur as a mock-up on a picture of the game at 986 km/h, in three strengths. The user is interested; the race display must stay sharp. |
| 2026-12-29 | GXP-52 | Claude | `fzgx-aa50.pkg`: motion blur on the SPEs, with OFF (default), LIGHT, MEDIUM and HEAVY in the menu. The HUD and the tags over the machines stay sharp. All checks pass, with two new tests; seen in RPCS3 races. Its time and look on the PS3 are to be checked. |
| 2026-12-29 | GXP-52 | User | `fzgx-aa50.pkg` on the PS3: motion blur tears at the bottom in Fire Field, and MEDIUM and HEAVY are too much; frames drop with it on. Big Blue's flyover and the machine select are held up by the drawing thread. |
| 2026-12-29 | GXP-52 | Claude | `fzgx-aa51.pkg`: motion blur is OFF or ON (as LIGHT), with cheaper tiles that get coarser before they stay sharp, and a cheaper copy of the depths. The shapes of cut quads are kept in the menus. All checks pass; the times on the PS3 are to be measured. |
| 2026-12-30 | GXP-52 | User | `fzgx-aa51.pkg` on the PS3: motion blur still tears at the very bottom and is not worth its cost; it goes. The machine select still takes 16 ms to draw and drops pictures when a machine is selected. |
| 2026-12-30 | GXP-52 | Claude | `fzgx-aa52.pkg`: motion blur removed. Cut quads are written with vector code, 200 us a picture in place of 950 on the machine select in RPCS3. File reads no longer go before the game, and are made in large parts. The times on the PS3 are to be measured. |
| 2026-12-30 | GXP-52 | User | `fzgx-aa52.pkg` on the PS3: the machine select is fixed, a movie and race music play well. Log: its draws take 11.7 ms, 14.3 before, and no picture is late when a machine is selected. All late pictures left in the log are at scene changes. |
| 2026-12-30 | GXP-52 | User | `fzgx-aa52.pkg` on the PS3, all of Big Blue's flyover: 9 repeated pictures in its first 6 seconds, none after. There the graphics thread is busy for the whole picture (some 1,900 lists, up to 86% of the time in draws) and the RSX for 13 to 14 ms. |
| 2026-12-30 | GXP-52 | Claude | `fzgx-aa53.pkg`: the command reader's SPE also drops lists that face away and draws without an area. In RPCS3 up to 229 lists a picture in that flyover, and some 320 draws at the start of the race. On the PC no dropped list has a pixel, and the pictures are the same. The times on the PS3 are to be measured. |
| 2026-12-30 | GXP-52 | User | `fzgx-aa53.pkg` on the PS3, the same flyover: no better, some 11 repeated pictures in its first seconds, 9 before. Fewer lists are drawn (some 1,670 for 1,900), but the command reader's SPE is at work nearly all of the time there, as it was with aa52, and the new test gave it more to do. |
| 2026-12-30 | GXP-52 | Claude | `fzgx-aa54.pkg`: the command reader works with vectors, waits for memory less often and does not read lists again whose box is valid. Its tests take half the time in RPCS3; the pictures are the same. The log has its time by part. The times on the PS3 are to be measured. |
| 2026-12-30 | GXP-52 | User | `fzgx-aa54.pkg` on the PS3, the same flyover: nearly smooth. After the scene's first second 2 repeated pictures, some 11 with aa53; the command reader's SPE is at work 38 to 41% of the time, nearly all of it before. Opening the machine select stuttered. |
| 2026-12-30 | GXP-52 | Claude | The use of AltiVec and the PPU's stalls, and `fzgx-aa55.pkg`: docs/native-design.md, "The PPU: AltiVec and stalls". The stutter came with aa52, whose read thread has the game's priority: beside a loop that waits for a file it had no CPU while the graphics thread was busy, 70 ms for a read of 10. The game now sleeps there; 50 ms became 0.6 in RPCS3. The time on the PS3 is to be measured. |
| 2026-12-30 | GXP-52 | User | `fzgx-aa55.pkg` on the PS3. A race on Big Blue: no repeated picture in its last 95 seconds in the log. The flyover is as with aa54. Opening the machine select is no shorter: the wait for the read fell from 70 ms to 8, but the graphics thread had done its work during that wait, and now the game waits for it: 13 retraces, 11 with aa52, 13 with aa53. What is left is 49 ms of unpacking and some 146 ms of the graphics thread, for 1,290 display lists and 302 textures. The openings of the title demo and of the flyover have the same shape. |
| 2026-12-30 | GXP-52 | Claude | `fzgx-aa56.pkg`: the four spare SPEs convert the display lists (`ps3/gx/listspu.c`), and a thread unpacks the files that the game preloads before their scene opens (`ps3/dvd/early.c`); docs/native-design.md, "Loading". On the PC 300,000 cached draws have the PPU's bytes, and `unpack_test` passes with early unpacking on all 605 packed files. In RPCS3 the graphics thread's vertex work for a scene's first pictures fell from 47 to about 30 ms (title demo, some 2,500 lists) and from 22 to about 13 (machine select, 1,250). The machine select's 4.8 MB, 16 ms of unpacking there and 49 on the PS3, are ready in time and take under 1 ms to copy; the title demo's unpacking fell from 34 ms to between 1 and 7. The time on the PS3 is to be measured. |
| 2026-12-30 | GXP-52 | User | `fzgx-aa56.pkg` on the PS3, from its log. Two late pictures of an opening together, in retraces: machine select 13 to 5, title demo 20 to 10, flyover 15 to 6 and 2 more soon after; the mode select, which reads 19 files, 8 to 7. Vertex work: machine select 86 to 19 ms for some 1,300 lists, title demo 138 to 32 ms for some 2,450. The wait for the SPEs is under 1.4 ms in the seconds of these openings. Unpacking: 49 ms to under 3 (machine select), 122 to 13 (title demo), 52 to 8 (flyover). What is left on the graphics thread is textures, 48 ms of 78 at the machine select. |
| 2026-12-30 | GXP-52 | Claude | `fzgx-aa57.pkg`: the spare SPEs convert the textures alone (`ps3/gx/texjob.c`), and 21 MB of files that scenes read again stay in memory (`ps3/dvd/resident.c`); docs/native-design.md, "Loading". On the PC 800 textures of Big Blue and 600 of Fire Field are the same as the PPU's, and five pictures of the two courses are the same as with aa56's code, with the game's measured model times fixed: it chooses machine models by them, so they differ from run to run. The 26 pictures compared for aa56 were nearly all logos and showed little. In RPCS3, alone on the PC, the title demo's first two pictures took 9.5 and 12.5 ms to draw, 4.4 of them textures, and the machine select's 9.3 ms, 1.5 of them textures. The files are in memory 7 s after the start. The time on the PS3, and the mode select, are to be measured. |
| 2026-12-30 | GXP-52 | User | `fzgx-aa57.pkg` on the PS3, a run of one minute, from its log. The late pictures of an opening, in retraces, against aa56: mode select 7 to 2, machine select 5 to 2, title demo (same course) 10 to 6, Big Blue's flyover 8 and still 8, race start 4 and still 4. Textures on the graphics thread: machine select 58 to 12 ms, title demo 41 to 13, flyover 7 and still 7. Reads: mode select 84 ms to none in the log, title demo 22 to 7, flyover 30 to 19. The wait for the SPEs is at most 12 ms in the second of an opening. What is left is the game's own step: 85 ms in the title demo, 80 in the flyover, 59 at the race start, of which reads and unpacking explain 15 to 26. The rivals' lines (`enemy_line/`) were meant to stay in memory, but the list has a wrong path for them. The mode select was opened 15 s after the files were ready, so not before that. |
| 2026-12-30 | GXP-52 | Claude | `fzgx-aa58.pkg`: a build that times each function of the game (`tools/calltimes.py`) showed that much of a scene's opening is waiting for retraces, which only the GameCube needed. They are gone, as are the draws that measured the machines' models, and three packed files stay unpacked; docs/native-design.md, "Loading". The machine settings stood still for 521 ms on the PS3, which the log left out as it was more than 8 retraces: it now has everything up to 60. The longest step in RPCS3, aa57 against this: machine settings 468 to 50 ms, flyover 58 to about 16, title demo 29 to 22, the change into the title demo 34 to under 14. On the PC five pictures of Big Blue and Fire Field are the same. RPCS3 shared the PC with other work, so these are rough; the time on the PS3 is to be measured. |
| 2026-12-30 | GXP-52 | User | `fzgx-aa58.pkg` on the PS3 at 1080p, Auto, from the start of the game, from its log (348 s: Big Blue finished, 1 min 50 s of Fire Field, the flyovers of both and of course 17). No late picture in the flyovers or the races after their first pictures: all 24 are at the opening of a scene or of the results, in 18 of the 348 seconds. The longest step, aa57 against this: machine settings 521 to 97 and 101 ms, title demo 85 to 52, Big Blue's flyover 80 to 38, race start 59 to 36 to 40. The longest picture of an opening, in retraces: title demo 6 to 4, flyover 5 to 2, race start 4 to 2, mode select and machine select still 2, machine settings 6 and 7. New in this log: the machine settings and the machine select also have a wait of 29 to 35 ms for the RSX, about 0.1 s before or after Auto goes from four samples to two. Likely cause, not tested: the scene opens with four samples, which are too many for its first pictures. The mode select was opened 20 s after the start. The logger had stopped, so the first 6 min 45 s of an earlier session are missing. |
| 2026-12-30 | GXP-52 | Claude | `fzgx-aa59.pkg`, for what is left of the openings; docs/native-design.md, "Loading". Each line of the log cost the game's thread 0.44 ms on the PS3 (41 names in 18 ms), and the machine settings write about 100: a thread of its own sends them now. The load queue slept up to 1 ms after each of about 40 steps; now only when nothing moved. The chosen machine's pictures are read ahead when it is chosen, and the menus' and results' files stay in memory (32 MB in all). Auto antialiasing goes to two samples when a scene opens files. In RPCS3 the machine settings' step went from 47 ms to under 15 in two runs, with no reads of the disk. The five checks pass, with a new test of the reads ahead, and five pictures of Big Blue and Fire Field are the same. RPCS3's wait for the RSX at that place was 2 to 7 retraces in earlier packages and 9 to 14 now; it differs from run to run, and only the PS3 can say what the change to two samples costs there. |
| 2026-12-30 | GXP-52 | User | `fzgx-aa59.pkg` on the PS3 at 1080p, Auto, from its log (160 s: title demo, mode select, machine select, machine settings, the flyover and a finished race of Big Blue, results). 8 late pictures in 6 of the seconds, all at openings; aa58 had 24 in 348 s. None at the mode select and the results. The machine settings' longest step went from about 100 to 59 ms, the title demo's from 52 to 45, the flyover's from 38 to 33, the race start's is 35. No reads of the disk at the machine settings. The RSX took at most 14.8 ms from the flyover on. |
| 2026-12-30 | GXP-52 | Claude | `fzgx-aa60.pkg`, for the 59 ms of the machine settings: 16.5 were unpacking and 9.6 copying. Copies use AltiVec now, and the two files that the menus load again and again stay unpacked; docs/native-design.md, "Loading". In RPCS3 those two take 0.06 ms each, where they took 1.5 and 1.9. The five checks pass, with new tests of the copy and of the kept files. |
| 2026-12-30 | GXP-14 | User | `-mptr32`, `-mlong32` and `-ffp-contract=on` are not wanted upstream (gcc-PS3 #2). The port should no longer rely on them; docs/PSL1GHT-fixes.md, "Withdrawn". |
| 2026-12-30 | GXP-14 | Claude | A first look at the way without them: GCC's own `-m32`, which ps3dev's compiler has unpatched, gives 4-byte pointers and `long`. All 497 game files compile with it, and `-Wa,-a64` makes 64-bit objects of them that hold only common relocations. Not linked or run: its calls pass arguments and save registers another way, so calls between the game and PSL1GHT need glue, and fused multiply-adds need another answer. |
| 2026-12-30 | GXP-52 | User | `fzgx-aa60.pkg` at 1080p with Auto. The whole benchmark, 20 courses of 2,700 pictures: 6 late pictures; course 17 has 4, courses 14 and 27 one each, 17 courses none. One cup: 4 late pictures in the races, one just after Fire Field's finish and three in Big Blue. The machine settings' longest step is 13 ms, from 59. The winning run opens with a step of 240 ms and the interview with 168. |
| 2026-12-30 | GXP-52 | Claude | Course 17's late pictures: the light took the RSX from 12 to 15.6 ms within seconds, and Auto changed to two samples only after that. It now changes when the rise points past 16.2 ms, and while at two samples holds anisotropy on see-through draws to 4X. That matters for Big Blue's water alone: 4.6 million of the samples there, 2.4 million for all solid draws. Sprites, crowds and rain take next to none more. Not yet measured on the PS3. |
| 2026-12-30 | GXP-52 | Claude | At 1080p the finishing place, the winning run's panels and the interview's texts now have two pixels a unit, as the menus do. The GameCube's logo and name are gone from Casino Palace's neon signs, the winning run and the interview; docs/native-design.md, "Signs that named the GameCube". |
| 2026-12-31 | GXP-52 | User, PS3 | aa61 at 1080p Auto, five minutes: the flyovers of Big Blue, Fire Field and Casino Palace, some seconds of the first two races and a full Casino Palace race. No late picture in any flyover or race; the 20 repeated retraces are all at a scene's first pictures (1 to 3 each, steps of 32 to 43 ms). Two samples in 73% of the pictures. The neon signs draw. Not run: the benchmark, a cup to the interview. |
| 2026-12-31 | GXP-14 | Claude | `-m32` is ruled out: its code needs a CPU in 32-bit mode, which lv2 does not give, and fails in QEMU. 4-byte pointers by `mode(SI)` work in GCC without the patches; a prototype plugin that gives it to all pointers compiles 494 of 497 game files. Not linked or run in the game. docs/PSL1GHT-fixes.md, "Withdrawn". |
| 2026-12-31 | GXP-14 | Claude | The plugin builds the whole game with ps3dev's unpatched compiler (`make PTR4=1`). Host tests pass, 10 benchmark pictures of four courses are pixel for pixel those of the present build, RPCS3 runs it into a race. build/fzgx-aa62-plugin.pkg waits for the PS3; the patched compiler stays the default until then. |
| 2026-12-31 | GXP-52 | User, PS3 | The full benchmark on aa61, 1080p Auto: 1 late picture of 54,000 (aa60: 6), in course 10; courses 17, 14 and 27 have none now. The RSX takes 9.4 ms a picture on average (10.2). The late one: two samples already, and see-through draws of 8.1 ms a picture over that second, against 4 around it. In courses where both runs drew the same, the game thread's mean differs by about 1%: the measure for the plugin's build. |
| 2026-12-31 | GXP-52 | Claude | Green Plant's late picture, traced whole at 1920x1080 on the PC: see-through draws cover the screen 2.05 times. The forest behind the track is the most of it, 188 cards and 1.10 screens, then the ribs of the track, 0.56. The load is even over 20 pictures around it; no one draw is to blame. A quarter of the cards' pixels have an alpha of 0, yet the RSX read and wrote the picture for each: the test that drops such pixels was not on for draws with a constant destination alpha. It is now, where one pass does (1080p): 0.28 screens less to blend, and the picture is the same to the last bit, as are one each of Fire Field and Lightning. Cutting the cards saves 0.01 screens, dropping an alpha up to 8 of 255 0.01 to 0.02: neither is worth it. `fzgx-aa63.pkg` and `fzgx-aa63-plugin.pkg` (in place of aa62) wait for the PS3. |
| 2026-12-31 | GXP-14 | User, PS3 | aa63-plugin, the benchmark at 1080p Auto: 18 courses with 1 late picture (course 25), then frozen 8 seconds into course 10, before its heavy moment. The game thread's mean is that of aa61 (0.5% less over 14 courses), the GP thread's 9% more. |
| 2026-12-31 | GXP-14 | Claude | Both were faults of the plugin. 64-bit atomics lost their upper half, so the game waited for ever once its command stream passed 4 GB; and `memcpy` was not known to GCC in the layer, so small copies were calls. A PC build whose stream starts just below 4 GB (`GP_FIFO_START`) freezes with the old plugin at picture 821 with the console's own message. With the new one it runs on past 5,500, and its picture is that of the normal build. The layer's calls to memory functions are 79 again, as in the normal build. `test.c` has both cases. Host tests pass; RPCS3 runs both the package and the 4 GB build. `fzgx-aa64-plugin.pkg` waits for the PS3; aa62-plugin and aa63-plugin must not be used. |
| 2026-12-31 | GXP-14 | User, PS3 | aa64-plugin, the full benchmark at 1080p Auto: all 20 courses to the end, 20 minutes, no freeze. The means of all courses against aa61: game thread 0.5% less, GP thread 0.2% more, RSX 0.5% more, all within what two runs differ by. 1 late picture of 54,000, the same one in course 10 (1149): the see-through draws of that second took 7.6 ms a picture, before 8.1, so the clear pixels were not enough. |
| 2026-12-31 | GXP-14 | Claude | The port no longer uses the three GCC patches that were turned down: `ps3/Makefile` has only the plugin, and `docker/ps3` (`fzgx-ps3dev:5`) the release's own compilers, so it builds in minutes. With the new images: the layer, the SPU programs and all 497 game files compile, 553 objects share 6,501 definitions without a difference, `callcheck.py` gives the same report as with the patched compiler, the host tests pass (`gx_test` and `thread_test` only without other work on the PC), and the matching build is intact. |
| 2026-12-31 | GXP-14 | Claude | Auto lightens Green Plant's trees under heavy load: with two samples and two pictures in a row above 13.5 ms, the faint edges of leaves are left out, a third of the pixels that the trees blend. In aa64's benchmark 13 of 1,134 seconds averaged above that. On the PC, of the 20 courses only 10 and 11 have draws that it touches. By an estimate of 1.6 ms for a screen of blending it saves about 0.6 ms in the late picture; the PS3 must show whether that is enough. `fzgx-aa65.pkg`, built with the plugin and the new image, waits for the full benchmark. |
| 2026-12-31 | GXP-14 | User, PS3 | aa65, the full benchmark at 1080p Auto: all 20 courses, 54,000 pictures, 0 late. This is the benchmark half of the finish line; the cup run is open. One run, and only 1 picture was late before, so it does not show how much the thinner trees save. The limit was up for 10% of all pictures, more than the 13 of 1,134 seconds expected from means, but it only acts in Green Plant. Left idle afterwards for 36 minutes, the title demos had late pictures in two places past the benchmark's 45 s: Green Plant (course 10) 52 s in, for 3 s, where the RSX took 17.6 ms a picture, 9.7 of it see-through draws; and Big Blue (14) 171 s in, for 3 s, where the graphics thread took 14 to 29 ms and the RSX 13. |
| 2026-12-31 | GXP-14 | User, PS3 | The Emerald Cup on aa65 at 1080p Auto: 2 late pictures while racing, both on Green Plant: Intersection at 20:14:49 and 20:14:50, where the RSX took about 13.8 ms on average. All other late ones were at loads. The rivals' shadows were black squares with spots. |
| 2026-12-31 | GXP-14 | Claude | The rivals' shadows: the game makes the 30 pictures once for a cup, and a shortage of graphics memory on the settings screen threw them away. They now stay. With a shortage forced on the PC, the old build reads over 200 textures from memory that never held them, the new one none. |
| 2026-12-31 | GXP-14 | User, PS3 | One heavy view of Green Plant: Intersection with 11 ways to draw it, RSX ms: as it is 12.7 to 13.0, faint edges of leaves left out 12.7, leaves with a smaller mipmap 12.2, without leaves 10.1, without fog 11.8 (and 1.0 to 1.6 less in the lighter views). So aa65's thinner trees go. |
| 2026-12-31 | GXP-14 | User | The fog may differ from the GameCube's as long as it looks reasonable to a player without a comparison side by side. |
| 2026-12-31 | GXP-14 | Claude | Big Blue: Drift Highway, grouping draws by material: in the heaviest recorded picture (1,838 lists) the material work left is 98% with today's rules for order, 81% if lists without a box could be passed, 75% if all known solid ones were free. Not built: much code for little. On the PS3 the last step of each list, 281 of 1000 there, is larger; the log now splits it into alphas, programs, places and the rest. `fzgx-drift-test.pkg` measures it. |
| 2026-12-31 | GXP-14 | User, PS3 | aa66: with the RSX's fog unit, machines and scenery were at times the plain colour of the fog. Otherwise the fog looks the same as before. |
| 2026-12-31 | GXP-14 | Claude | Its cause: a flip resets the fog unit, and the curve went again only when the first program after it had fog. On the PC, 13,499 of 185,771 fogged program changes in a race had no curve, in 204 pictures. It now goes again after every present. `fzgx-aa67.pkg` and a new `fzgx-drift-test.pkg` wait for the PS3. |
| 2027-01-01 | GXP-14 | User, PS3 | Big Blue: Drift Highway, the whole demo of three minutes at 1080p Auto: 10,800 pictures, 3 late. In its heaviest second a display list takes the graphics thread 8.2 us: TEV 1.26, textures 1.46, state 1.10, constants 0.64, XF 0.34, finding it 0.59, its alpha 0.62, programs 0.44, where its vertices are 0.59, sending 1.1. No single step stands out. |
| 2027-01-01 | GXP-14 | User | Next: drawing work to the SPEs, far jets thinned first, textures in main memory measured again; then a bounded experiment with vector code on the PPU, which also has to show whether replays and ghosts drift. |
| 2027-01-01 | GXP-14 | Claude | Jets more than 10 units away are thinned first. `fzgx-aa68.pkg` has it and the fog's fix. `fzgx-xdr-test.pkg` runs Fire Field: Cylinder Knot, Green Plant: Intersection, Big Blue: Drift Highway, Sand Ocean: Surface Slide and Mute City: Twist Road, each with textures in the RSX's memory and in main memory, with MSAA 2x and 4x. Both wait for the PS3. |
| 2027-01-01 | GXP-52 | Claude | The first test of textures in main memory on the PS3 was void: the 64 MB for them were not to be had (address 0), so all its runs had the textures in the RSX's memory. Since 2026-12-30 files that stay in memory or are unpacked ahead take up to 84 MB. It had failed in RPCS3 in the same way, which was overlooked. The measurement of 2026-12-24 stands: its log has the memory mapped. Textures now get as much main memory as there is, up to 64 MB. That counts without the test too: it is where they go when the RSX's memory is full. The new test package says for each run how much was in main memory; in RPCS3 Fire Field: Cylinder Knot had 6 MB there and both kinds of run were valid. |
| 2027-01-01 | GXP-14 | Claude | Drawing work to the SPEs, first step: the command reader's SPE hashes the registers that set up a draw, and the graphics thread recalls the finished setup by that hash in place of working it out (`docs/native-design.md`). Host: 1.98 million recalled setups in eight courses compared with the full work, 0 different; 90 to 93% recalled; 13 pictures of Cylinder Knot, Intersection and Surface Slide the same bit for bit as without it. The first hash knew only 57%: it had the camera's zoom and the animated TEV colours in it. The SPE's program has 208 of its 256 KB. Open: the gain on the PS3 (`fzgx-recall-test.pkg`). |
| 2027-01-01 | GXP-14 | User | PS3, `fzgx-aa68.pkg`, a cup at 1920x1080 with Auto: the fog of the RSX's unit cannot be told from the one before, and all shadows are right. The unit is now always in use and its option is gone. |
| 2027-01-01 | GXP-14 | Claude | The log of that cup: none late while racing at Fire Field: Cylinder Knot, Double Branches and Half Pipe, one at Green Plant: Intersection, four at Big Blue: Ordeal, where the RSX took up to 14.9 ms a picture with two samples, 3.2 to 4.6 of them the ripples on the water. At each race's start one picture takes the game 34 to 38 ms. |
| 2027-01-01 | GXP-14 | Claude | The box that says how many tickets were won (interview, winning run, story) was not at 2x like the other message boxes; the user saw it on the PS3. Fixed, and compared in pictures of the PC build at 1920x1080. Not yet seen on the PS3. |
| 2027-01-01 | GXP-52 | Claude | Trial of AltiVec in the game's maths, for whether replays and ghosts drift: matrix products, copies and points through a matrix. They do not, if the operations keep their order. `mathutil_test` passes with them (484,000 calls beside the GameCube's machine code), and races at Big Blue: Drift Highway, Green Plant: Intersection and Sand Ocean: Surface Slide, 7,557 pictures on the PC, had all 30 machines at the same bits. The control, a product summed from the other end, had the first machine 40 units away after 15 seconds and 663 at the end. Not in the game: these kernels are at most 5% of its thread, and the gain is not measured. |
| 2027-01-01 | GXP-52 | Claude | `fzgx-vector-test.pkg`, some 7 minutes: times those kernels both ways on the PS3, compares their bits, then runs three courses twice, scalar and vector. Its start was tried in RPCS3. |
| 2027-01-01 | GXP-52 | Claude | `fzgx-vector-test.pkg` on the PS3: the same bits as on the PC, but slower. A matrix product took 273 ns against 62, a point 111 against 33. The game's thread took 7.5 ms against 6.5 at Big Blue: Drift Highway and 7.2 against 6.7 at Sand Ocean: Surface Slide. Cause: GCC sends each `vec_splat` through memory, docs/PSL1GHT-fixes.md, entry 26. Its case of a matrix just written (598 ns scalar) is void: the values shrank to denormals. `fzgx-vector-test2.pkg` corrects both; not yet run on the PS3. |
| 2027-01-01 | GXP-52 | Claude | `fzgx-vector-test2.pkg` on the PS3, without GCC's fault: a matrix product 62 ns in AltiVec, 57 scalar; a point 29 and 31; push and pop 77 and 46. The game's thread took 7.1 ms against 6.5 at Big Blue: Drift Highway, 6.8 against 6.7 at Sand Ocean: Surface Slide. The trial ends here: AltiVec keeps replays exact but gains nothing in these kernels, which stay scalar. `vec_splat` is a regression since GCC 9 and still in trunk. |
| 2027-01-01 | GXP-52 | User, PS3 | `fzgx-recall-test.pkg`: recalling draw setups saves nothing. Graphics thread, a picture, worked out and recalled: 5.29 and 5.68 ms on Big Blue: Drift Highway (5 and 10 late of 10,800), 4.30 and 4.28 on Green Plant: Intersection (none late). What the calculations saved went into reading the kept setups from memory. |
| 2027-01-01 | GXP-14 | Claude | The costly ripples at Big Blue: Ordeal were drawn twice, the first time over the whole picture before the track covers them. That layer now waits for the second and its hidden pixels are left out: 0.89 screens to 0.05 and 2.67 to 1.34 in two traced pictures, which look the same (at most 2 of 255). Nothing had to be thinned. Under load, Green Plant's leaves read up to one smaller level of their textures, 0.7 ms on the PS3 when it was tried there. Both are in `fzgx-aa71.pkg`; all checks pass, and RPCS3 draws Ordeal right. The PS3 must show the gain. |
| 2027-01-01 | GXP-52 | User, PS3 | `fzgx-xdr-test2.pkg`, textures in the RSX's memory and in main memory, all 20 runs valid (6 to 8 MB of textures moved). RSX, a picture, mean of Fire Field: Cylinder Knot, Green Plant: Intersection, Big Blue: Drift Highway, Sand Ocean: Surface Slide and Mute City: Twist Road: 7.73 and 7.57 ms with MSAA 2x, 11.22 and 11.16 with 4x. Without the very first run, which is not comparable, main memory is 0.1 to 1.7% faster in each pair, but it always ran second. Late: 5 and 3 of 6,000 with 4x, none with 2x. So main memory costs nothing and gains next to nothing. |
| 2027-01-01 | GXP-52 | User, Claude | Removed, as neither gains anything on the PS3: the recall of draw setups and the option for textures in main memory. Textures still go to main memory once the RSX's own is full. All checks pass, and Big Blue: Ordeal and Green Plant: Intersection ran in RPCS3; five pictures of their races in the PC build are the same as before, to the bit. `fzgx-aa72.pkg` has it. |
| 2027-01-01 | GXP-14 | User, PS3 | `fzgx-aa72.pkg`, a cup at 1920x1080 with Auto: one late picture of some 56,700 while racing, at Big Blue: Ordeal (4 there with aa68). Fire Field: Cylinder Knot, Green Plant: Intersection, Double Branches and Half Pipe had none. At Ordeal the ripples took the RSX 0.94 ms a picture on average (1.78 with aa68), all of it 10.2 ms (10.7). Five more were late in the second after the finish line at Cylinder Knot, where the RSX took 16.1 ms. What is left else: one at each race's start, and 0.2 to 0.25 s where the winning run and the interview load. |
| 2027-01-01 | GXP-14 | User | Loading hitches are not worth more work. To do: the late pictures after Fire Field's finish, and what the late one at Big Blue: Ordeal was. |
| 2027-01-01 | GXP-14 | Claude | Fire Field: Cylinder Knot was late from some 18 to 47 pictures after the finish. The game now says when a player is over the line (`gx_rsx_rush`), and with Auto at 1920x1080 the jets and the levels of see-through textures give way from there, with their usual fade. In `fzgx-aa73.pkg`, not yet seen on the PS3. |
| 2027-01-01 | GXP-52 | Claude | The late picture at Big Blue: Ordeal was the RSX's: two samples already, in a second of 13.8 ms a picture on average (solid 3.9, ripples 2.9, copies 2.4, light 2.3, haze 1.2, depths 0.4). All of the cup's six heaviest seconds are on that course. Over the cup, "copies" (clears, and the mean of the samples) are 2.67 of 9.80 ms, 27%: 2.1 ms in a picture with two samples and 4.4 with four, whatever it shows. In a heavy view of Ordeal the blended sky fills the picture and the track then covers all of it. `fzgx-resolve-test.pkg` times clears, ways to take the mean, and whole layers, each alone; it ran through in RPCS3. |
| 2026-12-22 | GXP-23 | Claude | The opening movie no longer stops the game in RPCS3. This needs a check on the PS3. |
