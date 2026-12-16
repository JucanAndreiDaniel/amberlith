// SPDX-FileCopyrightText: Copyright 2026 Amberlith contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "costmanifest_gen.h"

#ifdef __cplusplus
extern "C" {
#endif

/// Shared universal hardware cost-calibration profile schema and zero-friction xspe drop-in exporter.
///
/// Compiled into every Amberlith target executable (Host, Switch, Ounce, Android, PS4, PS3, PS2,
/// PS1, Vita, GameCube, 3DS, NDS, GBA). Frontends populate a CostProfile from bounded hardware and
/// peripheral probes (CPU, GPU, NPU/DSP, coprocessor, memory/bus, storage/I/O, media, network,
/// window/display, input, timer/wait), emit each measurement as a structured `"type":"metric"`
/// line in `report.jsonl`, and write two sanitised files into the run folder:
///   - `cost_profile.json`: structured hardware metrics with all individual runs and medians;
///   - `xspe-cost-<slug>.lisp`: directly-deployable xspe calibration file containing hardware
///     `:props`, bufplan `:rates` (femtoseconds per byte/op), `defapicall` peripheral latencies,
///     and `defcontend` shared-bus bandwidths, with zero personal paths, serials, MACs, or IPs.

#define COST_SAMPLES_MAX 5u
#define COST_METRICS_MAX 128u
#define COST_RATES_MAX 48u
#define COST_PROPS_MAX 96u
#define COST_APICALLS_MAX 48u
#define COST_CONTENDS_MAX 24u
#define COST_VKFITS_MAX 8u
#define COST_VKFIT_TERMS_MAX 2u

/// The model word of a GPU prop that belongs to the profile's Vulkan device: the Lisp export
/// patches it onto the cost model xspe's own table gives that device (src/isa/vk/gpus.lisp,
/// vk-gpu-cost-model), resolved when the file loads.
#define COST_MODEL_VK_DEVICE "vk-gpu"

typedef enum {
    COST_TARGET_CELL = 0,
    COST_TARGET_GPU_VK,
    COST_TARGET_GPU_ADRENO,
    COST_TARGET_GPU_MALI,
    COST_TARGET_HOST,
    COST_TARGET_SWITCH,
    COST_TARGET_OUNCE,
    COST_TARGET_VITA,
    COST_TARGET_PS4,
    COST_TARGET_PS2,
    COST_TARGET_PS1,
    COST_TARGET_GC,
    COST_TARGET_3DS,
    COST_TARGET_NDS,
    COST_TARGET_GBA,
    COST_TARGET_ANDROID,
    COST_TARGET_LINUX,
    COST_TARGET_GENERIC,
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
    /// Optional xspe cost-manifest probe ID (e.g. "apicall:fastrpc:FASTRPC_IOCTL_INVOKE:cpu").
    const char *manifest_id;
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
    /// Peripheral API keyword (without leading ':'), e.g. "fastrpc", "storage", "network", "ffmpeg".
    const char *api;
    /// API command string, e.g. "FASTRPC_IOCTL_INVOKE", "nvme_rand_read_4k".
    const char *command;
    /// Call kind keyword (without leading ':'): "issue", "wait", "poll", "sync", or "work".
    const char *kind;
    /// Measured median CPU latency in nanoseconds.
    uint64_t cpu_ns;
    /// Optional measured p99 latency in nanoseconds (0 = omit :p99).
    uint64_t p99_ns;
} CostApiCall;

typedef struct {
    /// Target xspe contention model symbol, e.g. "cell-bus", "host-bus".
    const char *model;
    /// Shared resource keyword (without leading ':'), e.g. "dram", "pcie-gen4", "xdr".
    const char *resource;
    /// Measured sustained bandwidth in MB/s.
    uint64_t mbps;
    /// Shared-access efficiency in thousandths (1..1000; 0 defaults to 1000).
    uint32_t efficiency_permille;
} CostContendResource;

/// One term of a vkcost fit: its category ("a" for the base cost, "bytes", "groups-of-64" ...), ns
/// a unit of it and the standard error.
typedef struct {
    const char *category;
    double value_ns;
    double stderr_ns;
} CostVkTerm;

/// One fit of xspe's tools/vkcost (fit.py's cost = A + B1*C1 ...), as its fits.csv has it and
/// costgen writes it into a DEFVKCOST: a Vulkan command, the group it was measured in, the GPU's
/// time or the CPU's, how many measured cases it has and its worst relative residual.
typedef struct {
    const char *command;
    const char *group;
    bool gpu;
    uint32_t points;
    double resid;
    uint32_t term_count;
    CostVkTerm terms[COST_VKFIT_TERMS_MAX];
} CostVkFit;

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
    uint32_t apicall_count;
    CostApiCall apicalls[COST_APICALLS_MAX];
    uint32_t contend_count;
    CostContendResource contends[COST_CONTENDS_MAX];
    /// The xspe cost model the CPU's props calibrate and how it was chosen (NULL: not said).
    const char *cpu_model;
    const char *cpu_model_from;
    /// The Vulkan device the GPU's props and fits are of (vendor nought: none); COST_MODEL_VK_DEVICE
    /// props and the fits go to the model xspe's table gives it.
    uint32_t gpu_vendor_id;
    uint32_t gpu_device_id;
    const char *gpu_name;
    uint32_t vkfit_count;
    CostVkFit vkfits[COST_VKFITS_MAX];
} CostProfile;

/// Returns the synced xspe cost-manifest schema string ("xspe-cost-manifest-v1").
const char *CostExportManifestSchema(void);

/// Returns the number of live domains in the synced xspe manifest.
uint32_t CostExportManifestDomainCount(void);

/// Returns the domain descriptor at @p index, or NULL if out of range.
const CostManifestDomainSpec *CostExportManifestDomain(uint32_t index);

/// Looks up a domain descriptor by exact @p name (e.g. "fastrpc", "media", "cpu"), or NULL.
const CostManifestDomainSpec *CostExportManifestFindDomain(const char *name);

/// Returns the number of compact probe entries compiled into this binary from xspe's manifest.
uint32_t CostExportManifestProbeCount(void);

/// Returns the manifest probe descriptor at @p index, or NULL if out of range.
const CostManifestProbeSpec *CostExportManifestProbe(uint32_t index);

/// Looks up a manifest probe descriptor by exact @p id, or returns NULL when absent.
const CostManifestProbeSpec *CostExportManifestFindProbe(const char *id);

/// Sanitises @p raw into a lowercase `[a-z0-9-]` device slug suitable for `xspe-cost-<slug>.lisp`.
/// Returns the length written (excluding NUL); falls back to `"device"` when empty.
size_t CostExportSlug(char *out, size_t out_size, const char *raw);

/// The x86-64 cost model of xspe's that a core takes (src/isa/x86/cost/<model>.lisp: znver1 to
/// znver5, skl, skx, glc, rpl; generic-cpu, core's, for any other), as XSPE_COST_CPU=auto takes
/// the core of the building machine, from CPUID's vendor ("AuthenticAMD", "GenuineIntel"), display
/// family and display model; @p from says how: the core name -march=native gives them and the
/// model xspe maps that name to.
const char *CostExportX86Model(const char *vendor, uint32_t family, uint32_t model, char *from,
                               size_t from_size);

/// Converts throughput in megabytes/second (10^6 bytes/s) to femtoseconds per byte (10^15 fs/s).
/// Returns 0 when @p mbps is not positive.
uint64_t CostMbpsToFsPerByte(double mbps);

/// Formats a single `"type":"metric"` JSONL record for @p metric into @p out and emits it via
/// ReportLine (both report.jsonl and the debug channel).
void CostExportEmitMetricLine(const char *suite, const CostMetric *metric);

/// Writes a clean, sanitised `cost_profile.json` at @p path. Returns true on success.
bool CostExportWriteJson(const char *path, const CostProfile *profile);

/// Writes a zero-edit, directly-deployable `xspe-cost-<slug>.lisp` file at @p path matching xspe's
/// cost model, bufplan `:rates`, `defapicall`, and `defcontend` conventions. Returns true on success.
bool CostExportWriteLisp(const char *path, const CostProfile *profile);

#ifdef __cplusplus
}
#endif
