// SPDX-FileCopyrightText: Copyright 2026 Amberlith contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// A desktop's frontend (docs/Frontends.md, docs/Linux.md): the engine as the other frontends run
// it, from a terminal, with no window. The mode words come from the command line, which writes
// them to the mode file first, as Android's launcher does, or from the mode file as it is; the
// root is <data home>/amberlith (desktop.h), the report under runs/ as on the console's card.
// The steps: the judge, the libc family, the clocks over the C library's clocks, and the cost
// probes (soccost.h, the pace family's), which run when the words name pace or the cost mode
// (costonly, costboth). No screens: a run leaves once its report is closed.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "desktop.h"
#include "mode.h"
#include "platform.h"
#include "report.h"
#include "runner.h"
#include "soccost.h"
#include "tests/tests.h"

static Runner g_runner;

static void RunSupportSteps(void) {
    RunSupport();
    RunSupportPerf();
    RunSupportSettle();
}

static void RunSocCost(void) {
    SocCostRun(DesktopCostPlatform(), g_runner.run_directory);
}

// The judge first and always, as on every frontend; then the C library's cases, the clocks, and
// the cost probes when asked.
static const RunnerStep STEPS[] = {
    { "selfcheck", RunSelfcheck, 0, false, false },
    { "support", RunSupportSteps, 0, false, false },
    { "reference", RunReference, 0, false, false },
    { "libc", RunLibc, MODE_FAMILY_LIBC, false, true },
    { "system", RunSystem, MODE_FAMILY_LIBC, false, true },
    { "socket", RunSocket, MODE_FAMILY_LIBC, false, true },
    { "clocks", RunClocks, MODE_FAMILY_CLOCKS, false, true },
    { "soccost", RunSocCost, MODE_FAMILY_PACE, false, true },
};

static RunnerFrontend g_desktop = {
    .version = AMBERLITH_VERSION,
    .build = AMBERLITH_BUILD,
    .hash = AMBERLITH_HASH,
    .steps = STEPS,
    .step_count = sizeof(STEPS) / sizeof(STEPS[0]),
    .present = (uint32_t)(MODE_FAMILY_LIBC | MODE_FAMILY_CLOCKS | MODE_FAMILY_PACE),
    .asked = MODE_FAMILY_PACE,
};

static void Usage(FILE *to, const char *program) {
    fprintf(to,
            "Amberlith %s (%s)\n"
            "usage: %s [WORD...]\n"
            "  The words are the mode file's (docs/ModeFile.md): `quick all` runs every family that\n"
            "  needs nobody, a family's name runs that family, `costonly` the cost probes alone.\n"
            "  They are written to <data home>/amberlith/mode first; with none, that file is read\n"
            "  as it is. The report goes to <data home>/amberlith/runs/<build>/report.jsonl, the\n"
            "  data home $XDG_DATA_HOME or ~/.local/share.\n",
            AMBERLITH_VERSION, AMBERLITH_HASH, program);
}

/// The command line's words, joined by spaces, written to the mode file: false, said on standard
/// error, when they are longer than the file is read or the file cannot be written.
static bool WriteModeWords(int argc, char **argv, const char *path) {
    static char words[MODE_FILE_MAX + 1u];
    size_t used = 0u;
    for (int i = 1; i < argc; ++i) {
        const size_t length = strlen(argv[i]);
        if (used + length + 1u > MODE_FILE_MAX) {
            fprintf(stderr,
                    "amberlith: the words are longer than the %u bytes of a mode file that are "
                    "read; the run did not start\n",
                    (unsigned)MODE_FILE_MAX);
            return false;
        }
        memcpy(words + used, argv[i], length);
        used += length;
        words[used++] = i + 1 < argc ? ' ' : '\n';
    }
    FILE *const file = fopen(path, "w");
    if (file == NULL) {
        fprintf(stderr, "amberlith: the mode file %s cannot be written; the run did not start\n",
                path);
        return false;
    }
    const bool wrote = fwrite(words, 1u, used, file) == used;
    if (fclose(file) != 0 || !wrote) {
        fprintf(stderr, "amberlith: the mode file %s was not written whole; the run did not start\n",
                path);
        return false;
    }
    return true;
}

int main(int argc, char **argv) {
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            Usage(stdout, argv[0]);
            return 0;
        }
        if (argv[i][0] == '-') {
            fprintf(stderr, "amberlith: %s is no option; the arguments are mode words\n", argv[i]);
            Usage(stderr, argv[0]);
            return 2;
        }
    }
    printf("Amberlith %s (%s)\n", AMBERLITH_VERSION, AMBERLITH_HASH);

    static char home[RUNNER_ROOT_MAX + 64u];
    char why[RUNNER_ROOT_MAX + 160u];
    why[0] = '\0';
    if (!DesktopDataHome(home, sizeof(home), why, sizeof(why))) {
        fprintf(stderr, "amberlith: %s; the run did not start\n", why);
        return 2;
    }
    if (why[0] != '\0') {
        fprintf(stderr, "amberlith: %s\n", why);
    }
    static char root[RUNNER_ROOT_MAX + 80u];
    snprintf(root, sizeof(root), "%s/amberlith", home);
    if (strlen(root) > RUNNER_ROOT_MAX) {
        fprintf(stderr,
                "amberlith: the folder %s is %zu characters, longer than the %u a run's root may "
                "be; set XDG_DATA_HOME to a shorter one\n",
                root, strlen(root), (unsigned)RUNNER_ROOT_MAX);
        return 2;
    }
    char made[RUNNER_ROOT_MAX + 160u];
    if (!DesktopMakeFolders(root, made, sizeof(made))) {
        fprintf(stderr, "amberlith: %s; the run did not start\n", made);
        return 2;
    }
    g_desktop.root = root;
    g_desktop.cores = DesktopCores();
    if (!RunnerInit(&g_runner, &g_desktop)) {
        fprintf(stderr, "amberlith: the runner refused the folder %s\n", root);
        return 2;
    }
    if (argc > 1 && !WriteModeWords(argc, argv, g_runner.mode_path)) {
        return 2;
    }

    const RunMode from_file = RunnerModeFromFile(g_runner.mode_path);
    RunnerPlan(&g_runner, &from_file);
    // No screen to ask whether to go on with a run left in the middle: it goes on, as a quick run
    // does on the console.
    RunMode mode = RunnerModeAtStart(&g_runner, &from_file);
    RunnerOpen(&g_runner, &mode);
    if (g_runner.plan.start == JOURNAL_FRESH) {
        RunnerBeginJournal(&g_runner, &from_file, &mode);
    }
    const uint32_t families = RunnerFamilies(&g_runner, &mode);
    RunnerApplyMode(&g_runner, &mode);
    if (g_runner.plan.start == JOURNAL_FRESH) {
        if (mode.detailed) {
            ReportNote("detailed: the desktop's frontend has no screens, so the run leaves once "
                       "its report is closed, as a quick one does");
        }
        if (why[0] != '\0') {
            ReportNote("data home: %s", why);
        }
        DesktopNoteMachine();
    }
    const bool timing = !mode.no_timing;
    RunnerStepsForMode(&g_runner, &mode, families, timing, NULL, NULL);
    RunnerFinish(&g_runner, &mode, timing);
    const size_t failed = ReportFailed();
    printf("passed=%zu failed=%zu skipped=%zu crashed=%zu\nthe report is in %s\n", ReportPassed(),
           failed, ReportSkipped(), ReportCrashed(), g_runner.report_path);
    return failed == 0u ? 0 : 1;
}
