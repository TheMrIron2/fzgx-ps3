# The antialiasing test for a real PS3: make -C tools/aabench BUILD=<directory> [LOG_IP=<the PC's address>]
include $(PSL1GHT)/ppu_rules

BUILD ?= build
TITLE := FZGX antialiasing test
APPID := FZGXAA001
CONTENTID := UP0001-$(APPID)_00-0000000000000000
GCC := $(PS3DEV)/ppu/bin/ppu-gcc -mcpu=cell -mhard-float
PKG := $(BUILD)/pkg

all: $(BUILD)/aa-test.pkg
$(BUILD)/aa_spu.elf: spu.c mlaa.h
	@mkdir -p $(BUILD)
	$(PS3DEV)/spu/bin/spu-gcc -O3 -Wall -I$(PS3DEV)/spu/include -s $< -L$(PS3DEV)/spu/lib -lsputhread -o $@
	$(PS3DEV)/spu/bin/spu-size $@
$(BUILD)/aa_spu.o: $(BUILD)/aa_spu.elf
	echo '.section .spu_image,"a"; .balign 128; .globl aa_spu_elf; aa_spu_elf: .incbin "$<"' | $(GCC) -x assembler -c - -o $@
$(BUILD)/%.vpo: %.vcg
	@mkdir -p $(BUILD)
	$(PS3DEV)/bin/rsx-cgc -quiet -bin -profile rsx_vp -o $@ $<
$(BUILD)/%.fpo: %.fcg
	@mkdir -p $(BUILD)
	$(PS3DEV)/bin/rsx-cgc -quiet -bin -profile rsx_fp -o $@ $<
$(BUILD)/quad.o: $(BUILD)/quad.vpo $(BUILD)/quad.fpo
	echo '.data; .balign 64; .globl quad_vpo, quad_fpo; quad_vpo: .incbin "$(BUILD)/quad.vpo"; .balign 64; quad_fpo: .incbin "$(BUILD)/quad.fpo"' | $(GCC) -x assembler -c - -o $@
$(BUILD)/main.o: main.c mlaa.h
	@mkdir -p $(BUILD)
	$(GCC) -O2 -Wall $(LIBPSL1GHT_INC) $(if $(LOG_IP),-DLOG_IP='"$(LOG_IP)"') $(if $(RETURN_TO),-DRETURN_TO='"$(RETURN_TO)"') -c $< -o $@
$(BUILD)/aa-test.elf: $(BUILD)/main.o $(BUILD)/quad.o $(BUILD)/aa_spu.o
	$(GCC) $^ $(LIBPSL1GHT_LIB) -lrsx -lgcm_sys -lsysutil -lnet -lsysmodule -lrt -llv2 -lm -o $@
$(BUILD)/aa-test.pkg: $(BUILD)/aa-test.elf
	rm -rf $(PKG)
	mkdir -p $(PKG)/USRDIR
	$(PS3DEV)/ppu/bin/ppu-strip -o $(BUILD)/strip.elf $<
	$(PS3DEV)/bin/sprxlinker $(BUILD)/strip.elf
	$(PS3DEV)/bin/make_self_npdrm $(BUILD)/strip.elf $(PKG)/USRDIR/EBOOT.BIN $(CONTENTID) > /dev/null
	$(PS3DEV)/bin/fself $(BUILD)/strip.elf $(BUILD)/fake.self
	cp ../../ps3/pkg/ICON0.png $(PKG)/ICON0.PNG
	$(PS3DEV)/bin/sfo --title "$(TITLE)" --appid $(APPID) -f $(PS3DEV)/bin/sfo.xml $(PKG)/PARAM.SFO
	$(PS3DEV)/bin/pkg --contentid $(CONTENTID) $(PKG)/ $@ > /dev/null
	@ls -l $@
