// SPDX-FileCopyrightText: Copyright 2026 Amberlith contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// The PS2's frontend (docs/Frontends.md, docs/PS2.md): the engine as the DS runs it, from the
// memory card's mc0:/AMBERLITH, with the PS2's steps: the judge, then the libc family's suites, the
// C library (ps2sdk's newlib) and its threads and clock, then the clocks family over the EE's time
// sources (platform_ps2.c). No screens to choose from: the screen says
// which step runs, and a run leaves when its report is closed, whatever the mode file says. Where
// the card takes no file, as in an emulator with no card, the report is on the serial port alone.

// setenv, which ISO C leaves out
#define _POSIX_C_SOURCE 200809L

#include <debug.h>
#include <loadfile.h>
#include <pthread.h>
#include <sifrpc.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>

#include "autotests/autotests.h"
#include "iop.h"
#include "mode.h"
#include "platform.h"
#include "report.h"
#include "runner.h"
#include "tests/tests.h"

static void RunSupportSteps(void) {
    RunSupport();
    RunSupportPerf();
    RunSupportSettle();
}

// The references of the suites the PS2 runs, the libc and clocks families' and ps2autotests': the
// others judge suites it has not.
static void RunReferenceSteps(void) {
    RunReferenceLibc();
    RunReferenceClocks();
    RunReferenceAutotests();
}

// The console's own suite, ps2autotests, its cpu area ported (docs/Autotests.md, "The port"): the
// EE's programs, then the IOP's, each a module the EE loads
static void RunPs2AutotestsCpu(void) {
    AtRun(AT_CPU, AT_CPU_COUNT);
    AtRunIop("ps2autotests", AT_IOP_CPU, AT_IOP_CPU_COUNT);
}

// Its kernel area, the IOP's programs: a suite of its own, since a suite has one family
static void RunPs2AutotestsKernel(void) {
    AtRunIop("ps2autotests-kernel", AT_IOP_KERNEL, AT_IOP_KERNEL_COUNT);
}

// The judge first and always, as on every frontend; then the C library's cases, then the IOP's,
// last, since its test module stays on the IOP. The socket suite waits for the network adapter's
// modules.
static const RunnerStep STEPS[] = {
    { "selfcheck", RunSelfcheck, 0, false, false },
    { "support", RunSupportSteps, 0, false, false },
    { "reference", RunReferenceSteps, 0, false, false },
    { "libc", RunLibc, MODE_FAMILY_LIBC, false, true },
    { "system", RunSystem, MODE_FAMILY_LIBC, false, true },
    { "clocks", RunClocks, MODE_FAMILY_CLOCKS, false, true },
    { "ps2autotests", RunPs2AutotestsCpu, MODE_FAMILY_CPU, false, true },
    { "ps2autotests-kernel", RunPs2AutotestsKernel, MODE_FAMILY_KERNEL, false, true },
    { "iop", RunPs2Iop, MODE_FAMILY_KERNEL, false, false },
};

static struct {
    RunnerFrontend frontend;
    Runner runner;
    // What the run's thread hands main to exit with: the failed cases, or 1 when it could not start
    int failed;
} g_frontend_ps2 = {
    .frontend = {
        .root = "mc0:/AMBERLITH",
        .version = AMBERLITH_VERSION,
        .build = AMBERLITH_BUILD,
        .hash = AMBERLITH_HASH,
        .steps = STEPS,
        .step_count = sizeof(STEPS) / sizeof(STEPS[0]),
        .present = (uint32_t)(MODE_FAMILY_LIBC | MODE_FAMILY_CLOCKS | MODE_FAMILY_CPU | MODE_FAMILY_KERNEL),
        .asked = 0u,
    },
};

static void Progress(uint32_t number, const char *name, bool timed) {
    scr_printf("%2lu %s\n", (unsigned long)number, name);
}

// The run, on a thread of its own: ps2sdk's link gives the main thread 128 KiB of stack, and the
// judge's journal checks keep up to 296 KiB in one frame (t_journal.c's CheckReading).
#define PS2_ENGINE_STACK (1024u * 1024u)

static void *Run(void *unused) {
    Runner *const runner = &g_frontend_ps2.runner;
    if (!RunnerInit(runner, &g_frontend_ps2.frontend)) {
        static const char said[] = "amberlith: the runner refused mc0:/AMBERLITH";
        PlatformLog(said, sizeof(said) - 1u);
        g_frontend_ps2.failed = 1;
        return nullptr;
    }
    const RunMode from_file = RunnerModeFromFile(runner->mode_path);
    RunnerPlan(runner, &from_file);
    // No screen to ask whether to go on with a run left in the middle: it goes on, as a quick run
    // does on the console.
    RunMode mode = RunnerModeAtStart(runner, &from_file);
    RunnerOpen(runner, &mode);
    if (runner->plan.start == JOURNAL_FRESH) {
        RunnerBeginJournal(runner, &from_file, &mode);
    }
    const uint32_t families = RunnerFamilies(runner, &mode);
    RunnerApplyMode(runner, &mode);
    if (runner->plan.start == JOURNAL_FRESH && mode.detailed) {
        ReportNote("detailed: the PS2's frontend has no screens, so the run leaves once its "
                   "report is closed, as a quick one does");
    }
    const bool timing = !mode.no_timing;
    RunnerStepsForMode(runner, &mode, families, timing, Progress, nullptr);
    RunnerFinish(runner, &mode, timing);
    g_frontend_ps2.failed = (int)ReportFailed();
    scr_printf("%d failed; the report is in %s\n", g_frontend_ps2.failed, runner->report_path);
    return nullptr;
}

// The IOP's modules the memory card's files need, from the console's ROM
static void LoadCardModules(void) {
    static const char *const MODULES[] = { "rom0:SIO2MAN", "rom0:MCMAN" };
    for (size_t i = 0; i < sizeof(MODULES) / sizeof(MODULES[0]); ++i) {
        const int loaded = SifLoadModule(MODULES[i], 0, nullptr);
        if (loaded < 0) {
            char said[96];
            const int length = snprintf(said, sizeof(said), "amberlith: the IOP took no %s (%d)",
                                        MODULES[i], loaded);
            PlatformLog(said, (size_t)length);
        }
    }
}

int main(void) {
    SifInitRpc(0);
    init_scr();
    scr_printf("Amberlith %s (%s)\n", AMBERLITH_VERSION, AMBERLITH_HASH);
    LoadCardModules();
    // The root and its scratch folder: the C library's place for temporary files, which the
    // support suite writes its checks in, since the PS2 has no /tmp
    mkdir(g_frontend_ps2.frontend.root, 0777);
    mkdir("mc0:/AMBERLITH/tmp", 0777);
    setenv("TMPDIR", "mc0:/AMBERLITH/tmp", 1);
    pthread_attr_t attributes;
    pthread_t thread;
    int made = pthread_attr_init(&attributes);
    if (made == 0) {
        made = pthread_attr_setstacksize(&attributes, PS2_ENGINE_STACK);
    }
    if (made == 0) {
        made = pthread_create(&thread, &attributes, Run, nullptr);
    }
    if (made != 0) {
        char said[96];
        const int length = snprintf(said, sizeof(said),
                                    "amberlith: no thread with a %u-byte stack for the run (%d)",
                                    PS2_ENGINE_STACK, made);
        PlatformLog(said, (size_t)length);
        return 1;
    }
    pthread_join(thread, nullptr);
    return g_frontend_ps2.failed;
}
