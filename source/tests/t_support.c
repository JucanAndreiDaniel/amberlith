// SPDX-FileCopyrightText: Copyright 2026 Amberlith contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// mkdtemp, for the host build's scratch directory below.
#ifndef __SWITCH__
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../check.h"
#include "../mode.h"
#include "../picture.h"
#include "../report.h"
#include "../runner.h"
#include "../tex8kref.h"
#include "../ui.h"
#include "../wimsyref.h"
#include "tests.h"

// The two things this program does around a verdict rather than to reach one: the picture it
// leaves beside a failing case, and the screen the detailed mode puts it on. Neither decides
// anything and no case here asks the hardware for anything, so every line is the none tier. It
// runs in both builds, because a writer that only ran inside an emulator is one nobody can check.

static const char *const SUITE = "support";

// Long enough for the scratch directory and any path under it, and both are bounded in the
// format so the compiler can see it.
#define FULL_PATH_MAX 320

// Small on purpose: eight by four is enough to tell a row from a column and to have a pixel
// each for the three verdicts, and small enough that every byte of every file written here can
// be compared by hand.
#define FIXTURE_WIDTH 8u
#define FIXTURE_HEIGHT 4u
#define FIXTURE_PIXELS (FIXTURE_WIDTH * FIXTURE_HEIGHT)

/// Its own corner to write into, and an absolute one: a path relative to the working directory
/// makes the binary run from anywhere else report a pile of failures that all blame the picture
/// writer for the same missing directory.
///
/// On the host, a fresh one per process: two host runs at once on one machine shared the fixed
/// name, and each swept away the other's pictures mid-check. The sweep at the end removes it.
static const char *Scratch(void) {
    static char path[FULL_PATH_MAX];
    if (path[0] == '\0') {
#ifdef __SWITCH__
        snprintf(path, sizeof(path), "sdmc:/amberlith/support-check");
#else
        const char *const base = getenv("TMPDIR");
        snprintf(path, sizeof(path), "%.200s/amberlith-support-check-XXXXXX",
                 base != NULL && base[0] != '\0' ? base : "/tmp");
        if (mkdtemp(path) == NULL) {
            // Unique enough to keep two runs apart, and the cases below say so if it is not
            // somewhere they can write.
            snprintf(path, sizeof(path), "%.200s/amberlith-support-check-%ld",
                     base != NULL && base[0] != '\0' ? base : "/tmp", (long)getpid());
        }
#endif
    }
    return path;
}

// The frame the layout cases compose into, at the size the console actually gives. Anything
// smaller and the key runs off the side, which is how the key's own case first passed while
// three of its four words were off the frame.
#define FRAME_WIDTH 1280u
#define FRAME_HEIGHT 720u

/// Why a case that needs a frame of the console's size skips on a machine whose memory cannot
/// hold one (the DS): the frame's size and bytes.
static const char *NoFrame(void) {
    static char said[80];
    snprintf(said, sizeof(said), "no memory for a %u by %u frame, %u bytes", FRAME_WIDTH,
             FRAME_HEIGHT, FRAME_WIDTH * FRAME_HEIGHT * 4u);
    return said;
}

// Every file this suite writes, so that it can take them away again. A passing suite that left
// a directory of pictures called "expected" beside the report would read, to anyone who found
// it, as exactly the stored reference this program does not have.
#define WRITTEN_MAX 8
static PicturePaths written[WRITTEN_MAX];
static size_t written_count;

static uint8_t fixture_got[FIXTURE_PIXELS * 4u];
static uint8_t fixture_expected[FIXTURE_PIXELS * 4u];
static uint8_t fixture_verdict[FIXTURE_PIXELS];

static bool Discard(const char *relative);

/// Builds the path this suite reads a file back through, and says whether it fitted.
///
/// One place, because the writer and the reader have to agree on the whole name: a reader that
/// cut a path short where the writer did not would go looking in the wrong place and report it
/// as a defect in the writer. Refused rather than truncated, for the same reason the root is.
static bool FullPath(char *out, size_t out_size, const char *relative) {
    const int wrote = snprintf(out, out_size, "%s/%s", Scratch(), relative);
    return wrote >= 0 && (size_t)wrote < out_size;
}

/// Keeps one set of paths for the sweep at the end.
static void Remember(const PicturePaths *paths) {
    if (written_count < WRITTEN_MAX) {
        written[written_count++] = *paths;
    }
}

/// Removes one file and says whether it is gone. Nothing to remove counts as gone.
static bool Discard(const char *relative) {
    if (relative[0] == '\0') {
        return true;
    }
    char full[FULL_PATH_MAX];
    if (!FullPath(full, sizeof(full), relative)) {
        return false;
    }
    return remove(full) == 0;
}

/// Whether anything this suite wrote is still there. The directories go too, youngest first,
/// because an empty one left behind is still a directory nobody can explain.
static bool SweepUp(void) {
    bool gone = true;
    for (size_t i = 0; i < written_count; ++i) {
        // Every one of the four, and no short circuit: a sweep that stopped at the first file
        // it could not remove would leave the rest behind and still be able to say so.
        gone = Discard(written[i].image) && gone;
        gone = Discard(written[i].expected) && gone;
        gone = Discard(written[i].diff) && gone;
        gone = Discard(written[i].raw) && gone;
    }

    char directory[FULL_PATH_MAX];
    if (FullPath(directory, sizeof(directory), "images/support")) {
        (void)rmdir(directory);
    }
    if (FullPath(directory, sizeof(directory), "images")) {
        (void)rmdir(directory);
    }
    (void)rmdir(Scratch());
    return gone;
}

/// What one PAM file turned out to hold.
typedef struct {
    bool parsed;
    unsigned width;
    unsigned height;
    unsigned depth;
    unsigned maxval;
    char tupltype[16];
    size_t payload;
    uint8_t bytes[FIXTURE_PIXELS * 4u];
} ParsedPam;

/// Reads a PAM back the way a stranger would: the header line by line, then exactly as many
/// bytes as the header says there are, and nothing taken on trust from whoever wrote it.
static void ParsePam(ParsedPam *out, const char *path) {
    memset(out, 0, sizeof(*out));
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return;
    }

    char line[64];
    if (fgets(line, sizeof(line), file) == NULL || strcmp(line, "P7\n") != 0) {
        fclose(file);
        return;
    }
    bool ended = false;
    while (fgets(line, sizeof(line), file) != NULL) {
        if (strcmp(line, "ENDHDR\n") == 0) {
            ended = true;
            break;
        }
        char word[16];
        unsigned value = 0;
        if (sscanf(line, "TUPLTYPE %15s", word) == 1) {
            snprintf(out->tupltype, sizeof(out->tupltype), "%s", word);
        } else if (sscanf(line, "WIDTH %u", &value) == 1) {
            out->width = value;
        } else if (sscanf(line, "HEIGHT %u", &value) == 1) {
            out->height = value;
        } else if (sscanf(line, "DEPTH %u", &value) == 1) {
            out->depth = value;
        } else if (sscanf(line, "MAXVAL %u", &value) == 1) {
            out->maxval = value;
        }
    }
    if (!ended) {
        fclose(file);
        return;
    }

    out->payload = fread(out->bytes, 1, sizeof(out->bytes), file);
    // One byte more than the header promised would mean the writer and the header disagree,
    // which is worse than a short file because nothing downstream would notice.
    const bool exact = out->payload == (size_t)out->width * out->height * out->depth &&
                       fgetc(file) == EOF;
    out->parsed = exact;
    fclose(file);
}

static size_t ReadWholeFile(const char *path, uint8_t *out, size_t out_size) {
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return 0;
    }
    const size_t read = fread(out, 1, out_size, file);
    fclose(file);
    return read;
}

/// Fills the fixture and hands back a picture whose verdicts are set by hand, so that what the
/// cases below check is the writer and not another suite's judgement.
static Picture *BuildFixture(PictureFormat format) {
    for (uint32_t i = 0; i < FIXTURE_PIXELS; ++i) {
        for (uint32_t channel = 0; channel < 4u; ++channel) {
            fixture_got[i * 4u + channel] = (uint8_t)(i * 4u + channel);
        }
    }
    Picture *const picture = PictureBegin(FIXTURE_WIDTH, FIXTURE_HEIGHT, format, fixture_got);
    if (picture == NULL) {
        return NULL;
    }
    for (uint32_t y = 0; y < FIXTURE_HEIGHT; ++y) {
        for (uint32_t x = 0; x < FIXTURE_WIDTH; ++x) {
            const uint32_t index = y * FIXTURE_WIDTH + x;
            uint8_t wanted[4];
            memcpy(wanted, fixture_got + index * 4u, 4u);
            PictureVerdict verdict = PICTURE_MATCHED;
            if (x == 1u && y == 0u) {
                wanted[0] = 0x99;
                verdict = PICTURE_WRONG;
            } else if (x == 2u && y == 0u) {
                // Different bytes and still accepted, which is what a tolerance looks like from
                // in here. The diff must not paint this red.
                wanted[3] = 0x77;
            } else if (x == 3u && y == 0u) {
                PictureSet(picture, x, y, NULL, PICTURE_UNJUDGED);
                continue;
            }
            PictureSet(picture, x, y, wanted, verdict);
        }
    }
    memcpy(fixture_expected, picture->expected, sizeof(fixture_expected));
    memcpy(fixture_verdict, picture->verdict, sizeof(fixture_verdict));
    return picture;
}

/// The naming decision on its own, which is where a case's evidence is either kept or lost.
static void CheckNames(void) {
    char first[96];
    char second[96];

    // Two names that agree for longer than a stem can hold. The stem gives characters up to
    // make room for its number rather than going back as the name the first one took.
    char long_a[200];
    char long_b[200];
    memset(long_a, 'x', 100);
    long_a[100] = '\0';
    memcpy(long_b, long_a, sizeof(long_a));
    snprintf(long_a + 100, sizeof(long_a) - 100u, " alpha");
    snprintf(long_b + 100, sizeof(long_b) - 100u, " beta");
    const bool got_first = PictureReserveName(first, sizeof(first), "names", long_a);
    const bool got_second = PictureReserveName(second, sizeof(second), "names", long_b);
    CHECK_TRUE(SUITE, "two names that agree for longer than a stem still get one each",
               CHECK_NONE,
               got_first && got_second && strcmp(first, second) != 0 &&
                   strlen(second) < sizeof(second),
               "\"%s\" against \"%s\"", first, second);

    // The same in the smallest buffer there is. What must not happen is the second call
    // answering with the name the first one took, whatever it has to give up to avoid it.
    char tiny_first[9];
    char tiny_second[9];
    const bool tiny_a = PictureReserveName(tiny_first, sizeof(tiny_first), "names", "abcdefghij");
    const bool tiny_b =
        PictureReserveName(tiny_second, sizeof(tiny_second), "names", "abcdefghij");
    CHECK_TRUE(SUITE, "a name with no room for its number gives characters up instead",
               CHECK_NONE,
               tiny_a && tiny_b && strcmp(tiny_first, tiny_second) != 0 &&
                   strlen(tiny_second) < sizeof(tiny_second),
               "\"%s\" against \"%s\"", tiny_first, tiny_second);

    // The pair that used to collide sideways. "foo expected" spells the file "foo" writes its
    // expectation into, so the second case's drawn picture landed on the first's expected one
    // while the first's line went on naming it.
    char plain[96];
    char derived[96];
    const bool got_plain = PictureReserveName(plain, sizeof(plain), "pair", "foo");
    const bool got_derived = PictureReserveName(derived, sizeof(derived), "pair", "foo expected");
    char plain_expected[128];
    snprintf(plain_expected, sizeof(plain_expected), "%s-expected", plain);
    CHECK_TRUE(SUITE, "a case named after another's expected picture does not land on it",
               CHECK_NONE,
               got_plain && got_derived && strcmp(derived, plain_expected) != 0 &&
                   strcmp(derived, plain) != 0,
               "\"%s\" writes \"%s\", and \"%s\" took \"%s\"", "foo", plain_expected,
               "foo expected", derived);

    // And the same the other way round, since either can be reported first.
    char first_derived[96];
    char then_plain[96];
    PictureReserveName(first_derived, sizeof(first_derived), "pair2", "bar diff");
    PictureReserveName(then_plain, sizeof(then_plain), "pair2", "bar");
    char then_diff[128];
    snprintf(then_diff, sizeof(then_diff), "%s-diff", then_plain);
    CHECK_TRUE(SUITE, "and not the other way round either", CHECK_NONE,
               strcmp(then_diff, first_derived) != 0,
               "\"bar\" writes \"%s\", and \"bar diff\" had taken \"%s\"", then_diff,
               first_derived);

    // A hundred cases spelling one name. Every one of them gets its own or is told no; what
    // must never happen is the hundredth being given the first one's.
    uint32_t reserved = 0;
    uint32_t repeats = 0;
    char taken[100][32];
    for (uint32_t i = 0; i < 100u; ++i) {
        char candidate[32];
        if (!PictureReserveName(candidate, sizeof(candidate), "crowd", "one name")) {
            continue;
        }
        for (uint32_t seen = 0; seen < reserved; ++seen) {
            if (strcmp(taken[seen], candidate) == 0) {
                ++repeats;
            }
        }
        snprintf(taken[reserved], sizeof(taken[0]), "%s", candidate);
        ++reserved;
    }
    // No repeat is the safety claim; fifty of them is the capacity one, so a ceiling lowered
    // back to a single digit fails here rather than quietly turning cases away.
    CHECK_TRUE(SUITE, "a hundred cases spelling one name never share a file", CHECK_NONE,
               repeats == 0u && reserved >= 50u,
               "%u of %u names came back already taken", (unsigned)repeats,
               (unsigned)reserved);
}

/// The longest root this program will take, exercised end to end.
///
/// The window between a root the writer accepts and a path the reader could hold was real: a
/// scratch directory long enough made eight cases fail and leave their files behind, every one
/// of them blaming the picture writer for a path the reader had cut short.
static void CheckTheLongestRoot(void) {
    char keep[PICTURE_PATH_MAX];
    snprintf(keep, sizeof(keep), "%s", PictureRoot());

    // Padded so the root is as long as one is allowed to be, wherever the scratch happens to
    // live. On a machine whose scratch is already that long there is nothing to pad and the
    // scratch itself is the longest root there is.
    char root[PICTURE_PATH_MAX];
    const size_t base = strlen(Scratch());
    const size_t want = sizeof(root) - 1u;
    if (base + 2u <= want) {
        memset(root, 'z', want);
        root[want] = '\0';
        memcpy(root, Scratch(), base);
        root[base] = '-';
#if PICTURE_NAME_MAX != 0
        // A name here is at most PICTURE_NAME_MAX bytes: the padding goes in names of that length,
        // each a level made here, and a slash at the very end would name nothing
        root[base] = '/';
        for (size_t at = base + 1u + PICTURE_NAME_MAX; at < want; at += PICTURE_NAME_MAX + 1u) {
            root[at] = '/';
        }
        if (root[want - 1u] == '/') {
            root[want - 1u] = '\0';
        }
        for (size_t at = base + 1u; root[at] != '\0'; ++at) {
            if (root[at] == '/') {
                root[at] = '\0';
                (void)mkdir(root, 0777);
                root[at] = '/';
            }
        }
#endif
    } else {
        snprintf(root, sizeof(root), "%s", Scratch());
    }

    bool parsed = false;
    PicturePaths paths;
    memset(&paths, 0, sizeof(paths));
    if (PictureSetRoot(root)) {
        Picture *const picture = BuildFixture(PICTURE_COLOUR);
        PictureFinish(SUITE, "a case at the longest root", "none", true, "", &paths);
        char full[FULL_PATH_MAX];
        ParsedPam back;
        const int wrote = snprintf(full, sizeof(full), "%s/%s", root, paths.image);
        if (picture != NULL && paths.image[0] != '\0' && wrote > 0 &&
            (size_t)wrote < sizeof(full)) {
            ParsePam(&back, full);
            parsed = back.parsed && back.width == FIXTURE_WIDTH;
        }
        // Taken away here rather than by the sweep, which only knows the ordinary scratch.
        for (size_t which = 0; which < 3u; ++which) {
            const char *const relative =
                which == 0u ? paths.image : (which == 1u ? paths.expected : paths.diff);
            if (relative[0] == '\0') {
                continue;
            }
            if (snprintf(full, sizeof(full), "%s/%s", root, relative) > 0) {
                (void)remove(full);
            }
        }
        snprintf(full, sizeof(full), "%s/images/support", root);
        (void)rmdir(full);
        snprintf(full, sizeof(full), "%s/images", root);
        (void)rmdir(full);
        if (strcmp(root, Scratch()) != 0) {
            (void)rmdir(root);
        }
#if PICTURE_NAME_MAX != 0
        // and the levels made above it, down to the scratch
        for (size_t at = strlen(root); at > base; --at) {
            if (root[at] == '/') {
                root[at] = '\0';
                (void)rmdir(root);
            }
        }
#endif
    }

    CHECK_TRUE(SUITE, "a root as long as one can be still reads back what it wrote", CHECK_NONE,
               parsed, "root of %u characters (its longest name %u bytes), image \"%s\"",
               (unsigned)strlen(root), (unsigned)PictureLongestName(root), paths.image);
    PictureSetRoot(keep);
}

/// A root too long to hold whole. Cutting one short makes a directory nobody named, and a root
/// that could not be written to can truncate into one that can, which would let the case that
/// reports "nowhere to write" pass while every case after it failed for that reason.
static void CheckRoot(void) {
    const char *const saved_root = PictureRoot();
    char keep[PICTURE_PATH_MAX];
    snprintf(keep, sizeof(keep), "%s", saved_root);

    char too_long[PICTURE_PATH_MAX + 64];
    memset(too_long, 'r', sizeof(too_long) - 1u);
    too_long[sizeof(too_long) - 1u] = '\0';
    const bool refused = !PictureSetRoot(too_long);
    const bool empty = PictureRoot()[0] == '\0';
#if PICTURE_NAME_MAX != 0
    // A name the storage would cut and not find again is refused as well, and the line says by what
    char long_name[PICTURE_PATH_MAX];
    snprintf(long_name, sizeof(long_name), "%.100s/%.*s", Scratch(), (int)(PICTURE_NAME_MAX + 1u),
             "nnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnn");
    const bool name_refused = !PictureSetRoot(long_name);
    CHECK_TRUE(SUITE, "a root with a name longer than the storage keeps is refused", CHECK_NONE,
               name_refused, "a name of %u bytes was taken, where the memory card keeps %u",
               (unsigned)PictureLongestName(long_name), (unsigned)PICTURE_NAME_MAX);
#endif

    Picture *const picture = BuildFixture(PICTURE_COLOUR);
    PicturePaths paths;
    PictureFinish(SUITE, "a case under a root that will not fit", "none", false, "", &paths);
    CHECK_TRUE(SUITE, "a root too long to hold whole is refused and nothing is written",
               CHECK_NONE,
               refused && empty && picture != NULL && paths.image[0] == '\0' &&
                   paths.diff[0] == '\0',
               "refused %d, root \"%s\", image \"%s\"", (int)refused, PictureRoot(),
               paths.image);

    CHECK_TRUE(SUITE, "a root that fits is taken", CHECK_NONE, PictureSetRoot(keep),
               "\"%s\" was refused", keep);
}

static void CheckNaming(void) {
    char stem[64];
    PictureStem(stem, sizeof(stem), "clear to opaque red");
    CHECK_TRUE(SUITE, "a case name becomes the file name it reads like", CHECK_NONE,
               strcmp(stem, "clear-to-opaque-red") == 0, "got \"%s\"", stem);

    PictureStem(stem, sizeof(stem), "  A fragment NEARER than 0.5 (passes!)  ");
    CHECK_TRUE(SUITE, "punctuation and case leave the file name alone", CHECK_NONE,
               strcmp(stem, "a-fragment-nearer-than-0-5-passes") == 0, "got \"%s\"", stem);

    PictureStem(stem, sizeof(stem), "...");
    CHECK_TRUE(SUITE, "a name with nothing usable in it still names a file", CHECK_NONE,
               strcmp(stem, "unnamed") == 0, "got \"%s\"", stem);
}

/// Returns false when this machine has nowhere to write, which every case below depends on.
static bool CheckWriting(void) {
    Picture *const picture = BuildFixture(PICTURE_COLOUR);
    if (picture == NULL) {
        ReportCase(SUITE, "a picture opens for a small target", CHECK_NONE, false,
                   "PictureBegin refused a target it should have taken");
        return false;
    }

    PicturePaths paths;
    PictureFinish(SUITE, "a colour picture", "none", true, "", &paths);
    Remember(&paths);

    // This fixture doubles as the probe. Named once, here, so that a corner of the card this
    // machine cannot write to, or one whose paths this suite cannot hold whole, is reported as
    // that rather than blamed on the writer eight more times.
    char probe[FULL_PATH_MAX];
    const bool writable = paths.image[0] != '\0';
    const bool readable = writable && FullPath(probe, sizeof(probe), paths.image);
    CHECK_TRUE(SUITE, "there is a corner of the memory card to write in and read back",
               CHECK_NONE, readable, "%s under %s",
               writable ? "the path is longer than this suite can hold" : "nothing was written",
               Scratch());
    if (!readable) {
        return false;
    }

    CHECK_TRUE(SUITE, "a picture is written where the line says it is", CHECK_NONE,
               strcmp(paths.image, "images/support/a-colour-picture.pam") == 0 &&
                   strcmp(paths.expected, "images/support/a-colour-picture-expected.pam") == 0 &&
                   strcmp(paths.diff, "images/support/a-colour-picture-diff.pam") == 0,
               "image \"%s\", expected \"%s\", diff \"%s\"", paths.image, paths.expected,
               paths.diff);
    CHECK_TRUE(SUITE, "a colour picture keeps no raw file beside it", CHECK_NONE,
               paths.raw[0] == '\0', "got \"%s\"", paths.raw);

    char full[FULL_PATH_MAX];
    ParsedPam parsed;
    ParsePam(&parsed, FullPath(full, sizeof(full), paths.image) ? full : "");
    CHECK_TRUE(SUITE, "the picture parses back as the image its header claims", CHECK_NONE,
               parsed.parsed && parsed.width == FIXTURE_WIDTH &&
                   parsed.height == FIXTURE_HEIGHT && parsed.depth == 4u &&
                   parsed.maxval == 255u && strcmp(parsed.tupltype, "RGB_ALPHA") == 0,
               "parsed=%d %ux%u depth %u maxval %u tupltype \"%s\", %u bytes",
               (int)parsed.parsed, parsed.width, parsed.height, parsed.depth, parsed.maxval,
               parsed.tupltype, (unsigned)parsed.payload);
    CHECK_TRUE(SUITE, "the picture holds the bytes the readback handed over", CHECK_NONE,
               parsed.parsed && memcmp(parsed.bytes, fixture_got, sizeof(fixture_got)) == 0,
               "first pixel %02x%02x%02x%02x, wanted %02x%02x%02x%02x", parsed.bytes[0],
               parsed.bytes[1], parsed.bytes[2], parsed.bytes[3], fixture_got[0], fixture_got[1],
               fixture_got[2], fixture_got[3]);

    ParsedPam wanted;
    ParsePam(&wanted, FullPath(full, sizeof(full), paths.expected) ? full : "");
    CHECK_TRUE(SUITE, "the expected picture holds what the judge expected", CHECK_NONE,
               wanted.parsed &&
                   memcmp(wanted.bytes, fixture_expected, sizeof(fixture_expected)) == 0,
               "parsed=%d, pixel one is %02x%02x%02x%02x, wanted %02x%02x%02x%02x",
               (int)wanted.parsed, wanted.bytes[4], wanted.bytes[5], wanted.bytes[6],
               wanted.bytes[7], fixture_expected[4], fixture_expected[5], fixture_expected[6],
               fixture_expected[7]);

    ParsedPam diff;
    ParsePam(&diff, FullPath(full, sizeof(full), paths.diff) ? full : "");
    uint8_t matched[3];
    uint8_t wrong[3];
    uint8_t unjudged[3];
    PictureDiffColour(PICTURE_MATCHED, matched);
    PictureDiffColour(PICTURE_WRONG, wrong);
    PictureDiffColour(PICTURE_UNJUDGED, unjudged);
    CHECK_TRUE(SUITE, "the diff picture is three colours deep and no more", CHECK_NONE,
               diff.parsed && diff.depth == 3u && strcmp(diff.tupltype, "RGB") == 0,
               "parsed=%d depth %u tupltype \"%s\"", (int)diff.parsed, diff.depth,
               diff.tupltype);
    // The case the whole idea rests on. Pixel two differs from its expectation in a byte and
    // was accepted anyway, which is what every tolerance in this suite looks like from in here.
    // A diff that compared the two images would paint it wrong and accuse a correct machine.
    CHECK_TRUE(SUITE, "the diff carries the judge's verdict, not a comparison of two images",
               CHECK_NONE,
               diff.parsed && memcmp(diff.bytes + 3u, wrong, 3u) == 0 &&
                   memcmp(diff.bytes + 6u, matched, 3u) == 0 &&
                   memcmp(diff.bytes + 9u, unjudged, 3u) == 0 &&
                   memcmp(diff.bytes + 0u, matched, 3u) == 0,
               "the four pixels read %02x%02x%02x %02x%02x%02x %02x%02x%02x %02x%02x%02x",
               diff.bytes[0], diff.bytes[1], diff.bytes[2], diff.bytes[3], diff.bytes[4],
               diff.bytes[5], diff.bytes[6], diff.bytes[7], diff.bytes[8], diff.bytes[9],
               diff.bytes[10], diff.bytes[11]);
    return true;
}

/// A picture with a hole in it: one pixel no judge ever looked at. It has to be visible, or a
/// compare loop that skipped a pixel would hand back a diff that quietly reads as accepted.
static void CheckAPixelNobodyLookedAt(void) {
    for (uint32_t i = 0; i < FIXTURE_PIXELS; ++i) {
        for (uint32_t channel = 0; channel < 4u; ++channel) {
            fixture_got[i * 4u + channel] = (uint8_t)(i * 4u + channel);
        }
    }
    Picture *const picture =
        PictureBegin(FIXTURE_WIDTH, FIXTURE_HEIGHT, PICTURE_COLOUR, fixture_got);
    for (uint32_t y = 0; y < FIXTURE_HEIGHT; ++y) {
        for (uint32_t x = 0; x < FIXTURE_WIDTH; ++x) {
            if (x == 4u && y == 1u) {
                continue;
            }
            PictureSet(picture, x, y, NULL, PICTURE_MATCHED);
        }
    }
    PicturePaths paths;
    PictureFinish(SUITE, "a picture with a hole", "none", true, "", &paths);
    Remember(&paths);

    char full[FULL_PATH_MAX];
    ParsedPam diff;
    ParsePam(&diff, FullPath(full, sizeof(full), paths.diff) ? full : "");
    uint8_t unset[3];
    uint8_t matched[3];
    PictureDiffColour((uint8_t)PICTURE_UNSET, unset);
    PictureDiffColour((uint8_t)PICTURE_MATCHED, matched);
    const size_t hole = ((size_t)1 * FIXTURE_WIDTH + 4u) * 3u;
    CHECK_TRUE(SUITE, "a pixel no judge looked at is not drawn as one it accepted", CHECK_NONE,
               diff.parsed && memcmp(diff.bytes + hole, unset, 3u) == 0 &&
                   memcmp(diff.bytes + hole - 3u, matched, 3u) == 0,
               "the hole reads %02x%02x%02x and its neighbour %02x%02x%02x",
               diff.bytes[hole], diff.bytes[hole + 1u], diff.bytes[hole + 2u],
               diff.bytes[hole - 3u], diff.bytes[hole - 2u], diff.bytes[hole - 1u]);
}

// A picture wider than the module's scratch holds, and of more pixels than its diff's does, so
// the diff is written in two loads.
#define OWN_WIDTH 130u
#define OWN_HEIGHT 130u
#define OWN_PIXELS (OWN_WIDTH * OWN_HEIGHT)
_Static_assert(OWN_WIDTH > PICTURE_MAX_DIMENSION &&
                   OWN_PIXELS > PICTURE_MAX_DIMENSION * PICTURE_MAX_DIMENSION,
               "the picture is larger than the scratch every way");
static uint8_t own_got[OWN_PIXELS * 4u];
static uint8_t own_expected[OWN_PIXELS * 4u];
static uint8_t own_verdicts[OWN_PIXELS];
static uint8_t own_file[OWN_PIXELS * 4u + 128u];

/// Whether the PAM at @p relative is OWN_WIDTH by OWN_HEIGHT of @p depth bytes a pixel holding
/// exactly @p want, or, with @p want NULL, hands its pixels back in @p pixels.
static bool OwnFileHolds(const char *relative, unsigned depth, const uint8_t *want,
                         const uint8_t **pixels) {
    char full[FULL_PATH_MAX];
    if (!FullPath(full, sizeof(full), relative)) {
        return false;
    }
    char header[96];
    const int header_length =
        snprintf(header, sizeof(header),
                 "P7\nWIDTH %u\nHEIGHT %u\nDEPTH %u\nMAXVAL 255\nTUPLTYPE %s\nENDHDR\n",
                 (unsigned)OWN_WIDTH, (unsigned)OWN_HEIGHT, depth, depth == 4u ? "RGB_ALPHA" : "RGB");
    const size_t payload = (size_t)OWN_PIXELS * depth;
    const size_t read = ReadWholeFile(full, own_file, sizeof(own_file));
    if (read != (size_t)header_length + payload ||
        memcmp(own_file, header, (size_t)header_length) != 0) {
        return false;
    }
    if (pixels != NULL) {
        *pixels = own_file + header_length;
    }
    return want == NULL || memcmp(own_file + header_length, want, payload) == 0;
}

/// A picture the judge keeps the expected pixels and verdicts of, as a suite with a target larger
/// than the scratch does: its three files hold every pixel, and the detailed mode keeps none of it.
static void CheckAPictureTheJudgeKeeps(void) {
    static const char *const NAME = "a picture the judge keeps itself is written whole, "
                                    "whatever its size, and not kept for the screens";
    for (uint32_t i = 0; i < OWN_PIXELS; ++i) {
        for (uint32_t channel = 0; channel < 4u; ++channel) {
            own_got[i * 4u + channel] = (uint8_t)(i * 7u + channel * 31u);
            own_expected[i * 4u + channel] = (uint8_t)(i * 5u + channel);
        }
        own_verdicts[i] = (uint8_t)PICTURE_MATCHED;
    }
    // One wrong pixel past what the diff's scratch holds in one load, and the last one unjudged.
    const uint32_t first_load = PICTURE_MAX_DIMENSION * PICTURE_MAX_DIMENSION;
    const uint32_t wrong_at = first_load + 116u;
    own_verdicts[wrong_at] = (uint8_t)PICTURE_WRONG;
    own_verdicts[OWN_PIXELS - 1u] = (uint8_t)PICTURE_UNJUDGED;
    const size_t kept_before = PictureCount();
    PictureRetain(true);
    const bool opened = PictureBeginOwn(OWN_WIDTH, OWN_HEIGHT, PICTURE_COLOUR, own_got,
                                        own_expected, own_verdicts) != NULL;
    PicturePaths paths;
    PictureFinish(SUITE, "a picture the judge keeps", "none", true, "", &paths);
    PictureRetain(false);
    Remember(&paths);
    const bool kept_none = PictureCount() == kept_before;
    const bool refused =
        PictureBeginOwn(OWN_WIDTH, OWN_HEIGHT, PICTURE_COLOUR, own_got, NULL, own_verdicts) ==
            NULL &&
        PictureBeginOwn(OWN_WIDTH, OWN_HEIGHT, PICTURE_COLOUR, own_got, own_expected, NULL) == NULL &&
        PictureBeginOwn(OWN_WIDTH, 0u, PICTURE_COLOUR, own_got, own_expected, own_verdicts) == NULL;
    const bool drawn = OwnFileHolds(paths.image, 4u, own_got, NULL);
    const bool expected = OwnFileHolds(paths.expected, 4u, own_expected, NULL);
    const uint8_t *diff = NULL;
    bool judged = OwnFileHolds(paths.diff, 3u, NULL, &diff);
    for (uint32_t i = 0; judged && i < OWN_PIXELS; ++i) {
        uint8_t colour[3];
        PictureDiffColour(own_verdicts[i], colour);
        judged = memcmp(diff + (size_t)i * 3u, colour, 3u) == 0;
    }
    CHECK_TRUE(SUITE, NAME, CHECK_NONE,
               opened && kept_none && refused && drawn && expected && judged,
               "opened %d, kept for the screens %d, a missing buffer refused %d; the drawn file "
               "right %d (\"%s\"), the expected %d, the diff %d with its wrong pixel at %u",
               (int)opened, (int)!kept_none, (int)refused, (int)drawn, paths.image, (int)expected,
               (int)judged, (unsigned)wrong_at);
}

static void CheckBitsAndCollisions(void) {
    Picture *picture = BuildFixture(PICTURE_BITS);
    PicturePaths paths;
    PictureFinish(SUITE, "a picture of bits", "none", true, "", &paths);
    Remember(&paths);
    CHECK_TRUE(SUITE, "a picture of bit patterns keeps the bytes beside it", CHECK_NONE,
               picture != NULL && strcmp(paths.raw, "images/support/a-picture-of-bits.bin") == 0,
               "got \"%s\"", paths.raw);

    char full[FULL_PATH_MAX];
    uint8_t raw[FIXTURE_PIXELS * 4u + 1u];
    const size_t read = FullPath(full, sizeof(full), paths.raw)
                            ? ReadWholeFile(full, raw, sizeof(raw))
                            : 0u;
    CHECK_TRUE(SUITE, "the raw file is every byte the target held and nothing more", CHECK_NONE,
               read == FIXTURE_PIXELS * 4u &&
                   memcmp(raw, fixture_got, FIXTURE_PIXELS * 4u) == 0,
               "read %u bytes of %u", (unsigned)read, (unsigned)(FIXTURE_PIXELS * 4u));

    // Two names that spell the same file name. One must not overwrite the other's evidence.
    picture = BuildFixture(PICTURE_COLOUR);
    PicturePaths first;
    PictureFinish(SUITE, "a name in two ways", "none", true, "", &first);
    Remember(&first);
    picture = BuildFixture(PICTURE_COLOUR);
    PicturePaths second;
    PictureFinish(SUITE, "A NAME, IN TWO WAYS!", "none", true, "", &second);
    Remember(&second);
    CHECK_TRUE(SUITE, "two case names that spell one file name get a file each", CHECK_NONE,
               picture != NULL && first.image[0] != '\0' &&
                   strcmp(first.image, second.image) != 0,
               "\"%s\" against \"%s\"", first.image, second.image);

    // With the default policy back on, a passing case writes nothing at all.
    PictureWriteEveryCase(false);
    picture = BuildFixture(PICTURE_COLOUR);
    PicturePaths quiet;
    PictureFinish(SUITE, "a passing case", "none", true, "", &quiet);
    CHECK_TRUE(SUITE, "a passing case leaves no picture unless one was asked for", CHECK_NONE,
               picture != NULL && quiet.image[0] == '\0' && quiet.expected[0] == '\0' &&
                   quiet.diff[0] == '\0' && quiet.raw[0] == '\0',
               "image \"%s\"", quiet.image);
}

static void CheckReportLine(void) {
    char line[REPORT_LINE_MAX];
    ReportBuildCaseLine(line, sizeof(line), "clear", "clear to opaque red", "exact", true, "",
                        NULL);
    CHECK_TRUE(SUITE, "a case with no picture reports the line it always did", CHECK_NONE,
               strcmp(line, "{\"type\":\"case\",\"suite\":\"clear\",\"name\":\"clear to opaque "
                            "red\",\"tier\":\"exact\",\"result\":\"pass\",\"detail\":\"\"}") == 0,
               "%.480s", line);

    PicturePaths paths;
    memset(&paths, 0, sizeof(paths));
    snprintf(paths.image, sizeof(paths.image), "images/clear/a.pam");
    snprintf(paths.diff, sizeof(paths.diff), "images/clear/a-diff.pam");
    ReportBuildCaseLine(line, sizeof(line), "clear", "a", "exact", false, "one wrong", &paths);
    CHECK_TRUE(SUITE, "a case with pictures names them at the end of its own line", CHECK_NONE,
               strcmp(line,
                      "{\"type\":\"case\",\"suite\":\"clear\",\"name\":\"a\",\"tier\":\"exact\","
                      "\"result\":\"fail\",\"detail\":\"one wrong\","
                      "\"image\":\"images/clear/a.pam\",\"diff\":\"images/clear/a-diff.pam\"}") ==
                   0,
               "%.480s", line);

    // Where the expected value comes from sits beside the tier, both claims about the comparison;
    // with none said, the line is the one it always was.
    char from[REPORT_LINE_MAX];
    ReportBuildTimedResultLine(from, sizeof(from), "astc", "an illegal block is the error colour",
                               "exact", ReportFromWord(REPORT_FROM_ASTCENC), "fail", NULL,
                               "one wrong", NULL, NULL);
    CHECK_TRUE(SUITE, "a case that says where its expected value comes from says it after its tier",
               CHECK_NONE,
               strcmp(from, "{\"type\":\"case\",\"suite\":\"astc\",\"name\":\"an illegal block "
                            "is the error colour\",\"tier\":\"exact\",\"expected_from\":"
                            "\"astcenc\",\"result\":\"fail\",\"detail\":\"one wrong\"}") == 0,
               "%.480s", from);

    // Every source has its word, the unsaid one none, so a word a reader does not know cannot
    // reach a line. A line takes what its case said, else its suite's row of source/origin.c, and
    // nothing when it compares nothing: a cpu case Unicorn agreed with and one it did not, a
    // service's reden and a judge suite, which has no row.
    static const char *const WORDS[REPORT_FROM_COUNT] = {
        NULL, "spec", "astcenc", "console", "driver", "reference", "emulator",
    };
    unsigned words_right = 0;
    for (unsigned i = 0; i < REPORT_FROM_COUNT; ++i) {
        const char *word = ReportFromWord((ReportFrom)i);
        words_right += (word == NULL && WORDS[i] == NULL) ||
                               (word != NULL && WORDS[i] != NULL && strcmp(word, WORDS[i]) == 0)
                           ? 1u
                           : 0u;
    }
    const struct {
        const char *suite;
        CheckTier tier;
        ReportFrom said;
        ReportFrom want;
    } ORIGINS[] = {
        { "cpu", CHECK_EXACT, REPORT_FROM_UNSAID, REPORT_FROM_REFERENCE },
        { "cpu", CHECK_EXACT, REPORT_FROM_SPEC, REPORT_FROM_SPEC },
        { "cpu", CHECK_NONE, REPORT_FROM_SPEC, REPORT_FROM_UNSAID },
        { "hwopus", CHECK_EXACT, REPORT_FROM_UNSAID, REPORT_FROM_EMULATOR },
        { "nvn", CHECK_EXACT, REPORT_FROM_DRIVER, REPORT_FROM_DRIVER },
        { "clear", CHECK_EXACT, REPORT_FROM_UNSAID, REPORT_FROM_SPEC },
        { "reference", CHECK_EXACT, REPORT_FROM_UNSAID, REPORT_FROM_UNSAID },
        { "no such suite", CHECK_EXACT, REPORT_FROM_UNSAID, REPORT_FROM_UNSAID },
    };
    char origin_wrong[160] = "";
    unsigned origins_right = 0;
    for (size_t i = 0; i < sizeof(ORIGINS) / sizeof(ORIGINS[0]); ++i) {
        const ReportFrom got = ReportOriginOf(ORIGINS[i].suite, ORIGINS[i].tier, ORIGINS[i].said);
        if (got == ORIGINS[i].want) {
            ++origins_right;
        } else if (origin_wrong[0] == '\0') {
            const char *gave = ReportFromWord(got);
            const char *want = ReportFromWord(ORIGINS[i].want);
            snprintf(origin_wrong, sizeof(origin_wrong), "; row %u (%s) gave %s, not %s",
                     (unsigned)i, ORIGINS[i].suite, gave != NULL ? gave : "none",
                     want != NULL ? want : "none");
        }
    }
    CHECK_TRUE(SUITE,
               "a line says what its case said its expected value comes from, else its suite's "
               "source, and nothing when it compares nothing",
               CHECK_NONE,
               words_right == REPORT_FROM_COUNT &&
                   origins_right == sizeof(ORIGINS) / sizeof(ORIGINS[0]),
               "%u of %u words right; %u of %u lines right%s", words_right,
               (unsigned)REPORT_FROM_COUNT, origins_right,
               (unsigned)(sizeof(ORIGINS) / sizeof(ORIGINS[0])), origin_wrong);

    // A case that could not ask is a result of its own and a count of its own: a skip read as
    // a pass would make a run where nothing was asked look green. Its reason is one word of a
    // few, beside the sentence; a crash is counted apart from every other skip.
    char skip[REPORT_LINE_MAX];
    ReportBuildResultLine(skip, sizeof(skip), "acc", "the token", "none", "skip",
                          ReportReasonWord(REPORT_REASON_NOT_CONFIGURED),
                          "needs an online session", NULL);
    char summary[160];
    ReportBuildSummaryLine(summary, sizeof(summary), 3, 1, 2, 4);
    CHECK_TRUE(SUITE, "a skip is its own result and the summary counts it apart", CHECK_NONE,
               strcmp(skip, "{\"type\":\"case\",\"suite\":\"acc\",\"name\":\"the token\","
                            "\"tier\":\"none\",\"result\":\"skip\",\"reason\":\"not "
                            "configured\",\"detail\":\"needs an online session\"}") == 0 &&
                   strcmp(summary, "{\"type\":\"summary\",\"passed\":3,\"failed\":1,"
                                   "\"skipped\":2,\"crashed\":4}") == 0,
               "skip %.200s; summary %.100s", skip, summary);

    CHECK_TRUE(SUITE, "a run under way says its report is still open", CHECK_NONE,
               ReportIsOpen(),
               "the detailed mode asks this before it presents, and it answered no");

    // Every buffer size from too small for anything up to comfortable. What a reader cannot
    // survive is a line that stops inside a string: the brace never arrives, the quote count is
    // odd, and the parse error lands on the file rather than on the line.
    PicturePaths full;
    memset(&full, 0, sizeof(full));
    snprintf(full.image, sizeof(full.image), "images/clear/a-rather-long-case-name-here.pam");
    snprintf(full.expected, sizeof(full.expected),
             "images/clear/a-rather-long-case-name-here-expected.pam");
    snprintf(full.diff, sizeof(full.diff), "images/clear/a-rather-long-case-name-here-diff.pam");
    snprintf(full.raw, sizeof(full.raw), "images/clear/a-rather-long-case-name-here.bin");

    uint32_t unreadable = 0;
    uint32_t first_bad_size = 0;
    for (size_t size = 2; size <= 400u; ++size) {
        char small[401];
        memset(small, 'x', sizeof(small));
        ReportBuildCaseLine(small, size, "clear", "a case with a longish name", "exact", false,
                            "a detail with \"a quote\" in it", &full);
        const size_t length = strlen(small);
        uint32_t quotes = 0;
        for (size_t i = 0; i < length; ++i) {
            if (small[i] == '"' && (i == 0 || small[i - 1] != '\\')) {
                ++quotes;
            }
        }
        const bool shaped = length == 0u || (small[0] == '{' && small[length - 1u] == '}');
        if (!shaped || (quotes % 2u) != 0u || length >= size) {
            if (unreadable == 0u) {
                first_bad_size = (uint32_t)size;
            }
            ++unreadable;
        }
    }
    CHECK_TRUE(SUITE, "a line too big for its buffer comes back whole or not at all", CHECK_NONE,
               unreadable == 0u, "%u of 399 sizes came back unreadable, the first at %u bytes",
               (unsigned)unreadable, (unsigned)first_bad_size);

    // And the buffer a case actually gets is big enough for the longest line a case can make,
    // which is the margin the line above only has to fall back on when something is wrong.
    char longest[REPORT_LINE_MAX];
    char big_name[200];
    char big_detail[700];
    memset(big_name, 'n', sizeof(big_name) - 1u);
    big_name[sizeof(big_name) - 1u] = '\0';
    memset(big_detail, 'd', sizeof(big_detail) - 1u);
    big_detail[sizeof(big_detail) - 1u] = '\0';
    PicturePaths longest_paths;
    memset(&longest_paths, 0, sizeof(longest_paths));
    memset(longest_paths.image, 'i', PICTURE_PATH_MAX - 1u);
    memcpy(longest_paths.expected, longest_paths.image, PICTURE_PATH_MAX);
    memcpy(longest_paths.diff, longest_paths.image, PICTURE_PATH_MAX);
    memcpy(longest_paths.raw, longest_paths.image, PICTURE_PATH_MAX);
    const size_t written = ReportBuildCaseLine(longest, sizeof(longest), big_name, big_name,
                                               "position", false, big_detail, &longest_paths);
    CHECK_TRUE(SUITE, "the longest line a case can make still fits the buffer it is given",
               CHECK_NONE,
               written > 1u && written < sizeof(longest) && longest[written - 1u] == '}',
               "%u bytes of %u, ending in '%c'", (unsigned)written, (unsigned)sizeof(longest),
               written > 0u ? longest[written - 1u] : '?');
}

// The navigation between the screens, and the screens themselves, are checked in t_screens.c;
// what is left here is what happens before and after them: the launch and the mode file.
static void CheckLabel(void);
static void CheckFrames(void);
static void CheckLevels(void);
static void CheckShape(void);
static void CheckVram(void);
static void CheckMachine(void);
static void CheckSkipWord(void);
static void CheckAllWord(void);
static void CheckDemoWord(void);
static void CheckHooksWord(void);
static void CheckWidestMode(void);
static void CheckFrontendFamilies(void);
static void CheckRunnerRoot(void);
static void CheckOldRoot(void);

static void CheckLaunchAndMode(void) {
    // The pad is waited for until it answers, and no longer.
    CHECK_TRUE(SUITE, "the pad is waited for until it answers and then not at all", CHECK_NONE,
               UiWaitsForPad(0, false) && !UiWaitsForPad(0, true) &&
                   !UiWaitsForPad(UI_PAD_WAIT_FRAMES, false),
               "waits at nought %d, with a pad %d, at the ceiling %d",
               (int)UiWaitsForPad(0, false), (int)UiWaitsForPad(0, true),
               (int)UiWaitsForPad(UI_PAD_WAIT_FRAMES, false));

    // Once the report is closed, a detailed screen nobody presses anything on is not waited on
    // for ever: ten seconds, counted down in whole seconds, and a press ends the count for good.
    const uint64_t second = 1000000000ull;
    const uint64_t limit = UI_UNATTENDED_NANOSECONDS;
    const bool timer_right =
        limit == 10u * second && !UiLeavesUnattended(0, false) &&
        !UiLeavesUnattended(limit - 1u, false) && UiLeavesUnattended(limit, false) &&
        !UiLeavesUnattended(limit * 100u, true) && UiUnattendedSecondsLeft(0, false) == 10u &&
        UiUnattendedSecondsLeft(1u, false) == 10u &&
        UiUnattendedSecondsLeft(9u * second, false) == 1u &&
        UiUnattendedSecondsLeft(9u * second + 1u, false) == 1u &&
        UiUnattendedSecondsLeft(limit, false) == 0u && UiUnattendedSecondsLeft(0, true) == 0u;
    CHECK_TRUE(SUITE, "the detailed screen leaves by itself when nothing is pressed", CHECK_NONE,
               timer_right,
               "limit %llu ns; leaves at the limit %d, just before %d, pressed long after %d; "
               "seconds left at nought %u, at nine %u",
               (unsigned long long)limit, (int)UiLeavesUnattended(limit, false),
               (int)UiLeavesUnattended(limit - 1u, false),
               (int)UiLeavesUnattended(limit * 100u, true),
               (unsigned)UiUnattendedSecondsLeft(0, false),
               (unsigned)UiUnattendedSecondsLeft(9u * second, false));

    // Holding the button is the other way in, and it can only ever add the detailed mode. It
    // matters only on a card that says quick, which is the only time the pad is asked.
    const RunMode held_quick = ModeAtLaunch("quick", true);
    const RunMode held_none = ModeAtLaunch(NULL, true);
    CHECK_TRUE(SUITE, "holding the button asks for the detailed mode and never cancels it",
               CHECK_NONE,
               held_quick.detailed && held_quick.detailed_by_button &&
                   !ModeAtLaunch("quick", false).detailed && held_none.detailed &&
                   !held_none.detailed_by_button &&
                   ModeAtLaunch("quick detailed", false).detailed &&
                   ModeAtLaunch("quick images", true).every_case &&
                   ModeAsksPad(&(RunMode){ .detailed = false }) &&
                   !ModeAsksPad(&held_none),
               "the readings with the button held did not come out as they should");

    // The stress word turns the heavy variants on, and only it; the mode line says so last.
    {
        const RunMode plain = ModeFromText("quick");
        const RunMode heavy = ModeFromText("quick STRESS graphics");
        char said[REPORT_NOTE_MAX + 1] = "";
        ModeDescribe(said, sizeof(said), &heavy, MODE_FAMILY_GRAPHICS);
        const size_t length = strlen(said);
        const char *const tail = "; stress cases";
        CHECK_TRUE(SUITE, "the word stress, and nothing else, asks for the stress cases",
                   CHECK_NONE,
                   !plain.stress && heavy.stress && heavy.unknown_count == 0u &&
                       length > strlen(tail) && strcmp(said + length - strlen(tail), tail) == 0,
                   "plain %d, heavy %d, unknown %u, said \"%.200s\"", (int)plain.stress,
                   (int)heavy.stress, (unsigned)heavy.unknown_count, said);
    }

    // The fatal word is read and changes nothing a run does: every case runs whatever it says.
    // The mode line says so once, in its words, and an old file that has it is no unknown word.
    {
        const RunMode plain = ModeFromText("quick cpu");
        const RunMode fatal = ModeFromText("quick cpu FATAL");
        char said[REPORT_NOTE_MAX + 1] = "";
        ModeDescribe(said, sizeof(said), &fatal, MODE_FAMILIES_PRESENT);
        char plain_said[REPORT_NOTE_MAX + 1] = "";
        ModeDescribe(plain_said, sizeof(plain_said), &plain, MODE_FAMILIES_PRESENT);
        // A run the start screen chose keeps the file's fatal, which no row of the screen turns.
        RunMode screen = fatal;
        screen.retry = true;
        screen.retry_by_screen = true;
        char chosen[REPORT_NOTE_MAX + 1] = "";
        ModeDescribe(chosen, sizeof(chosen), &screen, MODE_FAMILIES_PRESENT);
        char key[JOURNAL_MODE_MAX];
        ModeKey(key, sizeof(key), &fatal);
        CHECK_TRUE(SUITE, "the word fatal changes nothing, and the mode line says so once",
                   CHECK_NONE,
                   !plain.fatal && fatal.fatal && fatal.unknown_count == 0u &&
                       !ModeFromText("quick stress").fatal && !ModeFromText("fatal").stress &&
                       ModeFamiliesToRun(&fatal, MODE_FAMILIES_PRESENT) ==
                           ModeFamiliesToRun(&plain, MODE_FAMILIES_PRESENT) &&
                       strcmp(said, "mode: quick, from the mode file; pictures of failures "
                                    "only; families cpu; " MODE_FATAL_SAID) == 0 &&
                       strstr(said, "the mode word fatal changes nothing now: every case runs, "
                                    "and one that ends the program is skipped on the next "
                                    "launch") != NULL &&
                       strstr(plain_said, "fatal") == NULL &&
                       strcmp(chosen, "mode: quick, from the mode file; pictures of failures "
                                      "only; families cpu; " MODE_FATAL_SAID
                                      "; the crash list's cases again, chosen on the start "
                                      "screen") == 0 &&
                       strcmp(key, "cpu fatal") == 0,
                   "plain %d, fatal %d, unknown %u, said \"%.160s\"; chosen \"%.200s\"; key "
                   "\"%.40s\"",
                   (int)plain.fatal, (int)fatal.fatal, (unsigned)fatal.unknown_count, said,
                   chosen, key);
    }

    // The listen word asks for the listening sequence and brings the audio family, which no
    // file that names no family runs; the mode line says so last.
    {
        const RunMode plain = ModeFromText("quick");
        const RunMode listen = ModeFromText("quick LISTEN audio");
        char said[REPORT_NOTE_MAX + 1] = "";
        ModeDescribe(said, sizeof(said), &listen, MODE_FAMILIES_PRESENT);
        CHECK_TRUE(SUITE, "the word listen asks for the listening sequence and the audio family",
                   CHECK_NONE,
                   !plain.listen && listen.listen && listen.unknown_count == 0u &&
                       (ModeFamiliesToRun(&plain, MODE_FAMILIES_PRESENT) & MODE_FAMILY_AUDIO) ==
                           0u &&
                       ModeFamiliesToRun(&listen, MODE_FAMILIES_PRESENT) == MODE_FAMILY_AUDIO &&
                       strcmp(said, "mode: quick, from the mode file; pictures of failures "
                                    "only; families audio; listening sequence") == 0,
                   "plain %d, listen %d, unknown %u, said \"%.200s\"", (int)plain.listen,
                   (int)listen.listen, (unsigned)listen.unknown_count, said);
    }

    // The noprogress word turns the running screen off, and only it: no word a launch compares,
    // and the start screen keeps it when it saves the file.
    {
        const RunMode plain = ModeFromText("quick");
        const RunMode still = ModeFromText("quick NOPROGRESS");
        char said[REPORT_NOTE_MAX + 1] = "";
        ModeDescribe(said, sizeof(said), &still, MODE_FAMILIES_PRESENT);
        char key_plain[JOURNAL_MODE_MAX];
        char key_still[JOURNAL_MODE_MAX];
        ModeKey(key_plain, sizeof(key_plain), &plain);
        ModeKey(key_still, sizeof(key_still), &still);
        char saved[128];
        ModeFormat(saved, sizeof(saved), &still);
        const size_t length = strlen(said);
        const char *const tail = "; no running screen";
        CHECK_TRUE(SUITE, "the word noprogress turns the running screen off and nothing else",
                   CHECK_NONE,
                   !plain.no_progress && still.no_progress && still.unknown_count == 0u &&
                       still.quick && strcmp(key_plain, key_still) == 0 &&
                       strcmp(saved, "quick noprogress") == 0 && length > strlen(tail) &&
                       strcmp(said + length - strlen(tail), tail) == 0 &&
                       ModeFromText("noprogresses").unknown_count == 1u,
                   "plain %d, noprogress %d, unknown %u, keys \"%.60s\" \"%.60s\", saved \"%.40s\", "
                   "said \"%.200s\"",
                   (int)plain.no_progress, (int)still.no_progress, (unsigned)still.unknown_count,
                   key_plain, key_still, saved, said);
    }

    // The nowindow word keeps the mod's window closed, and only it: no word a launch compares, and
    // a file saved keeps it.
    {
        const RunMode plain = ModeFromText("quick nvn");
        const RunMode closed = ModeFromText("quick nvn NOWINDOW");
        char said[REPORT_NOTE_MAX + 1] = "";
        ModeDescribe(said, sizeof(said), &closed, MODE_FAMILIES_PRESENT);
        char key_plain[JOURNAL_MODE_MAX];
        char key_closed[JOURNAL_MODE_MAX];
        ModeKey(key_plain, sizeof(key_plain), &plain);
        ModeKey(key_closed, sizeof(key_closed), &closed);
        char saved[128];
        ModeFormat(saved, sizeof(saved), &closed);
        const size_t length = strlen(said);
        const char *const tail = "; no window of the mod's own";
        CHECK_TRUE(SUITE, "the word nowindow keeps the mod's window closed and nothing else",
                   CHECK_NONE,
                   !plain.no_window && closed.no_window && closed.unknown_count == 0u &&
                       strcmp(key_plain, key_closed) == 0 &&
                       strcmp(saved, "quick nvn nowindow") == 0 && length > strlen(tail) &&
                       strcmp(said + length - strlen(tail), tail) == 0 &&
                       ModeFromText("nowindows").unknown_count == 1u,
                   "plain %d, nowindow %d, unknown %u, keys \"%.60s\" \"%.60s\", saved \"%.40s\", "
                   "said \"%.200s\"",
                   (int)plain.no_window, (int)closed.no_window, (unsigned)closed.unknown_count,
                   key_plain, key_closed, saved, said);
    }

    // Every word, alone and together, any case, in a file that is missing, empty, or has words
    // nobody knows. What the run does is the first two columns; the rest is what it reports.
    // With no family named every family runs but audio, which only a word brings.
    static const struct {
        const char *text; // NULL is no file at all
        bool detailed;
        bool images;
        uint32_t families;
        uint32_t unknown;
        uint32_t run; // the families that run, in this build
    } MODES[] = {
        { NULL, true, false, 0, 0, MODE_FAMILIES_DEFAULT },
        { "", true, false, 0, 0, MODE_FAMILIES_DEFAULT },
        { "\n\n", true, false, 0, 0, MODE_FAMILIES_DEFAULT },
        { "quick", false, false, 0, 0, MODE_FAMILIES_DEFAULT },
        { "QUICK\n", false, false, 0, 0, MODE_FAMILIES_DEFAULT },
        { "quick detailed", true, false, 0, 0, MODE_FAMILIES_DEFAULT },
        { "quick images", false, true, 0, 0, MODE_FAMILIES_DEFAULT },
        { "images", true, true, 0, 0, MODE_FAMILIES_DEFAULT },
        { "detailed\n", true, false, 0, 0, MODE_FAMILIES_DEFAULT },
        { "DETAILED images", true, true, 0, 0, MODE_FAMILIES_DEFAULT },
        { "undetailed", true, false, 0, 1, MODE_FAMILIES_DEFAULT },
        { "detailedly", true, false, 0, 1, MODE_FAMILIES_DEFAULT },
        { "quickly", true, false, 0, 1, MODE_FAMILIES_DEFAULT },
        { "graphics", true, false, MODE_FAMILY_GRAPHICS, 0, MODE_FAMILY_GRAPHICS },
        { "quick net", false, false, MODE_FAMILY_NET, 0, MODE_FAMILY_NET },
        { "NET", true, false, MODE_FAMILY_NET, 0, MODE_FAMILY_NET },
        { "fs", true, false, MODE_FAMILY_FS, 0, MODE_FAMILY_FS },
        { "graphics,net;quick", false, false, MODE_FAMILY_GRAPHICS | MODE_FAMILY_NET, 0,
          MODE_FAMILY_GRAPHICS | MODE_FAMILY_NET },
        { "nets", true, false, 0, 1, MODE_FAMILIES_DEFAULT },
        { "grpahics fast quick", false, false, 0, 2, MODE_FAMILIES_DEFAULT },
        { "quick2images", false, true, 0, 0, MODE_FAMILIES_DEFAULT },
        { "quick cpu", false, false, MODE_FAMILY_CPU, 0, MODE_FAMILY_CPU },
        { "CPU net", true, false, MODE_FAMILY_CPU | MODE_FAMILY_NET, 0,
          MODE_FAMILY_CPU | MODE_FAMILY_NET },
        { "cpus", true, false, 0, 1, MODE_FAMILIES_DEFAULT },
        { "quick fatal", false, false, 0, 0, MODE_FAMILIES_DEFAULT },
        { "quick audio", false, false, MODE_FAMILY_AUDIO, 0, MODE_FAMILY_AUDIO },
        { "AUDIO net", true, false, MODE_FAMILY_AUDIO | MODE_FAMILY_NET, 0,
          MODE_FAMILY_AUDIO | MODE_FAMILY_NET },
        { "quick listen", false, false, 0, 0, MODE_FAMILIES_DEFAULT | MODE_FAMILY_AUDIO },
        { "quick listen audio", false, false, MODE_FAMILY_AUDIO, 0, MODE_FAMILY_AUDIO },
        { "listen cpu", true, false, MODE_FAMILY_CPU, 0, MODE_FAMILY_CPU | MODE_FAMILY_AUDIO },
        { "audios listens", true, false, 0, 2, MODE_FAMILIES_DEFAULT },
        { "quick video", false, false, MODE_FAMILY_VIDEO, 0, MODE_FAMILY_VIDEO },
        { "VIDEO fs", true, false, MODE_FAMILY_VIDEO | MODE_FAMILY_FS, 0,
          MODE_FAMILY_VIDEO | MODE_FAMILY_FS },
        { "videos", true, false, 0, 1, MODE_FAMILIES_DEFAULT },
        { "quick kernel", false, false, MODE_FAMILY_KERNEL, 0, MODE_FAMILY_KERNEL },
        { "Kernel net", true, false, MODE_FAMILY_KERNEL | MODE_FAMILY_NET, 0,
          MODE_FAMILY_KERNEL | MODE_FAMILY_NET },
        { "quick display", false, false, MODE_FAMILY_DISPLAY, 0, MODE_FAMILY_DISPLAY },
        { "quick service", false, false, MODE_FAMILY_SERVICE, 0, MODE_FAMILY_SERVICE },
        { "quick nvn", false, false, MODE_FAMILY_NVN, 0, MODE_FAMILY_NVN },
        { "NVN graphics", true, false, MODE_FAMILY_NVN | MODE_FAMILY_GRAPHICS, 0,
          MODE_FAMILY_NVN | MODE_FAMILY_GRAPHICS },
        { "nvns", true, false, 0, 1, MODE_FAMILIES_DEFAULT },
    };
    uint32_t wrong = 0;
    size_t first_wrong = 0;
    for (size_t i = 0; i < sizeof(MODES) / sizeof(MODES[0]); ++i) {
        const RunMode mode = ModeFromText(MODES[i].text);
        if (mode.detailed != MODES[i].detailed || mode.every_case != MODES[i].images ||
            mode.families_named != MODES[i].families || mode.unknown_count != MODES[i].unknown ||
            (mode.source == MODE_SOURCE_FILE) != (MODES[i].text != NULL) ||
            ModeFamiliesToRun(&mode, MODE_FAMILIES_PRESENT) != MODES[i].run) {
            if (wrong == 0u) {
                first_wrong = i;
            }
            ++wrong;
        }
    }

    CHECK_TRUE(SUITE, "the mode file is read a whole word at a time", CHECK_NONE, wrong == 0,
               "%u of %u readings wrong, the first \"%.40s\"", (unsigned)wrong,
               (unsigned)(sizeof(MODES) / sizeof(MODES[0])),
               wrong > 0u && MODES[first_wrong].text != NULL ? MODES[first_wrong].text
                                                             : "(no file)");

    // What the report says about the file: the words it did not know, quoted and never fatal, a
    // family this build does not have, a list too long to quote ending short but counted, a
    // directory where the file should be, and a file longer than is read, whose cut word is
    // dropped rather than quoted as a word nobody wrote.
    char said[REPORT_NOTE_MAX + 1];
    const RunMode typo = ModeFromText("grpahics fast quick net");
    ModeDescribe(said, sizeof(said), &typo, MODE_FAMILY_GRAPHICS);
    const bool typo_said =
        strcmp(said, "mode: quick, from the mode file; pictures of failures only; families none;"
                     " not in this build: net; 2 unknown words ignored: grpahics fast") == 0;
    const RunMode none = ModeFromText(NULL);
    char none_said[REPORT_NOTE_MAX + 1];
    ModeDescribe(none_said, sizeof(none_said), &none, MODE_FAMILY_GRAPHICS);
    const bool none_said_right =
        strcmp(none_said,
               "mode: detailed, no mode file; pictures of failures only; families graphics") == 0;
    const RunMode folder = ModeFromFile(MODE_SOURCE_DIRECTORY, NULL, 0, false);
    char folder_said[REPORT_NOTE_MAX + 1];
    ModeDescribe(folder_said, sizeof(folder_said), &folder, MODE_FAMILY_GRAPHICS);
    const bool folder_right =
        folder.detailed && strstr(folder_said, "mode is a directory, read as no file") != NULL;
    // This build has every family, so a file naming one runs that one and names nothing
    // missing.
    const RunMode net_only = ModeFromText("quick net");
    char net_said[REPORT_NOTE_MAX + 1];
    ModeDescribe(net_said, sizeof(net_said), &net_only, MODE_FAMILIES_PRESENT);
    const bool net_said_right =
        MODE_FAMILIES_PRESENT ==
            (MODE_FAMILY_CPU | MODE_FAMILY_PAD | MODE_FAMILY_GRAPHICS | MODE_FAMILY_FS |
             MODE_FAMILY_KERNEL | MODE_FAMILY_DISPLAY | MODE_FAMILY_VIDEO | MODE_FAMILY_AUDIO |
             MODE_FAMILY_SERVICE | MODE_FAMILY_NET | MODE_FAMILY_GAME | MODE_FAMILY_NVN |
             MODE_FAMILY_LIBC | MODE_FAMILY_DEMO | MODE_FAMILY_MUSIC | MODE_FAMILY_PACE |
             MODE_FAMILY_CLOCKS) &&
        strcmp(net_said,
               "mode: quick, from the mode file; pictures of failures only; families net") == 0;
    const RunMode flood = ModeFromText(
        "aaaaaaaaaaaaaaaaaaaa bbbbbbbbbbbbbbbbbbbb cccccccccccccccccccc dddddddddddddddddddd "
        "eeeeeeeeeeeeeeeeeeee ffffffffffffffffffff abcdefghijklmnopqrstuvwxyzabc");
    const size_t flood_length = strlen(flood.unknown);
    const bool flood_right = flood.unknown_count == 7u && flood_length < MODE_UNKNOWN_TEXT_MAX &&
                             flood_length >= 3u &&
                             strcmp(flood.unknown + flood_length - 3u, "...") == 0 &&
                             strstr(flood.unknown, "dddd") != NULL;
    // "images quick" with the limit falling inside "quick": the fragment "qui" is dropped, and
    // the same limit falling on the space after a whole word keeps it.
    static const char LONG[] = "images quick more";
    const RunMode cut = ModeFromFile(MODE_SOURCE_FILE, LONG, 10u, true);
    const RunMode whole = ModeFromFile(MODE_SOURCE_FILE, LONG, 12u, true);
    char cut_said[REPORT_NOTE_MAX + 1];
    ModeDescribe(cut_said, sizeof(cut_said), &cut, MODE_FAMILY_GRAPHICS);
    const bool cut_right = cut.longer && cut.unknown_count == 0u && cut.every_case &&
                           cut.detailed && whole.longer && !whole.detailed &&
                           whole.unknown_count == 0u &&
                           strstr(cut_said, "mode file longer than 4096 bytes, the rest ignored") !=
                               NULL &&
                           MODE_FILE_MAX == 4096u;
    CHECK_TRUE(SUITE, "the report says what the mode file was and what was not understood",
               CHECK_NONE,
               typo_said && none_said_right && folder_right && net_said_right && flood_right &&
                   cut_right,
               "typo line %.90s; no file line %.70s; directory line %.70s; net line %.70s; "
               "long list %.40s; cut file %.70s",
               typo_said ? "right" : said, none_said_right ? "right" : none_said,
               folder_right ? "right" : folder_said, net_said_right ? "right" : net_said,
               flood_right ? "right" : flood.unknown, cut_right ? "right" : cut_said);

    CheckLabel();
    CheckFrames();
    CheckLevels();
    CheckShape();
    CheckVram();
    CheckMachine();
    CheckSkipWord();
    CheckAllWord();
    CheckDemoWord();
    CheckHooksWord();
    CheckWidestMode();
    CheckFrontendFamilies();
    CheckRunnerRoot();
    CheckOldRoot();
}

/// `label=<name>` names the folder a run goes in beside the build's hash, and a name a folder
/// cannot carry is refused, said, and left out; the label is not one of the words that decide
/// what a run reports.
static void CheckLabel(void) {
    char folder[MODE_FOLDER_MAX + 8u];
    char said[REPORT_NOTE_MAX + 1];
    uint32_t wrong = 0;
    const char *first = "none";
#define LABEL_EXPECT(condition, what)                                                              \
    do {                                                                                           \
        if (!(condition) && wrong++ == 0u) {                                                       \
            first = (what);                                                                        \
        }                                                                                          \
    } while (0)

    const RunMode eden = ModeFromText("quick label=eden-0.1.2 net");
    ModeRunFolder(folder, sizeof(folder), "b7172fc", &eden);
    ModeDescribe(said, sizeof(said), &eden, MODE_FAMILIES_PRESENT);
    LABEL_EXPECT(strcmp(eden.label, "eden-0.1.2") == 0 && eden.quick &&
                     eden.families_named == MODE_FAMILY_NET && eden.unknown_count == 0u &&
                     !eden.label_was_refused,
                 "a label among the words");
    LABEL_EXPECT(strcmp(folder, "b7172fc_eden-0.1.2") == 0, "the folder with a label");
    LABEL_EXPECT(strcmp(said, "mode: quick, from the mode file; pictures of failures only; "
                              "families net; label eden-0.1.2") == 0,
                 "the mode line with a label");

    const RunMode upper = ModeFromText("LABEL=Phone_X\r\nquick");
    LABEL_EXPECT(strcmp(upper.label, "Phone_X") == 0 && upper.quick && upper.unknown_count == 0u,
                 "the word label in capitals, the name as written, a CR before the line end");
    LABEL_EXPECT(strcmp(ModeFromText("label=a label=b").label, "b") == 0, "the last label wins");

    char key_plain[JOURNAL_MODE_MAX];
    char key_labelled[JOURNAL_MODE_MAX];
    const RunMode plain = ModeFromText("quick net");
    ModeKey(key_plain, sizeof(key_plain), &plain);
    ModeKey(key_labelled, sizeof(key_labelled), &eden);
    LABEL_EXPECT(strcmp(key_plain, key_labelled) == 0, "the label stays out of the key");

    // Refused: a slash, a leading dot, nothing at all, one character too many, and a refusal
    // after a good label, which keeps the good one.
    static const struct {
        const char *text;
        const char *quoted;
        bool cut;
    } BAD[] = {
        { "label=../x quick", "\"../x\"", false },
        { "label=.hidden", "\".hidden\"", false },
        { "label=", "\"\"", false },
        { "label=abcdefghijklmnopqrstuvwxyz0123456", "\"abcdefghijklmnopqrstuvwxyz012345...\"",
          true },
        { "label=sp\"ce", "\"sp?ce\"", false },
    };
    for (size_t i = 0; i < sizeof(BAD) / sizeof(BAD[0]); ++i) {
        const RunMode bad = ModeFromText(BAD[i].text);
        ModeRunFolder(folder, sizeof(folder), "b7172fc", &bad);
        ModeDescribe(said, sizeof(said), &bad, MODE_FAMILIES_PRESENT);
        char want[96];
        snprintf(want, sizeof(want), "; label refused: %s, a folder name", BAD[i].quoted);
        LABEL_EXPECT(bad.label[0] == '\0' && bad.label_was_refused &&
                         bad.label_refused_cut == BAD[i].cut && bad.unknown_count == 0u &&
                         strcmp(folder, "b7172fc") == 0 && strstr(said, want) != NULL,
                     BAD[i].text);
    }
    const RunMode kept = ModeFromText("label=good label=bad/");
    LABEL_EXPECT(strcmp(kept.label, "good") == 0 && kept.label_was_refused &&
                     strcmp(kept.label_refused, "bad/") == 0,
                 "a refusal after a good label");
    // Spaces around the sign make two words nobody knows, not a label.
    const RunMode spaced = ModeFromText("label = x");
    LABEL_EXPECT(spaced.label[0] == '\0' && !spaced.label_was_refused &&
                     spaced.unknown_count == 2u,
                 "label = x");
    LABEL_EXPECT(ModeLabelValid("a") && ModeLabelValid("eden_master-1.2") &&
                     !ModeLabelValid("") && !ModeLabelValid(NULL) && !ModeLabelValid("a b") &&
                     !ModeLabelValid(".x") && ModeLabelValid("x.") &&
                     ModeLabelValid("abcdefghijklmnopqrstuvwxyz012345") &&
                     !ModeLabelValid("abcdefghijklmnopqrstuvwxyz0123456"),
                 "which labels a folder can carry");

    // The limit falling inside a label's name drops the name, which would name another folder;
    // falling just after it keeps it.
    static const char LONG[] = "quick label=abcdef more";
    const RunMode cut = ModeFromFile(MODE_SOURCE_FILE, LONG, 15u, true);
    const RunMode whole = ModeFromFile(MODE_SOURCE_FILE, LONG, 18u, true);
    LABEL_EXPECT(cut.quick && cut.label[0] == '\0' && !cut.label_was_refused &&
                     cut.unknown_count == 0u && strcmp(whole.label, "abcdef") == 0,
                 "a label cut by the limit");

    // The hash part: letters, digits, dots and dashes, the rest dashes, never empty, never only
    // dots, at most MODE_HASH_MAX; no underscore, so the label always starts at the first.
    static const struct {
        const char *hash;
        const char *folder;
    } HASHES[] = {
        { "v0.3.0-1-gb7172fc-dirty", "v0.3.0-1-gb7172fc-dirty" },
        { NULL, "unknown" },
        { "", "unknown" },
        { "..", "unknown" },
        { "a/b_c d", "a-b-c-d" },
        { "0123456789012345678901234567890123456789012345678901234",
          "012345678901234567890123456789012345678901234567" },
    };
    for (size_t i = 0; i < sizeof(HASHES) / sizeof(HASHES[0]); ++i) {
        ModeRunFolder(folder, sizeof(folder), HASHES[i].hash, NULL);
        LABEL_EXPECT(strcmp(folder, HASHES[i].folder) == 0, HASHES[i].folder);
    }
    char tiny[4];
    LABEL_EXPECT(ModeRunFolder(tiny, sizeof(tiny), "b7172fc", NULL) == 0u && tiny[0] == '\0',
                 "a buffer too small");
#undef LABEL_EXPECT
    CHECK_TRUE(SUITE, "a label in the mode file names the run's folder, and a bad one is refused",
               CHECK_NONE, wrong == 0u, "%u readings wrong, the first: %.80s", (unsigned)wrong,
               first);
}

/// The game family's two words: `game` runs the scene and only when named, `frames=<n>` sets how
/// many frames it runs, and a number that is not one from 1 to MODE_FRAMES_MAX is refused with
/// the number in effect said beside it.
static void CheckFrames(void) {
    char said[REPORT_NOTE_MAX + 1];
    char key[JOURNAL_MODE_MAX];
    uint32_t wrong = 0;
    const char *first = "none";
#define FRAMES_EXPECT(condition, what)                                                             \
    do {                                                                                           \
        if (!(condition) && wrong++ == 0u) {                                                       \
            first = (what);                                                                        \
        }                                                                                          \
    } while (0)

    const RunMode plain = ModeFromText("quick");
    FRAMES_EXPECT(plain.frames == MODE_FRAMES_DEFAULT && !plain.frames_named &&
                      (ModeFamiliesToRun(&plain, MODE_FAMILIES_PRESENT) & MODE_FAMILY_GAME) == 0u,
                  "no word: 600 frames, and no game family");
    const RunMode game = ModeFromText("quick game");
    ModeDescribe(said, sizeof(said), &game, MODE_FAMILIES_PRESENT);
    FRAMES_EXPECT(ModeFamiliesToRun(&game, MODE_FAMILIES_PRESENT) == MODE_FAMILY_GAME &&
                      game.frames == MODE_FRAMES_DEFAULT && game.unknown_count == 0u &&
                      strcmp(said, "mode: quick, from the mode file; pictures of failures only; "
                                   "families game") == 0,
                  "the word game alone");
    const RunMode short_run = ModeFromText("quick game frames=120");
    ModeDescribe(said, sizeof(said), &short_run, MODE_FAMILIES_PRESENT);
    FRAMES_EXPECT(short_run.frames == 120u && short_run.frames_named &&
                      !short_run.frames_was_refused && short_run.unknown_count == 0u &&
                      strcmp(said, "mode: quick, from the mode file; pictures of failures only; "
                                   "families game; frames 120") == 0,
                  "frames=120");
    FRAMES_EXPECT(ModeFromText("FRAMES=0600").frames == 600u &&
                      ModeFromText("frames=1").frames == 1u &&
                      ModeFromText("frames=36000").frames == MODE_FRAMES_MAX &&
                      ModeFromText("frames=5 frames=7").frames == 7u,
                  "capitals, a leading nought, the two ends and the last of two");

    // Refused, each with what it keeps: the default, or the good value before it.
    static const struct {
        const char *text;
        const char *said;
        uint32_t keeps;
        bool cut;
    } BAD[] = {
        { "frames=abc", "; frames=abc is not a whole number from 1 to 36000: it keeps 600", 600u,
          false },
        { "frames=0", "; frames=0 is not a whole number from 1 to 36000: it keeps 600", 600u,
          false },
        { "frames=36001", "; frames=36001 is not a whole number from 1 to 36000: it keeps 600",
          600u, false },
        { "frames=", "; frames= is not a whole number from 1 to 36000: it keeps 600", 600u, false },
        { "frames=-5", "; frames=-5 is not", 600u, false },
        { "frames=12x", "; frames=12x is not", 600u, false },
        { "frames=99999999999999999999",
          "; frames=9999999999999999... is not a whole number from 1 to 36000: it keeps 600",
          600u, true },
        { "game frames=120 frames=abc",
          "; frames 120; frames=abc is not a whole number from 1 to 36000: it keeps 120", 120u,
          false },
    };
    for (size_t i = 0; i < sizeof(BAD) / sizeof(BAD[0]); ++i) {
        const RunMode bad = ModeFromText(BAD[i].text);
        ModeDescribe(said, sizeof(said), &bad, MODE_FAMILIES_PRESENT);
        FRAMES_EXPECT(bad.frames == BAD[i].keeps && bad.frames_was_refused &&
                          bad.frames_refused_cut == BAD[i].cut && bad.unknown_count == 0u &&
                          strstr(said, BAD[i].said) != NULL,
                      BAD[i].text);
    }
    const RunMode fixed = ModeFromText("frames=abc frames=90");
    FRAMES_EXPECT(fixed.frames == 90u && !fixed.frames_was_refused,
                  "a good value after a refused one");
    const RunMode spaced = ModeFromText("frames = 5");
    FRAMES_EXPECT(spaced.frames == MODE_FRAMES_DEFAULT && !spaced.frames_was_refused &&
                      spaced.unknown_count == 1u,
                  "frames = 5");

    // In the key only when it is not the default, and back through the file the screen saves.
    char plain_key[JOURNAL_MODE_MAX];
    ModeKey(plain_key, sizeof(plain_key), &game);
    ModeKey(key, sizeof(key), &short_run);
    FRAMES_EXPECT(strcmp(plain_key, "game") == 0 && strcmp(key, "frames=120 game") == 0,
                  "the key");
    const RunMode said_default = ModeFromText("game frames=600");
    ModeKey(key, sizeof(key), &said_default);
    FRAMES_EXPECT(strcmp(key, plain_key) == 0, "frames=600 is the same run as none");
    char text[MODE_FILE_MAX];
    ModeFormat(text, sizeof(text), &short_run);
    FRAMES_EXPECT(strcmp(text, "quick frames=120 game") == 0 && ModeFromText(text).frames == 120u,
                  "the words the start screen saves");

    // The limit falling inside the number drops it, which would be another number.
    static const char LONG[] = "quick frames=1200 more";
    const RunMode cut = ModeFromFile(MODE_SOURCE_FILE, LONG, 15u, true);
    const RunMode whole = ModeFromFile(MODE_SOURCE_FILE, LONG, 17u, true);
    FRAMES_EXPECT(cut.quick && cut.frames == MODE_FRAMES_DEFAULT && !cut.frames_was_refused &&
                      whole.frames == 1200u,
                  "a number cut by the limit");

    // Given with no family that runs frames: the line says they are left out. The demo family
    // runs them as the game family does.
    const RunMode unused = ModeFromText("quick net frames=120");
    ModeDescribe(said, sizeof(said), &unused, MODE_FAMILIES_PRESENT);
    FRAMES_EXPECT(unused.frames == 120u &&
                      strstr(said, "; frames 120, for the game and demo families, which this run "
                                   "leaves out") != NULL,
                  "frames=120 with no game or demo family");
    const RunMode demo = ModeFromText("quick demo frames=120");
    ModeDescribe(said, sizeof(said), &demo, MODE_FAMILIES_PRESENT);
    FRAMES_EXPECT(demo.frames == 120u && strstr(said, "; frames 120") != NULL &&
                      strstr(said, "leaves out") == NULL,
                  "frames=120 with the demo family");

    FRAMES_EXPECT(UiFamilyOf("game") == UI_FAMILY_GAME &&
                      strcmp(UiFamilyName(UI_FAMILY_GAME), "game") == 0,
                  "the screens' family");
#undef FRAMES_EXPECT
    CHECK_TRUE(SUITE, "the words game and frames=<n> run the scene and set its frames, and a bad "
                      "number says the one it keeps",
               CHECK_NONE, wrong == 0u, "%u readings wrong, the first: %.80s", (unsigned)wrong,
               first);
}

/// `level=<n>`, a level of the game family's Wimsy scene, one word a level: the levels a file
/// names, a refusal with the levels in effect, the key and the words the start screen saves.
static void CheckLevels(void) {
    char said[REPORT_NOTE_MAX + 1];
    char key[JOURNAL_MODE_MAX];
    uint32_t wrong = 0;
    const char *first = "none";
#define LEVEL_EXPECT(condition, what)                                                              \
    do {                                                                                           \
        if (!(condition) && wrong++ == 0u) {                                                       \
            first = (what);                                                                        \
        }                                                                                          \
    } while (0)

    const RunMode game = ModeFromText("quick game");
    LEVEL_EXPECT(game.levels == 0u && !game.level_was_refused, "no word: no level");
    const RunMode one = ModeFromText("quick game level=1");
    ModeDescribe(said, sizeof(said), &one, MODE_FAMILIES_PRESENT);
    LEVEL_EXPECT(one.levels == 2u && one.unknown_count == 0u &&
                     strcmp(said, "mode: quick, from the mode file; pictures of failures only; "
                                  "families game; level 1") == 0,
                 "level=1");
    const RunMode two = ModeFromText("quick game LEVEL=1 level=0 level=1");
    ModeDescribe(said, sizeof(said), &two, MODE_FAMILIES_PRESENT);
    LEVEL_EXPECT(two.levels == 3u && strstr(said, "; levels 0 1") != NULL,
                 "two levels, in capitals, one of them twice");

    // Refused, each with the levels the run has.
    char past[96];
    snprintf(past, sizeof(past), "; level=%u is not a level from 0 to %u: the run has no level",
             (unsigned)WIMSY_LEVELS, (unsigned)(WIMSY_LEVELS - 1u));
    char past_word[24];
    snprintf(past_word, sizeof(past_word), "game level=%u", (unsigned)WIMSY_LEVELS);
    static const struct {
        const char *text;
        const char *said;
        uint32_t levels;
        bool cut;
    } BAD[] = {
        { "game level=", "; level= is not a level from 0 to", 0u, false },
        { "game level=x", "; level=x is not a level from 0 to", 0u, false },
        { "game level=-1", "; level=-1 is not a level from 0 to", 0u, false },
        { "game level=01", "; level=01 is not a level from 0 to", 0u, false },
        { "game level=1,0", "; level=1,0 is not a level from 0 to", 0u, false },
        { "game level=0123456789", "; level=01234567... is not a level from 0 to", 0u, true },
        { "game level=1 level=x", "; level 1; level=x is not a level from 0 to", 2u, false },
    };
    for (size_t i = 0; i < sizeof(BAD) / sizeof(BAD[0]); ++i) {
        const RunMode bad = ModeFromText(BAD[i].text);
        ModeDescribe(said, sizeof(said), &bad, MODE_FAMILIES_PRESENT);
        LEVEL_EXPECT(bad.levels == BAD[i].levels && bad.level_was_refused &&
                         bad.level_refused_cut == BAD[i].cut && bad.unknown_count == 0u &&
                         strstr(said, BAD[i].said) != NULL,
                     BAD[i].text);
    }
    const RunMode beyond = ModeFromText(past_word);
    ModeDescribe(said, sizeof(said), &beyond, MODE_FAMILIES_PRESENT);
    LEVEL_EXPECT(beyond.levels == 0u && beyond.level_was_refused && strstr(said, past) != NULL,
                 "the level past the last says the range and that the run has none");
    const RunMode kept = ModeFromText("game level=0 level=9");
    ModeDescribe(said, sizeof(said), &kept, MODE_FAMILIES_PRESENT);
    LEVEL_EXPECT(kept.levels == 1u && strstr(said, ": the run has level 0") != NULL,
                 "a refusal says the level the run keeps");
    const RunMode spaced = ModeFromText("level = 1");
    LEVEL_EXPECT(spaced.levels == 0u && !spaced.level_was_refused && spaced.unknown_count == 1u,
                 "level = 1");

    // In the key lowest first, and back through the file the screen saves.
    ModeKey(key, sizeof(key), &two);
    LEVEL_EXPECT(strcmp(key, "game level=0 level=1") == 0, "the key");
    char text[MODE_FILE_MAX];
    ModeFormat(text, sizeof(text), &two);
    LEVEL_EXPECT(strcmp(text, "quick game level=0 level=1") == 0 && ModeFromText(text).levels == 3u,
                 "the words the start screen saves");

    // The limit falling inside the value drops it, which could be another level.
    static const char LONG[] = "quick level=1 more";
    const RunMode cut = ModeFromFile(MODE_SOURCE_FILE, LONG, 12u, true);
    const RunMode whole = ModeFromFile(MODE_SOURCE_FILE, LONG, 13u, true);
    LEVEL_EXPECT(cut.quick && cut.levels == 0u && !cut.level_was_refused && whole.levels == 2u,
                 "a level cut by the limit");

    // Given with no game family to run it: the line says the levels are left out.
    const RunMode unused = ModeFromText("quick net level=1");
    ModeDescribe(said, sizeof(said), &unused, MODE_FAMILIES_PRESENT);
    LEVEL_EXPECT(unused.levels == 2u &&
                     strstr(said, "; level 1, for the game family, which this run leaves out") !=
                         NULL,
                 "level=1 with no game family");
    LEVEL_EXPECT(UiFamilyOf("wimsy") == UI_FAMILY_GAME, "the screens' family");
#undef LEVEL_EXPECT
    CHECK_TRUE(SUITE, "each level=<n> adds a level of the Wimsy scene, and a bad one says the "
                      "levels the run has",
               CHECK_NONE, wrong == 0u, "%u readings wrong, the first: %.80s", (unsigned)wrong,
               first);
}

/// The game level's shape, eight keys of the mode file (wimsyref.h, WimsyShape): each takes its
/// range or its words, a value off them is refused with the one in effect, the line says the shape
/// and that it is for level 5 when the run does not draw it, and the key carries what is off the
/// default.
static void CheckShape(void) {
    char said[REPORT_NOTE_MAX + 1];
    char key[JOURNAL_MODE_MAX];
    uint32_t wrong = 0;
    const char *first = "none";
#define SHAPE_EXPECT(condition, what)                                                              \
    do {                                                                                           \
        if (!(condition) && wrong++ == 0u) {                                                       \
            first = (what);                                                                        \
        }                                                                                          \
    } while (0)

    const WimsyShape standard = WimsyShapeDefault();
    const RunMode plain = ModeFromText("quick game level=5");
    ModeDescribe(said, sizeof(said), &plain, MODE_FAMILIES_PRESENT);
    SHAPE_EXPECT(memcmp(&plain.shape, &standard, sizeof(standard)) == 0 &&
                     plain.shape_named == 0u && strstr(said, "shape") == NULL,
                 "no key: the level as it was made, and the line says nothing of it");
    SHAPE_EXPECT(standard.value[WIMSY_SHAPE_CROWD] == 384u &&
                     standard.value[WIMSY_SHAPE_PARTS] == 9u &&
                     standard.value[WIMSY_SHAPE_SUBMITS] == 1u &&
                     standard.value[WIMSY_SHAPE_RING] == 1u &&
                     standard.value[WIMSY_SHAPE_BINDS] == 0u &&
                     standard.value[WIMSY_SHAPE_MATERIALS] == 4u &&
                     standard.value[WIMSY_SHAPE_ORDER] == 0u &&
                     standard.value[WIMSY_SHAPE_TEXTURES] == 0u,
                 "the defaults");

    // Every key at its least, its most, and with its other word.
    const RunMode every = ModeFromText("quick game level=5 crowd=0 parts=1 submits=64 ring=4 "
                                       "binds=changed materials=1 order=model textures=off");
    ModeDescribe(said, sizeof(said), &every, MODE_FAMILIES_PRESENT);
    SHAPE_EXPECT(every.shape.value[WIMSY_SHAPE_CROWD] == 0u &&
                     every.shape.value[WIMSY_SHAPE_PARTS] == 1u &&
                     every.shape.value[WIMSY_SHAPE_SUBMITS] == 64u &&
                     every.shape.value[WIMSY_SHAPE_RING] == 4u &&
                     every.shape.value[WIMSY_SHAPE_BINDS] == WIMSY_BINDS_CHANGED &&
                     every.shape.value[WIMSY_SHAPE_MATERIALS] == 1u &&
                     every.shape.value[WIMSY_SHAPE_ORDER] == WIMSY_ORDER_MODEL &&
                     every.shape.value[WIMSY_SHAPE_TEXTURES] == WIMSY_TEXTURES_OFF &&
                     every.shape_refused == 0u && every.unknown_count == 0u &&
                     strstr(said, "; the game level's shape: crowd 0, parts 1, submits 64, ring 4, "
                                  "binds changed, materials 1, order model, textures off") !=
                         NULL &&
                     strstr(said, "which this run") == NULL,
                 "every key at an end of its range or with its other word");
    ModeKey(key, sizeof(key), &every);
    SHAPE_EXPECT(strcmp(key, "binds=changed crowd=0 game level=5 materials=1 order=model "
                             "parts=1 ring=4 submits=64 textures=off") == 0,
                 "the key, each word in its place");
    const RunMode back = ModeFromText(key);
    SHAPE_EXPECT(memcmp(&back.shape, &every.shape, sizeof(every.shape)) == 0,
                 "the key read back is the same shape");
    // A key at its default is no other run: the key leaves it out, the line says it was named.
    const RunMode named = ModeFromText("quick game level=5 crowd=384 ring=2");
    ModeKey(key, sizeof(key), &named);
    ModeDescribe(said, sizeof(said), &named, MODE_FAMILIES_PRESENT);
    SHAPE_EXPECT(strcmp(key, "game level=5 ring=2") == 0 &&
                     strstr(said, "; the game level's shape: crowd 384, ring 2") != NULL,
                 "a key named at its default");

    // Refused, each with the value in effect: the last good one, else the default.
    static const struct {
        const char *text;
        const char *said;
    } BAD[] = {
        { "game level=5 crowd=500",
          "; crowd=500 is not a crowd from 0 to 384: the game level has 384" },
        { "game level=5 crowd=100 crowd=x",
          "; crowd=x is not a crowd from 0 to 384: the game level has 100" },
        { "game level=5 parts=0",
          "; parts=0 is not a count of draws from 1 to 9: a model is drawn in 9" },
        { "game level=5 parts=12",
          "; parts=12 is not a count of draws from 1 to 9: a model is drawn in 9" },
        { "game level=5 submits=65",
          "; submits=65 is not a count of lists from 1 to 64: the frame goes in 1" },
        { "game level=5 submits=01",
          "; submits=01 is not a count of lists from 1 to 64: the frame goes in 1" },
        { "game level=5 ring=5",
          "; ring=5 is not a count of places from 1 to 4: the uniform buffers keep 1 "
          "address" },
        { "game level=5 ring=3 ring=0",
          "; ring=0 is not a count of places from 1 to 4: the uniform buffers keep 3 "
          "addresses" },
        { "game level=5 binds=some", "; binds=some is not every or changed: the run has every" },
        { "game level=5 binds=Changed",
          "; binds=Changed is not every or changed: the run has every" },
        { "game level=5 materials=5",
          "; materials=5 is not a count of programs from 1 to 4: the parts take turns with "
          "4" },
        { "game level=5 order=random",
          "; order=random is not material or model: the run has material" },
        { "game level=5 textures=", "; textures= is not on or off: the run has on" },
        { "game level=5 crowd=99999999999999999999",
          "; crowd=9999999999999999... is not a crowd from 0 to 384: the game level has 384" },
    };
    for (size_t i = 0; i < sizeof(BAD) / sizeof(BAD[0]); ++i) {
        const RunMode bad = ModeFromText(BAD[i].text);
        ModeDescribe(said, sizeof(said), &bad, MODE_FAMILIES_PRESENT);
        SHAPE_EXPECT(bad.shape_refused != 0u && bad.unknown_count == 0u &&
                         strstr(said, BAD[i].said) != NULL,
                     BAD[i].text);
    }
    const RunMode fixed = ModeFromText("game level=5 parts=x parts=3");
    ModeDescribe(said, sizeof(said), &fixed, MODE_FAMILIES_PRESENT);
    SHAPE_EXPECT(fixed.shape.value[WIMSY_SHAPE_PARTS] == 3u && fixed.shape_refused == 0u &&
                     strstr(said, "is not") == NULL,
                 "a good value after a bad one takes the refusal back");

    // Named for a run that does not draw the game level, or leaves the game family out.
    const RunMode other = ModeFromText("quick game level=3 crowd=100");
    ModeDescribe(said, sizeof(said), &other, MODE_FAMILIES_PRESENT);
    SHAPE_EXPECT(strstr(said, "; the game level's shape: crowd 100, for level 5, which this run "
                              "does not draw") != NULL,
                 "a key with no level=5");
    const RunMode left = ModeFromText("quick net level=5 submits=4");
    ModeDescribe(said, sizeof(said), &left, MODE_FAMILIES_PRESENT);
    SHAPE_EXPECT(strstr(said, "; the game level's shape: submits 4, for level 5, in the game "
                              "family, which this run leaves out") != NULL,
                 "a key with the game family left out");
#undef SHAPE_EXPECT
    CHECK_TRUE(SUITE, "the game level's shape takes each key's range or words, and a bad value "
                      "says the one in effect",
               CHECK_NONE, wrong == 0u, "%u readings wrong, the first: %.80s", (unsigned)wrong,
               first);
}

/// `vram=<MiB>`, the graphics memory a runner read off the machine: what it reads, what the mode
/// line says it does to tex8k's textures, a refusal with the number in effect, and the key.
static void CheckVram(void) {
    char said[REPORT_NOTE_MAX + 1];
    char key[JOURNAL_MODE_MAX];
    uint32_t wrong = 0;
    const char *first = "none";
#define VRAM_EXPECT(condition, what)                                                               \
    do {                                                                                           \
        if (!(condition) && wrong++ == 0u) {                                                       \
            first = (what);                                                                        \
        }                                                                                          \
    } while (0)

    const RunMode plain = ModeFromText("quick");
    ModeDescribe(said, sizeof(said), &plain, MODE_FAMILIES_PRESENT);
    VRAM_EXPECT(plain.vram == 0u && !plain.vram_was_refused && strstr(said, "vram") == NULL,
                "no word: no memory said, and the mode line as it was");
    const RunMode small = ModeFromText("quick vram=1024");
    ModeDescribe(said, sizeof(said), &small, MODE_FAMILIES_PRESENT);
    VRAM_EXPECT(small.vram == 1024u && small.unknown_count == 0u &&
                    strstr(said, "; vram 1024 MiB, under the 4096 tex8k's textures want: their "
                                 "cases are skipped as unavailable") != NULL,
                "vram=1024");
    const RunMode large = ModeFromText("quick VRAM=012288");
    ModeDescribe(said, sizeof(said), &large, MODE_FAMILIES_PRESENT);
    VRAM_EXPECT(large.vram == 12288u &&
                    strstr(said, "; vram 12288 MiB, not under the 4096 tex8k's textures want") !=
                        NULL &&
                    strstr(said, "skipped") == NULL,
                "vram=12288, capitals and a leading nought");
    VRAM_EXPECT(ModeFromText("vram=1").vram == 1u &&
                    ModeFromText("vram=1048576").vram == MODE_VRAM_MAX &&
                    ModeFromText("vram=5 vram=7").vram == 7u &&
                    ModeFromText("vram=4096").vram == TEX8K_VRAM_MIB,
                "the two ends, the last of two and the suite's own number");
    const RunMode elsewhere = ModeFromText("quick fs vram=1024");
    ModeDescribe(said, sizeof(said), &elsewhere, MODE_FAMILIES_PRESENT);
    VRAM_EXPECT(strstr(said, "; vram 1024 MiB, under the 4096 tex8k's textures want, in the "
                             "graphics family, which this run leaves out") != NULL,
                "vram=1024 with no graphics family");

    // Refused, each with what it keeps: no memory, or the good value before it.
    static const struct {
        const char *text;
        const char *said;
        uint32_t keeps;
        bool cut;
    } BAD[] = {
        { "vram=abc",
          "; vram=abc is not a whole number of MiB from 1 to 1048576: the run has no vram, and "
          "tex8k's textures are tried",
          0u, false },
        { "vram=0", "; vram=0 is not a whole number of MiB from 1 to 1048576: the run has no vram",
          0u, false },
        { "vram=1048577", "; vram=1048577 is not a whole number of MiB from 1 to 1048576: the", 0u,
          false },
        { "vram=", "; vram= is not a whole number of MiB", 0u, false },
        { "vram=8G", "; vram=8G is not a whole number of MiB", 0u, false },
        { "vram=99999999999999999999", "; vram=9999999999999999... is not a whole number of MiB",
          0u, true },
        { "vram=2048 vram=lots",
          "; vram 2048 MiB, under the 4096 tex8k's textures want: their cases are skipped as "
          "unavailable; vram=lots is not a whole number of MiB from 1 to 1048576: it keeps 2048",
          2048u, false },
    };
    for (size_t i = 0; i < sizeof(BAD) / sizeof(BAD[0]); ++i) {
        const RunMode bad = ModeFromText(BAD[i].text);
        ModeDescribe(said, sizeof(said), &bad, MODE_FAMILIES_PRESENT);
        VRAM_EXPECT(bad.vram == BAD[i].keeps && bad.vram_was_refused &&
                        bad.vram_refused_cut == BAD[i].cut && bad.unknown_count == 0u &&
                        strstr(said, BAD[i].said) != NULL,
                    BAD[i].text);
    }
    const RunMode fixed = ModeFromText("vram=abc vram=900");
    VRAM_EXPECT(fixed.vram == 900u && !fixed.vram_was_refused, "a good value after a refused one");

    // In the key, since it decides what tex8k reports, and back through the file the screen
    // saves; a launch that goes on with what the screen chose keeps the file's.
    ModeKey(key, sizeof(key), &small);
    VRAM_EXPECT(strcmp(key, "vram=1024") == 0, "the key");
    char text[MODE_FILE_MAX];
    ModeFormat(text, sizeof(text), &small);
    VRAM_EXPECT(strcmp(text, "quick vram=1024") == 0 && ModeFromText(text).vram == 1024u,
                "the words the start screen saves");
    const RunMode chosen = ModeWithChosen(small, "screen graphics quick");
    VRAM_EXPECT(chosen.vram == 1024u && chosen.families_named == MODE_FAMILY_GRAPHICS,
                "a launch that goes on with the screen's choice");

    // The limit falling inside the number drops it, which would be another number.
    static const char LONG[] = "quick vram=12288 more";
    const RunMode cut = ModeFromFile(MODE_SOURCE_FILE, LONG, 13u, true);
    const RunMode whole = ModeFromFile(MODE_SOURCE_FILE, LONG, 16u, true);
    VRAM_EXPECT(cut.quick && cut.vram == 0u && !cut.vram_was_refused && whole.vram == 12288u,
                "a number cut by the limit");
#undef VRAM_EXPECT
    CHECK_TRUE(SUITE, "the word vram=<MiB> says the machine's graphics memory, and a bad number "
                      "says the one it keeps",
               CHECK_NONE, wrong == 0u, "%u readings wrong, the first: %.80s", (unsigned)wrong,
               first);
}

/// machine=<name>[@<version>] and the word unban: what each reads, what a refusal says with the
/// machine in effect, and both in the words a launch compares and the start screen saves.
static void CheckMachine(void) {
    char said[REPORT_NOTE_MAX + 1];
    char key[JOURNAL_MODE_MAX];
    char saved[MODE_FILE_MAX];
    uint32_t wrong = 0;
    const char *first = "none";
#define MACHINE_EXPECT(condition, what)                                                            \
    do {                                                                                           \
        if (!(condition) && wrong++ == 0u) {                                                       \
            first = (what);                                                                        \
        }                                                                                          \
    } while (0)

    const RunMode plain = ModeFromText("quick cpu");
    ModeDescribe(said, sizeof(said), &plain, MODE_FAMILIES_PRESENT);
    MACHINE_EXPECT(plain.machine[0] == '\0' && !plain.unban && strstr(said, "machine") == NULL,
                   "no word: no machine, and the line says none");
    const RunMode eden = ModeFromText("quick cpu machine=eden@6a9235c22d");
    ModeDescribe(said, sizeof(said), &eden, MODE_FAMILIES_PRESENT);
    ModeKey(key, sizeof(key), &eden);
    ModeFormat(saved, sizeof(saved), &eden);
    MACHINE_EXPECT(strcmp(eden.machine, "eden") == 0 &&
                       strcmp(eden.machine_version, "6a9235c22d") == 0 &&
                       !eden.machine_was_refused && eden.unknown_count == 0u &&
                       strcmp(said, "mode: quick, from the mode file; pictures of failures only; "
                                    "families cpu; machine eden, version 6a9235c22d") == 0 &&
                       strcmp(key, "cpu machine=eden@6a9235c22d") == 0 &&
                       strcmp(saved, "quick cpu machine=eden@6a9235c22d") == 0,
                   "machine=eden@6a9235c22d");
    const RunMode bare = ModeFromText("quick machine=scarletnx-android");
    ModeDescribe(said, sizeof(said), &bare, MODE_FAMILIES_PRESENT);
    MACHINE_EXPECT(strcmp(bare.machine, "scarletnx-android") == 0 && bare.machine_version[0] == '\0' &&
                       strstr(said, "; machine scarletnx-android, no version given") != NULL,
                   "a machine with no version");
    const RunMode unknown = ModeFromText("quick machine=yuzu@1.0");
    ModeDescribe(said, sizeof(said), &unknown, MODE_FAMILIES_PRESENT);
    ModeKey(key, sizeof(key), &unknown);
    MACHINE_EXPECT(unknown.machine[0] == '\0' && unknown.machine_was_refused && key[0] == '\0' &&
                       strstr(said, "; machine=yuzu@1.0 names no machine the ban list knows "
                                    "(console eden ryujinx scarletnx scarletnx-android android): "
                                    "the run has no machine, and no ban holds") != NULL,
                   "an unknown machine is refused with its name and the list");
    const RunMode kept = ModeFromText("machine=eden@1.2 machine=eden@a/b");
    ModeDescribe(said, sizeof(said), &kept, MODE_FAMILIES_PRESENT);
    MACHINE_EXPECT(strcmp(kept.machine, "eden") == 0 && strcmp(kept.machine_version, "1.2") == 0 &&
                       strstr(said, "; machine=eden@a/b has a version that is not 1 to 32 letters, "
                                    "digits, dots, dashes and underscores: the run keeps machine "
                                    "eden@1.2") != NULL,
                   "a bad version keeps the machine before it, and says which");
    const RunMode empty = ModeFromText("machine=eden@");
    const RunMode nameless = ModeFromText("machine=@1.2");
    const RunMode fixed = ModeFromText("machine=nope machine=ryujinx@1.3.351");
    MACHINE_EXPECT(empty.machine[0] == '\0' && empty.machine_was_refused &&
                       empty.machine_refused_version && nameless.machine_was_refused &&
                       !nameless.machine_refused_version && strcmp(fixed.machine, "ryujinx") == 0 &&
                       !fixed.machine_was_refused,
                   "an empty version or name is refused, and a good word after a bad one holds");
    static const char LONG[] = "quick machine=eden@1234567890123456789012345678901234567890 x";
    const RunMode too_long = ModeFromText(LONG);
    ModeDescribe(said, sizeof(said), &too_long, MODE_FAMILIES_PRESENT);
    MACHINE_EXPECT(too_long.machine[0] == '\0' && too_long.machine_refused_version &&
                       strstr(said, "machine=eden@1234567890123456789012345678901234567890 has") !=
                           NULL,
                   "a version too long is refused, quoted whole");
    const RunMode unban = ModeFromText("quick UNBAN machine=eden");
    ModeDescribe(said, sizeof(said), &unban, MODE_FAMILIES_PRESENT);
    ModeKey(key, sizeof(key), &unban);
    MACHINE_EXPECT(unban.unban && unban.unknown_count == 0u &&
                       strstr(said, "; machine eden, no version given; the cases banned on the "
                                    "machine run too") != NULL &&
                       strcmp(key, "machine=eden unban") == 0 && !ModeFromText("unbanned").unban &&
                       ModeFromText("unbanned").unknown_count == 1u,
                   "the word unban");
    // A launch after a crash goes on only with the same machine: another machine is another run.
    char other[JOURNAL_MODE_MAX];
    const RunMode scarletnx = ModeFromText("quick cpu machine=scarletnx@10ed344");
    ModeKey(key, sizeof(key), &eden);
    ModeKey(other, sizeof(other), &scarletnx);
    MACHINE_EXPECT(strcmp(key, other) != 0, "two machines are two keys");
#undef MACHINE_EXPECT
    CHECK_TRUE(SUITE, "machine= names the run's machine and its version, and a bad one says the "
                      "machine in effect",
               CHECK_NONE, wrong == 0u, "%u readings wrong, the first: %.80s; said \"%.200s\"",
               (unsigned)wrong, first, said);
}

/// skip=<suite>: the suites a run leaves out, lower case, each once and in the order of their
/// names, in the key and in what the start screen saves; a name no suite can have, or one past the
/// most it takes, is refused with the suites in effect.
static void CheckSkipWord(void) {
    char said[REPORT_NOTE_MAX + 1];
    char key[MODE_KEY_MAX];
    char saved[MODE_FILE_MAX];
    uint32_t wrong = 0;
    const char *first = "none";
#define SKIP_EXPECT(condition, what)                                                               \
    do {                                                                                           \
        if (!(condition) && wrong++ == 0u) {                                                       \
            first = (what);                                                                        \
        }                                                                                          \
    } while (0)

    const RunMode two = ModeFromText("quick skip=Tex8k skip=am-state skip=tex8k");
    ModeDescribe(said, sizeof(said), &two, MODE_FAMILIES_PRESENT);
    ModeKey(key, sizeof(key), &two);
    ModeFormat(saved, sizeof(saved), &two);
    SKIP_EXPECT(two.skip_count == 2u && strcmp(two.skip[0], "am-state") == 0 &&
                    strcmp(two.skip[1], "tex8k") == 0 && !two.skip_was_refused &&
                    two.unknown_count == 0u,
                "two suites, one twice and in capitals, kept once each in name order");
    SKIP_EXPECT(strstr(said, "; suites left out by skip=: am-state tex8k") != NULL &&
                    strcmp(key, "skip=am-state skip=tex8k") == 0 &&
                    strcmp(saved, "quick skip=am-state skip=tex8k") == 0,
                "the mode line, the key and the saved file name both");
    const RunMode reordered = ModeFromText("skip=tex8k quick skip=AM-STATE");
    char other[MODE_KEY_MAX];
    ModeKey(other, sizeof(other), &reordered);
    SKIP_EXPECT(strcmp(key, other) == 0, "another order is the same run");
    const RunMode plain = ModeFromText("quick");
    ModeDescribe(said, sizeof(said), &plain, MODE_FAMILIES_PRESENT);
    SKIP_EXPECT(plain.skip_count == 0u && strstr(said, "skip") == NULL,
                "no word, no suite left out and nothing said");

    static const struct {
        const char *text;
        const char *said;
        uint32_t keeps;
    } BAD[] = {
        { "skip=tex8k skip=te_x",
          "; skip=te_x is not a suite name, 1 to 16 letters, digits and dashes, the first a "
          "letter: the run leaves out tex8k",
          1u },
        { "skip=", "; skip= is not a suite name, 1 to 16 letters, digits and dashes, the first a "
                   "letter: the run leaves out none",
          0u },
        { "skip=8k", "; skip=8k is not a suite name", 0u },
        { "skip=abcdefghijklmnopq", "; skip=abcdefghijklmnop... is not a suite name", 0u },
        { "skip=tex8k skip=Reference",
          "; suites left out by skip=: tex8k; skip=Reference is the judge's, which every run runs: "
          "the run leaves out tex8k",
          1u },
        { "skip=selfcheck",
          "; skip=selfcheck is the judge's, which every run runs: the run leaves out none", 0u },
        { "skip=a skip=b skip=c skip=d skip=e",
          "; suites left out by skip=: a b c d; skip=e is one past the 4 suites skip= takes: the "
          "run leaves out a b c d",
          4u },
    };
    for (size_t i = 0; i < sizeof(BAD) / sizeof(BAD[0]); ++i) {
        const RunMode bad = ModeFromText(BAD[i].text);
        ModeDescribe(said, sizeof(said), &bad, MODE_FAMILIES_PRESENT);
        SKIP_EXPECT(bad.skip_was_refused && bad.skip_count == BAD[i].keeps &&
                        bad.unknown_count == 0u && strstr(said, BAD[i].said) != NULL,
                    BAD[i].text);
    }

    // The start screen does not choose the suites left out: a choice there keeps the file's.
    RunMode chosen = two;
    chosen.families_named = MODE_FAMILY_FS | MODE_FAMILY_CPU;
    chosen.chosen_on_screen = true;
    char words[MODE_KEY_MAX + 16u];
    ModeChosenWords(words, sizeof(words), &chosen);
    const RunMode resumed = ModeWithChosen(two, words);
    SKIP_EXPECT(resumed.skip_count == 2u && strcmp(resumed.skip[1], "tex8k") == 0 &&
                    resumed.families_named == (MODE_FAMILY_FS | MODE_FAMILY_CPU),
                "a launch that goes on with a choice keeps the file's suites");
#undef SKIP_EXPECT
    CHECK_TRUE(SUITE, "skip= names the suites a run leaves out, and a bad one says the suites in "
                      "effect",
               CHECK_NONE, wrong == 0u, "%u readings wrong, the first: %.80s; said \"%.200s\"",
               (unsigned)wrong, first, said);
}

/// all: every family a frontend has but pad, nvn, demo, music and pace, which named beside it add
/// theirs; in the key, through a launch that goes on with the start screen's choice, and gone once the screen
/// changes a family row, the families it named that have no row kept.
static void CheckAllWord(void) {
    char said[REPORT_NOTE_MAX + 1];
    char key[MODE_KEY_MAX];
    const uint32_t present = MODE_FAMILIES_PRESENT;
    const uint32_t everything_alone =
        present & ~(MODE_FAMILY_PAD | MODE_FAMILY_NVN | MODE_FAMILY_DEMO | MODE_FAMILY_MUSIC |
                    MODE_FAMILY_PACE);
    const RunMode all = ModeFromText("quick all");
    ModeDescribe(said, sizeof(said), &all, present);
    ModeKey(key, sizeof(key), &all);
    const bool console = all.all && all.families_named == 0u && all.unknown_count == 0u &&
                         ModeFamiliesToRun(&all, present) == everything_alone &&
                         strcmp(key, "all") == 0 &&
                         strcmp(said, "mode: quick, from the mode file; pictures of failures "
                                      "only; families cpu graphics fs kernel display video audio "
                                      "service net game libc clocks") == 0;
    const bool added = ModeFamiliesToRun(&(RunMode){ .all = true,
                                                     .families_named = MODE_FAMILY_PAD |
                                                                       MODE_FAMILY_NVN |
                                                                       MODE_FAMILY_DEMO |
                                                                       MODE_FAMILY_MUSIC |
                                                                       MODE_FAMILY_PACE },
                                         present) == present &&
                       ModeFamiliesToRun(&(RunMode){ 0 }, present) == MODE_FAMILIES_DEFAULT;
    const RunMode named = ModeFromText("quick all nvn pad demo music pace");
    const uint32_t android = MODE_FAMILY_LIBC | MODE_FAMILY_GRAPHICS | MODE_FAMILY_NET |
                             MODE_FAMILY_JNI | MODE_FAMILY_FRAMEWORK;
    const bool other_frontend = ModeFamiliesToRunOf(&all, android, 0u) == android &&
                                ModeFamiliesToRun(&named, present) == present;

    // The start screen's choice keeps it through a launch that goes on; a family row changed
    // there names the rows and keeps what all named without one, with all gone.
    RunMode chosen = all;
    chosen.quick = false;
    chosen.detailed = true;
    char words[MODE_KEY_MAX + 16u];
    ModeChosenWords(words, sizeof(words), &chosen);
    const RunMode resumed = ModeWithChosen(all, words);
    UiStartState state = UiStartOpen(&all, present);
    state.families &= ~MODE_FAMILY_GRAPHICS;
    const RunMode screen = UiStartMode(&state, all, present);
    const bool kept = resumed.all && ModeFamiliesToRun(&resumed, present) == everything_alone;
    const bool changed = !screen.all &&
                         ModeFamiliesToRun(&screen, present) ==
                             (everything_alone & ~MODE_FAMILY_GRAPHICS) &&
                         screen.chosen_on_screen;
    CHECK_TRUE(SUITE,
               "all runs every family but pad, nvn, demo, music and pace, which named beside it "
               "add theirs",
               CHECK_NONE, console && added && other_frontend && kept && changed,
               "console %d, pad, nvn, demo, music and pace added %d, another frontend %d, a launch going on %d, "
               "a row changed %d (families 0x%x); key \"%.8s\"; said \"%.150s\"",
               (int)console, (int)added, (int)other_frontend, (int)kept, (int)changed,
               (unsigned)ModeFamiliesToRun(&screen, present), key, said);
}

/// demo: the demo family, run only when named and left out of `all` and of a file that names no
/// family, so a run that does not ask for it makes nothing of it; a word of the key, said in the
/// mode line, kept by the start screen, and shown under its own family on the screens.
static void CheckDemoWord(void) {
    char said[REPORT_NOTE_MAX + 1] = "";
    char key[MODE_KEY_MAX];
    char saved[64];
    const uint32_t present = MODE_FAMILIES_PRESENT;
    const RunMode demo = ModeFromText("quick DEMO");
    ModeDescribe(said, sizeof(said), &demo, present);
    ModeKey(key, sizeof(key), &demo);
    ModeFormat(saved, sizeof(saved), &demo);
    const RunMode none = ModeFromText("quick");
    const RunMode all = ModeFromText("quick all");
    const RunMode both = ModeFromText("quick all demo");
    const RunMode typo = ModeFromText("quick demos");
    const bool read = demo.families_named == MODE_FAMILY_DEMO && demo.unknown_count == 0u &&
                      ModeFamiliesToRun(&demo, present) == MODE_FAMILY_DEMO &&
                      typo.families_named == 0u && typo.unknown_count == 1u;
    const bool asked = (MODE_FAMILIES_ASKED & MODE_FAMILY_DEMO) != 0u &&
                       (ModeFamiliesToRun(&none, present) & MODE_FAMILY_DEMO) == 0u &&
                       (ModeFamiliesToRun(&all, present) & MODE_FAMILY_DEMO) == 0u &&
                       (ModeFamiliesToRun(&both, present) & MODE_FAMILY_DEMO) != 0u;
    const bool words = strcmp(key, "demo") == 0 && strcmp(saved, "quick demo") == 0 &&
                       strcmp(said, "mode: quick, from the mode file; pictures of failures only; "
                                    "families demo") == 0;
    const bool screens = strcmp(UiFamilyName(UI_FAMILY_DEMO), "demo") == 0;
    CHECK_TRUE(SUITE, "the word demo runs the demo family, only when named, and all leaves it out",
               CHECK_NONE, read && asked && words && screens,
               "read %d, only when named %d, key \"%.16s\" saved \"%.24s\" %d, the screens' "
               "family \"%s\"; said \"%.120s\"",
               (int)read, (int)asked, key, saved, (int)words, UiFamilyName(UI_FAMILY_DEMO), said);
}

/// hooks: the console's services asked through the SDK's functions (hooks.h). A word of the key,
/// since the services answer through other code, so a launch goes on with a run only in the same
/// mode; the start screen keeps it when it saves the file and through a choice of its own.
static void CheckHooksWord(void) {
    char said[REPORT_NOTE_MAX + 1] = "";
    char key[MODE_KEY_MAX];
    char saved[128];
    const RunMode plain = ModeFromText("quick service");
    const RunMode hooks = ModeFromText("quick service HOOKS");
    ModeDescribe(said, sizeof(said), &hooks, MODE_FAMILIES_PRESENT);
    ModeKey(key, sizeof(key), &hooks);
    ModeFormat(saved, sizeof(saved), &hooks);
    const bool read = !plain.hooks && hooks.hooks && hooks.unknown_count == 0u &&
                      ModeFromText("hookss").unknown_count == 1u &&
                      !ModeFromText("hookss").hooks;
    const bool keyed = strcmp(key, "hooks service") == 0;
    const bool kept = strcmp(saved, "quick hooks service") == 0;
    const bool described =
        strstr(said, "; hooks: on the console, fs, time, pl, ngc, nsd, pctl, audio and codec "
                     "asked through the SDK's functions") != NULL;
    // The start screen chose other families: the run keeps the file's mode.
    RunMode chosen = hooks;
    chosen.families_named = MODE_FAMILY_FS;
    chosen.chosen_on_screen = true;
    char words[MODE_KEY_MAX + 16u];
    ModeChosenWords(words, sizeof(words), &chosen);
    const RunMode resumed = ModeWithChosen(hooks, words);
    const bool chose = resumed.hooks && resumed.families_named == MODE_FAMILY_FS;
    CHECK_TRUE(SUITE, "the word hooks asks the services through the SDK's functions, a word of the "
                      "key",
               CHECK_NONE, read && keyed && kept && described && chose,
               "read %d, key \"%.40s\", saved \"%.40s\", described %d, through a choice %d; said "
               "\"%.200s\"",
               (int)read, key, saved, (int)described, (int)chose, said);
}

_Static_assert(JOURNAL_MODE_MAX >= MODE_KEY_MAX + sizeof("screen  quick") - 1u,
               "a chosen record holds the widest key with the words around it");
_Static_assert(JOURNAL_LINE_MAX >= sizeof("run   \t\n") + JOURNAL_SUITE_MAX + JOURNAL_NAME_MAX +
                                       JOURNAL_MODE_MAX,
               "a run record with every field at its widest fits a journal line");

_Static_assert(WIMSY_LEVELS == 6u, "the widest mode below names every level there is");

/// The widest mode a file can ask for, every word on and `frames=` at its widest: its key is whole
/// in MODE_KEY_MAX, the run and chosen records hold it, and a launch after a crash goes on with
/// the run in that mode rather than starting over with an empty key.
static void CheckWidestMode(void) {
    static const char WIDEST[] = "quick all audio cpu demo deterministic display fatal "
                                 "frames=36000 framework fs "
                                 "game graphics hang hooks images jni kernel level=1 level=2 "
                                 "level=0 level=4 level=5 level=3 libc listen crowd=383 "
                                 "parts=1 submits=64 ring=4 binds=changed materials=1 "
                                 "order=model textures=off "
                                 "machine=scarletnx-android@12345678901234567890123456789012 "
                                 "music net "
                                 "notime nvn pace pad retry service skip=abcdefghijklmnop "
                                 "skip=bcdefghijklmnopq skip=cdefghijklmnopqr "
                                 "skip=defghijklmnopqrs stress unban video vram=1048576";
    static const char KEY[] = "all audio binds=changed cpu crowd=383 demo deterministic display "
                              "fatal "
                              "frames=36000 framework fs game "
                              "graphics hang hooks images jni kernel level=0 level=1 level=2 "
                              "level=3 level=4 level=5 libc listen "
                              "machine=scarletnx-android@12345678901234567890123456789012 "
                              "materials=1 music net "
                              "notime nvn order=model pace pad parts=1 retry ring=4 service "
                              "skip=abcdefghijklmnop "
                              "skip=bcdefghijklmnopq skip=cdefghijklmnopqr skip=defghijklmnopqrs "
                              "stress submits=64 textures=off unban video vram=1048576";
    const RunMode file = ModeFromText(WIDEST);
    char key[MODE_KEY_MAX];
    const size_t key_length = ModeKey(key, sizeof(key), &file);
    // The start screen chose it differently: not quick, and no graphics.
    RunMode chosen = file;
    chosen.families_named &= ~MODE_FAMILY_GRAPHICS;
    chosen.quick = false;
    chosen.detailed = true;
    chosen.chosen_on_screen = true;
    char run_key[JOURNAL_MODE_MAX];
    char words[JOURNAL_MODE_MAX];
    ModeJournalWords(run_key, sizeof(run_key), words, sizeof(words), &file, &chosen);

    static char build[JOURNAL_NAME_MAX];
    memset(build, 'b', sizeof(build) - 1u);
    build[sizeof(build) - 1u] = '\0';
    char text[2048] = "";
    JournalRecord record;
    memset(&record, 0, sizeof(record));
    record.kind = JOURNAL_RUN;
    snprintf(record.suite, sizeof(record.suite), "0.5.0");
    snprintf(record.name, sizeof(record.name), "%s", build);
    snprintf(record.mode, sizeof(record.mode), "%s", run_key);
    char line[JOURNAL_LINE_MAX];
    const size_t run_line = JournalFormat(line, sizeof(line), &record);
    snprintf(text, sizeof(text), "%s", line);
    memset(&record, 0, sizeof(record));
    record.kind = JOURNAL_CHOSEN;
    snprintf(record.mode, sizeof(record.mode), "%s", words);
    const size_t chosen_line = JournalFormat(line, sizeof(line), &record);
    snprintf(text + strlen(text), sizeof(text) - strlen(text), "%slaunch 1\t\n", line);
    JournalState state;
    JournalStateInit(&state);
    JournalReadText(&state, text, strlen(text));
    const JournalPlan plan = JournalPlanStart(&state, "0.5.0", build, key, 0);
    const RunMode resumed = ModeWithChosen(file, state.chosen);
    char resumed_key[MODE_KEY_MAX];
    ModeKey(resumed_key, sizeof(resumed_key), &resumed);
    char chosen_key[MODE_KEY_MAX];
    ModeKey(chosen_key, sizeof(chosen_key), &chosen);

    CHECK_TRUE(SUITE, "the widest mode goes into the journal whole and a launch goes on in it",
               CHECK_NONE,
               key_length == sizeof(KEY) - 1u && strcmp(key, KEY) == 0 &&
                   strcmp(run_key, KEY) == 0 && words[0] != '\0' && run_line > 0u &&
                   chosen_line > 0u && plan.start != JOURNAL_FRESH &&
                   strcmp(resumed_key, chosen_key) == 0 && resumed.detailed,
               "key %zu of %zu characters, \"%.60s...\"; chosen words %zu; run record %zu, chosen "
               "%zu bytes; plan %d; resumed \"%.60s...\"",
               key_length, sizeof(KEY) - 1u, key, strlen(words), run_line, chosen_line,
               (int)plan.start, resumed_key);
}

/// How much of the heading band is drawn in the colour a failure is shouted in.
static uint32_t CountRed(const UiFrame *frame) {
    static const uint8_t SHOUT[3] = { 0xA5, 0x47, 0x3C };
    uint32_t seen = 0;
    for (uint32_t y = UI_BODY_TOP; y < UI_BODY_TOP + UI_BUTTON_HEIGHT; ++y) {
        for (uint32_t x = 0; x < frame->width; ++x) {
            const uint8_t *const pixel = UiPixel(frame, x, y);
            if (pixel != NULL && memcmp(pixel, SHOUT, 3u) == 0) {
                ++seen;
            }
        }
    }
    return seen;
}

/// The families a frontend has, and which of them run when the mode file names none: the console's
/// libc only when named, so its runs that name no family report what they did before it; Android's
/// every one.
static void CheckFrontendFamilies(void) {
    const uint32_t android = MODE_FAMILY_LIBC | MODE_FAMILY_GRAPHICS | MODE_FAMILY_NET |
                             MODE_FAMILY_JNI | MODE_FAMILY_FRAMEWORK;
    const RunMode words = ModeFromText("quick libc jni framework");
    char key[MODE_KEY_MAX];
    ModeKey(key, sizeof(key), &words);
    const RunMode none = ModeFromText("quick");
    char console_said[REPORT_NOTE_MAX + 1];
    ModeDescribe(console_said, sizeof(console_said), &words, MODE_FAMILIES_PRESENT);
    char android_said[REPORT_NOTE_MAX + 1];
    ModeDescribeOf(android_said, sizeof(android_said), &none, android, 0u);
    const bool words_right =
        words.families_named == (MODE_FAMILY_LIBC | MODE_FAMILY_JNI | MODE_FAMILY_FRAMEWORK) &&
        words.unknown_count == 0u && strcmp(key, "framework jni libc") == 0;
    const bool console_right =
        (ModeFamiliesToRun(&none, MODE_FAMILIES_PRESENT) & MODE_FAMILY_LIBC) == 0u &&
        ModeFamiliesToRun(&words, MODE_FAMILIES_PRESENT) == MODE_FAMILY_LIBC &&
        strstr(console_said, "families libc; not in this build: jni framework") != NULL;
    const bool android_right =
        ModeFamiliesToRunOf(&none, android, 0u) == android &&
        ModeFamiliesToRunOf(&words, android, 0u) ==
            (MODE_FAMILY_LIBC | MODE_FAMILY_JNI | MODE_FAMILY_FRAMEWORK) &&
        strstr(android_said, "families graphics net libc jni framework") != NULL;
    CHECK_TRUE(SUITE, "libc, jni and framework are words, and each frontend runs its own families",
               CHECK_NONE, words_right && console_right && android_right,
               "words %s (key \"%.60s\"); console %s (\"%.120s\"); android %s (\"%.120s\")",
               words_right ? "right" : "wrong", key, console_right ? "right" : "wrong",
               console_said, android_right ? "right" : "wrong", android_said);
}

/// @p name under the scratch corner, whole, into @p out: false when it does not fit. A path cut
/// short names a folder whose parent is not there, so nothing is made under it; the corner is
/// long where TMPDIR is an app's cache folder on a desktop (Android's layer of an emulator keeps
/// an app's data in the user's own folders).
static bool ScratchPath(char *out, size_t out_size, const char *name) {
    const int written = snprintf(out, out_size, "%s/%s", Scratch(), name);
    return written > 0 && (size_t)written < out_size;
}

/// The runner's paths under a frontend's root, and a root too long for them refused.
static void CheckRunnerRoot(void) {
    // A root one character longer than the runner holds, then one under the support suite's corner.
    static char too_long[RUNNER_ROOT_MAX + 2u];
    memset(too_long, 'r', RUNNER_ROOT_MAX + 1u);
    too_long[RUNNER_ROOT_MAX + 1u] = '\0';
    static Runner runner;
    RunnerFrontend frontend;
    memset(&frontend, 0, sizeof(frontend));
    frontend.root = too_long;
    const bool refused = !RunnerInit(&runner, &frontend);
    char root[RUNNER_ROOT_MAX + 1u];
    const bool fits = ScratchPath(root, sizeof(root), "runner-root");
    frontend.root = root;
    char mode_path[RUNNER_ROOT_MAX + 8u];
    char crashes[RUNNER_ROOT_MAX + 16u];
    snprintf(mode_path, sizeof(mode_path), "%s/mode", root);
    snprintf(crashes, sizeof(crashes), "%s/crashes", root);
    const bool named = fits && RunnerInit(&runner, &frontend) && strcmp(runner.mode_path, mode_path) == 0 &&
                       strcmp(runner.crash_list_path, crashes) == 0 &&
                       strstr(runner.runs_directory, "/runner-root/runs") != NULL &&
                       strstr(runner.last_run_path, "/runner-root/last-run") != NULL &&
                       strstr(runner.baseline_directory, "/runner-root/baseline") != NULL;
    (void)rmdir(root);
    CHECK_TRUE(SUITE, "the runner names its files under a frontend's root, and refuses one too long",
               CHECK_NONE, refused && named,
               "%sa root of %u characters %s; under %.80s the mode file is %.100s, the crash list %.100s, "
               "runs %.60s",
               fits ? "" : "the scratch corner is too long for a root; ",
               (unsigned)(RUNNER_ROOT_MAX + 1u), refused ? "refused" : "taken", root,
               runner.mode_path, runner.crash_list_path, runner.runs_directory);
}

/// The folder a launch runs from: the old one, whole, on a card an edenprobe build left and no
/// Amberlith build has run on; the root otherwise. Scratch files a case leaves in the root (its
/// fs/ folder) do not make it one Amberlith ran on.
static void CheckOldRoot(void) {
    static const struct {
        bool root_mode, root_runs, old_mode, old_runs;
        RunnerRootChoice want;
    } RULES[] = {
        { false, false, false, false, RUNNER_ROOT_NEW },
        { false, false, true, false, RUNNER_ROOT_OLD },
        { false, false, false, true, RUNNER_ROOT_OLD },
        { true, false, true, true, RUNNER_ROOT_NEW_BESIDE_OLD },
        { false, true, false, true, RUNNER_ROOT_NEW_BESIDE_OLD },
        { true, true, false, false, RUNNER_ROOT_NEW },
    };
    unsigned rules = 0;
    for (size_t i = 0; i < sizeof(RULES) / sizeof(RULES[0]); ++i) {
        rules += RunnerOldRoot(RULES[i].root_mode, RULES[i].root_runs, RULES[i].old_mode,
                               RULES[i].old_runs) == RULES[i].want
                     ? 1u
                     : 0u;
    }
    char root[RUNNER_ROOT_MAX + 1u];
    char old[RUNNER_ROOT_MAX + 1u];
    char path[RUNNER_ROOT_MAX + 16u];
    const bool root_fits = ScratchPath(root, sizeof(root), "amberlith-root");
    const bool fits = ScratchPath(old, sizeof(old), "edenprobe-root") && root_fits;
    (void)mkdir(old, 0777);
    snprintf(path, sizeof(path), "%s/mode", old);
    FILE *mode = fopen(path, "w");
    if (mode != NULL) {
        fputs("quick\n", mode);
        fclose(mode);
    }
    (void)mkdir(root, 0777);
    snprintf(path, sizeof(path), "%s/fs", root);
    (void)mkdir(path, 0777);
    static Runner runner;
    RunnerFrontend frontend;
    memset(&frontend, 0, sizeof(frontend));
    frontend.root = root;
    frontend.old_root = old;
    const bool took_old = fits && RunnerInit(&runner, &frontend) && runner.root_choice == RUNNER_ROOT_OLD &&
                          strcmp(runner.root, old) == 0 && strcmp(RunnerRootInUse(), old) == 0 &&
                          strncmp(runner.mode_path, old, strlen(old)) == 0;
    snprintf(path, sizeof(path), "%s/runs", root);
    (void)mkdir(path, 0777);
    const bool took_root = fits && RunnerInit(&runner, &frontend) &&
                           runner.root_choice == RUNNER_ROOT_NEW_BESIDE_OLD &&
                           strcmp(runner.root, root) == 0 && strcmp(RunnerRootInUse(), root) == 0;
    (void)rmdir(path);
    snprintf(path, sizeof(path), "%s/fs", root);
    (void)rmdir(path);
    (void)rmdir(root);
    snprintf(path, sizeof(path), "%s/mode", old);
    (void)remove(path);
    (void)rmdir(old);
    CHECK_TRUE(SUITE,
               "a card an edenprobe build left runs from its folder whole until an Amberlith build "
               "has run on it",
               CHECK_NONE, rules == sizeof(RULES) / sizeof(RULES[0]) && took_old && took_root,
               "%s%u of %u rules right; with edenprobe's mode file and only a scratch folder in the "
               "root, %s; with runs/ in the root, %s",
               fits ? "" : "the scratch corner is too long for a root; ", rules,
               (unsigned)(sizeof(RULES) / sizeof(RULES[0])),
               took_old ? "the old folder" : "not the old folder",
               took_root ? "the root" : "not the root");
}

static void CheckLayout(void) {
    uint8_t *const pixels = (uint8_t *)malloc((size_t)FRAME_WIDTH * FRAME_HEIGHT * 4u);
    if (pixels == NULL) {
        // A machine with too little memory for the console's frame (the DS) cannot compose one
        ReportSkip(SUITE, "a frame has somewhere to be composed", REPORT_REASON_UNAVAILABLE,
                   NoFrame());
        return;
    }
    const UiFrame frame = { pixels, FRAME_WIDTH, FRAME_HEIGHT, FRAME_WIDTH * 4u };

    // No files for this one: it needs a closed picture and a record, and three more writes on
    // an emulated memory card cost more than everything else this suite does.
    PictureWriteEveryCase(false);
    Picture *const picture = BuildFixture(PICTURE_COLOUR);
    PictureRecord record;
    memset(&record, 0, sizeof(record));
    snprintf(record.suite, sizeof(record.suite), "support");
    snprintf(record.name, sizeof(record.name), "a fixture");
    snprintf(record.tier, sizeof(record.tier), "none");
    snprintf(record.detail, sizeof(record.detail), "one pixel wrong");
    record.width = FIXTURE_WIDTH;
    record.height = FIXTURE_HEIGHT;
    record.format = PICTURE_COLOUR;
    record.got = fixture_got;
    record.expected = fixture_expected;
    record.verdict = fixture_verdict;
    // Closed before anything below reports, or the next line to go out would adopt this
    // picture and write it under that case's name.
    PicturePaths fixture_paths;
    PictureFinish(SUITE, "the fixture", "none", true, "", &fixture_paths);
    Remember(&fixture_paths);
    if (picture == NULL) {
        ReportCase(SUITE, "a frame has a picture to draw", CHECK_NONE, false,
                   "the fixture would not open");
        free(pixels);
        return;
    }

    // The fixture as the one case of a run, opened on its pictures, as the report would have
    // kept it.
    static ReportRecord line;
    static UiRun run;
    memset(&line, 0, sizeof(line));
    snprintf(line.suite, sizeof(line.suite), "support");
    snprintf(line.name, sizeof(line.name), "a fixture");
    snprintf(line.tier, sizeof(line.tier), "none");
    snprintf(line.detail, sizeof(line.detail), "one pixel wrong");
    line.result = REPORT_FAIL;
    line.picture = 0;
    UiRunIndex(&run, &line, 1, 1);
    UiState state = UiStart(&run);
    state.level = UI_LEVEL_CASE;
    state.view = UI_VIEW_DIFF;
    UiCompose(&frame, &run, state, &record);

    // The single panel is centred where the layout says (UiPanelRect), and a panel drawn
    // anywhere else fails here.
    const UiRect alone = UiPanelRect(FRAME_WIDTH, FRAME_HEIGHT, FIXTURE_WIDTH, FIXTURE_HEIGHT,
                                     UI_VIEW_DIFF, 0u);
    const uint32_t scale = alone.width / FIXTURE_WIDTH;
    const uint32_t left = alone.x;
    uint8_t wrong_colour[3];
    uint8_t matched_colour[3];
    PictureDiffColour(PICTURE_WRONG, wrong_colour);
    PictureDiffColour(PICTURE_MATCHED, matched_colour);
    const uint8_t *const at_wrong =
        UiPixel(&frame, left + scale + scale / 2u, UI_PANEL_TOP + scale / 2u);
    const uint8_t *const at_right = UiPixel(&frame, left + scale / 2u, UI_PANEL_TOP + scale / 2u);
    CHECK_TRUE(SUITE, "the diff panel puts the judge's colours where the pixels were",
               CHECK_NONE,
               at_wrong != NULL && at_right != NULL &&
                   memcmp(at_wrong, wrong_colour, 3u) == 0 &&
                   memcmp(at_right, matched_colour, 3u) == 0,
               "wrong pixel %02x%02x%02x, right pixel %02x%02x%02x",
               at_wrong != NULL ? at_wrong[0] : 0, at_wrong != NULL ? at_wrong[1] : 0,
               at_wrong != NULL ? at_wrong[2] : 0, at_right != NULL ? at_right[0] : 0,
               at_right != NULL ? at_right[1] : 0, at_right != NULL ? at_right[2] : 0);

    // The same target one scale factor up: every pixel of a block must be the one pixel it
    // came from, which is what nearest neighbour means and what a blurred upscale would fail.
    uint32_t blurred = 0;
    for (uint32_t row = 0; row < scale; ++row) {
        for (uint32_t column = 0; column < scale; ++column) {
            const uint8_t *const pixel = UiPixel(&frame, left + column, UI_PANEL_TOP + row);
            if (pixel == NULL || memcmp(pixel, matched_colour, 3u) != 0) {
                ++blurred;
            }
        }
    }
    CHECK_TRUE(SUITE, "a scaled up pixel is one colour and not an average", CHECK_NONE,
               blurred == 0, "%u of %u pixels in the first block were not the source colour",
               (unsigned)blurred, (unsigned)(scale * scale));

    // The verdict is on the heading in its own colour, and only when the case failed. Counted
    // across the band rather than read at one pixel, so moving the word along the line is a
    // layout change and not a broken case, while dropping it altogether still fails.
    state.view = UI_VIEW_ALL;
    line.result = REPORT_FAIL;
    UiCompose(&frame, &run, state, &record);
    const uint32_t shouting = CountRed(&frame);
    line.result = REPORT_PASS;
    UiCompose(&frame, &run, state, &record);
    const uint32_t quiet = CountRed(&frame);
    CHECK_TRUE(SUITE, "a failed case shouts its verdict on the heading and a passing one does not",
               CHECK_NONE, shouting > 100u && quiet == 0u,
               "%u pixels of it when it failed, %u when it passed", (unsigned)shouting,
               (unsigned)quiet);
    line.result = REPORT_FAIL;

    // The key under the panels, which is the only thing on the screen that says what the red
    // in the third one means.
    const UiRect panel = UiPanelRect(FRAME_WIDTH, FRAME_HEIGHT, FIXTURE_WIDTH, FIXTURE_HEIGHT,
                                     UI_VIEW_ALL, 0u);
    const uint32_t key_y = panel.y + panel.height + UI_KEY_GAP;
    const uint8_t *const swatch = UiPixel(&frame, 32u + 8u, key_y + 8u);
    CHECK_TRUE(SUITE, "the three colours of a verdict are named under the pictures", CHECK_NONE,
               swatch != NULL && memcmp(swatch, matched_colour, 3u) == 0,
               "the first swatch reads %02x%02x%02x, wanted %02x%02x%02x",
               swatch != NULL ? swatch[0] : 0, swatch != NULL ? swatch[1] : 0,
               swatch != NULL ? swatch[2] : 0, matched_colour[0], matched_colour[1],
               matched_colour[2]);

    // All four swatches, each with a lit pixel of its own word beside it, so that deleting one
    // of them or its label fails here.
    uint32_t key_wrong = 0;
    static const uint8_t KEY_ORDER[4] = { PICTURE_MATCHED, PICTURE_WRONG, PICTURE_UNJUDGED,
                                          PICTURE_UNSET };
    static const uint32_t KEY_LETTERS[4] = { 8u, 7u, 10u, 13u };
    uint32_t key_x = 32u;
    for (uint32_t i = 0; i < 4u; ++i) {
        uint8_t want[3];
        PictureDiffColour(KEY_ORDER[i], want);
        const uint8_t *const swatch = UiPixel(&frame, key_x + 8u, key_y + 8u);
        if (swatch == NULL || memcmp(swatch, want, 3u) != 0) {
            ++key_wrong;
        }
        // Somewhere in the word beside it there has to be a pixel in the colour words of the
        // second rank are written in, or the swatch is labelled with nothing.
        static const uint8_t SOFT[3] = { 0x8A, 0x86, 0x76 };
        bool lettered = false;
        for (uint32_t dx = 0; dx < KEY_LETTERS[i] * 8u && !lettered; ++dx) {
            for (uint32_t dy = 0; dy < 16u && !lettered; ++dy) {
                const uint8_t *const at = UiPixel(&frame, key_x + 22u + dx, key_y + dy);
                lettered = at != NULL && memcmp(at, SOFT, 3u) == 0;
            }
        }
        if (!lettered) {
            ++key_wrong;
        }
        key_x += 22u + KEY_LETTERS[i] * 8u + 24u;
    }
    CHECK_TRUE(SUITE, "all four colours of a verdict are named under the pictures", CHECK_NONE,
               key_wrong == 0u, "%u of eight swatches and words were missing or wrong",
               (unsigned)key_wrong);

    // Three panels rather than one, and read at the pixel where what was drawn and what was
    // expected differ, so a layout that drew one picture twice fails here.
    record.format = PICTURE_BITS;
    UiCompose(&frame, &run, state, &record);
    const uint32_t wide = panel.width / FIXTURE_WIDTH;
    const uint32_t row = UI_PANEL_TOP + wide / 2u;
    const UiRect second = UiPanelRect(FRAME_WIDTH, FRAME_HEIGHT, FIXTURE_WIDTH, FIXTURE_HEIGHT,
                                      UI_VIEW_ALL, 1u);
    const uint8_t *const drawn = UiPixel(&frame, panel.x + wide + wide / 2u, row);
    const uint8_t *const wanted_panel = UiPixel(&frame, second.x + wide + wide / 2u, row);
    CHECK_TRUE(SUITE, "the two panels show two pictures and not one twice", CHECK_NONE,
               drawn != NULL && wanted_panel != NULL && drawn[2] == fixture_got[4] &&
                   wanted_panel[2] == fixture_expected[4],
               "drawn %02x against %02x, expected %02x against %02x",
               drawn != NULL ? drawn[2] : 0, fixture_got[4],
               wanted_panel != NULL ? wanted_panel[2] : 0, fixture_expected[4]);

    free(pixels);
}

static void CheckCostModeWords(void) {
    const RunMode none = ModeFromText(NULL);
    const RunMode detailed = ModeFromText("detailed");
    const RunMode quick_all = ModeFromText("quick all");
    const RunMode quick_pace = ModeFromText("quick pace");
    const RunMode nowin = ModeFromText("nowindow");
    const RunMode browse = ModeFromText("browse");
    const RunMode cost_only = ModeFromText("costonly");
    const RunMode quick_cost = ModeFromText("quick costonly");
    const RunMode cost_both = ModeFromText("costboth");

    char key_only[MODE_KEY_MAX];
    char key_both[MODE_KEY_MAX];
    ModeKey(key_only, sizeof(key_only), &cost_only);
    ModeKey(key_both, sizeof(key_both), &cost_both);

    char desc_only[REPORT_NOTE_MAX + 1];
    char desc_both[REPORT_NOTE_MAX + 1];
    ModeDescribe(desc_only, sizeof(desc_only), &cost_only, MODE_FAMILIES_PRESENT);
    ModeDescribe(desc_both, sizeof(desc_both), &cost_both, MODE_FAMILIES_PRESENT);

    const bool gui_default = ModeShowsBootsplash(&none) && ModeShowsLauncher(&none) &&
                             ModeShowsBootsplash(&detailed) && ModeShowsLauncher(&detailed);
    const bool headless_bypass = !ModeShowsBootsplash(&quick_all) &&
                                 !ModeShowsLauncher(&quick_all) &&
                                 !ModeShowsBootsplash(&quick_pace) &&
                                 !ModeShowsLauncher(&quick_pace) &&
                                 !ModeShowsBootsplash(&quick_cost) &&
                                 !ModeShowsLauncher(&quick_cost) &&
                                 !ModeShowsBootsplash(&nowin) && !ModeShowsLauncher(&nowin) &&
                                 !ModeShowsBootsplash(&browse) && ModeOpensBrowser(&browse);
    const bool cost_flags = cost_only.cost_only && !cost_only.cost_both &&
                            quick_cost.cost_only && !quick_cost.detailed &&
                            !cost_both.cost_only && cost_both.cost_both &&
                            !ModeShowsLauncher(&cost_only) && !ModeShowsLauncher(&cost_both);
    const bool compat = quick_all.all && !quick_all.detailed && !quick_all.cost_only &&
                        quick_pace.families_named == MODE_FAMILY_PACE && !quick_pace.detailed &&
                        detailed.detailed && !detailed.cost_only;
    const bool keys_ok = strcmp(key_only, "costonly") == 0 && strcmp(key_both, "costboth") == 0 &&
                         strstr(desc_only, "costonly") != NULL &&
                         strstr(desc_both, "costboth") != NULL;

    CHECK_TRUE(SUITE,
               "costonly and costboth parse cleanly, GUI mode is default, and headless mode files "
               "bypass the bootsplash and launcher",
               CHECK_NONE, gui_default && headless_bypass && cost_flags && compat && keys_ok,
               "gui_default %d, headless_bypass %d, cost_flags %d, compat %d, keys %d (\"%.40s\", "
               "\"%.40s\")",
               (int)gui_default, (int)headless_bypass, (int)cost_flags, (int)compat, (int)keys_ok,
               key_only, key_both);
}

void RunSupport(void) {
    const char *const previous_root = PictureRoot();
    char saved[PICTURE_PATH_MAX];
    snprintf(saved, sizeof(saved), "%s", previous_root);
    const bool saved_policy = PictureWritesEveryCase();
    const bool saved_retention = PictureIsRetaining();

    // Its own corner, and every picture written whatever the verdict, because the cases below
    // are about the writer and a passing case would otherwise write nothing to look at. Nothing
    // retained either: these fixtures came from this file and not from the graphics unit, and
    // the detailed mode is for looking at what the hardware drew.
    PictureSetRoot(Scratch());
    PictureWriteEveryCase(true);
    PictureRetain(false);

    CheckNaming();
    CheckNames();
    CheckRoot();

    if (!CheckWriting()) {
        // Every case below writes a file and reads it back. They would all report the same
        // missing directory, and each would read as a defect in the thing it was checking.
        SweepUp();
        PictureSetRoot(saved);
        PictureWriteEveryCase(saved_policy);
        PictureRetain(saved_retention);
        return;
    }
    CheckTheLongestRoot();
    CheckAPixelNobodyLookedAt();
    CheckAPictureTheJudgeKeeps();
    CheckBitsAndCollisions();
    CheckReportLine();
    CheckLaunchAndMode();
    CheckCostModeWords();
    CheckLayout();
    RunSupportScreens();
    RunSupportScreenLoops();
    RunSupportBrowse();
    RunSupportJournal(Scratch());
    RunSupportBaseline(Scratch());

    CHECK_TRUE(SUITE, "this suite takes its own files away again", CHECK_NONE, SweepUp(),
               "something this suite wrote is still on the memory card");

    PictureSetRoot(saved);
    PictureWriteEveryCase(saved_policy);
    PictureRetain(saved_retention);
}
