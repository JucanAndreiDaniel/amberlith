// SPDX-FileCopyrightText: Copyright 2026 Amberlith contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// The DS's display, pad and touch backend (nds/screen.h) for the unified Simple-tier UI:
// renders directly into hardware MODE_FB0 VRAM_A (256x192 BGR555) with zero heap allocation,
// leaving the sub screen's consoleDemoInit() untouched.

#define _POSIX_C_SOURCE 200809L

#include "screen.h"

#include <nds.h>
#include <time.h>

#define NDS_WIDTH 256u
#define NDS_HEIGHT 192u

static struct {
    bool up;
} g_nds_screen;

static bool Open(void) {
    if (g_nds_screen.up) {
        return true;
    }
    videoSetMode(MODE_FB0);
    vramSetBankA(VRAM_A_LCD);
    g_nds_screen.up = true;
    return true;
}

static bool IsOpen(void) {
    return g_nds_screen.up;
}

static bool FrameBegin(UiFrame *frame) {
    if (!g_nds_screen.up) {
        return false;
    }
    UiSetPixelFormat(UI_PIXEL_BGR555);
    frame->pixels = (uint8_t *)(void *)VRAM_A;
    frame->width = NDS_WIDTH;
    frame->height = NDS_HEIGHT;
    frame->pitch = NDS_WIDTH * 2u;
    return true;
}

static void FrameEnd(void) {
    UiSetPixelFormat(UI_PIXEL_RGBA8);
    swiWaitForVBlank();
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
    scanKeys();
}

static void Pad(uint32_t *held, uint32_t *down) {
    scanKeys();
    *held = MapKeys(keysHeld());
    *down = MapKeys(keysDown());
}

static void Touch(uint32_t *count, uint32_t *x, uint32_t *y) {
    if ((keysHeld() & KEY_TOUCH) != 0u) {
        touchPosition tp = { 0 };
        touchRead(&tp);
        *count = 1u;
        *x = tp.px;
        *y = tp.py;
    } else {
        *count = 0u;
        *x = 0u;
        *y = 0u;
    }
}

static uint64_t Now(void) {
    struct timespec now = { 0 };
    (void)clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000000000ull + (uint64_t)now.tv_nsec;
}

static void Sleep([[maybe_unused]] uint64_t nanoseconds) {
    swiWaitForVBlank();
}

static const ScreenBackend BACKEND = {
    .width = NDS_WIDTH,
    .height = NDS_HEIGHT,
    .open = Open,
    .is_open = IsOpen,
    .frame_begin = FrameBegin,
    .frame_end = FrameEnd,
    .pad_begin = PadBegin,
    .pad = Pad,
    .touch = Touch,
    .now_ns = Now,
    .sleep_ns = Sleep,
    .no_browser = true,
};

const ScreenBackend *NdsScreen(void) {
    return &BACKEND;
}

void NdsScreenDown(void) {
    UiSetPixelFormat(UI_PIXEL_RGBA8);
    g_nds_screen.up = false;
}
