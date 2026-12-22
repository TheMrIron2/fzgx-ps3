# The PS3 port. In docker/ps3 (fzgx-ps3dev:3): "make -j check spu" compiles the platform layer and its SPU programs;
# "make -j -k game" compiles each file of the decompilation.
# In docker/host (ppc64-qemu-test:5): "make -j TOOLCHAIN=linux test [DISC=<image>]" builds and runs the host tests, as
# big-endian PowerPC programs with a 4 GB guest space, as the PS3's user addresses.
#
# The game's structures need 4-byte pointers, and the system's libraries have 8-byte ones. So there are two kinds of
# files, and no structure or variable with a pointer or a long may pass between them; tools/abicheck.py checks that:
# - the game's files and all of the layer that shares its structures: ps3dev's GCC with -mptr32 (docker/ps3)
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

DEFINES := -DTARGET_PS3 -DVERSION_GFZE01 -DBUILD_VERSION=0 -Iinclude -I$(DECOMP)/include -I$(BUILD)/include
# An undeclared function returns int, which cuts a pointer to 32 bits and extends its sign: an error, not a warning.
CFLAGS := -std=gnu11 -O2 -mcpu=cell -ffunction-sections -fdata-sections -fno-strict-aliasing \
          -Wall -Wno-unused -Wno-parentheses -Werror=implicit-function-declaration -Werror=int-conversion \
          $(DEFINES) $(SYS_INCS) $(EXTRA_CFLAGS)
WIDE_SRCS := %_cell.c %_host.c gx_eboot.c tests/rsxdev_soft.c tests/rsx_interp.c
layer_cc = $(if $(filter $(WIDE_SRCS),$(1)),$(CC),$(PPU_CC) -mhard-float -mptr32 $(HOST_INCS))
# The game's files. As with the original's compiler: pointers and long have 4 bytes, char is signed, signed integers
# wrap, code may read past the end of a declared array, and a multiply and an add are fused within one expression.
GAME_WARNINGS := -Wno-int-to-pointer-cast -Wno-pointer-to-int-cast -Wno-builtin-declaration-mismatch \
                 -Wno-discarded-qualifiers -Wno-multichar -Wno-overflow -Wno-return-local-addr \
                 -Werror=implicit-function-declaration -Werror=implicit-int
GAME_CFLAGS := -std=gnu11 -O2 -mcpu=cell -mhard-float -mptr32 -mlong32 -mminimal-toc -fno-strict-aliasing -fno-common -fsigned-char \
               -fwrapv -fno-delete-null-pointer-checks -fno-aggressive-loop-optimizations -fno-math-errno \
               -ffp-contract=on $(GAME_WARNINGS) $(DEFINES) $(EXTRA_CFLAGS)

# The GameCube addresses of the SDK's globals, which the decompilation's headers name.
SDK_ADDRESSES := $(BUILD)/include/sdk_addresses.h
$(SDK_ADDRESSES): $(DECOMP)/config/GFZE01/ldscript.tpl
	@mkdir -p $(dir $@)
	sed -nE 's/^\s*(\w+)\s*=\s*(0x[0-9A-Fa-f]+)\s*;.*/#define FZGX_ADDR_\1 \2/p' $< > $@

# The layer. The *_cell.c files are its PSL1GHT side; the *spu*.c ones run on an SPU; sync_host.c is for the tests.
LAYER_SRCS := $(filter-out audio/ax_spu.c audio/spu_io_cell.c gx/vxspu.c gx/vxspu_cell.c os/sync_host.c, \
              $(wildcard audio/*.c dvd/*.c gx/*.c math/*.c os/*.c pad/*.c sdk/*.c vi/*.c))
# The game files that the layer needs changes in.
LAYER_GAME_SRCS := src/dol/os/heap.c src/dol/adx/adx_mgc.c
LAYER_OBJS := $(LAYER_SRCS:%.c=$(BUILD)/ps3/%.o) $(LAYER_GAME_SRCS:%.c=$(BUILD)/decomp/%.o)

# The files that the matching build compiles with other settings: no fused multiply-add, unsigned char.
UNITS := $(DECOMP)/config/GFZE01/units.json
units_with = $(shell python3 -c "import json; [print('$(BUILD)/decomp/src/' + u['source'][:-2] + '.o') for u in \
             json.load(open('$(UNITS)')) if '$(1)' in ' '.join(u.get('extra_cflags') or [])]")
$(call units_with,-fp_contract off): GAME_CFLAGS += -ffp-contract=off
$(call units_with,-char unsigned): GAME_CFLAGS += -funsigned-char

# Fuses only what the original does (math/mathutil.c).
$(BUILD)/ps3/math/%.o $(BUILD)/ps3/tests/mathutil_test.o $(BUILD)/ps3/tests/kernels_test.o $(BUILD)/ps3/tests/gekko.o: CFLAGS += -ffp-contract=off -fno-math-errno

.SECONDARY:
.PHONY: check spu game test abicheck clean
check: $(LAYER_OBJS)
	@echo "$(words $^) objects compiled"

$(BUILD)/ps3/%.o: %.c Makefile $(SDK_ADDRESSES)
	@mkdir -p $(dir $@)
	$(call layer_cc,$<) $(CFLAGS) -MMD -MP -c $< -o $@
$(BUILD)/decomp/%.o: $(DECOMP)/%.c Makefile $(SDK_ADDRESSES)
	@mkdir -p $(dir $@)
	$(PPU_CC) $(GAME_CFLAGS) -MMD -MP -c $< -o $@
	$(if $(MODULE),$(PPU_OBJCOPY) $(call module_sections,$(MODULE)) $@)

# The game's REL modules. Each has entry points of its own, and variables in sections of its own, so that os/module.c can
# give them their first values each time that the game loads the module. The main module is never loaded again.
MODULES := $(filter-out sample,$(notdir $(patsubst %/,%,$(wildcard $(DECOMP)/src/rel/*/))))
PPU_OBJCOPY := $(PS3DEV)/ppu/bin/ppu-objcopy
module_sections = $(foreach s,.data .data.rel .data.rel.local,--rename-section $(s)=mod_$(1)_data --set-section-alignment $(s)=32) \
                  --rename-section .bss=mod_$(1)_bss --set-section-alignment .bss=32
define module_rules
$(BUILD)/decomp/src/rel/$(1)/%.o: GAME_CFLAGS += -fno-data-sections -D_prolog=$(1)_prolog -D_epilog=$(1)_epilog
$(if $(filter-out main_rel,$(1)),$(BUILD)/decomp/src/rel/$(1)/%.o: MODULE := $(1))
endef
$(foreach m,$(MODULES),$(eval $(call module_rules,$(m))))

# The files of the decompilation, without the SDK's thread switch, interrupts, caches and exception screen: they work on
# the CPU's saved registers, and os/ replaces them. Also without the loading of modules (os/module.c) and the DSP's
# program (audio/ax_spu.c).
REPLACED_SRCS := $(addprefix src/dol/os/,OSCache.c OSContext.c OSError.c OSInterrupt.c OSLink.c OSThread.c) \
                 src/dol/ax/DSPCode.c src/rel/sample/_prolog.c
GAME_SRCS := $(filter-out $(REPLACED_SRCS),$(patsubst $(DECOMP)/%,%,$(shell find $(DECOMP)/src -name '*.c')))
game: $(GAME_SRCS:%.c=$(BUILD)/decomp/%.o)

# No structure or variable may differ between the files that share it.
abicheck:
	$(MAKE) game $(if $(filter linux,$(TOOLCHAIN)),tests,check) BUILD=$(BUILD)/abi EXTRA_CFLAGS="$(EXTRA_CFLAGS) -g"
	python3 $(ROOT)/tools/abicheck.py $(BUILD)/abi $(PS3DEV)/ppu/bin/ppu-readelf

# The SPU programs: the AX mixer and the vertex converter.
SPU_CC := $(PS3DEV)/spu/bin/spu-gcc
SPU_CFLAGS := -O2 -Wall -ffunction-sections -fdata-sections -I$(PS3DEV)/spu/include
spu: $(BUILD)/spu/ax_spu.elf $(BUILD)/spu/vx_spu.elf
$(BUILD)/spu/ax_spu.elf: audio/ax_spu.c audio/spu_io_cell.c $(wildcard audio/*.h)
$(BUILD)/spu/vx_spu.elf: gx/vxspu.c gx/vxspu_cell.c gx/vx_shared.h gx/vtx_step.h gx/vxspu_io.h
$(BUILD)/spu/%.elf:
	@mkdir -p $(dir $@)
	$(SPU_CC) $(SPU_CFLAGS) -Wl,--gc-sections -s $(filter %.c,$^) -L$(PS3DEV)/spu/lib -lsputhread -o $@
	@$(PS3DEV)/spu/bin/spu-size $@

# The host tests. stdio_host.c goes into each one.
objs = $(patsubst %.c,$(BUILD)/ps3/%.o,$(1))
OS_OBJS := $(call objs,os/intr.c os/thread.c os/globals.c os/sync_host.c)
TESTS := runtime_test thread_test os_test prog_test gx_test gx_game_test gx_scene_test $(if $(DISC),dvd_test mathutil_test kernels_test module_test)
QEMU := timeout 100 qemu-ppc64 -R 0x100000000
$(BUILD)/runtime_test: $(BUILD)/decomp/src/dol/runtime/runtime.o
$(BUILD)/thread_test: $(OS_OBJS) $(BUILD)/decomp/src/dol/adx/adx_mgc.o
$(BUILD)/os_test: $(OS_OBJS) $(call objs,os/alarm.c os/ostime.c) $(BUILD)/decomp/src/dol/os/heap.o
$(BUILD)/dvd_test: $(OS_OBJS) $(call objs,dvd/dvd.c os/mem.c)
$(BUILD)/prog_test: $(call objs,tests/rsx_interp.c gx/fpgen.c gx/tevgen.c gx/vpgen.c gx/xfgen.c)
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
                       axfx/chorus.o axfx/reverb_hi.o axfx/reverb_std.o av/avdisp.o thp/THPDec.o thp/THPBits.o) \
                       $(BUILD)/decomp/src/rel/movie_module/cftyp422_ppc.o
$(BUILD)/kernels_test: LINK_FLAGS := -Wl,--unresolved-symbols=ignore-all
# All modules, without the DOL that they call: only the loader and the modules' variables matter here.
MODULE_NAMES := $(filter-out main_rel,$(MODULES))
$(BUILD)/module_test: $(OS_OBJS) $(call objs,tests/gekko.c dvd/dvd.c os/mem.c os/module.c) \
                      $(patsubst %.c,$(BUILD)/decomp/%.o,$(filter $(MODULES:%=src/rel/%/%),$(GAME_SRCS)))
comma := ,
$(BUILD)/module_test: LINK_FLAGS := -Wl,--unresolved-symbols=ignore-all,--wrap=fn_1_451C,--wrap=fn_1_45D0,--wrap=fn_1_46B4 \
                                    $(foreach m,$(MODULE_NAMES),-Wl$(comma)--wrap=$(m)_prolog$(comma)--wrap=$(m)_epilog)
GX_LAYER := $(OS_OBJS) $(call objs,os/mem.c os/ppcarch.c os/ostime.c gx/fifo.c gx/gp.c tests/udplog_host.c tests/gx_stubs.c)
GX_OBJS := $(patsubst $(DECOMP)/%.c,$(BUILD)/decomp/%.o,$(wildcard $(DECOMP)/src/dol/gx/*.c))
$(BUILD)/gx_test: $(GX_LAYER) $(GX_OBJS)
# These two files call much of the game, which this test does not reach.
$(BUILD)/gx_game_test: $(GX_LAYER) $(GX_OBJS) $(addprefix $(BUILD)/decomp/src/dol/av/,avdisp.o gxutil.o)
$(BUILD)/gx_game_test: LINK_FLAGS := -Wl,--unresolved-symbols=ignore-all
$(BUILD)/gx_scene_test: $(GX_LAYER) $(GX_OBJS) $(call objs,tests/gx_scene.c tests/rsxdev_soft.c tests/rsx_interp.c \
                        tests/vxspu_host.c $(filter-out %_cell.c gx/fifo.c gx/gp.c,$(wildcard gx/*.c)))
$(BUILD)/%_test: $(BUILD)/ps3/tests/%_test.o $(BUILD)/ps3/tests/stdio_host.o
	$(CC) -static -Wl,--no-warn-mismatch $(LINK_FLAGS) -o $@ $(filter %.o,$^) -lpthread -lm

.PHONY: tests
tests: $(TESTS:%=$(BUILD)/%)
test: $(TESTS:%=run-%)
run-%: $(BUILD)/%
	@$(QEMU) $< > $<.log 2>&1; r=$$?; tail -2 $<.log | sed 's/^/$*: /'; exit $$r
run-dvd_test: $(BUILD)/dvd_test $(BUILD)/disc.txt
	@$(QEMU) $< "$(DISC)" < $(BUILD)/disc.txt > $<.log 2>&1; r=$$?; tail -2 $<.log | sed 's/^/dvd_test: /'; exit $$r

run-mathutil_test run-kernels_test run-module_test: run-%: $(BUILD)/%
	@$(QEMU) $< "$(DISC)" > $<.log 2>&1; r=$$?; tail -2 $<.log | sed 's/^/$*: /'; exit $$r

-include $(LAYER_OBJS:.o=.d) $(wildcard $(BUILD)/ps3/tests/*.d) $(BUILD)/ps3/os/sync_host.d $(GAME_SRCS:%.c=$(BUILD)/decomp/%.d)

clean:
	rm -rf $(BUILD)
