// SPDX-FileCopyrightText: Copyright 2026 Amberlith contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// The PS4's frontend (docs/Frontends.md, docs/PS4.md): the engine as the other frontends run it,
// from /data/amberlith, the folder a homebrew program may write, with the PS4's steps: the judge,
// then the libc family whole, the C library (OpenOrbis's musl over libkernel), its threads and
// clock and libkernel's sockets on loopback, then the clocks. Its cores are the ones the system
// lets the program run on, as libkernel answers. No screens yet: a run leaves when its report is
// closed, whatever the mode file says.

// setenv, which ISO C leaves out
#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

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

// The judge first and always, as on every frontend; then the C library's cases, then the clocks
// family over the PS4's time sources (platform_ps4.c).
static const RunnerStep STEPS[] = {
    { "selfcheck", RunSelfcheck, 0, false, false },
    { "support", RunSupportSteps, 0, false, false },
    { "reference", RunReference, 0, false, false },
    { "libc", RunLibc, MODE_FAMILY_LIBC, false, true },
    { "system", RunSystem, MODE_FAMILY_LIBC, false, true },
    { "socket", RunSocket, MODE_FAMILY_LIBC, false, true },
    { "clocks", RunClocks, MODE_FAMILY_CLOCKS, false, true },
};

/// The folder a homebrew program may write on the console, the root, and under it the C library's
/// place for temporary files, which the support suite writes its checks in.
#define PS4_ROOT "/data/amberlith"
#define PS4_TMP PS4_ROOT "/tmp"

static struct {
    RunnerFrontend frontend;
    Runner runner;
    // Whether the system refused when asked for the program's cores, with the errno, or the set it
    // answered, for the report
    bool cores_refused;
    int cores_errno;
    uint64_t cores_mask[2];
    // What the run's thread hands main to exit with: the failed cases, or 1 when it could not start
    int failed;
} g_frontend_ps4 = {
    .frontend = {
        .root = PS4_ROOT,
        .version = AMBERLITH_VERSION,
        .build = AMBERLITH_BUILD,
        .hash = AMBERLITH_HASH,
        .steps = STEPS,
        .step_count = sizeof(STEPS) / sizeof(STEPS[0]),
        .present = (uint32_t)(MODE_FAMILY_LIBC | MODE_FAMILY_CLOCKS),
        .asked = 0u,
    },
};

/// FreeBSD's cpuset_getaffinity, which libkernel exports (OpenOrbis's musl answers ENOSYS to
/// sched_getaffinity): the process's set, CPU_LEVEL_WHICH and CPU_WHICH_PID of the current one, in
/// FreeBSD 9's cpuset_t of 128 bits, the most its kernel takes.
int cpuset_getaffinity(int level, int which, int64_t id, size_t size, uint64_t *mask);
#define PS4_CPU_LEVEL_WHICH 3
#define PS4_CPU_WHICH_PID 2

/// The cores the system lets the program run on, as its affinity says: the Jaguar's eight less
/// those the system keeps. A refusal leaves nought, so the cases spread nothing, which the report
/// says with the errno.
static void AskCores(void) {
    uint64_t *const mask = g_frontend_ps4.cores_mask;
    const size_t size = sizeof(g_frontend_ps4.cores_mask);
    if (cpuset_getaffinity(PS4_CPU_LEVEL_WHICH, PS4_CPU_WHICH_PID, -1, size, mask) != 0) {
        g_frontend_ps4.cores_refused = true;
        g_frontend_ps4.cores_errno = errno;
        return;
    }
    uint32_t cores = 0;
    for (size_t i = 0; i < 2u; ++i) {
        for (uint64_t bits = mask[i]; bits != 0u; bits &= bits - 1u) {
            ++cores;
        }
    }
    g_frontend_ps4.frontend.cores = cores;
}

static void NoteCores(void) {
    const unsigned long long low = (unsigned long long)g_frontend_ps4.cores_mask[0];
    const unsigned long long high = (unsigned long long)g_frontend_ps4.cores_mask[1];
    if (g_frontend_ps4.cores_refused) {
        ReportNote("ps4: cpuset_getaffinity failed with errno %d (%s), so the cases spread their "
                   "work over no cores of their own",
                   g_frontend_ps4.cores_errno, strerror(g_frontend_ps4.cores_errno));
    } else if (g_frontend_ps4.frontend.cores == 0u) {
        ReportNote("ps4: cpuset_getaffinity answered an empty set, so the cases spread their work "
                   "over no cores of their own");
    } else {
        ReportNote("ps4: the system lets the program run on %lu cores, the set 0x%llx%016llx "
                   "(cpuset_getaffinity)",
                   (unsigned long)g_frontend_ps4.frontend.cores, high, low);
    }
}

static void Progress(uint32_t number, const char *name, [[maybe_unused]] bool timed) {
    printf("%2lu %s\n", (unsigned long)number, name);
}

// The run, on a thread of its own with a stack of a size this file sets: the judge's journal checks
// keep a few hundred KiB in one frame (t_journal.c's CheckReading).
#define PS4_ENGINE_STACK (1024u * 1024u)

static void *Run([[maybe_unused]] void *unused) {
    Runner *const runner = &g_frontend_ps4.runner;
    if (!RunnerInit(runner, &g_frontend_ps4.frontend)) {
        static const char said[] = "amberlith: the runner refused " PS4_ROOT;
        PlatformLog(said, sizeof(said) - 1u);
        g_frontend_ps4.failed = 1;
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
    NoteCores();
    if (runner->plan.start == JOURNAL_FRESH && mode.detailed) {
        ReportNote("detailed: the PS4's frontend has no screens yet, so the run leaves once its "
                   "report is closed, as a quick one does");
    }
    const bool timing = !mode.no_timing;
    RunnerStepsForMode(runner, &mode, families, timing, Progress, nullptr);
    RunnerFinish(runner, &mode, timing);
    g_frontend_ps4.failed = (int)ReportFailed();
    printf("%d failed; the report is in %s\n", g_frontend_ps4.failed, runner->report_path);
    return nullptr;
}

/// @p path made, when it is not there: a folder the system refuses goes on the log with its errno,
/// and the runner says what it cannot write under it.
static void MakeFolder(const char *path) {
    if (mkdir(path, 0777) != 0 && errno != EEXIST) {
        char said[160];
        const int length =
            snprintf(said, sizeof(said), "amberlith: mkdir %s failed with errno %d", path, errno);
        PlatformLog(said, (size_t)length);
    }
}

int main(void) {
    printf("Amberlith %s (%s)\n", AMBERLITH_VERSION, AMBERLITH_HASH);
    MakeFolder(PS4_ROOT);
    MakeFolder(PS4_TMP);
    setenv("TMPDIR", PS4_TMP, 1);
    AskCores();
    pthread_attr_t attributes;
    pthread_t thread;
    int made = pthread_attr_init(&attributes);
    if (made == 0) {
        made = pthread_attr_setstacksize(&attributes, PS4_ENGINE_STACK);
    }
    if (made == 0) {
        made = pthread_create(&thread, &attributes, Run, nullptr);
    }
    if (made != 0) {
        char said[96];
        const int length = snprintf(said, sizeof(said),
                                    "amberlith: no thread with a %u-byte stack for the run (%d)",
                                    PS4_ENGINE_STACK, made);
        PlatformLog(said, (size_t)length);
        return 1;
    }
    pthread_join(thread, nullptr);
    return g_frontend_ps4.failed;
}
