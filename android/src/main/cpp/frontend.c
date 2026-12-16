// SPDX-FileCopyrightText: Copyright 2026 Amberlith contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// Android's frontend (docs/Frontends.md, docs/Android.md): the engine runs here as it runs on the
// console, called from the activity's thread through Engine.nativeRun, with Android's steps: the
// judge, the libc family's cases every frontend runs, then Android's own, most of them Java cases
// that report through Engine.start and Engine.result. No screens: a run leaves when its report is
// closed, whatever the mode file says.

#include <jni.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "mode.h"
#include "platform.h"
#include "report.h"
#include "runner.h"
#include "soccost_android.h"
#include "tests/tests.h"

extern void AndroidSetLogSink(void (*sink)(const char *line, size_t length));

static struct {
    JNIEnv *env;
    jclass engine;
    jmethodID suite;
    jmethodID on_log;
    pthread_t thread;
    bool active;
    float display_refresh_hz;
} g_frontend;

static Runner g_runner;

static void ForwardLogLine(const char *line, size_t length) {
    (void)length;
    if (!g_frontend.active || g_frontend.on_log == NULL ||
        !pthread_equal(pthread_self(), g_frontend.thread)) {
        return;
    }
    JNIEnv *const env = g_frontend.env;
    if ((*env)->PushLocalFrame(env, 8) != 0) {
        (*env)->ExceptionClear(env);
        return;
    }
    jstring text = (*env)->NewStringUTF(env, line);
    if (text != NULL) {
        (*env)->CallStaticVoidMethod(env, g_frontend.engine, g_frontend.on_log, text);
    }
    if ((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionClear(env);
    }
    (*env)->PopLocalFrame(env, NULL);
}

/// Runs one Java suite: Engine.suite(name), which runs its cases through Engine.start and
/// Engine.result. An exception it lets out is a note, never a lost run: its cases that reported
/// are in the report, and the ones it did not reach are missing from it, which the note names.
static void RunJava(const char *name) {
    JNIEnv *const env = g_frontend.env;
    jstring suite = (*env)->NewStringUTF(env, name);
    (*env)->CallStaticVoidMethod(env, g_frontend.engine, g_frontend.suite, suite);
    (*env)->DeleteLocalRef(env, suite);
    if ((*env)->ExceptionCheck(env)) {
        jthrowable thrown = (*env)->ExceptionOccurred(env);
        (*env)->ExceptionClear(env);
        jclass of = (*env)->GetObjectClass(env, thrown);
        jmethodID text = (*env)->GetMethodID(env, of, "toString", "()Ljava/lang/String;");
        jstring said = text != NULL ? (jstring)(*env)->CallObjectMethod(env, thrown, text) : NULL;
        const char *chars = said != NULL ? (*env)->GetStringUTFChars(env, said, NULL) : NULL;
        ReportNote("suite %s: the Java suite threw %s, and its cases after that one are missing",
                   name, chars != NULL ? chars : "an exception that names nothing");
        if (chars != NULL) {
            (*env)->ReleaseStringUTFChars(env, said, chars);
        }
        (*env)->ExceptionClear(env);
    }
}

static void RunFramework(void) {
    RunJava("framework");
}
static void RunResources(void) {
    RunJava("resources");
}
static void RunNetJava(void) {
    RunJava("net");
}
static void RunJni(void) {
    RunJava("jni");
}
static void RunBionic(void) {
    RunJava("bionic");
}
static void RunGles(void) {
    RunJava("gles");
}
static void RunAdreno(void) {
    RunJava("adreno");
}
static void RunMali(void) {
    RunJava("mali");
}
static void RunSocCost(void) {
    AndroidSocCostSetContext(g_runner.run_directory, g_frontend.display_refresh_hz);
    RunAndroidSocCost();
}

static void RunSupportSteps(void) {
    RunSupport();
    RunSupportPerf();
    RunSupportSettle();
}

// The judge first and always, as on the console; then the libc family, the C library under every
// frontend, then bionic's own; then the graphics, net, jni and framework families, Android's.
static const RunnerStep STEPS[] = {
    { "selfcheck", RunSelfcheck, 0, false, false },
    { "support", RunSupportSteps, 0, false, false },
    { "reference", RunReference, 0, false, false },
    { "libc", RunLibc, MODE_FAMILY_LIBC, false, true },
    { "system", RunSystem, MODE_FAMILY_LIBC, false, true },
    { "socket", RunSocket, MODE_FAMILY_LIBC, false, true },
    { "bionic", RunBionic, MODE_FAMILY_LIBC, false, true },
    { "gles", RunGles, MODE_FAMILY_GRAPHICS, false, true },
    { "adreno", RunAdreno, MODE_FAMILY_GRAPHICS, false, true },
    { "mali", RunMali, MODE_FAMILY_GRAPHICS, false, true },
    { "net", RunNetJava, MODE_FAMILY_NET, false, true },
    { "jni", RunJni, MODE_FAMILY_JNI, false, true },
    { "framework", RunFramework, MODE_FAMILY_FRAMEWORK, false, true },
    { "resources", RunResources, MODE_FAMILY_FRAMEWORK, false, true },
    { "soccost", RunSocCost, MODE_FAMILY_PACE, false, true },
};

#define ANDROID_FAMILIES                                                                          \
    ((uint32_t)(MODE_FAMILY_LIBC | MODE_FAMILY_GRAPHICS | MODE_FAMILY_NET | MODE_FAMILY_JNI |      \
                MODE_FAMILY_FRAMEWORK | MODE_FAMILY_PACE))

static bool IsGpuProbeStep(const RunnerStep *step) {
    return strcmp(step->name, "adreno") == 0 || strcmp(step->name, "mali") == 0;
}

static bool IsCostProbeStep(const RunnerStep *step) {
    return strcmp(step->name, "adreno") == 0 || strcmp(step->name, "mali") == 0 ||
           strcmp(step->name, "soccost") == 0;
}

// Every non-pace family runs when the file names none; pace (soccost) runs when asked or via cost mode.
static RunnerFrontend g_android = {
    .version = AMBERLITH_VERSION,
    .build = AMBERLITH_BUILD,
    .hash = AMBERLITH_HASH,
    .steps = STEPS,
    .step_count = sizeof(STEPS) / sizeof(STEPS[0]),
    .present = ANDROID_FAMILIES,
    .asked = MODE_FAMILY_PACE,
    .is_cost_step = IsCostProbeStep,
};

static void ReportTier(const char *word, CheckTier *tier) {
    static const struct {
        const char *word;
        CheckTier tier;
    } TIERS[] = { { "none", CHECK_NONE },         { "exact", CHECK_EXACT },
                  { "ulp", CHECK_ULP },           { "position", CHECK_POSITION },
                  { "level", CHECK_LEVEL },       { "bound", CHECK_BOUND } };
    for (size_t i = 0; i < sizeof(TIERS) / sizeof(TIERS[0]); ++i) {
        if (strcmp(word, TIERS[i].word) == 0) {
            *tier = TIERS[i].tier;
            return;
        }
    }
    *tier = CHECK_NONE;
    ReportNote("bookkeeping: a Java case gave the tier \"%s\", which is none of none, exact, ulp, "
               "position, level or bound; its line says none",
               word);
}

/// What the device is, for the note after the mode line: Java's words, with what only the native
/// side knows.
static void NoteDevice(const char *java) {
#if defined(__aarch64__)
    static const char *const ABI = "arm64-v8a";
#elif defined(__x86_64__)
    static const char *const ABI = "x86_64";
#else
    static const char *const ABI = "another ABI";
#endif
    ReportNote("device: %s, native library %s, page size %ld", java, ABI, sysconf(_SC_PAGESIZE));
}

static bool InitFrontend(JNIEnv *env, jclass engine, jstring root, jstring tmp,
                         char *root_path, size_t root_path_size) {
    g_frontend.env = env;
    g_frontend.engine = engine;
    g_frontend.suite = (*env)->GetStaticMethodID(env, engine, "suite", "(Ljava/lang/String;)V");
    if (g_frontend.suite == NULL) {
        return false;
    }
    g_frontend.on_log = (*env)->GetStaticMethodID(env, engine, "onLogLine", "(Ljava/lang/String;)V");
    if ((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionClear(env);
        g_frontend.on_log = NULL;
    }
    g_frontend.thread = pthread_self();
    g_frontend.active = true;
    AndroidSetLogSink(ForwardLogLine);

    // The C library's place for temporary files, which the support suite writes its checks in:
    // the app's cache folder, the one an app may write without asking.
    const char *const tmp_chars = (*env)->GetStringUTFChars(env, tmp, NULL);
    setenv("TMPDIR", tmp_chars, 1);
    (*env)->ReleaseStringUTFChars(env, tmp, tmp_chars);
    const char *const root_chars = (*env)->GetStringUTFChars(env, root, NULL);
    const bool fits = strlen(root_chars) <= RUNNER_ROOT_MAX;
    snprintf(root_path, root_path_size, "%s", root_chars);
    (*env)->ReleaseStringUTFChars(env, root, root_chars);
    g_android.root = root_path;
    if (!fits || !RunnerInit(&g_runner, &g_android)) {
        char said[RUNNER_ROOT_MAX + 96u];
        snprintf(said, sizeof(said), "amberlith: the folder %s is longer than %u characters",
                 root_path, (unsigned)RUNNER_ROOT_MAX);
        PlatformLog(said, strlen(said));
        g_frontend.active = false;
        AndroidSetLogSink(NULL);
        return false;
    }
    return true;
}

JNIEXPORT jint JNICALL Java_org_scarletnx_amberlith_Engine_nativeRun(JNIEnv *env, jclass engine,
                                                                    jstring root, jstring tmp,
                                                                    jstring device) {
    static char root_path[RUNNER_ROOT_MAX + 1u];
    if (!InitFrontend(env, engine, root, tmp, root_path, sizeof(root_path))) {
        return -1;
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
            ReportNote("detailed: Android's frontend has no screens, so the run leaves once its "
                       "report is closed, as a quick one does");
        }
        const char *const device_chars = (*env)->GetStringUTFChars(env, device, NULL);
        NoteDevice(device_chars);
        (*env)->ReleaseStringUTFChars(env, device, device_chars);
    }
    const bool timing = !mode.no_timing;
    RunnerStepsForMode(&g_runner, &mode, families, timing, NULL, NULL);
    RunnerFinish(&g_runner, &mode, timing);
    g_frontend.active = false;
    AndroidSetLogSink(NULL);
    return (jint)ReportFailed();
}

JNIEXPORT jint JNICALL Java_org_scarletnx_amberlith_Engine_nativeRunGpuProbe(JNIEnv *env,
                                                                            jclass engine,
                                                                            jstring root,
                                                                            jstring tmp,
                                                                            jstring device) {
    static char root_path[RUNNER_ROOT_MAX + 1u];
    if (!InitFrontend(env, engine, root, tmp, root_path, sizeof(root_path))) {
        return -1;
    }

    const RunMode mode = ModeFromText("quick graphics label=gpu-probe nojournal");
    RunnerPlan(&g_runner, &mode);
    RunnerOpen(&g_runner, &mode);
    RunnerApplyMode(&g_runner, &mode);
    const char *const device_chars = (*env)->GetStringUTFChars(env, device, NULL);
    NoteDevice(device_chars);
    (*env)->ReleaseStringUTFChars(env, device, device_chars);
    RunnerStepsWhere(&g_runner, IsGpuProbeStep, false, NULL);
    RunnerFinish(&g_runner, &mode, false);
    g_frontend.active = false;
    AndroidSetLogSink(NULL);
    return (jint)ReportFailed();
}

JNIEXPORT void JNICALL Java_org_scarletnx_amberlith_Engine_nativeSetDisplayRefreshHz(
    JNIEnv *env, jclass engine, jfloat refresh_hz) {
    (void)env;
    (void)engine;
    g_frontend.display_refresh_hz = (float)refresh_hz;
}

JNIEXPORT jint JNICALL Java_org_scarletnx_amberlith_Engine_nativeRunCostProbe(JNIEnv *env,
                                                                              jclass engine,
                                                                              jstring root,
                                                                              jstring tmp,
                                                                              jstring device) {
    static char root_path[RUNNER_ROOT_MAX + 1u];
    if (!InitFrontend(env, engine, root, tmp, root_path, sizeof(root_path))) {
        return -1;
    }

    const RunMode mode = ModeFromText("quick graphics pace costonly label=cost-probe nojournal");
    RunnerPlan(&g_runner, &mode);
    RunnerOpen(&g_runner, &mode);
    RunnerApplyMode(&g_runner, &mode);
    const char *const device_chars = (*env)->GetStringUTFChars(env, device, NULL);
    NoteDevice(device_chars);
    (*env)->ReleaseStringUTFChars(env, device, device_chars);
    RunnerStepsWhere(&g_runner, IsCostProbeStep, false, NULL);
    RunnerFinish(&g_runner, &mode, false);
    g_frontend.active = false;
    AndroidSetLogSink(NULL);
    return (jint)ReportFailed();
}

JNIEXPORT jboolean JNICALL Java_org_scarletnx_amberlith_Engine_start(JNIEnv *env, jclass engine,
                                                                    jstring suite, jstring name) {
    (void)engine;
    const char *const s = (*env)->GetStringUTFChars(env, suite, NULL);
    const char *const n = (*env)->GetStringUTFChars(env, name, NULL);
    const bool runs = ReportStart(s, n);
    (*env)->ReleaseStringUTFChars(env, name, n);
    (*env)->ReleaseStringUTFChars(env, suite, s);
    return runs ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL Java_org_scarletnx_amberlith_Engine_result(JNIEnv *env, jclass engine,
                                                                 jstring suite, jstring name,
                                                                 jstring tier, jboolean passed,
                                                                 jstring detail) {
    (void)engine;
    const char *const s = (*env)->GetStringUTFChars(env, suite, NULL);
    const char *const n = (*env)->GetStringUTFChars(env, name, NULL);
    const char *const t = (*env)->GetStringUTFChars(env, tier, NULL);
    const char *const d = (*env)->GetStringUTFChars(env, detail, NULL);
    CheckTier claimed;
    ReportTier(t, &claimed);
    ReportCase(s, n, claimed, passed == JNI_TRUE, passed == JNI_TRUE ? NULL : d);
    (*env)->ReleaseStringUTFChars(env, detail, d);
    (*env)->ReleaseStringUTFChars(env, tier, t);
    (*env)->ReleaseStringUTFChars(env, name, n);
    (*env)->ReleaseStringUTFChars(env, suite, s);
}

JNIEXPORT void JNICALL Java_org_scarletnx_amberlith_Engine_skip(JNIEnv *env, jclass engine,
                                                               jstring suite, jstring name,
                                                               jstring detail) {
    (void)engine;
    const char *const s = (*env)->GetStringUTFChars(env, suite, NULL);
    const char *const n = (*env)->GetStringUTFChars(env, name, NULL);
    const char *const d = (*env)->GetStringUTFChars(env, detail, NULL);
    ReportSkip(s, n, REPORT_REASON_UNAVAILABLE, d);
    (*env)->ReleaseStringUTFChars(env, detail, d);
    (*env)->ReleaseStringUTFChars(env, name, n);
    (*env)->ReleaseStringUTFChars(env, suite, s);
}
