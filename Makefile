#---------------------------------------------------------------------------------
# OmniLib XMB Pro (OMNI00001) - PlayStation 3 PSL1GHT C++17 Makefile
#---------------------------------------------------------------------------------
.SUFFIXES:

ifeq ($(strip $(PSL1GHT)),)
$(error "Please set PSL1GHT in your environment. export PSL1GHT=<path to>/psl1ght")
endif

ifeq ($(strip $(PS3DEV)),)
$(error "Please set PS3DEV in your environment. export PS3DEV=<path to>/ps3dev")
endif

include $(PSL1GHT)/ppu_rules

#---------------------------------------------------------------------------------
# Package Metadata
#---------------------------------------------------------------------------------
TARGET          := OmniLibPro
TITLE           := OmniLib XMB Pro
APPID           := OMNI00001
CONTENTID       := UP0001-OMNI00001_00-OMNILIBXMBPRO001
PKGFILES        := pkgfiles
SFOXML          := sfo.xml
ICON0           := data/ICON0.PNG
PIC1            := data/PIC1.PNG

#---------------------------------------------------------------------------------
# Source & Include Layout (7 Modular Subsystems)
#---------------------------------------------------------------------------------
BUILD           := build
SOURCES         := source \
                   source/core \
                   source/store \
                   source/network \
                   source/fs \
                   source/hardware \
                   source/ui \
                   source/backup

INCLUDES        := include \
                   include/core \
                   include/store \
                   include/network \
                   include/fs \
                   include/hardware \
                   include/ui \
                   include/backup

DATA            := data

#---------------------------------------------------------------------------------
# Compiler & Linker Flags (C++17 + 256MB RAM Conscious Optimization)
#---------------------------------------------------------------------------------
PORTLIBS_PPU    := $(PS3DEV)/portlibs/ppu
PSL1GHT_PPU     := $(PSL1GHT)/ppu

ARCH            := -mcpu=cell -mhard-float -m64

CFLAGS          := -O2 -Wall -Wextra -Wno-unused-parameter $(ARCH) \
                   -ffunction-sections -fdata-sections -pipe \
                   -D__lv2ppu__ -DOMNI_TITLE_ID=\"$(APPID)\" -DOMNI_VERSION=\"1.0.0\"

CXXFLAGS        := $(CFLAGS) -std=gnu++17 -fno-rtti -fexceptions

ASFLAGS         := $(ARCH)
LDFLAGS         := $(ARCH) -L$(PSL1GHT_PPU)/lib -L$(PORTLIBS_PPU)/lib \
                   -Wl,--gc-sections

#---------------------------------------------------------------------------------
# Required Libraries:
# SDL2, SDL2_ttf, SDL2_image, SDL2_mixer, libcurl, mbedtls (or polarssl),
# zlib, cJSON, freetype, and PSL1GHT Cell/LV2 system libraries
#---------------------------------------------------------------------------------
TLS_LIB         := $(shell if [ -f "$(PORTLIBS_PPU)/lib/libmbedtls.a" ]; then echo "-lmbedtls -lmbedx509 -lmbedcrypto"; else echo "-lpolarssl"; fi)
CJSON_LIB       := $(shell if [ -f "$(PORTLIBS_PPU)/lib/libcjson.a" ]; then echo "-lcjson"; elif [ -f "$(PORTLIBS_PPU)/lib/libcJSON.a" ]; then echo "-lcJSON"; else echo "-lcjson"; fi)
MIKMOD_LIB      := $(shell if [ -f "$(PORTLIBS_PPU)/lib/libmikmod.a" ]; then echo "-lmikmod"; fi)
TIFF_LIB        := $(shell if [ -f "$(PORTLIBS_PPU)/lib/libtiff.a" ]; then echo "-ltiff"; fi)

LIBS            := -lSDL2_ttf \
                   -lSDL2_image \
                   -lSDL2_mixer \
                   -lSDL2 \
                   -lfreetype \
                   -lpng -ljpeg $(TIFF_LIB) \
                   -lvorbisfile -lvorbis -logg $(MIKMOD_LIB) \
                   -lcurl \
                   $(TLS_LIB) \
                   $(CJSON_LIB) \
                   -lz \
                   -lrsx -lgcm_sys -lreality \
                   -lsysutil -lsysmodule -laudio \
                   -lio -lnet -lnetctl \
                   -llv2 -lrt -lm -lstdc++

#---------------------------------------------------------------------------------
# Automatic File Discovery
#---------------------------------------------------------------------------------
ifneq ($(BUILD),$(notdir $(CURDIR)))

export OUTPUT   := $(CURDIR)/$(TARGET)
export TOPDIR   := $(CURDIR)

export VPATH    := $(foreach dir,$(SOURCES),$(CURDIR)/$(dir))
export DEPSDIR  := $(CURDIR)/$(BUILD)

CFILES          := $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.c)))
CPPFILES        := $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.cpp)))
SFILES          := $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.S)))
BINFILES        := $(foreach dir,$(DATA),$(notdir $(wildcard $(dir)/*.bin)))

export OFILES   := $(BINFILES:.bin=.bin.o) \
                   $(CPPFILES:.cpp=.o) \
                   $(CFILES:.c=.o) \
                   $(SFILES:.S=.o)

export INCLUDE  := $(foreach dir,$(INCLUDES),-I$(CURDIR)/$(dir)) \
                   -I$(CURDIR)/$(BUILD) \
                   -I$(PSL1GHT_PPU)/include \
                   -I$(PORTLIBS_PPU)/include \
                   -I$(PORTLIBS_PPU)/include/SDL2 \
                   -I$(PORTLIBS_PPU)/include/freetype2 \
                   -I$(PORTLIBS_PPU)/include/cjson

export LIBPATHS := -L$(PSL1GHT_PPU)/lib -L$(PORTLIBS_PPU)/lib

.PHONY: all clean pkg self $(BUILD)

all: $(BUILD)

$(BUILD):
	@[ -d $@ ] || mkdir -p $@
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile

self: $(TARGET).self

$(TARGET).self: $(BUILD)
	@echo "[SELF] Stripping, linking SPRX stubs, and generating FSELF $(TARGET).self..."
	@cp $(TARGET).elf $(BUILD)/$(TARGET).elf
	@$(STRIP) $(BUILD)/$(TARGET).elf
	@$(SPRX) $(BUILD)/$(TARGET).elf
	@$(FSELF) $(BUILD)/$(TARGET).elf $(TARGET).self

pkg: $(TARGET).pkg

$(TARGET).pkg: $(TARGET).self
	@echo "[PKG] Packaging $(TARGET).pkg ($(APPID))..."
	@rm -rf $(PKGFILES)
	@mkdir -p $(PKGFILES)/USRDIR $(PKGFILES)/USRDIR/cache $(PKGFILES)/USRDIR/fonts $(PKGFILES)/USRDIR/sfx
	@if command -v $(SELF_NPDRM) >/dev/null 2>&1; then \
		$(SELF_NPDRM) $(BUILD)/$(TARGET).elf $(PKGFILES)/USRDIR/EBOOT.BIN $(CONTENTID) >/dev/null; \
	else \
		$(FSELF) -n $(BUILD)/$(TARGET).elf $(PKGFILES)/USRDIR/EBOOT.BIN; \
	fi
	@if [ -f "$(ICON0)" ]; then cp "$(ICON0)" "$(PKGFILES)/ICON0.PNG"; fi
	@if [ -f "$(PIC1)" ]; then cp "$(PIC1)" "$(PKGFILES)/PIC1.PNG"; fi
	@if [ -d "$(DATA)" ]; then cp -r $(DATA)/* $(PKGFILES)/USRDIR/ 2>/dev/null || true; fi
	@$(SFO) --title "$(TITLE)" --appid "$(APPID)" -f $(SFOXML) $(PKGFILES)/PARAM.SFO
	@$(PKG) --contentid $(CONTENTID) $(PKGFILES)/ $(TARGET).pkg
	@echo "[DONE] Built $(TARGET).pkg successfully."

clean:
	@echo "[CLEAN] Removing build artifacts..."
	@rm -rf $(BUILD) $(PKGFILES) $(TARGET).elf $(TARGET).self $(TARGET).pkg

else

DEPENDS := $(OFILES:.o=.d)

$(OUTPUT).elf: $(OFILES)
	@echo "[LD] Linking $(notdir $@)..."
	@$(CXX) $(LDFLAGS) $(OFILES) $(LIBPATHS) $(LIBS) -o $@

%.o: %.cpp
	@echo "[CXX] $<"
	@$(CXX) -MMD -MP -MF $*.d $(CXXFLAGS) $(INCLUDE) -c $< -o $@

%.o: %.c
	@echo "[CC] $<"
	@$(CC) -MMD -MP -MF $*.d $(CFLAGS) $(INCLUDE) -c $< -o $@

%.bin.o: %.bin
	@echo "[BIN] $<"
	@$(BIN2S) -a 64 $< | $(AS) $(ASFLAGS) -o $@

-include $(DEPENDS)

endif
