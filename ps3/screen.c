// SPDX-FileCopyrightText: Copyright 2026 Amberlith contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// The PS3's display and pad (ps3/screen.h). The RSX is brought up the way PSL1GHT's own samples
// bring it up for a processor-drawn picture: rsxInit over a buffer of main memory, the video
// output configured in the mode it is already in, two display buffers in the RSX's memory, and a
// flip to each in turn. The PSL1GHT calls are its own, MIT licence.

#include "screen.h"

#include <io/pad.h>
#include <malloc.h>
#include <pthread.h>
#include <rsx/gcm_sys.h>
#include <rsx/rsx.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sysutil/sysutil.h>
#include <sysutil/video.h>
#include <time.h>
#include <unistd.h>

#include "report.h"

#define FRAME_WIDTH 1280u
#define FRAME_HEIGHT 720u
#define BUFFERS 2u
/// The RSX's command buffer and the main memory it is given, which holds it: a flip a frame is
/// all it carries.
#define COMMAND_BYTES 0x10000u
#define IO_BYTES (1024u * 1024u)
/// How long a flip is waited for, in looks of 200 microseconds: a second.
#define FLIP_LOOKS 5000u
/// The ports the pad library is asked for: the first is the one read.
#define PAD_PORTS 7u

static struct {
    bool tried;
    bool up;
    gcmContextData *context;
    void *io;
    uint32_t width;
    uint32_t height;
    uint32_t frame_width;
    uint32_t frame_height;
    ScreenBackend backend;
    uint32_t *buffers[BUFFERS];
    uint32_t next;
    bool flipped;
    bool flip_late_said;
    uint8_t *composed;
    bool pad_up;
    uint32_t held;
    uint32_t previous;
    bool exit_asked;
    pthread_mutex_t lock;
    pthread_t keeper;
    void (*keeper_main)(void);
    char why[200];
} g_ps3_screen = { .lock = PTHREAD_MUTEX_INITIALIZER };

/// What the system asks while a screen is up: the XMB's quit, which the screens end on.
static void SystemCalled(u64 status, [[maybe_unused]] u64 parameter, [[maybe_unused]] void *data) {
    if (status == SYSUTIL_EXIT_GAME) {
        g_ps3_screen.exit_asked = true;
    }
}

static bool Fail(const char *what, int answer) {
    snprintf(g_ps3_screen.why, sizeof(g_ps3_screen.why), "%s answered 0x%08x", what,
             (unsigned)answer);
    return false;
}

static bool Open(void) {
    if (g_ps3_screen.up) {
        return true;
    }
    // Once: a display that did not come up is not asked again in the same launch.
    if (g_ps3_screen.tried) {
        return false;
    }
    g_ps3_screen.tried = true;
    videoState state = {};
    int answer = videoGetState(0, 0, &state);
    if (answer != 0) {
        return Fail("videoGetState", answer);
    }
    if (state.state != 0) {
        snprintf(g_ps3_screen.why, sizeof(g_ps3_screen.why),
                 "the video output is not on: its state is %u", (unsigned)state.state);
        return false;
    }
    videoResolution resolution = {};
    answer = videoGetResolution(state.displayMode.resolution, &resolution);
    if (answer != 0) {
        return Fail("videoGetResolution", answer);
    }
    if (resolution.width < UI_SIMPLE_MIN_WIDTH || resolution.height < UI_SIMPLE_MIN_HEIGHT) {
        snprintf(g_ps3_screen.why, sizeof(g_ps3_screen.why),
                 "the video output is %ux%u, smaller than the screens' %ux%u",
                 (unsigned)resolution.width, (unsigned)resolution.height, UI_SIMPLE_MIN_WIDTH,
                 UI_SIMPLE_MIN_HEIGHT);
        return false;
    }
    g_ps3_screen.width = resolution.width;
    g_ps3_screen.height = resolution.height;
    const bool full = resolution.width >= FRAME_WIDTH && resolution.height >= FRAME_HEIGHT;
    g_ps3_screen.frame_width = full ? FRAME_WIDTH : resolution.width;
    g_ps3_screen.frame_height = full ? FRAME_HEIGHT : resolution.height;
    g_ps3_screen.backend.width = g_ps3_screen.frame_width;
    g_ps3_screen.backend.height = g_ps3_screen.frame_height;
    if (g_ps3_screen.io == nullptr) {
        g_ps3_screen.io = memalign(1024u * 1024u, IO_BYTES);
    }
    const size_t composed_bytes =
        (size_t)g_ps3_screen.frame_width * g_ps3_screen.frame_height * 4u;
    g_ps3_screen.composed = calloc(1, composed_bytes);
    if (g_ps3_screen.io == nullptr || g_ps3_screen.composed == nullptr) {
        snprintf(g_ps3_screen.why, sizeof(g_ps3_screen.why),
                 "no memory for the RSX's %u bytes or the frame's %zu", IO_BYTES, composed_bytes);
        return false;
    }
    if (g_ps3_screen.context == nullptr) {
        answer = rsxInit(&g_ps3_screen.context, COMMAND_BYTES, IO_BYTES, g_ps3_screen.io);
        if (answer != 0 || g_ps3_screen.context == nullptr) {
            return Fail("rsxInit", answer);
        }
    }
    videoConfiguration configuration = {};
    configuration.resolution = state.displayMode.resolution;
    configuration.format = VIDEO_BUFFER_FORMAT_XRGB;
    configuration.aspect = state.displayMode.aspect;
    configuration.pitch = g_ps3_screen.width * 4u;
    answer = videoConfigure(0, &configuration, nullptr, 0);
    if (answer != 0) {
        return Fail("videoConfigure", answer);
    }
    gcmSetFlipMode(GCM_FLIP_VSYNC);
    const uint32_t bytes = g_ps3_screen.width * g_ps3_screen.height * 4u;
    for (uint32_t i = 0; i < BUFFERS; ++i) {
        g_ps3_screen.buffers[i] = rsxMemalign(64, bytes);
        if (g_ps3_screen.buffers[i] == nullptr) {
            snprintf(g_ps3_screen.why, sizeof(g_ps3_screen.why),
                     "rsxMemalign gave no display buffer of %u bytes", bytes);
            return false;
        }
        // Black around the frame on a mode larger than it, drawn once: the frame never covers it.
        memset(g_ps3_screen.buffers[i], 0, bytes);
        u32 offset = 0;
        answer = rsxAddressToOffset(g_ps3_screen.buffers[i], &offset);
        if (answer != 0) {
            return Fail("rsxAddressToOffset", answer);
        }
        answer = gcmSetDisplayBuffer((u8)i, offset, g_ps3_screen.width * 4u,
                                     g_ps3_screen.width, g_ps3_screen.height);
        if (answer != 0) {
            return Fail("gcmSetDisplayBuffer", answer);
        }
    }
    gcmResetFlipStatus();
    (void)sysUtilRegisterCallback(0, SystemCalled, nullptr);
    g_ps3_screen.up = true;
    return true;
}

static bool IsOpen(void) {
    return g_ps3_screen.up;
}

bool Ps3ScreenUp(void) {
    return Open();
}

struct _gcmCtxData *Ps3ScreenRsxContext(void) {
    if (g_ps3_screen.context != nullptr) {
        return g_ps3_screen.context;
    }
    if (g_ps3_screen.io == nullptr) {
        g_ps3_screen.io = memalign(1024u * 1024u, IO_BYTES);
    }
    if (g_ps3_screen.io == nullptr) {
        snprintf(g_ps3_screen.why, sizeof(g_ps3_screen.why),
                 "no memory for the RSX's %u bytes", IO_BYTES);
        return nullptr;
    }
    const int answer = rsxInit(&g_ps3_screen.context, COMMAND_BYTES, IO_BYTES, g_ps3_screen.io);
    if (answer != 0 || g_ps3_screen.context == nullptr) {
        (void)Fail("rsxInit", answer);
        g_ps3_screen.context = nullptr;
        return nullptr;
    }
    return g_ps3_screen.context;
}

uint16_t Ps3ScreenRefresh(void) {
    videoState state = {};
    return videoGetState(0, 0, &state) == 0 ? state.displayMode.refreshRates : 0u;
}

static bool FrameBegin(UiFrame *frame) {
    if (!g_ps3_screen.up) {
        return false;
    }
    frame->pixels = g_ps3_screen.composed;
    frame->width = g_ps3_screen.frame_width;
    frame->height = g_ps3_screen.frame_height;
    frame->pitch = g_ps3_screen.frame_width * 4u;
    return true;
}

/// Waits for the flip asked before, so the buffer drawn next is off the screen: a second at most,
/// past which the frame is drawn all the same and the report says so once.
static void WaitFlip(void) {
    uint32_t looks = 0;
    while (gcmGetFlipStatus() != 0 && looks < FLIP_LOOKS) {
        usleep(200);
        ++looks;
    }
    if (looks == FLIP_LOOKS && !g_ps3_screen.flip_late_said) {
        g_ps3_screen.flip_late_said = true;
        ReportNote("ps3 screens: a flip was not done after a second; the next frame was drawn "
                   "over a buffer the display may still show");
    }
    gcmResetFlipStatus();
}

/// The composed frame, RGBA a byte a channel, into the display buffer off the screen as the
/// video output's XRGB words, centred, then flipped to.
static void FrameEnd(void) {
    if (!g_ps3_screen.up) {
        return;
    }
    if (g_ps3_screen.flipped) {
        WaitFlip();
    }
    uint32_t *const buffer = g_ps3_screen.buffers[g_ps3_screen.next];
    const uint32_t fw = g_ps3_screen.frame_width;
    const uint32_t fh = g_ps3_screen.frame_height;
    const uint32_t left = (g_ps3_screen.width - fw) / 2u;
    const uint32_t top = (g_ps3_screen.height - fh) / 2u;
    // The PPU reads the four bytes R, G, B, A as the word 0xRRGGBBAA, which shifted down a byte
    // is the output's 0x00RRGGBB: a load, a shift and a store a pixel.
    static_assert(__BYTE_ORDER__ == __ORDER_BIG_ENDIAN__, "the PPU is big-endian");
    for (uint32_t y = 0; y < fh; ++y) {
        const uint8_t *from = g_ps3_screen.composed + (size_t)y * fw * 4u;
        uint32_t *const row = buffer + (size_t)(top + y) * g_ps3_screen.width + left;
        for (uint32_t x = 0; x < fw; ++x, from += 4) {
            uint32_t rgba = 0;
            memcpy(&rgba, from, sizeof(rgba));
            row[x] = rgba >> 8;
        }
    }
    gcmSetFlip(g_ps3_screen.context, (u8)g_ps3_screen.next);
    rsxFlushBuffer(g_ps3_screen.context);
    gcmSetWaitFlip(g_ps3_screen.context);
    g_ps3_screen.next ^= 1u;
    g_ps3_screen.flipped = true;
}

/// The first pad's buttons as the screens name them.
static uint32_t ButtonsOf(const padData *data) {
    uint32_t held = 0u;
    held |= data->BTN_CROSS ? SCREEN_PAD_A : 0u;
    held |= data->BTN_CIRCLE ? SCREEN_PAD_B : 0u;
    held |= data->BTN_SQUARE ? SCREEN_PAD_X : 0u;
    held |= data->BTN_TRIANGLE ? SCREEN_PAD_Y : 0u;
    held |= data->BTN_START ? SCREEN_PAD_PLUS : 0u;
    held |= data->BTN_SELECT ? SCREEN_PAD_MINUS : 0u;
    held |= data->BTN_UP ? SCREEN_PAD_UP : 0u;
    held |= data->BTN_DOWN ? SCREEN_PAD_DOWN : 0u;
    held |= data->BTN_LEFT ? SCREEN_PAD_LEFT : 0u;
    held |= data->BTN_RIGHT ? SCREEN_PAD_RIGHT : 0u;
    held |= data->BTN_L1 ? SCREEN_PAD_L : 0u;
    held |= data->BTN_R1 ? SCREEN_PAD_R : 0u;
    held |= data->BTN_L2 ? SCREEN_PAD_ZL : 0u;
    held |= data->BTN_R2 ? SCREEN_PAD_ZR : 0u;
    return held;
}

static void PadBegin(void) {
    if (!g_ps3_screen.pad_up) {
        g_ps3_screen.pad_up = ioPadInit(PAD_PORTS) == 0;
    }
    // As the console's pad starts over: a button already held reads as pressed once, which the
    // screens' settling frames keep from counting.
    g_ps3_screen.previous = 0u;
}

static void Pad(uint32_t *held, uint32_t *down) {
    (void)sysUtilCheckCallback();
    if (g_ps3_screen.pad_up) {
        // The newer of lv2's two infos: bit 0 of a port's status is its pad connected.
        padInfo2 info = {};
        if (ioPadGetInfo2(&info) == 0 && (info.port_status[0] & 1u) != 0u) {
            padData data = {};
            // Filled only when something changed since the last look; else the buttons stand.
            if (ioPadGetData(0, &data) == 0 && data.len > 0) {
                g_ps3_screen.held = ButtonsOf(&data);
            }
        } else {
            g_ps3_screen.held = 0u;
        }
    }
    *held = g_ps3_screen.held;
    *down = g_ps3_screen.held & ~g_ps3_screen.previous;
    g_ps3_screen.previous = g_ps3_screen.held;
}

static uint64_t Now(void) {
    struct timespec now = {};
    (void)clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000000000ull + (uint64_t)now.tv_nsec;
}

static void Sleep(uint64_t nanoseconds) {
    const struct timespec wait = { (time_t)(nanoseconds / 1000000000ull),
                                   (long)(nanoseconds % 1000000000ull) };
    (void)nanosleep(&wait, nullptr);
}

static bool Alive(void) {
    (void)sysUtilCheckCallback();
    return !g_ps3_screen.exit_asked;
}

static void Lock(void) {
    (void)pthread_mutex_lock(&g_ps3_screen.lock);
}

static void Unlock(void) {
    (void)pthread_mutex_unlock(&g_ps3_screen.lock);
}

static void *KeeperThread([[maybe_unused]] void *argument) {
    g_ps3_screen.keeper_main();
    return nullptr;
}

/// The keeper on a thread of its own, which lv2 runs on the PPU's other hardware thread while
/// the run's holds one.
static bool KeeperStart(void (*main)(void)) {
    g_ps3_screen.keeper_main = main;
    const int answer = pthread_create(&g_ps3_screen.keeper, nullptr, KeeperThread, nullptr);
    if (answer != 0) {
        ReportNote("running screen: the thread that draws it inside a long case did not start, "
                   "pthread_create answered %d: the screen is drawn between cases only, and a "
                   "long case leaves it still",
                   answer);
        return false;
    }
    return true;
}

static void KeeperJoin(void) {
    (void)pthread_join(g_ps3_screen.keeper, nullptr);
}

static const ScreenBackend BACKEND = {
    .width = FRAME_WIDTH,
    .height = FRAME_HEIGHT,
    .open = Open,
    .is_open = IsOpen,
    .frame_begin = FrameBegin,
    .frame_end = FrameEnd,
    .pad_begin = PadBegin,
    .pad = Pad,
    .now_ns = Now,
    .sleep_ns = Sleep,
    .alive = Alive,
    .lock = Lock,
    .unlock = Unlock,
    .keeper_start = KeeperStart,
    .keeper_join = KeeperJoin,
    .no_browser = true,
};

const ScreenBackend *Ps3Screen(void) {
    if (g_ps3_screen.backend.open == nullptr) {
        g_ps3_screen.backend = BACKEND;
    }
    return &g_ps3_screen.backend;
}

const char *Ps3ScreenWhy(void) {
    return g_ps3_screen.why;
}

void Ps3ScreenDown(void) {
    if (!g_ps3_screen.up) {
        // Headless RSX callers (e.g. cellcost) already drain their commands with a bounded
        // backend-label wait before freeing VRAM; avoid an unbounded rsxFinish spin without
        // videoConfigure on real consoles.
        g_ps3_screen.context = nullptr;
        return;
    }
    if (g_ps3_screen.flipped) {
        WaitFlip();
    }
    rsxFinish(g_ps3_screen.context, 1);
    for (uint32_t i = 0; i < BUFFERS; ++i) {
        rsxFree(g_ps3_screen.buffers[i]);
        g_ps3_screen.buffers[i] = nullptr;
    }
    (void)sysUtilUnregisterCallback(0);
    if (g_ps3_screen.pad_up) {
        (void)ioPadEnd();
        g_ps3_screen.pad_up = false;
    }
    free(g_ps3_screen.composed);
    g_ps3_screen.composed = nullptr;
    g_ps3_screen.up = false;
}
