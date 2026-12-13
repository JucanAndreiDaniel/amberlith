// SPDX-FileCopyrightText: Copyright 2026 Amberlith contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mode.h"
#include "report.h"
#include "runner.h"
#include "ui.h"

#ifdef __cplusplus
extern "C" {
#endif

/// The screens a person sees around a run, the same on every machine that has a display: the
/// start screen, the one that asks whether to go on with a run left in the middle, the running
/// screen and the results. ui.c composes each frame and decides every step; this file runs the
/// loops between the display, the pad and the clock, which were written once a frontend. A
/// machine gives a ScreenBackend, its display and its pad, and nothing about a screen.
///
/// Nothing here decides a verdict: the screens read the report, and the run's thread writes it.

/// The pad as the screens read it, whatever the machine calls its buttons: each backend maps
/// its own. The console's names, since its screens came first.
enum {
    /// Choose: A on the console, Cross on the PS3.
    SCREEN_PAD_A = 1u << 0,
    /// Back, and cancel a run: B, Circle.
    SCREEN_PAD_B = 1u << 1,
    /// X, Square.
    SCREEN_PAD_X = 1u << 2,
    /// Y, Triangle.
    SCREEN_PAD_Y = 1u << 3,
    /// Begin: plus, Start.
    SCREEN_PAD_PLUS = 1u << 4,
    /// Quit: minus, Select.
    SCREEN_PAD_MINUS = 1u << 5,
    SCREEN_PAD_UP = 1u << 6,
    SCREEN_PAD_DOWN = 1u << 7,
    SCREEN_PAD_LEFT = 1u << 8,
    SCREEN_PAD_RIGHT = 1u << 9,
    SCREEN_PAD_L = 1u << 10,
    SCREEN_PAD_R = 1u << 11,
    SCREEN_PAD_ZL = 1u << 12,
    SCREEN_PAD_ZR = 1u << 13,
};

/// What a machine gives the screens. Every member but the frame's and the clock's may be NULL,
/// which says the machine has none of it.
typedef struct {
    /// The frame's size, in pixels.
    uint32_t width;
    uint32_t height;
    /// Brings the display up, true when it is up (already, or now); false when the machine has
    /// none to bring up, and every screen then shows nothing.
    bool (*open)(void);
    /// Whether the display is up.
    bool (*is_open)(void);
    /// A frame to compose into, the display's own memory or a buffer the backend copies from;
    /// false when there is none this time, and nothing is composed.
    bool (*frame_begin)(UiFrame *frame);
    /// Shows what was composed since frame_begin.
    void (*frame_end)(void);
    /// The pad from here on, for a screen that begins reading it: a press made before it is
    /// not one of the screen's.
    void (*pad_begin)(void);
    /// The buttons held now and those pressed since the last read, SCREEN_PAD_*. NULL: the
    /// machine gives the program no pad (the mod, in a game's process), and every screen leaves
    /// by its countdown alone.
    void (*pad)(uint32_t *held, uint32_t *down);
    /// The fingers on the touch screen and the first one's place. NULL: no touch screen.
    void (*touch)(uint32_t *count, uint32_t *x, uint32_t *y);
    /// A clock in nanoseconds, and a wait on it.
    uint64_t (*now_ns)(void);
    void (*sleep_ns)(uint64_t nanoseconds);
    /// False once the system asks the program to close (the console's applet loop).
    bool (*alive)(void);
    /// Held around every frame drawn while a run is on, when a thread beside the run's draws too.
    void (*lock)(void);
    void (*unlock)(void);
    /// Starts @p main on a thread beside the run's, to keep the running screen moving inside a
    /// long case (UiProgressKeeperDraws); false when the machine gave none, which the backend
    /// says in the report itself. NULL: the machine has no such thread.
    bool (*keeper_start)(void (*main)(void));
    /// Waits for the keeper to return, once ScreensProgressEnd asked it to.
    void (*keeper_join)(void);
    /// The report's note, when keeper_start is NULL and the running screen is drawn: why it is
    /// drawn between cases only. NULL: no note.
    const char *no_keeper;
    /// The program has no browser to go back to (the PS3): a cancel on the running screen leads to
    /// the results.
    bool no_browser;
} ScreenBackend;

/// The time between two looks at the pad while a screen waits for one.
#define SCREEN_FRAME_NANOSECONDS 16000000ull

/// The start screen's words for a run: @p heading, the families @p present, whether the nvn
/// family runs with no row of its own, whether the program reads no pad, and the crash list's
/// cases, which the report read when it opened.
void ScreensStartInfo(UiStartInfo *info, const char *heading, uint32_t present, bool nvn_named,
                      bool padless);

/// Writes the words the start screen chose into the mode file at @p mode_path, when it was asked
/// to; a file that cannot be written leaves the choice this run's alone, and says so.
void ScreensSaveMode(const char *mode_path, RunMode *mode);

/// The screen that asks whether to go on with the run the journal left in the middle, filled from
/// @p runner and @p mode (the steps the run has and has done, the counts it holds): starting over
/// makes the plan a new run's, and the case the program ended inside stays in it, for the crash
/// list. Before the report is opened.
void ScreensAskToGoOn(const ScreenBackend *backend, Runner *runner, const RunMode *mode,
                      const char *heading);

/// The start screen's, the launcher's, the resume screen's and the results' buttons, from the pad's.
uint32_t ScreenStartButtons(uint32_t pad);
uint32_t ScreenLauncherButtons(uint32_t pad);
uint32_t ScreenResumeButtons(uint32_t pad);
uint32_t ScreenResultButtons(uint32_t pad);

/// Shows the unified Amberlith bootsplash briefly (UI_SPLASH_NANOSECONDS) in Full or Simple tier,
/// skippable immediately after pad settling by any button or touch tap. Leaves the display open
/// for the launch chooser. False when there was no display to open.
bool ScreensSplash(const ScreenBackend *backend, const UiSplashInfo *info);

/// Shows the primary two-choice launch screen (Measure Costs / Benchmarks & Tests / Both /
/// Configure) until a choice is confirmed or unattended timeout (UI_START_NANOSECONDS) expires.
/// False, with @p chosen as @p opening, when there was no screen to open.
bool ScreensLauncher(const ScreenBackend *backend, const UiLaunchInfo *info, UiLaunchState opening,
                     UiLaunchState *chosen);

/// Draws one static clean-room cost measurement frame on an already-open display and returns
/// without starting any background redraw loop or keeper thread. False when no display is open.
bool ScreensShowCostQuiet(const ScreenBackend *backend, const char *heading, const char *target);

/// Shows the start screen from @p opening until the run begins: A on begin, plus from any row, or
/// nothing pressed for UI_START_NANOSECONDS; with no pad, until the countdown ends. @p chosen
/// receives the screen as the run began. False, with @p chosen as @p opening, when there was no
/// screen to open. The display stays up for the screens after it.
bool ScreensStart(const ScreenBackend *backend, const UiStartInfo *info, UiStartState opening,
                  UiStartState *chosen);

/// Shows the screen that asks whether to go on with the run the journal left in the middle,
/// until a choice is made or nothing has been pressed for UI_RESUME_NANOSECONDS, which goes on.
/// Sets @p start_over. False, with @p start_over false, when there was no screen to open.
bool ScreensResume(const ScreenBackend *backend, const UiResumeInfo *info, bool *start_over);

/// The running screen, from the run's first step to its last (UiComposeProgress): drawn by the
/// run's thread when a step begins and when a case starts or ends, at most every
/// UI_PROGRESS_NANOSECONDS, never inside a timed interval, and by the keeper inside a long case
/// of a step that is not timed. @p open brings the display up when no screen did before, which a
/// detailed run asks for and a quick one does not; @p quick: the program leaves after the run,
/// and B is not read. Nothing happens when there is no display. The caller hands the report's
/// case starts and ends to ScreensProgressWatch (ReportSetWatcher, or a watcher of its own that
/// passes them on). These drive the program's one running screen; ScreensRun* below take one of
/// their own, as the host's cases do, so a case never touches the screen of the run it is in.
void ScreensProgressBegin(const ScreenBackend *backend, const char *heading, const char *folder,
                          uint32_t steps, bool quick, bool open);
void ScreensProgressStep(uint32_t step, const char *name, bool timed);
void ScreensProgressWatch(const char *suite, const char *name, bool started);
void ScreensProgressEnd(void);

/// Another screen drew into the display (a demo's frames, the listening or the pad screen): the
/// running screen is no longer what it shows, and B is not its to read until it draws again.
/// The backend's lock is held.
void ScreensProgressLostWindow(void);

/// Whether another screen holds the display: the running screen draws nothing meanwhile. The
/// backend's lock is held.
void ScreensProgressHeld(bool held);

/// A running screen's state, read and written with its backend's lock held.
typedef struct {
    const ScreenBackend *backend;
    bool on;
    UiProgress progress;
    /// Whether the running screen is what the display shows: the last frame drawn was its own.
    /// Another screen's frame takes the display from it, and B is not its to read until it has
    /// drawn again.
    bool shown;
    /// Another screen holds the display: the running screen draws nothing.
    bool held;
    bool pad_open;
    UiProgressCancel cancel;
    /// The report was told of the cancel: only the run's thread writes to the report.
    bool cancel_told;
    UiProgressCount count;
    uint64_t began;
    uint64_t drawn;
    bool drawn_once;
    char suite[REPORT_KEPT_SUITE];
    char name[REPORT_KEPT_NAME];
    /// The keeper: whether it runs, when it last drew, and the word that ends it.
    bool keeper_on;
    bool keeper_stop;
    uint64_t keeper_drawn;
} ScreensRun;

/// ScreensProgress* on @p run: Begin is false when there is no display (and it does not start
/// the keeper's thread, which only the program's own running screen has).
bool ScreensRunBegin(ScreensRun *run, const ScreenBackend *backend, const char *heading,
                     const char *folder, uint32_t steps, bool quick, bool open);
void ScreensRunStep(ScreensRun *run, uint32_t step, const char *name, bool timed);
void ScreensRunWatch(ScreensRun *run, const char *suite, const char *name, bool started);
void ScreensRunEnd(ScreensRun *run);
void ScreensRunLostWindow(ScreensRun *run);
void ScreensRunHeld(ScreensRun *run, bool held);

/// One look of the keeper, the thread beside the run's while the running screen is up: B looked
/// at and a frame drawn when the run's thread has drawn none for a while, only while the running
/// screen has the display, never in a timed step (UiProgressKeeperDraws). It asks the report and
/// the timer nothing: what it draws is what the run's thread left at its last case. False once
/// the run ended. The keeper's thread calls it every UI_PROGRESS_LOOK_NANOSECONDS; the host steps
/// it on its own clock.
bool ScreensRunKeeperLook(ScreensRun *run);

/// The cases the report kept, indexed for the results, with @p heading at their title's right.
/// Read once the report is closed. One index for the program.
const UiRun *ScreensIndexRun(const char *heading);

/// The results of @p run: walked with the pad (UiStep) until quit, or until nothing has been
/// pressed for UI_UNATTENDED_NANOSECONDS; with no pad, a frame a second until the countdown ends.
/// True when they left by themselves, nothing pressed; false when quit, or when the display is not
/// up and nothing was shown.
bool ScreensResults(const ScreenBackend *backend, const UiRun *run);

/// Shows @p pixels, @p width by @p height in RGBA8, the top row first, scaled up by whole steps
/// to fit and centred: a step's own frames while the screen is up. False when the display is not
/// up or the image is larger than the frame.
bool ScreensShowImage(const ScreenBackend *backend, const uint8_t *pixels, uint32_t width,
                      uint32_t height);

/// Draws @p pixels into @p frame as ScreensShowImage does, with no display: the shared half.
void ScreensDrawImage(const UiFrame *frame, const uint8_t *pixels, uint32_t width,
                      uint32_t height);

#ifdef __cplusplus
}
#endif
