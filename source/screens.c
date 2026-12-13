// SPDX-FileCopyrightText: Copyright 2026 Amberlith contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "screens.h"

#include <stdio.h>
#include <string.h>

#include "journal.h"
#include "perf.h"
#include "picture.h"
#include "report.h"

#define SECOND_NANOSECONDS 1000000000ull

/// The machine's buttons to a screen's, as a table each screen keeps.
typedef struct {
    uint32_t pad;
    uint32_t screen;
} ButtonMap;

static uint32_t MapButtons(const ButtonMap *map, size_t count, uint32_t pad) {
    uint32_t buttons = 0;
    for (size_t i = 0; i < count; ++i) {
        if ((pad & map[i].pad) != 0u) {
            buttons |= map[i].screen;
        }
    }
    return buttons;
}

uint32_t ScreenStartButtons(uint32_t pad) {
    // Up and down move the cursor, A takes the row under it, plus or minus begins from any row,
    // X turns the crash list's choice from any row, L and R the tabs. Y chooses nothing, and is
    // read only so an edge that holds it and X is known for a pad's whole mask.
    static const ButtonMap MAP[] = {
        { SCREEN_PAD_PLUS | SCREEN_PAD_MINUS, UI_START_BEGIN },
        { SCREEN_PAD_A, UI_START_SELECT },
        { SCREEN_PAD_Y, UI_START_Y },
        { SCREEN_PAD_X, UI_START_TOGGLE_RETRY },
        { SCREEN_PAD_UP, UI_START_UP },
        { SCREEN_PAD_DOWN, UI_START_DOWN },
        { SCREEN_PAD_L, UI_START_TAB_PREVIOUS },
        { SCREEN_PAD_R, UI_START_TAB_NEXT },
    };
    return MapButtons(MAP, sizeof(MAP) / sizeof(MAP[0]), pad);
}

uint32_t ScreenLauncherButtons(uint32_t pad) {
    static const ButtonMap MAP[] = {
        { SCREEN_PAD_UP, UI_LAUNCHER_UP },
        { SCREEN_PAD_DOWN, UI_LAUNCHER_DOWN },
        { SCREEN_PAD_LEFT, UI_LAUNCHER_LEFT },
        { SCREEN_PAD_RIGHT, UI_LAUNCHER_RIGHT },
        { SCREEN_PAD_A, UI_LAUNCHER_SELECT },
        { SCREEN_PAD_PLUS, UI_LAUNCHER_BEGIN },
    };
    return MapButtons(MAP, sizeof(MAP) / sizeof(MAP[0]), pad);
}

uint32_t ScreenResumeButtons(uint32_t pad) {
    static const ButtonMap MAP[] = {
        { SCREEN_PAD_UP, UI_RESUME_UP },
        { SCREEN_PAD_DOWN, UI_RESUME_DOWN },
        { SCREEN_PAD_A, UI_RESUME_CHOOSE },
    };
    return MapButtons(MAP, sizeof(MAP) / sizeof(MAP[0]), pad);
}

uint32_t ScreenResultButtons(uint32_t pad) {
    // The browser's results, without the browser: minus quits, A opens, B goes back, X cycles a
    // case's pictures, ZL and ZR jump between failures.
    static const ButtonMap MAP[] = {
        { SCREEN_PAD_MINUS, UI_BUTTON_QUIT },
        { SCREEN_PAD_B, UI_BUTTON_BACK },
        { SCREEN_PAD_A, UI_BUTTON_OPEN },
        { SCREEN_PAD_X, UI_BUTTON_CYCLE_VIEW },
        { SCREEN_PAD_ZR, UI_BUTTON_NEXT_FAILURE },
        { SCREEN_PAD_ZL, UI_BUTTON_PREVIOUS_FAILURE },
        { SCREEN_PAD_UP, UI_BUTTON_UP },
        { SCREEN_PAD_DOWN, UI_BUTTON_DOWN },
        { SCREEN_PAD_LEFT, UI_BUTTON_LEFT },
        { SCREEN_PAD_RIGHT, UI_BUTTON_RIGHT },
    };
    return MapButtons(MAP, sizeof(MAP) / sizeof(MAP[0]), pad);
}

void ScreensStartInfo(UiStartInfo *info, const char *heading, uint32_t present, bool nvn_named,
                      bool padless) {
    memset(info, 0, sizeof(*info));
    info->heading = heading;
    info->families_present = present;
    info->nvn_named = nvn_named;
    info->padless = padless;
    const CrashList *const listed = ReportCrashList();
    for (uint32_t i = 0; i < listed->count && info->listed_count < UI_START_LIST_MAX; ++i) {
        info->listed_suite[info->listed_count] = listed->entries[i].suite;
        info->listed_name[info->listed_count] = listed->entries[i].name;
        ++info->listed_count;
    }
}

void ScreensSaveMode(const char *mode_path, RunMode *mode) {
    if (!mode->saved_by_screen) {
        return;
    }
    static char text[MODE_FILE_MAX];
    const size_t length = ModeFormat(text, sizeof(text) - 1u, mode);
    text[length] = '\n';
    text[length + 1u] = '\0';
    if (!JournalWriteFile(mode_path, text)) {
        mode->saved_by_screen = false;
        ReportNote("mode file: %s could not be written, so what the start screen chose is this "
                   "run's only",
                   mode_path);
    }
}

void ScreensAskToGoOn(const ScreenBackend *backend, Runner *runner, const RunMode *mode,
                      const char *heading) {
    static UiResumeInfo info;
    memset(&info, 0, sizeof(info));
    static char where[JOURNAL_SUITE_MAX + JOURNAL_NAME_MAX + 96u];
    JournalDescribeStop(where, sizeof(where), &runner->plan, &runner->journal);
    info.heading = heading;
    info.where = where;
    info.folder = runner->run_directory;
    info.launch = runner->plan.launch;
    const uint32_t families = RunnerFamilies(runner, mode);
    const RunnerFrontend *const frontend = runner->frontend;
    for (size_t i = 0; i < frontend->step_count; ++i) {
        const RunnerStep *const step = &frontend->steps[i];
        if (step->family == 0u || (families & step->family) != 0u) {
            ++info.steps;
            info.steps_done += JournalStepDone(&runner->journal, step->name) ? 1u : 0u;
        }
    }
    info.passed = runner->plan.counts.counts[JOURNAL_PASSED];
    info.failed = runner->plan.counts.counts[JOURNAL_FAILED];
    info.skipped = runner->plan.counts.counts[JOURNAL_SKIPPED];
    info.crashed = runner->plan.counts.counts[JOURNAL_CRASHED];
    bool start_over = false;
    if (ScreensResume(backend, &info, &start_over) && start_over) {
        JournalPlanRestart(&runner->plan);
    }
}

static bool Alive(const ScreenBackend *backend) {
    return backend->alive == NULL || backend->alive();
}

static bool IsOpen(const ScreenBackend *backend) {
    return backend->is_open != NULL && backend->is_open();
}

static bool Open(const ScreenBackend *backend) {
    return backend->open != NULL && backend->open();
}

static void Lock(const ScreenBackend *backend) {
    if (backend->lock != NULL) {
        backend->lock();
    }
}

static void Unlock(const ScreenBackend *backend) {
    if (backend->unlock != NULL) {
        backend->unlock();
    }
}

/// One look at the pad: the buttons held and newly pressed, none with no pad.
static void ReadPad(const ScreenBackend *backend, uint32_t *held, uint32_t *down) {
    *held = 0u;
    *down = 0u;
    if (backend->pad != NULL) {
        backend->pad(held, down);
    }
}

/// One look at the touch screen through ui.c's taps; none with no touch screen.
static UiTouchEvent ReadTouch(const ScreenBackend *backend, UiTouch *touch,
                              uint32_t frame_index, UiTap *tap) {
    uint32_t count = 0u, x = 0u, y = 0u;
    if (backend->touch != NULL) {
        backend->touch(&count, &x, &y);
    }
    return UiTouchStep(touch, count, x, y, frame_index, tap);
}

/// The wait to the next look: a frame with a pad or a touch screen, else to the next whole second
/// since @p opened, when the countdown on the screen changes, so a still screen costs nothing.
static void Wait(const ScreenBackend *backend, uint64_t opened) {
    if (backend->pad != NULL || backend->touch != NULL) {
        backend->sleep_ns(SCREEN_FRAME_NANOSECONDS);
        return;
    }
    const uint64_t into = (backend->now_ns() - opened) % SECOND_NANOSECONDS;
    backend->sleep_ns(SECOND_NANOSECONDS - into);
}

bool ScreensStart(const ScreenBackend *backend, const UiStartInfo *info, UiStartState opening,
                  UiStartState *chosen) {
    if (backend == NULL || info == NULL || chosen == NULL) {
        return false;
    }
    UiStartState state = opening;
    *chosen = state;
    if (!Open(backend)) {
        return false;
    }
    if (backend->pad_begin != NULL) {
        backend->pad_begin();
    }
    UiTouch touch;
    UiTouchReset(&touch);
    const uint64_t opened = backend->now_ns();
    bool pressed = false;
    uint32_t shown_left = UINT32_MAX;
    uint32_t frames_seen = 0;
    while (Alive(backend) && !state.begun && state.tab_asked == 0u) {
        uint32_t held = 0u, down = 0u;
        ReadPad(backend, &held, &down);
        if (frames_seen >= UI_SETTLING_FRAMES && down != 0u) {
            pressed = true;
        }
        state = UiStartStep(state, ScreenStartButtons(down), frames_seen, info);
        UiTap tap;
        const UiTouchEvent touched = ReadTouch(backend, &touch, frames_seen, &tap);
        pressed = pressed || touched != UI_TOUCH_NONE;
        if (touched == UI_TOUCH_TAP) {
            state = UiStartTap(state, &tap, backend->width, backend->height, info);
        }
        if (frames_seen < UI_SETTLING_FRAMES) {
            ++frames_seen;
        }
        const uint64_t elapsed = backend->now_ns() - opened;
        if (UiStartTimesOut(elapsed, pressed)) {
            break;
        }
        const uint32_t left = UiStartSecondsLeft(elapsed, pressed);
        if (state.changed || left != shown_left) {
            UiFrame frame;
            if (backend->frame_begin(&frame)) {
                UiComposeStart(&frame, info, state, left);
                backend->frame_end();
            }
            state.changed = false;
            shown_left = left;
        }
        Wait(backend, opened);
    }
    *chosen = state;
    return true;
}

bool ScreensSplash(const ScreenBackend *backend, const UiSplashInfo *info) {
    if (backend == NULL || !Open(backend)) {
        return false;
    }
    if (backend->pad_begin != NULL) {
        backend->pad_begin();
    }
    UiTouch touch;
    UiTouchReset(&touch);
    const uint64_t opened = backend->now_ns();
    uint32_t shown_step = UINT32_MAX;
    uint32_t frames_seen = 0u;
    while (Alive(backend)) {
        uint32_t held = 0u, down = 0u;
        ReadPad(backend, &held, &down);
        UiTap tap;
        const UiTouchEvent touched = ReadTouch(backend, &touch, frames_seen, &tap);
        if (frames_seen >= UI_SETTLING_FRAMES && (down != 0u || touched != UI_TOUCH_NONE)) {
            break;
        }
        if (frames_seen < UI_SETTLING_FRAMES) {
            ++frames_seen;
        }
        const uint64_t elapsed = backend->now_ns() - opened;
        if (elapsed >= UI_SPLASH_NANOSECONDS) {
            break;
        }
        // Quantize progress to 10 steps so weak systems redraw at most 10 times during splash.
        const uint32_t step = (uint32_t)((elapsed * 10u) / UI_SPLASH_NANOSECONDS);
        if (step != shown_step) {
            UiFrame frame;
            if (backend->frame_begin(&frame)) {
                UiComposeSplash(&frame, info, step * 100u);
                backend->frame_end();
            }
            shown_step = step;
        }
        if (backend->pad != NULL || backend->touch != NULL) {
            backend->sleep_ns(SCREEN_FRAME_NANOSECONDS);
        } else {
            backend->sleep_ns(UI_SPLASH_NANOSECONDS / 10u);
        }
    }
    return true;
}

bool ScreensLauncher(const ScreenBackend *backend, const UiLaunchInfo *info, UiLaunchState opening,
                     UiLaunchState *chosen) {
    if (backend == NULL || info == NULL || chosen == NULL) {
        return false;
    }
    UiLaunchState state = opening;
    *chosen = state;
    if (!Open(backend)) {
        return false;
    }
    if (backend->pad_begin != NULL) {
        backend->pad_begin();
    }
    UiTouch touch;
    UiTouchReset(&touch);
    const uint64_t opened = backend->now_ns();
    bool pressed = false;
    uint32_t shown_left = UINT32_MAX;
    uint32_t frames_seen = 0u;
    while (Alive(backend) && !state.decided) {
        uint32_t held = 0u, down = 0u;
        ReadPad(backend, &held, &down);
        if (frames_seen >= UI_SETTLING_FRAMES && down != 0u) {
            pressed = true;
        }
        state = UiLauncherStep(state, ScreenLauncherButtons(down), frames_seen, info);
        UiTap tap;
        const UiTouchEvent touched = ReadTouch(backend, &touch, frames_seen, &tap);
        pressed = pressed || touched != UI_TOUCH_NONE;
        if (touched == UI_TOUCH_TAP) {
            state = UiLauncherTap(state, &tap, backend->width, backend->height, info);
        }
        if (frames_seen < UI_SETTLING_FRAMES) {
            ++frames_seen;
        }
        const uint64_t elapsed = backend->now_ns() - opened;
        if (UiStartTimesOut(elapsed, pressed)) {
            break;
        }
        const uint32_t left = UiStartSecondsLeft(elapsed, pressed);
        if (state.changed || left != shown_left) {
            UiFrame frame;
            if (backend->frame_begin(&frame)) {
                UiComposeLauncher(&frame, info, state, left);
                backend->frame_end();
            }
            state.changed = false;
            shown_left = left;
        }
        Wait(backend, opened);
    }
    if (!state.decided) {
        state.chosen = state.cursor;
    }
    *chosen = state;
    return true;
}

bool ScreensShowCostQuiet(const ScreenBackend *backend, const char *heading, const char *target) {
    if (backend == NULL || !IsOpen(backend)) {
        return false;
    }
    UiFrame frame;
    if (!backend->frame_begin(&frame)) {
        return false;
    }
    UiComposeCostQuiet(&frame, heading, target);
    backend->frame_end();
    return true;
}

bool ScreensResume(const ScreenBackend *backend, const UiResumeInfo *info, bool *start_over) {
    if (start_over != NULL) {
        *start_over = false;
    }
    if (backend == NULL || info == NULL || start_over == NULL || !Open(backend)) {
        return false;
    }
    if (backend->pad_begin != NULL) {
        backend->pad_begin();
    }
    UiTouch touch;
    UiTouchReset(&touch);
    UiResumeState state = UiResumeOpen();
    const uint64_t opened = backend->now_ns();
    bool pressed = false;
    uint32_t shown_left = UINT32_MAX;
    uint32_t frames_seen = 0;
    while (Alive(backend) && !state.decided) {
        uint32_t held = 0u, down = 0u;
        ReadPad(backend, &held, &down);
        if (frames_seen >= UI_SETTLING_FRAMES && down != 0u) {
            pressed = true;
        }
        state = UiResumeStep(state, ScreenResumeButtons(down), frames_seen);
        UiTap tap;
        const UiTouchEvent touched = ReadTouch(backend, &touch, frames_seen, &tap);
        pressed = pressed || touched != UI_TOUCH_NONE;
        if (touched == UI_TOUCH_TAP) {
            state = UiResumeTap(state, &tap, backend->width, backend->height);
        }
        if (frames_seen < UI_SETTLING_FRAMES) {
            ++frames_seen;
        }
        const uint64_t elapsed = backend->now_ns() - opened;
        if (UiResumeTimesOut(elapsed, pressed)) {
            break;
        }
        const uint32_t left = UiResumeSecondsLeft(elapsed, pressed);
        if (state.changed || left != shown_left) {
            UiFrame frame;
            if (backend->frame_begin(&frame)) {
                UiComposeResume(&frame, info, state, left);
                backend->frame_end();
            }
            state.changed = false;
            shown_left = left;
        }
        Wait(backend, opened);
    }
    *start_over = state.decided && state.start_over;
    return true;
}

// The running screen the program shows: the one ScreensProgress* drive and the keeper's thread
// looks at. Its fields are read and written with the backend's lock held.
static ScreensRun g_live;

void ScreensRunLostWindow(ScreensRun *run) {
    run->shown = false;
}

void ScreensRunHeld(ScreensRun *run, bool held) {
    run->held = held;
    if (held) {
        run->shown = false;
    }
}

/// One look at B while the running screen has the display, by either thread: whether it is the
/// press that cancels, which the screen then says. The lock is held.
static bool LookAtB(ScreensRun *run) {
    if (!run->pad_open || run->progress.quick || run->progress.cancelling) {
        return false;
    }
    // Held, not newly pressed: a look is one moment, and the press may be older than it.
    uint32_t held = 0u, down = 0u;
    ReadPad(run->backend, &held, &down);
    if (!UiProgressCancelLook(&run->cancel, (held & SCREEN_PAD_B) != 0u)) {
        return false;
    }
    run->progress.cancelling = true;
    return true;
}

/// The running screen as it is now, into the display. The lock is held.
static bool Compose(ScreensRun *run, uint64_t now) {
    const ScreenBackend *const backend = run->backend;
    run->progress.elapsed_ns = now - run->began;
    UiFrame frame;
    if (!backend->frame_begin(&frame)) {
        return false;
    }
    UiComposeProgress(&frame, &run->progress);
    backend->frame_end();
    run->shown = true;
    return true;
}

/// The run's own thread at a case's start or end, or a step's: B looked at, the counts taken
/// from the report and the timer, which only this thread asks, and the frame drawn when one is
/// due.
static void ProgressDraw(ScreensRun *run, bool step_began) {
    const ScreenBackend *const backend = run->backend;
    if (backend == NULL) {
        return;
    }
    Lock(backend);
    if (!run->on || !IsOpen(backend) || run->held) {
        Unlock(backend);
        return;
    }
    if (!run->shown) {
        UiProgressCancelReset(&run->cancel);
    } else {
        (void)LookAtB(run);
    }
    // The keeper's look may have seen the press: the report hears of it here, from this thread.
    const bool tell = run->progress.cancelling && !run->cancel_told;
    run->cancel_told = run->progress.cancelling;
    UiProgress *const progress = &run->progress;
    progress->passed = (uint32_t)ReportPassed();
    progress->failed = (uint32_t)ReportFailed();
    progress->skipped = (uint32_t)ReportSkipped();
    progress->crashed = (uint32_t)ReportCrashed();
    progress->pass = progress->passes > 0u ? PerfPassNumber() : 0u;
    progress->case_number = run->count.count;
    // How many the pass before met is how many this one will, from the second pass on.
    progress->case_total = progress->pass > 1u ? run->count.previous : 0u;
    const uint64_t now = backend->now_ns();
    if (UiProgressDue(run->drawn_once, run->drawn, now, step_began || tell) &&
        Compose(run, now)) {
        run->drawn = now;
        run->drawn_once = true;
    }
    Unlock(backend);
    if (tell) {
        ReportCancel();
    }
}

bool ScreensRunKeeperLook(ScreensRun *run) {
    const ScreenBackend *const backend = run->backend;
    if (backend == NULL) {
        return false;
    }
    Lock(backend);
    const bool stop = run->keeper_stop;
    if (!stop && run->on && run->shown && !run->held) {
        const bool asked = LookAtB(run);
        const uint64_t now = backend->now_ns();
        if (UiProgressKeeperDraws(run->drawn, run->keeper_drawn, now, asked,
                                  run->progress.passes > 0u) &&
            Compose(run, now)) {
            run->keeper_drawn = now;
        }
    }
    Unlock(backend);
    return !stop;
}

/// The keeper's thread: a look every UI_PROGRESS_LOOK_NANOSECONDS until it is asked to stop.
static void KeeperMain(void) {
    do {
        g_live.backend->sleep_ns(UI_PROGRESS_LOOK_NANOSECONDS);
    } while (ScreensRunKeeperLook(&g_live));
}

bool ScreensRunBegin(ScreensRun *run, const ScreenBackend *backend, const char *heading,
                     const char *folder, uint32_t steps, bool quick, bool open) {
    if (backend == NULL || (!IsOpen(backend) && !(open && Open(backend)))) {
        return false;
    }
    Lock(backend);
    memset(run, 0, sizeof(*run));
    run->backend = backend;
    run->pad_open = !quick && backend->pad != NULL;
    if (run->pad_open && backend->pad_begin != NULL) {
        backend->pad_begin();
    }
    run->progress.heading = heading;
    run->progress.folder = folder;
    run->progress.steps = steps;
    run->progress.quick = quick;
    run->progress.padless = backend->pad == NULL;
    run->progress.no_browser = backend->no_browser;
    UiProgressCountReset(&run->count);
    run->began = backend->now_ns();
    run->on = true;
    Unlock(backend);
    return true;
}

void ScreensRunStep(ScreensRun *run, uint32_t step, const char *name, bool timed) {
    const ScreenBackend *const backend = run->backend;
    if (backend == NULL) {
        return;
    }
    Lock(backend);
    if (!run->on) {
        Unlock(backend);
        return;
    }
    run->progress.step = step;
    run->progress.step_name = name;
    run->progress.passes = timed ? PERF_WARMUPS + PERF_REHEARSALS + 1u : 0u;
    run->progress.suite = NULL;
    run->progress.name = NULL;
    UiProgressCountReset(&run->count);
    Unlock(backend);
    ProgressDraw(run, true);
}

void ScreensRunWatch(ScreensRun *run, const char *suite, const char *name, bool started) {
    const ScreenBackend *const backend = run->backend;
    if (backend == NULL) {
        return;
    }
    Lock(backend);
    if (!run->on) {
        Unlock(backend);
        return;
    }
    UiProgressCountCase(&run->count, run->progress.passes > 0u ? PerfPassNumber() : 0u, started);
    snprintf(run->suite, sizeof(run->suite), "%s", suite != NULL ? suite : "");
    snprintf(run->name, sizeof(run->name), "%s", name != NULL ? name : "");
    run->progress.suite = run->suite;
    run->progress.name = run->name;
    Unlock(backend);
    ProgressDraw(run, false);
}

void ScreensRunEnd(ScreensRun *run) {
    const ScreenBackend *const backend = run->backend;
    if (backend == NULL) {
        return;
    }
    if (run->keeper_on) {
        Lock(backend);
        run->keeper_stop = true;
        Unlock(backend);
        backend->keeper_join();
        run->keeper_on = false;
    }
    Lock(backend);
    run->on = false;
    run->keeper_stop = true;
    // A press the keeper saw in the run's last case, with no case after it to tell the report.
    const bool tell = run->progress.cancelling && !run->cancel_told;
    run->cancel_told = run->progress.cancelling;
    Unlock(backend);
    if (tell) {
        ReportCancel();
    }
}

void ScreensProgressBegin(const ScreenBackend *backend, const char *heading, const char *folder,
                          uint32_t steps, bool quick, bool open) {
    if (!ScreensRunBegin(&g_live, backend, heading, folder, steps, quick, open)) {
        return;
    }
    if (backend->keeper_start == NULL) {
        if (backend->no_keeper != NULL) {
            ReportNote("%s", backend->no_keeper);
        }
        return;
    }
    g_live.keeper_on = backend->keeper_start(KeeperMain);
}

void ScreensProgressStep(uint32_t step, const char *name, bool timed) {
    ScreensRunStep(&g_live, step, name, timed);
}

void ScreensProgressWatch(const char *suite, const char *name, bool started) {
    ScreensRunWatch(&g_live, suite, name, started);
}

void ScreensProgressEnd(void) {
    ScreensRunEnd(&g_live);
}

void ScreensProgressLostWindow(void) {
    ScreensRunLostWindow(&g_live);
}

void ScreensProgressHeld(bool held) {
    ScreensRunHeld(&g_live, held);
}

const UiRun *ScreensIndexRun(const char *heading) {
    // What the run recorded, and nothing else: the cases as their lines went out, and the count
    // the report's own summary carries, so a store that ran out is said to have. Static: the
    // index is eight kilobytes of case numbers.
    static UiRun run;
    size_t count = 0;
    const ReportRecord *const records = ReportRecords(&count);
    UiRunIndex(&run, records, (uint32_t)count,
               (uint32_t)(ReportPassed() + ReportFailed() + ReportSkipped() + ReportCrashed()));
    run.heading = heading;
    return &run;
}

bool ScreensResults(const ScreenBackend *backend, const UiRun *run) {
    if (backend == NULL || run == NULL || !IsOpen(backend)) {
        return false;
    }
    if (backend->pad_begin != NULL) {
        backend->pad_begin();
    }
    UiState state = UiStart(run);
    state.padless = backend->pad == NULL;
    UiTouch touch;
    UiTouchReset(&touch);
    UiRepeat repeat = { 0, 0 };
    const uint64_t opened = backend->now_ns();
    bool pressed = false;
    uint32_t shown_left = UINT32_MAX;
    uint32_t frames_seen = 0;
    while (Alive(backend)) {
        uint32_t held = 0u, down = 0u;
        ReadPad(backend, &held, &down);
        if (frames_seen >= UI_SETTLING_FRAMES && down != 0u) {
            pressed = true;
        }
        const uint32_t buttons = UiRepeatButtons(&repeat, ScreenResultButtons(held),
                                                 ScreenResultButtons(down), frames_seen);
        state = UiStep(state, UiInputFromButtons(buttons, frames_seen), run);
        UiTap tap;
        const UiTouchEvent touched = ReadTouch(backend, &touch, frames_seen, &tap);
        pressed = pressed || touched != UI_TOUCH_NONE;
        if (touched == UI_TOUCH_TAP) {
            state = UiTapStep(state, &tap, run, backend->width, backend->height);
        }
        if (frames_seen < UI_SETTLING_FRAMES) {
            ++frames_seen;
        }
        if (state.quit) {
            return false;
        }
        const uint64_t elapsed = backend->now_ns() - opened;
        if (UiLeavesUnattended(elapsed, pressed)) {
            return true;
        }
        const uint32_t left = UiUnattendedSecondsLeft(elapsed, pressed);
        if (state.changed || left != shown_left) {
            UiFrame frame;
            if (backend->frame_begin(&frame)) {
                const int32_t picture = UiOpenPicture(run, state);
                UiCompose(&frame, run, state, picture >= 0 ? PictureAt((size_t)picture) : NULL);
                UiComposeCountdown(&frame, left, state.padless);
                backend->frame_end();
            }
            UiFrameDrawn(&state);
            shown_left = left;
        }
        Wait(backend, opened);
    }
    return false;
}

void ScreensDrawImage(const UiFrame *frame, const uint8_t *pixels, uint32_t width,
                      uint32_t height) {
    const uint32_t across = frame->width / width;
    const uint32_t down = frame->height / height;
    const uint32_t scale = across < down ? across : down;
    const uint32_t left = (frame->width - width * scale) / 2u;
    const uint32_t top = (frame->height - height * scale) / 2u;
    static const uint8_t BACKGROUND[4] = { 0x0F, 0x0F, 0x14, 0xFF };
    for (uint32_t y = 0; y < frame->height; ++y) {
        uint8_t *const row = frame->pixels + (size_t)y * frame->pitch;
        const bool inside_y = y >= top && y < top + height * scale;
        if (inside_y && scale == 1u && width == frame->width) {
            memcpy(row, pixels + (size_t)(y - top) * width * 4u, (size_t)width * 4u);
            continue;
        }
        for (uint32_t x = 0; x < frame->width; ++x) {
            const bool inside = inside_y && x >= left && x < left + width * scale;
            const size_t at = (size_t)((y - top) / scale) * width + (x - left) / scale;
            memcpy(row + (size_t)x * 4u, inside ? pixels + at * 4u : BACKGROUND, 4u);
        }
    }
}

bool ScreensShowImage(const ScreenBackend *backend, const uint8_t *pixels, uint32_t width,
                      uint32_t height) {
    if (backend == NULL || !IsOpen(backend) || pixels == NULL || width == 0u || height == 0u ||
        width > backend->width || height > backend->height) {
        return false;
    }
    UiFrame frame;
    if (!backend->frame_begin(&frame)) {
        return false;
    }
    ScreensDrawImage(&frame, pixels, width, height);
    backend->frame_end();
    return true;
}
