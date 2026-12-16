# SPDX-FileCopyrightText: Copyright 2026 Amberlith contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The desktop frontend for Linux on x86-64 (docs/Frontends.md, docs/Linux.md): the judge, the libc
# family and the clocks, as every frontend compiles them (source/portable.txt), the cost probes
# Android shares (source/soccost.c), desktop/'s frontend and its Linux side, and the host build's
# side of platform.h (source/platform_host.c), into one program that runs on any glibc from
# GLIBC on, with no install: the Vulkan loader is opened at run time, and nothing else is linked
# but the C library.
#   make -f linux.mk             with zig on the PATH (or ZIG=), which links against GLIBC's
#                                symbols; the Vulkan headers from VULKAN_INCLUDE (/usr/include)
#   make -f linux.mk check       the program asks no glibc symbol newer than GLIBC
#   make -f linux.mk CC=cc GLIBC=  this machine's compiler and C library, for this machine alone

BUILD   := build-linux
TARGET  := $(BUILD)/amberlith
# The oldest glibc the program runs on: Ubuntu 20.04's and Debian 11's
GLIBC   ?= 2.31
ZIG     ?= zig
# x86-64-v2 at most, which every x86-64 machine since 2009 runs (SSE4.2, POPCNT): zig names the
# level x86_64_v2, GCC and Clang x86-64-v2
ifeq ($(origin CC),default)
CC      := $(ZIG) cc -target x86_64-linux-gnu.$(GLIBC)
ARCH    := -march=x86_64_v2
else
ARCH    := -march=x86-64-v2
endif
VULKAN_INCLUDE ?= /usr/include

# The version and the build as the console's Makefile names them (docs/Versions.md)
APP_VERSION := $(strip $(shell cat VERSION))
APP_BUILD   := $(strip $(shell git describe --tags --match 'v[0-9]*' --always --dirty 2>/dev/null || echo unknown))
APP_HASH    := $(strip $(shell git describe --always --dirty --abbrev=7 --exclude='*' 2>/dev/null || echo unknown))

SOURCES := $(shell grep -v '^\#' source/portable.txt) source/platform_host.c source/soccost.c \
           desktop/frontend.c desktop/linux.c
OBJECTS := $(patsubst %.c,$(BUILD)/%.o,$(SOURCES))
# The engine's flags as host.mk gives them, C11 and every warning an error. Vulkan's headers alone
# from VULKAN_INCLUDE, through a folder of their own, so no other header of this machine's C
# library is read
CFLAGS  := -std=c11 -O2 $(ARCH) -Wall -Wextra -Werror -Wno-unused-parameter -MMD -MP \
           -Isource -Idesktop -isystem $(BUILD)/vulkan-include \
           -DAMBERLITH_VERSION='"$(APP_VERSION)"' -DAMBERLITH_BUILD='"$(APP_BUILD)"' \
           -DAMBERLITH_HASH='"$(APP_HASH)"'
LDLIBS  := -lm -lpthread -ldl

.PHONY: all check clean
all: $(TARGET)
# A recipe that fails leaves no target behind
.DELETE_ON_ERROR:

$(BUILD)/vulkan-include/vulkan/vulkan.h:
	@test -f $(VULKAN_INCLUDE)/vulkan/vulkan.h || { echo "no $(VULKAN_INCLUDE)/vulkan/vulkan.h: set VULKAN_INCLUDE to the Vulkan headers' folder"; exit 1; }
	@mkdir -p $(BUILD)/vulkan-include
	ln -sfn $(abspath $(VULKAN_INCLUDE))/vulkan $(BUILD)/vulkan-include/vulkan
	if [ -d $(VULKAN_INCLUDE)/vk_video ]; then ln -sfn $(abspath $(VULKAN_INCLUDE))/vk_video $(BUILD)/vulkan-include/vk_video; fi

# An object again when this file changes its flags
$(BUILD)/%.o: %.c linux.mk | $(BUILD)/vulkan-include/vulkan/vulkan.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

# The fluid demo's reference rounds each multiply apart from its add, as every frontend builds it
$(BUILD)/source/demo_fluidref.o: CFLAGS += -ffp-contract=off

$(TARGET): $(OBJECTS)
	$(CC) $(CFLAGS) $^ $(LDLIBS) -o $@

# Every versioned glibc symbol the program binds is GLIBC's or older, so a system with that glibc
# runs it
check: $(TARGET)
	@newest=$$(objdump -T $< | grep -o 'GLIBC_[0-9][0-9.]*' | sed 's/GLIBC_//' | sort -uV | tail -n 1); \
	if [ -z "$(GLIBC)" ]; then echo "$<: glibc $$newest at most (no floor asked)"; exit 0; fi; \
	top=$$(printf '%s\n%s\n' "$$newest" "$(GLIBC)" | sort -V | tail -n 1); \
	if [ "$$top" != "$(GLIBC)" ]; then echo "$<: binds glibc $$newest, newer than GLIBC=$(GLIBC)"; exit 1; fi; \
	echo "$<: glibc $$newest at most, GLIBC=$(GLIBC)"

clean:
	rm -rf $(BUILD)

-include $(OBJECTS:.o=.d)
