// SPDX-FileCopyrightText: Copyright 2026 Amberlith contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// Linux's side of desktop.h (docs/Linux.md): the XDG data home, the folders under it, the machine's
// names from uname, os-release, the processor's model name and the board's DMI name, and the cost
// probes' view of it: the x86 cost model its core takes, system memory, unix's waits, the Vulkan
// loader by its soname. Nothing here needs a window or a library beyond the C library.

#define _GNU_SOURCE

#include <errno.h>
#include <gnu/libc-version.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <unistd.h>

#include "desktop.h"
#include "report.h"

bool DesktopDataHome(char *out, size_t out_size, char *why, size_t why_size) {
    const char *const xdg = getenv("XDG_DATA_HOME");
    const char *const home = getenv("HOME");
    char refused[96];
    refused[0] = '\0';
    // The XDG Base Directory Specification: a relative XDG_DATA_HOME is invalid and is ignored
    if (xdg != NULL && xdg[0] == '/') {
        snprintf(out, out_size, "%s", xdg);
        return strlen(xdg) < out_size;
    }
    if (xdg != NULL && xdg[0] != '\0') {
        snprintf(refused, sizeof(refused), "%.80s", xdg);
    }
    if (home == NULL || home[0] != '/') {
        snprintf(why, why_size,
                 "no data home: XDG_DATA_HOME is %s%s%s and HOME is %s%s%s, neither an absolute "
                 "path",
                 xdg != NULL ? "\"" : "", xdg != NULL ? xdg : "not set", xdg != NULL ? "\"" : "",
                 home != NULL ? "\"" : "", home != NULL ? home : "not set",
                 home != NULL ? "\"" : "");
        return false;
    }
    const int n = snprintf(out, out_size, "%s/.local/share", home);
    if (refused[0] != '\0') {
        snprintf(why, why_size,
                 "XDG_DATA_HOME=%s is not an absolute path, which the XDG Base Directory "
                 "Specification ignores: the data home is %s",
                 refused, out);
    }
    return n > 0 && (size_t)n < out_size;
}

bool DesktopMakeFolders(const char *path, char *why, size_t why_size) {
    char at[512];
    const int n = snprintf(at, sizeof(at), "%s", path);
    if (n <= 0 || (size_t)n >= sizeof(at)) {
        snprintf(why, why_size, "the folder %.120s... is longer than %zu bytes", path, sizeof(at));
        return false;
    }
    for (char *p = at + 1; ; ++p) {
        const bool end = *p == '\0';
        if (*p == '/' || end) {
            *p = '\0';
            if (mkdir(at, 0777) != 0 && errno != EEXIST) {
                snprintf(why, why_size, "the folder %s cannot be made: %s", at, strerror(errno));
                return false;
            }
            if (end) {
                return true;
            }
            *p = '/';
        }
    }
}

uint32_t DesktopCores(void) {
    const long online = sysconf(_SC_NPROCESSORS_ONLN);
    return online > 0 ? (uint32_t)online : 0u;
}

/// The value of @p key in a file of KEY=value or "key : value" lines, quotes and spaces trimmed.
static bool ReadField(const char *path, const char *key, char separator, char *out, size_t size) {
    FILE *const file = fopen(path, "r");
    if (file == NULL) {
        return false;
    }
    char line[512];
    const size_t key_length = strlen(key);
    bool found = false;
    while (!found && fgets(line, sizeof(line), file) != NULL) {
        if (strncmp(line, key, key_length) != 0) {
            continue;
        }
        const char *p = line + key_length;
        while (*p == ' ' || *p == '\t') {
            ++p;
        }
        if (*p != separator) {
            continue;
        }
        ++p;
        while (*p == ' ' || *p == '\t' || *p == '"' || *p == '\'') {
            ++p;
        }
        snprintf(out, size, "%s", p);
        size_t end = strlen(out);
        while (end > 0u && strchr("\n\"' ", out[end - 1u]) != NULL) {
            out[--end] = '\0';
        }
        found = end > 0u;
    }
    fclose(file);
    return found;
}

/// The first line of a file, as sysfs gives one value.
static bool ReadLine(const char *path, char *out, size_t size) {
    FILE *const file = fopen(path, "r");
    if (file == NULL) {
        return false;
    }
    const bool read = fgets(out, (int)size, file) != NULL;
    fclose(file);
    if (read) {
        out[strcspn(out, "\n")] = '\0';
    }
    return read && out[0] != '\0';
}

void DesktopNoteMachine(void) {
    struct utsname name;
    memset(&name, 0, sizeof(name));
    (void)uname(&name);
    char os[128] = "an unnamed distribution";
    (void)ReadField("/etc/os-release", "PRETTY_NAME", '=', os, sizeof(os));
    char cpu[128] = "an unnamed processor";
    (void)ReadField("/proc/cpuinfo", "model name", ':', cpu, sizeof(cpu));
    char board[96] = "none";
    (void)ReadLine("/sys/class/dmi/id/product_name", board, sizeof(board));
    ReportNote("device: %s %s %s (%s), board %s, %s, %u CPUs online, glibc %s, page size %ld",
               name.sysname, name.release, name.machine, os, board, cpu,
               (unsigned)DesktopCores(), gnu_get_libc_version(), sysconf(_SC_PAGESIZE));
}

static void Identify(char *soc, size_t soc_size, char *platform, size_t platform_size,
                     char *hardware, size_t hardware_size) {
    soc[0] = platform[0] = hardware[0] = '\0';
    (void)ReadField("/proc/cpuinfo", "model name", ':', soc, soc_size);
    (void)ReadLine("/sys/class/dmi/id/product_name", platform, platform_size);
    struct utsname name;
    if (uname(&name) == 0) {
        snprintf(hardware, hardware_size, "%s", name.machine);
    }
}

const SocCostPlatform *DesktopCostPlatform(void) {
    static char from[192];
    static SocCostPlatform platform = {
        .target = COST_TARGET_LINUX,
        .slug_prefix = "linux",
        .memory = "system",
        .contend_model = "host-bus",
        .api_platform = "unix",
        .vulkan_library = "libvulkan.so.1",
        .storage_in_run_dir = true,
        .identify = Identify,
    };
    if (platform.cpu_model == NULL) {
        const char *const x86 = SocCostX86Model(from, sizeof(from));
        // off x86, xspe prices a CPU host it has no model of with core's generic one
        platform.cpu_model = x86 != NULL ? x86 : "generic-cpu";
        platform.cpu_model_from = from;
    }
    return &platform;
}
