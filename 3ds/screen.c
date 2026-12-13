// SPDX-FileCopyrightText: Copyright 2026 Amberlith contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// The 3DS's display, pad and touch backend (3ds/screen.h) for the unified Simple-tier UI
// (400x240 on the top screen, touch read from the 320x240 bottom screen).

#include "screen.h"

#include <3ds.h>
#include <stdlib.h>

#define CTR_WIDTH 400u
#define CTR_HEIGHT 240u

static struct {
    bool up;
    uint8_t *composed;
} g_ctr_screen;

static bool Open(void) {
    if (g_ctr_screen.up) {
        return true;
    }
    g_ctr_screen.composed = calloc(1u, (size_t)CTR_WIDTH * CTR_HEIGHT * 4u);
    if (g_ctr_screen.composed == nullptr) {
        return false;
    }
    g_ctr_screen.up = true;
    return true;
}

static bool IsOpen(void) {
    return g_ctr_screen.up;
}

static bool FrameBegin(UiFrame *frame) {
    if (!g_ctr_screen.up || g_ctr_screen.composed == nullptr) {
        return false;
    }
    frame->pixels = g_ctr_screen.composed;
    frame->width = CTR_WIDTH;
    frame->height = CTR_HEIGHT;
    frame->pitch = CTR_WIDTH * 4u;
    return true;
}

static void FrameEnd(void) {
    if (!g_ctr_screen.up || g_ctr_screen.composed == nullptr) {
        return;
    }
    u8 *const fb = gfxGetFramebuffer(GFX_TOP, GFX_LEFT, nullptr, nullptr);
    if (fb != nullptr) {
        // The 3DS top framebuffer is column-major BGR24 rotated 90 degrees counter-clockwise.
        for (uint32_t y = 0; y < CTR_HEIGHT; ++y) {
            const uint8_t *const src = g_ctr_screen.composed + (size_t)y * CTR_WIDTH * 4u;
            const uint32_t row = CTR_HEIGHT - 1u - y;
            for (uint32_t x = 0; x < CTR_WIDTH; ++x) {
                const size_t dst = ((size_t)x * CTR_HEIGHT + row) * 3u;
                fb[dst + 0u] = src[x * 4u + 2u];
                fb[dst + 1u] = src[x * 4u + 1u];
                fb[dst + 2u] = src[x * 4u + 0u];
            }
        }
    }
    gfxFlushBuffers();
    gfxSwapBuffers();
    gspWaitForVBlank();
}

static uint32_t MapKeys(u32 keys) {
    uint32_t out = 0u;
    out |= (keys & KEY_A) != 0u ? SCREEN_PAD_A : 0u;
    out |= (keys & KEY_B) != 0u ? SCREEN_PAD_B : 0u;
    out |= (keys & KEY_X) != 0u ? SCREEN_PAD_X : 0u;
    out |= (keys & KEY_Y) != 0u ? SCREEN_PAD_Y : 0u;
    out |= (keys & KEY_START) != 0u ? SCREEN_PAD_PLUS : 0u;
    out |= (keys & KEY_SELECT) != 0u ? SCREEN_PAD_MINUS : 0u;
    out |= (keys & KEY_UP) != 0u ? SCREEN_PAD_UP : 0u;
    out |= (keys & KEY_DOWN) != 0u ? SCREEN_PAD_DOWN : 0u;
    out |= (keys & KEY_LEFT) != 0u ? SCREEN_PAD_LEFT : 0u;
    out |= (keys & KEY_RIGHT) != 0u ? SCREEN_PAD_RIGHT : 0u;
    out |= (keys & KEY_L) != 0u ? SCREEN_PAD_L : 0u;
    out |= (keys & KEY_R) != 0u ? SCREEN_PAD_R : 0u;
    return out;
}

static void PadBegin(void) {
    hidScanInput();
}

static void Pad(uint32_t *held, uint32_t *down) {
    hidScanInput();
    *held = MapKeys(hidKeysHeld());
    *down = MapKeys(hidKeysDown());
}

static void Touch(uint32_t *count, uint32_t *x, uint32_t *y) {
    if ((hidKeysHeld() & KEY_TOUCH) != 0u) {
        touchPosition tp = { 0 };
        hidTouchRead(&tp);
        *count = 1u;
        *x = ((uint32_t)tp.px * CTR_WIDTH) / 320u;
        *y = tp.py;
    } else {
        *count = 0u;
        *x = 0u;
        *y = 0u;
    }
}

static uint64_t Now(void) {
    return (uint64_t)osGetTime() * 1000000ull;
}

static void Sleep(uint64_t nanoseconds) {
    svcSleepThread((s64)nanoseconds);
}

static bool Alive(void) {
    return aptMainLoop();
}

static const ScreenBackend BACKEND = {
    .width = CTR_WIDTH,
    .height = CTR_HEIGHT,
    .open = Open,
    .is_open = IsOpen,
    .frame_begin = FrameBegin,
    .frame_end = FrameEnd,
    .pad_begin = PadBegin,
    .pad = Pad,
    .touch = Touch,
    .now_ns = Now,
    .sleep_ns = Sleep,
    .alive = Alive,
    .no_browser = true,
};

const ScreenBackend *CtrScreen(void) {
    return &BACKEND;
}

void CtrScreenDown(void) {
    free(g_ctr_screen.composed);
    g_ctr_screen.composed = nullptr;
    g_ctr_screen.up = false;
}
