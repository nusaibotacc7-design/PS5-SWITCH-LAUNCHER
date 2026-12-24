.SUFFIXES:

ifeq ($(strip $(DEVKITPRO)),)
$(error "DEVKITPRO nao definido")
endif

TOPDIR ?= $(CURDIR)
include $(DEVKITPRO)/libnx/switch_rules

TARGET      := PS5Launcher
BUILD       := build
SOURCES     := source
INCLUDES    := include
ROMFS       := romfs

APP_TITLE   := PS5Launcher
APP_AUTHOR  := Homebrew
APP_VERSION := 1.0.6

PKGCONF := $(DEVKITPRO)/portlibs/switch/bin/aarch64-none-elf-pkg-config
PKGS    := SDL2_mixer SDL2_image SDL2_ttf sdl2 libcurl

ARCH     := -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE
CFLAGS   := -g -Wall -O2 -ffunction-sections $(ARCH) $(INCLUDE) -D__SWITCH__ $(shell $(PKGCONF) --cflags $(PKGS))
CXXFLAGS := $(CFLAGS) -std=gnu++17 -fno-rtti -fno-exceptions
ASFLAGS  := -g $(ARCH)
LDFLAGS   = -specs=$(DEVKITPRO)/libnx/switch.specs -g $(ARCH) -Wl,-Map,$(notdir $*.map)

LIBS     := $(shell $(PKGCONF) --libs $(PKGS)) -lz -lnx -lm
LIBDIRS  := $(PORTLIBS) $(LIBNX)

ifeq ($(findstring -lcurl,$(LIBS)),)
$(error pkg-config falhou: verifique os pacotes $(PKGS))
endif

ifneq ($(BUILD),$(notdir $(CURDIR)))

export OUTPUT  := $(CURDIR)/$(TARGET)
export TOPDIR  := $(CURDIR)
export VPATH   := $(foreach dir,$(SOURCES),$(CURDIR)/$(dir))
export DEPSDIR := $(CURDIR)/$(BUILD)

CPPFILES := $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.cpp)))

export LD           := $(CXX)
export OFILES       := $(CPPFILES:.cpp=.o)
export INCLUDE      := $(foreach dir,$(INCLUDES),-I$(CURDIR)/$(dir)) \
                       $(foreach dir,$(LIBDIRS),-I$(dir)/include) \
                       -I$(CURDIR)/$(BUILD)
export LIBPATHS     := $(foreach dir,$(LIBDIRS),-L$(dir)/lib)
export APP_ICON     :=
ifneq ($(wildcard $(TOPDIR)/icon.jpg),)
export APP_ICON     := $(TOPDIR)/icon.jpg
else
export APP_ICON     := $(LIBNX)/default_icon.jpg
endif
export NROFLAGS     := --icon=$(APP_ICON) --nacp=$(CURDIR)/$(TARGET).nacp --romfsdir=$(CURDIR)/$(ROMFS)

.PHONY: $(BUILD) clean all

all: $(BUILD)

$(BUILD):
	@[ -d $@ ] || mkdir -p $@
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile

clean:
	@rm -rf $(BUILD) $(TARGET).nro $(TARGET).nacp $(TARGET).elf $(TOPDIR)/exefs.nsp $(TOPDIR)/romfs/qlaunch

else

.PHONY: all

all: $(OUTPUT).nro

$(OUTPUT).nro: $(OUTPUT).elf $(OUTPUT).nacp $(TOPDIR)/exefs.nsp
$(OUTPUT).elf: $(OFILES)

home_heap.o: $(TOPDIR)/home/heap.c
	$(CC) $(CFLAGS) -c $< -o $@

$(DEPSDIR)/home.elf: $(OFILES) home_heap.o
	$(CXX) $(LDFLAGS) $^ $(LIBPATHS) $(LIBS) -o $@

# Build a fresh PFS0 in an isolated directory each time.

$(TOPDIR)/exefs.nsp: $(DEPSDIR)/home.elf $(TOPDIR)/qlaunch.json $(TOPDIR)/toolbox.json
	@rm -rf $(DEPSDIR)/exefs
	@mkdir -p $(DEPSDIR)/exefs $(TOPDIR)/romfs/qlaunch
	@elf2nso $(DEPSDIR)/home.elf $(DEPSDIR)/exefs/main
	@npdmtool $(TOPDIR)/qlaunch.json $(DEPSDIR)/exefs/main.npdm
	@build_pfs0 $(DEPSDIR)/exefs $(TOPDIR)/exefs.nsp
	@cp $(TOPDIR)/exefs.nsp $(TOPDIR)/romfs/qlaunch/exefs.nsp
	@cp $(TOPDIR)/toolbox.json $(TOPDIR)/romfs/qlaunch/toolbox.json
	@echo PS5Launcher-1.0.6 > $(TOPDIR)/romfs/qlaunch/ps5launcher.id
	@echo built ... exefs.nsp

-include $(DEPSDIR)/*.d

endif
