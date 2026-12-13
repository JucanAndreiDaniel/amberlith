# SPDX-FileCopyrightText: Copyright 2026 Amberlith contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The PS3's frontend (docs/Frontends.md, docs/PS3.md): the engine and the libc family's cases, as
# every frontend compiles them (source/portable.txt), with ps3/'s own, into a PPU program in C23:
# amberlith.elf, the SELF a console with custom firmware and an emulator start, and the package
# that installs it as AMBR00001.
#   make -f ps3.mk             with PS3DEV set, as ps3dev's release sets it

ifeq ($(strip $(PS3DEV)),)
$(error Set PS3DEV first, e.g. export PS3DEV=/usr/local/ps3dev)
endif

# Where ppu-gcc's specs find PSL1GHT's start files and lv2.ld: in ps3dev's release, PS3DEV itself
PSL1GHT ?= $(PS3DEV)
export PSL1GHT

BUILD   := build-ps3
BIN     := $(PS3DEV)/bin
CC      := $(PS3DEV)/ppu/bin/ppu-gcc
STRIP   := $(PS3DEV)/ppu/bin/ppu-strip
# The title it installs as, its name on the home menu, and the package's content ID
TITLE_ID   := AMBR00001
APP_TITLE  := Amberlith
CONTENT_ID := UP0001-$(TITLE_ID)_00-0000000000000000

# The version and the build as the console's Makefile names them (docs/Versions.md)
APP_VERSION := $(strip $(shell cat VERSION))
APP_BUILD   := $(strip $(shell git describe --tags --match 'v[0-9]*' --always --dirty 2>/dev/null || echo unknown))
APP_HASH    := $(strip $(shell git describe --always --dirty --abbrev=7 --exclude='*' 2>/dev/null || echo unknown))

# The Cell's PPU with its FPU, as PSL1GHT's rules build every program
ARCH    := -mhard-float -fmodulo-sched -ffunction-sections -fdata-sections
SOURCES := $(shell grep -v '^\#' source/portable.txt) ps3/platform_ps3.c ps3/frontend.c ps3/libc.c \
           ps3/screen.c ps3/ppu.c ps3/lv2.c ps3/prx.c ps3/spu.c ps3/cellcost.c \
           newlib/printf.c
# The spu suite's SPU program, embedded in the PPU's (bin2s), after the PPU's objects
OBJECTS := $(patsubst %.c,$(BUILD)/%.o,$(SOURCES)) $(BUILD)/spu/amberlith_spu.o
# C23 as GCC 13 names it, with GNU's asm for PSL1GHT's headers, which take the system's place
# (-isystem); ps3/libc.h before every source gives the engine the POSIX clock PSL1GHT's newlib
# lacks
CFLAGS  := -std=gnu2x -O2 -g -Wall -Wextra -Werror -Wno-unused-parameter -MMD -MP $(ARCH) \
           -Isource -Ips3 -isystem $(PS3DEV)/ppu/include -include ps3/libc.h \
           -DAMBERLITH_VERSION='"$(APP_VERSION)"' -DAMBERLITH_BUILD='"$(APP_BUILD)"' \
           -DAMBERLITH_HASH='"$(APP_HASH)"'
LDFLAGS := $(ARCH) -Wl,-Map,$(BUILD)/amberlith.map -L$(PS3DEV)/ppu/lib
# The screens: the RSX and its display (rsx, gcm_sys), the video output and the XMB's calls
# (sysutil), the pad (io)
LIBS    := -lrsx -lgcm_sys -lresc -lio -lsysutil -lnet -lnetctl -lsysmodule -lpthread -lrt -llv2 -lm
# The printf family through newlib/printf.c, which gives PSL1GHT's newlib the C99 size formats it
# lacks
WRAPS   := -Wl,--wrap=snprintf,--wrap=vsnprintf,--wrap=fprintf,--wrap=vfprintf,--wrap=printf

.PHONY: all clean disc
all: $(BUILD)/amberlith.self $(BUILD)/amberlith.pkg
disc: $(BUILD)/amberlith.iso

# The fractal's and the fluid demo's references round a multiply and the add after it apart, as
# their programs do; gcc in its GNU mode would fuse the two across statements into the PPU's fmadd,
# as the console's Makefile says for its own
$(BUILD)/source/fractalref.o: CFLAGS += -ffp-contract=off
$(BUILD)/source/demo_fluidref.o: CFLAGS += -ffp-contract=off
$(BUILD)/ps3/cellcost.o: CFLAGS += -maltivec

# An object again when this file changes its flags
$(BUILD)/%.o: %.c ps3.mk
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

# The spu suite's SPU program (ps3/spu/amberlith_spu.c) with its instructions' stubs
# (ps3/spu/spu_ops.S, made of source/spuref.h's lists) and Wimsy's texels, the PPU's code
# (source/wimsytexel.c), by GCC 9.5 for the SPU in ps3dev's release, whose C2x lacks nullptr and
# the keyword alignas; then as bytes in a PPU object, amberlith_spu_elf, which lv2 imports
SPUCC     := $(PS3DEV)/spu/bin/spu-gcc
SPU_FLAGS := -std=gnu2x -O2 -Wall -Wextra -Werror -ffunction-sections -fdata-sections -Isource -Ips3/spu \
             -isystem $(PS3DEV)/spu/include
$(BUILD)/spu/amberlith_spu.elf: ps3/spu/amberlith_spu.c ps3/spu/spu_ops.S ps3/spu/spu_protocol.h \
                                source/spuref.h source/wimsytexel.c source/wimsyref.h ps3.mk
	@mkdir -p $(dir $@)
	$(SPUCC) $(SPU_FLAGS) ps3/spu/amberlith_spu.c ps3/spu/spu_ops.S source/wimsytexel.c \
		-Wl,--gc-sections -L$(PS3DEV)/spu/lib -lsputhread -o $@
$(BUILD)/spu/amberlith_spu.o: $(BUILD)/spu/amberlith_spu.elf
	$(BIN)/bin2s -a 128 $< | $(PS3DEV)/ppu/bin/ppu-as -o $@

# The link, kept only when the main thread's stack its process parameters ask lv2 for (the sixth
# word of .sys_proc_param, big-endian) is 0x00100000: 1 MiB in bytes, the unit lv2 reads
OBJCOPY := $(PS3DEV)/ppu/bin/ppu-objcopy
$(BUILD)/amberlith.elf: $(OBJECTS)
	$(CC) $(LDFLAGS) $(WRAPS) $^ $(LIBS) -o $@.linked
	$(OBJCOPY) -O binary --only-section=.sys_proc_param $@.linked $(BUILD)/sys_proc_param.bin
	@stack=$$(od -An -tx1 -j20 -N4 $(BUILD)/sys_proc_param.bin | tr -d ' \n'); \
	if [ "$$stack" != 00100000 ]; then \
		echo "ps3.mk: the process parameters ask lv2 for a main stack of 0x$$stack bytes, not 0x00100000 (1 MiB)" >&2; \
		exit 1; \
	fi
	mv $@.linked $@

# The program lv2 loads: stripped, with each import's stub filled in from the modules' tables
$(BUILD)/eboot.elf: $(BUILD)/amberlith.elf
	$(STRIP) $< -o $@
	$(BIN)/sprxlinker $@

$(BUILD)/amberlith.self: $(BUILD)/eboot.elf
	$(BIN)/make_self $< $@

$(BUILD)/pkg/PARAM.SFO: ps3/sfo.xml
	@mkdir -p $(dir $@)
	$(BIN)/sfo --title "$(APP_TITLE)" --appid "$(TITLE_ID)" -f $< $@

# The package that installs it on the home menu: EBOOT.BIN, its PARAM.SFO and its cover
$(BUILD)/amberlith.pkg: $(BUILD)/eboot.elf $(BUILD)/pkg/PARAM.SFO ps3/ICON0.PNG
	@mkdir -p $(BUILD)/pkg/USRDIR
	cp ps3/ICON0.PNG $(BUILD)/pkg/ICON0.PNG
	$(BIN)/make_self_npdrm $< $(BUILD)/pkg/USRDIR/EBOOT.BIN $(CONTENT_ID)
	$(BIN)/pkg --contentid $(CONTENT_ID) $(BUILD)/pkg/ $@

# The program on a disc (docs/PS3.md, "Its disc"): an ISO 9660 image with a Joliet tree, as a game's disc is, its
# volume PS3VOLUME, holding PS3_GAME/PARAM.SFO, a disc game's (CATEGORY DG, the package's otherwise), its cover and
# PS3_GAME/USRDIR/EBOOT.BIN, the SELF ps3load takes. xorriso writes it, its dates the commit's, so a commit makes
# the same image again
XORRISO   ?= xorriso
DISC_DATE := $(strip $(shell git log -1 --format=%ct 2>/dev/null || echo 0))
$(BUILD)/disc/PS3_GAME/PARAM.SFO: ps3/sfo.xml ps3.mk
	@mkdir -p $(dir $@)
	sed 's/^\([[:space:]]*\)HG$$/\1DG/' $< > $(BUILD)/sfo-disc.xml
	grep -q '^[[:space:]]*DG$$' $(BUILD)/sfo-disc.xml || \
		{ echo "ps3.mk: ps3/sfo.xml has no CATEGORY HG to make DG" >&2; exit 1; }
	$(BIN)/sfo --title "$(APP_TITLE)" --appid "$(TITLE_ID)" -f $(BUILD)/sfo-disc.xml $@

$(BUILD)/amberlith.iso: $(BUILD)/amberlith.self $(BUILD)/disc/PS3_GAME/PARAM.SFO ps3/ICON0.PNG
	@mkdir -p $(BUILD)/disc/PS3_GAME/USRDIR
	cp ps3/ICON0.PNG $(BUILD)/disc/PS3_GAME/ICON0.PNG
	cp $(BUILD)/amberlith.self $(BUILD)/disc/PS3_GAME/USRDIR/EBOOT.BIN
	find $(BUILD)/disc -exec touch -d @$(DISC_DATE) {} +
	SOURCE_DATE_EPOCH=$(DISC_DATE) $(XORRISO) -as mkisofs -quiet -iso-level 1 -J -V PS3VOLUME -o $@ $(BUILD)/disc

clean:
	rm -rf $(BUILD)

-include $(OBJECTS:.o=.d)
