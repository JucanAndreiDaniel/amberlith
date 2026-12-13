// SPDX-FileCopyrightText: Copyright 2026 Amberlith contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "journal.h"
#include "mode.h"

#ifdef __cplusplus
extern "C" {
#endif

/// A run, the same on every frontend (docs/Frontends.md): the mode file read, the run's folder
/// made, the journal of the run before read and the plan made from it, the report opened, the
/// steps run in their order with the journal written between them, and the summary. A frontend
/// calls these in order, with its own screens, when it has any, between them; main.c is the
/// console's and android's frontend.c Android's.

/// What main runs as one, and the journal records as one: a suite, or a family run by one call.
typedef struct {
    const char *name;
    void (*run)(void);
    /// The family it belongs to, or nought for the steps every mode runs.
    uint32_t family;
    /// A drawing suite, timed with a warm-up and rehearsals before its verdict pass.
    bool timed;
    /// Its cases ask the machine something, so each says it started before its work.
    bool asks;
} RunnerStep;

/// A frontend: where its files are, which build it is, and the steps it has.
typedef struct {
    /// The probe's folder: the mode file, the crash list, runs/ and baseline/ go under it.
    /// sdmc:/amberlith on the console. At most RUNNER_ROOT_MAX characters.
    const char *root;
    /// The folder the program had before it was Amberlith, sdmc:/edenprobe on the console, or
    /// NULL: a card set up for an edenprobe build runs from it whole (RunnerOldRoot).
    const char *old_root;
    const char *version;
    const char *build;
    /// What the run's folder is named after (ModeRunFolder).
    const char *hash;
    const RunnerStep *steps;
    size_t step_count;
    /// The families this frontend's steps have, and of those, the ones that run only when the
    /// mode file names them.
    uint32_t present;
    uint32_t asked;
    /// Called with a step's name once it has run, before the journal says it is done, so what it
    /// writes into the report belongs to that step; NULL for nothing.
    void (*step_done)(const char *name);
    /// The threads the machine runs at once for the program, a core's hardware threads counted
    /// each, which a case's work is spread over (cores.h); nought for a frontend that spreads
    /// nothing yet, whose cases run on the threads they always had.
    uint32_t cores;
    /// Optional predicate selecting hardware cost probe steps for clean-room `costonly` and
    /// `costboth` runs; NULL uses the declarative default (MODE_FAMILY_PACE steps).
    bool (*is_cost_step)(const RunnerStep *step);
} RunnerFrontend;

#define RUNNER_ROOT_MAX 160u
/// The most runs a launch's folder keeps from the browser.
#define RUNNER_BROWSER_RUNS_MAX 9999u
#define RUNNER_PATH_MAX (RUNNER_ROOT_MAX + 16u + MODE_FOLDER_MAX + 16u)

/// Which of a frontend's two folders a launch runs from.
typedef enum {
    /// Its root: the only folder there is, or the old one had nothing of a run.
    RUNNER_ROOT_NEW,
    /// The old root, whole: the root has no mode file and no runs/, the old root has either.
    RUNNER_ROOT_OLD,
    /// The root, with the old one beside it holding a mode file or runs/ this launch leaves.
    RUNNER_ROOT_NEW_BESIDE_OLD,
} RunnerRootChoice;

/// The folder a launch runs from, by what each holds: a card where no Amberlith build has run (no
/// mode file and no runs/ in the root) and an edenprobe build has runs as that build left it, so
/// its mode file, net file, crash list and baselines carry over, and a launcher that writes the old
/// folder's mode file finds its report there. Scratch files a case writes elsewhere do not count.
RunnerRootChoice RunnerOldRoot(bool root_mode, bool root_runs, bool old_mode, bool old_runs);

/// The folder the latest RunnerInit chose, the root or the old one: where the net file and what
/// it names are read from. NULL before any.
const char *RunnerRootInUse(void);

/// A run, as the runner works it out. Large: a frontend keeps one, static.
typedef struct {
    const RunnerFrontend *frontend;
    /// The folder every path below is under, and why: the frontend's root or its old one.
    const char *root;
    RunnerRootChoice root_choice;
    char mode_path[RUNNER_ROOT_MAX + 8u];
    char crash_list_path[RUNNER_ROOT_MAX + 16u];
    char last_run_path[RUNNER_ROOT_MAX + 16u];
    char baseline_directory[RUNNER_ROOT_MAX + 16u];
    char runs_directory[RUNNER_ROOT_MAX + 8u];
    char run_directory[RUNNER_PATH_MAX];
    char report_path[RUNNER_PATH_MAX + 16u];
    char journal_path[RUNNER_PATH_MAX + 16u];
    /// What the card held about the run before this launch, the crash list, and the plan.
    JournalState journal;
    CrashList crashes;
    JournalPlan plan;
    /// The browser's run the launch before went to (last-run), relative to the root, when it went
    /// to one: where a crash it ended in is found (RunnerAdoptBrowserCrash).
    char browser_last[RUNNER_PATH_MAX];
} Runner;

/// Names every path under the frontend's root and makes the root. False when the root is longer
/// than RUNNER_ROOT_MAX, and nothing is named.
bool RunnerInit(Runner *runner, const RunnerFrontend *frontend);

/// The mode file at @p path as it is: a directory there reads as no file, and a file longer than
/// MODE_FILE_MAX is read to there and said so.
RunMode RunnerModeFromFile(const char *path);

/// The run's folder for this build and @p mode's label, made if it is not there, every path under
/// it, and last-run naming it; then the pictures' root. Then what the card says before anything is
/// opened: the journal of the run before in that folder, the crash list, and the plan for this
/// launch from them, this build and @p from_file's words.
void RunnerPlan(Runner *runner, const RunMode *from_file);

/// The mode a launch runs in before any screen: the file's, with what the start screen chose
/// when the run it goes on with began.
RunMode RunnerModeAtStart(const Runner *runner, const RunMode *from_file);

/// The families of @p mode this frontend runs.
uint32_t RunnerFamilies(const Runner *runner, const RunMode *mode);

/// Opens the report the way the plan says, and the journal of a run that goes on; then the crash
/// list, the case the last launch ended inside put on it, and a note when the launch is not the
/// usual one.
void RunnerOpen(Runner *runner, const RunMode *mode);

/// A new run's journal: the run record, with the words a launch that goes on with it will find
/// in the mode file, the screen's when it wrote them there; what the screen chose, when the file
/// does not say it; and the first launch. @p from_file is the mode before any screen.
void RunnerBeginJournal(Runner *runner, const RunMode *from_file, const RunMode *mode);

/// The report's settings from @p mode, and for a new run the mode line.
void RunnerApplyMode(Runner *runner, const RunMode *mode);

/// Called as each step starts: its number among the steps this run has, done ones included.
typedef void (*RunnerProgress)(uint32_t number, const char *name, bool timed);

/// Runs every step of @p families this launch has left, in the frontend's order, each recorded in
/// the journal before and after; a timed step with its passes when @p timing is on. Once the run
/// is cancelled (ReportCancel), the step under way runs to its end and every step after it is
/// left out, which the report says in one note.
void RunnerSteps(Runner *runner, uint32_t families, bool timing, RunnerProgress progress);

/// Whether @p step is a hardware cost probe step on @p frontend. Never true for judge/always
/// steps (family 0), audio, music, or demos.
bool RunnerStepIsCost(const RunnerFrontend *frontend, const RunnerStep *step);

/// Whether @p frontend has at least one hardware cost probe step.
bool RunnerHasCostSteps(const RunnerFrontend *frontend);

/// How many steps @p frontend runs for @p mode and @p families.
uint32_t RunnerCountSteps(const RunnerFrontend *frontend, const RunMode *mode, uint32_t families);

/// How many non-cost steps @p frontend runs for @p families (Phase 2 of `costboth`).
uint32_t RunnerCountNonCostSteps(const RunnerFrontend *frontend, uint32_t families);

/// Runs ONLY hardware cost probe steps in clean-room isolation (skipping selfcheck, support,
/// reference, audio, demos, and all non-cost suites) with no progress redraw callback.
void RunnerStepsCostOnly(Runner *runner, bool timing);

/// Runs steps according to @p mode:
/// - `cost_only`: clean-room cost probes only (screen quiet, no progress callback);
/// - `cost_both`: clean-room cost probes first (cold and quiet), then @p before_benchmarks if
///   non-NULL, then the non-cost conformance and benchmark steps with @p progress;
/// - otherwise: RunnerSteps with @p families and @p progress.
void RunnerStepsForMode(Runner *runner, const RunMode *mode, uint32_t families, bool timing,
                        RunnerProgress progress, void (*before_benchmarks)(void));

/// After the steps: the notes a run ends on, the baseline's lines, the summary; the report and the
/// journal closed, and `AMBERLITH DONE` with the counts on the log.
void RunnerFinish(Runner *runner, const RunMode *mode, bool timing);

/// A run the browser begins (docs/UI.md), in a folder of its own under the launch's:
/// runs/<folder>/browse/<n>, n the first number with no folder there yet, every path under it,
/// last-run naming it, the pictures' root; the crash list read again, and a fresh plan. Hands
/// back n, or nought when no folder could be named.
uint32_t RunnerPlanBrowser(Runner *runner, const RunMode *mode);

/// Runs every step @p runs says yes to, in the frontend's order, as RunnerSteps does with a
/// fresh plan; @p progress counts them among those @p runs says yes to.
void RunnerStepsWhere(Runner *runner, bool (*runs)(const RunnerStep *step), bool timing,
                      RunnerProgress progress);

/// One more step after them, journaled as a step is: a demo the browser runs. @p number is its
/// place for @p progress.
void RunnerRunExtra(Runner *runner, uint32_t number, const char *name, void (*run)(const void *),
                    const void *argument, RunnerProgress progress);

/// After RunnerOpen: when the launch before went to a browser's run that the program ended
/// inside a case of, that case goes on the crash list, and a note says so.
void RunnerAdoptBrowserCrash(Runner *runner);

#ifdef __cplusplus
}
#endif
