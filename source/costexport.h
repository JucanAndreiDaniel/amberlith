// SPDX-FileCopyrightText: Copyright 2026 Amberlith contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/// Shared hardware cost-calibration profile schema and zero-friction xspe drop-in exporter.
///
/// Frontends populate a CostProfile from bounded hardware probes (PS3 Cell/SPU/RSX, Android GPU,
/// Switch/host timing), emit each measurement as a structured `"type":"metric"` line in
/// `report.jsonl`, and write two sanitised files into the run folder:
///   - `cost_profile.json`: structured hardware metrics with all individual runs and medians;
///   - `xspe-cost-<slug>.lisp`: directly-deployable xspe calibration file containing hardware
///     properties and bufplan `:rates` (femtoseconds per byte/op), with zero personal paths,
///     serials, MACs, or IP addresses.

#define COST_SAMPLES_MAX 5u
#define COST_METRICS_MAX 24u
#define COST_RATES_MAX 16u
#define COST_PROPS_MAX 24u

typedef enum {
    COST_TARGET_CELL = 0,
    COST_TARGET_GPU_VK,
    COST_TARGET_GPU_ADRENO,
    COST_TARGET_GPU_MALI,
    COST_TARGET_HOST,
} CostTargetKind;

typedef struct {
    const char *domain;
    const char *name;
    const char *unit;
    uint32_t bytes;
    double median;
    double samples[COST_SAMPLES_MAX];
    uint32_t sample_count;
    double mbps;
    uint64_t fs_per_byte;
    uint32_t fnv1a;
    bool has_fnv1a;
    bool ok;
} CostMetric;

typedef struct {
    /// Lisp key matching src/core/bufplan.lisp :rates, e.g. "(:ppu :read :gddr3)".
    const char *key_lisp;
    /// Rate in femtoseconds per byte or per operation (0 = omitted).
    uint64_t fs_value;
} CostRate;

typedef struct {
    /// Target xspe cost model symbol, e.g. "cell-ppu", "cell-spu", "rsx-nv47".
    const char *model;
    /// Keyword property name in costm-props, e.g. ":gddr3-read-mbps".
    const char *prop;
    /// Calibrated integer value.
    uint64_t value;
} CostModelProp;

typedef struct {
    CostTargetKind target;
    const char *slug;
    const char *hardware_model;
    const char *driver;
    const char *amberlith_version;
    uint64_t timebase_hz;
    uint32_t cpu_cores;
    uint32_t spu_cores;
    bool gpu_ok;
    uint32_t metric_count;
    CostMetric metrics[COST_METRICS_MAX];
    uint32_t rate_count;
    CostRate rates[COST_RATES_MAX];
    uint32_t prop_count;
    CostModelProp props[COST_PROPS_MAX];
} CostProfile;

/// Sanitises @p raw into a lowercase `[a-z0-9-]` device slug suitable for `xspe-cost-<slug>.lisp`.
/// Returns the length written (excluding NUL); falls back to `"device"` when empty.
size_t CostExportSlug(char *out, size_t out_size, const char *raw);

/// Converts throughput in megabytes/second (10^6 bytes/s) to femtoseconds per byte (10^15 fs/s).
/// Returns 0 when @p mbps is not positive.
uint64_t CostMbpsToFsPerByte(double mbps);

/// Formats a single `"type":"metric"` JSONL record for @p metric into @p out and emits it via
/// ReportLine (both report.jsonl and the debug channel).
void CostExportEmitMetricLine(const char *suite, const CostMetric *metric);

/// Writes a clean, sanitised `cost_profile.json` at @p path. Returns true on success.
bool CostExportWriteJson(const char *path, const CostProfile *profile);

/// Writes a zero-edit, directly-deployable `xspe-cost-<slug>.lisp` file at @p path matching xspe's
/// cost model and bufplan `:rates` conventions. Returns true on success.
bool CostExportWriteLisp(const char *path, const CostProfile *profile);

#ifdef __cplusplus
}
#endif
