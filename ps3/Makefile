# psl1ght makefile for spelunkr tv standalone ps3 package
.SUFFIXES:
ifeq ($(strip $(PSL1GHT)),)
ifeq ($(strip $(PS3DEV)),)
export PS3DEV := /usr/local/ps3dev
endif
export PSL1GHT := $(PS3DEV)
endif

include $(PSL1GHT)/ppu_rules

TARGET      := spelunkr_ps3
BUILD       := build
SOURCEDIRS  := source source/core source/ui source/playback
INCLUDEDIRS := source source/core source/ui source/playback

TITLE       := Spelunkr TV
APPID       := SPELK0001
CONTENTID   := UP0001-SPELK0001_00-0000000000000000
SFOXML      := $(CURDIR)/sfo.xml
ICON0       := $(CURDIR)/ICON0.PNG
PIC1        := $(CURDIR)/PIC1.PNG
LD          := $(CC)

CFILES      := $(foreach dir,$(SOURCEDIRS),$(wildcard $(dir)/*.c))
OFILES      := $(patsubst %.c,$(BUILD)/%.o,$(CFILES))

INCLUDES    := $(foreach dir,$(INCLUDEDIRS),-I$(CURDIR)/$(dir)) $(LIBPSL1GHT_INC) -I$(PORTLIBS)/include
LIBPATHS    := $(LIBPSL1GHT_LIB) -L$(PORTLIBS)/lib

CFLAGS      := -O2 -Wall -Wextra -Wno-unused-parameter -Wno-stringop-truncation -Wno-format-truncation -std=gnu99 $(MACHDEP) $(INCLUDES)
LDFLAGS     := $(MACHDEP)
LIBS        := -ljpeg -laudio -lrsx -lgcm_sys -lnet -lnetctl -lio -lsysutil -lsysmodule -lrt -llv2 -lm

.PHONY: all pkg clean

all: $(TARGET).elf $(TARGET).self $(BUILD)/EBOOT.BIN

$(BUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	@echo compiling $<
	@$(CC) $(CFLAGS) -c $< -o $@

$(TARGET).elf: $(OFILES)
	@echo linking $@
	@$(LD) $^ $(LDFLAGS) $(LIBPATHS) $(LIBS) -o $@

$(BUILD)/EBOOT.BIN: $(TARGET).self
	@mkdir -p $(BUILD)
	@$(SELF_NPDRM) $(BUILD)/$(TARGET).elf $(BUILD)/EBOOT.BIN $(CONTENTID) > /dev/null

pkg: all
	@echo packaging $(TARGET).pkg
	@rm -rf $(BUILD)/pkg
	@mkdir -p $(BUILD)/pkg/USRDIR
	@cp $(ICON0) $(BUILD)/pkg/ICON0.PNG
	@if [ -f "$(PIC1)" ]; then cp "$(PIC1)" $(BUILD)/pkg/PIC1.PNG; fi
	@cp $(BUILD)/EBOOT.BIN $(BUILD)/pkg/USRDIR/EBOOT.BIN
	@if [ -f "$(CURDIR)/config.ini.example" ]; then cp "$(CURDIR)/config.ini.example" $(BUILD)/pkg/USRDIR/config.ini.example; fi
	@$(SFO) --title "$(TITLE)" --appid "$(APPID)" -f $(SFOXML) $(BUILD)/pkg/PARAM.SFO
	@$(PKG) --contentid $(CONTENTID) $(BUILD)/pkg/ $(TARGET).raw.pkg > /dev/null
	@cp $(TARGET).raw.pkg $(TARGET).pkg
	@$(PACKAGE_FINALIZE) $(TARGET).pkg
	@rm -f $(TARGET).raw.pkg

clean:
	@echo cleaning build outputs
	@rm -rf $(BUILD) $(TARGET).elf $(TARGET).self $(TARGET).fake.self $(TARGET).pkg $(TARGET).raw.pkg
