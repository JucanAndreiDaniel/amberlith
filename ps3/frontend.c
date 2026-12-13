// SPDX-FileCopyrightText: Copyright 2026 Amberlith contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// The PS3's frontend (docs/Frontends.md, docs/PS3.md): the engine as the other frontends run it,
// from the game folder of its title, AMBR00001, with the PS3's steps: the judge, then the libc
// family whole, the C library (PSL1GHT's newlib, as the consoles'), its threads and clock, and the
// network module's sockets on loopback, then the clocks, and the PS3's own suites over the PPU's
// two hardware threads (docs/PS3.md, "Its cores"). A detailed run has the screens every frontend
// shares (source/screens.c) on the TV, through ps3/screen.c; a quick one, a script's, draws
// nothing.

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/process.h>
#include <sys/stat.h>
#include <sys/thread.h>

#include "cellcost.h"
#include "journal.h"
#include "lv2.h"
#include "mode.h"
#include "picture.h"
#include "platform.h"
#include "ppu.h"
#include "prx.h"
#include "report.h"
#include "runner.h"
#include "screen.h"
#include "screens.h"
#include "spu.h"
#include "tests/tests.h"

static void RunSupportSteps(void) {
    RunSupport();
    RunSupportPerf();
    RunSupportSettle();
}

static bool IsCellCostStep(const RunnerStep *step) {
    return strcmp(step->name, "cellcost") == 0;
}

// The judge first and always, as on every frontend; then the C library's cases, then the clocks
// family over the PS3's time sources (platform_ps3.c), which brings the display up for its blanks;
// then the PPU's two hardware threads on one word and the six SPUs beside them (cpu), the two
// under lv2's objects, and a library of the firmware's own that cellSysmodule loads (kernel).
static const RunnerStep STEPS[] = {
    { "selfcheck", RunSelfcheck, 0, false, false },
    { "support", RunSupportSteps, 0, false, false },
    { "reference", RunReference, 0, false, false },
    { "libc", RunLibc, MODE_FAMILY_LIBC, false, true },
    { "system", RunSystem, MODE_FAMILY_LIBC, false, true },
    { "socket", RunSocket, MODE_FAMILY_LIBC, false, true },
    { "clocks", RunClocks, MODE_FAMILY_CLOCKS, false, true },
    { "ppu", RunPs3Ppu, MODE_FAMILY_CPU, false, true },
    { "spu", RunPs3Spu, MODE_FAMILY_CPU, false, true },
    { "lv2", RunPs3Lv2, MODE_FAMILY_KERNEL, false, true },
    { "prx", RunPs3Prx, MODE_FAMILY_KERNEL, false, true },
    { "cellcost", RunPs3CellCost, MODE_FAMILY_PACE, false, true },
};

/// The title's folder on the internal drive, where its package installs it: the root and, under
/// it, the C library's place for temporary files, which the support suite writes its checks in.
#define PS3_GAME "/dev_hdd0/game/AMBR00001"
#define PS3_ROOT PS3_GAME "/USRDIR"
#define PS3_TMP PS3_ROOT "/tmp"

static struct {
    RunnerFrontend frontend;
    Runner runner;
    char heading[96];
    uint32_t benchmark_steps;
    bool benchmark_quick;
    bool benchmark_detailed;
    bool benchmark_progress;
} g_frontend_ps3 = {
    .frontend = {
        .root = PS3_ROOT,
        .version = AMBERLITH_VERSION,
        .build = AMBERLITH_BUILD,
        .hash = AMBERLITH_HASH,
        .steps = STEPS,
        .step_count = sizeof(STEPS) / sizeof(STEPS[0]),
        .present = (uint32_t)(MODE_FAMILY_LIBC | MODE_FAMILY_CLOCKS | MODE_FAMILY_CPU |
                              MODE_FAMILY_KERNEL | MODE_FAMILY_PACE),
        .asked = 0u,
        // The PPU's two hardware threads, which lv2 runs a program's threads on at once
        .cores = 2u,
        .is_cost_step = IsCellCostStep,
    },
};

static void Ps3StartBenchmarkProgress(void) {
    if (g_frontend_ps3.benchmark_progress) {
        ScreensProgressBegin(Ps3Screen(), g_frontend_ps3.heading,
                             g_frontend_ps3.runner.run_directory, g_frontend_ps3.benchmark_steps,
                             g_frontend_ps3.benchmark_quick, g_frontend_ps3.benchmark_detailed);
        (void)ReportSetWatcher(ScreensProgressWatch);
    }
}

/// The main thread's stack the process parameters ask lv2 for, in bytes, as lv2 reads them: the
/// most it gives, which the judge's journal and launch cases need for the records they keep on it,
/// one frame of up to 337 KiB on the PPU. PSL1GHT's SYS_PROCESS_SPAWN_STACK_SIZE_1M (0x70) is no
/// size there: a console given it made the stack 64 KiB, and the program ended at its first frame
/// of 58 KiB, where an emulator that takes it for 1 MiB runs on.
#define PS3_MAIN_STACK (1024u * 1024u)

// The main thread's priority, lv2's usual for a program's, and its stack
SYS_PROCESS_PARAM(1001, PS3_MAIN_STACK)

/// The stack lv2 gave the main thread, in the report: a launch given less than PS3_MAIN_STACK says
/// so before a frame past it ends the program.
static void NoteStack(void) {
    sys_ppu_thread_stack_t stack = {};
    const s32 asked = sysThreadGetStackInformation(&stack);
    if (asked != 0) {
        ReportNote("ps3: sys_ppu_thread_get_stack_information returned 0x%08lx, so the main thread's "
                   "stack is not known; the process parameters ask for %u KiB",
                   (unsigned long)(u32)asked, PS3_MAIN_STACK / 1024u);
    } else if (stack.size < PS3_MAIN_STACK) {
        ReportNote("ps3: lv2 gave the main thread a stack of %lu KiB, under the %u KiB the process "
                   "parameters ask for: a case whose frames pass it ends the program",
                   (unsigned long)stack.size / 1024u, PS3_MAIN_STACK / 1024u);
    } else {
        ReportNote("ps3: the main thread's stack is %lu KiB, as the process parameters ask",
                   (unsigned long)stack.size / 1024u);
    }
}

/// @p path made, when it is not there: a folder lv2 refuses goes on the log with its errno, and
/// the runner says what it cannot write under it.
static void MakeFolder(const char *path) {
    if (mkdir(path, 0777) != 0 && errno != EEXIST) {
        char said[160];
        snprintf(said, sizeof(said), "amberlith: mkdir %s failed with errno %d", path, errno);
        PlatformLog(said, strlen(said));
    }
}

int main(void) {
    // The title's folders, which a program started on its own, not from its package, may not
    // have yet
    MakeFolder("/dev_hdd0/game");
    MakeFolder(PS3_GAME);
    MakeFolder(PS3_ROOT);
    MakeFolder(PS3_TMP);
    setenv("TMPDIR", PS3_TMP, 1);
    Runner *const runner = &g_frontend_ps3.runner;
    if (!RunnerInit(runner, &g_frontend_ps3.frontend)) {
        static const char said[] = "amberlith: the runner refused " PS3_ROOT;
        PlatformLog(said, sizeof(said) - 1u);
        return 1;
    }
    const RunMode from_file = RunnerModeFromFile(runner->mode_path);
    RunnerPlan(runner, &from_file);
    RunMode mode = RunnerModeAtStart(runner, &from_file);
    snprintf(g_frontend_ps3.heading, sizeof(g_frontend_ps3.heading), "Amberlith %s (%s)",
             AMBERLITH_VERSION, AMBERLITH_BUILD);
    const char *const heading = g_frontend_ps3.heading;
    const ScreenBackend *const screen = Ps3Screen();
    const uint32_t present = g_frontend_ps3.frontend.present;
    // A person in front of a detailed run chooses whether to go on with the run left in the
    // middle or start over; a quick run is a script's, and goes on.
    if (JournalPlanAsks(&runner->plan, mode.detailed)) {
        ScreensAskToGoOn(screen, runner, &mode, heading);
        if (runner->plan.start == JOURNAL_FRESH) {
            mode = from_file;
        }
    }
    RunnerOpen(runner, &mode);
    if (runner->plan.start == JOURNAL_FRESH) {
        const RunMode asked = mode;
        if (ModeShowsBootsplash(&mode)) {
            const UiSplashInfo splash = { AMBERLITH_VERSION, AMBERLITH_BUILD, "PS3", nullptr };
            (void)ScreensSplash(screen, &splash);
        }
        if (ModeShowsLauncher(&mode)) {
            const UiLaunchInfo linfo = { heading, "PS3",
                                         RunnerHasCostSteps(&g_frontend_ps3.frontend), true,
                                         false };
            UiLaunchState lchosen = { 0 };
            if (ScreensLauncher(screen, &linfo, UiLauncherOpen(&asked, &linfo), &lchosen)) {
                if (lchosen.chosen == UI_LAUNCH_CONFIGURE) {
                    static UiStartInfo info;
                    ScreensStartInfo(&info, heading, present, false, false);
                    info.no_browser = true;
                    UiStartState chosen = { 0 };
                    if (ScreensStart(screen, &info, UiStartOpen(&asked, present), &chosen)) {
                        mode = UiStartMode(&chosen, asked, present);
                        ScreensSaveMode(runner->mode_path, &mode);
                    }
                } else {
                    mode = UiLauncherApplyMode(lchosen.chosen, asked);
                }
            }
        }
        RunnerBeginJournal(runner, &asked, &mode);
    }
    const uint32_t families = RunnerFamilies(runner, &mode);
    RunnerApplyMode(runner, &mode);
    NoteStack();
    if (mode.detailed && Ps3ScreenWhy()[0] != '\0') {
        ReportNote("detailed: the PS3's screens did not come up, %s, so the run leaves once its "
                   "report is closed, as a quick one does",
                   Ps3ScreenWhy());
    }
    // The cases and their pictures kept for the results, in a run with a screen.
    PictureRetain(mode.detailed);
    ReportRetain(mode.detailed);
    const bool timing = !mode.no_timing;
    Ps3CellCostConfigure(runner->run_directory, timing);
    const bool pace_only = mode.quick && !mode.all && mode.families_named == MODE_FAMILY_PACE;
    if (pace_only && !mode.cost_both) {
        mode.cost_only = true;
    }
    const uint32_t steps = RunnerCountSteps(&g_frontend_ps3.frontend, &mode, families);
    g_frontend_ps3.benchmark_steps =
        mode.cost_both ? RunnerCountNonCostSteps(&g_frontend_ps3.frontend, families) : steps;
    g_frontend_ps3.benchmark_quick = !mode.detailed;
    g_frontend_ps3.benchmark_detailed = mode.detailed;
    g_frontend_ps3.benchmark_progress = !mode.no_progress;
    if (mode.cost_only || mode.cost_both) {
        // Quiesce the display completely during clean-room cellcost measurement (no keeper thread
        // or redraw loop competing with PPU/SPU/RSX timers and bandwidth).
        if (mode.detailed) {
            (void)ScreensShowCostQuiet(screen, heading, "PS3");
        }
        RunnerStepsForMode(runner, &mode, families, timing, ScreensProgressStep,
                           Ps3StartBenchmarkProgress);
    } else {
        if (!mode.no_progress) {
            ScreensProgressBegin(screen, heading, runner->run_directory, steps, !mode.detailed,
                                 mode.detailed);
            (void)ReportSetWatcher(ScreensProgressWatch);
        }
        RunnerStepsForMode(runner, &mode, families, timing, ScreensProgressStep, nullptr);
    }
    (void)ReportSetWatcher(nullptr);
    ScreensProgressEnd();
    RunnerFinish(runner, &mode, timing);
    // Last, and only now: the report is written, counted and closed, so nothing a person does in
    // front of the screen can reach it.
    if (mode.detailed && ScreensResults(screen, ScreensIndexRun(heading))) {
        // The one line that comes after the summary: a detailed run nobody attended says it left
        // by itself, as the console's does.
        ReportAppend(runner->report_path);
        ReportNote("detailed mode: nothing pressed for %u seconds after the report closed, "
                   "left by itself",
                   (unsigned)(UI_UNATTENDED_NANOSECONDS / 1000000000ull));
        ReportClose();
    }
    Ps3ScreenDown();
    return (int)ReportFailed();
}
