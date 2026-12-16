# SPDX-FileCopyrightText: Copyright 2026 Amberlith contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Deliberately not the toolchain's template makefile: this builds one flat binary from a handful
# of files, and every flag here is one this suite needs.

ifeq ($(strip $(DEVKITPRO)),)
$(error Set DEVKITPRO first, e.g. export DEVKITPRO=/opt/devkitpro)
endif

TARGET   := amberlith
BUILD    := build
SOURCES  := source source/tests

# The NVN layer, a module of its own (docs/NvnLayer.md): its sources, its include path and the
# link flag that exports nvnBootstrapLoader. NVNLAYER_API=231 builds its other version.
include nvnlayer/layer.mk

PREFIX   := $(DEVKITPRO)/devkitA64/bin/aarch64-none-elf-
CC       := $(PREFIX)gcc
LIBNX    := $(DEVKITPRO)/libnx
TOOLS    := $(DEVKITPRO)/tools/bin
# deko3d as scarletnx/deko3d has it (tools/deko3d.sh), its headers and its library read before the toolchain's 0.5.0,
# which libnx's own directories also hold. Its first build clones it.
DEKO3D   := $(BUILD)/deko3d

# What a loader reads out of the .nro's asset section before it will start the program. Without
# one, at least one emulator refuses the file rather than running it, so the section is not
# optional even though nothing in this suite looks at what is in it.
APP_TITLE   := Amberlith
APP_AUTHOR  := reden
# The version is the one line of VERSION (semantic: a tag v<VERSION> on main marks each one);
# the build id is what git says about the tree, so a report names the exact source it came
# from, described from the version tags alone: the nightlies' tags would otherwise name it.
# Both reach the program as macros and open every report. The cover, icon.jpg, is drawn
# from Wimsy as Amberlith by `make icon` (rsvg-convert and magick, not needed for a build).
APP_VERSION := $(strip $(shell cat VERSION))
APP_BUILD   := $(strip $(shell git describe --tags --match 'v[0-9]*' --always --dirty 2>/dev/null || echo unknown))
# The commit alone, tags left out, with -dirty for uncommitted changes: what a run's folder is
# named after (docs/Report.md, "Where a run leaves its report"), so two builds never share one.
APP_HASH    := $(strip $(shell git describe --always --dirty --abbrev=7 --exclude='*' 2>/dev/null || echo unknown))
APP_ICON    := icon.jpg

# The processor in the console, and the position independence its loader expects.
ARCH     := -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE

# Warnings are errors because this program's whole job is to be trusted about small numerical
# differences. -MMD -MP is what makes an edited header rebuild the objects that read it, so a run
# can never be reporting a stale binary's answer.
CFLAGS   := $(ARCH) -g -O2 -ffunction-sections -fdata-sections -MMD -MP \
            -Wall -Wextra -Werror -Wno-unused-parameter \
            -D__SWITCH__ -I$(DEKO3D)/include -I$(LIBNX)/include -Isource -I$(BUILD) -I$(BUILD)/shaders \
            $(NVNLAYER_CFLAGS)
# --wrap on the abort is what lets GpuOpen report a failed bring-up instead of dying: the
# graphics library answers a failed constructor by calling the runtime's abort, which never comes
# back. gpu.c arms the wrapper only while the device is being brought up. The NVN layer's flag
# exports nvnBootstrapLoader, which is how a runtime that runs a game's NVN calls itself
# (ScarletNX) finds the program's NVN, as it finds a game's driver (nvnlayer/layer.mk); the SDK's
# functions under nn:: (and its const methods, _ZNK)
# are how a machine that answers a game's SDK functions itself takes the program's, or calls it
# back (sdk.h, the hooks mode), and amberlith_sdk_label
# is the SDK version such a machine reads for them, which nothing in the program reads.
LDFLAGS  := $(ARCH) -specs=$(LIBNX)/switch.specs -Wl,--gc-sections -g \
            -Wl,--wrap=diagAbortWithResult $(NVNLAYER_LDFLAGS) \
            -Wl,--export-dynamic-symbol='_ZN2nn*' -Wl,--export-dynamic-symbol='_ZNK2nn*' \
            -Wl,--undefined=amberlith_sdk_label
# Order matters: the graphics library leans on the C runtime and on the maths library after it.
# The maths one is not decoration, since building a sampler descriptor calls powf.
LIBS     := -L$(DEKO3D)/lib -L$(LIBNX)/lib -ldeko3d -lnx -lm

# The shaders, named here and built by the rules further down.
SHADER_DIR  := source/shaders
SHADER_SRC  := $(sort $(wildcard $(SHADER_DIR)/*.glsl))
SHADER_DKSH := $(patsubst $(SHADER_DIR)/%.glsl,$(BUILD)/shaders/%.dksh,$(SHADER_SRC))
SHADER_ASM  := $(BUILD)/shaders/blobs.s
SHADER_HDR  := $(BUILD)/shaders/amberlith_shaders.h
SHADER_OBJ  := $(BUILD)/shaders/blobs.o

# host_main.c is the other build's entry point, and both define main, so sweeping the directory
# would pick up two of them and fail the link; platform_host.c is the host's side of platform.h,
# which platform_switch.c is here; soccost.c is the cost probes of the Linux frontends (Android's
# and the desktop's), over dlopen, futexes and the Vulkan loader, which the console has none of.
HOSTONLY := source/host_main.c source/platform_host.c source/soccost.c
CFILES   := $(filter-out $(HOSTONLY),$(foreach dir,$(SOURCES),$(wildcard $(dir)/*.c))) \
            $(NVNLAYER_SOURCES)
OFILES   := $(patsubst %.c,$(BUILD)/%.o,$(CFILES)) $(SHADER_OBJ)
# Only the C objects get a .d: the shader blobs are assembled, not compiled, and an assembly
# file made of byte literals reads no headers to depend on.
DFILES   := $(patsubst %.c,$(BUILD)/%.d,$(CFILES))

.PHONY: all clean run

all: $(TARGET).nro

# uam compiles the console's dialect of GLSL and bin2s turns each module into read-only data
# inside the binary, so the file that runs on hardware and the file that runs under an emulator
# carry the same shaders. The stage comes from the name, because uam will not guess it.
$(BUILD)/shaders/%.vert.dksh: $(SHADER_DIR)/%.vert.glsl
	@mkdir -p $(dir $@)
	$(TOOLS)/uam -s vert -o $@ $<

$(BUILD)/shaders/%.frag.dksh: $(SHADER_DIR)/%.frag.glsl
	@mkdir -p $(dir $@)
	$(TOOLS)/uam -s frag -o $@ $<

$(BUILD)/shaders/%.comp.dksh: $(SHADER_DIR)/%.comp.glsl
	@mkdir -p $(dir $@)
	$(TOOLS)/uam -s comp -o $@ $<

$(BUILD)/shaders/%.geom.dksh: $(SHADER_DIR)/%.geom.glsl
	@mkdir -p $(dir $@)
	$(TOOLS)/uam -s geom -o $@ $<

$(BUILD)/shaders/%.tesc.dksh: $(SHADER_DIR)/%.tesc.glsl
	@mkdir -p $(dir $@)
	$(TOOLS)/uam -s tess_ctrl -o $@ $<

$(BUILD)/shaders/%.tese.dksh: $(SHADER_DIR)/%.tese.glsl
	@mkdir -p $(dir $@)
	$(TOOLS)/uam -s tess_eval -o $@ $<

# uam as the toolchain ships it (1.1.0) predates Mesa's f9d385d77716: a multisample fetch through a handle gets its
# sample in the register the console reads the handle from; and it reads a uniform block's vector indexed by a
# component worked out at run time from the vector's first word. The shaders that do either are built by scarletnx/uam
# with both fixes (tools/uam.sh), every other by the toolchain's, as before. Its first build clones it.
UAM_FIXED := $(BUILD)/uam/uam

$(UAM_FIXED): tools/uam.sh
	tools/uam.sh $(dir $@)

$(BUILD)/shaders/bindless_ms.frag.dksh: $(SHADER_DIR)/bindless_ms.frag.glsl $(UAM_FIXED)
	@mkdir -p $(dir $@)
	$(UAM_FIXED) -s frag -o $@ $<

# The library and its headers before the first object, every one of which reads deko3d.h. The script copies them over
# the old only where they differ, so an object rebuilds when the header changed and the link when the library did,
# not each time the script renews the stamp.
$(DEKO3D)/deko3d.stamp: tools/deko3d.sh
	tools/deko3d.sh $(DEKO3D)

$(DEKO3D)/include/deko3d.h $(DEKO3D)/lib/libdeko3d.a: $(DEKO3D)/deko3d.stamp ;

$(patsubst %.c,$(BUILD)/%.o,$(CFILES)): $(DEKO3D)/include/deko3d.h

# One grouped target, because one run of bin2s produces both files: with a rule each, deleting
# only the header leaves make with no recipe that makes it alone. Grouped targets need GNU make
# 4.3 or newer. The alignment is what the graphics library's paired load of a program header
# wants.
$(SHADER_ASM) $(SHADER_HDR) &: $(SHADER_DKSH)
	@mkdir -p $(dir $(SHADER_ASM))
	$(TOOLS)/bin2s -a 16 -H $(SHADER_HDR) $^ > $(SHADER_ASM)
	@echo >> $(SHADER_ASM)	# bin2s ends on a comment with no newline, and the assembler says so

$(SHADER_OBJ): $(SHADER_ASM)
	$(CC) $(ARCH) -c $< -o $@

# The one file that names the modules. It is the only one that includes the generated header, so
# a shader added to the directory and not added there is a build failure rather than dead weight.
$(BUILD)/source/shaders.o: $(SHADER_HDR)

# The version, the build id and the hash reach main.c through a header rewritten only when its
# content changes, so the starting note follows a new commit or a dirty tree without a clean
# build.
$(BUILD)/version.h: FORCE
	@mkdir -p $(dir $@)
	@printf '#define AMBERLITH_VERSION "%s"\n#define AMBERLITH_BUILD "%s"\n#define AMBERLITH_HASH "%s"\n' "$(APP_VERSION)" "$(APP_BUILD)" "$(APP_HASH)" > $@.tmp; \
	if cmp -s $@.tmp $@; then rm -f $@.tmp; else mv $@.tmp $@; fi
FORCE:
.PHONY: FORCE
$(BUILD)/source/main.o: $(BUILD)/version.h

# The volume layer reaches the SDK's functions with calls, never a tail branch: a machine that takes
# a function by its symbol may see only calls (the sdk suite asks a tail call on purpose), and a
# case must not depend on where the compiler turned its last call into a branch. sdk-exports.py
# checks the program has no other.
$(BUILD)/source/volume.o: CFLAGS += -fno-optimize-sibling-calls

# The fractal reference repeats a compute program's float operations one for one, each fma written
# out: a product and a sum gcc fused on its own would round once where the program rounds twice.
$(BUILD)/source/fractalref.o: CFLAGS += -ffp-contract=off
# The fluid demo's reference rounds a multiply and the add after it apart, as its shaders' order
# says (demo_fluidref.h): gcc in its GNU mode would fuse them across statements, and the console
# would answer otherwise than the host build its budgets were measured on.
$(BUILD)/source/demo_fluidref.o: CFLAGS += -ffp-contract=off

$(BUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(TARGET).elf: $(OFILES) $(DEKO3D)/lib/libdeko3d.a
	$(CC) $(LDFLAGS) $(OFILES) $(LIBS) -o $@

# Rebuilt when this file changes, so a title edited here cannot leave a stale one in the binary.
$(TARGET).nacp: Makefile VERSION
	$(TOOLS)/nacptool --create "$(APP_TITLE)" "$(APP_AUTHOR)" "$(APP_VERSION)" $@

$(TARGET).nro: $(TARGET).elf $(TARGET).nacp $(APP_ICON)
	$(TOOLS)/elf2nro $< $@ --nacp=$(TARGET).nacp --icon=$(APP_ICON)

clean:
	rm -rf $(BUILD) $(TARGET).elf $(TARGET).nro $(TARGET).nacp

# Last, and with a leading dash: on the first build there are no .d files yet and that is not an
# error. They live under $(BUILD), so clean already takes them with it.
-include $(DFILES)

# Runs the binary under the emulator and shows what it reported. EMULATOR points at the build
# being tested, which is the whole point: the same .nro goes to the console unchanged.
EMULATOR ?= $(HOME)/WorkDir/accord/bin/eden-cli-e8d142f2b6

# The emulator keeps its settings, its memory card and its caches under the XDG directories, and
# a frontend saves its settings on the way out. Pointed at a tree inside the build, the report
# lands somewhere this makefile knows and nothing of the person's own emulator setup is read or
# rewritten; run.py gives each emulator binary a settings folder of its own under it, so a build
# starts from its own defaults, never from what another build wrote.
XDG     := $(CURDIR)/$(BUILD)/xdg

# What goes into the mode file first. Quick, because the default with no file is the detailed
# screen, which is for a person; a run from here is a script's. MODE= runs with no file at all,
# which shows the screen and then leaves by itself ten seconds after nobody pressed anything.
MODE ?= quick

# How many times the emulator is started again after a launch ends with no summary, and how long
# each launch has. Every relaunch goes on with the run after the case the last one ended inside.
RELAUNCHES ?= 16
TIMEOUT ?= 60

# How many times the whole run is made, for the times: one run is one sample of the emulator's
# process, so past 1 each round's report is kept under rounds/ in the run's folder and every timed
# case's median and spread over them printed and written there (docs/TimePerCase.md).
ROUNDS ?= 1

# The machine the mode file names for the ban list (docs/Crashes.md), <name>[@<version>]: empty,
# run.py takes it from the emulator's name, and an eden's version from its --version.
MACHINE ?=

# tools/run.py does the running: everything the previous run left is removed first (the journal
# stays, for the program to read), the mode file written, the emulator started with the XDG
# override and started again after a crash, the crash list kept per emulator binary under
# $(XDG)/crash-lists, and the report checked for its summary. It says what happened to each
# launch and exits non-zero when the report never got one.
run: $(TARGET).nro
	@python3 tools/run.py --who "make run" --emulator "$(EMULATOR)" \
	  --nro "$(CURDIR)/$(TARGET).nro" --xdg "$(XDG)" --mode "$(MODE)" --machine "$(MACHINE)" \
	  --relaunches $(RELAUNCHES) --timeout $(TIMEOUT) --rounds $(ROUNDS)

# The graphics family once under the Khronos validation layer with synchronisation validation,
# and the table of what it said, message id by message id, with the case each came before
# (tools/validate.py). The log lands in build/validate.log.
validate: $(TARGET).nro
	@[ -x "$(EMULATOR)" ] || { echo "make validate: no executable emulator at $(EMULATOR)" >&2; exit 1; }
	python3 tools/validate.py run $(EMULATOR) $(CURDIR)/$(BUILD)/validate.log
.PHONY: validate

# The cover from Wimsy as Amberlith, 256 by 256 baseline JPEG as the loader wants it, at 48 by 48
# as the 3DS's launcher wants it, at 32 by 32 in 16 colours as a DS menu wants it, at 176 by 176 on
# the 320 by 176 of a PS3 title's ICON0.PNG, and the picture of her the start screen draws. Only
# when the drawing changes: the cover, the JPEG, the PNGs, the BMP and the picture's source are
# committed so a build needs none of the tools.
icon: static/wimsy-amberlith.svg tools/cover.py
	python3 tools/cover.py
	@mkdir -p $(BUILD)
	rsvg-convert -w 256 -h 256 static/icon.svg -o $(BUILD)/icon.png
	magick $(BUILD)/icon.png -background '#1b1b1f' -alpha remove -alpha off -interlace none -sampling-factor 1x1 -quality 92 icon.jpg
	rsvg-convert -w 48 -h 48 static/icon.svg -o $(BUILD)/icon-3ds.png
	magick $(BUILD)/icon-3ds.png -background '#1b1b1f' -alpha remove -alpha off -strip 3ds/icon.png
	rsvg-convert -w 32 -h 32 static/icon.svg -o $(BUILD)/icon-nds.png
	magick $(BUILD)/icon-nds.png -background '#1b1b1f' -alpha remove -alpha off -colors 16 -type Palette -compress none BMP3:nds/icon.bmp
	rsvg-convert -w 176 -h 176 static/icon.svg -o $(BUILD)/icon-ps3.png
	magick $(BUILD)/icon-ps3.png -background '#1b1b1f' -gravity center -extent 320x176 -alpha remove -alpha off -strip ps3/ICON0.PNG
	rsvg-convert -w 128 -h 128 static/icon.svg -o $(BUILD)/icon-vita.png
	magick $(BUILD)/icon-vita.png -background '#1b1b1f' -alpha remove -alpha off -colors 256 -strip PNG8:vita/icon0.png
	rsvg-convert -w 240 -h 240 static/icon.svg -o $(BUILD)/icon-vita-bg.png
	magick $(BUILD)/icon-vita-bg.png -background '#1b1b1f' -gravity center -extent 840x500 -alpha remove -alpha off -colors 256 -strip PNG8:vita/livearea/bg.png
	rsvg-convert -w 150 -h 150 static/icon.svg -o $(BUILD)/icon-vita-startup.png
	magick $(BUILD)/icon-vita-startup.png -background '#1b1b1f' -gravity center -extent 280x158 -alpha remove -alpha off -colors 256 -strip PNG8:vita/livearea/startup.png
	rsvg-convert -w 512 -h 512 static/icon.svg -o $(BUILD)/icon-ps4.png
	magick $(BUILD)/icon-ps4.png -background '#1b1b1f' -alpha remove -alpha off -strip ps4/icon0.png
	rsvg-convert -w 48 -h 48 static/icon.svg -o $(BUILD)/icon-gc.png
	magick $(BUILD)/icon-gc.png -background '#1b1b1f' -gravity center -extent 128x48 -alpha remove -alpha off -strip gc/icon.png
	for pair in mdpi:48 hdpi:72 xhdpi:96 xxhdpi:144 xxxhdpi:192; do \
		dpi=$${pair%%:*}; sz=$${pair##*:}; \
		mkdir -p android/src/main/res/mipmap-$$dpi; \
		rsvg-convert -w $$sz -h $$sz static/icon.svg -o $(BUILD)/icon-and-$$sz.png; \
		magick $(BUILD)/icon-and-$$sz.png -background '#1b1b1f' -alpha remove -alpha off -strip android/src/main/res/mipmap-$$dpi/ic_launcher.png; \
	done
	mkdir -p android/src/main/res/drawable-nodpi
	rsvg-convert -w 288 -h 288 static/icon.svg -o $(BUILD)/icon-and-fg.png
	magick $(BUILD)/icon-and-fg.png -background none -gravity center -extent 432x432 -strip android/src/main/res/drawable-nodpi/ic_launcher_foreground.png
wimsy-picture: static/wimsy-amberlith.svg tools/wimsy-picture.py
	python3 tools/wimsy-picture.py
.PHONY: icon wimsy-picture
