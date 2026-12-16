// SPDX-FileCopyrightText: Copyright 2026 Amberlith contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "soccost.h"

#ifdef __cplusplus
extern "C" {
#endif

/// What a desktop's operating system gives desktop/frontend.c (docs/Linux.md): the one file a
/// desktop target adds beside it, desktop/linux.c for Linux; the engine's own side of platform.h
/// is the host build's, source/platform_host.c (a PC's log, sockets and clocks).

/// The folder a user's data goes in: $XDG_DATA_HOME, or ~/.local/share when it is not set. False,
/// with @p why naming the value given, when there is none to use; true with @p why non-empty when
/// a value given was refused and the one in use is named there.
bool DesktopDataHome(char *out, size_t out_size, char *why, size_t why_size);

/// Makes @p path and every folder above it that is missing. False, with @p why, when one cannot be.
bool DesktopMakeFolders(const char *path, char *why, size_t why_size);

/// The threads the machine runs at once for the program, for the cases that spread their work.
uint32_t DesktopCores(void);

/// One note naming the machine: the system and its release, the processor, the C library.
void DesktopNoteMachine(void);

/// The machine as the cost probes see it (soccost.h).
const SocCostPlatform *DesktopCostPlatform(void);

#ifdef __cplusplus
}
#endif
