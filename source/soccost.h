// SPDX-FileCopyrightText: Copyright 2026 Amberlith contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "costexport.h"

#ifdef __cplusplus
extern "C" {
#endif

/// The hardware cost probes every Linux frontend shares (`soccost`, the pace family's): the CPU's
/// clusters and timers, its caches and memory, a cacheline between two cores, the GPU through the
/// Vulkan loader, files, the kernel's waits, and the export of what they measured into the run's
/// folder (cost_profile.json, xspe-cost-<slug>.lisp, vkcost/fits.csv). Android's frontend
/// (android/src/main/cpp/soccost_android.c) and the desktop one (desktop/) each describe their
/// machine with a SocCostPlatform; what only one machine has (Android's KGSL, FastRPC, NNAPI and
/// AAudio) runs from its hooks, between the shared probes, with the helpers below.

#define SOC_SUITE "soccost"
#define SOC_RUNS 5u

typedef struct {
    /// The export's :target and the slug's first word ("android", "linux").
    CostTargetKind target;
    const char *slug_prefix;
    /// The xspe cost model the CPU's props calibrate ("a64", or the x86 model SocCostX86Model
    /// names) and how it was chosen, for the export; a cluster's props go to "<model>-<cluster>".
    const char *cpu_model;
    const char *cpu_model_from;
    /// The memory word of bufplan's :rates keys ("lpddr", "system"), and the contention model and
    /// its resource ("soc-bus", "host-bus").
    const char *memory;
    const char *contend_model;
    /// The API word of the kernel's waits in xspe's host tables ("android", "unix").
    const char *api_platform;
    /// The Vulkan loader's file ("libvulkan.so" on Android, "libvulkan.so.1" on a desktop).
    const char *vulkan_library;
    /// Whether the storage case writes its file in the run's folder (the disk a desktop's data
    /// home is on) rather than in TMPDIR (an app's cache folder on Android).
    bool storage_in_run_dir;
    /// The machine's names, each sanitised by the probes: the SoC or the CPU, the platform or
    /// board, the hardware. Empty strings for none.
    void (*identify)(char *soc, size_t soc_size, char *platform, size_t platform_size,
                     char *hardware, size_t hardware_size);
    /// The machine's own probes: before the Vulkan case, after it, and after the kernel's waits;
    /// NULL for none.
    void (*before_vulkan)(void);
    void (*after_vulkan)(void);
    void (*last)(void);
    /// The export's driver label, given whether Vulkan opened; NULL gives
    /// "<slug_prefix>[+vulkan]".
    void (*driver_label)(char *out, size_t out_size, bool has_vulkan);
} SocCostPlatform;

/// Runs every probe for @p platform and writes the export into @p run_dir (NULL or empty: no
/// files, the report's lines alone).
void SocCostRun(const SocCostPlatform *platform, const char *run_dir);

/// The x86-64 cost model of xspe's that this CPU's core takes (src/isa/x86/cost/<model>.lisp:
/// znver1 to znver5, skl, skx, glc, rpl; generic-cpu for any other), as XSPE_COST_CPU=auto takes it,
/// and @p from, how: CPUID's vendor, family and model, the core name -march=native gives them and
/// the model cmake/costauto.cmake maps that name to. NULL off x86.
const char *SocCostX86Model(char *from, size_t from_size);

// ---- the helpers a machine's own probes record with ----

uint64_t SocCostNowNs(void);
uint64_t SocCostNsToUs(double ns);
uint64_t SocCostRoundPosU64(double v);
double SocCostMedianN(const double *vals, uint32_t n);
double SocCostMaxN(const double *vals, uint32_t n);
void SocCostSanitizeToken(char *s);
/// One metric line in the report, kept for the export.
void SocCostRecordMetric(const char *domain, const char *name, const char *unit, uint32_t bytes,
                         const double *samples, uint32_t sample_count, double median, double mbps,
                         bool has_fnv1a, uint32_t fnv1a, bool ok, const char *manifest_id);
void SocCostAddProp(const char *model, const char *prop, uint64_t value);
void SocCostAddRate(const char *key_lisp, uint64_t fs_value);
void SocCostAddApiCall(const char *api, const char *command, const char *kind, uint64_t cpu_ns,
                       uint64_t p99_ns);
/// The GPU answered a probe: the export's :gpu-ok.
void SocCostGpuOk(void);

#ifdef __cplusplus
}
#endif
