# The PS3 port. In docker/ps3 (fzgx-ps3dev:4): "make -j check spu" compiles the platform layer and its SPU programs;
# "make -j -k game" compiles each file of the decompilation, and "make -j eboot" links the whole game.
# In docker/host (ppc64-qemu-test:6): "make -j TOOLCHAIN=linux test [DISC=<image>]" builds and runs the host tests, and
# "make -j TOOLCHAIN=linux game_host" links the whole game for the PC, as
# big-endian PowerPC programs with a 4 GB guest space, as the PS3's user addresses.
#
# The game's structures need 4-byte pointers, and the system's libraries have 8-byte ones. So there are two kinds of
# files, and no structure or variable with a pointer or a long may pass between them; tools/abicheck.py checks that:
# - the game's files and all of the layer that shares its structures: ps3dev's GCC with -mptr32 (docker/ps3), or PTR4=1
# - WIDE_SRCS, which use structures of PSL1GHT or of the host: 8-byte pointers. On the host, the host's compiler.
TOOLCHAIN ?= ppu
ROOT := ..
DECOMP := $(ROOT)/decomp
.DEFAULT_GOAL := $(if $(filter linux,$(TOOLCHAIN)),test,check)

ifeq ($(strip $(PS3DEV)),)
$(error "PS3DEV is not set")
endif
PPU_CC := $(PS3DEV)/ppu/bin/ppu-gcc

ifeq ($(TOOLCHAIN),linux)
CC := powerpc64-linux-gnu-gcc -mcmodel=small
# ps3dev's GCC with the headers of the host's C library.
HOST_INCS = -nostdinc -isystem $(shell $(PPU_CC) -print-file-name=include) -isystem /usr/powerpc64-linux-gnu/include \
            -mlong-double-128 -include tests/glibc.h
BUILD ?= $(ROOT)/build/linux
else
CC := $(PPU_CC) -mhard-float
BUILD ?= $(ROOT)/build/ppu
SYS_INCS := -I$(PS3DEV)/ppu/include
endif

# 4-byte pointers and long, and products fused within an expression. The options are of patches that GCC does not want
# (docs/PSL1GHT-fixes.md, "Withdrawn"). With PTR4=1, on trial, a plugin does the same with ps3dev's compiler as it is.
ifeq ($(PTR4),)
PTR32 := -mptr32
LONG32 := -mlong32
LAYER_PTR32 := $(PTR32)
FUSE := -ffp-contract=on
NO_FUSE := -ffp-contract=off
else
PTR4_SO := $(BUILD)/ptr4.so
PTR32 = -fplugin=$(PTR4_SO)
LONG32 := -fplugin-arg-ptr4-long
# The layer keeps the system's 8-byte long, so its size_t is another type.
LAYER_PTR32 = $(PTR32) $(foreach t,SIZE UINTPTR,-U__$(t)_TYPE__ '-D__$(t)_TYPE__=unsigned int') \
              $(foreach t,PTRDIFF INTPTR,-U__$(t)_TYPE__ -D__$(t)_TYPE__=int)
FUSE := -ffp-contract=off -fplugin-arg-ptr4-fuse
NO_FUSE := -fplugin-arg-ptr4-fuse=off
$(PTR4_SO): $(ROOT)/tools/ptr4/ptr4.cc
	@mkdir -p $(@D)
	g++ -O1 -fPIC -shared -fno-rtti -I$(shell $(PPU_CC) -print-file-name=plugin)/include $< -o $@
endif

DEFINES := -DTARGET_PS3 -DVERSION_GFZE01 -DBUILD_VERSION=0 -Iinclude -I$(DECOMP)/include -I$(BUILD)/include
# An undeclared function returns int, which cuts a pointer to 32 bits and extends its sign: an error, not a warning.
CFLAGS := -std=gnu11 -O2 -mcpu=cell -ffunction-sections -fdata-sections -fno-strict-aliasing \
          -Wall -Wno-unused -Wno-parentheses -Werror=implicit-function-declaration -Werror=int-conversion \
          $(DEFINES) $(SYS_INCS) $(EXTRA_CFLAGS)
WIDE_SRCS := %_cell.c %_host.c gx_eboot.c tests/rsxdev_soft.c tests/rsx_interp.c
layer_cc = $(if $(filter tests/rsxcmd_test.c,$(1)),$(PPU_CC) -mhard-float $(HOST_INCS),$(if $(filter $(WIDE_SRCS),$(1)),$(CC),$(PPU_CC) -mhard-float $(LAYER_PTR32) $(HOST_INCS) -include include/ptr32_libc.h))
# The game's files. As with the original's compiler: pointers and long have 4 bytes, char is signed, signed integers
# wrap, code may read past the end of a declared array, and a multiply and an add are fused within one expression.
# Each variable has a section of its own, for tools/layout.py to put it back at its original place. That place can have
# less alignment than GCC wants, which only AltiVec's loads and stores need.
# The game writes to some of its strings, so equal ones may not share their place.
# GCC may not make one call to sincosf, floorf or calloc from calls to these functions of the game's own C library.
# The game reads and writes some of its static variables through a neighbour's address. GCC must not drop those that it sees
# only written, or replace those that it sees only read by their first value.
GAME_WARNINGS := -Wno-int-to-pointer-cast -Wno-pointer-to-int-cast -Wno-builtin-declaration-mismatch \
                 -Wno-discarded-qualifiers -Wno-multichar -Wno-overflow -Werror=return-local-addr \
                 -Werror=implicit-function-declaration -Werror=implicit-int
GAME_CFLAGS := -std=gnu11 -O2 -mcpu=cell -mhard-float $(PTR32) $(LONG32) -mminimal-toc -fno-strict-aliasing -fno-common -fsigned-char \
               -fwrapv -fno-delete-null-pointer-checks -fno-aggressive-loop-optimizations -fno-math-errno \
               $(FUSE) -fdata-sections -fno-merge-constants -fno-ipa-icf-variables -mno-altivec \
               -fno-toplevel-reorder -fno-ipa-reference -fno-ipa-reference-addressable \
               $(addprefix -fno-builtin-,sin cos sinf cosf floor malloc) $(GAME_WARNINGS) $(DEFINES) $(EXTRA_CFLAGS)

# How often each branch of the game runs, for GCC to lay the code out by: profile.tar.xz, from races on the host. To make
# it anew: "make TOOLCHAIN=linux game_host PROFILE_RECORD=1" in a BUILD of its own, runs with FZGX_HOST_PROFILE=<folder>
# each, then tools/profile.py add. PROFILE= builds without it. A changed function, or a static one that moved, has none.
# GCC takes the counts from <-fprofile-use>/<this folder>/<-dumpdir><source name>.gcda, with a # for each / after the
# first folder, and says nothing here if there is no such file. -dumpdir is also part of a static function's
# name there, so it is the same in all builds.
PROFILE ?= profile.tar.xz
PROFILE_DIR := $(BUILD)/profile$(subst /,_,$(CURDIR))
profile_name = -dumpdir $(dir $(@:$(BUILD)/%=%)) -MF $(@:.o=.d)
ifneq ($(PROFILE_RECORD),)
profile_flags = -fprofile-arcs -fprofile-info-section=gcov_info $(profile_name)
CFLAGS += -DFZGX_PROFILE='"$(CURDIR)/"'
else ifneq ($(wildcard $(PROFILE)),)
$(shell [ $(PROFILE_DIR)/.done -nt $(PROFILE) ] || { rm -rf $(PROFILE_DIR); mkdir -p $(PROFILE_DIR); \
        python3 $(ROOT)/tools/profile.py extract $(PROFILE) $(PROFILE_DIR) $(CURDIR) >&2 && touch $(PROFILE_DIR)/.done; })
PROFILED := $(shell tar tf $(PROFILE))
profile_flags = $(if $(filter $(@:$(BUILD)/%.o=%.gcda),$(PROFILED)),-fprofile-use=$(abspath $(PROFILE_DIR)) \
                -fprofile-correction -Wno-missing-profile -Wno-coverage-mismatch $(profile_name))
$(BUILD)/ps3/%.o $(BUILD)/decomp/%.o: $(PROFILE)
endif

# The GameCube addresses of the SDK's globals, which the decompilation's headers name.
SDK_ADDRESSES := $(BUILD)/include/sdk_addresses.h
$(SDK_ADDRESSES): $(DECOMP)/config/GFZE01/ldscript.tpl
	@mkdir -p $(dir $@)
	sed -nE 's/^\s*(\w+)\s*=\s*(0x[0-9A-Fa-f]+)\s*;.*/#define FZGX_ADDR_\1 \2/p' $< > $@

# The layer. The *_cell.c files are its PSL1GHT side; the *spu*.c ones run on an SPU; sync_host.c is for the tests.
LAYER_SRCS := $(filter-out audio/ax_spu.c audio/spu_io_cell.c gx/fespu.c gx/jpegspu.c gx/listspu.c gx/smoothspu.c gx/texspu.c gx/vxspu.c gx/vxspu_cell.c os/sync_host.c, \
              $(wildcard audio/*.c dvd/*.c gx/*.c math/*.c os/*.c pad/*.c sdk/*.c vi/*.c))
# The game files that the layer needs changes in.
LAYER_GAME_SRCS := src/dol/os/heap.c src/dol/adx/adx_mgc.c
LAYER_OBJS := $(LAYER_SRCS:%.c=$(BUILD)/ps3/%.o) $(LAYER_GAME_SRCS:%.c=$(BUILD)/decomp/%.o)

# The files that the matching build compiles with other settings: no fused multiply-add, unsigned char.
UNITS := $(DECOMP)/config/GFZE01/units.json
units_with = $(shell python3 -c "import json; [print('$(BUILD)/decomp/src/' + u['source'][:-2] + '.o') for u in \
             json.load(open('$(UNITS)')) if '$(1)' in ' '.join(u.get('extra_cflags') or [])]")
$(call units_with,-fp_contract off): GAME_CFLAGS += $(NO_FUSE)
$(call units_with,-char unsigned): GAME_CFLAGS += -funsigned-char

# Fuses only what the original does (math/mathutil.c).
$(BUILD)/ps3/math/%.o $(BUILD)/ps3/tests/mathutil_test.o $(BUILD)/ps3/tests/kernels_test.o $(BUILD)/ps3/tests/gekko.o: CFLAGS += -ffp-contract=off -fno-math-errno

.SECONDARY:
.PHONY: check spu game eboot pkg test abicheck clean FORCE
check: $(LAYER_OBJS)
	@echo "$(words $^) objects compiled"

$(BUILD)/ps3/%.o: %.c Makefile $(SDK_ADDRESSES) $(PTR4_SO)
	@mkdir -p $(dir $@)
	$(call layer_cc,$<) $(CFLAGS) $(if $(filter $(WIDE_SRCS) tests/%,$<),,$(profile_flags)) -MMD -MP -c $< -o $@
$(BUILD)/decomp/%.o: $(DECOMP)/%.c Makefile $(SDK_ADDRESSES) $(PTR4_SO)
	@mkdir -p $(dir $@)
	$(PPU_CC) $(GAME_CFLAGS) $(profile_flags) -MMD -MP -c $< -o $@

# The buttons' pictures, in the order of pad/glyphs.h.
GLYPHS := $(patsubst %,pad/glyphs/%.png,cross square circle triangle r1 l2 r2 start stick_l stick_r dpad)
$(BUILD)/glyphs.bin: $(ROOT)/tools/glyphs.py $(GLYPHS)
	@mkdir -p $(@D)
	python3 $< $@ $(GLYPHS)
$(BUILD)/ps3/pad/glyphs.o: $(BUILD)/glyphs.bin
$(BUILD)/ps3/pad/glyphs.o: CFLAGS += -DGLYPHS_BIN='"$(BUILD)/glyphs.bin"'
# The pad behind the list of controls.
$(BUILD)/ds3.bin: $(ROOT)/tools/pad_picture.py pad/ds3/pad.png pad/ds3/lit.png
	@mkdir -p $(@D)
	python3 $< pack $@ $(filter %.png,$^)
$(BUILD)/ps3/pad/ds3.o: $(BUILD)/ds3.bin
$(BUILD)/ps3/pad/ds3.o: CFLAGS += -DDS3_BIN='"$(BUILD)/ds3.bin"'
# The signs that say PlayStation.
$(BUILD)/signs.bin: $(ROOT)/tools/signs.py $(patsubst %,os/signs/%.png,blue red strip label)
	@mkdir -p $(@D)
	python3 $< pack $@ $(filter %.png,$^)
$(BUILD)/ps3/os/signs.o: $(BUILD)/signs.bin
$(BUILD)/ps3/os/signs.o: CFLAGS += -DSIGNS_BIN='"$(BUILD)/signs.bin"'

# The game's REL modules. Each has entry points of its own. tools/layout.py gives each one's variables sections of its own,
# so that os/module.c can give them their first values each time that the game loads the module.
MODULES := $(filter-out sample,$(notdir $(patsubst %/,%,$(wildcard $(DECOMP)/src/rel/*/))))
$(foreach m,$(MODULES),$(eval $(BUILD)/decomp/src/rel/$(m)/%.o: GAME_CFLAGS += -D_prolog=$(m)_prolog -D_epilog=$(m)_epilog))
$(BUILD)/decomp/src/dol/av/game_main.o: GAME_CFLAGS += -Dmain=game_main

# The files of the decompilation, without the SDK's thread switch, interrupts, caches and exception screen: they work on
# the CPU's saved registers, and os/ replaces them. Also without the loading of modules (os/module.c) and the DSP's
# program (audio/ax_spu.c).
REPLACED_SRCS := $(addprefix src/dol/os/,OSCache.c OSContext.c OSError.c OSInterrupt.c OSLink.c OSThread.c) \
                 src/dol/ax/DSPCode.c src/rel/sample/_prolog.c
GAME_SRCS := $(filter-out $(REPLACED_SRCS),$(patsubst $(DECOMP)/%,%,$(shell find $(DECOMP)/src -name '*.c')))
game: $(GAME_SRCS:%.c=$(BUILD)/decomp/%.o)

# The whole game: the decompilation without the SDK's drivers, the GameCube's start-up code and the debugger, which the
# layer replaces, and with its own C library beside the system's (tools/layout.py renames it). sdk/stubs.c has the calls
# that do nothing here.
LIBC_SRCS := $(addprefix src/dol/,printf.c qsort.c locale.c misc_io.c __va_arg.c $(addprefix runtime/,FILE_POS.c \
             GCN_Mem_Alloc.c alloc.c ansi_files.c ansi_fp.c arith.c bsearch.c buffer_io.c critical_regions.gamecube.c ctype.c \
             direct_io.c e_acos.c e_log.c e_log10.c e_pow.c e_rem_pio2.c e_sqrt.c errno.c file_io.c float.c k_cos.c \
             k_rem_pio2.c k_sin.c k_tan.c math_api.c math_ppc.c mbstring.c mem.c mem_funcs.c rand.c runtime.c \
             s_copysign.c s_cos.c s_floor.c s_frexp.c s_ldexp.c s_modf.c s_sin.c s_tan.c scanf.c string.c strtold.c \
             strtoul.c w_acos.c w_log.c w_log10.c w_pow.c w_sqrt.c wchar_io.c))
DRIVERS := ai amcstubs ar base card db dsp dvd exi odemuexi2 odenotstub os pad runtime si trk vi
LINKED_SRCS := $(filter-out $(DRIVERS:%=src/dol/%/%) $(LIBC_SRCS) $(addprefix src/dol/,__mem.c __start.c fstload.c \
               nubinit.c),$(GAME_SRCS)) $(addprefix src/dol/,os/heap.c os/OSArena.c os/OSMutex.c pad/Padclamp.c)
game_objs = $(patsubst %.c,$(BUILD)/decomp/%.o,$(1))
# GCC would take the loop in strlen for a strlen, and make it a call to itself.
$(call game_objs,$(LIBC_SRCS)): GAME_CFLAGS += -fno-tree-loop-distribute-patterns
LAYOUT := $(ROOT)/tools/layout.py
PPU := $(PS3DEV)/ppu/bin/ppu-
$(BUILD)/game/layout.ld: $(call game_objs,$(LINKED_SRCS) $(LIBC_SRCS)) layout.txt $(LAYOUT)
	rm -rf $(@D)
	python3 $(LAYOUT) place layout.txt $(PPU) $(@D) $(call game_objs,$(LINKED_SRCS)) --libc $(call game_objs,$(LIBC_SRCS))
imports = python3 $(LAYOUT) imports $(PPU) memcpy,memset $(PLACED_OBJS) --layer $(1)
PLACED_OBJS := $(patsubst src/%.c,$(BUILD)/game/%.o,$(LINKED_SRCS) $(LIBC_SRCS))

PS3_LIBS := -laudio -lusb -lrsx -lgcm_sys -lio -lnet -lsysutil -lsysmodule -lrt -llv2 -lm
$(BUILD)/%_spu.o: $(BUILD)/spu/%_spu.elf
	echo '.section .spu_image,"a"; .balign 128; .globl $*_spu_elf; $*_spu_elf: .incbin "$<"' | $(CC) -x assembler -c - -o $@
eboot: $(BUILD)/fzgx.elf
$(BUILD)/fzgx.elf: $(BUILD)/game/layout.ld $(filter $(BUILD)/ps3/%,$(LAYER_OBJS)) $(BUILD)/ps3/game_eboot.o $(BUILD)/ax_spu.o \
                   $(BUILD)/vx_spu.o $(BUILD)/fe_spu.o $(BUILD)/tex_spu.o $(BUILD)/smooth_spu.o melee.ld
	$(call imports,$(filter %.o,$^))
	$(CC) -mcpu=cell -L$(<D) -T melee.ld -Wl,-Map,$@.map,--emit-stub-syms -o $@ $(filter %.o,$^) $(PLACED_OBJS) $(PS3_LIBS)
	@! $(PPU)readelf -SW $@ | grep -E ' \.(lib\.stub|data\.sceFStub|rodata\.sceFNID)\.' || \
	  { echo "melee.ld misses a section of PSL1GHT's lv2.ld: the system would not link its imports"; rm $@; exit 1; }
	python3 $(LAYOUT) check $(<D)/layout.map $(PPU) $@

# "make -j pkg LOG_IP=<address>" makes the package, which has no game data: the disc image goes to
# /dev_hdd0/game/$(APPID)/USRDIR/games (dvd/dvd.c). With LOG_IP the game sends its log there (tools/ps3log.py).
APPID := FZGX00001
CONTENTID := UP0001-$(APPID)_00-0000000000000000
$(BUILD)/log_ip: FORCE
	@mkdir -p $(@D)
	@echo '$(LOG_IP)' | cmp -s - $@ || echo '$(LOG_IP)' > $@
$(BUILD)/ps3/os/udplog_cell.o: $(BUILD)/log_ip
$(BUILD)/ps3/os/udplog_cell.o: CFLAGS += $(if $(LOG_IP),-DPS3_UDPLOG -DPS3_LOG_IP='"$(LOG_IP)"')
pkg: $(BUILD)/fzgx.pkg
$(BUILD)/fzgx.pkg: $(BUILD)/fzgx.elf pkg/ICON0.png
	rm -rf $(BUILD)/pkg
	mkdir -p $(BUILD)/pkg/USRDIR
	$(PPU)strip -o $(BUILD)/fzgx.strip.elf $<
	$(PS3DEV)/bin/sprxlinker $(BUILD)/fzgx.strip.elf
	$(PS3DEV)/bin/make_self_npdrm $(BUILD)/fzgx.strip.elf $(BUILD)/pkg/USRDIR/EBOOT.BIN $(CONTENTID) > /dev/null
	$(PS3DEV)/bin/fself $(BUILD)/fzgx.strip.elf $(BUILD)/fzgx.fake.self
	cp pkg/ICON0.png $(BUILD)/pkg/ICON0.PNG
	$(PS3DEV)/bin/sfo --title "F-Zero GX" --appid $(APPID) -f $(PS3DEV)/bin/sfo.xml $(BUILD)/pkg/PARAM.SFO
	$(PS3DEV)/bin/pkg --contentid $(CONTENTID) $(BUILD)/pkg/ $@ > /dev/null
	@ls -l $@

# No structure or variable may differ between the files that share it.
abicheck:
	$(MAKE) game $(if $(filter linux,$(TOOLCHAIN)),tests,check) BUILD=$(BUILD)/abi EXTRA_CFLAGS="$(EXTRA_CFLAGS) -g"
	python3 $(ROOT)/tools/abicheck.py $(BUILD)/abi $(PS3DEV)/ppu/bin/ppu-readelf

# The SPU programs: the AX mixer, the vertex converter, the GX command reader, textures and antialiasing; both of these with the
# decoder of the start line's video.
SPU_CC := $(PS3DEV)/spu/bin/spu-gcc
SPU_CFLAGS := -O2 -Wall -ffunction-sections -fdata-sections -I$(PS3DEV)/spu/include
spu: $(BUILD)/spu/ax_spu.elf $(BUILD)/spu/vx_spu.elf $(BUILD)/spu/fe_spu.elf $(BUILD)/spu/tex_spu.elf $(BUILD)/spu/smooth_spu.elf
$(BUILD)/spu/ax_spu.elf: audio/ax_spu.c audio/spu_io_cell.c gx/spu_load.h $(wildcard audio/*.h) gx/vxspu.c gx/vxspu_cell.c gx/vx_shared.h gx/vtx_step.h gx/vxspu_io.h
$(BUILD)/spu/vx_spu.elf: gx/spu_load.h gx/vxspu.c gx/vxspu_cell.c gx/vx_shared.h gx/vtx_step.h gx/vxspu_io.h
$(BUILD)/spu/fe_spu.elf: gx/spu_load.h gx/fespu.c gx/vxspu_cell.c $(wildcard gx/fe_*.h) gx/gx_regs.h gx/vxspu_io.h
$(BUILD)/spu/fe_spu.elf: SPU_CFLAGS += -O3
# The game's decoder, as it is, for the time between two pictures.
JPEG_SPU_SRCS := gx/jpegspu.c gx/vxspu_cell.c gx/jpeg_shared.h gx/vxspu_io.h $(addprefix $(DECOMP)/src/dol/thp/,THPDec.c THPDec_draw.c THPBits.c)
$(BUILD)/spu/tex_spu.elf: $(BUILD)/spu/texspu.o $(BUILD)/spu/texblock.o $(BUILD)/spu/listspu.o $(JPEG_SPU_SRCS)
$(BUILD)/spu/tex%.o: gx/tex%.c gx/texblock.h gx/tex_shared.h gx/texel.h gx/texdec.h gx/rsxdev.h gx/spu_load.h gx/jpeg_shared.h $(wildcard gx/list_*.h gx/fe_*.h) gx/vtx_step.h
	@mkdir -p $(dir $@)
	$(SPU_CC) $(SPU_CFLAGS) -I$(DECOMP)/include -Iinclude -DTARGET_PS3 -O3 -c $< -o $@
$(BUILD)/spu/listspu.o: gx/listspu.c gx/texblock.h $(wildcard gx/list_*.h gx/fe_*.h) gx/gx_regs.h gx/spu_load.h gx/vtx_step.h gx/vxspu_io.h
	@mkdir -p $(dir $@)
	$(SPU_CC) $(SPU_CFLAGS) -fno-strict-aliasing -O3 -c $< -o $@
# Only the filter is worth -O3: with all of it the two do not fit into an SPU's 256 KB.
$(BUILD)/spu/smooth_spu.elf: $(BUILD)/spu/smoothspu.o $(JPEG_SPU_SRCS)
$(BUILD)/spu/smoothspu.o: gx/smoothspu.c gx/spu_load.h gx/smooth_shared.h gx/jpeg_shared.h
	@mkdir -p $(dir $@)
	$(SPU_CC) $(SPU_CFLAGS) -O3 -c $< -o $@
$(BUILD)/spu/tex_spu.elf $(BUILD)/spu/smooth_spu.elf: SPU_CFLAGS += -I$(DECOMP)/include -DTARGET_PS3 -fno-strict-aliasing -fwrapv -Wno-unused-variable -Wno-unused-but-set-variable
$(BUILD)/spu/vx_spu.elf $(BUILD)/spu/fe_spu.elf: SPU_CFLAGS += -DSPU_MAIN=$(*F)_main
$(BUILD)/spu/%.elf:
	@mkdir -p $(dir $@)
	$(SPU_CC) $(SPU_CFLAGS) -Wl,--gc-sections -s $(filter %.c %.o,$^) -L$(PS3DEV)/spu/lib -lsputhread -o $@
	@$(PS3DEV)/spu/bin/spu-size $@

# The host tests. stdio_host.c goes into each one.
objs = $(patsubst %.c,$(BUILD)/ps3/%.o,$(1))
OS_OBJS := $(call objs,os/intr.c os/thread.c os/globals.c os/sync_host.c)
TESTS := unpack_test ranges_test jets_test card_test ax_test audio_test runtime_test thread_test os_test prog_test gx_test fe_test gx_game_test gx_scene_test rsxcmd_test $(if $(DISC),dvd_test mathutil_test kernels_test module_test)
QEMU := timeout 100 qemu-ppc64 -R 0x100000000
$(BUILD)/runtime_test: $(BUILD)/decomp/src/dol/runtime/runtime.o
# The mixer beside the DSP program that it replaces.
$(BUILD)/ax_test: $(call objs,tests/dsp.c) $(BUILD)/decomp/src/dol/ax/DSPCode.o
# The SDK's AX library over the sound layer and the mixer, with the mixer on a thread.
$(BUILD)/audio_test: $(OS_OBJS) $(call objs,audio/sdk_audio.c audio/ax_spu.c os/copy.c os/mem.c os/ostime.c tests/audio_host.c tests/udplog_host.c) \
                     $(patsubst $(DECOMP)/%.c,$(BUILD)/decomp/%.aligned.o,$(filter-out %/DSPCode.c,$(wildcard $(DECOMP)/src/dol/ax/*.c)))
# The buffers for the DSP's DMA, which the game's layout aligns.
%.aligned.o: %.o
	powerpc64-linux-gnu-objcopy -w --set-section-alignment '.bss*=32' $< $@
$(BUILD)/thread_test: $(OS_OBJS) $(BUILD)/decomp/src/dol/adx/adx_mgc.o
$(BUILD)/os_test: $(OS_OBJS) $(call objs,os/alarm.c os/ostime.c) $(BUILD)/decomp/src/dol/os/heap.o
$(BUILD)/unpack_test: $(call objs,dvd/unpack.c dvd/early.c os/copy.c os/sync_host.c tests/udplog_host.c)
$(BUILD)/jets_test: $(call objs,gx/jets.c)
$(BUILD)/dvd_test: $(OS_OBJS) $(call objs,dvd/dvd.c dvd/resident.c os/copy.c os/mem.c tests/udplog_host.c)
$(BUILD)/prog_test: $(call objs,tests/rsx_interp.c gx/cut.c gx/texblock.c gx/texdec.c gx/fpgen.c gx/tevgen.c gx/vpgen.c gx/xfgen.c)
MSL_MATH_OBJS := $(addprefix $(BUILD)/decomp/src/dol/mtx/,mtx.o mtx44.o) $(patsubst %,$(BUILD)/decomp/src/dol/runtime/%.test.o,e_acos e_log \
                 e_pow e_rem_pio2 k_cos k_rem_pio2 k_sin k_tan float s_copysign s_cos s_floor s_frexp s_ldexp s_modf s_sin s_tan \
                 w_acos w_log w_pow math_ppc)
# The host's C library has another errno.
%.test.o: %.o
	powerpc64-linux-gnu-objcopy --redefine-sym errno=game_errno --redefine-sym .errno=.game_errno $< $@
# These run the original's machine code, from the disc, beside the port's.
$(BUILD)/mathutil_test: $(call objs,tests/gekko.c math/mathutil.c os/mem.c) \
                        $(addprefix $(BUILD)/decomp/src/dol/av/,mathutil.o mathutil_quat.o mathutil_vec.o) $(MSL_MATH_OBJS)
# avdisp.c calls much of the game, which this test does not reach.
$(BUILD)/kernels_test: $(call objs,tests/gekko.c math/mathutil.c os/mem.c) $(addprefix $(BUILD)/decomp/src/dol/,\
                       axfx/chorus.o axfx/reverb_hi.o axfx/reverb_std.o av/avdisp.o thp/THPDec.o thp/THPDec_draw.o thp/THPBits.o) \
                       $(BUILD)/decomp/src/rel/movie_module/cftyp422_ppc.o
$(BUILD)/kernels_test: LINK_FLAGS := -Wl,--unresolved-symbols=ignore-all
# All modules, without the DOL that they call: only the loader and the modules' variables matter here.
MODULE_NAMES := $(filter-out main_rel,$(MODULES))
MODULE_SRCS := $(filter $(MODULES:%=src/rel/%/%),$(GAME_SRCS))
$(BUILD)/modules/layout.ld: $(call game_objs,$(MODULE_SRCS)) layout.txt $(LAYOUT)
	rm -rf $(@D)
	python3 $(LAYOUT) place layout.txt $(PPU) $(@D) $(call game_objs,$(MODULE_SRCS))
$(BUILD)/module_test: $(BUILD)/modules/layout.ld $(OS_OBJS) $(call objs,tests/gekko.c dvd/dvd.c dvd/resident.c os/copy.c os/mem.c os/module.c tests/udplog_host.c)
comma := ,
$(BUILD)/module_test: LINK_FLAGS := -Wl,--unresolved-symbols=ignore-all,--wrap=fn_1_451C,--wrap=fn_1_45D0,--wrap=fn_1_46B4 \
                                    $(foreach m,$(MODULE_NAMES),-Wl$(comma)--wrap=$(m)_prolog$(comma)--wrap=$(m)_epilog) \
                                    -T $(BUILD)/modules/layout.ld $(patsubst src/%.c,$(BUILD)/modules/%.o,$(MODULE_SRCS))
GX_LAYER := $(OS_OBJS) $(call objs,os/mem.c os/ppcarch.c os/ostime.c gx/fe.c gx/fifo.c gx/gp.c tests/udplog_host.c tests/gx_stubs.c)
GX_OBJS := $(patsubst $(DECOMP)/%.c,$(BUILD)/decomp/%.o,$(wildcard $(DECOMP)/src/dol/gx/*.c))
$(BUILD)/gx_test: $(GX_LAYER) $(GX_OBJS)
$(BUILD)/fe_test: $(GX_LAYER) $(call objs,gx/fespu.c gx/vxspu.c tests/vxspu_host.c)
# These two files call much of the game, which this test does not reach.
$(BUILD)/gx_game_test: $(GX_LAYER) $(GX_OBJS) $(addprefix $(BUILD)/decomp/src/dol/av/,avdisp.o gxutil.o)
$(BUILD)/gx_game_test: LINK_FLAGS := -Wl,--unresolved-symbols=ignore-all
$(BUILD)/gx_scene_test: $(GX_LAYER) $(GX_OBJS) $(call objs,tests/gx_scene.c tests/rsxdev_soft.c tests/rsx_interp.c \
                        tests/texspu_host.c tests/vxspu_host.c $(filter-out %_cell.c gx/fe.c gx/fifo.c gx/gp.c gx/jpeg.c gx/jpegspu.c gx/smoothspu.c gx/material.c,$(wildcard gx/*.c)))
# Beside librsx's own code.
$(BUILD)/ps3/tests/rsxcmd_test.o: CFLAGS += -idirafter $(PS3DEV)/ppu/include
$(BUILD)/librsx_commands.o: $(PS3DEV)/ppu/lib/librsx.a
	@mkdir -p $(@D)
	$(PS3DEV)/ppu/bin/ppu-ar p $< commands.o > $@
$(BUILD)/rsxcmd_test: $(BUILD)/ps3/tests/rsxcmd_test.o $(BUILD)/ps3/tests/stdio_host.o $(BUILD)/librsx_commands.o
	$(CC) -static -Wl,--no-warn-mismatch -o $@ $^
$(BUILD)/%_test: $(BUILD)/ps3/tests/%_test.o $(BUILD)/ps3/tests/stdio_host.o
	$(CC) -static -Wl,--no-warn-mismatch $(LINK_FLAGS) -o $@ $(filter %.o,$^) -lpthread -lm

# The whole game on the PC, with the host's side of the layer.
HOST_OBJS := $(call objs,$(filter-out %_cell.c,$(LAYER_SRCS)) audio/ax_spu.c gx/fespu.c gx/jpegspu.c gx/listspu.c gx/texspu.c gx/vxspu.c os/sync_host.c $(addprefix tests/,audio_host.c game_run.c jpegspu_host.c \
             pad_host.c profile.c rsx_interp.c rsxdev_soft.c stdio_host.c sys_host.c texspu_host.c udplog_host.c vxspu_host.c))
game_host: $(BUILD)/game_host
$(BUILD)/game_host: $(BUILD)/game/layout.ld $(HOST_OBJS)
	$(call imports,$(HOST_OBJS))
	$(CC) -static -Wl,--no-warn-mismatch -T $< -o $@ $(HOST_OBJS) $(PLACED_OBJS) -lpthread -lm
	python3 $(LAYOUT) check $(<D)/layout.map $(PPU) $@

.PHONY: tests game_host
tests: $(TESTS:%=$(BUILD)/%)
test: $(TESTS:%=run-%)
run-%: $(BUILD)/%
	@$(QEMU) $< > $<.log 2>&1; r=$$?; tail -2 $<.log | sed 's/^/$*: /'; exit $$r
run-unpack_test: $(BUILD)/unpack_test
	@$(QEMU) $< $(if $(DISC),"$(DISC)") > $<.log 2>&1; r=$$?; tail -2 $<.log | sed 's/^/unpack_test: /'; exit $$r
run-dvd_test: $(BUILD)/dvd_test $(BUILD)/disc.txt
	@$(QEMU) $< "$(DISC)" < $(BUILD)/disc.txt > $<.log 2>&1; r=$$?; tail -2 $<.log | sed 's/^/dvd_test: /'; exit $$r

run-mathutil_test run-kernels_test run-module_test: run-%: $(BUILD)/%
	@$(QEMU) $< "$(DISC)" > $<.log 2>&1; r=$$?; tail -2 $<.log | sed 's/^/$*: /'; exit $$r

-include $(LAYER_OBJS:.o=.d) $(wildcard $(BUILD)/ps3/tests/*.d) $(BUILD)/ps3/os/sync_host.d $(GAME_SRCS:%.c=$(BUILD)/decomp/%.d)

clean:
	rm -rf $(BUILD)
