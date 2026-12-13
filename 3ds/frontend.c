// SPDX-FileCopyrightText: Copyright 2026 Amberlith contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// The 3DS's frontend (docs/Frontends.md, docs/3DS.md): the engine as the console's and Android's
// run it, from sdmc:/amberlith, with the 3DS's steps: the judge, then the libc family whole, the C
// library (newlib, as the consoles'), libctru's threads and clock, and soc:U on loopback, the clocks
// family, and the kernel's own calls when the word kernel names them (ctrsvc.c). No screens
// to choose from: the top screen says which step runs, and a run leaves when its report is closed,
// whatever the mode file says.

// setenv, which ISO C leaves out
#define _POSIX_C_SOURCE 200809L

#include <3ds.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>

#include "ctrsvc.h"
#include "mode.h"
#include "platform.h"
#include "report.h"
#include "runner.h"
#include "screen.h"
#include "screens.h"
#include "tests/tests.h"

static void RunSupportSteps(void) {
    RunSupport();
    RunSupportPerf();
    RunSupportSettle();
}

// The judge first and always, as on every frontend; then the C library's cases, then the clocks
// family over the 3DS's time sources (platform_3ds.c), then the kernel's own calls (ctr-svc).
static const RunnerStep STEPS[] = {
    { "selfcheck", RunSelfcheck, 0, false, false },
    { "support", RunSupportSteps, 0, false, false },
    { "reference", RunReference, 0, false, false },
    { "libc", RunLibc, MODE_FAMILY_LIBC, false, true },
    { "system", RunSystem, MODE_FAMILY_LIBC, false, true },
    { "socket", RunSocket, MODE_FAMILY_LIBC, false, true },
    { "clocks", RunClocks, MODE_FAMILY_CLOCKS, false, true },
    { "ctr-svc", RunCtrSvc, MODE_FAMILY_KERNEL, false, true },
};

static struct {
    RunnerFrontend frontend;
    Runner runner;
    char heading[96];
    uint32_t benchmark_steps;
    bool benchmark_quick;
    bool benchmark_detailed;
    bool benchmark_progress;
} g_frontend_3ds = {
    .frontend = {
        .root = "sdmc:/amberlith",
        .version = AMBERLITH_VERSION,
        .build = AMBERLITH_BUILD,
        .hash = AMBERLITH_HASH,
        .steps = STEPS,
        .step_count = sizeof(STEPS) / sizeof(STEPS[0]),
        .present = (uint32_t)(MODE_FAMILY_LIBC | MODE_FAMILY_CLOCKS | MODE_FAMILY_KERNEL),
        .asked = 0u,
    },
};

static void CtrStartBenchmarkProgress(void) {
    if (g_frontend_3ds.benchmark_progress) {
        ScreensProgressBegin(CtrScreen(), g_frontend_3ds.heading,
                             g_frontend_3ds.runner.run_directory, g_frontend_3ds.benchmark_steps,
                             g_frontend_3ds.benchmark_quick, g_frontend_3ds.benchmark_detailed);
        (void)ReportSetWatcher(ScreensProgressWatch);
    }
}

// The main thread's stack, which libctru's start takes from this name: the judge's support cases
// keep large records on it, past the 32 KiB a 3DSX gets, as the other frontends' 1 MiB and more
// hold them.
u32 __stacksize__ = 4u * 1024u * 1024u;

// libctru starts each thread with the VFP in its fast mode, FPSCR 0x03000000: denormals flushed to
// zero and every NaN the default one. The engine's floats are IEEE's, as on the other machines:
// round to nearest, denormals kept, so main sets FPSCR to 0 before the judge runs.
static void UseIeeeFloats(void) {
    __asm__ volatile("vmsr fpscr, %0" : : "r"(0u));
}

static void Progress(uint32_t number, const char *name, bool timed) {
    printf("%2lu %s\n", (unsigned long)number, name);
    ScreensProgressStep(number, name, timed);
}

int main(void) {
    UseIeeeFloats();
    gfxInitDefault();
    Runner *const runner = &g_frontend_3ds.runner;
    // The root and its scratch folder: the C library's place for temporary files, which the
    // support suite writes its checks in, since the 3DS has no /tmp
    mkdir(g_frontend_3ds.frontend.root, 0777);
    mkdir("sdmc:/amberlith/tmp", 0777);
    setenv("TMPDIR", "sdmc:/amberlith/tmp", 1);
    if (!RunnerInit(runner, &g_frontend_3ds.frontend)) {
        static const char said[] = "amberlith: the runner refused sdmc:/amberlith";
        PlatformLog(said, sizeof(said) - 1u);
        gfxExit();
        return 1;
    }
    const RunMode from_file = RunnerModeFromFile(runner->mode_path);
    RunnerPlan(runner, &from_file);
    RunMode mode = RunnerModeAtStart(runner, &from_file);
    snprintf(g_frontend_3ds.heading, sizeof(g_frontend_3ds.heading), "Amberlith %s (%s)",
             AMBERLITH_VERSION, AMBERLITH_BUILD);
    const ScreenBackend *const screen = CtrScreen();
    // Bottom screen keeps text log in interactive GUI mode; quick headless mode uses top console.
    consoleInit(mode.detailed ? GFX_BOTTOM : GFX_TOP, nullptr);
    printf("Amberlith %s (%s)\n", AMBERLITH_VERSION, AMBERLITH_HASH);
    if (JournalPlanAsks(&runner->plan, mode.detailed)) {
        ScreensAskToGoOn(screen, runner, &mode, g_frontend_3ds.heading);
        if (runner->plan.start == JOURNAL_FRESH) {
            mode = from_file;
        }
    }
    RunnerOpen(runner, &mode);
    if (runner->plan.start == JOURNAL_FRESH) {
        const RunMode asked = mode;
        if (ModeShowsBootsplash(&mode)) {
            const UiSplashInfo splash = { AMBERLITH_VERSION, AMBERLITH_BUILD, "3DS", nullptr };
            (void)ScreensSplash(screen, &splash);
        }
        if (ModeShowsLauncher(&mode)) {
            const UiLaunchInfo linfo = { g_frontend_3ds.heading, "3DS",
                                         RunnerHasCostSteps(&g_frontend_3ds.frontend), false,
                                         false };
            UiLaunchState lchosen = { 0 };
            if (ScreensLauncher(screen, &linfo, UiLauncherOpen(&asked, &linfo), &lchosen)) {
                mode = UiLauncherApplyMode(lchosen.chosen, asked);
            }
        }
        RunnerBeginJournal(runner, &asked, &mode);
    }
    const uint32_t families = RunnerFamilies(runner, &mode);
    RunnerApplyMode(runner, &mode);
    ReportRetain(mode.detailed);
    const bool timing = !mode.no_timing;
    const uint32_t steps = RunnerCountSteps(&g_frontend_3ds.frontend, &mode, families);
    g_frontend_3ds.benchmark_steps =
        mode.cost_both ? RunnerCountNonCostSteps(&g_frontend_3ds.frontend, families) : steps;
    g_frontend_3ds.benchmark_quick = !mode.detailed;
    g_frontend_3ds.benchmark_detailed = mode.detailed;
    g_frontend_3ds.benchmark_progress = mode.detailed && !mode.no_progress;
    if (mode.cost_only || mode.cost_both) {
        if (mode.detailed) {
            (void)ScreensShowCostQuiet(screen, g_frontend_3ds.heading, "3DS");
        }
        RunnerStepsForMode(runner, &mode, families, timing, Progress, CtrStartBenchmarkProgress);
    } else {
        if (mode.detailed && !mode.no_progress) {
            ScreensProgressBegin(screen, g_frontend_3ds.heading, runner->run_directory, steps,
                                 false, true);
            (void)ReportSetWatcher(ScreensProgressWatch);
        }
        RunnerStepsForMode(runner, &mode, families, timing, Progress, nullptr);
    }
    (void)ReportSetWatcher(nullptr);
    ScreensProgressEnd();
    RunnerFinish(runner, &mode, timing);
    const int failed = (int)ReportFailed();
    printf("%d failed; the report is in %s\n", failed, runner->report_path);
    if (mode.detailed) {
        (void)ScreensResults(screen, ScreensIndexRun(g_frontend_3ds.heading));
    }
    CtrScreenDown();
    gfxExit();
    return failed;
}
