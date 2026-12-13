// SPDX-FileCopyrightText: Copyright 2026 Amberlith contributors
// SPDX-License-Identifier: GPL-3.0-or-later

/* Universal Android all-subsystems hardware cost-calibration suite (`soccost`).
 *
 * Auto-discovers SoC identity, CPU big/mid/little clusters, GPU (KGSL / Vulkan), NPU/DSP
 * (Hexagon FastRPC / Android NNAPI), app-private storage, OS/IPC synchronisation primitives,
 * and display/audio parameters at runtime on any Android device with zero per-device tables.
 * Emits structured `type: "metric"` JSONL lines and exports zero-PII `cost_profile.json` and
 * `xspe-cost-android-<soc>.lisp` directly into the Amberlith run directory. */

#define _GNU_SOURCE
#define VK_USE_PLATFORM_ANDROID_KHR 1
#define VK_NO_PROTOTYPES 1

#include "soccost.h"

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <linux/futex.h>
#include <linux/ioctl.h>
#include <math.h>
#include <pthread.h>
#include <sched.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/auxv.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/system_properties.h>
#include <time.h>
#include <unistd.h>
#include <vulkan/vulkan.h>

#include "costexport.h"
#include "report.h"
#include "runner.h"

#define SOC_SUITE "soccost"
#define SOC_MAX_CPUS 32u
#define SOC_MAX_CLUSTERS 4u
#define SOC_RUNS 5u

/* ---- Hardware topology ---- */

typedef struct {
    char name[16];
    uint32_t max_khz;
    uint32_t min_khz;
    uint32_t impl_id;
    uint32_t part_id;
    uint32_t core_count;
    uint32_t cores[SOC_MAX_CPUS];
} CpuCluster;

typedef struct {
    char run_dir[RUNNER_PATH_MAX];
    float display_refresh_hz;

    char soc_model[64];
    char platform[64];
    char hardware[64];
    char slug[64];
    char hw_label[192];
    char driver_label[96];
    char gpu_name[128];

    uint32_t online_cpus;
    uint32_t cluster_count;
    CpuCluster clusters[SOC_MAX_CLUSTERS];
    uint64_t hwcap;
    uint64_t hwcap2;
    bool has_lse;
    uint64_t cntfrq_hz;

    bool has_kgsl;
    bool has_vulkan;
    bool has_fastrpc;
    bool has_nnapi;

    double peak_ram_read_mbps;
    double peak_ram_write_mbps;
    double peak_ram_copy_mbps;

    /* Persistent string storage for CostProfile pointers */
    char metric_names[COST_METRICS_MAX][64];
    char metric_mids[COST_METRICS_MAX][96];
    char prop_models[COST_PROPS_MAX][32];
    char prop_keys[COST_PROPS_MAX][48];
    char rate_keys[COST_RATES_MAX][64];
    char api_names[COST_APICALLS_MAX][32];
    char api_cmds[COST_APICALLS_MAX][64];
    char contend_models[COST_CONTENDS_MAX][32];
    char contend_res[COST_CONTENDS_MAX][32];

    CostProfile profile;
} SocCostState;

static SocCostState g_soc;

void AndroidSocCostSetContext(const char *run_dir, float display_refresh_hz) {
    memset(&g_soc, 0, sizeof(g_soc));
    if (run_dir != NULL) {
        snprintf(g_soc.run_dir, sizeof(g_soc.run_dir), "%s", run_dir);
    }
    g_soc.display_refresh_hz = display_refresh_hz;
}

/* ---- Time & stats helpers ---- */

static uint64_t NowNs(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0u;
    }
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static uint64_t NsToUs(double ns) {
    if (!(ns > 0.0)) {
        return 0u;
    }
    return (uint64_t)(ns / 1000.0 + 0.5);
}

static uint64_t RoundPosU64(double v) {
    if (!(v > 0.0)) {
        return 0u;
    }
    const double r = v + 0.5;
    if (r >= 1.8e19) {
        return UINT64_MAX;
    }
    const uint64_t out = (uint64_t)r;
    return out > 0u ? out : 1u;
}

static double MedianN(const double *vals, uint32_t n) {
    if (n == 0u) {
        return 0.0;
    }
    double tmp[64];
    if (n > 64u) {
        n = 64u;
    }
    for (uint32_t i = 0u; i < n; ++i) {
        tmp[i] = vals[i];
    }
    for (uint32_t i = 1u; i < n; ++i) {
        const double key = tmp[i];
        uint32_t j = i;
        while (j > 0u && tmp[j - 1u] > key) {
            tmp[j] = tmp[j - 1u];
            --j;
        }
        tmp[j] = key;
    }
    return tmp[n / 2u];
}

static double MaxN(const double *vals, uint32_t n) {
    double hi = 0.0;
    for (uint32_t i = 0u; i < n; ++i) {
        if (vals[i] > hi) {
            hi = vals[i];
        }
    }
    return hi;
}

static uint32_t Fnv1aBytes(const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    uint32_t h = 2166136261u;
    for (size_t i = 0u; i < len; ++i) {
        h ^= (uint32_t)p[i];
        h *= 16777619u;
    }
    return h;
}

static void SanitizeToken(char *s) {
    if (s == NULL) {
        return;
    }
    for (; *s != '\0'; ++s) {
        const unsigned char c = (unsigned char)*s;
        if (c == '\r' || c == '\n' || c == '\t' || c == ';' || c == '|' || c == '"') {
            *s = ' ';
        } else if (c < 0x20u || c >= 0x7fu) {
            *s = '?';
        }
    }
}

static bool ReadSysprop(const char *key, char *out, size_t out_size) {
    char tmp[PROP_VALUE_MAX];
    memset(tmp, 0, sizeof(tmp));
    const int n = __system_property_get(key, tmp);
    if (n > 0) {
        SanitizeToken(tmp);
        snprintf(out, out_size, "%s", tmp);
        return true;
    }
    if (out_size > 0u) {
        out[0] = '\0';
    }
    return false;
}

static bool ReadSysfsU32(const char *path, uint32_t *out) {
    const int fd = open(path, O_RDONLY);
    if (fd < 0) {
        return false;
    }
    char buf[64];
    const ssize_t n = read(fd, buf, sizeof(buf) - 1u);
    close(fd);
    if (n <= 0) {
        return false;
    }
    buf[n] = '\0';
    char *end = NULL;
    const unsigned long v = strtoul(buf, &end, 10);
    if (end == buf) {
        return false;
    }
    *out = (uint32_t)v;
    return true;
}

/* ---- Profile recording helpers ---- */

static void RecordMetric(const char *domain, const char *name, const char *unit, uint32_t bytes,
                         const double *samples, uint32_t sample_count, double median, double mbps,
                         bool has_fnv1a, uint32_t fnv1a, bool ok, const char *manifest_id) {
    CostMetric m;
    memset(&m, 0, sizeof(m));
    m.domain = domain;
    m.name = name;
    m.unit = unit;
    m.bytes = bytes;
    m.median = median;
    m.sample_count = sample_count <= COST_SAMPLES_MAX ? sample_count : COST_SAMPLES_MAX;
    for (uint32_t i = 0u; i < m.sample_count; ++i) {
        m.samples[i] = samples[i];
    }
    m.mbps = mbps;
    m.fs_per_byte = mbps > 0.0 ? CostMbpsToFsPerByte(mbps) : 0u;
    m.fnv1a = fnv1a;
    m.has_fnv1a = has_fnv1a;
    m.ok = ok;
    m.manifest_id = manifest_id;

    CostExportEmitMetricLine(SOC_SUITE, &m);

    if (g_soc.profile.metric_count < COST_METRICS_MAX) {
        const uint32_t idx = g_soc.profile.metric_count++;
        snprintf(g_soc.metric_names[idx], sizeof(g_soc.metric_names[idx]), "%s", name);
        m.name = g_soc.metric_names[idx];
        if (manifest_id != NULL && manifest_id[0] != '\0') {
            snprintf(g_soc.metric_mids[idx], sizeof(g_soc.metric_mids[idx]), "%s", manifest_id);
            m.manifest_id = g_soc.metric_mids[idx];
        } else {
            m.manifest_id = NULL;
        }
        g_soc.profile.metrics[idx] = m;
    }
}

static void AddProp(const char *model, const char *prop, uint64_t value) {
    if (value == 0u || g_soc.profile.prop_count >= COST_PROPS_MAX) {
        return;
    }
    const uint32_t idx = g_soc.profile.prop_count++;
    snprintf(g_soc.prop_models[idx], sizeof(g_soc.prop_models[idx]), "%s", model);
    snprintf(g_soc.prop_keys[idx], sizeof(g_soc.prop_keys[idx]), "%s", prop);
    g_soc.profile.props[idx] = (CostModelProp){
        .model = g_soc.prop_models[idx],
        .prop = g_soc.prop_keys[idx],
        .value = value,
    };
}

static void AddRate(const char *key_lisp, uint64_t fs_value) {
    if (fs_value == 0u || g_soc.profile.rate_count >= COST_RATES_MAX) {
        return;
    }
    for (uint32_t i = 0u; i < g_soc.profile.rate_count; ++i) {
        if (strcmp(g_soc.profile.rates[i].key_lisp, key_lisp) == 0) {
            g_soc.profile.rates[i].fs_value = fs_value;
            return;
        }
    }
    const uint32_t idx = g_soc.profile.rate_count++;
    snprintf(g_soc.rate_keys[idx], sizeof(g_soc.rate_keys[idx]), "%s", key_lisp);
    g_soc.profile.rates[idx] = (CostRate){
        .key_lisp = g_soc.rate_keys[idx],
        .fs_value = fs_value,
    };
}

static void AddApiCall(const char *api, const char *command, const char *kind, uint64_t cpu_ns,
                       uint64_t p99_ns) {
    if (cpu_ns == 0u || g_soc.profile.apicall_count >= COST_APICALLS_MAX) {
        return;
    }
    const uint32_t idx = g_soc.profile.apicall_count++;
    snprintf(g_soc.api_names[idx], sizeof(g_soc.api_names[idx]), "%s", api);
    snprintf(g_soc.api_cmds[idx], sizeof(g_soc.api_cmds[idx]), "%s", command);
    g_soc.profile.apicalls[idx] = (CostApiCall){
        .api = g_soc.api_names[idx],
        .command = g_soc.api_cmds[idx],
        .kind = kind,
        .cpu_ns = cpu_ns,
        .p99_ns = p99_ns,
    };
}

static void AddContend(const char *model, const char *resource, uint64_t mbps,
                       uint32_t eff_permille) {
    if (mbps == 0u || g_soc.profile.contend_count >= COST_CONTENDS_MAX) {
        return;
    }
    const uint32_t idx = g_soc.profile.contend_count++;
    snprintf(g_soc.contend_models[idx], sizeof(g_soc.contend_models[idx]), "%s", model);
    snprintf(g_soc.contend_res[idx], sizeof(g_soc.contend_res[idx]), "%s", resource);
    g_soc.profile.contends[idx] = (CostContendResource){
        .model = g_soc.contend_models[idx],
        .resource = g_soc.contend_res[idx],
        .mbps = mbps,
        .efficiency_permille = eff_permille,
    };
}

static bool PinToCore(uint32_t core) {
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET((int)core, &set);
    return sched_setaffinity(0, sizeof(set), &set) == 0;
}

static void ClearCorePin(void) {
    cpu_set_t set;
    CPU_ZERO(&set);
    for (uint32_t i = 0u; i < g_soc.online_cpus && i < SOC_MAX_CPUS; ++i) {
        CPU_SET((int)i, &set);
    }
    (void)sched_setaffinity(0, sizeof(set), &set);
}

static bool PinToClusterCore(const CpuCluster *cl, int *out_cpu) {
    for (uint32_t i = 0u; i < cl->core_count; ++i) {
        if (PinToCore(cl->cores[i])) {
            const int cur = sched_getcpu();
            if (cur == (int)cl->cores[i]) {
                if (out_cpu != NULL) {
                    *out_cpu = cur;
                }
                return true;
            }
        }
    }
    if (out_cpu != NULL) {
        *out_cpu = sched_getcpu();
    }
    return false;
}
/* Brief 25 ms busy warmup on the pinned core so schedutil ramps to peak OPP. */
static void WarmupCore(void) {
    const uint64_t deadline = NowNs() + 25000000ULL;
    volatile uint64_t sink = 0x123456789abcdef0ULL;
    uint64_t x = sink;
    while (NowNs() < deadline) {
        for (uint32_t i = 0u; i < 4096u; ++i) {
            x = x * 6364136223846793005ULL + 1442695040888963407ULL;
        }
    }
    sink = x;
}

/* ---- Subsystem 0: Auto-discovery of SoC & CPU clusters ---- */

static void ParseCpuInfo(uint32_t impls[SOC_MAX_CPUS], uint32_t parts[SOC_MAX_CPUS]) {
    FILE *f = fopen("/proc/cpuinfo", "r");
    if (f == NULL) {
        return;
    }
    char line[256];
    int cur = -1;
    while (fgets(line, sizeof(line), f) != NULL) {
        unsigned int val = 0u;
        if (sscanf(line, "processor : %u", &val) == 1 || sscanf(line, "processor\t: %u", &val) == 1) {
            cur = val < SOC_MAX_CPUS ? (int)val : -1;
        } else if (cur >= 0 && strstr(line, "CPU implementer") != NULL) {
            const char *col = strchr(line, ':');
            if (col != NULL) {
                impls[cur] = (uint32_t)strtoul(col + 1, NULL, 0);
            }
        } else if (cur >= 0 && strstr(line, "CPU part") != NULL) {
            const char *col = strchr(line, ':');
            if (col != NULL) {
                parts[cur] = (uint32_t)strtoul(col + 1, NULL, 0);
            }
        }
    }
    fclose(f);
}

static void DiscoverTopology(void) {
    ReadSysprop("ro.soc.model", g_soc.soc_model, sizeof(g_soc.soc_model));
    ReadSysprop("ro.board.platform", g_soc.platform, sizeof(g_soc.platform));
    ReadSysprop("ro.hardware", g_soc.hardware, sizeof(g_soc.hardware));

    const char *raw_soc = g_soc.soc_model[0] != '\0'
                              ? g_soc.soc_model
                              : (g_soc.platform[0] != '\0' ? g_soc.platform : g_soc.hardware);
    char soc_part[48];
    CostExportSlug(soc_part, sizeof(soc_part), raw_soc != NULL && raw_soc[0] != '\0' ? raw_soc : "soc");
    snprintf(g_soc.slug, sizeof(g_soc.slug), "android-%s", soc_part);

    long ncpu = sysconf(_SC_NPROCESSORS_CONF);
    if (ncpu <= 0) {
        ncpu = sysconf(_SC_NPROCESSORS_ONLN);
    }
    if (ncpu <= 0) {
        ncpu = 1;
    }
    if (ncpu > (long)SOC_MAX_CPUS) {
        ncpu = (long)SOC_MAX_CPUS;
    }
    g_soc.online_cpus = (uint32_t)ncpu;

#if defined(__aarch64__)
    g_soc.hwcap = (uint64_t)getauxval(AT_HWCAP);
    g_soc.hwcap2 = (uint64_t)getauxval(AT_HWCAP2);
    /* HWCAP_ATOMICS (LSE) is bit 8 on Linux AArch64 */
    g_soc.has_lse = ((g_soc.hwcap & (1ULL << 8)) != 0u);
    uint64_t frq = 0u;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(frq));
    g_soc.cntfrq_hz = frq;
#else
    g_soc.hwcap = 0u;
    g_soc.hwcap2 = 0u;
    g_soc.has_lse = false;
    g_soc.cntfrq_hz = 1000000000ULL;
#endif

    uint32_t impls[SOC_MAX_CPUS];
    uint32_t parts[SOC_MAX_CPUS];
    memset(impls, 0, sizeof(impls));
    memset(parts, 0, sizeof(parts));
    ParseCpuInfo(impls, parts);

    uint32_t max_khz[SOC_MAX_CPUS];
    uint32_t min_khz[SOC_MAX_CPUS];
    memset(max_khz, 0, sizeof(max_khz));
    memset(min_khz, 0, sizeof(min_khz));

    for (uint32_t c = 0u; c < g_soc.online_cpus; ++c) {
        char path[128];
        snprintf(path, sizeof(path), "/sys/devices/system/cpu/cpu%u/cpufreq/cpuinfo_max_freq", c);
        if (!ReadSysfsU32(path, &max_khz[c])) {
            snprintf(path, sizeof(path), "/sys/devices/system/cpu/cpu%u/cpufreq/scaling_max_freq", c);
            (void)ReadSysfsU32(path, &max_khz[c]);
        }
        snprintf(path, sizeof(path), "/sys/devices/system/cpu/cpu%u/cpufreq/cpuinfo_min_freq", c);
        (void)ReadSysfsU32(path, &min_khz[c]);
    }

    /* Group cores by distinct (max_khz, part_id) into clusters */
    g_soc.cluster_count = 0u;
    for (uint32_t c = 0u; c < g_soc.online_cpus; ++c) {
        uint32_t match = SOC_MAX_CLUSTERS;
        for (uint32_t k = 0u; k < g_soc.cluster_count; ++k) {
            const bool same_freq = (max_khz[c] != 0u && g_soc.clusters[k].max_khz == max_khz[c]);
            const bool same_part =
                (max_khz[c] == 0u && g_soc.clusters[k].max_khz == 0u && g_soc.clusters[k].part_id == parts[c]);
            if (same_freq || same_part) {
                match = k;
                break;
            }
        }
        if (match == SOC_MAX_CLUSTERS) {
            if (g_soc.cluster_count >= SOC_MAX_CLUSTERS) {
                match = g_soc.cluster_count - 1u;
            } else {
                match = g_soc.cluster_count++;
                g_soc.clusters[match].max_khz = max_khz[c];
                g_soc.clusters[match].min_khz = min_khz[c];
                g_soc.clusters[match].impl_id = impls[c];
                g_soc.clusters[match].part_id = parts[c];
                g_soc.clusters[match].core_count = 0u;
            }
        }
        CpuCluster *cl = &g_soc.clusters[match];
        if (cl->core_count < SOC_MAX_CPUS) {
            cl->cores[cl->core_count++] = c;
        }
    }

    /* Sort clusters ascending by max_khz */
    for (uint32_t i = 1u; i < g_soc.cluster_count; ++i) {
        const CpuCluster key = g_soc.clusters[i];
        uint32_t j = i;
        while (j > 0u && g_soc.clusters[j - 1u].max_khz > key.max_khz) {
            g_soc.clusters[j] = g_soc.clusters[j - 1u];
            --j;
        }
        g_soc.clusters[j] = key;
    }

    /* Assign portable cluster names */
    if (g_soc.cluster_count == 1u) {
        snprintf(g_soc.clusters[0].name, sizeof(g_soc.clusters[0].name), "cpu");
    } else if (g_soc.cluster_count == 2u) {
        snprintf(g_soc.clusters[0].name, sizeof(g_soc.clusters[0].name), "little");
        snprintf(g_soc.clusters[1].name, sizeof(g_soc.clusters[1].name), "big");
    } else if (g_soc.cluster_count == 3u) {
        snprintf(g_soc.clusters[0].name, sizeof(g_soc.clusters[0].name), "little");
        snprintf(g_soc.clusters[1].name, sizeof(g_soc.clusters[1].name), "mid");
        snprintf(g_soc.clusters[2].name, sizeof(g_soc.clusters[2].name), "big");
    } else {
        for (uint32_t k = 0u; k < g_soc.cluster_count; ++k) {
            if (k == 0u) {
                snprintf(g_soc.clusters[k].name, sizeof(g_soc.clusters[k].name), "little");
            } else if (k + 1u == g_soc.cluster_count) {
                snprintf(g_soc.clusters[k].name, sizeof(g_soc.clusters[k].name), "big");
            } else {
                snprintf(g_soc.clusters[k].name, sizeof(g_soc.clusters[k].name), "mid%u", k - 1u);
            }
        }
    }

    /* Build clean zero-PII topology description */
    char topo[256];
    int at = snprintf(topo, sizeof(topo), "soc=%s; platform=%s; cpus=%u; clusters=%u; lse=%d; cntfrq_hz=%" PRIu64,
                      g_soc.soc_model[0] != '\0' ? g_soc.soc_model : "unknown",
                      g_soc.platform[0] != '\0' ? g_soc.platform : "unknown",
                      (unsigned)g_soc.online_cpus, (unsigned)g_soc.cluster_count,
                      g_soc.has_lse ? 1 : 0, g_soc.cntfrq_hz);
    for (uint32_t k = 0u; k < g_soc.cluster_count && at > 0 && (size_t)at < sizeof(topo); ++k) {
        const CpuCluster *cl = &g_soc.clusters[k];
        at += snprintf(topo + at, sizeof(topo) - (size_t)at, "; %s=%ux@%uMHz(0x%02x:0x%03x)",
                       cl->name, (unsigned)cl->core_count, (unsigned)((cl->max_khz + 500u) / 1000u),
                       (unsigned)cl->impl_id, (unsigned)cl->part_id);
    }
    ReportNote("soccost.topology: %s", topo);
}

/* ---- Subsystem 1: A64 / CPU per-cluster micro-probes ---- */

static void ProbeTimerOverhead(void) {
    static const char *const NAME = "A64 CNTVCT_EL0 timer frequency and clock_gettime overhead";
    if (!ReportStart(SOC_SUITE, NAME)) {
        return;
    }
    enum { ITERS = 50000 };
    double cg_samples[SOC_RUNS];
    double cnt_samples[SOC_RUNS];
    uint64_t sink = 0u;

    for (uint32_t r = 0u; r < SOC_RUNS; ++r) {
        const uint64_t t0 = NowNs();
        struct timespec ts;
        for (uint32_t i = 0u; i < ITERS; ++i) {
            (void)clock_gettime(CLOCK_MONOTONIC, &ts);
            sink ^= (uint64_t)ts.tv_nsec;
        }
        const uint64_t t1 = NowNs();
        cg_samples[r] = (double)(t1 - t0) / (double)ITERS;

        const uint64_t c0 = NowNs();
#if defined(__aarch64__)
        for (uint32_t i = 0u; i < ITERS; ++i) {
            uint64_t v = 0u;
            __asm__ volatile("mrs %0, cntvct_el0" : "=r"(v));
            sink ^= v;
        }
#else
        for (uint32_t i = 0u; i < ITERS; ++i) {
            sink += i;
        }
#endif
        const uint64_t c1 = NowNs();
        cnt_samples[r] = (double)(c1 - c0) / (double)ITERS;
    }

    const double cg_med = MedianN(cg_samples, SOC_RUNS);
    const double cnt_med = MedianN(cnt_samples, SOC_RUNS);
    const bool ok = g_soc.cntfrq_hz > 0u && cg_med > 0.0;

    RecordMetric("timer_wait", "clock_gettime_ns", "ns", 0u, cg_samples, SOC_RUNS, cg_med, 0.0,
                 false, 0u, ok, NULL);
    RecordMetric("timer_wait", "cntvct_read_ns", "ns", 0u, cnt_samples, SOC_RUNS, cnt_med, 0.0,
                 false, 0u, ok, NULL);
    AddProp("a64", ":cntfrq-hz", g_soc.cntfrq_hz);
    AddProp("a64", ":cntvct-read-ps", RoundPosU64(cnt_med * 1000.0));
    AddProp("a64", ":clock-gettime-ns", RoundPosU64(cg_med));

    char detail[192];
    snprintf(detail, sizeof(detail),
             "CNTFRQ_EL0=%" PRIu64 " Hz; cntvct=%.2f ns; clock_gettime=%.2f ns (sink=0x%" PRIx64 ")",
             g_soc.cntfrq_hz, cnt_med, cg_med, sink & 0xffffu);
    ReportCaseTimeFrom(SOC_SUITE, NAME, CHECK_EXACT, REPORT_FROM_SPEC, ok, detail, NsToUs(cg_med));
}

static uint64_t BenchAluLat(uint32_t loops) {
    uint64_t a = 0x123456789abcdef1ULL;
    const uint64_t b = 0x55aa55aa33cc33ccULL;
#if defined(__aarch64__)
    for (uint32_t i = 0u; i < loops; ++i) {
        __asm__ volatile(
            "add %0, %0, #1\n\t"
            "eor %0, %0, %1\n\t"
            "sub %0, %0, #1\n\t"
            "add %0, %0, #3\n\t"
            "eor %0, %0, %1\n\t"
            "sub %0, %0, #3\n\t"
            "add %0, %0, #5\n\t"
            "eor %0, %0, %1\n\t"
            "sub %0, %0, #5\n\t"
            "add %0, %0, #7\n\t"
            "eor %0, %0, %1\n\t"
            "sub %0, %0, #7\n\t"
            "add %0, %0, #9\n\t"
            "eor %0, %0, %1\n\t"
            "sub %0, %0, #9\n\t"
            "add %0, %0, #11\n\t"
            : "+r"(a)
            : "r"(b));
    }
#else
    for (uint32_t i = 0u; i < loops; ++i) {
        for (int k = 0; k < 16; ++k) {
            a = (a + 1u) ^ b;
            __asm__ volatile("" : "+r"(a));
        }
    }
#endif
    return a;
}

static uint64_t BenchAluTput(uint32_t loops) {
    uint64_t a0 = 1u, a1 = 2u, a2 = 3u, a3 = 4u, a4 = 5u, a5 = 6u, a6 = 7u, a7 = 8u;
    const uint64_t k = 0x9e3779b97f4a7c15ULL;
#if defined(__aarch64__)
    for (uint32_t i = 0u; i < loops; ++i) {
        __asm__ volatile(
            "add %0, %0, #1\n\t"
            "eor %1, %1, %8\n\t"
            "add %2, %2, #3\n\t"
            "eor %3, %3, %8\n\t"
            "add %4, %4, #5\n\t"
            "eor %5, %5, %8\n\t"
            "add %6, %6, #7\n\t"
            "eor %7, %7, %8\n\t"
            "eor %0, %0, %8\n\t"
            "add %1, %1, #1\n\t"
            "eor %2, %2, %8\n\t"
            "add %3, %3, #3\n\t"
            "eor %4, %4, %8\n\t"
            "add %5, %5, #5\n\t"
            "eor %6, %6, %8\n\t"
            "add %7, %7, #7\n\t"
            : "+r"(a0), "+r"(a1), "+r"(a2), "+r"(a3), "+r"(a4), "+r"(a5), "+r"(a6), "+r"(a7)
            : "r"(k));
    }
#else
    for (uint32_t i = 0u; i < loops; ++i) {
        a0 += 1u; a1 ^= k; a2 += 3u; a3 ^= k;
        a4 += 5u; a5 ^= k; a6 += 7u; a7 ^= k;
        a0 ^= k; a1 += 1u; a2 ^= k; a3 += 3u;
        a4 ^= k; a5 += 5u; a6 ^= k; a7 += 7u;
        __asm__ volatile("" : "+r"(a0), "+r"(a1), "+r"(a2), "+r"(a3), "+r"(a4), "+r"(a5), "+r"(a6), "+r"(a7));
    }
#endif
    return a0 ^ a1 ^ a2 ^ a3 ^ a4 ^ a5 ^ a6 ^ a7;
}

static uint64_t BenchBitfieldLat(uint32_t loops) {
    uint64_t a = 0xf0e1d2c3b4a59687ULL;
    const uint64_t b = 0x13579bdf2468ace0ULL;
#if defined(__aarch64__)
    for (uint32_t i = 0u; i < loops; ++i) {
        __asm__ volatile(
            "ubfm %0, %0, #3, #61\n\t"
            "extr %0, %0, %1, #7\n\t"
            "ubfm %0, %0, #5, #59\n\t"
            "extr %0, %0, %1, #11\n\t"
            "ubfm %0, %0, #2, #62\n\t"
            "extr %0, %0, %1, #13\n\t"
            "ubfm %0, %0, #4, #60\n\t"
            "extr %0, %0, %1, #17\n\t"
            : "+r"(a)
            : "r"(b));
    }
#else
    for (uint32_t i = 0u; i < loops; ++i) {
        for (int k = 0; k < 8; ++k) {
            a = ((a >> 3) | (b << 61)) ^ (a >> 7);
            __asm__ volatile("" : "+r"(a));
        }
    }
#endif
    return a;
}

static uint64_t BenchMulLat(uint32_t loops) {
    uint64_t a = 0x123456789abcdef1ULL;
    const uint64_t b = 0x9e3779b97f4a7c15ULL;
#if defined(__aarch64__)
    for (uint32_t i = 0u; i < loops; ++i) {
        __asm__ volatile(
            "mul %0, %0, %1\n\t"
            "mul %0, %0, %1\n\t"
            "mul %0, %0, %1\n\t"
            "mul %0, %0, %1\n\t"
            "mul %0, %0, %1\n\t"
            "mul %0, %0, %1\n\t"
            "mul %0, %0, %1\n\t"
            "mul %0, %0, %1\n\t"
            : "+r"(a)
            : "r"(b));
    }
#else
    for (uint32_t i = 0u; i < loops; ++i) {
        for (int k = 0; k < 8; ++k) {
            a *= b;
            __asm__ volatile("" : "+r"(a));
        }
    }
#endif
    return a;
}

static uint64_t BenchUdivLat(uint32_t loops) {
    uint64_t a = 0x7123456789abcdefULL;
    const uint64_t d = 0x10003ULL;
    const uint64_t mask = 0x4000000000000001ULL;
#if defined(__aarch64__)
    for (uint32_t i = 0u; i < loops; ++i) {
        __asm__ volatile(
            "udiv %0, %0, %1\n\t"
            "orr %0, %0, %2\n\t"
            "udiv %0, %0, %1\n\t"
            "orr %0, %0, %2\n\t"
            "udiv %0, %0, %1\n\t"
            "orr %0, %0, %2\n\t"
            "udiv %0, %0, %1\n\t"
            "orr %0, %0, %2\n\t"
            : "+r"(a)
            : "r"(d), "r"(mask));
    }
#else
    for (uint32_t i = 0u; i < loops; ++i) {
        for (int k = 0; k < 4; ++k) {
            a = (a / d) | mask;
            __asm__ volatile("" : "+r"(a));
        }
    }
#endif
    return a;
}

static int64_t BenchSdivLat(uint32_t loops) {
    int64_t a = -0x3123456789abcdefLL;
    const int64_t d = 0x10003LL;
    const int64_t bias = -0x4000000000000001LL;
#if defined(__aarch64__)
    for (uint32_t i = 0u; i < loops; ++i) {
        __asm__ volatile(
            "sdiv %0, %0, %1\n\t"
            "eor %0, %0, %2\n\t"
            "sdiv %0, %0, %1\n\t"
            "eor %0, %0, %2\n\t"
            "sdiv %0, %0, %1\n\t"
            "eor %0, %0, %2\n\t"
            "sdiv %0, %0, %1\n\t"
            "eor %0, %0, %2\n\t"
            : "+r"(a)
            : "r"(d), "r"(bias));
    }
#else
    for (uint32_t i = 0u; i < loops; ++i) {
        for (int k = 0; k < 4; ++k) {
            a = (a / d) ^ bias;
            __asm__ volatile("" : "+r"(a));
        }
    }
#endif
    return a;
}

static uint64_t BenchCselRandom(uint32_t iters) {
    uint64_t x = 0x9e3779b97f4a7c15ULL;
    uint64_t acc = 0x12345678ULL;
    const uint64_t k1 = 0x100000001b3ULL;
    const uint64_t k2 = 0x517cc1b727220a95ULL;
    for (uint32_t i = 0u; i < iters; ++i) {
        x ^= x << 13;
        x ^= x >> 7;
        x ^= x << 17;
#if defined(__aarch64__)
        uint64_t t1 = acc + k1;
        uint64_t t2 = acc ^ k2;
        __asm__ volatile(
            "tst %[cond], #1\n\t"
            "csel %[out], %[a], %[b], ne\n\t"
            : [out] "=r"(acc)
            : [cond] "r"(x), [a] "r"(t1), [b] "r"(t2)
            : "cc");
#else
        acc = (x & 1u) ? (acc + k1) : (acc ^ k2);
        __asm__ volatile("" : "+r"(acc));
#endif
    }
    return acc;
}

static uint64_t BenchBranchRandom(uint32_t iters) {
    uint64_t x = 0x9e3779b97f4a7c15ULL;
    uint64_t acc = 0x12345678ULL;
    const uint64_t k1 = 0x100000001b3ULL;
    const uint64_t k2 = 0x517cc1b727220a95ULL;
    for (uint32_t i = 0u; i < iters; ++i) {
        x ^= x << 13;
        x ^= x >> 7;
        x ^= x << 17;
#if defined(__aarch64__)
        __asm__ volatile(
            "tbz %[cond], #0, 1f\n\t"
            "add %[acc], %[acc], %[k1]\n\t"
            "b 2f\n\t"
            "1:\n\t"
            "eor %[acc], %[acc], %[k2]\n\t"
            "2:\n\t"
            : [acc] "+r"(acc)
            : [cond] "r"(x), [k1] "r"(k1), [k2] "r"(k2));
#else
        if ((x & 1u) != 0u) {
            acc += k1;
            __asm__ volatile("" : "+r"(acc));
        } else {
            acc ^= k2;
            __asm__ volatile("" : "+r"(acc));
        }
#endif
    }
    return acc;
}

static uint32_t BenchNeonAddLat(uint32_t loops) {
    uint32_t buf[8] __attribute__((aligned(16))) = { 1u, 2u, 3u, 4u, 5u, 7u, 11u, 13u };
#if defined(__aarch64__)
    __asm__ volatile(
        "ld1 {v0.4s, v1.4s}, [%[p]]\n\t"
        "1:\n\t"
        "add v0.4s, v0.4s, v1.4s\n\t"
        "add v0.4s, v0.4s, v1.4s\n\t"
        "add v0.4s, v0.4s, v1.4s\n\t"
        "add v0.4s, v0.4s, v1.4s\n\t"
        "add v0.4s, v0.4s, v1.4s\n\t"
        "add v0.4s, v0.4s, v1.4s\n\t"
        "add v0.4s, v0.4s, v1.4s\n\t"
        "add v0.4s, v0.4s, v1.4s\n\t"
        "subs %w[n], %w[n], #1\n\t"
        "b.ne 1b\n\t"
        "st1 {v0.4s}, [%[p]]\n\t"
        : [n] "+r"(loops)
        : [p] "r"(buf)
        : "v0", "v1", "cc", "memory");
#else
    for (uint32_t i = 0u; i < loops * 8u; ++i) {
        buf[0] += buf[4]; buf[1] += buf[5]; buf[2] += buf[6]; buf[3] += buf[7];
    }
#endif
    return buf[0] ^ buf[1] ^ buf[2] ^ buf[3];
}

static uint32_t BenchNeonAddTput(uint32_t loops) {
    uint32_t buf[20] __attribute__((aligned(16))) = {
        1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 10u, 11u, 12u, 13u, 14u, 15u, 16u, 3u, 5u, 7u, 11u
    };
#if defined(__aarch64__)
    __asm__ volatile(
        "ld1 {v0.4s, v1.4s, v2.4s, v3.4s}, [%[p]]\n\t"
        "ld1 {v4.4s}, [%[k]]\n\t"
        "1:\n\t"
        "add v0.4s, v0.4s, v4.4s\n\t"
        "add v1.4s, v1.4s, v4.4s\n\t"
        "add v2.4s, v2.4s, v4.4s\n\t"
        "add v3.4s, v3.4s, v4.4s\n\t"
        "add v0.4s, v0.4s, v4.4s\n\t"
        "add v1.4s, v1.4s, v4.4s\n\t"
        "add v2.4s, v2.4s, v4.4s\n\t"
        "add v3.4s, v3.4s, v4.4s\n\t"
        "add v0.4s, v0.4s, v4.4s\n\t"
        "add v1.4s, v1.4s, v4.4s\n\t"
        "add v2.4s, v2.4s, v4.4s\n\t"
        "add v3.4s, v3.4s, v4.4s\n\t"
        "add v0.4s, v0.4s, v4.4s\n\t"
        "add v1.4s, v1.4s, v4.4s\n\t"
        "add v2.4s, v2.4s, v4.4s\n\t"
        "add v3.4s, v3.4s, v4.4s\n\t"
        "subs %w[n], %w[n], #1\n\t"
        "b.ne 1b\n\t"
        "eor v0.16b, v0.16b, v1.16b\n\t"
        "eor v2.16b, v2.16b, v3.16b\n\t"
        "eor v0.16b, v0.16b, v2.16b\n\t"
        "st1 {v0.4s}, [%[p]]\n\t"
        : [n] "+r"(loops)
        : [p] "r"(buf), [k] "r"(buf + 16)
        : "v0", "v1", "v2", "v3", "v4", "cc", "memory");
#else
    for (uint32_t i = 0u; i < loops * 4u; ++i) {
        for (int lane = 0; lane < 4; ++lane) {
            buf[lane] += buf[16 + lane];
            buf[4 + lane] += buf[16 + lane];
            buf[8 + lane] += buf[16 + lane];
            buf[12 + lane] += buf[16 + lane];
        }
    }
    buf[0] ^= buf[4] ^ buf[8] ^ buf[12];
#endif
    return buf[0] ^ buf[1] ^ buf[2] ^ buf[3];
}

static uint32_t BenchNeonFmlaLat(uint32_t loops) {
    float buf[12] __attribute__((aligned(16))) = {
        1.0f, 1.1f, 1.2f, 1.3f,
        0.5f, 0.5f, 0.5f, 0.5f,
        0.0001f, 0.0001f, 0.0001f, 0.0001f
    };
#if defined(__aarch64__)
    __asm__ volatile(
        "ld1 {v0.4s, v1.4s, v2.4s}, [%[p]]\n\t"
        "1:\n\t"
        "fmla v0.4s, v1.4s, v2.4s\n\t"
        "fmla v0.4s, v1.4s, v2.4s\n\t"
        "fmla v0.4s, v1.4s, v2.4s\n\t"
        "fmla v0.4s, v1.4s, v2.4s\n\t"
        "fmla v0.4s, v1.4s, v2.4s\n\t"
        "fmla v0.4s, v1.4s, v2.4s\n\t"
        "fmla v0.4s, v1.4s, v2.4s\n\t"
        "fmla v0.4s, v1.4s, v2.4s\n\t"
        "subs %w[n], %w[n], #1\n\t"
        "b.ne 1b\n\t"
        "st1 {v0.4s}, [%[p]]\n\t"
        : [n] "+r"(loops)
        : [p] "r"(buf)
        : "v0", "v1", "v2", "cc", "memory");
#else
    for (uint32_t i = 0u; i < loops * 8u; ++i) {
        for (int lane = 0; lane < 4; ++lane) {
            buf[lane] += buf[4 + lane] * buf[8 + lane];
        }
    }
#endif
    return Fnv1aBytes(buf, 16u);
}

static uint32_t BenchNeonFmlaTput(uint32_t loops) {
    float buf[24] __attribute__((aligned(16))) = {
        1.0f, 1.1f, 1.2f, 1.3f,
        2.0f, 2.1f, 2.2f, 2.3f,
        3.0f, 3.1f, 3.2f, 3.3f,
        4.0f, 4.1f, 4.2f, 4.3f,
        0.5f, 0.5f, 0.5f, 0.5f,
        0.0001f, 0.0001f, 0.0001f, 0.0001f
    };
#if defined(__aarch64__)
    __asm__ volatile(
        "ld1 {v0.4s, v1.4s, v2.4s, v3.4s}, [%[p]]\n\t"
        "ld1 {v4.4s, v5.4s}, [%[k]]\n\t"
        "1:\n\t"
        "fmla v0.4s, v4.4s, v5.4s\n\t"
        "fmla v1.4s, v4.4s, v5.4s\n\t"
        "fmla v2.4s, v4.4s, v5.4s\n\t"
        "fmla v3.4s, v4.4s, v5.4s\n\t"
        "fmla v0.4s, v4.4s, v5.4s\n\t"
        "fmla v1.4s, v4.4s, v5.4s\n\t"
        "fmla v2.4s, v4.4s, v5.4s\n\t"
        "fmla v3.4s, v4.4s, v5.4s\n\t"
        "fmla v0.4s, v4.4s, v5.4s\n\t"
        "fmla v1.4s, v4.4s, v5.4s\n\t"
        "fmla v2.4s, v4.4s, v5.4s\n\t"
        "fmla v3.4s, v4.4s, v5.4s\n\t"
        "fmla v0.4s, v4.4s, v5.4s\n\t"
        "fmla v1.4s, v4.4s, v5.4s\n\t"
        "fmla v2.4s, v4.4s, v5.4s\n\t"
        "fmla v3.4s, v4.4s, v5.4s\n\t"
        "subs %w[n], %w[n], #1\n\t"
        "b.ne 1b\n\t"
        "fadd v0.4s, v0.4s, v1.4s\n\t"
        "fadd v2.4s, v2.4s, v3.4s\n\t"
        "fadd v0.4s, v0.4s, v2.4s\n\t"
        "st1 {v0.4s}, [%[p]]\n\t"
        : [n] "+r"(loops)
        : [p] "r"(buf), [k] "r"(buf + 16)
        : "v0", "v1", "v2", "v3", "v4", "v5", "cc", "memory");
#else
    for (uint32_t i = 0u; i < loops * 4u; ++i) {
        for (int lane = 0; lane < 4; ++lane) {
            buf[lane] += buf[16 + lane] * buf[20 + lane];
            buf[4 + lane] += buf[16 + lane] * buf[20 + lane];
            buf[8 + lane] += buf[16 + lane] * buf[20 + lane];
            buf[12 + lane] += buf[16 + lane] * buf[20 + lane];
        }
    }
#endif
    return Fnv1aBytes(buf, 16u);
}

static uint32_t BenchNeonTblLat(uint32_t loops) {
    uint8_t buf[32] __attribute__((aligned(16))) = {
        1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 0,
        1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 0
    };
#if defined(__aarch64__)
    __asm__ volatile(
        "ld1 {v0.16b, v1.16b}, [%[p]]\n\t"
        "1:\n\t"
        "tbl v0.16b, {v1.16b}, v0.16b\n\t"
        "tbl v0.16b, {v1.16b}, v0.16b\n\t"
        "tbl v0.16b, {v1.16b}, v0.16b\n\t"
        "tbl v0.16b, {v1.16b}, v0.16b\n\t"
        "tbl v0.16b, {v1.16b}, v0.16b\n\t"
        "tbl v0.16b, {v1.16b}, v0.16b\n\t"
        "tbl v0.16b, {v1.16b}, v0.16b\n\t"
        "tbl v0.16b, {v1.16b}, v0.16b\n\t"
        "subs %w[n], %w[n], #1\n\t"
        "b.ne 1b\n\t"
        "st1 {v0.16b}, [%[p]]\n\t"
        : [n] "+r"(loops)
        : [p] "r"(buf)
        : "v0", "v1", "cc", "memory");
#else
    for (uint32_t i = 0u; i < loops * 8u; ++i) {
        uint8_t tmp[16];
        for (int k = 0; k < 16; ++k) {
            tmp[k] = buf[16 + (buf[k] & 15u)];
        }
        memcpy(buf, tmp, 16u);
    }
#endif
    return Fnv1aBytes(buf, 16u);
}

static uint32_t BenchNeonLd1St1(uint8_t *dst, const uint8_t *src, uint32_t bytes, uint32_t reps) {
    const uint32_t chunks = bytes / 64u;
    for (uint32_t r = 0u; r < reps; ++r) {
        const uint8_t *s = src;
        uint8_t *d = dst;
#if defined(__aarch64__)
        uint32_t n = chunks;
        __asm__ volatile(
            "1:\n\t"
            "ld1 {v0.16b, v1.16b, v2.16b, v3.16b}, [%[s]], #64\n\t"
            "st1 {v0.16b, v1.16b, v2.16b, v3.16b}, [%[d]], #64\n\t"
            "subs %w[n], %w[n], #1\n\t"
            "b.ne 1b\n\t"
            : [s] "+r"(s), [d] "+r"(d), [n] "+r"(n)
            :
            : "v0", "v1", "v2", "v3", "cc", "memory");
#else
        memcpy(d, s, (size_t)chunks * 64u);
        __asm__ volatile("" ::: "memory");
#endif
    }
    return Fnv1aBytes(dst, 64u);
}

static uint64_t BenchCasSingle(uint32_t iters) {
    uint64_t cell = 0u;
    for (uint32_t i = 0u; i < iters; ++i) {
        uint64_t expected = (uint64_t)i;
        (void)__atomic_compare_exchange_n(&cell, &expected, expected + 1u, false, __ATOMIC_ACQ_REL,
                                          __ATOMIC_RELAXED);
    }
    return __atomic_load_n(&cell, __ATOMIC_RELAXED);
}

static bool BenchPointerChaseSeries(uint8_t *arena, size_t bytes, uint32_t steps,
                                    double out_samples[SOC_RUNS], uint32_t *out_hash) {
    const size_t stride = 64u;
    const uint32_t count = (uint32_t)(bytes / stride);
    if (count < 4u) {
        return false;
    }
    uint32_t *perm = (uint32_t *)malloc((size_t)count * sizeof(uint32_t));
    if (perm == NULL) {
        return false;
    }
    for (uint32_t i = 0u; i < count; ++i) {
        perm[i] = i;
    }
    /* Sattolo single-cycle permutation defeats hardware stride prefetchers */
    uint64_t rng = 0x2545f4914f6cdd1dULL ^ (uint64_t)bytes;
    for (uint32_t i = count - 1u; i > 0u; --i) {
        rng ^= rng >> 12;
        rng ^= rng << 25;
        rng ^= rng >> 27;
        const uint32_t j = (uint32_t)((rng * 2685821657736338717ULL) % (uint64_t)i);
        const uint32_t tmp = perm[i];
        perm[i] = perm[j];
        perm[j] = tmp;
    }
    void **base = (void **)arena;
    for (uint32_t i = 0u; i < count; ++i) {
        const uint32_t next = perm[i];
        base[(size_t)i * (stride / sizeof(void *))] = &base[(size_t)next * (stride / sizeof(void *))];
    }
    free(perm);

    /* Keep advancing p across samples so large working sets (32 MiB) sweep cold lines instead of
     * re-visiting the same small L2-resident prefix on every sample. */
    void **p = base;
    if (bytes <= 512u * 1024u) {
        for (uint32_t i = 0u; i < (count < 4096u ? count : 4096u); ++i) {
            p = (void **)*p;
        }
    }
    for (uint32_t r = 0u; r < SOC_RUNS; ++r) {
        const uint64_t t0 = NowNs();
        for (uint32_t i = 0u; i < steps; i += 8u) {
            p = (void **)*p;
            p = (void **)*p;
            p = (void **)*p;
            p = (void **)*p;
            p = (void **)*p;
            p = (void **)*p;
            p = (void **)*p;
            p = (void **)*p;
        }
        const uint64_t t1 = NowNs();
        out_samples[r] = (double)(t1 - t0) / (double)steps;
    }
    if (out_hash != NULL) {
        *out_hash = (uint32_t)((uintptr_t)p ^ ((uintptr_t)p >> 16));
    }
    return true;
}

static uint64_t StreamReadBuf(const uint64_t *buf, size_t words) {
    uint64_t s0 = 0u, s1 = 0u, s2 = 0u, s3 = 0u;
    size_t i = 0u;
    for (; i + 8u <= words; i += 8u) {
        s0 += buf[i + 0u];
        s1 += buf[i + 1u];
        s2 += buf[i + 2u];
        s3 += buf[i + 3u];
        s0 += buf[i + 4u];
        s1 += buf[i + 5u];
        s2 += buf[i + 6u];
        s3 += buf[i + 7u];
    }
    return s0 + s1 + s2 + s3;
}

static void StreamWriteBuf(uint64_t *buf, size_t words, uint64_t seed) {
    for (size_t i = 0u; i + 4u <= words; i += 4u) {
        buf[i + 0u] = seed + i;
        buf[i + 1u] = seed + i + 1u;
        buf[i + 2u] = seed + i + 2u;
        buf[i + 3u] = seed + i + 3u;
    }
    __asm__ volatile("" ::: "memory");
}

static void ProbeClusterCpu(uint32_t cluster_idx) {
    const CpuCluster *cl = &g_soc.clusters[cluster_idx];
    const bool is_primary = (cluster_idx + 1u == g_soc.cluster_count);
    const char *cname = cl->name;

    char case_name[128];
    snprintf(case_name, sizeof(case_name), "CPU cluster %s (%ux @ %u MHz) ALU, NEON, branch & CAS",
             cname, (unsigned)cl->core_count, (unsigned)((cl->max_khz + 500u) / 1000u));
    if (!ReportStart(SOC_SUITE, case_name)) {
        return;
    }

    int active_cpu = -1;
    if (!PinToClusterCore(cl, &active_cpu)) {
        char msg[128];
        snprintf(msg, sizeof(msg),
                 "cannot pin to %s cluster (cores excluded by kernel cpuset; on cpu%d)", cname,
                 active_cpu);
        ReportSkip(SOC_SUITE, case_name, REPORT_REASON_UNAVAILABLE, msg);
        return;
    }
    WarmupCore();

    double alu_lat[SOC_RUNS], alu_tput[SOC_RUNS], bf_lat[SOC_RUNS], mul_lat[SOC_RUNS];
    double udiv_lat[SOC_RUNS], sdiv_lat[SOC_RUNS], csel_s[SOC_RUNS], br_s[SOC_RUNS];
    double mispred_s[SOC_RUNS];
    double n_add_l[SOC_RUNS], n_add_t[SOC_RUNS], n_fmla_l[SOC_RUNS], n_fmla_t[SOC_RUNS];
    double n_tbl_l[SOC_RUNS], n_ldst_bw[SOC_RUNS], cas_s[SOC_RUNS];

    uint64_t ref_alu = 0u, ref_mul = 0u, ref_udiv = 0u;
    bool exact = true;

    enum {
        ALU_LOOPS = 25000u,
        BF_LOOPS = 25000u,
        MUL_LOOPS = 25000u,
        DIV_LOOPS = 12000u,
        BR_ITERS = 32768u,
        NEON_LOOPS = 25000u,
        CAS_ITERS = 20000u,
    };

    uint8_t l1_src[16384] __attribute__((aligned(64)));
    uint8_t l1_dst[16384] __attribute__((aligned(64)));
    for (uint32_t i = 0u; i < sizeof(l1_src); ++i) {
        l1_src[i] = (uint8_t)(i * 131u + 17u);
    }

    for (uint32_t r = 0u; r < SOC_RUNS; ++r) {
        uint64_t t0 = NowNs();
        const uint64_t h_alu = BenchAluLat(ALU_LOOPS);
        uint64_t t1 = NowNs();
        alu_lat[r] = (double)(t1 - t0) / (double)(ALU_LOOPS * 16u);
        if (r == 0u) ref_alu = h_alu; else if (h_alu != ref_alu) exact = false;

        t0 = NowNs();
        const uint64_t h_tp = BenchAluTput(ALU_LOOPS);
        t1 = NowNs();
        alu_tput[r] = (double)(t1 - t0) / (double)(ALU_LOOPS * 16u);
        if (h_tp == 0xdeadbeefULL) exact = false;

        t0 = NowNs();
        const uint64_t h_bf = BenchBitfieldLat(BF_LOOPS);
        t1 = NowNs();
        bf_lat[r] = (double)(t1 - t0) / (double)(BF_LOOPS * 8u);
        if (h_bf == 0u) exact = false;

        t0 = NowNs();
        const uint64_t h_mul = BenchMulLat(MUL_LOOPS);
        t1 = NowNs();
        mul_lat[r] = (double)(t1 - t0) / (double)(MUL_LOOPS * 8u);
        if (r == 0u) ref_mul = h_mul; else if (h_mul != ref_mul) exact = false;

        t0 = NowNs();
        const uint64_t h_ud = BenchUdivLat(DIV_LOOPS);
        t1 = NowNs();
        udiv_lat[r] = (double)(t1 - t0) / (double)(DIV_LOOPS * 4u);
        if (r == 0u) ref_udiv = h_ud; else if (h_ud != ref_udiv) exact = false;

        t0 = NowNs();
        const int64_t h_sd = BenchSdivLat(DIV_LOOPS);
        t1 = NowNs();
        sdiv_lat[r] = (double)(t1 - t0) / (double)(DIV_LOOPS * 4u);
        if (h_sd == 0) exact = false;

        t0 = NowNs();
        const uint64_t h_cs = BenchCselRandom(BR_ITERS);
        t1 = NowNs();
        csel_s[r] = (double)(t1 - t0) / (double)BR_ITERS;

        t0 = NowNs();
        const uint64_t h_br = BenchBranchRandom(BR_ITERS);
        t1 = NowNs();
        br_s[r] = (double)(t1 - t0) / (double)BR_ITERS;
        if (h_cs != h_br) exact = false;
        /* 50% of random LFSR branches mispredict -> per-mispredict penalty = 2 * delta */
        const double delta = br_s[r] - csel_s[r];
        mispred_s[r] = delta > 0.0 ? delta * 2.0 : 0.0;

        t0 = NowNs();
        const uint32_t h_na = BenchNeonAddLat(NEON_LOOPS);
        t1 = NowNs();
        n_add_l[r] = (double)(t1 - t0) / (double)(NEON_LOOPS * 8u);
        if (h_na == 0u) exact = false;

        t0 = NowNs();
        const uint32_t h_nat = BenchNeonAddTput(NEON_LOOPS);
        t1 = NowNs();
        n_add_t[r] = (double)(t1 - t0) / (double)(NEON_LOOPS * 16u);
        if (h_nat == 0u) exact = false;

        t0 = NowNs();
        (void)BenchNeonFmlaLat(NEON_LOOPS);
        t1 = NowNs();
        n_fmla_l[r] = (double)(t1 - t0) / (double)(NEON_LOOPS * 8u);

        t0 = NowNs();
        (void)BenchNeonFmlaTput(NEON_LOOPS);
        t1 = NowNs();
        n_fmla_t[r] = (double)(t1 - t0) / (double)(NEON_LOOPS * 16u);

        t0 = NowNs();
        (void)BenchNeonTblLat(NEON_LOOPS);
        t1 = NowNs();
        n_tbl_l[r] = (double)(t1 - t0) / (double)(NEON_LOOPS * 8u);

        t0 = NowNs();
        (void)BenchNeonLd1St1(l1_dst, l1_src, sizeof(l1_src), 512u);
        t1 = NowNs();
        const double l1_dt_ns = (double)(t1 - t0);
        /* 16 KiB read + 16 KiB write = 32 KiB per rep */
        n_ldst_bw[r] = l1_dt_ns > 0.0 ? ((double)sizeof(l1_src) * 2.0 * 512.0) / (l1_dt_ns * 1e-3) : 0.0;

        t0 = NowNs();
        const uint64_t cas_cnt = BenchCasSingle(CAS_ITERS);
        t1 = NowNs();
        cas_s[r] = (double)(t1 - t0) / (double)CAS_ITERS;
        if (cas_cnt != CAS_ITERS) exact = false;
    }

    const double m_alu_l = MedianN(alu_lat, SOC_RUNS);
    const double m_alu_t = MedianN(alu_tput, SOC_RUNS);
    const double m_bf_l = MedianN(bf_lat, SOC_RUNS);
    const double m_mul_l = MedianN(mul_lat, SOC_RUNS);
    const double m_udiv_l = MedianN(udiv_lat, SOC_RUNS);
    const double m_sdiv_l = MedianN(sdiv_lat, SOC_RUNS);
    const double m_csel = MedianN(csel_s, SOC_RUNS);
    const double m_br = MedianN(br_s, SOC_RUNS);
    const double m_mispred = MedianN(mispred_s, SOC_RUNS);
    const double m_na_l = MedianN(n_add_l, SOC_RUNS);
    const double m_na_t = MedianN(n_add_t, SOC_RUNS);
    const double m_nf_l = MedianN(n_fmla_l, SOC_RUNS);
    const double m_nf_t = MedianN(n_fmla_t, SOC_RUNS);
    const double m_nt_l = MedianN(n_tbl_l, SOC_RUNS);
    const double m_ldst = MedianN(n_ldst_bw, SOC_RUNS);
    const double m_cas = MedianN(cas_s, SOC_RUNS);

    char mname[64];
    snprintf(mname, sizeof(mname), "cpu_%s_alu_lat", cname);
    RecordMetric("cpu", mname, "ns", 0u, alu_lat, SOC_RUNS, m_alu_l, 0.0, false, 0u, exact, NULL);
    snprintf(mname, sizeof(mname), "cpu_%s_alu_tput", cname);
    RecordMetric("cpu", mname, "ns", 0u, alu_tput, SOC_RUNS, m_alu_t, 0.0, false, 0u, exact, NULL);
    snprintf(mname, sizeof(mname), "cpu_%s_bitfield_lat", cname);
    RecordMetric("cpu", mname, "ns", 0u, bf_lat, SOC_RUNS, m_bf_l, 0.0, false, 0u, exact, NULL);
    snprintf(mname, sizeof(mname), "cpu_%s_mul_lat", cname);
    RecordMetric("cpu", mname, "ns", 0u, mul_lat, SOC_RUNS, m_mul_l, 0.0, false, 0u, exact, NULL);
    snprintf(mname, sizeof(mname), "cpu_%s_udiv_lat", cname);
    RecordMetric("cpu", mname, "ns", 0u, udiv_lat, SOC_RUNS, m_udiv_l, 0.0, false, 0u, exact, NULL);
    snprintf(mname, sizeof(mname), "cpu_%s_sdiv_lat", cname);
    RecordMetric("cpu", mname, "ns", 0u, sdiv_lat, SOC_RUNS, m_sdiv_l, 0.0, false, 0u, exact, NULL);
    snprintf(mname, sizeof(mname), "cpu_%s_csel_random", cname);
    RecordMetric("cpu", mname, "ns", 0u, csel_s, SOC_RUNS, m_csel, 0.0, false, 0u, exact, NULL);
    snprintf(mname, sizeof(mname), "cpu_%s_branch_random", cname);
    RecordMetric("cpu", mname, "ns", 0u, br_s, SOC_RUNS, m_br, 0.0, false, 0u, exact, NULL);
    snprintf(mname, sizeof(mname), "cpu_%s_branch_mispredict", cname);
    RecordMetric("cpu", mname, "ns", 0u, mispred_s, SOC_RUNS, m_mispred, 0.0, false, 0u, exact, NULL);
    snprintf(mname, sizeof(mname), "cpu_%s_neon_add_lat", cname);
    RecordMetric("cpu", mname, "ns", 16u, n_add_l, SOC_RUNS, m_na_l, 0.0, false, 0u, exact, NULL);
    snprintf(mname, sizeof(mname), "cpu_%s_neon_add_tput", cname);
    RecordMetric("cpu", mname, "ns", 16u, n_add_t, SOC_RUNS, m_na_t, 0.0, false, 0u, exact, NULL);
    snprintf(mname, sizeof(mname), "cpu_%s_neon_fmla_lat", cname);
    RecordMetric("cpu", mname, "ns", 16u, n_fmla_l, SOC_RUNS, m_nf_l, 0.0, false, 0u, exact, NULL);
    snprintf(mname, sizeof(mname), "cpu_%s_neon_fmla_tput", cname);
    RecordMetric("cpu", mname, "ns", 16u, n_fmla_t, SOC_RUNS, m_nf_t, 0.0, false, 0u, exact, NULL);
    snprintf(mname, sizeof(mname), "cpu_%s_neon_tbl_lat", cname);
    RecordMetric("cpu", mname, "ns", 16u, n_tbl_l, SOC_RUNS, m_nt_l, 0.0, false, 0u, exact, NULL);
    snprintf(mname, sizeof(mname), "cpu_%s_neon_ld1_st1_l1", cname);
    RecordMetric("cpu", mname, "mbps", 16384u, n_ldst_bw, SOC_RUNS, m_ldst, m_ldst, false, 0u, exact,
                 NULL);
    snprintf(mname, sizeof(mname), "cpu_%s_cas_uncontended", cname);
    RecordMetric("cpu", mname, "ns", 8u, cas_s, SOC_RUNS, m_cas, 0.0, false, 0u, exact, NULL);

    /* Export calibrated xspe A64 props per cluster + primary `a64` model */
    char model_sym[32];
    snprintf(model_sym, sizeof(model_sym), "a64-%s", cname);
    const uint64_t mhz = (uint64_t)((cl->max_khz + 500u) / 1000u);
    AddProp(model_sym, ":cores", cl->core_count);
    AddProp(model_sym, ":clock-mhz", mhz);
    AddProp(model_sym, ":alu-lat-ps", RoundPosU64(m_alu_l * 1000.0));
    AddProp(model_sym, ":alu-tput-ps", RoundPosU64(m_alu_t * 1000.0));
    AddProp(model_sym, ":bitfield-lat-ps", RoundPosU64(m_bf_l * 1000.0));
    AddProp(model_sym, ":mul-lat-ps", RoundPosU64(m_mul_l * 1000.0));
    AddProp(model_sym, ":udiv-lat-ps", RoundPosU64(m_udiv_l * 1000.0));
    AddProp(model_sym, ":sdiv-lat-ps", RoundPosU64(m_sdiv_l * 1000.0));
    AddProp(model_sym, ":branch-mispredict-ps", RoundPosU64(m_mispred * 1000.0));
    AddProp(model_sym, ":neon-add-lat-ps", RoundPosU64(m_na_l * 1000.0));
    AddProp(model_sym, ":neon-fmla-lat-ps", RoundPosU64(m_nf_l * 1000.0));
    AddProp(model_sym, ":neon-fmla-tput-ps", RoundPosU64(m_nf_t * 1000.0));
    AddProp(model_sym, ":neon-tbl-lat-ps", RoundPosU64(m_nt_l * 1000.0));
    AddProp(model_sym, ":neon-l1-bw-mbps", RoundPosU64(m_ldst));
    AddProp(model_sym, ":cas-lat-ps", RoundPosU64(m_cas * 1000.0));

    if (is_primary) {
        AddProp("a64", ":cores", g_soc.online_cpus);
        AddProp("a64", ":clock-mhz", mhz);
        AddProp("a64", ":alu-lat-ps", RoundPosU64(m_alu_l * 1000.0));
        AddProp("a64", ":alu-tput-ps", RoundPosU64(m_alu_t * 1000.0));
        AddProp("a64", ":mul-lat-ps", RoundPosU64(m_mul_l * 1000.0));
        AddProp("a64", ":udiv-lat-ps", RoundPosU64(m_udiv_l * 1000.0));
        AddProp("a64", ":sdiv-lat-ps", RoundPosU64(m_sdiv_l * 1000.0));
        AddProp("a64", ":branch-mispredict-ps", RoundPosU64(m_mispred * 1000.0));
        AddProp("a64", ":neon-add-lat-ps", RoundPosU64(m_na_l * 1000.0));
        AddProp("a64", ":neon-fmla-lat-ps", RoundPosU64(m_nf_l * 1000.0));
        AddProp("a64", ":neon-tbl-lat-ps", RoundPosU64(m_nt_l * 1000.0));
        AddProp("a64", ":cas-lat-ps", RoundPosU64(m_cas * 1000.0));
    }

    char detail[256];
    snprintf(detail, sizeof(detail),
             "%s(cpu%d): alu=%.2f/%.2f ns, mul=%.2f, udiv=%.2f, mispred=%.2f ns, fmla=%.2f/%.2f, tbl=%.2f, "
             "ld1st1=%.0f MB/s, cas=%.2f ns (%s)",
             cname, active_cpu, m_alu_l, m_alu_t, m_mul_l, m_udiv_l, m_mispred, m_nf_l, m_nf_t, m_nt_l, m_ldst,
             m_cas, g_soc.has_lse ? "LSE" : "LL/SC");
    ReportCaseTimeFrom(SOC_SUITE, case_name, CHECK_EXACT, REPORT_FROM_SPEC, exact, detail,
                       NsToUs(m_udiv_l * 1000.0));
}

static void ProbeClusterMemory(uint32_t cluster_idx) {
    const CpuCluster *cl = &g_soc.clusters[cluster_idx];
    const bool is_primary = (cluster_idx + 1u == g_soc.cluster_count);
    const char *cname = cl->name;

    char case_name[128];
    snprintf(case_name, sizeof(case_name),
             "CPU cluster %s cache hierarchy (L1/L2/LLC/RAM latency) & streaming bandwidth", cname);
    if (!ReportStart(SOC_SUITE, case_name)) {
        return;
    }

    int active_cpu = -1;
    if (!PinToClusterCore(cl, &active_cpu)) {
        char msg[128];
        snprintf(msg, sizeof(msg),
                 "cannot pin to %s cluster (cores excluded by kernel cpuset; on cpu%d)", cname,
                 active_cpu);
        ReportSkip(SOC_SUITE, case_name, REPORT_REASON_UNAVAILABLE, msg);
        return;
    }
    WarmupCore();

    /* 32 MiB arena: large enough to miss even Oryon's 12 MiB shared L2 + SLC! */
    const size_t arena_bytes = 32u * 1024u * 1024u;
    uint8_t *arena =
        (uint8_t *)mmap(NULL, arena_bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (arena == MAP_FAILED) {
        ReportSkip(SOC_SUITE, case_name, REPORT_REASON_UNAVAILABLE, "mmap(32 MiB) failed");
        return;
    }
    /* Pre-fault every 4 KiB page so demand paging does not pollute latency or bandwidth */
    for (size_t off = 0u; off < arena_bytes; off += 4096u) {
        arena[off] = (uint8_t)(off >> 12);
    }

    static const struct {
        const char *tag;
        size_t bytes;
        uint32_t steps;
    } CHASES[] = {
        { "l1_16k", 16u * 1024u, 200000u },
        { "l2_256k", 256u * 1024u, 120000u },
        { "l2_512k", 512u * 1024u, 80000u },
        { "llc_2m", 2u * 1024u * 1024u, 40000u },
        { "ram_32m", 32u * 1024u * 1024u, 65536u },
    };

    double chase_med[5] = { 0 };
    uint32_t hash_acc = 0u;
    for (size_t ci = 0u; ci < sizeof(CHASES) / sizeof(CHASES[0]); ++ci) {
        double samples[SOC_RUNS];
        memset(samples, 0, sizeof(samples));
        uint32_t h = 0u;
        if (BenchPointerChaseSeries(arena, CHASES[ci].bytes, CHASES[ci].steps, samples, &h)) {
            hash_acc ^= h;
            chase_med[ci] = MedianN(samples, SOC_RUNS);
        }
        char mname[64];
        snprintf(mname, sizeof(mname), "mem_%s_%s_lat", cname, CHASES[ci].tag);
        RecordMetric("memory_bus", mname, "ns", (uint32_t)CHASES[ci].bytes, samples, SOC_RUNS,
                     chase_med[ci], 0.0, false, 0u, chase_med[ci] > 0.0, NULL);
    }

    /* Sequential streaming bandwidth over 16 MiB (read, write, 8 MiB->8 MiB copy) */
    const size_t stream_bytes = 16u * 1024u * 1024u;
    const size_t copy_bytes = 8u * 1024u * 1024u;
    uint64_t *wbuf = (uint64_t *)arena;
    const size_t stream_words = stream_bytes / sizeof(uint64_t);

    double rd_mbps[SOC_RUNS], wr_mbps[SOC_RUNS], cp_mbps[SOC_RUNS];
    uint64_t sum = 0u;
    for (uint32_t r = 0u; r < SOC_RUNS; ++r) {
        uint64_t t0 = NowNs();
        StreamWriteBuf(wbuf, stream_words, (uint64_t)r + 1u);
        uint64_t t1 = NowNs();
        wr_mbps[r] = t1 > t0 ? (double)stream_bytes / ((double)(t1 - t0) * 1e-3) : 0.0;

        t0 = NowNs();
        sum ^= StreamReadBuf(wbuf, stream_words);
        t1 = NowNs();
        rd_mbps[r] = t1 > t0 ? (double)stream_bytes / ((double)(t1 - t0) * 1e-3) : 0.0;

        t0 = NowNs();
        memcpy(arena + copy_bytes, arena, copy_bytes);
        __asm__ volatile("" ::: "memory");
        t1 = NowNs();
        /* 8 MiB read + 8 MiB write = 16 MiB total memory traffic */
        cp_mbps[r] = t1 > t0 ? (double)(copy_bytes * 2u) / ((double)(t1 - t0) * 1e-3) : 0.0;
    }

    munmap(arena, arena_bytes);

    const double m_rd = MedianN(rd_mbps, SOC_RUNS);
    const double m_wr = MedianN(wr_mbps, SOC_RUNS);
    const double m_cp = MedianN(cp_mbps, SOC_RUNS);

    char mname[64];
    snprintf(mname, sizeof(mname), "mem_%s_ram_read_16m", cname);
    RecordMetric("memory_bus", mname, "mbps", (uint32_t)stream_bytes, rd_mbps, SOC_RUNS, m_rd, m_rd,
                 false, 0u, m_rd > 0.0, NULL);
    snprintf(mname, sizeof(mname), "mem_%s_ram_write_16m", cname);
    RecordMetric("memory_bus", mname, "mbps", (uint32_t)stream_bytes, wr_mbps, SOC_RUNS, m_wr, m_wr,
                 false, 0u, m_wr > 0.0, NULL);
    snprintf(mname, sizeof(mname), "mem_%s_ram_copy_8m", cname);
    RecordMetric("memory_bus", mname, "mbps", (uint32_t)(copy_bytes * 2u), cp_mbps, SOC_RUNS, m_cp,
                 m_cp, false, 0u, m_cp > 0.0, NULL);

    if (m_rd > g_soc.peak_ram_read_mbps) g_soc.peak_ram_read_mbps = m_rd;
    if (m_wr > g_soc.peak_ram_write_mbps) g_soc.peak_ram_write_mbps = m_wr;
    if (m_cp > g_soc.peak_ram_copy_mbps) g_soc.peak_ram_copy_mbps = m_cp;

    char model_sym[32];
    snprintf(model_sym, sizeof(model_sym), "a64-%s", cname);
    AddProp(model_sym, ":l1-hit-ps", RoundPosU64(chase_med[0] * 1000.0));
    AddProp(model_sym, ":l2-256k-ps", RoundPosU64(chase_med[1] * 1000.0));
    AddProp(model_sym, ":l2-512k-ps", RoundPosU64(chase_med[2] * 1000.0));
    AddProp(model_sym, ":llc-2m-ns", RoundPosU64(chase_med[3]));
    AddProp(model_sym, ":ram-miss-ns", RoundPosU64(chase_med[4]));
    AddProp(model_sym, ":ram-read-mbps", RoundPosU64(m_rd));
    AddProp(model_sym, ":ram-write-mbps", RoundPosU64(m_wr));
    AddProp(model_sym, ":ram-copy-mbps", RoundPosU64(m_cp));

    if (is_primary) {
        AddProp("a64", ":l1-hit-ps", RoundPosU64(chase_med[0] * 1000.0));
        AddProp("a64", ":l2-hit-ps", RoundPosU64(chase_med[1] * 1000.0));
        AddProp("a64", ":ram-miss-ns", RoundPosU64(chase_med[4]));
        AddProp("a64", ":ram-read-mbps", RoundPosU64(m_rd));
        AddProp("a64", ":ram-write-mbps", RoundPosU64(m_wr));
        AddProp("a64", ":ram-copy-mbps", RoundPosU64(m_cp));
    }

    char detail[256];
    snprintf(detail, sizeof(detail),
             "%s(cpu%d): L1=%.2f ns, L2(256K)=%.2f, L2(512K)=%.2f, 2M=%.2f, RAM(32M)=%.1f ns; "
             "read=%.0f, write=%.0f, copy=%.0f MB/s (h=0x%x)",
             cname, active_cpu, chase_med[0], chase_med[1], chase_med[2], chase_med[3], chase_med[4],
             m_rd, m_wr, m_cp, (unsigned)(hash_acc ^ (uint32_t)sum));
    ReportCaseTimeFrom(SOC_SUITE, case_name, CHECK_EXACT, REPORT_FROM_SPEC, m_rd > 0.0 && chase_med[0] > 0.0,
                       detail, NsToUs(chase_med[4] * 1000.0));
}

/* ---- Cross-core cacheline bounce ---- */

typedef struct {
    uint64_t turn __attribute__((aligned(64)));
    uint32_t peer_core;
    uint32_t rounds;
    uint32_t ready __attribute__((aligned(64)));
    uint32_t stop __attribute__((aligned(64)));
    int actual_core;
} BounceCtx;

static void *BounceWorker(void *arg) {
    BounceCtx *ctx = (BounceCtx *)arg;
    (void)PinToCore(ctx->peer_core);
    ctx->actual_core = sched_getcpu();
    __atomic_store_n(&ctx->ready, 1u, __ATOMIC_RELEASE);
    for (uint32_t i = 0u; i < ctx->rounds; ++i) {
        const uint64_t wait_val = (uint64_t)i * 2u + 1u;
        while (__atomic_load_n(&ctx->turn, __ATOMIC_ACQUIRE) != wait_val) {
            if (__atomic_load_n(&ctx->stop, __ATOMIC_ACQUIRE) != 0u) {
                return NULL;
            }
#if defined(__aarch64__)
            __asm__ volatile("yield" ::: "memory");
#endif
        }
        __atomic_store_n(&ctx->turn, wait_val + 1u, __ATOMIC_RELEASE);
    }
    return NULL;
}

static bool MeasureCachelineBounce(uint32_t core_a, uint32_t core_b, double out_samples[SOC_RUNS]) {
    enum { ROUNDS = 2000u };
    for (uint32_t r = 0u; r < SOC_RUNS; ++r) {
        BounceCtx ctx;
        memset(&ctx, 0, sizeof(ctx));
        ctx.peer_core = core_b;
        ctx.rounds = ROUNDS;
        ctx.actual_core = -1;
        /* Unpin before pthread_create so the worker does not inherit core_a's single-CPU mask */
        ClearCorePin();
        pthread_t th;
        if (pthread_create(&th, NULL, BounceWorker, &ctx) != 0) {
            return false;
        }
        (void)PinToCore(core_a);
        const int my_core = sched_getcpu();
        const uint64_t ready_deadline = NowNs() + 500000000ULL;
        while (__atomic_load_n(&ctx.ready, __ATOMIC_ACQUIRE) == 0u) {
            if (NowNs() > ready_deadline) {
                __atomic_store_n(&ctx.stop, 1u, __ATOMIC_RELEASE);
                pthread_join(th, NULL);
                return false;
            }
            sched_yield();
        }
        /* Abort cleanly if kernel cpuset forced both threads onto the same CPU */
        if (my_core >= 0 && ctx.actual_core == my_core) {
            __atomic_store_n(&ctx.stop, 1u, __ATOMIC_RELEASE);
            pthread_join(th, NULL);
            return false;
        }
        const uint64_t t0 = NowNs();
        const uint64_t sample_deadline = t0 + 200000000ULL; /* 200 ms safety budget per sample */
        uint32_t done = 0u;
        for (uint32_t i = 0u; i < ROUNDS; ++i) {
            const uint64_t send_val = (uint64_t)i * 2u + 1u;
            __atomic_store_n(&ctx.turn, send_val, __ATOMIC_RELEASE);
            while (__atomic_load_n(&ctx.turn, __ATOMIC_ACQUIRE) != send_val + 1u) {
                if (NowNs() > sample_deadline) {
                    __atomic_store_n(&ctx.stop, 1u, __ATOMIC_RELEASE);
                    goto sample_done;
                }
#if defined(__aarch64__)
                __asm__ volatile("yield" ::: "memory");
#endif
            }
            ++done;
        }
    sample_done:;
        const uint64_t t1 = NowNs();
        __atomic_store_n(&ctx.stop, 1u, __ATOMIC_RELEASE);
        pthread_join(th, NULL);
        if (done < 64u) {
            return false;
        }
        /* One-way cacheline handoff latency = round-trip / 2 */
        out_samples[r] = (double)(t1 - t0) / (double)(done * 2u);
    }
    return true;
}

static void ProbeCrossCoreBounce(void) {
    static const char *const NAME = "cross-core cacheline bounce latency (intra-cluster & big<->little)";
    if (!ReportStart(SOC_SUITE, NAME)) {
        return;
    }
    if (g_soc.online_cpus < 2u) {
        ReportSkip(SOC_SUITE, NAME, REPORT_REASON_UNAVAILABLE, "single-core CPU");
        return;
    }

    char detail[256];
    int at = 0;
    bool any_ok = false;

    for (uint32_t k = 0u; k < g_soc.cluster_count; ++k) {
        const CpuCluster *cl = &g_soc.clusters[k];
        if (cl->core_count < 2u) {
            continue;
        }
        double samples[SOC_RUNS];
        if (MeasureCachelineBounce(cl->cores[0], cl->cores[1], samples)) {
            const double med = MedianN(samples, SOC_RUNS);
            char mname[64];
            snprintf(mname, sizeof(mname), "cpu_bounce_intra_%s", cl->name);
            RecordMetric("cpu", mname, "ns", 64u, samples, SOC_RUNS, med, 0.0, false, 0u, true, NULL);
            char msym[32];
            snprintf(msym, sizeof(msym), "a64-%s", cl->name);
            AddProp(msym, ":intra-cluster-bounce-ns", RoundPosU64(med));
            if (k + 1u == g_soc.cluster_count) {
                AddProp("a64", ":cross-core-bounce-ns", RoundPosU64(med));
            }
            at += snprintf(detail + at, sizeof(detail) - (size_t)at, "%sintra_%s=%.1f ns",
                           at > 0 ? "; " : "", cl->name, med);
            any_ok = true;
        }
    }

    if (g_soc.cluster_count >= 2u) {
        const CpuCluster *lo = &g_soc.clusters[0];
        const CpuCluster *hi = &g_soc.clusters[g_soc.cluster_count - 1u];
        double samples[SOC_RUNS];
        if (MeasureCachelineBounce(hi->cores[0], lo->cores[0], samples)) {
            const double med = MedianN(samples, SOC_RUNS);
            RecordMetric("cpu", "cpu_bounce_cross_cluster", "ns", 64u, samples, SOC_RUNS, med, 0.0,
                         false, 0u, true, NULL);
            AddProp("a64", ":cross-cluster-bounce-ns", RoundPosU64(med));
            at += snprintf(detail + at, sizeof(detail) - (size_t)at, "%scross_cluster(%s<->%s)=%.1f ns",
                           at > 0 ? "; " : "", hi->name, lo->name, med);
            any_ok = true;
        }
    }

    ClearCorePin();
    ReportCaseTimeFrom(SOC_SUITE, NAME, CHECK_EXACT, REPORT_FROM_SPEC, any_ok,
                       any_ok ? detail : "bounce measurement failed", 0u);
}

/* ---- Subsystem 2: GPU micro-probes (Adreno KGSL + universal Vulkan) ---- */

/* Minimal KGSL UAPI subset for direct submit/wait timing inside soccost */
#define SOC_KGSL_IOC_TYPE 0x09
#define SOC_KGSL_CTX_FLAGS (0x1u | 0x2u | 0x10u)
#define SOC_KGSL_SUBMIT_IB_LIST 0x4u
#define SOC_KGSL_CMDLIST_IB 0x1u
#define SOC_PM4_CP_NOP_0 0x70108000u

struct soc_kgsl_drawctxt_create { unsigned int flags, drawctxt_id; };
struct soc_kgsl_drawctxt_destroy { unsigned int drawctxt_id; };
struct soc_kgsl_gpumem_alloc_id {
    unsigned int id, flags;
    size_t size, mmapsize;
    unsigned long gpuaddr;
    unsigned long pad[2];
};
struct soc_kgsl_gpumem_free_id { unsigned int id, pad; };
struct soc_kgsl_cmd_obj {
    uint64_t offset, gpuaddr, size;
    unsigned int flags, id;
};
struct soc_kgsl_gpu_cmd {
    uint64_t flags, cmdlist;
    unsigned int cmdsize, numcmds;
    uint64_t objlist;
    unsigned int objsize, numobjs;
    uint64_t synclist;
    unsigned int syncsize, numsyncs;
    unsigned int context_id, timestamp;
};
struct soc_kgsl_wait { unsigned int context_id, timestamp, timeout; };

#define SOC_IOCTL_KGSL_WAIT _IOW(SOC_KGSL_IOC_TYPE, 0x07, struct soc_kgsl_wait)
#define SOC_IOCTL_KGSL_CTX_CREATE _IOWR(SOC_KGSL_IOC_TYPE, 0x13, struct soc_kgsl_drawctxt_create)
#define SOC_IOCTL_KGSL_CTX_DESTROY _IOW(SOC_KGSL_IOC_TYPE, 0x14, struct soc_kgsl_drawctxt_destroy)
#define SOC_IOCTL_KGSL_ALLOC _IOWR(SOC_KGSL_IOC_TYPE, 0x34, struct soc_kgsl_gpumem_alloc_id)
#define SOC_IOCTL_KGSL_FREE _IOWR(SOC_KGSL_IOC_TYPE, 0x35, struct soc_kgsl_gpumem_free_id)
#define SOC_IOCTL_KGSL_GPU_CMD _IOWR(SOC_KGSL_IOC_TYPE, 0x4A, struct soc_kgsl_gpu_cmd)

static void ProbeGpuKgslDirect(void) {
    static const char *const NAME = "Adreno KGSL direct PM4 CP_NOP submit & wait latency";
    if (!ReportStart(SOC_SUITE, NAME)) {
        return;
    }
    const int kfd = open("/dev/kgsl-3d0", O_RDWR);
    if (kfd < 0) {
        char msg[96];
        snprintf(msg, sizeof(msg), "/dev/kgsl-3d0 unavailable (errno=%d)", errno);
        ReportSkip(SOC_SUITE, NAME, REPORT_REASON_UNAVAILABLE, msg);
        return;
    }

    struct soc_kgsl_drawctxt_create dc;
    memset(&dc, 0, sizeof(dc));
    dc.flags = SOC_KGSL_CTX_FLAGS;
    if (ioctl(kfd, SOC_IOCTL_KGSL_CTX_CREATE, &dc) != 0) {
        const int e = errno;
        close(kfd);
        char msg[96];
        snprintf(msg, sizeof(msg), "KGSL_DRAWCTXT_CREATE refused (errno=%d)", e);
        ReportSkip(SOC_SUITE, NAME, REPORT_REASON_UNAVAILABLE, msg);
        return;
    }

    struct soc_kgsl_gpumem_alloc_id al;
    memset(&al, 0, sizeof(al));
    al.size = 4096u;
    if (ioctl(kfd, SOC_IOCTL_KGSL_ALLOC, &al) != 0 || al.mmapsize < 4096u) {
        struct soc_kgsl_drawctxt_destroy dd = { dc.drawctxt_id };
        (void)ioctl(kfd, SOC_IOCTL_KGSL_CTX_DESTROY, &dd);
        close(kfd);
        ReportSkip(SOC_SUITE, NAME, REPORT_REASON_UNAVAILABLE, "KGSL_GPUMEM_ALLOC_ID failed");
        return;
    }
    uint32_t *map =
        (uint32_t *)mmap(NULL, al.mmapsize, PROT_READ | PROT_WRITE, MAP_SHARED, kfd, (off_t)al.id << 12);
    if (map == MAP_FAILED) {
        struct soc_kgsl_gpumem_free_id fr = { al.id, 0u };
        struct soc_kgsl_drawctxt_destroy dd = { dc.drawctxt_id };
        (void)ioctl(kfd, SOC_IOCTL_KGSL_FREE, &fr);
        (void)ioctl(kfd, SOC_IOCTL_KGSL_CTX_DESTROY, &dd);
        close(kfd);
        ReportSkip(SOC_SUITE, NAME, REPORT_REASON_UNAVAILABLE, "KGSL mmap failed");
        return;
    }
    map[0] = SOC_PM4_CP_NOP_0;

    enum { WARMUP = 4, N = 20 };
    double sub_all[N], wt_all[N];
    bool ok = true;
    for (int i = -WARMUP; i < N; ++i) {
        struct soc_kgsl_cmd_obj obj;
        memset(&obj, 0, sizeof(obj));
        obj.gpuaddr = (uint64_t)al.gpuaddr;
        obj.size = 4u;
        obj.flags = SOC_KGSL_CMDLIST_IB;
        obj.id = al.id;

        struct soc_kgsl_gpu_cmd cmd;
        memset(&cmd, 0, sizeof(cmd));
        cmd.flags = SOC_KGSL_SUBMIT_IB_LIST;
        cmd.cmdlist = (uint64_t)(uintptr_t)&obj;
        cmd.cmdsize = (unsigned int)sizeof(obj);
        cmd.numcmds = 1u;
        cmd.context_id = dc.drawctxt_id;

        const uint64_t s0 = NowNs();
        if (ioctl(kfd, SOC_IOCTL_KGSL_GPU_CMD, &cmd) != 0) {
            ok = false;
            break;
        }
        const uint64_t s1 = NowNs();

        struct soc_kgsl_wait wt = { dc.drawctxt_id, cmd.timestamp, 2000u };
        const uint64_t w0 = NowNs();
        if (ioctl(kfd, SOC_IOCTL_KGSL_WAIT, &wt) != 0) {
            ok = false;
            break;
        }
        const uint64_t w1 = NowNs();

        if (i >= 0) {
            sub_all[i] = (double)(s1 - s0);
            wt_all[i] = (double)(w1 - w0);
        }
    }

    munmap(map, al.mmapsize);
    struct soc_kgsl_gpumem_free_id fr = { al.id, 0u };
    struct soc_kgsl_drawctxt_destroy dd = { dc.drawctxt_id };
    (void)ioctl(kfd, SOC_IOCTL_KGSL_FREE, &fr);
    (void)ioctl(kfd, SOC_IOCTL_KGSL_CTX_DESTROY, &dd);
    close(kfd);

    if (!ok) {
        ReportCaseTimeFrom(SOC_SUITE, NAME, CHECK_EXACT, REPORT_FROM_SPEC, false,
                           "KGSL submit/wait ioctl failed", 0u);
        return;
    }

    g_soc.has_kgsl = true;
    g_soc.profile.gpu_ok = true;
    const double sub_med = MedianN(sub_all, N);
    const double sub_max = MaxN(sub_all, N);
    const double wt_med = MedianN(wt_all, N);
    const double wt_max = MaxN(wt_all, N);
    double sub5[SOC_RUNS], wt5[SOC_RUNS];
    for (uint32_t i = 0u; i < SOC_RUNS; ++i) {
        sub5[i] = sub_all[i * 4u];
        wt5[i] = wt_all[i * 4u];
    }

    RecordMetric("gpu", "kgsl_gpu_command_submit", "ns", 4u, sub5, SOC_RUNS, sub_med, 0.0, false,
                 0u, true, NULL);
    RecordMetric("gpu", "kgsl_wait_timestamp", "ns", 0u, wt5, SOC_RUNS, wt_med, 0.0, false, 0u,
                 true, NULL);
    AddProp("adreno", ":kgsl-submit-ns", RoundPosU64(sub_med));
    AddProp("adreno", ":kgsl-wait-ns", RoundPosU64(wt_med));
    AddApiCall("adreno", "IOCTL_KGSL_GPU_COMMAND", "issue", RoundPosU64(sub_med), RoundPosU64(sub_max));
    AddApiCall("adreno", "IOCTL_KGSL_DEVICE_WAITTIMESTAMP_CTXTID", "sync", RoundPosU64(wt_med),
               RoundPosU64(wt_max));
    AddRate("(:submit :handle)", RoundPosU64(sub_med) * 1000000ULL);
    AddRate("(:gpu :wait)", RoundPosU64(wt_med) * 1000000ULL);

    char detail[192];
    snprintf(detail, sizeof(detail), "KGSL submit=%.1f us (max %.1f us), wait=%.1f us (max %.1f us)",
             sub_med / 1000.0, sub_max / 1000.0, wt_med / 1000.0, wt_max / 1000.0);
    ReportCaseTimeFrom(SOC_SUITE, NAME, CHECK_EXACT, REPORT_FROM_SPEC, true, detail,
                       NsToUs(sub_med + wt_med));
}

/* Validated SPIR-V 1.0 compute shader:
 *   layout(local_size_x = 64) in;
 *   layout(std430, set = 0, binding = 0) buffer Buf { uint data[]; };
 *   void main() { uint i = gl_GlobalInvocationID.x; data[i] = data[i] + 1u; } */
static const uint32_t kComputeIncSpv[215] = {
    0x07230203u, 0x00010000u, 0x0008000bu, 0x00000020u, 0x00000000u, 0x00020011u,
    0x00000001u, 0x0006000bu, 0x00000001u, 0x4c534c47u, 0x6474732eu, 0x3035342eu,
    0x00000000u, 0x0003000eu, 0x00000000u, 0x00000001u, 0x0006000fu, 0x00000005u,
    0x00000004u, 0x6e69616du, 0x00000000u, 0x0000000bu, 0x00060010u, 0x00000004u,
    0x00000011u, 0x00000040u, 0x00000001u, 0x00000001u, 0x00030003u, 0x00000002u,
    0x000001c2u, 0x00040005u, 0x00000004u, 0x6e69616du, 0x00000000u, 0x00030005u,
    0x00000008u, 0x00000069u, 0x00080005u, 0x0000000bu, 0x475f6c67u, 0x61626f6cu,
    0x766e496cu, 0x7461636fu, 0x496e6f69u, 0x00000044u, 0x00030005u, 0x00000011u,
    0x00667542u, 0x00050006u, 0x00000011u, 0x00000000u, 0x61746164u, 0x00000000u,
    0x00030005u, 0x00000013u, 0x00000000u, 0x00040047u, 0x0000000bu, 0x0000000bu,
    0x0000001cu, 0x00040047u, 0x00000010u, 0x00000006u, 0x00000004u, 0x00030047u,
    0x00000011u, 0x00000003u, 0x00050048u, 0x00000011u, 0x00000000u, 0x00000023u,
    0x00000000u, 0x00040047u, 0x00000013u, 0x00000021u, 0x00000000u, 0x00040047u,
    0x00000013u, 0x00000022u, 0x00000000u, 0x00040047u, 0x0000001fu, 0x0000000bu,
    0x00000019u, 0x00020013u, 0x00000002u, 0x00030021u, 0x00000003u, 0x00000002u,
    0x00040015u, 0x00000006u, 0x00000020u, 0x00000000u, 0x00040020u, 0x00000007u,
    0x00000007u, 0x00000006u, 0x00040017u, 0x00000009u, 0x00000006u, 0x00000003u,
    0x00040020u, 0x0000000au, 0x00000001u, 0x00000009u, 0x0004003bu, 0x0000000au,
    0x0000000bu, 0x00000001u, 0x0004002bu, 0x00000006u, 0x0000000cu, 0x00000000u,
    0x00040020u, 0x0000000du, 0x00000001u, 0x00000006u, 0x0003001du, 0x00000010u,
    0x00000006u, 0x0003001eu, 0x00000011u, 0x00000010u, 0x00040020u, 0x00000012u,
    0x00000002u, 0x00000011u, 0x0004003bu, 0x00000012u, 0x00000013u, 0x00000002u,
    0x00040015u, 0x00000014u, 0x00000020u, 0x00000001u, 0x0004002bu, 0x00000014u,
    0x00000015u, 0x00000000u, 0x00040020u, 0x00000018u, 0x00000002u, 0x00000006u,
    0x0004002bu, 0x00000006u, 0x0000001bu, 0x00000001u, 0x0004002bu, 0x00000006u,
    0x0000001eu, 0x00000040u, 0x0006002cu, 0x00000009u, 0x0000001fu, 0x0000001eu,
    0x0000001bu, 0x0000001bu, 0x00050036u, 0x00000002u, 0x00000004u, 0x00000000u,
    0x00000003u, 0x000200f8u, 0x00000005u, 0x0004003bu, 0x00000007u, 0x00000008u,
    0x00000007u, 0x00050041u, 0x0000000du, 0x0000000eu, 0x0000000bu, 0x0000000cu,
    0x0004003du, 0x00000006u, 0x0000000fu, 0x0000000eu, 0x0003003eu, 0x00000008u,
    0x0000000fu, 0x0004003du, 0x00000006u, 0x00000016u, 0x00000008u, 0x0004003du,
    0x00000006u, 0x00000017u, 0x00000008u, 0x00060041u, 0x00000018u, 0x00000019u,
    0x00000013u, 0x00000015u, 0x00000017u, 0x0004003du, 0x00000006u, 0x0000001au,
    0x00000019u, 0x00050080u, 0x00000006u, 0x0000001cu, 0x0000001au, 0x0000001bu,
    0x00060041u, 0x00000018u, 0x0000001du, 0x00000013u, 0x00000015u, 0x00000016u,
    0x0003003eu, 0x0000001du, 0x0000001cu, 0x000100fdu, 0x00010038u,
};

typedef struct {
    void *lib;
    PFN_vkGetInstanceProcAddr gipa;
    PFN_vkCreateInstance create_inst;
    PFN_vkDestroyInstance destroy_inst;
    PFN_vkEnumeratePhysicalDevices enum_phys;
    PFN_vkGetPhysicalDeviceProperties phys_props;
    PFN_vkGetPhysicalDeviceMemoryProperties mem_props;
    PFN_vkGetPhysicalDeviceQueueFamilyProperties qfam_props;
    PFN_vkCreateDevice create_dev;
    PFN_vkGetDeviceProcAddr gdpa;
    PFN_vkDestroyDevice destroy_dev;
    PFN_vkGetDeviceQueue get_queue;
    PFN_vkCreateCommandPool create_pool;
    PFN_vkDestroyCommandPool destroy_pool;
    PFN_vkAllocateCommandBuffers alloc_cmd;
    PFN_vkResetCommandBuffer reset_cmd;
    PFN_vkBeginCommandBuffer begin_cmd;
    PFN_vkEndCommandBuffer end_cmd;
    PFN_vkQueueSubmit queue_submit;
    PFN_vkCreateFence create_fence;
    PFN_vkDestroyFence destroy_fence;
    PFN_vkWaitForFences wait_fences;
    PFN_vkResetFences reset_fences;
    PFN_vkCreateBuffer create_buf;
    PFN_vkDestroyBuffer destroy_buf;
    PFN_vkGetBufferMemoryRequirements buf_reqs;
    PFN_vkAllocateMemory alloc_mem;
    PFN_vkFreeMemory free_mem;
    PFN_vkBindBufferMemory bind_buf;
    PFN_vkMapMemory map_mem;
    PFN_vkUnmapMemory unmap_mem;
    PFN_vkCmdCopyBuffer cmd_copy;
    PFN_vkCmdFillBuffer cmd_fill;
    PFN_vkCreateShaderModule create_shader;
    PFN_vkDestroyShaderModule destroy_shader;
    PFN_vkCreateDescriptorSetLayout create_dsl;
    PFN_vkDestroyDescriptorSetLayout destroy_dsl;
    PFN_vkCreatePipelineLayout create_pl;
    PFN_vkDestroyPipelineLayout destroy_pl;
    PFN_vkCreateComputePipelines create_cp;
    PFN_vkDestroyPipeline destroy_pipe;
    PFN_vkCreateDescriptorPool create_dp;
    PFN_vkDestroyDescriptorPool destroy_dp;
    PFN_vkAllocateDescriptorSets alloc_ds;
    PFN_vkUpdateDescriptorSets update_ds;
    PFN_vkCmdBindPipeline cmd_bind_pipe;
    PFN_vkCmdBindDescriptorSets cmd_bind_ds;
    PFN_vkCmdDispatch cmd_dispatch;

    VkInstance inst;
    VkPhysicalDevice phys;
    VkPhysicalDeviceProperties props;
    VkPhysicalDeviceMemoryProperties mprops;
    VkDevice dev;
    VkQueue queue;
    uint32_t qfam;
    VkCommandPool pool;
    VkCommandBuffer cmd;
    VkFence fence;
} VkCostCtx;

static uint32_t VkFindMemType(const VkPhysicalDeviceMemoryProperties *mp, uint32_t bits,
                              VkMemoryPropertyFlags req) {
    for (uint32_t i = 0u; i < mp->memoryTypeCount; ++i) {
        if (((bits & (1u << i)) != 0u) && ((mp->memoryTypes[i].propertyFlags & req) == req)) {
            return i;
        }
    }
    return UINT32_MAX;
}

static bool VkMakeBuffer(const VkCostCtx *vk, VkDeviceSize size, VkBufferUsageFlags usage,
                         VkMemoryPropertyFlags req_flags, VkMemoryPropertyFlags fallback_flags,
                         VkBuffer *out_buf, VkDeviceMemory *out_mem) {
    *out_buf = VK_NULL_HANDLE;
    *out_mem = VK_NULL_HANDLE;
    VkBufferCreateInfo bci;
    memset(&bci, 0, sizeof(bci));
    bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bci.size = size;
    bci.usage = usage;
    bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vk->create_buf(vk->dev, &bci, NULL, out_buf) != VK_SUCCESS) {
        return false;
    }
    VkMemoryRequirements mr;
    vk->buf_reqs(vk->dev, *out_buf, &mr);
    uint32_t mt = VkFindMemType(&vk->mprops, mr.memoryTypeBits, req_flags);
    if (mt == UINT32_MAX && fallback_flags != 0u) {
        mt = VkFindMemType(&vk->mprops, mr.memoryTypeBits, fallback_flags);
    }
    if (mt == UINT32_MAX) {
        vk->destroy_buf(vk->dev, *out_buf, NULL);
        *out_buf = VK_NULL_HANDLE;
        return false;
    }
    VkMemoryAllocateInfo mai;
    memset(&mai, 0, sizeof(mai));
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize = mr.size;
    mai.memoryTypeIndex = mt;
    if (vk->alloc_mem(vk->dev, &mai, NULL, out_mem) != VK_SUCCESS) {
        vk->destroy_buf(vk->dev, *out_buf, NULL);
        *out_buf = VK_NULL_HANDLE;
        return false;
    }
    if (vk->bind_buf(vk->dev, *out_buf, *out_mem, 0u) != VK_SUCCESS) {
        vk->free_mem(vk->dev, *out_mem, NULL);
        vk->destroy_buf(vk->dev, *out_buf, NULL);
        *out_buf = VK_NULL_HANDLE;
        *out_mem = VK_NULL_HANDLE;
        return false;
    }
    return true;
}

static bool VkSubmitAndWait(const VkCostCtx *vk) {
    (void)vk->reset_fences(vk->dev, 1u, &vk->fence);
    VkSubmitInfo si;
    memset(&si, 0, sizeof(si));
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.commandBufferCount = 1u;
    si.pCommandBuffers = &vk->cmd;
    if (vk->queue_submit(vk->queue, 1u, &si, vk->fence) != VK_SUCCESS) {
        return false;
    }
    return vk->wait_fences(vk->dev, 1u, &vk->fence, VK_TRUE, 5000000000ULL) == VK_SUCCESS;
}

static void VkClose(VkCostCtx *vk) {
    if (vk->dev != VK_NULL_HANDLE) {
        if (vk->fence != VK_NULL_HANDLE && vk->destroy_fence != NULL) {
            vk->destroy_fence(vk->dev, vk->fence, NULL);
        }
        if (vk->pool != VK_NULL_HANDLE && vk->destroy_pool != NULL) {
            vk->destroy_pool(vk->dev, vk->pool, NULL);
        }
        if (vk->destroy_dev != NULL) {
            vk->destroy_dev(vk->dev, NULL);
        }
    }
    if (vk->inst != VK_NULL_HANDLE && vk->destroy_inst != NULL) {
        vk->destroy_inst(vk->inst, NULL);
    }
    memset(vk, 0, sizeof(*vk));
}

static bool VkOpen(VkCostCtx *vk, char *why, size_t why_size) {
    memset(vk, 0, sizeof(*vk));
    /* Never dlclose libvulkan.so: ICD drivers may keep background compiler threads alive. */
    vk->lib = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL | RTLD_NODELETE);
    if (vk->lib == NULL) {
        snprintf(why, why_size, "libvulkan.so unavailable");
        return false;
    }
    vk->gipa = (PFN_vkGetInstanceProcAddr)dlsym(vk->lib, "vkGetInstanceProcAddr");
    if (vk->gipa == NULL) {
        snprintf(why, why_size, "vkGetInstanceProcAddr missing");
        VkClose(vk);
        return false;
    }
    vk->create_inst = (PFN_vkCreateInstance)vk->gipa(VK_NULL_HANDLE, "vkCreateInstance");
    if (vk->create_inst == NULL) {
        snprintf(why, why_size, "vkCreateInstance missing");
        VkClose(vk);
        return false;
    }
    VkApplicationInfo app;
    memset(&app, 0, sizeof(app));
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.pApplicationName = "amberlith-soccost";
    app.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo ici;
    memset(&ici, 0, sizeof(ici));
    ici.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    ici.pApplicationInfo = &app;
    if (vk->create_inst(&ici, NULL, &vk->inst) != VK_SUCCESS) {
        app.apiVersion = VK_API_VERSION_1_0;
        if (vk->create_inst(&ici, NULL, &vk->inst) != VK_SUCCESS) {
            snprintf(why, why_size, "vkCreateInstance failed");
            VkClose(vk);
            return false;
        }
    }

#define VK_INST_SYM(field, sym) vk->field = (PFN_##sym)vk->gipa(vk->inst, #sym)
    VK_INST_SYM(destroy_inst, vkDestroyInstance);
    VK_INST_SYM(enum_phys, vkEnumeratePhysicalDevices);
    VK_INST_SYM(phys_props, vkGetPhysicalDeviceProperties);
    VK_INST_SYM(mem_props, vkGetPhysicalDeviceMemoryProperties);
    VK_INST_SYM(qfam_props, vkGetPhysicalDeviceQueueFamilyProperties);
    VK_INST_SYM(create_dev, vkCreateDevice);
    VK_INST_SYM(gdpa, vkGetDeviceProcAddr);
#undef VK_INST_SYM

    if (vk->enum_phys == NULL || vk->phys_props == NULL || vk->mem_props == NULL ||
        vk->qfam_props == NULL || vk->create_dev == NULL || vk->gdpa == NULL) {
        snprintf(why, why_size, "Vulkan instance functions missing");
        VkClose(vk);
        return false;
    }
    uint32_t ndev = 0u;
    if (vk->enum_phys(vk->inst, &ndev, NULL) != VK_SUCCESS || ndev == 0u) {
        snprintf(why, why_size, "no Vulkan physical device");
        VkClose(vk);
        return false;
    }
    if (ndev > 8u) ndev = 8u;
    VkPhysicalDevice devs[8];
    if (vk->enum_phys(vk->inst, &ndev, devs) != VK_SUCCESS && ndev == 0u) {
        snprintf(why, why_size, "vkEnumeratePhysicalDevices failed");
        VkClose(vk);
        return false;
    }
    vk->phys = devs[0];
    vk->phys_props(vk->phys, &vk->props);
    vk->mem_props(vk->phys, &vk->mprops);

    uint32_t nqf = 0u;
    vk->qfam_props(vk->phys, &nqf, NULL);
    if (nqf == 0u) {
        snprintf(why, why_size, "no Vulkan queue families");
        VkClose(vk);
        return false;
    }
    if (nqf > 16u) nqf = 16u;
    VkQueueFamilyProperties qps[16];
    vk->qfam_props(vk->phys, &nqf, qps);
    vk->qfam = UINT32_MAX;
    for (uint32_t i = 0u; i < nqf; ++i) {
        if ((qps[i].queueFlags & (VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT)) ==
            (VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT)) {
            vk->qfam = i;
            break;
        }
    }
    if (vk->qfam == UINT32_MAX) {
        for (uint32_t i = 0u; i < nqf; ++i) {
            if ((qps[i].queueFlags & VK_QUEUE_COMPUTE_BIT) != 0u) {
                vk->qfam = i;
                break;
            }
        }
    }
    if (vk->qfam == UINT32_MAX) {
        snprintf(why, why_size, "no compute-capable Vulkan queue family");
        VkClose(vk);
        return false;
    }

    const float prio = 1.0f;
    VkDeviceQueueCreateInfo qci;
    memset(&qci, 0, sizeof(qci));
    qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    qci.queueFamilyIndex = vk->qfam;
    qci.queueCount = 1u;
    qci.pQueuePriorities = &prio;

    VkDeviceCreateInfo dci;
    memset(&dci, 0, sizeof(dci));
    dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    dci.queueCreateInfoCount = 1u;
    dci.pQueueCreateInfos = &qci;

    if (vk->create_dev(vk->phys, &dci, NULL, &vk->dev) != VK_SUCCESS) {
        snprintf(why, why_size, "vkCreateDevice failed");
        VkClose(vk);
        return false;
    }

#define VK_DEV_SYM(field, sym) vk->field = (PFN_##sym)vk->gdpa(vk->dev, #sym)
    VK_DEV_SYM(destroy_dev, vkDestroyDevice);
    VK_DEV_SYM(get_queue, vkGetDeviceQueue);
    VK_DEV_SYM(create_pool, vkCreateCommandPool);
    VK_DEV_SYM(destroy_pool, vkDestroyCommandPool);
    VK_DEV_SYM(alloc_cmd, vkAllocateCommandBuffers);
    VK_DEV_SYM(reset_cmd, vkResetCommandBuffer);
    VK_DEV_SYM(begin_cmd, vkBeginCommandBuffer);
    VK_DEV_SYM(end_cmd, vkEndCommandBuffer);
    VK_DEV_SYM(queue_submit, vkQueueSubmit);
    VK_DEV_SYM(create_fence, vkCreateFence);
    VK_DEV_SYM(destroy_fence, vkDestroyFence);
    VK_DEV_SYM(wait_fences, vkWaitForFences);
    VK_DEV_SYM(reset_fences, vkResetFences);
    VK_DEV_SYM(create_buf, vkCreateBuffer);
    VK_DEV_SYM(destroy_buf, vkDestroyBuffer);
    VK_DEV_SYM(buf_reqs, vkGetBufferMemoryRequirements);
    VK_DEV_SYM(alloc_mem, vkAllocateMemory);
    VK_DEV_SYM(free_mem, vkFreeMemory);
    VK_DEV_SYM(bind_buf, vkBindBufferMemory);
    VK_DEV_SYM(map_mem, vkMapMemory);
    VK_DEV_SYM(unmap_mem, vkUnmapMemory);
    VK_DEV_SYM(cmd_copy, vkCmdCopyBuffer);
    VK_DEV_SYM(cmd_fill, vkCmdFillBuffer);
    VK_DEV_SYM(create_shader, vkCreateShaderModule);
    VK_DEV_SYM(destroy_shader, vkDestroyShaderModule);
    VK_DEV_SYM(create_dsl, vkCreateDescriptorSetLayout);
    VK_DEV_SYM(destroy_dsl, vkDestroyDescriptorSetLayout);
    VK_DEV_SYM(create_pl, vkCreatePipelineLayout);
    VK_DEV_SYM(destroy_pl, vkDestroyPipelineLayout);
    VK_DEV_SYM(create_cp, vkCreateComputePipelines);
    VK_DEV_SYM(destroy_pipe, vkDestroyPipeline);
    VK_DEV_SYM(create_dp, vkCreateDescriptorPool);
    VK_DEV_SYM(destroy_dp, vkDestroyDescriptorPool);
    VK_DEV_SYM(alloc_ds, vkAllocateDescriptorSets);
    VK_DEV_SYM(update_ds, vkUpdateDescriptorSets);
    VK_DEV_SYM(cmd_bind_pipe, vkCmdBindPipeline);
    VK_DEV_SYM(cmd_bind_ds, vkCmdBindDescriptorSets);
    VK_DEV_SYM(cmd_dispatch, vkCmdDispatch);
#undef VK_DEV_SYM

    vk->get_queue(vk->dev, vk->qfam, 0u, &vk->queue);

    VkCommandPoolCreateInfo pci;
    memset(&pci, 0, sizeof(pci));
    pci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pci.queueFamilyIndex = vk->qfam;
    if (vk->create_pool(vk->dev, &pci, NULL, &vk->pool) != VK_SUCCESS) {
        snprintf(why, why_size, "vkCreateCommandPool failed");
        VkClose(vk);
        return false;
    }
    VkCommandBufferAllocateInfo cai;
    memset(&cai, 0, sizeof(cai));
    cai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cai.commandPool = vk->pool;
    cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cai.commandBufferCount = 1u;
    if (vk->alloc_cmd(vk->dev, &cai, &vk->cmd) != VK_SUCCESS) {
        snprintf(why, why_size, "vkAllocateCommandBuffers failed");
        VkClose(vk);
        return false;
    }
    VkFenceCreateInfo fci;
    memset(&fci, 0, sizeof(fci));
    fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    if (vk->create_fence(vk->dev, &fci, NULL, &vk->fence) != VK_SUCCESS) {
        snprintf(why, why_size, "vkCreateFence failed");
        VkClose(vk);
        return false;
    }
    return true;
}

static void ProbeGpuVulkan(void) {
    static const char *const NAME =
        "Vulkan null submit, host<->device upload/readback, GPU copy/fill & compute dispatch";
    if (!ReportStart(SOC_SUITE, NAME)) {
        return;
    }

    VkCostCtx vk;
    char why[128] = "";
    if (!VkOpen(&vk, why, sizeof(why))) {
        ReportSkip(SOC_SUITE, NAME, REPORT_REASON_UNAVAILABLE, why);
        return;
    }

    g_soc.has_vulkan = true;
    g_soc.profile.gpu_ok = true;
    snprintf(g_soc.gpu_name, sizeof(g_soc.gpu_name), "%s", vk.props.deviceName);
    SanitizeToken(g_soc.gpu_name);
    const char *gpu_model = vk.props.vendorID == 0x5143u
                                ? "adreno"
                                : (vk.props.vendorID == 0x13b5u ? "mali" : "vk-gpu");

    /* 1. Null command buffer submit + fence wait */
    VkCommandBufferBeginInfo cbi;
    memset(&cbi, 0, sizeof(cbi));
    cbi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    (void)vk.reset_cmd(vk.cmd, 0u);
    (void)vk.begin_cmd(vk.cmd, &cbi);
    (void)vk.end_cmd(vk.cmd);

    double null_ns[SOC_RUNS];
    bool ok = true;
    for (int i = -2; i < (int)SOC_RUNS; ++i) {
        const uint64_t t0 = NowNs();
        for (uint32_t k = 0u; k < 8u; ++k) {
            if (!VkSubmitAndWait(&vk)) {
                ok = false;
                break;
            }
        }
        const uint64_t t1 = NowNs();
        if (!ok) break;
        if (i >= 0) {
            null_ns[i] = (double)(t1 - t0) / 8.0;
        }
    }
    const double med_null = MedianN(null_ns, SOC_RUNS);
    const double max_null = MaxN(null_ns, SOC_RUNS);
    RecordMetric("gpu", "vk_null_submit_wait", "ns", 0u, null_ns, SOC_RUNS, med_null, 0.0, false,
                 0u, ok, NULL);
    AddProp(gpu_model, ":vk-submit-wait-ns", RoundPosU64(med_null));
    AddApiCall("vulkan", "vkQueueSubmit+wait", "sync", RoundPosU64(med_null), RoundPosU64(max_null));
    AddRate("(:gpu :submit)", RoundPosU64(med_null) * 1000000ULL);

    /* 2. Host<->Device upload, readback, GPU copy, GPU fill (64 KiB and 1 MiB) */
    const VkDeviceSize max_bytes = 1024u * 1024u;
    VkBuffer b_stage = VK_NULL_HANDLE, b_dev0 = VK_NULL_HANDLE, b_dev1 = VK_NULL_HANDLE;
    VkDeviceMemory m_stage = VK_NULL_HANDLE, m_dev0 = VK_NULL_HANDLE, m_dev1 = VK_NULL_HANDLE;
    const bool bufs_ok =
        VkMakeBuffer(&vk, max_bytes,
                     VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                     VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, 0u,
                     &b_stage, &m_stage) &&
        VkMakeBuffer(&vk, max_bytes,
                     VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                         VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                     VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                     VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                     &b_dev0, &m_dev0) &&
        VkMakeBuffer(&vk, max_bytes,
                     VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                     VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                     VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                     &b_dev1, &m_dev1);

    double up_64k_mbps = 0.0, up_1m_mbps = 0.0, rb_64k_mbps = 0.0, rb_1m_mbps = 0.0;
    double copy_1m_mbps = 0.0, fill_1m_mbps = 0.0;
    bool transfer_parity = false;

    if (bufs_ok) {
        void *mapped = NULL;
        if (vk.map_mem(vk.dev, m_stage, 0u, max_bytes, 0u, &mapped) == VK_SUCCESS && mapped != NULL) {
            uint8_t *host_src = (uint8_t *)malloc(max_bytes);
            if (host_src != NULL) {
                for (size_t i = 0u; i < max_bytes; ++i) {
                    host_src[i] = (uint8_t)((i * 73u + 19u) & 0xffu);
                }
                static const struct {
                    const char *tag;
                    VkDeviceSize sz;
                } SIZES[2] = { { "64k", 65536u }, { "1m", 1048576u } };

                transfer_parity = true;
                for (int si = 0; si < 2; ++si) {
                    const VkDeviceSize sz = SIZES[si].sz;
                    const uint32_t expect_hash = Fnv1aBytes(host_src, (size_t)sz);
                    double up_s[SOC_RUNS], rb_s[SOC_RUNS];

                    for (uint32_t r = 0u; r < SOC_RUNS; ++r) {
                        /* Upload: memcpy into staging + vkCmdCopyBuffer(stage -> dev0) + wait */
                        VkBufferCopy reg = { 0u, 0u, sz };
                        (void)vk.reset_cmd(vk.cmd, 0u);
                        (void)vk.begin_cmd(vk.cmd, &cbi);
                        vk.cmd_copy(vk.cmd, b_stage, b_dev0, 1u, &reg);
                        (void)vk.end_cmd(vk.cmd);

                        const uint64_t u0 = NowNs();
                        memcpy(mapped, host_src, (size_t)sz);
                        const bool uok = VkSubmitAndWait(&vk);
                        const uint64_t u1 = NowNs();
                        up_s[r] = (uok && u1 > u0) ? (double)sz / ((double)(u1 - u0) * 1e-3) : 0.0;

                        /* Readback: clear staging, vkCmdCopyBuffer(dev0 -> stage) + wait + hash */
                        memset(mapped, 0, (size_t)sz);
                        (void)vk.reset_cmd(vk.cmd, 0u);
                        (void)vk.begin_cmd(vk.cmd, &cbi);
                        vk.cmd_copy(vk.cmd, b_dev0, b_stage, 1u, &reg);
                        (void)vk.end_cmd(vk.cmd);

                        const uint64_t r0 = NowNs();
                        const bool rok = VkSubmitAndWait(&vk);
                        const uint32_t got_hash = Fnv1aBytes(mapped, (size_t)sz);
                        const uint64_t r1 = NowNs();
                        if (!rok || got_hash != expect_hash) {
                            transfer_parity = false;
                        }
                        rb_s[r] = (rok && r1 > r0) ? (double)sz / ((double)(r1 - r0) * 1e-3) : 0.0;
                    }
                    const double med_up = MedianN(up_s, SOC_RUNS);
                    const double med_rb = MedianN(rb_s, SOC_RUNS);
                    char mn[64];
                    snprintf(mn, sizeof(mn), "vk_upload_%s", SIZES[si].tag);
                    RecordMetric("gpu", mn, "mbps", (uint32_t)sz, up_s, SOC_RUNS, med_up, med_up,
                                 true, expect_hash, med_up > 0.0, NULL);
                    snprintf(mn, sizeof(mn), "vk_readback_%s", SIZES[si].tag);
                    RecordMetric("gpu", mn, "mbps", (uint32_t)sz, rb_s, SOC_RUNS, med_rb, med_rb,
                                 true, expect_hash, transfer_parity && med_rb > 0.0, NULL);
                    if (si == 0) {
                        up_64k_mbps = med_up;
                        rb_64k_mbps = med_rb;
                    } else {
                        up_1m_mbps = med_up;
                        rb_1m_mbps = med_rb;
                    }
                }

                /* GPU-local 1 MiB copy (batched 8x per submit to amortise fence latency) */
                double cp_s[SOC_RUNS], fl_s[SOC_RUNS];
                enum { GPU_BATCH = 8u };
                VkBufferCopy reg1m = { 0u, 0u, max_bytes };
                (void)vk.reset_cmd(vk.cmd, 0u);
                (void)vk.begin_cmd(vk.cmd, &cbi);
                for (uint32_t b = 0u; b < GPU_BATCH; ++b) {
                    vk.cmd_copy(vk.cmd, b_dev0, b_dev1, 1u, &reg1m);
                }
                (void)vk.end_cmd(vk.cmd);
                (void)VkSubmitAndWait(&vk); /* warmup */
                for (uint32_t r = 0u; r < SOC_RUNS; ++r) {
                    const uint64_t t0 = NowNs();
                    const bool cok = VkSubmitAndWait(&vk);
                    const uint64_t t1 = NowNs();
                    cp_s[r] = (cok && t1 > t0)
                                  ? ((double)max_bytes * (double)GPU_BATCH) / ((double)(t1 - t0) * 1e-3)
                                  : 0.0;
                }
                copy_1m_mbps = MedianN(cp_s, SOC_RUNS);
                RecordMetric("gpu", "vk_gpu_copy_1m", "mbps", (uint32_t)max_bytes, cp_s, SOC_RUNS,
                             copy_1m_mbps, copy_1m_mbps, false, 0u, copy_1m_mbps > 0.0, NULL);

                /* GPU-local 1 MiB fill (batched 8x per submit) */
                (void)vk.reset_cmd(vk.cmd, 0u);
                (void)vk.begin_cmd(vk.cmd, &cbi);
                for (uint32_t b = 0u; b < GPU_BATCH; ++b) {
                    vk.cmd_fill(vk.cmd, b_dev1, 0u, max_bytes, 0x55aa33ccu);
                }
                (void)vk.end_cmd(vk.cmd);
                (void)VkSubmitAndWait(&vk); /* warmup */
                for (uint32_t r = 0u; r < SOC_RUNS; ++r) {
                    const uint64_t t0 = NowNs();
                    const bool fok = VkSubmitAndWait(&vk);
                    const uint64_t t1 = NowNs();
                    fl_s[r] = (fok && t1 > t0)
                                  ? ((double)max_bytes * (double)GPU_BATCH) / ((double)(t1 - t0) * 1e-3)
                                  : 0.0;
                }
                fill_1m_mbps = MedianN(fl_s, SOC_RUNS);
                RecordMetric("gpu", "vk_gpu_fill_1m", "mbps", (uint32_t)max_bytes, fl_s, SOC_RUNS,
                             fill_1m_mbps, fill_1m_mbps, false, 0u, fill_1m_mbps > 0.0, NULL);

                free(host_src);
            }
            vk.unmap_mem(vk.dev, m_stage);
        }
    }

    /* 3. Minimal SPIR-V 1.0 compute dispatch round-trip latency + exact verification */
    double cs_ns[SOC_RUNS];
    memset(cs_ns, 0, sizeof(cs_ns));
    double med_cs = 0.0, max_cs = 0.0;
    bool cs_ok = false;

    VkBuffer b_cs = VK_NULL_HANDLE;
    VkDeviceMemory m_cs = VK_NULL_HANDLE;
    if (VkMakeBuffer(&vk, 256u, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                     VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, 0u,
                     &b_cs, &m_cs)) {
        VkShaderModule sm = VK_NULL_HANDLE;
        VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
        VkPipelineLayout pl = VK_NULL_HANDLE;
        VkPipeline pipe = VK_NULL_HANDLE;
        VkDescriptorPool dp = VK_NULL_HANDLE;
        VkDescriptorSet ds = VK_NULL_HANDLE;

        VkShaderModuleCreateInfo smci;
        memset(&smci, 0, sizeof(smci));
        smci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        smci.codeSize = sizeof(kComputeIncSpv);
        smci.pCode = kComputeIncSpv;

        VkDescriptorSetLayoutBinding bind;
        memset(&bind, 0, sizeof(bind));
        bind.binding = 0u;
        bind.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        bind.descriptorCount = 1u;
        bind.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;

        VkDescriptorSetLayoutCreateInfo dslci;
        memset(&dslci, 0, sizeof(dslci));
        dslci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        dslci.bindingCount = 1u;
        dslci.pBindings = &bind;

        if (vk.create_shader(vk.dev, &smci, NULL, &sm) == VK_SUCCESS &&
            vk.create_dsl(vk.dev, &dslci, NULL, &dsl) == VK_SUCCESS) {
            VkPipelineLayoutCreateInfo plci;
            memset(&plci, 0, sizeof(plci));
            plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
            plci.setLayoutCount = 1u;
            plci.pSetLayouts = &dsl;

            VkDescriptorPoolSize dps = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1u };
            VkDescriptorPoolCreateInfo dpci;
            memset(&dpci, 0, sizeof(dpci));
            dpci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
            dpci.maxSets = 1u;
            dpci.poolSizeCount = 1u;
            dpci.pPoolSizes = &dps;

            if (vk.create_pl(vk.dev, &plci, NULL, &pl) == VK_SUCCESS &&
                vk.create_dp(vk.dev, &dpci, NULL, &dp) == VK_SUCCESS) {
                VkComputePipelineCreateInfo cpci;
                memset(&cpci, 0, sizeof(cpci));
                cpci.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
                cpci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
                cpci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
                cpci.stage.module = sm;
                cpci.stage.pName = "main";
                cpci.layout = pl;

                VkDescriptorSetAllocateInfo dsai;
                memset(&dsai, 0, sizeof(dsai));
                dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
                dsai.descriptorPool = dp;
                dsai.descriptorSetCount = 1u;
                dsai.pSetLayouts = &dsl;

                if (vk.create_cp(vk.dev, VK_NULL_HANDLE, 1u, &cpci, NULL, &pipe) == VK_SUCCESS &&
                    vk.alloc_ds(vk.dev, &dsai, &ds) == VK_SUCCESS) {
                    VkDescriptorBufferInfo dbi = { b_cs, 0u, 256u };
                    VkWriteDescriptorSet wds;
                    memset(&wds, 0, sizeof(wds));
                    wds.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                    wds.dstSet = ds;
                    wds.dstBinding = 0u;
                    wds.descriptorCount = 1u;
                    wds.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
                    wds.pBufferInfo = &dbi;
                    vk.update_ds(vk.dev, 1u, &wds, 0u, NULL);

                    void *cptr = NULL;
                    if (vk.map_mem(vk.dev, m_cs, 0u, 256u, 0u, &cptr) == VK_SUCCESS && cptr != NULL) {
                        uint32_t *u = (uint32_t *)cptr;
                        for (uint32_t i = 0u; i < 64u; ++i) u[i] = 100u + i;

                        (void)vk.reset_cmd(vk.cmd, 0u);
                        (void)vk.begin_cmd(vk.cmd, &cbi);
                        vk.cmd_bind_pipe(vk.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
                        vk.cmd_bind_ds(vk.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0u, 1u, &ds, 0u, NULL);
                        vk.cmd_dispatch(vk.cmd, 1u, 1u, 1u);
                        (void)vk.end_cmd(vk.cmd);

                        cs_ok = true;
                        uint32_t dispatches = 0u;
                        for (int r = -1; r < (int)SOC_RUNS; ++r) {
                            const uint64_t t0 = NowNs();
                            if (!VkSubmitAndWait(&vk)) {
                                cs_ok = false;
                                break;
                            }
                            const uint64_t t1 = NowNs();
                            ++dispatches;
                            if (r >= 0) {
                                cs_ns[r] = (double)(t1 - t0);
                            }
                        }
                        if (cs_ok) {
                            for (uint32_t i = 0u; i < 64u; ++i) {
                                if (u[i] != 100u + i + dispatches) {
                                    cs_ok = false;
                                    break;
                                }
                            }
                        }
                        vk.unmap_mem(vk.dev, m_cs);
                    }
                }
            }
        }
        if (pipe != VK_NULL_HANDLE) vk.destroy_pipe(vk.dev, pipe, NULL);
        if (dp != VK_NULL_HANDLE) vk.destroy_dp(vk.dev, dp, NULL);
        if (pl != VK_NULL_HANDLE) vk.destroy_pl(vk.dev, pl, NULL);
        if (dsl != VK_NULL_HANDLE) vk.destroy_dsl(vk.dev, dsl, NULL);
        if (sm != VK_NULL_HANDLE) vk.destroy_shader(vk.dev, sm, NULL);
        vk.free_mem(vk.dev, m_cs, NULL);
        vk.destroy_buf(vk.dev, b_cs, NULL);
    }

    if (cs_ok) {
        med_cs = MedianN(cs_ns, SOC_RUNS);
        max_cs = MaxN(cs_ns, SOC_RUNS);
        RecordMetric("gpu", "vk_compute_dispatch_rt", "ns", 256u, cs_ns, SOC_RUNS, med_cs, 0.0,
                     false, 0u, true, NULL);
        AddProp(gpu_model, ":vk-compute-dispatch-ns", RoundPosU64(med_cs));
        AddApiCall("vulkan", "vkCmdDispatch+wait", "work", RoundPosU64(med_cs), RoundPosU64(max_cs));
        AddRate("(:gpu :compute-dispatch)", RoundPosU64(med_cs) * 1000000ULL);
    }

    if (b_dev1 != VK_NULL_HANDLE) { vk.free_mem(vk.dev, m_dev1, NULL); vk.destroy_buf(vk.dev, b_dev1, NULL); }
    if (b_dev0 != VK_NULL_HANDLE) { vk.free_mem(vk.dev, m_dev0, NULL); vk.destroy_buf(vk.dev, b_dev0, NULL); }
    if (b_stage != VK_NULL_HANDLE) { vk.free_mem(vk.dev, m_stage, NULL); vk.destroy_buf(vk.dev, b_stage, NULL); }

    AddProp(gpu_model, ":vk-upload-64k-mbps", RoundPosU64(up_64k_mbps));
    AddProp(gpu_model, ":vk-upload-1m-mbps", RoundPosU64(up_1m_mbps));
    AddProp(gpu_model, ":vk-readback-64k-mbps", RoundPosU64(rb_64k_mbps));
    AddProp(gpu_model, ":vk-readback-1m-mbps", RoundPosU64(rb_1m_mbps));
    AddProp(gpu_model, ":vk-copy-1m-mbps", RoundPosU64(copy_1m_mbps));
    AddProp(gpu_model, ":vk-fill-1m-mbps", RoundPosU64(fill_1m_mbps));
    AddRate("(:cpu :upload :gpu)", CostMbpsToFsPerByte(up_1m_mbps));
    AddRate("(:gpu :readback :cpu)", CostMbpsToFsPerByte(rb_1m_mbps));
    AddRate("(:gpu :copy :vram)", CostMbpsToFsPerByte(copy_1m_mbps));
    AddRate("(:gpu :fill :vram)", CostMbpsToFsPerByte(fill_1m_mbps));

    VkClose(&vk);

    char detail[256];
    snprintf(detail, sizeof(detail),
             "%s: null=%.1f us, cs=%.1f us (%s), up1M=%.0f, rb1M=%.0f, copy1M=%.0f, fill1M=%.0f MB/s",
             g_soc.gpu_name, med_null / 1000.0, med_cs / 1000.0, cs_ok ? "ok" : "skip", up_1m_mbps,
             rb_1m_mbps, copy_1m_mbps, fill_1m_mbps);
    ReportCaseTimeFrom(SOC_SUITE, NAME, CHECK_EXACT, REPORT_FROM_SPEC, ok && transfer_parity, detail,
                       NsToUs(med_null));
}

/* ---- Subsystem 3: NPU / DSP (Hexagon FastRPC + Android NNAPI) ---- */

struct soc_fastrpc_cap {
    uint32_t domain;
    uint32_t attribute_id;
    uint32_t capability;
};
#define SOC_FASTRPC_IOCTL_GET_DSP_INFO _IOWR('R', 13, struct soc_fastrpc_cap)
#define SOC_ADSPRPC_IOCTL_GETINFO _IOWR('R', 8, uint32_t)

static void ProbeDspFastrpc(void) {
    static const char *const NAME = "Hexagon DSP/NPU FastRPC device & library discovery";
    if (!ReportStart(SOC_SUITE, NAME)) {
        return;
    }

    static const char *const NODES[] = {
        "/dev/fastrpc-cdsp",
        "/dev/fastrpc-adsp",
        "/dev/adsprpc-smd",
    };
    const char *found_node = NULL;
    int open_fd = -1;
    const char *open_mode = "none";
    int last_err = 0;

    for (size_t i = 0u; i < sizeof(NODES) / sizeof(NODES[0]); ++i) {
        /* Call open() directly: SELinux may deny stat() (getattr) while permitting open(). */
        int fd = open(NODES[i], O_RDWR);
        if (fd >= 0) {
            found_node = NODES[i];
            open_fd = fd;
            open_mode = "rw";
            break;
        }
        if (errno != ENOENT) {
            if (found_node == NULL) {
                found_node = NODES[i];
            }
            last_err = errno;
        }
        fd = open(NODES[i], O_RDONLY);
        if (fd >= 0) {
            found_node = NODES[i];
            open_fd = fd;
            open_mode = "ro";
            break;
        }
        if (errno != ENOENT) {
            if (found_node == NULL) {
                found_node = NODES[i];
            }
            last_err = errno;
        }
    }

    /* Try dynamic dlopen of Qualcomm FastRPC userspace libraries (never hard-linked!) */
    static const char *const LIBS[] = {
        "libcdsprpc.so",
        "/vendor/lib64/libcdsprpc.so",
        "libadsprpc.so",
        "/vendor/lib64/libadsprpc.so",
    };
    const char *loaded_lib = "none";
    bool has_open64 = false;
    bool has_rpcmem = false;
    for (size_t i = 0u; i < sizeof(LIBS) / sizeof(LIBS[0]); ++i) {
        /* Keep RTLD_NODELETE: vendor RPC/NNAPI/AAudio libraries may retain background threads. */
        void *h = dlopen(LIBS[i], RTLD_NOW | RTLD_LOCAL | RTLD_NODELETE);
        if (h != NULL) {
            loaded_lib = LIBS[i];
            has_open64 = dlsym(h, "remote_handle64_open") != NULL ||
                         dlsym(h, "remote_handle_open") != NULL;
            has_rpcmem = dlsym(h, "rpcmem_alloc") != NULL;
            break;
        }
    }

    double info_samples[SOC_RUNS];
    memset(info_samples, 0, sizeof(info_samples));
    bool ioctl_ok = false;
    uint32_t dsp_cap = 0u;
    int ioctl_err = 0;

    if (open_fd >= 0) {
        /* Try mainline FASTRPC_IOCTL_GET_DSP_INFO first, then downstream ADSPRPC_IOCTL_GETINFO */
        struct soc_fastrpc_cap cap;
        memset(&cap, 0, sizeof(cap));
        cap.domain = 3u; /* CDSP domain */
        cap.attribute_id = 0u;
        if (ioctl(open_fd, SOC_FASTRPC_IOCTL_GET_DSP_INFO, &cap) == 0) {
            ioctl_ok = true;
            dsp_cap = cap.capability;
            for (uint32_t r = 0u; r < SOC_RUNS; ++r) {
                const uint64_t t0 = NowNs();
                (void)ioctl(open_fd, SOC_FASTRPC_IOCTL_GET_DSP_INFO, &cap);
                const uint64_t t1 = NowNs();
                info_samples[r] = (double)(t1 - t0);
            }
        } else {
            ioctl_err = errno;
            uint32_t info_arg = 0u;
            if (ioctl(open_fd, SOC_ADSPRPC_IOCTL_GETINFO, &info_arg) == 0) {
                ioctl_ok = true;
                dsp_cap = info_arg;
                for (uint32_t r = 0u; r < SOC_RUNS; ++r) {
                    const uint64_t t0 = NowNs();
                    (void)ioctl(open_fd, SOC_ADSPRPC_IOCTL_GETINFO, &info_arg);
                    const uint64_t t1 = NowNs();
                    info_samples[r] = (double)(t1 - t0);
                }
            } else {
                ioctl_err = errno;
            }
        }
        close(open_fd);
    }

    ReportNote("soccost.fastrpc: node=%s; open=%s; open_errno=%d; lib=%s; remote_handle=%d; "
               "rpcmem=%d; ioctl_ok=%d; ioctl_errno=%d; cap=0x%x",
               found_node != NULL ? found_node : "absent", open_mode, last_err, loaded_lib,
               has_open64 ? 1 : 0, has_rpcmem ? 1 : 0, ioctl_ok ? 1 : 0, ioctl_err,
               (unsigned)dsp_cap);

    if (ioctl_ok) {
        g_soc.has_fastrpc = true;
        const double med = MedianN(info_samples, SOC_RUNS);
        const double p99 = MaxN(info_samples, SOC_RUNS);
        RecordMetric("npu_dsp", "fastrpc_get_dsp_info", "ns", 0u, info_samples, SOC_RUNS, med, 0.0,
                     false, 0u, true, "apicall:fastrpc:FASTRPC_IOCTL_GET_DSP_INFO:cpu");
        AddApiCall("fastrpc", "FASTRPC_IOCTL_GET_DSP_INFO", "sync", RoundPosU64(med),
                   RoundPosU64(p99));
        AddProp("hexagon-cdsp", ":fastrpc-info-ns", RoundPosU64(med));
        char detail[192];
        snprintf(detail, sizeof(detail), "%s (%s) ioctl=%.1f us, lib=%s, cap=0x%x", found_node,
                 open_mode, med / 1000.0, loaded_lib, (unsigned)dsp_cap);
        ReportCaseTimeFrom(SOC_SUITE, NAME, CHECK_EXACT, REPORT_FROM_SPEC, true, detail, NsToUs(med));
        return;
    }

    char skip_msg[192];
    if (found_node == NULL) {
        snprintf(skip_msg, sizeof(skip_msg), "no /dev/fastrpc-* or /dev/adsprpc-smd node (lib=%s)",
                 loaded_lib);
    } else {
        snprintf(skip_msg, sizeof(skip_msg),
                 "%s open=%s (errno=%d), ioctl restricted (errno=%d), lib=%s", found_node,
                 open_mode, last_err, ioctl_err, loaded_lib);
    }
    ReportSkip(SOC_SUITE, NAME, REPORT_REASON_UNAVAILABLE, skip_msg);
}

/* Dynamic NNAPI C ABI definitions (no build-time link to libneuralnetworks.so) */
typedef struct ANeuralNetworksDevice ANeuralNetworksDevice;
typedef struct ANeuralNetworksModel ANeuralNetworksModel;
typedef struct ANeuralNetworksCompilation ANeuralNetworksCompilation;
typedef struct ANeuralNetworksExecution ANeuralNetworksExecution;

typedef struct {
    int32_t type;
    uint32_t dimensionCount;
    const uint32_t *dimensions;
    float scale;
    int32_t zeroPoint;
} SocNnOperandType;

enum {
    SOC_NN_NO_ERROR = 0,
    SOC_NN_INT32 = 1,
    SOC_NN_TENSOR_FLOAT32 = 3,
    SOC_NN_OP_ADD = 0,
    SOC_NN_OP_FULLY_CONNECTED = 9,
    SOC_NN_FUSED_NONE = 0,
    SOC_NN_DEV_OTHER = 1,
    SOC_NN_DEV_CPU = 2,
    SOC_NN_DEV_GPU = 3,
    SOC_NN_DEV_ACCEL = 4,
};

typedef struct {
    void *lib;
    int (*get_dev_count)(uint32_t *);
    int (*get_dev)(uint32_t, ANeuralNetworksDevice **);
    int (*dev_name)(const ANeuralNetworksDevice *, const char **);
    int (*dev_type)(const ANeuralNetworksDevice *, int32_t *);
    int (*dev_feat)(const ANeuralNetworksDevice *, int64_t *);
    int (*model_create)(ANeuralNetworksModel **);
    void (*model_free)(ANeuralNetworksModel *);
    int (*model_add_opnd)(ANeuralNetworksModel *, const SocNnOperandType *);
    int (*model_set_val)(ANeuralNetworksModel *, int32_t, const void *, size_t);
    int (*model_add_op)(ANeuralNetworksModel *, int32_t, uint32_t, const uint32_t *, uint32_t,
                        const uint32_t *);
    int (*model_io)(ANeuralNetworksModel *, uint32_t, const uint32_t *, uint32_t, const uint32_t *);
    int (*model_finish)(ANeuralNetworksModel *);
    int (*comp_create_for)(ANeuralNetworksModel *, const ANeuralNetworksDevice *const *, uint32_t,
                           ANeuralNetworksCompilation **);
    int (*comp_finish)(ANeuralNetworksCompilation *);
    void (*comp_free)(ANeuralNetworksCompilation *);
    int (*exec_create)(ANeuralNetworksCompilation *, ANeuralNetworksExecution **);
    int (*exec_set_in)(ANeuralNetworksExecution *, int32_t, const SocNnOperandType *, const void *,
                       size_t);
    int (*exec_set_out)(ANeuralNetworksExecution *, int32_t, const SocNnOperandType *, void *,
                        size_t);
    int (*exec_compute)(ANeuralNetworksExecution *);
    void (*exec_free)(ANeuralNetworksExecution *);
} NnApi;

static const char *NnDevTypeWord(int32_t t) {
    switch (t) {
    case SOC_NN_DEV_CPU: return "cpu";
    case SOC_NN_DEV_GPU: return "gpu";
    case SOC_NN_DEV_ACCEL: return "accelerator";
    default: return "other";
    }
}

static bool BenchNnapiAdd(const NnApi *nn, const ANeuralNetworksDevice *dev,
                          double out_samples[SOC_RUNS], int *out_rc) {
    enum { N = 16384u };
    float *a = (float *)malloc(N * sizeof(float));
    float *b = (float *)malloc(N * sizeof(float));
    float *c = (float *)malloc(N * sizeof(float));
    if (a == NULL || b == NULL || c == NULL) {
        free(a); free(b); free(c);
        *out_rc = -1;
        return false;
    }
    for (uint32_t i = 0u; i < N; ++i) {
        a[i] = (float)(i & 255u) * 0.25f;
        b[i] = 1.5f;
        c[i] = 0.0f;
    }

    ANeuralNetworksModel *model = NULL;
    ANeuralNetworksCompilation *comp = NULL;
    bool ok = false;
    int rc = nn->model_create(&model);
    if (rc == SOC_NN_NO_ERROR) {
        const uint32_t dims[1] = { N };
        const SocNnOperandType t_vec = { SOC_NN_TENSOR_FLOAT32, 1u, dims, 0.0f, 0 };
        const SocNnOperandType t_i32 = { SOC_NN_INT32, 0u, NULL, 0.0f, 0 };
        const int32_t act = SOC_NN_FUSED_NONE;
        const uint32_t in_ops[3] = { 0u, 1u, 2u };
        const uint32_t out_ops[1] = { 3u };
        const uint32_t m_in[2] = { 0u, 1u };
        const uint32_t m_out[1] = { 3u };

        if ((rc = nn->model_add_opnd(model, &t_vec)) == 0 &&
            (rc = nn->model_add_opnd(model, &t_vec)) == 0 &&
            (rc = nn->model_add_opnd(model, &t_i32)) == 0 &&
            (rc = nn->model_add_opnd(model, &t_vec)) == 0 &&
            (rc = nn->model_set_val(model, 2, &act, sizeof(act))) == 0 &&
            (rc = nn->model_add_op(model, SOC_NN_OP_ADD, 3u, in_ops, 1u, out_ops)) == 0 &&
            (rc = nn->model_io(model, 2u, m_in, 1u, m_out)) == 0 &&
            (rc = nn->model_finish(model)) == 0 &&
            (rc = nn->comp_create_for(model, &dev, 1u, &comp)) == 0 &&
            (rc = nn->comp_finish(comp)) == 0) {
            ok = true;
            for (int r = -1; r < (int)SOC_RUNS; ++r) {
                ANeuralNetworksExecution *ex = NULL;
                if ((rc = nn->exec_create(comp, &ex)) != 0) {
                    ok = false;
                    break;
                }
                const uint64_t t0 = NowNs();
                rc = nn->exec_set_in(ex, 0, NULL, a, N * sizeof(float));
                if (rc == 0) rc = nn->exec_set_in(ex, 1, NULL, b, N * sizeof(float));
                if (rc == 0) rc = nn->exec_set_out(ex, 0, NULL, c, N * sizeof(float));
                if (rc == 0) rc = nn->exec_compute(ex);
                const uint64_t t1 = NowNs();
                nn->exec_free(ex);
                if (rc != 0) {
                    ok = false;
                    break;
                }
                if (r >= 0) {
                    out_samples[r] = (double)(t1 - t0);
                }
            }
            if (ok) {
                for (uint32_t i = 0u; i < N; i += 257u) {
                    const float expect = a[i] + b[i];
                    if (fabsf(c[i] - expect) > 1e-3f) {
                        ok = false;
                        break;
                    }
                }
            }
        }
    }
    if (comp != NULL) nn->comp_free(comp);
    if (model != NULL) nn->model_free(model);
    free(a); free(b); free(c);
    *out_rc = rc;
    return ok;
}

static bool BenchNnapiGemm(const NnApi *nn, const ANeuralNetworksDevice *dev,
                           double out_samples[SOC_RUNS], int *out_rc) {
    /* 64x64 float32 fully-connected GEMM (batch=64, in=64, out=64 -> 524,288 FLOPs) */
    enum { M = 64u, K = 64u, N = 64u };
    float *in_x = (float *)malloc(M * K * sizeof(float));
    float *w = (float *)malloc(N * K * sizeof(float));
    float *bias = (float *)malloc(N * sizeof(float));
    float *out_y = (float *)malloc(M * N * sizeof(float));
    if (in_x == NULL || w == NULL || bias == NULL || out_y == NULL) {
        free(in_x); free(w); free(bias); free(out_y);
        *out_rc = -1;
        return false;
    }
    for (uint32_t i = 0u; i < M * K; ++i) in_x[i] = 0.5f;
    for (uint32_t i = 0u; i < N * K; ++i) w[i] = 0.25f;
    for (uint32_t i = 0u; i < N; ++i) bias[i] = 1.0f;
    memset(out_y, 0, M * N * sizeof(float));

    ANeuralNetworksModel *model = NULL;
    ANeuralNetworksCompilation *comp = NULL;
    bool ok = false;
    int rc = nn->model_create(&model);
    if (rc == SOC_NN_NO_ERROR) {
        const uint32_t d_in[2] = { M, K };
        const uint32_t d_w[2] = { N, K };
        const uint32_t d_b[1] = { N };
        const uint32_t d_out[2] = { M, N };
        const SocNnOperandType t_in = { SOC_NN_TENSOR_FLOAT32, 2u, d_in, 0.0f, 0 };
        const SocNnOperandType t_w = { SOC_NN_TENSOR_FLOAT32, 2u, d_w, 0.0f, 0 };
        const SocNnOperandType t_b = { SOC_NN_TENSOR_FLOAT32, 1u, d_b, 0.0f, 0 };
        const SocNnOperandType t_i32 = { SOC_NN_INT32, 0u, NULL, 0.0f, 0 };
        const SocNnOperandType t_out = { SOC_NN_TENSOR_FLOAT32, 2u, d_out, 0.0f, 0 };
        const int32_t act = SOC_NN_FUSED_NONE;
        const uint32_t in_ops[4] = { 0u, 1u, 2u, 3u };
        const uint32_t out_ops[1] = { 4u };
        const uint32_t m_in[1] = { 0u };
        const uint32_t m_out[1] = { 4u };

        if ((rc = nn->model_add_opnd(model, &t_in)) == 0 &&
            (rc = nn->model_add_opnd(model, &t_w)) == 0 &&
            (rc = nn->model_add_opnd(model, &t_b)) == 0 &&
            (rc = nn->model_add_opnd(model, &t_i32)) == 0 &&
            (rc = nn->model_add_opnd(model, &t_out)) == 0 &&
            (rc = nn->model_set_val(model, 1, w, N * K * sizeof(float))) == 0 &&
            (rc = nn->model_set_val(model, 2, bias, N * sizeof(float))) == 0 &&
            (rc = nn->model_set_val(model, 3, &act, sizeof(act))) == 0 &&
            (rc = nn->model_add_op(model, SOC_NN_OP_FULLY_CONNECTED, 4u, in_ops, 1u, out_ops)) == 0 &&
            (rc = nn->model_io(model, 1u, m_in, 1u, m_out)) == 0 &&
            (rc = nn->model_finish(model)) == 0 &&
            (rc = nn->comp_create_for(model, &dev, 1u, &comp)) == 0 &&
            (rc = nn->comp_finish(comp)) == 0) {
            ok = true;
            for (int r = -1; r < (int)SOC_RUNS; ++r) {
                ANeuralNetworksExecution *ex = NULL;
                if ((rc = nn->exec_create(comp, &ex)) != 0) {
                    ok = false;
                    break;
                }
                const uint64_t t0 = NowNs();
                rc = nn->exec_set_in(ex, 0, NULL, in_x, M * K * sizeof(float));
                if (rc == 0) rc = nn->exec_set_out(ex, 0, NULL, out_y, M * N * sizeof(float));
                if (rc == 0) rc = nn->exec_compute(ex);
                const uint64_t t1 = NowNs();
                nn->exec_free(ex);
                if (rc != 0) {
                    ok = false;
                    break;
                }
                if (r >= 0) {
                    out_samples[r] = (double)(t1 - t0);
                }
            }
            /* Expected value: 64 * (0.5 * 0.25) + 1.0 = 9.0 */
            if (ok && fabsf(out_y[0] - 9.0f) > 0.1f) {
                ok = false;
            }
        }
    }
    if (comp != NULL) nn->comp_free(comp);
    if (model != NULL) nn->model_free(model);
    free(in_x); free(w); free(bias); free(out_y);
    *out_rc = rc;
    return ok;
}

static void ProbeNpuNnapi(void) {
    static const char *const NAME = "NNAPI accelerator discovery & vector/GEMM dispatch latency";
    if (!ReportStart(SOC_SUITE, NAME)) {
        return;
    }

    NnApi nn;
    memset(&nn, 0, sizeof(nn));
    /* Never dlclose libneuralnetworks.so: its internal CPU/binder thread pool outlives execution. */
    nn.lib = dlopen("libneuralnetworks.so", RTLD_NOW | RTLD_LOCAL | RTLD_NODELETE);
    if (nn.lib == NULL) {
        ReportSkip(SOC_SUITE, NAME, REPORT_REASON_UNAVAILABLE, "libneuralnetworks.so unavailable");
        return;
    }

#define NN_SYM(field, sym) *(void **)(&nn.field) = dlsym(nn.lib, #sym)
    NN_SYM(get_dev_count, ANeuralNetworks_getDeviceCount);
    NN_SYM(get_dev, ANeuralNetworks_getDevice);
    NN_SYM(dev_name, ANeuralNetworksDevice_getName);
    NN_SYM(dev_type, ANeuralNetworksDevice_getType);
    NN_SYM(dev_feat, ANeuralNetworksDevice_getFeatureLevel);
    NN_SYM(model_create, ANeuralNetworksModel_create);
    NN_SYM(model_free, ANeuralNetworksModel_free);
    NN_SYM(model_add_opnd, ANeuralNetworksModel_addOperand);
    NN_SYM(model_set_val, ANeuralNetworksModel_setOperandValue);
    NN_SYM(model_add_op, ANeuralNetworksModel_addOperation);
    NN_SYM(model_io, ANeuralNetworksModel_identifyInputsAndOutputs);
    NN_SYM(model_finish, ANeuralNetworksModel_finish);
    NN_SYM(comp_create_for, ANeuralNetworksCompilation_createForDevices);
    NN_SYM(comp_finish, ANeuralNetworksCompilation_finish);
    NN_SYM(comp_free, ANeuralNetworksCompilation_free);
    NN_SYM(exec_create, ANeuralNetworksExecution_create);
    NN_SYM(exec_set_in, ANeuralNetworksExecution_setInput);
    NN_SYM(exec_set_out, ANeuralNetworksExecution_setOutput);
    NN_SYM(exec_compute, ANeuralNetworksExecution_compute);
    NN_SYM(exec_free, ANeuralNetworksExecution_free);
#undef NN_SYM

    if (nn.get_dev_count == NULL || nn.get_dev == NULL || nn.dev_name == NULL ||
        nn.dev_type == NULL || nn.comp_create_for == NULL) {
        ReportSkip(SOC_SUITE, NAME, REPORT_REASON_UNAVAILABLE, "NNAPI 1.2+ symbols unavailable");
        return;
    }

    uint32_t dev_count = 0u;
    if (nn.get_dev_count(&dev_count) != SOC_NN_NO_ERROR || dev_count == 0u) {
        ReportSkip(SOC_SUITE, NAME, REPORT_REASON_UNAVAILABLE, "no NNAPI devices reported");
        return;
    }

    g_soc.has_nnapi = true;
    uint32_t accel_count = 0u;
    uint32_t gpu_count = 0u;
    char dev_summary[512];
    int at = 0;
    bool any_bench = false;

    for (uint32_t i = 0u; i < dev_count && i < 16u; ++i) {
        ANeuralNetworksDevice *dev = NULL;
        if (nn.get_dev(i, &dev) != 0 || dev == NULL) {
            continue;
        }
        const char *dname = "unknown";
        int32_t dtype = SOC_NN_DEV_OTHER;
        int64_t feat = 0;
        (void)nn.dev_name(dev, &dname);
        (void)nn.dev_type(dev, &dtype);
        if (nn.dev_feat != NULL) {
            (void)nn.dev_feat(dev, &feat);
        }
        if (dtype == SOC_NN_DEV_ACCEL) ++accel_count;
        if (dtype == SOC_NN_DEV_GPU) ++gpu_count;

        char clean_name[64];
        snprintf(clean_name, sizeof(clean_name), "%s", dname != NULL ? dname : "unknown");
        SanitizeToken(clean_name);
        at += snprintf(dev_summary + at, sizeof(dev_summary) - (size_t)at, "%s%s(%s,fl=%" PRId64 ")",
                       at > 0 ? ", " : "", clean_name, NnDevTypeWord(dtype), feat);

        /* Benchmark every non-CPU accelerator (DSP/HTP/NPU and GPU), plus CPU reference if alone */
        if (dtype == SOC_NN_DEV_CPU && dev_count > 1u) {
            continue;
        }
        char tag[24];
        CostExportSlug(tag, sizeof(tag),
                       dtype == SOC_NN_DEV_ACCEL ? "accel" : (dtype == SOC_NN_DEV_GPU ? "gpu" : "cpu"));

        double add_s[SOC_RUNS], gemm_s[SOC_RUNS];
        int add_rc = 0, gemm_rc = 0;
        if (BenchNnapiAdd(&nn, dev, add_s, &add_rc)) {
            const double med = MedianN(add_s, SOC_RUNS);
            const double p99 = MaxN(add_s, SOC_RUNS);
            char mname[64];
            snprintf(mname, sizeof(mname), "nnapi_%s_%u_add_64k", tag, (unsigned)i);
            RecordMetric("npu_dsp", mname, "ns", 65536u, add_s, SOC_RUNS, med,
                         med > 0.0 ? 65536.0 / (med * 1e-3) : 0.0, false, 0u, true, NULL);
            if (dtype == SOC_NN_DEV_ACCEL) {
                AddProp("hexagon-cdsp", ":nnapi-add-ns", RoundPosU64(med));
                AddApiCall("nnapi", "ANeuralNetworksExecution_compute_add", "work", RoundPosU64(med),
                           RoundPosU64(p99));
            }
            any_bench = true;
        }
        if (BenchNnapiGemm(&nn, dev, gemm_s, &gemm_rc)) {
            const double med = MedianN(gemm_s, SOC_RUNS);
            const double p99 = MaxN(gemm_s, SOC_RUNS);
            char mname[64];
            snprintf(mname, sizeof(mname), "nnapi_%s_%u_gemm_64x64", tag, (unsigned)i);
            RecordMetric("npu_dsp", mname, "ns", 16384u, gemm_s, SOC_RUNS, med, 0.0, false, 0u,
                         true, NULL);
            if (dtype == SOC_NN_DEV_ACCEL) {
                AddProp("hexagon-cdsp", ":nnapi-gemm-ns", RoundPosU64(med));
                AddApiCall("nnapi", "ANeuralNetworksExecution_compute_gemm", "work", RoundPosU64(med),
                           RoundPosU64(p99));
            }
            any_bench = true;
        }
    }

    ReportNote("soccost.nnapi: count=%u; accelerators=%u; gpus=%u; devices=[%s]",
               (unsigned)dev_count, (unsigned)accel_count, (unsigned)gpu_count, dev_summary);
    AddProp("hexagon-cdsp", ":nnapi-device-count", dev_count);
    if (accel_count > 0u) {
        AddProp("hexagon-cdsp", ":nnapi-accel-count", accel_count);
    }

    char detail[256];
    snprintf(detail, sizeof(detail), "devices=%u (accel=%u, gpu=%u): %s", (unsigned)dev_count,
             (unsigned)accel_count, (unsigned)gpu_count, dev_summary);
    ReportCaseTimeFrom(SOC_SUITE, NAME, CHECK_EXACT, REPORT_FROM_SPEC, any_bench || dev_count > 0u,
                       detail, 0u);
}

/* ---- Subsystem 4: Storage, OS/IPC, Display & Audio ---- */

static void ProbeStorage(void) {
    static const char *const NAME = "app-private storage seq write+fsync, seq read & 4 KiB rand read";
    if (!ReportStart(SOC_SUITE, NAME)) {
        return;
    }

    const char *base_dir = getenv("TMPDIR");
    if (base_dir == NULL || base_dir[0] == '\0') {
        base_dir = g_soc.run_dir[0] != '\0' ? g_soc.run_dir : "/data/local/tmp";
    }
    char path[RUNNER_PATH_MAX + 32u];
    snprintf(path, sizeof(path), "%s/amberlith_soccost_io.tmp", base_dir);

    const size_t file_bytes = 1024u * 1024u;
    uint8_t *buf = (uint8_t *)malloc(file_bytes);
    if (buf == NULL) {
        ReportSkip(SOC_SUITE, NAME, REPORT_REASON_UNAVAILABLE, "malloc(1 MiB) failed");
        return;
    }
    for (size_t i = 0u; i < file_bytes; ++i) {
        buf[i] = (uint8_t)((i * 29u + 7u) & 0xffu);
    }
    const uint32_t expect_hash = Fnv1aBytes(buf, file_bytes);

    double wr_mbps[SOC_RUNS], rd_mbps[SOC_RUNS], rand_ns[SOC_RUNS];
    bool ok = true;

    for (uint32_t r = 0u; r < SOC_RUNS; ++r) {
        const int fd = open(path, O_CREAT | O_RDWR | O_TRUNC, 0600);
        if (fd < 0) {
            ok = false;
            break;
        }
        const uint64_t w0 = NowNs();
        size_t off = 0u;
        while (off < file_bytes) {
            const ssize_t n = write(fd, buf + off, file_bytes - off);
            if (n <= 0) {
                ok = false;
                break;
            }
            off += (size_t)n;
        }
        if (ok && fsync(fd) != 0) {
            ok = false;
        }
        const uint64_t w1 = NowNs();
        wr_mbps[r] = (ok && w1 > w0) ? (double)file_bytes / ((double)(w1 - w0) * 1e-3) : 0.0;

        /* Sequential 1 MiB read */
        uint8_t *rbuf = (uint8_t *)malloc(file_bytes);
        if (rbuf == NULL) {
            close(fd);
            ok = false;
            break;
        }
        const uint64_t r0 = NowNs();
        off = 0u;
        while (off < file_bytes) {
            const ssize_t n = pread(fd, rbuf + off, file_bytes - off, (off_t)off);
            if (n <= 0) {
                ok = false;
                break;
            }
            off += (size_t)n;
        }
        const uint64_t r1 = NowNs();
        if (ok && Fnv1aBytes(rbuf, file_bytes) != expect_hash) {
            ok = false;
        }
        free(rbuf);
        rd_mbps[r] = (ok && r1 > r0) ? (double)file_bytes / ((double)(r1 - r0) * 1e-3) : 0.0;

        /* 256x pseudo-random 4 KiB pread */
        uint8_t page[4096];
        uint64_t rng = 0x123456789abcdef0ULL + (uint64_t)r;
        const uint32_t pages = (uint32_t)(file_bytes / 4096u);
        const uint64_t q0 = NowNs();
        for (uint32_t k = 0u; k < 256u; ++k) {
            rng ^= rng >> 12;
            rng ^= rng << 25;
            rng ^= rng >> 27;
            const off_t pg = (off_t)((rng % pages) * 4096u);
            if (pread(fd, page, sizeof(page), pg) != (ssize_t)sizeof(page)) {
                ok = false;
                break;
            }
        }
        const uint64_t q1 = NowNs();
        rand_ns[r] = (ok && q1 > q0) ? (double)(q1 - q0) / 256.0 : 0.0;

        close(fd);
    }
    (void)unlink(path);
    free(buf);

    const double med_wr = MedianN(wr_mbps, SOC_RUNS);
    const double med_rd = MedianN(rd_mbps, SOC_RUNS);
    const double med_rand = MedianN(rand_ns, SOC_RUNS);
    const double max_rand = MaxN(rand_ns, SOC_RUNS);

    RecordMetric("storage_io", "storage_seq_write_1m_fsync", "mbps", (uint32_t)file_bytes, wr_mbps,
                 SOC_RUNS, med_wr, med_wr, false, 0u, ok, NULL);
    RecordMetric("storage_io", "storage_seq_read_1m", "mbps", (uint32_t)file_bytes, rd_mbps,
                 SOC_RUNS, med_rd, med_rd, true, expect_hash, ok, NULL);
    RecordMetric("storage_io", "storage_rand_read_4k", "ns", 4096u, rand_ns, SOC_RUNS, med_rand,
                 0.0, false, 0u, ok, NULL);

    if (ok) {
        AddRate("(:storage :seq-write)", CostMbpsToFsPerByte(med_wr));
        AddRate("(:storage :seq-read)", CostMbpsToFsPerByte(med_rd));
        AddApiCall("storage", "rand_read_4k", "sync", RoundPosU64(med_rand), RoundPosU64(max_rand));
    }

    char detail[192];
    snprintf(detail, sizeof(detail), "seq_write+fsync=%.1f MB/s, seq_read=%.1f MB/s, rand4k=%.1f us",
             med_wr, med_rd, med_rand / 1000.0);
    ReportCaseTimeFrom(SOC_SUITE, NAME, CHECK_EXACT, REPORT_FROM_SPEC, ok, detail, NsToUs(med_rand));
}

typedef struct {
    uint32_t futex_a __attribute__((aligned(64)));
    uint32_t futex_b __attribute__((aligned(64)));
    uint32_t rounds;
} FutexCtx;

static void *FutexWorker(void *arg) {
    FutexCtx *ctx = (FutexCtx *)arg;
    for (uint32_t i = 0u; i < ctx->rounds; ++i) {
        while (__atomic_load_n(&ctx->futex_a, __ATOMIC_ACQUIRE) <= i) {
            (void)syscall(SYS_futex, &ctx->futex_a, FUTEX_WAIT_PRIVATE, i, NULL, NULL, 0);
        }
        __atomic_store_n(&ctx->futex_b, i + 1u, __ATOMIC_RELEASE);
        (void)syscall(SYS_futex, &ctx->futex_b, FUTEX_WAKE_PRIVATE, 1, NULL, NULL, 0);
    }
    return NULL;
}

typedef struct {
    int p2c_r;
    int c2p_w;
    uint32_t rounds;
} PipeCtx;

static void *PipeWorker(void *arg) {
    PipeCtx *ctx = (PipeCtx *)arg;
    char byte = 0;
    for (uint32_t i = 0u; i < ctx->rounds; ++i) {
        if (read(ctx->p2c_r, &byte, 1u) != 1) break;
        if (write(ctx->c2p_w, &byte, 1u) != 1) break;
    }
    return NULL;
}

typedef struct {
    int efd_req;
    int efd_rep;
    uint32_t rounds;
} EpollCtx;

static void *EpollWorker(void *arg) {
    EpollCtx *ctx = (EpollCtx *)arg;
    const int ep = epoll_create1(0);
    if (ep < 0) return NULL;
    struct epoll_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.events = EPOLLIN;
    ev.data.fd = ctx->efd_req;
    if (epoll_ctl(ep, EPOLL_CTL_ADD, ctx->efd_req, &ev) == 0) {
        for (uint32_t i = 0u; i < ctx->rounds; ++i) {
            struct epoll_event out;
            if (epoll_wait(ep, &out, 1, 2000) <= 0) break;
            uint64_t val = 0u;
            if (read(ctx->efd_req, &val, sizeof(val)) != (ssize_t)sizeof(val)) break;
            const uint64_t one = 1u;
            if (write(ctx->efd_rep, &one, sizeof(one)) != (ssize_t)sizeof(one)) break;
        }
    }
    close(ep);
    return NULL;
}

static void ProbeOsIpc(void) {
    static const char *const NAME = "OS IPC & memory: futex wake, pipe ping-pong, epoll_wait & mmap fault";
    if (!ReportStart(SOC_SUITE, NAME)) {
        return;
    }
    enum { ROUNDS = 400u };
    double futex_s[SOC_RUNS], pipe_s[SOC_RUNS], epoll_s[SOC_RUNS], mmap_s[SOC_RUNS];
    bool ok = true;

    for (uint32_t r = 0u; r < SOC_RUNS; ++r) {
        /* 1. futex ping-pong */
        FutexCtx fctx;
        memset(&fctx, 0, sizeof(fctx));
        fctx.rounds = ROUNDS;
        pthread_t th;
        if (pthread_create(&th, NULL, FutexWorker, &fctx) == 0) {
            const uint64_t t0 = NowNs();
            for (uint32_t i = 0u; i < ROUNDS; ++i) {
                __atomic_store_n(&fctx.futex_a, i + 1u, __ATOMIC_RELEASE);
                (void)syscall(SYS_futex, &fctx.futex_a, FUTEX_WAKE_PRIVATE, 1, NULL, NULL, 0);
                while (__atomic_load_n(&fctx.futex_b, __ATOMIC_ACQUIRE) <= i) {
                    (void)syscall(SYS_futex, &fctx.futex_b, FUTEX_WAIT_PRIVATE, i, NULL, NULL, 0);
                }
            }
            const uint64_t t1 = NowNs();
            pthread_join(th, NULL);
            futex_s[r] = (double)(t1 - t0) / (double)(ROUNDS * 2u);
        } else {
            ok = false;
            futex_s[r] = 0.0;
        }

        /* 2. pipe 1-byte ping-pong */
        int p1[2] = { -1, -1 }, p2[2] = { -1, -1 };
        if (pipe(p1) == 0 && pipe(p2) == 0) {
            PipeCtx pctx = { p1[0], p2[1], ROUNDS };
            if (pthread_create(&th, NULL, PipeWorker, &pctx) == 0) {
                char byte = 'A';
                const uint64_t t0 = NowNs();
                for (uint32_t i = 0u; i < ROUNDS; ++i) {
                    if (write(p1[1], &byte, 1u) != 1 || read(p2[0], &byte, 1u) != 1) {
                        ok = false;
                        break;
                    }
                }
                const uint64_t t1 = NowNs();
                pthread_join(th, NULL);
                pipe_s[r] = (double)(t1 - t0) / (double)(ROUNDS * 2u);
            } else {
                ok = false;
                pipe_s[r] = 0.0;
            }
        } else {
            ok = false;
            pipe_s[r] = 0.0;
        }
        if (p1[0] >= 0) close(p1[0]);
        if (p1[1] >= 0) close(p1[1]);
        if (p2[0] >= 0) close(p2[0]);
        if (p2[1] >= 0) close(p2[1]);

        /* 3. epoll_wait wake via eventfd */
        const int e_req = eventfd(0u, EFD_CLOEXEC);
        const int e_rep = eventfd(0u, EFD_CLOEXEC);
        const int ep = epoll_create1(EPOLL_CLOEXEC);
        if (e_req >= 0 && e_rep >= 0 && ep >= 0) {
            struct epoll_event ev;
            memset(&ev, 0, sizeof(ev));
            ev.events = EPOLLIN;
            ev.data.fd = e_rep;
            (void)epoll_ctl(ep, EPOLL_CTL_ADD, e_rep, &ev);
            EpollCtx ectx = { e_req, e_rep, ROUNDS };
            if (pthread_create(&th, NULL, EpollWorker, &ectx) == 0) {
                const uint64_t t0 = NowNs();
                for (uint32_t i = 0u; i < ROUNDS; ++i) {
                    const uint64_t one = 1u;
                    uint64_t val = 0u;
                    struct epoll_event out;
                    if (write(e_req, &one, sizeof(one)) != (ssize_t)sizeof(one) ||
                        epoll_wait(ep, &out, 1, 2000) <= 0 ||
                        read(e_rep, &val, sizeof(val)) != (ssize_t)sizeof(val)) {
                        ok = false;
                        break;
                    }
                }
                const uint64_t t1 = NowNs();
                pthread_join(th, NULL);
                epoll_s[r] = (double)(t1 - t0) / (double)(ROUNDS * 2u);
            } else {
                ok = false;
                epoll_s[r] = 0.0;
            }
        } else {
            ok = false;
            epoll_s[r] = 0.0;
        }
        if (ep >= 0) close(ep);
        if (e_req >= 0) close(e_req);
        if (e_rep >= 0) close(e_rep);

        /* 4. mmap(64 KiB) + 16 demand page faults + munmap -> ns per 4 KiB page */
        enum { MMAP_REPS = 64u, MMAP_SZ = 65536u };
        const uint64_t m0 = NowNs();
        for (uint32_t k = 0u; k < MMAP_REPS; ++k) {
            uint8_t *p = (uint8_t *)mmap(NULL, MMAP_SZ, PROT_READ | PROT_WRITE,
                                         MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
            if (p == MAP_FAILED) {
                ok = false;
                break;
            }
            for (size_t off = 0u; off < MMAP_SZ; off += 4096u) {
                p[off] = (uint8_t)(k + off);
            }
            (void)munmap(p, MMAP_SZ);
        }
        const uint64_t m1 = NowNs();
        mmap_s[r] = (double)(m1 - m0) / (double)(MMAP_REPS * 16u);
    }

    const double m_futex = MedianN(futex_s, SOC_RUNS);
    const double m_pipe = MedianN(pipe_s, SOC_RUNS);
    const double m_epoll = MedianN(epoll_s, SOC_RUNS);
    const double m_mmap = MedianN(mmap_s, SOC_RUNS);

    RecordMetric("platform", "ipc_futex_wake", "ns", 4u, futex_s, SOC_RUNS, m_futex, 0.0, false,
                 0u, ok, "apicall:android:kernel-wait:cpu");
    RecordMetric("platform", "ipc_pipe_pingpong", "ns", 1u, pipe_s, SOC_RUNS, m_pipe, 0.0, false,
                 0u, ok, "apicall:android:helper-handoff:cpu");
    RecordMetric("wait", "ipc_epoll_wake", "ns", 8u, epoll_s, SOC_RUNS, m_epoll, 0.0, false, 0u, ok,
                 "apicall:wait-epoll:mux-wait:late");
    RecordMetric("platform", "os_mmap_fault_4k", "ns", 4096u, mmap_s, SOC_RUNS, m_mmap, 0.0, false,
                 0u, ok, NULL);

    if (ok) {
        AddApiCall("android", "kernel-wait", "wait", RoundPosU64(m_futex),
                   RoundPosU64(MaxN(futex_s, SOC_RUNS)));
        AddApiCall("android", "helper-handoff", "sync", RoundPosU64(m_pipe),
                   RoundPosU64(MaxN(pipe_s, SOC_RUNS)));
        AddApiCall("wait-epoll", "mux-wait", "wait", RoundPosU64(m_epoll),
                   RoundPosU64(MaxN(epoll_s, SOC_RUNS)));
        AddApiCall("android", "mmap_fault_4k", "sync", RoundPosU64(m_mmap),
                   RoundPosU64(MaxN(mmap_s, SOC_RUNS)));
    }

    char detail[192];
    snprintf(detail, sizeof(detail),
             "futex=%.1f us, pipe=%.1f us, epoll=%.1f us, mmap_fault_4k=%.2f us/page",
             m_futex / 1000.0, m_pipe / 1000.0, m_epoll / 1000.0, m_mmap / 1000.0);
    ReportCaseTimeFrom(SOC_SUITE, NAME, CHECK_EXACT, REPORT_FROM_SPEC, ok, detail, NsToUs(m_futex));
}

/* Dynamic AAudio query (never hard-linked, never plays audio) */
typedef struct AAudioStreamBuilder AAudioStreamBuilder;
typedef struct AAudioStream AAudioStream;

static void ProbeDisplayAndAudio(void) {
    static const char *const NAME = "display refresh rate & AAudio native burst parameters";
    if (!ReportStart(SOC_SUITE, NAME)) {
        return;
    }

    bool any = false;
    double hz = (double)g_soc.display_refresh_hz;
    if (hz > 1.0 && hz < 1000.0) {
        double s[1] = { hz };
        RecordMetric("window_display", "display_refresh_hz", "hz", 0u, s, 1u, hz, 0.0, false, 0u,
                     true, NULL);
        const double frame_ns = 1e9 / hz;
        double fn[1] = { frame_ns };
        RecordMetric("window_display", "display_vsync_period_ns", "ns", 0u, fn, 1u, frame_ns, 0.0,
                     false, 0u, true, "hostisa:android-surface:source:vsync:latch");
        AddProp("android-surface", ":refresh-hz", RoundPosU64(hz));
        AddProp("android-surface", ":vsync-period-ns", RoundPosU64(frame_ns));
        any = true;
    }

    int32_t sample_rate = 0, frames_per_burst = 0, buf_cap = 0, perf_mode = 0;
    void *aalib = dlopen("libaaudio.so", RTLD_NOW | RTLD_LOCAL | RTLD_NODELETE);
    if (aalib != NULL) {
        int32_t (*create_b)(AAudioStreamBuilder **) = NULL;
        void (*set_dir)(AAudioStreamBuilder *, int32_t) = NULL;
        void (*set_perf)(AAudioStreamBuilder *, int32_t) = NULL;
        int32_t (*open_s)(AAudioStreamBuilder *, AAudioStream **) = NULL;
        int32_t (*del_b)(AAudioStreamBuilder *) = NULL;
        int32_t (*close_s)(AAudioStream *) = NULL;
        int32_t (*get_sr)(AAudioStream *) = NULL;
        int32_t (*get_fpb)(AAudioStream *) = NULL;
        int32_t (*get_cap)(AAudioStream *) = NULL;
        int32_t (*get_pm)(AAudioStream *) = NULL;

        *(void **)&create_b = dlsym(aalib, "AAudio_createStreamBuilder");
        *(void **)&set_dir = dlsym(aalib, "AAudioStreamBuilder_setDirection");
        *(void **)&set_perf = dlsym(aalib, "AAudioStreamBuilder_setPerformanceMode");
        *(void **)&open_s = dlsym(aalib, "AAudioStreamBuilder_openStream");
        *(void **)&del_b = dlsym(aalib, "AAudioStreamBuilder_delete");
        *(void **)&close_s = dlsym(aalib, "AAudioStream_close");
        *(void **)&get_sr = dlsym(aalib, "AAudioStream_getSampleRate");
        *(void **)&get_fpb = dlsym(aalib, "AAudioStream_getFramesPerBurst");
        *(void **)&get_cap = dlsym(aalib, "AAudioStream_getBufferCapacityInFrames");
        *(void **)&get_pm = dlsym(aalib, "AAudioStream_getPerformanceMode");

        if (create_b != NULL && open_s != NULL && del_b != NULL && close_s != NULL) {
            AAudioStreamBuilder *b = NULL;
            if (create_b(&b) == 0 && b != NULL) {
                if (set_dir != NULL) set_dir(b, 0);   /* OUTPUT */
                if (set_perf != NULL) set_perf(b, 12); /* LOW_LATENCY */
                AAudioStream *s = NULL;
                if (open_s(b, &s) == 0 && s != NULL) {
                    if (get_sr != NULL) sample_rate = get_sr(s);
                    if (get_fpb != NULL) frames_per_burst = get_fpb(s);
                    if (get_cap != NULL) buf_cap = get_cap(s);
                    if (get_pm != NULL) perf_mode = get_pm(s);
                    (void)close_s(s);
                    if (sample_rate > 0 && frames_per_burst > 0) {
                        const double burst_ns =
                            ((double)frames_per_burst / (double)sample_rate) * 1e9;
                        double bs[1] = { burst_ns };
                        RecordMetric("audio", "audio_aaudio_burst_ns", "ns",
                                     (uint32_t)frames_per_burst, bs, 1u, burst_ns, 0.0, false, 0u,
                                     true, NULL);
                        AddProp("android-audio", ":sample-rate-hz", (uint64_t)sample_rate);
                        AddProp("android-audio", ":frames-per-burst", (uint64_t)frames_per_burst);
                        AddProp("android-audio", ":burst-ns", RoundPosU64(burst_ns));
                        any = true;
                    }
                }
                (void)del_b(b);
            }
        }
    }

    ReportNote("soccost.display_audio: refresh_hz=%.2f; aaudio_sr=%d; aaudio_burst=%d; aaudio_cap=%d; perf_mode=%d",
               hz, (int)sample_rate, (int)frames_per_burst, (int)buf_cap, (int)perf_mode);

    if (!any) {
        ReportSkip(SOC_SUITE, NAME, REPORT_REASON_UNAVAILABLE,
                   "headless display and AAudio unavailable");
        return;
    }
    char detail[192];
    snprintf(detail, sizeof(detail), "display=%.2f Hz; AAudio sr=%d Hz, burst=%d frames (%.2f ms)",
             hz, (int)sample_rate, (int)frames_per_burst,
             sample_rate > 0 ? (double)frames_per_burst * 1000.0 / (double)sample_rate : 0.0);
    ReportCaseTimeFrom(SOC_SUITE, NAME, CHECK_EXACT, REPORT_FROM_SPEC, true, detail, 0u);
}

/* ---- Direct zero-PII on-device export ---- */

static void ExportFiles(void) {
    /* Finalise hardware & driver metadata (hardware identifiers only, zero PII!) */
    snprintf(g_soc.driver_label, sizeof(g_soc.driver_label), "%s%s%s%s",
             g_soc.has_kgsl ? "kgsl" : "android",
             g_soc.has_vulkan ? "+vulkan" : "",
             g_soc.has_fastrpc ? "+fastrpc" : "",
             g_soc.has_nnapi ? "+nnapi" : "");

    int at = snprintf(g_soc.hw_label, sizeof(g_soc.hw_label), "%s (%s",
                      g_soc.soc_model[0] != '\0' ? g_soc.soc_model : "Android-SoC",
                      g_soc.platform[0] != '\0' ? g_soc.platform : "generic");
    for (uint32_t k = 0u; k < g_soc.cluster_count && at > 0 && (size_t)at < sizeof(g_soc.hw_label);
         ++k) {
        const CpuCluster *cl = &g_soc.clusters[k];
        at += snprintf(g_soc.hw_label + at, sizeof(g_soc.hw_label) - (size_t)at, ", %ux@%uMHz",
                       (unsigned)cl->core_count, (unsigned)((cl->max_khz + 500u) / 1000u));
    }
    if (g_soc.gpu_name[0] != '\0' && at > 0 && (size_t)at < sizeof(g_soc.hw_label)) {
        at += snprintf(g_soc.hw_label + at, sizeof(g_soc.hw_label) - (size_t)at, ", %s",
                       g_soc.gpu_name);
    }
    if (at > 0 && (size_t)at + 2u < sizeof(g_soc.hw_label)) {
        snprintf(g_soc.hw_label + at, sizeof(g_soc.hw_label) - (size_t)at, ")");
    }

    if (g_soc.peak_ram_read_mbps > 0.0) {
        AddRate("(:cpu :read :lpddr)", CostMbpsToFsPerByte(g_soc.peak_ram_read_mbps));
        AddContend("soc-bus", "lpddr", RoundPosU64(g_soc.peak_ram_read_mbps), 850u);
    }
    if (g_soc.peak_ram_write_mbps > 0.0) {
        AddRate("(:cpu :write :lpddr)", CostMbpsToFsPerByte(g_soc.peak_ram_write_mbps));
    }
    if (g_soc.peak_ram_copy_mbps > 0.0) {
        AddRate("(:cpu :copy :lpddr)", CostMbpsToFsPerByte(g_soc.peak_ram_copy_mbps));
    }

    g_soc.profile.target = COST_TARGET_ANDROID;
    g_soc.profile.slug = g_soc.slug;
    g_soc.profile.hardware_model = g_soc.hw_label;
    g_soc.profile.driver = g_soc.driver_label;
    g_soc.profile.amberlith_version = AMBERLITH_VERSION;
    g_soc.profile.timebase_hz = g_soc.cntfrq_hz;
    g_soc.profile.cpu_cores = g_soc.online_cpus;

    /* Emit portable hardware.profile note so offline xspe-cost-export.py reproduces the same metadata */
    ReportNote("hardware.profile: target=android; slug=%s; model=%s; driver=%s; timebase_hz=%" PRIu64
               "; cpu_cores=%u",
               g_soc.slug, g_soc.hw_label, g_soc.driver_label, g_soc.cntfrq_hz,
               (unsigned)g_soc.online_cpus);

    if (g_soc.run_dir[0] == '\0' || g_soc.profile.metric_count == 0u) {
        return;
    }

    char json_path[RUNNER_PATH_MAX + 32u];
    char lisp_path[RUNNER_PATH_MAX + 96u];
    const int jn = snprintf(json_path, sizeof(json_path), "%s/cost_profile.json", g_soc.run_dir);
    const int ln = snprintf(lisp_path, sizeof(lisp_path), "%s/xspe-cost-%s.lisp", g_soc.run_dir,
                            g_soc.slug);
    const bool j_ok =
        jn > 0 && (size_t)jn < sizeof(json_path) && CostExportWriteJson(json_path, &g_soc.profile);
    const bool l_ok =
        ln > 0 && (size_t)ln < sizeof(lisp_path) && CostExportWriteLisp(lisp_path, &g_soc.profile);

    ReportNote("soccost: exported drop-in calibration files in run folder "
               "(cost_profile.json=%s, xspe-cost-%s.lisp=%s, metrics=%u, props=%u, rates=%u, "
               "apicalls=%u, contends=%u)",
               j_ok ? "ok" : "failed", g_soc.slug, l_ok ? "ok" : "failed",
               (unsigned)g_soc.profile.metric_count, (unsigned)g_soc.profile.prop_count,
               (unsigned)g_soc.profile.rate_count, (unsigned)g_soc.profile.apicall_count,
               (unsigned)g_soc.profile.contend_count);
}

void RunAndroidSocCost(void) {
    DiscoverTopology();
    ProbeTimerOverhead();
    for (uint32_t k = 0u; k < g_soc.cluster_count; ++k) {
        ProbeClusterCpu(k);
        ProbeClusterMemory(k);
    }
    ClearCorePin();
    ProbeCrossCoreBounce();
    ProbeGpuKgslDirect();
    ProbeGpuVulkan();
    ProbeDspFastrpc();
    ProbeNpuNnapi();
    ProbeStorage();
    ProbeOsIpc();
    ProbeDisplayAndAudio();
    ExportFiles();
}
