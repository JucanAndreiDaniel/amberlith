// SPDX-FileCopyrightText: Copyright 2026 Amberlith contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "screens.h"

/// The DS's main screen (256x192 Simple tier, zero-RAM direct BGR555 VRAM) and pad/touch backend.
const ScreenBackend *NdsScreen(void);

/// Restores pixel format state once the DS screens finish.
void NdsScreenDown(void);
