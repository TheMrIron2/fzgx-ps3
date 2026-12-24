# A package that tests the patches of the folder above on a PS3, with the old and the patched code in one program:
#   make BUILD=<directory> SOURCE=<PSL1GHT checkout without the patches> NEWLIB=<newlib 1.20.0 sources without them>
include $(PSL1GHT)/ppu_rules

BUILD ?= build
BUILDDIR := $(BUILD)/package
TITLE := PSL1GHT patch tests
APPID := PSLTEST01
CONTENTID := UP0001-$(APPID)_00-0000000000000000
GCC := $(PS3DEV)/ppu/bin/ppu-gcc -mcpu=cell -mhard-float
OBJCOPY := $(PS3DEV)/ppu/bin/ppu-objcopy
PATCHES := $(addprefix ../,rsxSetVertexProgramConstants.patch rsxSetupContextData-end.patch rsxSetUserCallback.patch \
	rsxSetLineWidth.patch)
NEWLIB_PATCH := ../../ps3toolchain/newlib-1.20.0-setjmp-64bit.patch
SETJMP := newlib/libc/machine/powerpc/setjmp.S
LIBRSX = -O2 -mregnames -DLIBRSX_INTERNAL -I$(1)/ppu/librsx -I$(1)/ppu/include -I$(1)/ppu/include/rsx \
	-iquote $(1)/common/librsxcgc/common -Wa,-mcell
OBJS := $(addprefix $(BUILD)/,main.o regs.o old_commands.o new_commands.o old_init.o new_init.o old_setjmp.o new_setjmp.o)
# The names of the functions in main.c, and their names in PSL1GHT.
NAMES := constants=rsxSetVertexProgramConstants setup=rsxSetupContextData user_callback=rsxSetUserCallback \
	current_buffer=rsxSetCurrentBuffer line_width=rsxSetLineWidth
# $(1) old or new: gives each function that name, and hides all others.
name = $(foreach n,$(NAMES),--redefine-sym $(lastword $(subst =, ,$(n)))=$(1)_$(firstword $(subst =, ,$(n))) \
	--keep-global-symbol=$(1)_$(firstword $(subst =, ,$(n))))

all: $(BUILD)/psl1ght-tests.pkg

$(BUILD)/patched: $(PATCHES) $(NEWLIB_PATCH) Makefile
	rm -rf $(BUILD)/new $(BUILD)/old
	mkdir -p $(BUILD)/new $(BUILD)/old/newlib/libc/machine/powerpc $(BUILD)/old/newlib/libc/include/machine
	cp -r $(SOURCE)/ppu $(SOURCE)/common $(BUILD)/new
	cp -r $(SOURCE)/ppu $(SOURCE)/common $(BUILD)/old
	cat $(PATCHES) | patch -s -p1 -d $(BUILD)/new
	cp $(NEWLIB)/$(SETJMP) $(BUILD)/old/$(SETJMP)
	cp $(NEWLIB)/newlib/libc/include/machine/setjmp.h $(BUILD)/old/newlib/libc/include/machine
	cp -r $(BUILD)/old/newlib $(BUILD)/new
	patch -s -p1 -d $(BUILD)/new < $(NEWLIB_PATCH)
	touch $@
$(BUILD)/%_commands.o: $(BUILD)/patched
	$(GCC) $(call LIBRSX,$(BUILD)/$*) -c $(BUILD)/$*/ppu/librsx/commands.c -o $@
	$(OBJCOPY) $(call name,$*) $@
$(BUILD)/%_init.o: $(BUILD)/patched
	$(GCC) $(call LIBRSX,$(BUILD)/$*) -c $(BUILD)/$*/ppu/librsx/init.c -o $@
	$(OBJCOPY) $(call name,$*) $@
$(BUILD)/%_setjmp.o: $(BUILD)/patched
	$(GCC) -c $(BUILD)/$*/$(SETJMP) -o $@
	$(OBJCOPY) $(foreach f,setjmp longjmp,--redefine-sym $(f)=$*_$(f) --redefine-sym .$(f)=.$*_$(f)) $@
$(BUILD)/regs.o: regs.S
	@mkdir -p $(BUILD)
	$(GCC) -Wa,-mcell -c $< -o $@
$(BUILD)/test.vpo: test.vcg
	@mkdir -p $(BUILD)
	$(PS3DEV)/bin/rsx-cgc -quiet -bin -profile rsx_vp -o $@ $<
$(BUILD)/test.fpo: test.fcg
	@mkdir -p $(BUILD)
	$(PS3DEV)/bin/rsx-cgc -quiet -bin -profile rsx_fp -o $@ $<
$(BUILD)/%po.o: $(BUILD)/%po
	$(PS3DEV)/bin/bin2s -a 64 $< > $(@:.o=.s)
	$(GCC) -c $(@:.o=.s) -o $@
$(BUILD)/main.o: main.c $(BUILD)/test.vpo $(BUILD)/test.fpo
	$(GCC) -O2 -Wall $(LIBPSL1GHT_INC) -c $< -o $@
$(BUILD)/psl1ght-tests.elf: $(OBJS) $(BUILD)/test.vpo.o $(BUILD)/test.fpo.o
	$(GCC) $^ $(LIBPSL1GHT_LIB) -lrsx -lgcm_sys -lsysutil -lusb -lnet -lsysmodule -lrt -llv2 -lm -o $@
