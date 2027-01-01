# PSL1GHT and ps3dev toolchain: shortcomings found by this port

Every toolchain or SDK problem that this port meets is recorded here, so that the fix can go upstream to
[PSL1GHT](https://github.com/ps3dev/PSL1GHT), [ps3toolchain](https://github.com/ps3dev/ps3toolchain) or
[ps3libraries](https://github.com/ps3dev/ps3libraries).

Checked against: PSL1GHT `4c139d963` (2026-12-22), ps3toolchain `nightly-2026-12-17` (PPU GCC 13.2.0, newlib 1.20.0).

## Rules

1. Add an entry when the problem is found, even if the port works around it. Name the workaround and where it is.
2. Say how it is known. **Tested**: a test shows it. **Read**: it follows from the source or the disassembly.
   **Reported**: another project says so and it is not checked here.
3. Check the current PSL1GHT master and its open and closed pull requests before adding an entry.
4. Put patches in `upstream/<repository>/`.
5. A person reviews and submits each fix. PSL1GHT's
   [AI policy](https://github.com/ps3dev/PSL1GHT/blob/master/AI_POLICY.md) needs AI use to be disclosed, and a
   submitter who understands the change. For RSX fixes, reviewers have asked for a PSL1GHT sample that shows the
   problem on a real PS3.
6. From entry 14 on, a new bug gets a small test program for a real PS3 as well as its patch. It shows the result with the
   old and the new code. Earlier entries get one when their patch is prepared.
7. Submit patches one at a time during development, not all at the end. Towards the end, go through this list again and
   submit what is left.
8. `upstream/ps3toolchain/hwtest` makes a package that runs the tests of the GCC patches on a PS3 and shows the results.
   `upstream/psl1ght/hwtest` does the same for entries 1 to 5 and 7 to 10. It has the old and the patched code in one
   program, draws with both, reads the picture back, and writes the details to `/dev_hdd0/tmp/psl1ght-tests.txt`.
9. RPCS3 is a first check only. A result from it is not hardware proof.

## Withdrawn: `-mptr32`, `-mlong32`, `-ffp-contract=on`

A maintainer objected in [gcc-PS3 #2](https://github.com/ps3dev/gcc-PS3/pull/2): options that change the size of basic types are
doubtful, changes across `rs6000.cc` are a burden to keep, and what GCC 14 has should come with a newer GCC, not as a backport. The
three patches were taken out of the pull request on 2026-12-28; only the `-Os` fix (entry 12) is left in it. This port does not depend on them
either since 2026-12-31: `ps3/Makefile` uses a plugin, and `docker/ps3` has the compilers of ps3dev's release as they are. What was found on the way:

- **GCC's own `-m32` does not work here** (tested 2026-12-31). Its objects link into a 64-bit program with `-Wa,-a64`, but the code expects
  a CPU in 32-bit mode, and lv2 runs programs in 64-bit mode. In QEMU `p[-1]` with a variable index leaves the address space, a 64-bit sum loses
  its carry, and `0xFFFFFFFF + 1 == 0` is false. The game's 497 files have about 8,600 indexed loads and stores, 1,000 instructions that
  take a carry in and 8,500 that compare their result with 0, so glue at the calls cannot repair it.
- **`__attribute__((mode(SI)))` on a pointer type does work**, in GCC 7.2 and 13.2 without the patches. PSL1GHT uses it already
  (`ATTRIBUTE_PRXPTR`). By hand it would be needed at every pointer in a structure, array or static variable of the game.
- **What the port uses: a GCC plugin**, [ptr4.cc](../tools/ptr4/ptr4.cc), gives it to all pointers, makes `long` 4 bytes, and fuses products within an
  expression as `-ffp-contract=on` should. It needs `g++` and a GCC that can load plugins, as ps3dev's release for
  Linux can. With the unpatched compiler of that release (13.2, nightly 2026-12-17), on 2026-12-31: the whole game compiles and links, all variables are at
  their original places, no shared structure differs in 553 objects (`tools/abicheck.py`), the host tests pass, 10 pictures of four
  courses are equal to the present build's to the pixel, and RPCS3 runs it into a race. The code is 1.5% larger.
  A full benchmark on a PS3 (20 courses, 20 minutes) has the times of the patched compiler, to 0.5%.
- **Two faults of the plugin's first version**, found on the PS3 on 2026-12-31 and corrected. Inside GCC `size_t`, `unsigned long` and the
  64-bit integers of functions such as `__atomic_load_8` are one type, and the plugin made all of them 4 bytes to get a 4-byte
  `size_t`. So 64-bit atomics lost their upper half: the game froze after 17 minutes, as its command stream passed 4 GB. And only
  `__builtin_memcpy` was changed, not `memcpy`, which GCC then took for an unknown function: each copy of 4 bytes was a call, and the
  GP thread took 9% longer. The plugin now goes by the names in GCC's own table (`builtins.def`). `tools/ptr4/test.c` has both cases, and
  `-DGP_FIFO_START=0xFF000000ull` makes a build of the game that passes 4 GB within a minute.
- With 4-byte pointers GCC 13.2 has no way of its own to load a variable's address into one ("unrecognizable insn"); the plugin
  loads all 8 bytes and keeps the low ones. `-Os` still needs entry 12.
- A fault of 4-byte pointers, with `-mptr32` and with the plugin alike: every AltiVec load or store by address but `vec_ld` and `vec_st` (`vec_lvsl`, `vec_lde`,
  `vec_ste`, `vec_dst`, `vec_lvlx` and others) stops the compiler, "in copy_to_mode_reg, at explow.cc:657". Tested 2026-12-30, and with the plugin
  2027-01-01. `ps3/os/copy.c` uses only the two that work. The others work as inline assembly with the address in a register. The
  plugin could make these built-in functions' addresses 8 bytes; not done, as nothing needs it yet.

## How to submit the GCC patches

Open GCC pull requests against [ps3dev/gcc-PS3](https://github.com/ps3dev/gcc-PS3) (`master` is the PPU's GCC 13.2.0), not
ps3toolchain. ps3toolchain's `patches/gcc-13.2.0-PS3.patch` is generated from it with `ps3-patch.sh`.

Each of `fp-contract-on`, `os-register-helpers` and `mptr32` applies alone (checked against ps3toolchain `2b1016d`).
`mlong32` needs `mptr32` first. With all four, the whole toolchain builds from
source with these scripts on Ubuntu 26.04 (GCC 15.2), with C++, newlib, GDB and the SPU tools. libc, libm, libstdc++ and
libgcc define the same symbols as in the release, and PSL1GHT `4c139d963` and its 45 samples build with it (2026-12-22).

The state of each entry is also in the Patches tab of [board.html](../plan/board.html), which saves to
[patches.js](../plan/patches.js).

## Summary

| # | Where | Problem | Known by | Hardware proof | State |
|---|---|---|---|---|---|
| 1 | librsx | `rsxSetVertexProgramConstants` writes wrong constants and a corrupt command stream | Tested in QEMU and RPCS3 | No | Patch and PS3 test ready |
| 2 | newlib | `setjmp`/`longjmp` lose the upper half of 64-bit registers | Tested in RPCS3 | No | Patch and PS3 test ready |
| 3 | librsx | `rsxSetupContextData` puts the buffer end 4 times too far away | Tested on PS3 | Yes | Merged: PSL1GHT #208 |
| 4 | librsx | `rsxSetUserCallback` stores a callback the dispatcher cannot call | Tested on PS3 | Yes | Merged: PSL1GHT #208 |
| 5 | libusb | `usbRegisterExtraLdd` passes a structure on its own stack | Read, effect not shown | No | PS3 test ready |
| 6 | GCC | Pointers use 8 bytes; the PS3's own ABI uses 4 | Tested | Passed on a PS3, 2026-12-22 | **Withdrawn**, 2026-12-28: not wanted upstream (gcc-PS3 #2) |
| 7 | librsx | No call to set the line width | Read | No | Patch and PS3 test ready |
| 8 | librsx | Only two vertex data types have names | Read | No | Patch and PS3 test ready |
| 9 | net | `sendto` fails if `sin_len` is 0 | Reported; not so in RPCS3 | Reported by melee-ps3 | PS3 test ready |
| 10 | librsx | Draws after a flip are lost until state is bound again | Tested in RPCS3 | Reported by melee-ps3 | PS3 test ready |
| 11 | librsx | The shader structure change breaks source without a migration note | Tested | n/a | Patch ready |
| 12 | GCC | `ppu-gcc -Os` crashes on ordinary functions | Tested | Passed on a PS3, 2026-12-22 | Open: gcc-PS3 #2, which now holds only this |
| 13 | GCC | `-ffp-contract=on` silently means `off` | Tested | n/a | **Withdrawn**, 2026-12-28: not wanted upstream (gcc-PS3 #2) |
| 14 | GCC | No 4-byte `long`, which source from 32-bit consoles expects | Tested | Passed on a PS3, 2026-12-22 | **Withdrawn**, 2026-12-28: not wanted upstream (gcc-PS3 #2) |
| 15 | PSL1GHT sample | `msgdialog` shows its last dialog without an OK button | Tested | Passed on a PS3, 2026-12-22 | Merged: PSL1GHT #204 |
| 16 | ps3dev releases | `pkg-config`, libtool and `*-config` files name the build machine's folder | Tested | n/a | Patch ready |
| 17 | sprxlinker | Accepts a program whose imports the linker script left out; it then crashes | Tested | n/a | Patch ready |
| 18 | librsx | No call for the vertex data base offset | Read | No | To do |
| 19 | librsx | Small state calls cost much more than the words they write | Read, compared in QEMU | n/a | To do |
| 20 | librsx | The RSX heap's lists are in RSX memory, slow to walk | Measured on a PS3, cause read | No | To do |
| 21 | PSL1GHT `io/pad.h` | `padCapabilityInfo` names the wrong bits: `has_vibrate` is never set | Tested with ppu-gcc | No | To do |
| 22 | librsx | A scaled blit with a source of 2160 lines stops the RSX | Tested on PS3 | Yes | To do |
| 23 | rsx-cgc | `-help` prints 84 false errors; a comparison made a number takes three instructions for one | Tested | n/a | To do |
| 24 | PSL1GHT `rsx/gcm_sys.h`, `rsx/nv40.h` | Wrong comment on `GCM_REPLACE`; the stencil registers have front and back swapped | Read | n/a | To do |
| 26 | GCC | `vec_splat` goes through memory instead of one instruction, on any CPU without VSX; since GCC 9, still in trunk | Tested | Timed on a PS3, 2027-01-01 | sagemono will submit it to GCC |

## Details

OpenAI Codex drafted the PR descriptions below and checked the local branch contents. Review and edit each description before submission and include the implementation and validation assistance recorded for that patch.

### 1. `rsxSetVertexProgramConstants`

`ppu/librsx/commands_impl.h`. Three faults:

- In each full block of 32 floats, the second `memcpy` copies `value` again, not `&value[16]`.
- The remaining floats are assigned to a `u32`, which converts 1.5 to the integer 1. The bits must be copied.
- The code moves `context->current` itself, then `RSX_CONTEXT_CURRENT_END` moves it again. The words between are old data
  that the RSX reads as commands.

**Test:** the old and the new function, compiled for big-endian PPC64, wrote 1 to 512 floats. The stream was then decoded.
The old function was wrong for 512 of 512 sizes, the new one for 0. The test package draws with the constants instead: in
RPCS3 the old function gives wrong colours for all of 7 sizes, the new one for none.

**Patch:** [rsxSetVertexProgramConstants.patch](../upstream/psl1ght/rsxSetVertexProgramConstants.patch).

**Earlier work:** Cruslan reported the first two faults in PSL1GHT #172 and #173. Both were closed; the reviewers asked for
a sample that shows the problem on hardware. Their version still moves `current` twice.

**In this port:** not used. The Melee code calls `rsxLoadVertexProgramParameterBlock`, which does not have these faults.

**PR draft: Fix RSX vertex program constant uploads**

Upload the correct second half of each full block, preserve trailing floats as raw bits, and advance the
command cursor once. The QEMU stream decoder passed all 512 sizes with the fix, and the RPCS3 draw test passed
all seven cases. Attach the sample and record real PS3 results before submission.

**Submission:** PSL1GHT `fix/rsx-vertex-program-constants`.

### 2. newlib `setjmp` and `longjmp`

The disassembly of `libc.a` shows `stw`/`stwu` for r1, r2, r13 to r31 and LR, and `lwz`/`lwzu` to load them. The PPU
compiler uses 64-bit registers, so a `u64` or `s64` that is live in r14 to r31 loses its upper 32 bits after `longjmp`.
Addresses survive, because PS3 user addresses are below 4 GB. That can hide the fault.

**Patch:** [newlib-1.20.0-setjmp-64bit.patch](../upstream/ps3toolchain/newlib-1.20.0-setjmp-64bit.patch). newlib fixed this
itself in 2022; the patch has its current `setjmp.S` and buffer size. It applies after `newlib-1.20.0-PS3.patch` and can be
folded into it. `jmp_buf` grows from 512 to 560 bytes, so libraries that keep one in a structure must be built again.

**Test:** the package fills r14 to r30, f14 to f31 and v20 to v31, and compares them after `longjmp`. In RPCS3 the old code
loses the upper half of all 17 general registers, the new code nothing.

**In this port:** Melee has a 64-bit version in `ps3/os/setjmp.S`. This port will use it when that layer is copied (GXP-8).

**PR draft: Backport 64-bit PowerPC setjmp to newlib 1.20.0**

Save and restore full-width PPU registers so `longjmp` preserves live 64-bit values. The upstream backport
changes the PPU AltiVec `jmp_buf` from 512 to 560 bytes, so rebuild objects that allocate or embed it. In
RPCS3 the old routine truncated all 17 checked GPRs and the backport preserved them. Run the register test on
a PS3 before submission.

**Submission:** ps3toolchain `fix/newlib-setjmp-backport`. The existing `fix/newlib-setjmp-64bit` is a
separate 512-byte implementation. Choose one implementation for submission.

### 3. `rsxSetupContextData`

`ppu/librsx/init.c`: `context->end = (u32*)(addr + alignedSize - 4)`. `addr` is a `const u32*` and `alignedSize` is in
bytes, so the end is about 4 times too far away. Writes can pass the end of the buffer before the callback runs.
`rsxSetCurrentBuffer`, in the same file, casts to `u64` first and is correct. Cruslan also reported this in #172 and #173.

**Patch:** [rsxSetupContextData-end.patch](../upstream/psl1ght/rsxSetupContextData-end.patch).

**PR draft: Calculate the RSX command buffer end in bytes**

Use byte arithmetic when setting `context->end` so a full buffer invokes the callback before writes overrun
it. The upstream sample verified the bound and guard words on a PS3.

**Submission:** PSL1GHT `fix/rsx-context-buffer-end` points to [merged PR
#208](https://github.com/ps3dev/PSL1GHT/pull/208).

### 4. `rsxSetUserCallback`

`ppu/librsx/init.c`: it stores `cb` directly. `rsxSetupContextData` stores `__get_opd32(cb)`, which is the 32-bit
descriptor that `rsxContextCallback` reads. With the direct pointer, the first full buffer would jump to a wrong address.

**Patch:** [rsxSetUserCallback.patch](../upstream/psl1ght/rsxSetUserCallback.patch).

**PR draft: Store the OPD32 descriptor for RSX user callbacks**

Convert the callback with `__get_opd32` before storing it in the command context. On PS3, the old code crashed
on the first wrap and the fixed sample invoked the callback five times.

**Submission:** PSL1GHT `fix/rsx-user-callback` points to [merged PR
#208](https://github.com/ps3dev/PSL1GHT/pull/208).

### 5. `usbRegisterExtraLdd`

`ppu/sprx/libusb/usb_wrapper.c`: the `usbLddOpsEx` structure is a local variable. If the system library keeps the pointer,
it points to dead stack. Melee's `ps3/pad/gcadapter_cell.c` uses its own static copy for this reason. Not shown yet: that
the library does keep the pointer. The driver name is also always `"desc"`, and the caller's name is ignored.

**Test:** the package registers a driver and unregisters it with a copy of the structure. If that fails and the original
works, the library knows the driver by its address and so keeps it. RPCS3 accepts the copy, which says nothing about a PS3.

**PR draft: Verify the lifetime of USB extra driver callbacks**

Check whether LV2 retains the address passed by `usbRegisterExtraLdd`. The wrapper currently passes a
stack-local structure and uses a fixed driver name. Compare unregistering with the original structure and a
copy on PS3 before proposing a lifetime fix.

**Submission:** Investigation draft. No patch yet.

### 6. 8-byte pointers

`sizeof(void *)` is 8. System libraries use 4-byte pointers, so PSL1GHT needs `ATTRIBUTE_PRXPTR` and `__get_opd32`. For
console ports it also changes the size of every structure that holds a pointer. See
[ps3toolchain #129](https://github.com/ps3dev/ps3toolchain/issues/129).

**Workaround, tested with GCC 7.2 and 13.2:** `__attribute__((mode(SI)))` on a pointer type gives a 4-byte pointer. Data
pointers, function pointers and static initialisers all work, and loads are one `lwz`. The address of such a field is not
a normal `T **`; the compiler warns about it.

ps3dev's GCC patch is what allows this (`TARGET_VALID_POINTER_MODE` and `POINTERS_EXTEND_UNSIGNED` for cell64lv2). GCC 13.3
for PPC64 Linux says "invalid pointer mode 'SI'", so the host tests compile the game's files with `ppu-gcc` and link them
into the Linux program. Both compilers use the ELFv1 ABI.

**What it costs a port:** in F-Zero GX's own copy of the GameCube graphics library, one `void *` in a 32-byte object made
the object 40 bytes. The library wrote past the end of the caller's object, and textures with a palette were black. GCC
gave no warning, because the caller sees the object as plain integers. Each such field must be found and marked by hand
(`PTR32` in `decomp/include/types.h`, with size checks at compile time).

**Patch:** [gcc-13.2.0-mptr32.patch](../upstream/ps3toolchain/gcc-13.2.0-mptr32.patch) adds `-mptr32` to the PPU GCC.
Pointers, `size_t` and `ptrdiff_t` use 4 bytes; registers, `long`, function descriptors, TOC entries, constructor tables
and the calling convention stay as they are. It applies after ps3dev's own GCC patch. The PowerPC code already keeps the
size of a pointer apart from the size of an address, so it is about 60 lines. The default does not change.

**Test:** GCC's own `gcc.c-torture/execute`, about 1,650 programs, in QEMU at `-O0`, `-O1`, `-O2`, `-O3` and `-Os`, with and
without the option.
Two tests fail only with it, because they give `__builtin_setjmp` a buffer of 5 pointers and it needs 5 words of 8 bytes.
[mptr32.c](../upstream/ps3toolchain/tests/mptr32.c) passes at all levels. Every structure in F-Zero GX's 498 files has the
same layout as with `-m32`, when `-mlong32` (entry 14) is used too.

**How to mix the two sizes.** Libraries keep 8-byte pointers. Arguments and results pass between the two kinds of files.
A structure or a variable that holds a pointer does not, so these need care in a file with `-mptr32`:

- `stdout` and `stderr`: variables that hold a pointer, in glibc and in newlib's `struct _reent`.
- `argv`: an array of 8-byte pointers. Keep `main` in a file with 8-byte pointers.
- Calls that store a pointer through an argument, such as `strtok_r` and `strtol` with an end pointer: they write 8 bytes
  over a 4-byte variable. GCC gives no warning. Tested: the variable behind it was lost and the program crashed.
- A pointer passed as an `int`, through a cast function pointer or a declaration that differs from the definition. A pointer
  is extended with zeros and an `int` with its sign, so an address from `0x80000000` on comes out wrong. lv2's stacks are
  at `0xD0000000`, so the address of a local variable fails where one of a global works. `-Wcast-function-type` finds the
  casts. Tested: F-Zero GX's movie player stopped a PS3 this way.
- A back chain or a saved register on the stack is 8 bytes, so `uintptr_t` is too small to read one.
- Structures of PSL1GHT without `ATTRIBUTE_PRXPTR`.

`tools/abicheck.py` of this port compares the debug information of the two kinds of files and lists what differs.

**Still to do:** C++ (thunks, exceptions; `g++` does not have the option yet), a second build of newlib, libgcc and
libstdc++, and PSL1GHT itself (about 40 files use `ATTRIBUTE_PRXPTR` or `__get_opd32`).

`-fstack-protector` with `-mptr32` stops the compiler: "unrecognizable insn" at `stack_protect_set`, as the pattern takes only
an 8-byte guard and the option makes the guard 4 bytes. Tested with one function that has a `char[64]`. The
toolchain's libgcov is built for 8-byte pointers only, so `-fprofile-generate` was not tried; this port records with `-fprofile-arcs
-fprofile-info-section` and writes the files itself (`ps3/tests/profile.c`).

### 7. Line width

`NV40TCL_LINE_WIDTH` is in `nv40.h`, but there is no `rsxSetLineWidth`. Melee writes the method by hand in
`dev_line_width` (`ps3/gx/rsxdev_cell.c`): 6.3 fixed point, limited to 0x1FF. GX games need it for `GXSetLineWidth`.

**Patch:** [rsxSetLineWidth.patch](../upstream/psl1ght/rsxSetLineWidth.patch). The package draws lines of 1 to 32 pixels and
counts them. RPCS3 loses the first line after a clear, whatever its width; the package shows if a PS3 does too.

**PR draft: Add an RSX line width command**

Expose `rsxSetLineWidth` so applications can set the existing RSX line width method without writing FIFO words
themselves. The sample draws several widths and counts covered pixels. Record the results on PS3 before
submission.

**Submission:** PSL1GHT `feat/rsx-set-line-width`.

### 8. Vertex data types

`gcm_sys.h` names only `GCM_VERTEX_DATA_TYPE_F32` (2) and `GCM_VERTEX_DATA_TYPE_U8` (4). Melee also uses 5 (s16) and
7 (u8), both not normalised, by number (`ps3/gx/vtx.h`).

**Patch:** [vertex-data-types.patch](../upstream/psl1ght/vertex-data-types.patch) names all seven. The package draws one tile
with each type.

**PR draft: Name the RSX vertex data formats**

Define names and comments for all seven GCM vertex data formats while preserving the existing values. The
sample draws one tile per type to check decoding and normalization. Record the results on PS3 before
submission.

**Submission:** PSL1GHT `feat/gcm-vertex-data-types`.

### 9. `sin_len`

`struct sockaddr_in` has a BSD `sin_len`. Melee's `ps3/net/link_cell.c` says that `sendto` fails with `ENOENT` when it is 0.
Most portable code never sets it. PSL1GHT #179 changed address lengths; check whether it covers this.

**PR draft: Verify IPv4 address length handling in sendto**

Reproduce the reported `ENOENT` on PS3 by sending the same datagram with `sin_len` set to zero and to
`sizeof(struct sockaddr_in)`. Check how that result relates to PSL1GHT #179 before proposing code or
documentation.

**Submission:** Investigation draft. No patch yet.

### 10. State after a flip

Melee's `ps3/gx/rsxdev_cell.c` says that draws are dropped after a flip unless the program, attributes and textures are
bound again. This may be how the RSX works. If so, the documentation should say it.

**Test, in RPCS3:** after `gcmSetFlip`, a draw is lost unless the surface with its viewport and the vertex attributes are both
set again. The programs, their constants and the other state survive. On a PS3 more seems to go: in F-Zero GX the
fog unit's curve (`rsxSetFogMode`, `rsxSetFogParams`) was wrong where it was not sent again after a flip, and right in RPCS3. If a PS3 does the same, a sentence at `gcmSetFlip` in
the headers is the fix.

**PR draft: Document RSX state to rebind after a flip**

RPCS3 drops the first draw after `gcmSetFlip` unless the surface, viewport and vertex attributes are rebound.
Compare the same cases on PS3 and document the confirmed requirements in `gcm_sys.h`.

**Submission:** Investigation draft. No patch yet. This is separate from the flip-status flag documentation.

### 11. Shader structures

PSL1GHT `90882e3` (rsx-cgc) replaced the fields of `rsxVertexProgram` and `rsxFragmentProgram`. Code that fills them at
run time no longer compiles. A table of old and new names would help: `num_insn` is now `program.vertex.instructionCount`,
`fp_control` is now `program.fragment.flags`, and `texcoord3D` is now `program.fragment.texCoordsCentroid`.

**Patch:** [shader-structure-migration.patch](../upstream/psl1ght/shader-structure-migration.patch), a table in
`rsx_program.h`.

**In this port:** [melee-ps3-psl1ght-shader-program.patch](../patches/melee-ps3-psl1ght-shader-program.patch).

**PR draft: Document migration to rsx-cgc shader structures**

Add a field mapping in `rsx_program.h` for callers that construct vertex or fragment program descriptors at
runtime. The mapping describes the current container layout and helps callers migrate from the legacy structs.

**Submission:** PSL1GHT `docs/shader-structure-migration`.

### 12. `ppu-gcc -Os` crashes

"internal compiler error: in rs6000_savres_routine_name". A function that keeps a few registers over a call is enough:

```c
struct N { struct N *n; void (*f)(struct N *, int); };
void call(struct N *n, int v) { for (; n; n = n->n) n->f(n, v++); }
```

With `-Os`, GCC saves registers through helper functions that the linker supplies. A check allows them on Linux and
FreeBSD only, and `cell64lv2.h` defines neither name.

**Patch:** [gcc-13.2.0-os-register-helpers.patch](../upstream/ps3toolchain/gcc-13.2.0-os-register-helpers.patch), two
conditions. The first version changed only the check. It was wrong: a function that keeps a floating point register over a
call then used `_savef27`, which does not save the return address, where it needs `_savefpr_27`, and never returned. GCC's
own tests found that: 27 failures at `-Os` before the correction, 2 after it. `-O3` also has 2.

**Test:** [os-register-helpers.c](../upstream/ps3toolchain/tests/os-register-helpers.c), and `gcc.c-torture/execute` at `-Os`.

**In this port:** not met yet; everything uses `-O2`.

### 13. `-ffp-contract=on` means `off`

GCC before version 14 accepts `-ffp-contract=on` and then never fuses a multiply and an add. The choices are `fast`, the
default, which also fuses across statements, and `off`, which makes the PPU do two operations each time. GameCube and Wii
compilers fuse within one expression only, so code from those consoles gives other results with both.

**Patch:** [gcc-13.2.0-fp-contract-on.patch](../upstream/ps3toolchain/gcc-13.2.0-fp-contract-on.patch). It does the same as
the change in GCC 14, for 13.2. A move of ps3toolchain to GCC 14 or later would make most of it unnecessary.

**Two parts are missing in GCC itself** (read in its master branch, 2026-12-22, not built). The patch here has both, and
they are small fixes for GCC:

- With `typedef double f64`, the product in `a * b + 0.3` is not fused when `a` and `b` are `f64`. The front end puts a
  conversion between the two names of the type around the product, and the new code does not look through it.
- In C, `sum += *a++ * *b++` is not fused. The front end evaluates a right side with side effects first, as one value. The
  patch saves the two operands instead. F-Zero GX's voice decoder has 62 of these in its inner loop.

**Test:** [fp-contract.c](../upstream/ps3toolchain/tests/fp-contract.c) lists the instructions that each function must have.
`mathutil_test` of this port also depends on it: `sin` and `pow` differed from the original in the last bit without it.

**In this port:** `docker/ps3` builds `cc1` with this patch, and the game's files use the option.

### 14. A 4-byte `long`

`long` had 4 bytes on the GameCube, and in the game about 20 structures have such fields. Arithmetic changes too: `acos`
gave a wrong result for that reason. GCC for MIPS has `-mlong32` for this; the PPU's had nothing.

**Patch:** [gcc-13.2.0-mlong32.patch](../upstream/ps3toolchain/gcc-13.2.0-mlong32.patch), after the one of entry 6. The
calling convention does not change, because arguments are extended to 64 bits. A structure with a `long`, such as
`struct stat`, must not pass to a library.

**Test:** [mlong32.c](../upstream/ps3toolchain/tests/mlong32.c), and `gcc.c-torture/execute` without new failures.

### 15. `msgdialog` sample

`samples/sys/msgdialog/source/main.cpp` opens its last dialog with `MSG_DIALOG_BTN_OK`. That is the value a dialog
returns (1); the type with an OK button is `MSG_DIALOG_BTN_TYPE_OK` (32). The two names differ by one word, so other
programs may have copied the mistake.

**Patch:** Fixed in https://github.com/ps3dev/PSL1GHT/commit/9ae346e12fd7547fb4e3aef0726e58f8280290d6.

**PR draft: Fix the OK button in the msgdialog sample**

Use `MSG_DIALOG_BTN_TYPE_OK` when opening the final message dialog. The previous constant identifies the
callback result. The sample displayed the OK button on PS3.

**Submission:** PSL1GHT `fix/msgdialog-ok-button` points to [merged PR
#204](https://github.com/ps3dev/PSL1GHT/pull/204).

### 16. Paths in the ps3dev releases

The `.pc` and `.la` files, `sdl2-config.cmake` and scripts such as `sdl2-config` in `ps3dev-linux-X64.tar.gz` name the
folder of the build machine, `/home/runner/work/...`. There are 34 `.pc` and 46 `.la` files (nightly-2026-12-18). With the
release unpacked, `pkg-config --cflags libpng` gives a folder that does not exist, and the program does not compile.
Builds from source are not affected.

**Patch:** [release-paths.patch](../upstream/ps3dev/release-paths.patch), for the release workflow of `ps3dev/ps3dev`. It
puts the default folder, `/usr/local/ps3dev`, in these files. Its command was run on the Linux release: the same program
then compiles. The workflow itself has not run. The releases of ps3toolchain and ps3libraries have separate workflows,
which were not checked. For another folder, `pkg-config --define-prefix` works with the files as they are.

**PR draft: Fix install paths in ps3dev release packages**

Rewrite build-runner paths in pkg-config, libtool, CMake and helper scripts to `/usr/local/ps3dev` before
packaging. A libpng consumer compiled with the rewritten Linux release metadata. The updated workflow still
needs a run.

**Submission:** ps3dev `fix/release-paths`.

### 17. Lost imports

Since the import sections were split per function, a library's import record is in `.lib.stub.gc`. A project with its own
linker script, made from an older `lv2.ld`, still links. The records are then outside the import table, the system never
resolves the functions, and the program jumps to a wrong address at its first system call. Nothing says why. This port's
script, from melee-ps3, had this fault.

**Patch:** [sprxlinker-stray-imports.patch](../upstream/psl1ght/sprxlinker-stray-imports.patch). `sprxlinker` stops with a
message if import sections are left outside the table.

**Test:** the same program linked in three ways. The current script passes, one that leaves `.lib.stub.gc` out is refused,
and one with the `.lib.stub.btm` section of a PRX passes. The old `sprxlinker` accepts the bad one.

**In this port:** `ps3/melee.ld` follows the current `lv2.ld`, and `ps3/Makefile` has its own check.

**PR draft: Reject import sections outside the import table**

Have `sprxlinker` reject executables whose custom linker script leaves per-function import sections outside
the import table. This reports the linker-script error at build time. The current linker script and a valid
PRX passed, and the obsolete script was rejected.

**Submission:** PSL1GHT `fix/sprxlinker-stray-imports`.

### 18. Vertex data base offset

The RSX adds one register, method `0x1738`, to the offset of every vertex attribute. A program whose meshes share a vertex
layout then sends one word per mesh and not one per attribute. `nv40.h` has no name for the method and librsx no call.

**Fix:** add the name and `rsxSetVertexDataBaseOffset(context, offset)`. The default is 0, so nothing else changes. Until
then the port writes the method itself (`ps3/gx/rsxcmd.h`).

**PR draft: Expose the RSX vertex data base offset**

Name RSX method `0x1738` and expose `rsxSetVertexDataBaseOffset` so meshes with a shared vertex layout can
update their base with one command. Compare emitted words with the port helper and verify a nonzero offset on
PS3.

**Submission:** Proposal. No upstream patch yet.

### 19. Cost of the small calls

Each librsx call is a function of its own: a stack frame, a check for space, and `context->current` read from memory and
written back, for two or three words in most cases. `rsxTextureControl` runs about 40 instructions to write 2 words, and
binding one texture takes five such calls. A picture of F-Zero GX with 30 cars makes about 20,000 calls. The `Unsafe` calls
leave out the check only.

**Fix to propose:** inline functions in a header that take and return the write pointer, with one reservation by the
caller. `ps3/gx/rsxcmd.h` has the ones this port needs. `ps3/tests/rsxcmd_test.c` compares them with librsx, word for word.

**PR draft: Add inline writers for small RSX state commands**

Let callers reserve space once and write several small state commands through a shared cursor. Compare command
words with the existing librsx calls using the port's `rsxcmd_test.c`, then measure the call cost on PS3.

**Submission:** Proposal. No upstream patch yet.

### 20. The RSX heap's lists are in RSX memory

`rsxHeapInit` (`ppu/librsx/mm.c`) gives `heapInit` the RSX's local memory, so each block's size and links are stored in
front of the block there. `rsxMemalign` walks the free blocks from the first one, and `rsxFree` reads the neighbours. The
PPU's reads of that memory are uncached and very slow. A program that allocates once at its start does not notice. One
that loads and frees textures does: after 15 minutes of F-Zero GX and some thousand freed textures, the time spent on one
new texture rose from 0.6 ms to between 40 and 80 ms (PS3, 2026-12-24). That the heap is the cause follows from its source
and from when the rise began; the calls have not been timed by themselves.

**Fix to propose:** keep the blocks' records in main memory, and the free ones in lists by size. The functions stay as they
are. `ps3/gx/ranges.h` does this for the port, and `ps3/tests/ranges_test.c` tests it. **Hardware test to write:** fill the
heap with blocks of 4 KB, free every second one, and time `rsxMemalign` of 8 KB before and after.

**PR draft: Keep RSX heap metadata in main memory**

Move heap metadata to main memory so allocating and freeing RSX memory avoids slow uncached PPU reads. Time
`rsxMemalign` on PS3 after inducing fragmentation and check alignment, coalescing and reuse.

**Submission:** Proposal. No upstream patch yet.

### 21. Pad capabilities

`padCapabilityInfo` (`ppu/include/io/pad.h`) lays bit fields over the first word of what `ioPadGetCapabilityInfo` returns,
in the order PS3 conformity, pressure, sensors, precise sticks, vibration. The header's own comment on `device_capability`
gives those bits 0 to 4, counted from the lowest. But `ppu-gcc` is big-endian and puts the first field in the highest bit, so
the names read bits 31 to 27, which are always 0. Every program that asks `has_vibrate` hears no. Found by reading; that the
system uses bits 0 to 4 still needs a DualShock 3 on a PS3.

**Workaround:** `ps3/pad/pad_cell.c` tests `info[0] & 16`, and logs the word.

**Fix to propose:** declare the reserved 27 bits first and the five names after them in reverse order. **Hardware test to
write:** show `info[0]` and the five fields for a connected pad.

**PR draft: Correct the pad capability bit-field layout**

Align the named fields with bits 0 through 4 of the word returned by `ioPadGetCapabilityInfo` on the
big-endian PPU. Compare the raw word with the named fields using a DualShock 3 on PS3.

**Submission:** Proposal. No upstream patch yet.

### 22. A scaled blit has a largest size

`rsxSetTransferScaleSurface` takes a source of any width and height, and its header names no limit. On the PS3 a blit of
1920x2160 pixels, 4 bytes each, from local to main memory stopped the RSX for good (2026-12-27): its error interrupt gave
0x106, and no later command ran. 1920x1080 has always worked. The two fields hold up to 2047 or 2048 in the documents of the
older NVIDIA chips, so that is the likely limit; the exact number has not been tried. RPCS3 draws the larger blit without a word.

**Workaround:** `blit_points` in `ps3/gx/rsxdev_cell.c` blits parts of at most 1920x1920.

**Fix to propose:** name the limit at `gcmTransferScale`, and split larger blits in the call, as `rsxSetTransferImage` does
for its own. **Hardware test to write:** blits of 1920 lines and of 2040 to 2160, each followed by a label, with
`gcmSetGraphicsHandler` showing the error.

**PR draft: Document and split large scaled blits**

A scaled blit whose source is larger than the RSX takes stops it for good, with nothing to tell why. Describe the largest
source and split larger ones. Test on PS3 with sources around 2048 lines.

**Submission:** Proposal. No upstream patch yet.

### 23. rsx-cgc: `-help` and comparisons

Both with PSL1GHT `71237ca`. The compiler's sources come from cgcomp-v2, so the fixes belong there.

- `rsx-cgc -help` prints the usage, then goes on with the `generic` profile and prints 84 lines like `<stdlib>(378) : error
  C1013: function "normalize" is already defined`. It should stop after the usage.
- `(a.x < a.y) ? 1.0 : 0.0` becomes `SLTC RC.x`, `MOV R0.w, 0` and `MOV R0.w(NE.x), 1`. `SLT` alone gives this number.
  `step(a.y, a.x)` does become one `SGE`.

**Submission:** Proposal. No upstream patch yet.

### 24. Names around the stencil

Read in PSL1GHT `71237ca` and `552247e`. The functions write the right registers; only the words are wrong.

- `GCM_REPLACE` (0x1E01) has the comment "set stencil buffer value to 0". It sets the reference value. Zero is `GCM_ZERO`, whose
  comment speaks of blend factors only.
- `nv40.h` calls 0x328 to 0x344 `NV40TCL_STENCIL_BACK_*` and 0x348 to 0x364 `NV40TCL_STENCIL_FRONT_*`. The first are the front's,
  or both sides' without the two-sided test: `rsxSetStencilFunc` writes 0x330 and `rsxSetBackStencilFunc` 0x350. Who uses the
  registers by name gets the other side.

**Submission:** Proposal. No upstream patch yet.

### 25. Large reads through `fread`

Read in the toolchain's newlib (GCC 13.2 image). On the PS3's hard disk a block is 512 bytes. The effect on a PS3 has not been
measured on its own yet: the reads' time in the game's log did not change clearly.

`fread` fills the stream's buffer again and again and copies from it, however large the read is. The buffer is as large as the
file system says a block is, or 1,024 bytes. So a read of 1 MB makes about 2,000 calls to lv2 and copies all of it once more. Only
a stream without a buffer takes the short way: newlib then reads straight into the caller's memory.

**Workaround:** `open_direct` in `ps3/dvd/dvd.c` calls `setvbuf(f, NULL, _IONBF, 0)` and logs the size of a block.

**Fix to propose:** in ps3toolchain's newlib patch, let `_fread_r` read straight into the caller's memory while at least one
buffer is left to read, as other C libraries do. A larger buffer for files would help small reads too. **Hardware test to
write:** read a file of 16 MB with `fread` in parts of 256 KB, with and without a buffer, and with `sysLv2FsRead`; show MB/s and the
PPU's time.

**Submission:** Proposal. No upstream patch yet.

### 26. `vec_splat` goes through memory

Tested with ps3dev's GCC 13.2 as it is, 2027-01-01, `-O2 -mcpu=cell -maltivec`, and the same with `-mcpu=970`. Any CPU with AltiVec
and no VSX should be affected.

`vec_splat(v, 1)` should be one instruction, `vspltw`. GCC stores the vector on the stack, loads the element into an integer
register, stores it again and loads that (`stvx`, `lwz`, `stw`, `lvewx`, `vspltw`). On the PPU each of the two loads waits for the store just
before it. In `fzgx-vector-test.pkg` a product of two matrices, with nine of them, took 273 ns on the PS3, and
62 with `vspltw` in their place.

Cause, read in `gcc/config/rs6000/rs6000-builtin.cc`: `rs6000_gimple_fold_builtin` turns `vec_splat` into "take the element out, build a
vector of it". With VSX that becomes one instruction again; without it, it goes through memory.

**Workaround:** `vec_perm(v, v, mask)` with a constant mask, which GCC does make a `vspltw`, or `vspltw` as inline assembly. The port has
no `vec_splat`.

**Fix to propose:** in that function, leave `RS6000_BIF_VSPLTB`, `VSPLTH` and `VSPLTW` alone if `!TARGET_VSX`. It belongs in GCC itself, and
gcc-PS3 could carry it until then. Compiled on Compiler Explorer on 2027-01-01: GCC 8 makes the one instruction; GCC 9, 16.2 and trunk
(17.0.0) go through memory, for `cell` and `970` alike. So it is a regression since GCC 9, when this folding came in. A search of GCC's
Bugzilla found no open report of it. **Hardware test to write:** time both forms and compare
their results.

**Submission:** sagemono will report it to GCC with other AltiVec fixes, once their Bugzilla account is approved (2027-01-01). Nothing
to send from here.

## Not shortcomings

- `ppu-gcc` turns on `-fdata-sections` and `-ffunction-sections` by default. Renaming `.data` or `.bss` with `objcopy` then
  finds nothing and gives no warning. `-fno-data-sections` brings the plain sections back.
- `libpthread` comes from ps3libraries, not from the toolchain. The Melee makefile asks for it but does not need it.
- `dsp_task.c` failed only with GCC 7.2. GCC 13.2 accepts a parameter with no name.
