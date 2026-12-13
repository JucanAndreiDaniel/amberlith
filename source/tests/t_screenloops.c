// SPDX-FileCopyrightText: Copyright 2026 Amberlith contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../check.h"
#include "../mode.h"
#include "../report.h"
#include "../screens.h"
#include "../ui.h"
#include "tests.h"

// The screens' loops (screens.c) on a display and a pad in memory, on a clock that moves only
// when a screen waits: each loop runs as on a machine that has a screen, with every frame it
// shows counted and hashed and every press scripted. Part of the support suite, since nothing
// here asks the hardware for anything, and every line is the none tier.

static const char *const SUITE = "support";

#define FRAME_WIDTH 1280u
#define FRAME_HEIGHT 720u
#define FRAME_BYTES ((size_t)FRAME_WIDTH * FRAME_HEIGHT * 4u)
#define SECOND 1000000000ull
#define FRAMES_KEPT 32u
/// The clock past which a screen's loop is taken for one that would never end: the backend says
/// the program is closing, the loop leaves, and the case fails instead of the run hanging.
#define RUNAWAY (120u * SECOND)

/// A press scripted on the clock: from @p at on, the pad holds @p held.
typedef struct {
    uint64_t at;
    uint32_t held;
} PadStep;

static struct {
    bool up;
    uint8_t *pixels;
    uint8_t *direct;
    uint64_t clock;
    uint32_t frames;
    uint64_t hash[FRAMES_KEPT];
    uint64_t shown_at[FRAMES_KEPT];
    const PadStep *script;
    size_t script_count;
    uint32_t previous;
    uint32_t pad_begins;
    bool padless;
} g_fake;

static uint64_t Hash(const uint8_t *bytes, size_t size) {
    uint64_t hash = 1469598103934665603ull;
    for (size_t i = 0; i < size; ++i) {
        hash = (hash ^ bytes[i]) * 1099511628211ull;
    }
    return hash;
}

static bool FakeOpen(void) {
    g_fake.up = true;
    return true;
}

static bool FakeIsOpen(void) {
    return g_fake.up;
}

static bool FakeBegin(UiFrame *frame) {
    frame->pixels = g_fake.pixels;
    frame->width = FRAME_WIDTH;
    frame->height = FRAME_HEIGHT;
    frame->pitch = FRAME_WIDTH * 4u;
    return true;
}

static void FakeEnd(void) {
    if (g_fake.frames < FRAMES_KEPT) {
        g_fake.hash[g_fake.frames] = Hash(g_fake.pixels, FRAME_BYTES);
        g_fake.shown_at[g_fake.frames] = g_fake.clock;
    }
    ++g_fake.frames;
}

static uint32_t HeldNow(void) {
    uint32_t held = 0u;
    for (size_t i = 0; i < g_fake.script_count; ++i) {
        if (g_fake.script[i].at <= g_fake.clock) {
            held = g_fake.script[i].held;
        }
    }
    return held;
}

static void FakePadBegin(void) {
    // As the console's pad starts over: a button already held reads as newly pressed once, and
    // the settling frames are what keep it from counting.
    g_fake.previous = 0u;
    ++g_fake.pad_begins;
}

static void FakePad(uint32_t *held, uint32_t *down) {
    const uint32_t now = HeldNow();
    *held = now;
    *down = now & ~g_fake.previous;
    g_fake.previous = now;
}

static uint64_t FakeNow(void) {
    return g_fake.clock;
}

static void FakeSleep(uint64_t nanoseconds) {
    g_fake.clock += nanoseconds;
}

static bool FakeAlive(void) {
    return g_fake.clock < RUNAWAY;
}

static ScreenBackend Backend(bool padless) {
    ScreenBackend backend;
    memset(&backend, 0, sizeof(backend));
    backend.width = FRAME_WIDTH;
    backend.height = FRAME_HEIGHT;
    backend.open = FakeOpen;
    backend.is_open = FakeIsOpen;
    backend.frame_begin = FakeBegin;
    backend.frame_end = FakeEnd;
    backend.pad_begin = padless ? NULL : FakePadBegin;
    backend.pad = padless ? NULL : FakePad;
    backend.now_ns = FakeNow;
    backend.sleep_ns = FakeSleep;
    backend.alive = FakeAlive;
    return backend;
}

/// A fresh display, clock and script.
static void Reset(const PadStep *script, size_t count) {
    g_fake.up = false;
    g_fake.clock = 0u;
    g_fake.frames = 0u;
    g_fake.script = script;
    g_fake.script_count = count;
    g_fake.previous = 0u;
    g_fake.pad_begins = 0u;
    memset(g_fake.hash, 0, sizeof(g_fake.hash));
    memset(g_fake.shown_at, 0, sizeof(g_fake.shown_at));
}

static UiFrame Direct(void) {
    const UiFrame frame = { g_fake.direct, FRAME_WIDTH, FRAME_HEIGHT, FRAME_WIDTH * 4u };
    return frame;
}

static UiStartInfo StartInfo(bool padless) {
    UiStartInfo info;
    memset(&info, 0, sizeof(info));
    info.heading = "Amberlith 0.2.0 (test)";
    info.families_present = MODE_FAMILIES_PRESENT;
    info.padless = padless;
    return info;
}

static UiStartState StartOpening(void) {
    const RunMode mode = ModeFromText(NULL);
    return UiStartOpen(&mode, MODE_FAMILIES_PRESENT);
}

static void CheckStartLoop(void) {
    // No pad: the countdown alone, a frame each time its number changes, ten to one, and the run
    // begins at ten seconds. The first frame is the composer's own.
    const ScreenBackend padless = Backend(true);
    const UiStartInfo quiet_info = StartInfo(true);
    Reset(NULL, 0u);
    UiStartState chosen;
    const bool shown = ScreensStart(&padless, &quiet_info, StartOpening(), &chosen);
    UiFrame direct = Direct();
    UiComposeStart(&direct, &quiet_info, StartOpening(), 10u);
    const bool first_is_composed = g_fake.hash[0] == Hash(g_fake.direct, FRAME_BYTES);
    bool each_second = true;
    for (uint32_t i = 0; i < 10u && i < FRAMES_KEPT; ++i) {
        each_second = each_second && g_fake.shown_at[i] == (uint64_t)i * SECOND;
    }
    CHECK_TRUE(SUITE, "the start screen's loop with no pad draws its countdown and begins at ten "
                      "seconds",
               CHECK_NONE,
               shown && g_fake.frames == 10u && each_second && first_is_composed &&
                   g_fake.clock == 10u * SECOND && !chosen.begun,
               "shown %d, %u frames, one a second %d, the first the composer's %d, ended at %llu "
               "ns, begun by a press %d",
               (int)shown, (unsigned)g_fake.frames, (int)each_second, (int)first_is_composed,
               (unsigned long long)g_fake.clock, (int)chosen.begun);

    // With a pad: plus held from the start is the press that opened the program, which the
    // settling frames keep from counting, so the countdown runs out; plus pressed later begins
    // the run at once.
    const ScreenBackend with_pad = Backend(false);
    const UiStartInfo info = StartInfo(false);
    static const PadStep HELD_FROM_START[] = { { 0u, SCREEN_PAD_PLUS } };
    Reset(HELD_FROM_START, 1u);
    (void)ScreensStart(&with_pad, &info, StartOpening(), &chosen);
    const bool settled = !chosen.begun && g_fake.clock >= 10u * SECOND &&
                         g_fake.clock < 10u * SECOND + 2u * SCREEN_FRAME_NANOSECONDS;
    static const PadStep PRESSED[] = { { 0u, 0u }, { SECOND / 2u, SCREEN_PAD_PLUS } };
    Reset(PRESSED, 2u);
    (void)ScreensStart(&with_pad, &info, StartOpening(), &chosen);
    const uint64_t pressed_at = g_fake.clock;
    const bool began = chosen.begun && pressed_at >= SECOND / 2u &&
                       pressed_at < SECOND / 2u + 2u * SCREEN_FRAME_NANOSECONDS &&
                       g_fake.pad_begins == 1u;
    CHECK_TRUE(SUITE, "the start screen's loop takes plus as a press only once the pad settled",
               CHECK_NONE, settled && began,
               "plus held from the start began %d, the loop ended at %llu ns; plus at 0.5 s "
               "began %d at %llu ns, the pad begun %u times",
               (int)!settled, (unsigned long long)g_fake.clock, (int)chosen.begun,
               (unsigned long long)pressed_at, (unsigned)g_fake.pad_begins);
}

static void CheckNoBrowser(void) {
    // A program with no browser (the PS3): R chooses nothing and the start screen stays, kept by
    // the press as any press keeps it, until plus begins the run; its head has no tabs and its
    // foot no L/R key.
    const ScreenBackend with_pad = Backend(false);
    UiStartInfo info = StartInfo(false);
    info.no_browser = true;
    static const PadStep R_PRESSED[] = { { 0u, 0u },
                                         { SECOND / 2u, SCREEN_PAD_R },
                                         { SECOND, 0u },
                                         { 12u * SECOND, SCREEN_PAD_PLUS } };
    Reset(R_PRESSED, 4u);
    UiStartState chosen;
    (void)ScreensStart(&with_pad, &info, StartOpening(), &chosen);
    const bool stayed = chosen.tab_asked == 0u && chosen.begun && g_fake.clock >= 12u * SECOND &&
                        g_fake.clock < 12u * SECOND + 2u * SCREEN_FRAME_NANOSECONDS;
    const uint64_t without_tabs = g_fake.hash[0];
    const UiStartInfo tabbed = StartInfo(false);
    UiFrame direct = Direct();
    UiComposeStart(&direct, &tabbed, StartOpening(), 10u);
    const bool drawn_apart = without_tabs != Hash(g_fake.direct, FRAME_BYTES);
    UiKey keys[UI_FOOT_KEYS];
    const uint32_t with = UiStartKeys(keys, true);
    const uint32_t without = UiStartKeys(keys, false);
    // Its running screen says a cancel leads to the results: a foot of its own.
    UiProgress progress;
    memset(&progress, 0, sizeof(progress));
    progress.heading = "Amberlith 0.2.0 (test)";
    progress.step = 1u;
    progress.steps = 3u;
    progress.step_name = "libc";
    UiComposeProgress(&direct, &progress);
    const uint64_t to_start = Hash(g_fake.direct, FRAME_BYTES);
    progress.no_browser = true;
    UiComposeProgress(&direct, &progress);
    const bool foot_apart = Hash(g_fake.direct, FRAME_BYTES) != to_start;
    CHECK_TRUE(SUITE, "with no browser the start screen offers no tabs, L or R chooses nothing, and "
                      "a cancel leads to the results",
               CHECK_NONE, stayed && drawn_apart && with == without + 1u && foot_apart,
               "R asked tab %u, plus at 12 s begun %d at %llu ns; drawn apart from the tabbed "
               "screen %d; "
               "keys %u with tabs, %u without; the running screen's foot apart %d",
               (unsigned)chosen.tab_asked, (int)chosen.begun, (unsigned long long)g_fake.clock,
               (int)drawn_apart, (unsigned)with, (unsigned)without, (int)foot_apart);
}

static void CheckResumeLoop(void) {
    UiResumeInfo info;
    memset(&info, 0, sizeof(info));
    info.heading = "Amberlith 0.2.0 (test)";
    info.where = "the run stopped in the cpu suite";
    info.folder = "runs/0000000";
    info.launch = 2u;
    info.steps = 9u;
    info.steps_done = 4u;
    info.passed = 120u;
    info.failed = 2u;
    const ScreenBackend with_pad = Backend(false);
    bool start_over = true;
    Reset(NULL, 0u);
    const bool shown = ScreensResume(&with_pad, &info, &start_over);
    const bool goes_on = shown && !start_over && g_fake.clock >= 10u * SECOND;
    UiFrame direct = Direct();
    UiComposeResume(&direct, &info, UiResumeOpen(), 10u);
    const bool first_is_composed = g_fake.hash[0] == Hash(g_fake.direct, FRAME_BYTES);
    // Down to the start over row, then A on it.
    static const PadStep OVER[] = { { 0u, 0u },
                                    { SECOND / 2u, SCREEN_PAD_DOWN },
                                    { SECOND, 0u },
                                    { 2u * SECOND, SCREEN_PAD_A } };
    Reset(OVER, 4u);
    (void)ScreensResume(&with_pad, &info, &start_over);
    const bool over = start_over && g_fake.clock < 3u * SECOND;
    CHECK_TRUE(SUITE, "the resume screen's loop goes on unattended and starts over on a choice",
               CHECK_NONE, goes_on && first_is_composed && over,
               "nothing pressed went on %d at %llu ns, the first frame the composer's %d; down "
               "then A started over %d",
               (int)goes_on, (unsigned long long)g_fake.clock, (int)first_is_composed, (int)over);
}

static void CheckProgressLoop(void) {
    // The running screen: a frame when a step begins, then at a case's start or end only once
    // UI_PROGRESS_NANOSECONDS have passed since the last; none while another screen holds the
    // display, and none after the end.
    // A running screen of its own: the program's, which this run may be showing, is left alone.
    const ScreenBackend with_pad = Backend(false);
    static ScreensRun run;
    Reset(NULL, 0u);
    const bool began =
        ScreensRunBegin(&run, &with_pad, "Amberlith 0.2.0 (test)", "runs/0000000", 3u, false, true);
    ScreensRunStep(&run, 1u, "libc", false);
    const uint32_t after_step = g_fake.frames;
    ScreensRunWatch(&run, "libc", "a case", true);
    ScreensRunWatch(&run, "libc", "a case", false);
    const uint32_t soon = g_fake.frames;
    g_fake.clock += UI_PROGRESS_NANOSECONDS;
    ScreensRunWatch(&run, "libc", "the next case", true);
    const uint32_t due = g_fake.frames;
    ScreensRunHeld(&run, true);
    g_fake.clock += UI_PROGRESS_NANOSECONDS;
    ScreensRunWatch(&run, "libc", "the next case", false);
    const uint32_t held = g_fake.frames;
    ScreensRunHeld(&run, false);

    // The keeper: in a step that is not timed it draws once the run's thread has drawn nothing
    // for UI_PROGRESS_STALE_NANOSECONDS; in a timed one it draws nothing, since a frame there
    // would land inside a timed interval.
    ScreensRunStep(&run, 2u, "system", false);
    const uint32_t before_keeper = g_fake.frames;
    g_fake.clock += UI_PROGRESS_LOOK_NANOSECONDS;
    (void)ScreensRunKeeperLook(&run);
    const uint32_t fresh = g_fake.frames;
    g_fake.clock += UI_PROGRESS_STALE_NANOSECONDS;
    (void)ScreensRunKeeperLook(&run);
    const uint32_t stale = g_fake.frames;
    ScreensRunStep(&run, 3u, "pace", true);
    const uint32_t timed_step = g_fake.frames;
    g_fake.clock += 10u * UI_PROGRESS_STALE_NANOSECONDS;
    (void)ScreensRunKeeperLook(&run);
    const uint32_t timed_keeper = g_fake.frames;
    ScreensRunEnd(&run);
    g_fake.clock += UI_PROGRESS_NANOSECONDS;
    ScreensRunWatch(&run, "pace", "a timed case", true);
    const bool stopped = !ScreensRunKeeperLook(&run) && g_fake.frames == timed_keeper;
    CHECK_TRUE(SUITE, "the running screen's loop draws at a step, at most every half second "
                      "between cases, and its keeper only in a step that is not timed",
               CHECK_NONE,
               began && after_step == 1u && soon == 1u && due == 2u && held == 2u &&
                   before_keeper == 3u && fresh == 3u && stale == 4u && timed_step == 5u &&
                   timed_keeper == 5u && stopped && g_fake.frames == 5u,
               "frames: after the step %u, right after two cases %u, half a second later %u, "
               "while held %u, at a new step %u, the keeper fresh %u and stale %u, a timed step "
               "%u, its keeper %u, after the end %u",
               (unsigned)after_step, (unsigned)soon, (unsigned)due, (unsigned)held,
               (unsigned)before_keeper, (unsigned)fresh, (unsigned)stale, (unsigned)timed_step,
               (unsigned)timed_keeper, (unsigned)g_fake.frames);
}

static void CheckResultsLoop(void) {
    static ReportRecord records[3];
    ReportRecordFill(&records[0], "libc", "printf prints", "none", REPORT_PASS, "", -1);
    ReportRecordFill(&records[1], "libc", "libm is within 1 ulp", "none", REPORT_FAIL,
                     "sin 24 ulp, cos 25 ulp", -1);
    ReportRecordFill(&records[2], "system", "threads join", "none", REPORT_PASS, "", -1);
    static UiRun run;
    UiRunIndex(&run, records, 3u, 3u);
    run.heading = "Amberlith 0.2.0 (test)";

    // No pad: the countdown alone, a frame a second, leaving at ten seconds.
    const ScreenBackend padless = Backend(true);
    Reset(NULL, 0u);
    g_fake.up = true;
    const bool by_itself = ScreensResults(&padless, &run);
    const bool unattended = by_itself && g_fake.frames == 10u && g_fake.clock == 10u * SECOND;
    UiState opening = UiStart(&run);
    opening.padless = true;
    UiFrame direct = Direct();
    UiCompose(&direct, &run, opening, NULL);
    UiComposeCountdown(&direct, 10u, true);
    const bool first_is_composed = g_fake.hash[0] == Hash(g_fake.direct, FRAME_BYTES);

    // With a pad: A opens the failed group, minus leaves at once.
    const ScreenBackend with_pad = Backend(false);
    static const PadStep WALK[] = { { 0u, 0u },
                                    { SECOND / 2u, SCREEN_PAD_A },
                                    { SECOND, 0u },
                                    { 2u * SECOND, SCREEN_PAD_MINUS } };
    Reset(WALK, 4u);
    g_fake.up = true;
    const bool quit_by_itself = ScreensResults(&with_pad, &run);
    const bool walked = !quit_by_itself && g_fake.frames >= 2u && g_fake.hash[1] != g_fake.hash[0] &&
                        g_fake.clock >= 2u * SECOND &&
                        g_fake.clock < 2u * SECOND + 2u * SCREEN_FRAME_NANOSECONDS;
    CHECK_TRUE(SUITE, "the results' loop leaves at ten seconds unattended and walks with the pad",
               CHECK_NONE, unattended && first_is_composed && walked,
               "no pad: %u frames over %llu ns, the first the composer's %d; with a pad A "
               "redrew %d and minus left at %llu ns",
               (unsigned)g_fake.frames, (unsigned long long)g_fake.clock, (int)first_is_composed,
               (int)walked, (unsigned long long)g_fake.clock);
}

static void CheckShowImage(void) {
    // A two by two picture fills the frame's height, centred, by whole steps; the sides are the
    // background.
    static const uint8_t PIXELS[16] = { 255, 0, 0, 255, 0, 255, 0, 255,
                                        0, 0, 255, 255, 255, 255, 255, 255 };
    const ScreenBackend with_pad = Backend(false);
    Reset(NULL, 0u);
    const bool closed = !ScreensShowImage(&with_pad, PIXELS, 2u, 2u);
    g_fake.up = true;
    const bool shown = ScreensShowImage(&with_pad, PIXELS, 2u, 2u);
    const bool too_big = !ScreensShowImage(&with_pad, PIXELS, FRAME_WIDTH + 1u, 1u);
    // 360 a texel: the picture spans x 280 to 999 and the whole height.
    const uint8_t *const top_left = g_fake.pixels + (size_t)280u * 4u;
    const uint8_t *const bottom_right =
        g_fake.pixels + ((size_t)(FRAME_HEIGHT - 1u) * FRAME_WIDTH + 999u) * 4u;
    const uint8_t *const side = g_fake.pixels + (size_t)279u * 4u;
    const bool placed = top_left[0] == 255u && top_left[1] == 0u && bottom_right[2] == 255u &&
                        bottom_right[1] == 255u && side[0] == 0x0Fu && side[2] == 0x14u;
    CHECK_TRUE(SUITE, "a step's own frame is scaled by whole steps and centred on the screen",
               CHECK_NONE, closed && shown && too_big && placed && g_fake.frames == 1u,
               "refused with no display %d, shown %d, a frame too wide refused %d, placed %d, "
               "%u frames",
               (int)closed, (int)shown, (int)too_big, (int)placed, (unsigned)g_fake.frames);
}

#ifdef AMBERLITH_HOST
/// Every screen's first frame, pinned: a change to how any of them is composed changes its hash
/// here, on purpose, and the change says so. The host's alone, where these were taken.
static void CheckPinned(void) {
    const UiStartInfo info = StartInfo(false);
    UiFrame direct = Direct();
    UiComposeStart(&direct, &info, StartOpening(), 10u);
    const uint64_t start = Hash(g_fake.direct, FRAME_BYTES);
    const UiStartInfo quiet_info = StartInfo(true);
    UiComposeStart(&direct, &quiet_info, StartOpening(), 10u);
    const uint64_t start_padless = Hash(g_fake.direct, FRAME_BYTES);
    UiProgress progress;
    memset(&progress, 0, sizeof(progress));
    progress.heading = "Amberlith 0.2.0 (test)";
    progress.folder = "runs/0000000";
    progress.step = 2u;
    progress.steps = 5u;
    progress.step_name = "libc";
    progress.suite = "libc";
    progress.name = "printf prints";
    progress.case_number = 3u;
    progress.passed = 40u;
    progress.failed = 1u;
    progress.elapsed_ns = 75u * SECOND;
    UiComposeProgress(&direct, &progress);
    const uint64_t running = Hash(g_fake.direct, FRAME_BYTES);
    UiResumeInfo resume_info;
    memset(&resume_info, 0, sizeof(resume_info));
    resume_info.heading = "Amberlith 0.2.0 (test)";
    resume_info.where = "the run stopped in the cpu suite";
    resume_info.folder = "runs/0000000";
    resume_info.launch = 2u;
    resume_info.steps = 9u;
    resume_info.steps_done = 4u;
    resume_info.passed = 120u;
    resume_info.failed = 2u;
    UiComposeResume(&direct, &resume_info, UiResumeOpen(), 10u);
    const uint64_t resume = Hash(g_fake.direct, FRAME_BYTES);
    static ReportRecord records[2];
    ReportRecordFill(&records[0], "libc", "printf prints", "none", REPORT_PASS, "", -1);
    ReportRecordFill(&records[1], "libc", "libm is within 1 ulp", "none", REPORT_FAIL,
                     "sin 24 ulp, cos 25 ulp", -1);
    static UiRun run;
    UiRunIndex(&run, records, 2u, 2u);
    run.heading = "Amberlith 0.2.0 (test)";
    UiCompose(&direct, &run, UiStart(&run), NULL);
    UiComposeCountdown(&direct, 10u, false);
    const uint64_t results = Hash(g_fake.direct, FRAME_BYTES);
    static const uint64_t PINNED[5] = { 0xeac2384629ca1902ull, 0x8324b11d2d156190ull,
                                        0x23701cc5fb495f32ull, 0xe4de7418f34db0cfull,
                                        0x141a77f519d83390ull };
    const uint64_t got[5] = { start, start_padless, running, resume, results };
    const bool same = memcmp(got, PINNED, sizeof(got)) == 0;
    CHECK_TRUE(SUITE, "every screen's first frame is the one pinned", CHECK_NONE, same,
               "start %016llx, start with no pad %016llx, running %016llx, resume %016llx, "
               "results %016llx",
               (unsigned long long)start, (unsigned long long)start_padless,
               (unsigned long long)running, (unsigned long long)resume,
               (unsigned long long)results);
}
#endif

static void CheckSplashAndLauncherLoops(void) {
    const ScreenBackend with_pad = Backend(false);
    const UiSplashInfo splash = { "1.32.0", "test", "Switch", NULL };
    // Unattended bootsplash finishes at UI_SPLASH_NANOSECONDS.
    Reset(NULL, 0u);
    const bool splash_shown = ScreensSplash(&with_pad, &splash);
    const bool splash_timed = splash_shown && g_fake.frames >= 1u &&
                              g_fake.clock >= UI_SPLASH_NANOSECONDS;

    // Any press after settling skips the bootsplash immediately.
    static const PadStep SKIP_SPLASH[] = { { 0u, 0u }, { SECOND / 4u, SCREEN_PAD_A } };
    Reset(SKIP_SPLASH, 2u);
    const bool skipped = ScreensSplash(&with_pad, &splash) && g_fake.clock < SECOND;

    // Launch chooser: LEFT selects Measure Costs, A confirms immediately.
    const UiLaunchInfo linfo = { "Amberlith 1.32.0 (test)", "Switch", true, true, false };
    const RunMode empty = ModeFromText(NULL);
    static const PadStep PICK_COSTS[] = { { 0u, 0u },
                                          { SECOND / 2u, SCREEN_PAD_LEFT },
                                          { SECOND, 0u },
                                          { 3u * SECOND / 2u, SCREEN_PAD_A } };
    Reset(PICK_COSTS, 4u);
    UiLaunchState chosen;
    const bool launched =
        ScreensLauncher(&with_pad, &linfo, UiLauncherOpen(&empty, &linfo), &chosen);
    const bool picked_costs = launched && chosen.decided && chosen.chosen == UI_LAUNCH_COSTS &&
                              g_fake.frames >= 2u && g_fake.clock < 2u * SECOND;

    // Clean-room quiet notice draws one static frame when open, zero when closed.
    Reset(NULL, 0u);
    const bool closed_skip = !ScreensShowCostQuiet(&with_pad, "Amberlith 1.32.0", "Switch") &&
                             g_fake.frames == 0u;
    g_fake.up = true;
    const bool quiet_once = ScreensShowCostQuiet(&with_pad, "Amberlith 1.32.0", "Switch") &&
                            g_fake.frames == 1u;

    CHECK_TRUE(SUITE,
               "the bootsplash skips on input, the launcher picks Measure Costs, and the quiet "
               "notice draws one frame",
               CHECK_NONE, splash_timed && skipped && picked_costs && closed_skip && quiet_once,
               "splash timed %d skipped %d; launcher costs %d; quiet closed %d once %d",
               (int)splash_timed, (int)skipped, (int)picked_costs, (int)closed_skip,
               (int)quiet_once);
}

void RunSupportScreenLoops(void) {
    g_fake.pixels = (uint8_t *)calloc(1, FRAME_BYTES);
    g_fake.direct = (uint8_t *)calloc(1, FRAME_BYTES);
    if (g_fake.pixels == NULL || g_fake.direct == NULL) {
        char said[96];
        snprintf(said, sizeof(said), "no memory for two frames of %zu bytes", FRAME_BYTES);
        ReportSkip(SUITE, "the screens' loops have a display to draw into",
                   REPORT_REASON_UNAVAILABLE, said);
        free(g_fake.pixels);
        free(g_fake.direct);
        g_fake.pixels = NULL;
        g_fake.direct = NULL;
        return;
    }
    CheckStartLoop();
    CheckNoBrowser();
    CheckResumeLoop();
    CheckProgressLoop();
    CheckResultsLoop();
    CheckShowImage();
    CheckSplashAndLauncherLoops();
#ifdef AMBERLITH_HOST
    CheckPinned();
#endif
    free(g_fake.pixels);
    free(g_fake.direct);
    g_fake.pixels = NULL;
    g_fake.direct = NULL;
}
