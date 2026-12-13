// SPDX-FileCopyrightText: Copyright 2026 Amberlith contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "screens.h"

/// The PS3's display and pad for the screens every frontend shares (source/screens.c): the RSX
/// scanning out a 1280 by 720 frame composed by the processor, centred on the mode the console's
/// video output is in, the first pad as the console's (Cross A, Circle B, Square X, Triangle Y,
/// Start plus, Select minus, L1 and R1 L and R, L2 and R2 ZL and ZR), and the keeper's thread
/// beside the run's on the PPU's other hardware thread. The display comes up the first time a
/// screen asks for it and stays up until Ps3ScreenDown.
const ScreenBackend *Ps3Screen(void);

/// Why the display did not come up, a sentence for the report; "" when it did or was not asked.
const char *Ps3ScreenWhy(void);

struct _gcmCtxData;

/// Brings the display up as the screens do, if it is not up yet: the RSX then counts its vertical
/// blanks (gcmGetVBlankCount) for the clocks family. False, with Ps3ScreenWhy, when it does not come
/// up; it is not asked again in the same launch.
bool Ps3ScreenUp(void);

/// The RSX command context, brought up once on demand (reusing the screens' context when the
/// display is already up, or initialising RSX alone for headless suites). Returns nullptr on failure.
struct _gcmCtxData *Ps3ScreenRsxContext(void);

/// The refresh of the mode the video output is in, one of PSL1GHT's VIDEO_REFRESH_* bits, asked of
/// videoGetState; nought when the state cannot be read.
uint16_t Ps3ScreenRefresh(void);

/// Takes the display down once the last screen is done, the console's own picture back. Safe when
/// it never came up.
void Ps3ScreenDown(void);
