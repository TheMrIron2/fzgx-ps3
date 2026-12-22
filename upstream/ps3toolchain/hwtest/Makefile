# A package that runs the tests of the GCC patches on a PS3. It needs ps3dev with the patches of the folder above:
#   make BUILD=<directory>
include $(PSL1GHT)/ppu_rules

BUILD ?= build
BUILDDIR := $(BUILD)/package
TITLE := ps3toolchain GCC tests
APPID := GCCTEST01
CONTENTID := UP0001-$(APPID)_00-0000000000000000
GCC := $(PS3DEV)/ppu/bin/ppu-gcc -mcpu=cell -mhard-float
OBJCOPY := $(PS3DEV)/ppu/bin/ppu-objcopy

all: $(BUILD)/gcc-tests.pkg

# $(1) the test's name in main.c, $(2) its file, $(3) its options. Only its main stays global.
define test
$(BUILD)/$(1).o: ../tests/$(2).c Makefile
	@mkdir -p $(BUILD)
	$(GCC) $(3) -Dmain=test_$(1) -Dprintf=test_printf -c $$< -o $$@
	$(OBJCOPY) --keep-global-symbol=test_$(1) $$@
OBJS += $(BUILD)/$(1).o
endef
$(eval $(call test,mptr32_O0,mptr32,-mptr32 -O0))
$(eval $(call test,mptr32_O2,mptr32,-mptr32 -O2))
$(eval $(call test,mptr32_Os,mptr32,-mptr32 -Os))
$(eval $(call test,mlong32_O0,mlong32,-mptr32 -mlong32 -O0))
$(eval $(call test,mlong32_O2,mlong32,-mptr32 -mlong32 -O2))
$(eval $(call test,mlong32_Os,mlong32,-mptr32 -mlong32 -Os))
$(eval $(call test,helpers_Os,os-register-helpers,-Os))
$(eval $(call test,helpers_mptr32_Os,os-register-helpers,-mptr32 -Os))

$(BUILD)/main.o: main.c Makefile
	@mkdir -p $(BUILD)
	$(GCC) -O2 -Wall -Wno-format $(LIBPSL1GHT_INC) -c $< -o $@
$(BUILD)/gcc-tests.elf: $(BUILD)/main.o $(OBJS)
	$(GCC) $^ $(LIBPSL1GHT_LIB) -lrsx -lgcm_sys -lsysutil -lrt -llv2 -lm -o $@
