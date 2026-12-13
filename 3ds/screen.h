// SPDX-FileCopyrightText: Copyright 2026 Amberlith contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "screens.h"

/// The 3DS's top screen (400x240 Simple tier) and pad/touch backend for source/screens.c.
const ScreenBackend *CtrScreen(void);

/// Frees the 3DS screen's scratch buffer once the screens are done.
void CtrScreenDown(void);
