// SPDX-FileCopyrightText: Copyright 2026 Amberlith contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "wimsyref.h"

#ifdef __cplusplus
extern "C" {
#endif

/// What a run was asked to do, which is a few words in a file on the memory card and so belongs
/// somewhere the host build can check it with no card and no console.
///
/// The words, whole words only, in any order and any case, anything that is not a letter
/// separating them:
///
///   quick     run every suite and exit, which is what a script wants. Without it the run is
///             detailed: every suite, the report closed, then the cases on the screen.
///   detailed  the screen even when `quick` is there too, the same as holding X at launch.
///   images    a picture for every drawing case, passing ones included.
///   notime    no timing passes: each drawing suite runs once, and no line carries a time.
///   stress    the heavy variants too: cases that ask a machine for far more than a game in
///             one list, off by default because an emulator can die of one and take the rest
///             of the run with it.
///   fatal     changes nothing: every case runs, and one that ends the program is skipped on
///             the next launch (journal.h). Still read, so a mode file that has it keeps working,
///             and the mode line says what it does now.
///   retry     the cases on the crash list, which a machine's program ended inside before, run
///             again; one that runs to its end leaves the list. A case in the hang table stays
///             skipped until `hang` asks too.
///   hang      the cases in the hang table (hang.h), known to never return on a machine that
///             gets them wrong. Off by default. The start screen cannot turn this on.
///   unban     the cases the ban list (bans.h) bans on this run's machine run anyway, to see
///             whether they still end it. The start screen cannot turn this on.
///   nojournal nothing written between cases: no journal, so a crash costs the rest of the run.
///             For measuring what the journal costs, and for a card that must not be written.
///   deterministic every case on one thread of one core, for a run that must repeat exactly: the
///             work a case spreads over the machine's cores (cores.h) is done on the run's own
///             thread, and a case whose question is a second thread or another processor is
///             skipped as asked. Never the default: without it every case runs on every core the
///             frontend names. The start screen cannot turn this on.
///   browse    the browser (docs/UI.md) instead of the start screen, on its suites tab: a person
///             chooses, runs and reads one thing at a time. Only in a detailed run: beside quick it
///             is refused in the mode line, quick being a script's. Nothing pressed on its first
///             screen for UI_BROWSE_NANOSECONDS, a minute counted down on its foot, the program
///             leaves and says so.
///   noprogress no running screen while the suites run: the window keeps the screen before it,
///             as before there was one. For a machine whose window misbehaves while it draws.
///   nowindow  the mod opens no window of its own in the game's process (docs/Mod.md), and the
///             nvn suite's window cases are skipped as unavailable: the game keeps the screen. The
///             other frontends have their window whatever it says.
///   hooks     the console's services that a machine may answer in a game's own code (nn::fs,
///             nn::time, nn::pl, nn::ngc, nn::nsd) asked through the SDK's functions the program
///             exports, and not by IPC: the program opens neither fsp-srv nor time:u (hooks.h).
///             Read once, at the program's start, before the card is the C library's.
///   all       every family this build has but pad, which waits for a person, nvn, whose window
///             case runs only in a quick run from the file, demo, which is there to be watched,
///             music, which plays only when asked for, and pace, which wants the machine to
///             itself: one word for a run that needs nobody. pad, nvn, demo, music and pace named
///             beside it add theirs.
///   listen    before the audio family's cases, a sequence of sounds for a person to hear, and
///             the audio family with it.
///   cpu       a suite family: the processor's instructions, which run in every mode anyway, so
///             naming it alone is a run with no drawing and no network.
///   graphics  another; see below.
///   fs        another: reads from the memory card through the file system service, timed.
///   audio     another: the audio renderer, recorded through its own effects and sinks. It
///             makes sound, so it runs only when named or with `listen`.
///   display   another: the display service's buffer producer, on a layer of its own. It runs only
///             when named until a console has shown what it answers.
///   kernel    another: the kernel's scheduler, threads of chosen priorities and cores with a
///             watchdog. It runs only when named until a console has shown its cases never hang.
///   video     another: the video image compositor, given input the processor wrote, and the
///             decoder, given VP9 jobs built from libvpx's test vectors. It runs only when
///             named until a console has shown its jobs never hang.
///   pad       another: a person presses each button the screen names and the run records what
///             arrived. It waits for a person, so it runs only when named.
///   service   another: commands a game sends to the system's services, each answer held to
///             reden's. It runs only when named until a console has shown what it answers.
///   net       another: the online services, nifm to friend, against the backend the file
///             sdmc:/amberlith/net names (see netref.h). On Android, the Java side's sockets and
///             names.
///   libc      another: the C library and what it asks of the system, the same cases on every
///             frontend: formatting, parsing, strings, libm, jumps, dates, then threads and the
///             clock, then sockets on loopback. On the console it runs only when named, so a run
///             that names none reports what it always did.
///   jni       another, Android's: native code and the Java runtime calling each other.
///   framework another, Android's: the framework's Java API an app calls, and its resources.
///   game      another: a scene that runs everything at once, as a game does, on every core the
///             program has, and times its frames. It runs only when named until a console has
///             run it.
///   demo      another: demos a person watches, each a frame loop of a graphics workload a game
///             runs (a fractal zoom drawn by a compute and a fragment program), every frame a
///             function of its number, chosen frames judged against the processor's answer and
///             every frame presented and timed. Only when named, and `all` leaves it out: a run
///             that does not name it makes no device, no frame and no answer for it.
///   music     another: the demos' music (music.h), each track rendered and held to the host's
///             samples, then played through the audio renderer and held to them again. Only when
///             named, and `all` leaves it out: outside it and the interactive mode the music
///             makes no thread, no voice and no sample.
///   pace      another: how fast the machine goes (paceref.h), the processor's loops on each
///             core, memory, a thread woken and a mutex passed, the counter and sleeps, the card
///             and the graphics unit, each timed several times over and none judged yet. Only
///             when named, and `all` leaves it out: its numbers want a machine doing nothing
///             else, and it adds two minutes to a run.
///   costonly  clean-room hardware cost-probe mode: runs only hardware cost probe steps (skipping
///             selfcheck, support, reference, audio, demos and all non-cost suites) with the
///             screen quiesced during measurement so nothing pollutes caches, timers or thermals.
///   costboth  runs clean-room hardware cost probes first while cold and unpolluted, flushes
///             their output, and then runs the conformance and benchmark suites.
///
/// Eight that are not words, and the game level's shape. `level=<n>`, a level of the game family's
/// Wimsy scene (wimsyref.h), a whole number from 0 to WIMSY_LEVELS - 1, one word a level: the run
/// draws each level named and none without one; anything else is refused and said in the mode
/// line with the levels in effect. `crowd=`, `parts=`, `submits=`, `ring=`, `binds=`,
/// `materials=`, `order=` and `textures=`, the game level's shape (WimsyShape): a value in the
/// key's range, or one of its words, the last good one in effect; anything else is refused and
/// said in the mode line with the value in effect (WimsyShapeRefusal), and the line says the
/// shape the run has, and that it is for level 5 when the run does not draw it. `vram=<MiB>`, the
/// graphics memory the machine has, as its runner read it, a whole number of MiB from 1 to
/// MODE_VRAM_MAX: with less than TEX8K_VRAM_MIB (tex8kref.h)
/// the tex8k suite's textures are not tried, each device's case skipped as unavailable; without
/// the word they run, as on the console; anything else is refused and said in the mode line with
/// the number in effect. `frames=<n>`, the frames the game scene and the demos run, a whole
/// number from 1 to MODE_FRAMES_MAX, MODE_FRAMES_DEFAULT without one; anything else is refused and said in the
/// mode line with the number in effect. `machine=<name>[@<version>]`, the machine the run is on as
/// the ban list names machines (BanMachineKnown), and its version when the runner knows it
/// (BanVersionValid): its lines then hold; a name the list does not know, or a version it cannot
/// be, is refused and said in the mode line with the machine in effect. And three with a name
/// after each: `label=<name>`, the name
/// of the folder the run's report goes in beside this build's hash (ModeRunFolder), so runs of one
/// build against two emulators keep apart; `baseline=<name>`, the baseline file this run's times go
/// into as a new sample, and `compare=<name>`, the one they are held to (baseline.h). A name runs
/// to the next space or line end; letters, digits, dot, dash and underscore, at most
/// MODE_LABEL_MAX, not starting with a dot. Anything else is refused and said in the mode line: a
/// refused label puts the run in the folder with no label, a refused baseline or compare name
/// leaves that out. `skip=<suite>`, as many as MODE_SKIPS_MAX, the suites whose cases the run
/// leaves out, each case a skip with the reason `asked` (report.h): a person's way to keep a suite
/// that harms the machine out of every run, where the crash list is the machine's own evidence. A
/// suite name is 1 to MODE_SKIP_NAME_MAX letters, digits and dashes, read in any case; anything
/// else, one past MODE_SKIPS_MAX, or a suite of the judge's (selfcheck, support, reference), which
/// every run runs, is refused and said in the mode line with the suites in effect.
///
/// Families choose which suites beyond the judge run. None named means every family this build has
/// but audio, demo, display, game, kernel, music, pace, pad, service and video. The judge itself
/// (selfcheck, support, reference) always runs, because no verdict below it can be believed without
/// it, and so does cpu, which needs no device. Any other word is reported and ignored, never fatal:
/// a file with a typo in it still gets a run, and a line in the report saying what was not
/// understood.

/// What the mode line says for the word `fatal`, which a new run's report and log carry once.
#define MODE_FATAL_SAID                                                                            \
    "the mode word fatal changes nothing now: every case runs, and one that ends the program is " \
    "skipped on the next launch"

/// What the mode line says for the word `deterministic`.
#define MODE_DETERMINISTIC_SAID                                                                    \
    "deterministic: every case on one thread of one core, and a case that asks a second thread "  \
    "or another processor skipped as asked"

/// The suite families, one bit each.
enum {
    MODE_FAMILY_GRAPHICS = 1u << 0,
    MODE_FAMILY_NET = 1u << 1,
    MODE_FAMILY_CPU = 1u << 2,
    MODE_FAMILY_FS = 1u << 3,
    MODE_FAMILY_AUDIO = 1u << 4,
    MODE_FAMILY_VIDEO = 1u << 5,
    MODE_FAMILY_PAD = 1u << 6,
    MODE_FAMILY_KERNEL = 1u << 7,
    MODE_FAMILY_DISPLAY = 1u << 8,
    MODE_FAMILY_SERVICE = 1u << 9,
    MODE_FAMILY_GAME = 1u << 10,
    MODE_FAMILY_NVN = 1u << 11,
    MODE_FAMILY_LIBC = 1u << 12,
    MODE_FAMILY_JNI = 1u << 13,
    MODE_FAMILY_FRAMEWORK = 1u << 14,
    MODE_FAMILY_DEMO = 1u << 15,
    MODE_FAMILY_MUSIC = 1u << 16,
    MODE_FAMILY_PACE = 1u << 17,
    MODE_FAMILY_CLOCKS = 1u << 18,
};

/// The families the console's build carries. A family named in the file and missing here is
/// reported, not run. Another frontend names its own (runner.h, RunnerFrontend).
#define MODE_FAMILIES_PRESENT                                                                     \
    ((uint32_t)(MODE_FAMILY_CPU | MODE_FAMILY_PAD | MODE_FAMILY_GRAPHICS | MODE_FAMILY_FS |      \
                MODE_FAMILY_KERNEL | MODE_FAMILY_DISPLAY | MODE_FAMILY_VIDEO |                     \
                MODE_FAMILY_AUDIO | MODE_FAMILY_SERVICE | MODE_FAMILY_NET | MODE_FAMILY_GAME |     \
                MODE_FAMILY_NVN | MODE_FAMILY_LIBC | MODE_FAMILY_DEMO | MODE_FAMILY_MUSIC |      \
                MODE_FAMILY_PACE | MODE_FAMILY_CLOCKS))

/// The console's families that run only when a word asks for them.
#define MODE_FAMILIES_ASKED                                                                       \
    ((uint32_t)(MODE_FAMILY_AUDIO | MODE_FAMILY_DISPLAY | MODE_FAMILY_KERNEL | MODE_FAMILY_VIDEO | \
                MODE_FAMILY_PAD | MODE_FAMILY_SERVICE | MODE_FAMILY_GAME | MODE_FAMILY_NVN |       \
                MODE_FAMILY_LIBC | MODE_FAMILY_DEMO | MODE_FAMILY_MUSIC | MODE_FAMILY_PACE |      \
                MODE_FAMILY_CLOCKS))

/// What runs when the file names no family.
#define MODE_FAMILIES_DEFAULT ((uint32_t)(MODE_FAMILIES_PRESENT & ~MODE_FAMILIES_ASKED))

/// The families the word `all` leaves out: pad waits for a person, nvn's window case runs only
/// while no screen of the program's is up, demo is there to be watched and adds seconds of frames
/// to a run that times everything else, the music makes nothing unless asked for by name, and
/// pace wants the machine to itself for two minutes, so each is a family to name on purpose.
#define MODE_FAMILIES_NOT_ALL                                                                     \
    ((uint32_t)(MODE_FAMILY_PAD | MODE_FAMILY_NVN | MODE_FAMILY_DEMO | MODE_FAMILY_MUSIC |       \
                MODE_FAMILY_PACE))

/// How much of the mode file is read: every word there is fits many times over. A longer file is
/// read to here and the report says so; a word the limit cuts in two is dropped, never quoted as
/// an unknown one, since it is not a word anybody wrote.
#define MODE_FILE_MAX 4096u

/// What was at the mode file's path.
typedef enum {
    MODE_SOURCE_NONE,
    MODE_SOURCE_FILE,
    /// A directory by that name, which is read as no file and said so.
    MODE_SOURCE_DIRECTORY,
} ModeSource;

/// Room for the words nobody understood, as the report line quotes them. More than this and
/// the list ends in "..." while the count stays exact.
#define MODE_UNKNOWN_TEXT_MAX 96u

/// The longest label, and the longest build hash a folder name keeps.
#define MODE_LABEL_MAX 32u
#define MODE_HASH_MAX 48u

/// The longest folder name ModeRunFolder makes, the separator included.
#define MODE_FOLDER_MAX (MODE_HASH_MAX + 1u + MODE_LABEL_MAX)

/// Room for every word ModeKey writes with all of them on, `frames=` and `vram=` at their widest,
/// `machine=` with a name and a version as long as they may be, MODE_SKIPS_MAX `skip=` words at
/// their longest, six `level=` words, every key of the game level's shape off its default at its
/// widest, `costboth`, `costonly`, `demo`, `deterministic`, `music` and `pace`: the support suite
/// holds the widest to it, and the journal's fields are sized from it (journal.h, JOURNAL_MODE_MAX).
#define MODE_KEY_MAX 520u

/// How many `skip=<suite>` words a mode file may have, and the longest suite name one takes: every
/// suite Amberlith has fits, the longest today twelve characters.
#define MODE_SKIPS_MAX 4u
#define MODE_SKIP_NAME_MAX 16u

/// A name a word carries after its sign, `baseline=<name>` or `compare=<name>`: the last good one,
/// or empty, and the last one refused, as written and cut to fit, for the mode line. A refusal
/// leaves an earlier good name alone.
typedef struct {
    char name[MODE_LABEL_MAX + 1u];
    bool was_refused;
    char refused[MODE_LABEL_MAX + 1u];
    bool refused_cut;
} ModeName;
/// The longest machine name and version `machine=` takes (bans.h), and how much of a refused one
/// the mode line quotes.
#define MODE_MACHINE_MAX 24u
#define MODE_MACHINE_VERSION_MAX 32u
#define MODE_MACHINE_QUOTED 64u
/// The game scene's frames without `frames=`, 10 seconds at 60 a second, and the most it takes,
/// ten minutes; and how much of a refused value the mode line quotes.
#define MODE_FRAMES_DEFAULT 600u
#define MODE_FRAMES_MAX 36000u
#define MODE_FRAMES_QUOTED 16u
/// How much of a refused `level=` value the mode line quotes.
#define MODE_LEVEL_QUOTED 8u
/// How much of a refused value of a key of the game level's shape the mode line quotes.
#define MODE_SHAPE_QUOTED 16u
/// The most `vram=` takes, a TiB in MiB, and how much of a refused value the mode line quotes.
#define MODE_VRAM_MAX 1048576u
#define MODE_VRAM_QUOTED 16u

typedef struct {
    /// What was at the path. Nothing changes with it but the line that says so.
    ModeSource source;
    /// The file went on past MODE_FILE_MAX and the rest was not read.
    bool longer;
    /// The word `quick`.
    bool quick;
    /// Present the cases on screen once every suite has finished.
    bool detailed;
    /// Held X at launch, which can only ever add the detailed mode.
    bool detailed_by_button;
    /// Write a picture for a passing case too, which is off by default because a green run
    /// would otherwise leave a hundred files nobody asked for.
    bool every_case;
    /// The word `notime`: each drawing suite runs once, with no warm-up and no rehearsals, so
    /// the run is the single pass it was before cases were timed.
    bool no_timing;
    /// The word `stress`: the heavy variants of the cases that have one.
    bool stress;
    /// The word `fatal`, which changes nothing a run does; the mode line says so.
    bool fatal;
    /// The word `retry`: the crash list's cases run again.
    bool retry;
    /// The word `hang`: the hang table's cases run.
    bool hang;
    /// The word `unban`: the cases the ban list bans on this machine run.
    bool unban;
    /// `machine=<name>[@<version>]`: the machine, empty when the file names none, and its version,
    /// empty when the word gives none. With several, the last good one.
    char machine[MODE_MACHINE_MAX + 1u];
    char machine_version[MODE_MACHINE_VERSION_MAX + 1u];
    /// The last `machine=` refused, as written and cut to fit, for the mode line; a refusal leaves
    /// an earlier good one alone.
    bool machine_was_refused;
    char machine_refused[MODE_MACHINE_QUOTED + 1u];
    bool machine_refused_cut;
    /// Why: a name the ban list does not know, or a version a machine cannot have.
    bool machine_refused_version;
    /// Asked for on the start screen rather than in the file, which the mode line says.
    bool retry_by_screen;
    /// The start screen changed what runs beyond retry: the families, the listening sequence,
    /// quick or notime. The mode line then says the mode was chosen there.
    bool chosen_on_screen;
    /// The start screen wrote these words into the mode file, for the launches after this one.
    bool saved_by_screen;
    /// The word `nojournal`: no journal, and no run that goes on after a crash.
    bool no_journal;
    /// The word `deterministic`: every case on one thread of one core.
    bool deterministic;
    /// The word `noprogress`: no running screen.
    bool no_progress;
    /// The word `nowindow`: the mod opens no window of its own.
    bool no_window;
    /// The word `browse`: the browser instead of the start screen, in a detailed run.
    bool browse;
    /// The word `hooks`: the services asked through the SDK's functions (hooks.h).
    bool hooks;
    /// The word `listen`: the listening sequence, and the audio family with it.
    bool listen;
    /// The word `costonly`: clean-room hardware cost probes only, skipping judge/audio/demos.
    bool cost_only;
    /// The word `costboth`: clean-room hardware cost probes first, then benchmarks and tests.
    bool cost_both;
    /// The family words in the file, whether or not this build has them.
    uint32_t families_named;
    /// The word `all`: every family the frontend has but MODE_FAMILIES_NOT_ALL, with the ones
    /// named beside it.
    bool all;
    /// How many words were not understood, and the first of them, space separated.
    uint32_t unknown_count;
    char unknown[MODE_UNKNOWN_TEXT_MAX];
    /// `label=<name>`: the name, or empty. With several, the last one the file has.
    char label[MODE_LABEL_MAX + 1u];
    /// The last `label=` refused, as written and cut to fit, for the mode line; empty when
    /// none was. A refused label leaves an earlier good one alone.
    bool label_was_refused;
    char label_refused[MODE_LABEL_MAX + 1u];
    bool label_refused_cut;
    /// `baseline=<name>`: this run's times go into sdmc:/amberlith/baseline/<name>.jsonl as a new
    /// sample. Like the label, it decides nothing the suites report, so it stays out of the key.
    ModeName baseline;
    /// `compare=<name>`: this run's times are held to that file's samples once the suites end.
    ModeName compare;
    /// `skip=<suite>`: the suites whose cases the run leaves out, lower case, each once, in the
    /// order of their names.
    uint32_t skip_count;
    char skip[MODE_SKIPS_MAX][MODE_SKIP_NAME_MAX + 1u];
    /// The last `skip=` refused, as written and cut to fit, for the mode line: a name no suite can
    /// have, with skip_refused_full a good one past MODE_SKIPS_MAX, or with skip_refused_judge a
    /// suite of the judge's, which every run runs. The ones before it stay.
    bool skip_was_refused;
    bool skip_refused_full;
    bool skip_refused_judge;
    char skip_refused[MODE_SKIP_NAME_MAX + 1u];
    bool skip_refused_cut;
    /// The game scene's and the demos' frames: `frames=<n>` when the file has a good one, the last
    /// of several, MODE_FRAMES_DEFAULT otherwise; and whether the file gave it.
    uint32_t frames;
    bool frames_named;
    /// The last `frames=` refused, as written and cut to fit, for the mode line. A refusal leaves
    /// an earlier good value alone; a good value after it clears it.
    bool frames_was_refused;
    char frames_refused[MODE_FRAMES_QUOTED + 1u];
    bool frames_refused_cut;
    /// `level=<n>`: the Wimsy scene's levels the file names, bit n for level n.
    uint32_t levels;
    /// The last `level=` refused, as written and cut to fit, for the mode line. A refusal leaves
    /// the levels named alone.
    bool level_was_refused;
    char level_refused[MODE_LEVEL_QUOTED + 1u];
    bool level_refused_cut;
    /// The game level's shape (wimsyref.h): each key's value, its default where the file names
    /// none, else the last good one; bit k for each key the file named; and bit k for each key
    /// whose last value was refused, as written and cut to fit, for the mode line.
    WimsyShape shape;
    uint32_t shape_named;
    uint32_t shape_refused;
    uint32_t shape_cut;
    char shape_quoted[WIMSY_SHAPE_KEYS][MODE_SHAPE_QUOTED + 1u];
    /// `vram=<MiB>`: the machine's graphics memory when the file has a good one, the last of
    /// several, and nought when it has none, which holds no texture back.
    uint32_t vram;
    /// The last `vram=` refused, as written and cut to fit, for the mode line. A refusal leaves
    /// an earlier good value alone; a good value after it clears it.
    bool vram_was_refused;
    char vram_refused[MODE_VRAM_QUOTED + 1u];
    bool vram_refused_cut;
} RunMode;

/// Reads the words in @p text. NULL means there was no file, which reads like an empty one.
RunMode ModeFromText(const char *text);

/// Reads what was found at the path: @p length bytes of @p text for a file, nothing otherwise.
/// @p longer says the file went on past those bytes, and then text[length] must be readable: it
/// is the first byte left out, and when a word runs on into it, the part of that word that was
/// read is dropped rather than read as whatever its first letters spell.
RunMode ModeFromFile(ModeSource source, const char *text, size_t length, bool longer);

/// Adds what the button held at launch asks for, which can only be the detailed mode.
RunMode ModeWithButton(RunMode mode, bool detailed_button_held);

/// ModeWithButton over ModeFromText, for the host cases.
RunMode ModeAtLaunch(const char *text, bool detailed_button_held);

/// Whether the launch has to ask the pad about the button at all: only when the file asked for
/// a quick run, since the button can do nothing but add the detailed mode.
bool ModeAsksPad(const RunMode *mode);

/// Whether the run opens the browser: the word `browse` in a detailed run.
bool ModeOpensBrowser(const RunMode *mode);

/// Whether this launch shows the unified bootsplash: a detailed run that has a window and is not
/// overridden by an automated headless mode (`quick` or `nowindow`).
bool ModeShowsBootsplash(const RunMode *mode);

/// Whether this launch shows the interactive two-choice launcher (Measure Costs / Benchmarks &
/// Tests / Both): a detailed run with a window that did not already choose `browse`, `costonly`
/// or `costboth` in the mode file.
bool ModeShowsLauncher(const RunMode *mode);

/// The families @p mode names among the @p present ones: its family words, and with `all` every
/// present family but MODE_FAMILIES_NOT_ALL. Nought when it names none.
uint32_t ModeFamiliesNamed(const RunMode *mode, uint32_t present);

/// Which of the @p present families to run: the console's, whose MODE_FAMILIES_ASKED run only
/// when named.
uint32_t ModeFamiliesToRun(const RunMode *mode, uint32_t present);

/// The same for a frontend whose families that run only when named are @p asked.
uint32_t ModeFamiliesToRunOf(const RunMode *mode, uint32_t present, uint32_t asked);

/// The one line the report carries about the mode, without the braces around it. Returns the
/// length written; the text is always terminated.
size_t ModeDescribe(char *out, size_t out_size, const RunMode *mode, uint32_t present);

/// The same for a frontend whose families that run only when named are @p asked.
size_t ModeDescribeOf(char *out, size_t out_size, const RunMode *mode, uint32_t present,
                      uint32_t asked);

/// The words that decide what a run reports, in one order, for the journal: a launch goes on
/// with a run only when the mode file still says the same. Quick and detailed are left out,
/// since they decide what happens after the report and not what is in it, and so is the label,
/// since it decides the folder the journal is in.
size_t ModeKey(char *out, size_t out_size, const RunMode *mode);

/// The mode file's words for @p mode, as the start screen saves them: quick when the run leaves
/// once the report closes, then the words ModeKey keeps, nojournal, noprogress, and the label.
/// Words the file
/// had and nobody understood are not written. Returns the length, or 0 with an empty string when
/// @p out is too small.
size_t ModeFormat(char *out, size_t out_size, const RunMode *mode);

/// What the journal's chosen record keeps of a mode the start screen chose: the word `screen`,
/// then the words ModeKey keeps, then quick when the run leaves once the report closes. Never
/// empty, since a choice that turned every word off is still a choice.
size_t ModeChosenWords(char *out, size_t out_size, const RunMode *mode);

/// The mode a launch going on with a run runs in: @p from_file with what the start screen chose
/// when the run began, as ModeChosenWords wrote it. Everything ModeKey keeps comes from the
/// choice, and quick with it; the label and the file's other words stay the file's. NULL or an
/// empty text changes nothing.
RunMode ModeWithChosen(RunMode from_file, const char *chosen);

/// What a new run's journal keeps of its mode: in @p run_key, the words its run record holds,
/// which a launch that goes on with it must find in the mode file, the screen's when it saved
/// them there and the file's otherwise; in @p chosen, ModeChosenWords when the run's mode is not
/// what those words and the file say, and an empty string when it is. @p from_file is the mode
/// as the file and the pad left it, @p mode as the start screen did.
void ModeJournalWords(char *run_key, size_t run_key_size, char *chosen, size_t chosen_size,
                      const RunMode *from_file, const RunMode *mode);

/// Whether @p label is one a folder can be named after: 1 to MODE_LABEL_MAX letters, digits,
/// dots, dashes and underscores, the first not a dot.
bool ModeLabelValid(const char *label);

/// The name of the folder a run's report, pictures and journal go in, under
/// sdmc:/amberlith/runs: the build's @p hash, and `_<label>` after it when the mode file has a
/// label. The hash keeps letters, digits, dots and dashes, every other character a dash, at
/// most MODE_HASH_MAX of them, and is `unknown` when it is empty or NULL; it has no underscore,
/// so the first one in a name is where the label starts. Returns the length, or 0 with an empty
/// string when @p out is too small.
size_t ModeRunFolder(char *out, size_t out_size, const char *hash, const RunMode *mode);

#ifdef __cplusplus
}
#endif
