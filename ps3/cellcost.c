// SPDX-FileCopyrightText: Copyright 2026 Amberlith contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PS3 Cell Broadband Engine hardware cost-calibration probes (suite "cellcost", pace family):
// measures real PPU scalar latency, SPU mailbox/kickoff + MFC DMA round-trips, 1x SPE and 6x SPE
// double-buffered XDR streaming bandwidth vs PPU VMX, and RSX NV0039 local-to-local copy vs
// direct uncached PPU GDDR3 readback, with 5x interleaved runs, bit-exact verification, and
// bounded mftb timeout guards. Emits structured "type":"metric" lines in report.jsonl plus
// sanitised cost_profile.json and drop-in xspe-cost-ps3-cell.lisp files in the run folder.

#include "cellcost.h"

#include <lv2/spu.h>
#include <malloc.h>
#include <ppu-asm.h>
#include <ppu-lv2.h>
#include <rsx/gcm_sys.h>
#include <rsx/rsx.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/spu.h>
#include <sys/systime.h>

#include "check.h"
#include "cores.h"
#include "costexport.h"
#include "report.h"
#include "reservation.h"
#include "runner.h"
#include "screen.h"
#include "spu/spu_protocol.h"

static const char *const SUITE = "cellcost";
static const char *const NOTIME_REASON =
    "the mode word notime asks for no times, and a time is all this case has";

/// The embedded SPU program shared with ps3/spu.c (ps3.mk, bin2s).
extern const uint8_t amberlith_spu_elf[];

constexpr uint32_t COST_RUNS = COST_SAMPLES_MAX;
constexpr uint32_t COST_W1_PPU_BATCH = 2000u;
constexpr uint32_t COST_W1_SPU_BATCH = 64u;
constexpr uint32_t COST_TIMEOUT_SEC = 3u;
constexpr uint32_t COST_SPU_EBUSY = 0x8001000Au;
constexpr uint32_t COST_W2_FLOATS = SPU_COST_TILE_FLOATS;
constexpr uint32_t COST_W3_BYTES = SPU_COST_STREAM_TILES * SPU_COST_TILE_BYTES;
constexpr uint32_t COST_W3_FLOATS = COST_W3_BYTES / 4u;
constexpr uint32_t COST_RSX_LABEL_IDX = 66u;
constexpr uint32_t COST_W1_EXPECT_FNV = 0x813a0cf5u;
constexpr uint32_t COST_W2_EXPECT_FNV = 0x006f4dc5u;
constexpr uint32_t COST_W3_EXPECT_FNV = 0x6b729dc5u;

/// Single-allocation XDR arena layout (all regions 64 KiB aligned).
constexpr size_t ARENA_W1_SRC = 0u;
constexpr size_t ARENA_W1_PPU = ARENA_W1_SRC + 65536u;
constexpr size_t ARENA_W1_SPU = ARENA_W1_PPU + 65536u;
constexpr size_t ARENA_W2_SRC = ARENA_W1_SPU + 65536u;
constexpr size_t ARENA_W2_SPU = ARENA_W2_SRC + 65536u;
constexpr size_t ARENA_W2_PPU = ARENA_W2_SPU + 65536u;
constexpr size_t ARENA_W3_SRC = ARENA_W2_PPU + 65536u;
constexpr size_t ARENA_W3_SPU = ARENA_W3_SRC + COST_W3_BYTES;
constexpr size_t ARENA_W3_PPU = ARENA_W3_SPU + COST_W3_BYTES;
constexpr size_t ARENA_XDR_TMP = ARENA_W3_PPU + COST_W3_BYTES;
constexpr size_t ARENA_BYTES = ARENA_XDR_TMP + 65536u;

static_assert(sizeof(SpuCostJob) == 128u, "SpuCostJob must occupy one 128-byte cache line");
static_assert(sizeof(SpuCostAck) == 128u, "SpuCostAck must occupy one 128-byte cache line");
static_assert(COST_RUNS == 5u, "cost calibration uses 5 interleaved runs");

static struct {
    char run_dir[RUNNER_PATH_MAX];
    bool timing;
    uint64_t tb_hz;
    uint64_t timeout_ticks;
    uint8_t *arena;
    alignas(128) SpuCostJob jobs[SPU_THREADS];
    alignas(128) volatile SpuCostAck acks[SPU_THREADS];
    sysSpuImage image;
    sys_spu_group_t group;
    sys_spu_thread_t threads[SPU_THREADS];
    bool spu_up;
    uint32_t seq;
    uint32_t rsx_label_val;
    CostProfile profile;
} g_cellcost = { .timing = true, .seq = 1u, .rsx_label_val = 100u };

void Ps3CellCostConfigure(const char *run_directory, bool timing) {
    g_cellcost.timing = timing;
    if (run_directory != nullptr) {
        snprintf(g_cellcost.run_dir, sizeof(g_cellcost.run_dir), "%s", run_directory);
    } else {
        g_cellcost.run_dir[0] = '\0';
    }
}

static inline uint64_t NowTicks(void) {
    return Ps3TimeBase();
}

static double TicksToNs(double ticks) {
    return g_cellcost.tb_hz > 0u ? (ticks * 1e9) / (double)g_cellcost.tb_hz : 0.0;
}

static uint32_t NsToUs(double ns) {
    if (!(ns > 0.0)) {
        return 1u;
    }
    const double us = ns / 1000.0 + 0.5;
    if (us < 1.0) {
        return 1u;
    }
    return us >= 4294967295.0 ? 4294967295u : (uint32_t)us;
}

static uint64_t RoundPosU64(double v) {
    if (!(v > 0.0)) {
        return 1u;
    }
    const double r = v + 0.5;
    return r < 1.0 ? 1u : (uint64_t)r;
}

static double Median5(const double v[COST_RUNS]) {
    double tmp[COST_RUNS] = { v[0], v[1], v[2], v[3], v[4] };
    for (uint32_t i = 0u; i < COST_RUNS; ++i) {
        for (uint32_t j = i + 1u; j < COST_RUNS; ++j) {
            if (tmp[j] < tmp[i]) {
                const double t = tmp[i];
                tmp[i] = tmp[j];
                tmp[j] = t;
            }
        }
    }
    return tmp[COST_RUNS / 2u];
}

static uint32_t Fnv1aU32(const uint32_t *buf, uint32_t count) {
    uint32_t h = 2166136261u;
    for (uint32_t i = 0u; i < count; ++i) {
        const uint32_t v = buf[i];
        h ^= (v & 0xFFu);
        h *= 16777619u;
        h ^= ((v >> 8) & 0xFFu);
        h *= 16777619u;
        h ^= ((v >> 16) & 0xFFu);
        h *= 16777619u;
        h ^= ((v >> 24) & 0xFFu);
        h *= 16777619u;
    }
    return h;
}

static bool CompareU32(const uint32_t *a, const uint32_t *b, uint32_t count) {
    for (uint32_t i = 0u; i < count; ++i) {
        if (a[i] != b[i]) {
            return false;
        }
    }
    return true;
}

static void SeedU32(uint32_t *dst, uint32_t count, uint32_t seed) {
    for (uint32_t i = 0u; i < count; ++i) {
        dst[i] = seed + i * 5u;
    }
}

/// Exact dyadic IEEE-754 f32 values (0.5, 1.0, ..., 32.0 repeating) so y = 2.0 * x + 1.5 is
/// bit-identical across PPU VMX and SPU SIMD regardless of rounding mode.
static void SeedF32Dyadic(uint32_t *dst, uint32_t count) {
    uint32_t lut[64] = { 0 };
    for (uint32_t k = 0u; k < 64u; ++k) {
        const float f = 0.5f * (float)(k + 1u);
        uint32_t bits = 0u;
        memcpy(&bits, &f, sizeof(bits));
        lut[k] = bits;
    }
    for (uint32_t i = 0u; i < count; ++i) {
        dst[i] = lut[i & 63u];
    }
}

static void PpuScalarUpdate(const uint32_t *src, uint32_t *dst, uint32_t count) {
    for (uint32_t i = 0u; i < count; ++i) {
        dst[i] = src[i] * 3u + 7u;
    }
}

/// PPU 128-bit VMX SAXPY (y = 2.0f * x + 1.5f) over 16-byte-aligned float arrays.
static void PpuVmxSaxpy(const float *src, float *dst, uint32_t count) {
    static const alignas(16) float VA[4] = { 2.0f, 2.0f, 2.0f, 2.0f };
    static const alignas(16) float VB[4] = { 1.5f, 1.5f, 1.5f, 1.5f };
    const uint32_t nvec = count / 4u;
    if (nvec == 0u) {
        return;
    }
    uint64_t off = 0u;
    __asm__ volatile("lvx 2, 0, %2\n"
                     "lvx 3, 0, %3\n"
                     "mtctr %1\n"
                     "1:\n"
                     "lvx 0, %0, %4\n"
                     "vmaddfp 1, 0, 2, 3\n"
                     "stvx 1, %0, %5\n"
                     "addi %0, %0, 16\n"
                     "bdnz 1b\n"
                     : "+b"(off)
                     : "r"(nvec), "r"(VA), "r"(VB), "r"(src), "r"(dst)
                     : "ctr", "memory", "v0", "v1", "v2", "v3");
}

static void RecordMetric(const char *domain, const char *name, const char *unit, uint32_t bytes,
                         const double samples[COST_RUNS], double median, double mbps,
                         bool has_fnv1a, uint32_t fnv1a, bool ok) {
    CostMetric m = {
        .domain = domain,
        .name = name,
        .unit = unit,
        .bytes = bytes,
        .median = median,
        .sample_count = COST_RUNS,
        .mbps = mbps,
        .fs_per_byte = CostMbpsToFsPerByte(mbps),
        .fnv1a = fnv1a,
        .has_fnv1a = has_fnv1a,
        .ok = ok,
    };
    for (uint32_t i = 0u; i < COST_RUNS; ++i) {
        m.samples[i] = samples[i];
    }
    CostExportEmitMetricLine(SUITE, &m);
    if (g_cellcost.profile.metric_count < COST_METRICS_MAX) {
        g_cellcost.profile.metrics[g_cellcost.profile.metric_count++] = m;
    }
}

static void AddRate(const char *key_lisp, uint64_t fs_value) {
    if (fs_value == 0u || g_cellcost.profile.rate_count >= COST_RATES_MAX) {
        return;
    }
    g_cellcost.profile.rates[g_cellcost.profile.rate_count++] = (CostRate){
        .key_lisp = key_lisp,
        .fs_value = fs_value,
    };
}

static void AddProp(const char *model, const char *prop, uint64_t value) {
    if (value == 0u || g_cellcost.profile.prop_count >= COST_PROPS_MAX) {
        return;
    }
    g_cellcost.profile.props[g_cellcost.profile.prop_count++] = (CostModelProp){
        .model = model,
        .prop = prop,
        .value = value,
    };
}

static bool BeginCase(const char *name, bool needs_spu) {
    if (!g_cellcost.timing) {
        ReportSkip(SUITE, name, REPORT_REASON_ASKED, NOTIME_REASON);
        return false;
    }
    if (!ReportStart(SUITE, name)) {
        return false;
    }
    if (needs_spu && CoresDeterministic()) {
        ReportSkip(SUITE, name, REPORT_REASON_ASKED,
                   "the mode word deterministic asks for one thread of one core, and this case's "
                   "question is the Cell's SPUs, other processors");
        return false;
    }
    return true;
}

static bool SpuStartGroup(void) {
    if (g_cellcost.spu_up) {
        return true;
    }
    memset(g_cellcost.jobs, 0, sizeof(g_cellcost.jobs));
    memset((void *)g_cellcost.acks, 0, sizeof(g_cellcost.acks));
    const s32 init_rc = sysSpuInitialize(SPU_THREADS, 0);
    if (init_rc != 0 && (uint32_t)init_rc != COST_SPU_EBUSY) {
        return false;
    }
    if (sysSpuImageImport(&g_cellcost.image, amberlith_spu_elf, SPU_IMAGE_DIRECT) != 0) {
        return false;
    }
    static const char GNAME[] = "ambrcst";
    sysSpuThreadGroupAttribute gattr = { 0 };
    sysSpuThreadGroupAttributeInitialize(gattr);
    sysSpuThreadGroupAttributeName(gattr, GNAME);
    if (sysSpuThreadGroupCreate(&g_cellcost.group, SPU_THREADS, 100, &gattr) != 0) {
        return false;
    }
    static const char TNAME[] = "ambrct";
    const uint64_t shared_ea = (uint64_t)(uintptr_t)g_cellcost.jobs;
    for (uint32_t i = 0u; i < SPU_THREADS; ++i) {
        sysSpuThreadAttribute tattr = { 0 };
        sysSpuThreadAttributeInitialize(tattr);
        sysSpuThreadAttributeName(tattr, TNAME);
        sysSpuThreadArgument targ = { SPU_COMMAND_COST, shared_ea, (uint64_t)i, 0u };
        if (sysSpuThreadInitialize(&g_cellcost.threads[i], g_cellcost.group, i, &g_cellcost.image,
                                   &tattr, &targ) != 0) {
            (void)sysSpuThreadGroupDestroy(g_cellcost.group);
            return false;
        }
    }
    if (sysSpuThreadGroupStart(g_cellcost.group) != 0) {
        (void)sysSpuThreadGroupDestroy(g_cellcost.group);
        return false;
    }
    g_cellcost.spu_up = true;
    return true;
}

static bool SpuDispatch(uint32_t count, uint32_t cmd, uint64_t *wall_ticks,
                        uint32_t *max_dec_ticks) {
    if (!g_cellcost.spu_up || count == 0u || count > SPU_THREADS) {
        return false;
    }
    const uint32_t seq = g_cellcost.seq++;
    const uint32_t msg = (cmd << 24) | (seq & 0x00FFFFFFu);
    __asm__ volatile("sync" ::: "memory");
    const uint64_t t0 = NowTicks();
    for (uint32_t s = 0u; s < count; ++s) {
        if (sysSpuThreadWriteMb(g_cellcost.threads[s], msg) != 0) {
            return false;
        }
    }
    const uint64_t deadline = t0 + g_cellcost.timeout_ticks;
    for (uint32_t s = 0u; s < count; ++s) {
        while (g_cellcost.acks[s].seq != seq) {
            if (NowTicks() > deadline) {
                return false;
            }
        }
    }
    const uint64_t t1 = NowTicks();
    __asm__ volatile("lwsync" ::: "memory");
    uint32_t max_dec = 0u;
    for (uint32_t s = 0u; s < count; ++s) {
        if (g_cellcost.acks[s].status != 1u && cmd != SPU_COST_CMD_EXIT) {
            return false;
        }
        if (g_cellcost.acks[s].dec_ticks > max_dec) {
            max_dec = g_cellcost.acks[s].dec_ticks;
        }
    }
    if (wall_ticks != nullptr) {
        *wall_ticks = t1 - t0;
    }
    if (max_dec_ticks != nullptr) {
        *max_dec_ticks = max_dec;
    }
    return true;
}

static void SpuStopGroup(void) {
    if (!g_cellcost.spu_up) {
        return;
    }
    if (!SpuDispatch(SPU_THREADS, SPU_COST_CMD_EXIT, nullptr, nullptr)) {
        (void)sysSpuThreadGroupTerminate(g_cellcost.group, 0);
    }
    u32 cause = 0u;
    u32 status = 0u;
    (void)sysSpuThreadGroupJoin(g_cellcost.group, &cause, &status);
    (void)sysSpuThreadGroupDestroy(g_cellcost.group);
    (void)sysSpuImageClose(&g_cellcost.image);
    g_cellcost.spu_up = false;
}

static void ProbePpuTinyScalar(void) {
    static const char *const NAME = "PPU tiny scalar control (128 B) and 79.8 MHz timebase";
    if (!BeginCase(NAME, false)) {
        return;
    }
    uint32_t *const src = (uint32_t *)(g_cellcost.arena + ARENA_W1_SRC);
    uint32_t *const dst = (uint32_t *)(g_cellcost.arena + ARENA_W1_PPU);
    SeedU32(src, SPU_COST_W1_WORDS, 3u);
    for (uint32_t k = 0u; k < 16u; ++k) {
        PpuScalarUpdate(src, dst, SPU_COST_W1_WORDS);
    }
    double runs_ns[COST_RUNS] = { 0 };
    for (uint32_t r = 0u; r < COST_RUNS; ++r) {
        const uint64_t t0 = NowTicks();
        for (uint32_t k = 0u; k < COST_W1_PPU_BATCH; ++k) {
            PpuScalarUpdate(src, dst, SPU_COST_W1_WORDS);
        }
        const uint64_t t1 = NowTicks();
        runs_ns[r] = TicksToNs((double)(t1 - t0) / (double)COST_W1_PPU_BATCH);
    }
    const double med = Median5(runs_ns);
    const uint32_t hash = Fnv1aU32(dst, SPU_COST_W1_WORDS);
    const bool ok = g_cellcost.tb_hz > 0u && hash == COST_W1_EXPECT_FNV;
    RecordMetric("ppu", "ppu_tiny_scalar_128b", "ns", SPU_COST_W1_WORDS * 4u, runs_ns, med, 0.0,
                 true, hash, ok);
    char detail[256];
    snprintf(detail, sizeof(detail),
             "timebase=%llu Hz; 128 B scalar median %.2f ns (fnv1a 0x%08x, expected 0x%08x)",
             (unsigned long long)g_cellcost.tb_hz, med, (unsigned)hash,
             (unsigned)COST_W1_EXPECT_FNV);
    ReportCaseTimeFrom(SUITE, NAME, CHECK_EXACT, REPORT_FROM_SPEC, ok, detail, NsToUs(med));
}

static void ProbeSpuMailboxAndTinyDma(void) {
    static const char *const NAME = "SPU mailbox round-trip and 128 B MFC DMA offload latency";
    if (!BeginCase(NAME, true)) {
        return;
    }
    if (!SpuStartGroup()) {
        ReportSkip(SUITE, NAME, REPORT_REASON_UNAVAILABLE,
                   "sys_spu thread group could not be started");
        return;
    }
    uint32_t *const src = (uint32_t *)(g_cellcost.arena + ARENA_W1_SRC);
    uint32_t *const dst_ppu = (uint32_t *)(g_cellcost.arena + ARENA_W1_PPU);
    uint32_t *const dst_spu = (uint32_t *)(g_cellcost.arena + ARENA_W1_SPU);
    SeedU32(src, SPU_COST_W1_WORDS, 3u);
    PpuScalarUpdate(src, dst_ppu, SPU_COST_W1_WORDS);
    memset(dst_spu, 0, SPU_COST_W1_WORDS * 4u);

    g_cellcost.jobs[0] = (SpuCostJob){
        .src_ea = (uint64_t)(uintptr_t)src,
        .dst_ea = (uint64_t)(uintptr_t)dst_spu,
        .tile_start = 0u,
        .tile_count = 0u,
    };

    bool ok = SpuDispatch(1u, SPU_COST_CMD_TINY_128B, nullptr, nullptr);
    double wall_ns[COST_RUNS] = { 0 };
    double dec_ns[COST_RUNS] = { 0 };
    for (uint32_t r = 0u; r < COST_RUNS && ok; ++r) {
        uint64_t sum_wall = 0u;
        uint64_t sum_dec = 0u;
        for (uint32_t k = 0u; k < COST_W1_SPU_BATCH; ++k) {
            uint64_t wt = 0u;
            uint32_t dt = 0u;
            if (!SpuDispatch(1u, SPU_COST_CMD_TINY_128B, &wt, &dt)) {
                ok = false;
                break;
            }
            sum_wall += wt;
            sum_dec += dt;
        }
        if (ok) {
            wall_ns[r] = TicksToNs((double)sum_wall / (double)COST_W1_SPU_BATCH);
            dec_ns[r] = TicksToNs((double)sum_dec / (double)COST_W1_SPU_BATCH);
        }
    }
    const double med_wall = Median5(wall_ns);
    const double med_dec = Median5(dec_ns);
    const uint32_t hash = Fnv1aU32(dst_spu, SPU_COST_W1_WORDS);
    const bool parity = ok && CompareU32(dst_ppu, dst_spu, SPU_COST_W1_WORDS);
    RecordMetric("spu", "spu_tiny_offload_128b_wall", "ns", SPU_COST_W1_WORDS * 4u, wall_ns,
                 med_wall, 0.0, true, hash, parity);
    RecordMetric("spu", "spu_tiny_offload_128b_dec", "ns", SPU_COST_W1_WORDS * 4u, dec_ns, med_dec,
                 0.0, true, hash, parity);

    if (parity) {
        const double kick_ns = med_wall > med_dec ? (med_wall - med_dec) : med_wall;
        AddProp("cell-ppu", ":spu-mbox-kick-ns", RoundPosU64(kick_ns));
        AddProp("cell-spu", ":dispatch-overhead-ns", RoundPosU64(kick_ns));
        AddProp("cell-spu", ":mfc-setup-ns", RoundPosU64(med_dec));
        AddRate("(:spu :kick)", RoundPosU64(kick_ns * 1e6));
    }
    char detail[256];
    snprintf(detail, sizeof(detail),
             "128 B SPU offload wall=%.2f ns, dec=%.2f ns, parity=%s (fnv1a 0x%08x)", med_wall,
             med_dec, parity ? "ok" : "mismatch", (unsigned)hash);
    ReportCaseTimeFrom(SUITE, NAME, CHECK_EXACT, REPORT_FROM_SPEC, parity, detail,
                       NsToUs(med_wall));
}

static void ProbeSingleSpeAndDma16k(void) {
    static const char *const NAME = "1x SPE 16 KiB and 64 KiB MFC DMA and SIMD SAXPY vs PPU VMX";
    if (!BeginCase(NAME, true)) {
        return;
    }
    if (!SpuStartGroup()) {
        ReportSkip(SUITE, NAME, REPORT_REASON_UNAVAILABLE,
                   "sys_spu thread group could not be started");
        return;
    }
    uint32_t *const src = (uint32_t *)(g_cellcost.arena + ARENA_W2_SRC);
    uint32_t *const dst_spu = (uint32_t *)(g_cellcost.arena + ARENA_W2_SPU);
    uint32_t *const dst_ppu = (uint32_t *)(g_cellcost.arena + ARENA_W2_PPU);
    SeedF32Dyadic(src, COST_W2_FLOATS);
    memset(dst_spu, 0, SPU_COST_TILE_BYTES);
    memset(dst_ppu, 0, SPU_COST_TILE_BYTES);

    g_cellcost.jobs[0] = (SpuCostJob){
        .src_ea = (uint64_t)(uintptr_t)src,
        .dst_ea = (uint64_t)(uintptr_t)dst_spu,
        .tile_start = 0u,
        .tile_count = 1u,
    };

    /* 16 KiB single-MFC DMA round-trip (warmup + 5x runs) */
    bool ok = SpuDispatch(1u, SPU_COST_CMD_DMA_16K, nullptr, nullptr);
    double dma16_wall[COST_RUNS] = { 0 };
    double dma16_dec[COST_RUNS] = { 0 };
    for (uint32_t r = 0u; r < COST_RUNS && ok; ++r) {
        uint64_t wt = 0u;
        uint32_t dt = 0u;
        if (!SpuDispatch(1u, SPU_COST_CMD_DMA_16K, &wt, &dt)) {
            ok = false;
            break;
        }
        dma16_wall[r] = TicksToNs((double)wt);
        dma16_dec[r] = TicksToNs((double)dt);
    }
    const bool dma16_ok = ok && CompareU32(src, dst_spu, SPU_COST_DMA_16K_BYTES / 4u);

    /* 64 KiB 1x SPE SIMD SAXPY vs PPU VMX (warmup + 5x interleaved runs) */
    PpuVmxSaxpy((const float *)src, (float *)dst_ppu, COST_W2_FLOATS);
    if (ok) {
        ok = SpuDispatch(1u, SPU_COST_CMD_SIMD_64K, nullptr, nullptr);
    }
    double spu64_wall[COST_RUNS] = { 0 };
    double spu64_dec[COST_RUNS] = { 0 };
    double ppu64_ns[COST_RUNS] = { 0 };
    for (uint32_t r = 0u; r < COST_RUNS && ok; ++r) {
        memset(dst_spu, 0, SPU_COST_TILE_BYTES);
        uint64_t wt = 0u;
        uint32_t dt = 0u;
        if (!SpuDispatch(1u, SPU_COST_CMD_SIMD_64K, &wt, &dt)) {
            ok = false;
            break;
        }
        spu64_wall[r] = TicksToNs((double)wt);
        spu64_dec[r] = TicksToNs((double)dt);

        memset(dst_ppu, 0, SPU_COST_TILE_BYTES);
        __asm__ volatile("sync" ::: "memory");
        const uint64_t t0 = NowTicks();
        PpuVmxSaxpy((const float *)src, (float *)dst_ppu, COST_W2_FLOATS);
        const uint64_t t1 = NowTicks();
        ppu64_ns[r] = TicksToNs((double)(t1 - t0));
    }

    const double med_dma16_wall = Median5(dma16_wall);
    const double med_dma16_dec = Median5(dma16_dec);
    const double med_spu64_wall = Median5(spu64_wall);
    const double med_spu64_dec = Median5(spu64_dec);
    const double med_ppu64 = Median5(ppu64_ns);
    const uint32_t hash = Fnv1aU32(dst_spu, COST_W2_FLOATS);
    const bool parity = ok && dma16_ok && CompareU32(dst_spu, dst_ppu, COST_W2_FLOATS) &&
                        hash == COST_W2_EXPECT_FNV;
    const double dma16_mbps =
        med_dma16_dec > 0.0 ? (2.0 * (double)SPU_COST_DMA_16K_BYTES) / (med_dma16_dec * 1e-3) : 0.0;
    const double spu64_mbps =
        med_spu64_wall > 0.0 ? (2.0 * (double)SPU_COST_TILE_BYTES) / (med_spu64_wall * 1e-3) : 0.0;
    const double ppu64_mbps =
        med_ppu64 > 0.0 ? (2.0 * (double)SPU_COST_TILE_BYTES) / (med_ppu64 * 1e-3) : 0.0;

    RecordMetric("spu", "spu_mfc_dma_16k_wall", "ns", SPU_COST_DMA_16K_BYTES, dma16_wall,
                 med_dma16_wall, 0.0, false, 0u, dma16_ok);
    RecordMetric("spu", "spu_mfc_dma_16k_dec", "ns", SPU_COST_DMA_16K_BYTES, dma16_dec,
                 med_dma16_dec, dma16_mbps, false, 0u, dma16_ok);
    RecordMetric("spu", "spu_1spe_simd_64k_wall", "ns", SPU_COST_TILE_BYTES, spu64_wall,
                 med_spu64_wall, spu64_mbps, true, hash, parity);
    RecordMetric("spu", "spu_1spe_simd_64k_dec", "ns", SPU_COST_TILE_BYTES, spu64_dec,
                 med_spu64_dec, 0.0, true, hash, parity);
    RecordMetric("ppu", "ppu_vmx_simd_64k", "ns", SPU_COST_TILE_BYTES, ppu64_ns, med_ppu64,
                 ppu64_mbps, true, hash, parity);

    if (parity) {
        AddRate("(:spu :stream :xdr-1spe)", CostMbpsToFsPerByte(spu64_mbps));
    }
    char detail[256];
    snprintf(detail, sizeof(detail),
             "16K DMA=%.2f ns (%.0f MB/s); 64K 1xSPE=%.2f ns (%.0f MB/s) vs PPU VMX=%.2f ns",
             med_dma16_dec, dma16_mbps, med_spu64_wall, spu64_mbps, med_ppu64);
    ReportCaseTimeFrom(SUITE, NAME, CHECK_EXACT, REPORT_FROM_SPEC, parity, detail,
                       NsToUs(med_spu64_wall));
}

static void ProbeSixSpeStreaming2M(void) {
    static const char *const NAME = "6x SPE 2 MiB double-buffered XDR streaming vs PPU VMX";
    if (!BeginCase(NAME, true)) {
        return;
    }
    if (!SpuStartGroup()) {
        ReportSkip(SUITE, NAME, REPORT_REASON_UNAVAILABLE,
                   "sys_spu thread group could not be started");
        return;
    }
    uint32_t *const src = (uint32_t *)(g_cellcost.arena + ARENA_W3_SRC);
    uint32_t *const dst_spu = (uint32_t *)(g_cellcost.arena + ARENA_W3_SPU);
    uint32_t *const dst_ppu = (uint32_t *)(g_cellcost.arena + ARENA_W3_PPU);
    SeedF32Dyadic(src, COST_W3_FLOATS);
    memset(dst_spu, 0, COST_W3_BYTES);
    memset(dst_ppu, 0, COST_W3_BYTES);

    /* Partition 32 x 64 KiB tiles across 6 SPEs: SPEs 0..1 get 6 tiles, SPEs 2..5 get 5 tiles. */
    uint32_t cursor = 0u;
    for (uint32_t s = 0u; s < SPU_THREADS; ++s) {
        const uint32_t cnt = s < (SPU_COST_STREAM_TILES % SPU_THREADS)
                                 ? (SPU_COST_STREAM_TILES / SPU_THREADS + 1u)
                                 : (SPU_COST_STREAM_TILES / SPU_THREADS);
        g_cellcost.jobs[s] = (SpuCostJob){
            .src_ea = (uint64_t)(uintptr_t)src,
            .dst_ea = (uint64_t)(uintptr_t)dst_spu,
            .tile_start = cursor,
            .tile_count = cnt,
        };
        cursor += cnt;
    }

    /* Warmup */
    PpuVmxSaxpy((const float *)src, (float *)dst_ppu, COST_W3_FLOATS);
    bool ok = SpuDispatch(SPU_THREADS, SPU_COST_CMD_STREAM_2M, nullptr, nullptr);

    double spu2m_wall[COST_RUNS] = { 0 };
    double spu2m_dec[COST_RUNS] = { 0 };
    double ppu2m_ns[COST_RUNS] = { 0 };
    for (uint32_t r = 0u; r < COST_RUNS && ok; ++r) {
        memset(dst_spu, 0, COST_W3_BYTES);
        uint64_t wt = 0u;
        uint32_t dt = 0u;
        if (!SpuDispatch(SPU_THREADS, SPU_COST_CMD_STREAM_2M, &wt, &dt)) {
            ok = false;
            break;
        }
        spu2m_wall[r] = TicksToNs((double)wt);
        spu2m_dec[r] = TicksToNs((double)dt);

        memset(dst_ppu, 0, COST_W3_BYTES);
        __asm__ volatile("sync" ::: "memory");
        const uint64_t t0 = NowTicks();
        PpuVmxSaxpy((const float *)src, (float *)dst_ppu, COST_W3_FLOATS);
        const uint64_t t1 = NowTicks();
        ppu2m_ns[r] = TicksToNs((double)(t1 - t0));
    }

    const double med_spu_wall = Median5(spu2m_wall);
    const double med_spu_dec = Median5(spu2m_dec);
    const double med_ppu = Median5(ppu2m_ns);
    const uint32_t hash = Fnv1aU32(dst_spu, COST_W3_FLOATS);
    const bool parity = ok && CompareU32(dst_spu, dst_ppu, COST_W3_FLOATS) &&
                        hash == COST_W3_EXPECT_FNV;
    const double spu_mbps =
        med_spu_wall > 0.0 ? (2.0 * (double)COST_W3_BYTES) / (med_spu_wall * 1e-3) : 0.0;
    const double ppu_mbps = med_ppu > 0.0 ? (2.0 * (double)COST_W3_BYTES) / (med_ppu * 1e-3) : 0.0;

    RecordMetric("spu", "spu_6spe_stream_2m_wall", "ns", COST_W3_BYTES, spu2m_wall, med_spu_wall,
                 spu_mbps, true, hash, parity);
    RecordMetric("spu", "spu_6spe_stream_2m_dec", "ns", COST_W3_BYTES, spu2m_dec, med_spu_dec, 0.0,
                 true, hash, parity);
    RecordMetric("ppu", "ppu_vmx_stream_2m", "ns", COST_W3_BYTES, ppu2m_ns, med_ppu, ppu_mbps, true,
                 hash, parity);

    if (parity) {
        AddProp("cell-spu", ":xdr-effective-mbps", RoundPosU64(spu_mbps));
        AddProp("cell-ppu", ":xdr-stream-mbps", RoundPosU64(ppu_mbps));
        AddRate("(:spu :stream :xdr)", CostMbpsToFsPerByte(spu_mbps));
        AddRate("(:ppu :stream :xdr)", CostMbpsToFsPerByte(ppu_mbps));
    }
    char detail[256];
    snprintf(detail, sizeof(detail),
             "6xSPE 2 MiB=%.2f us (%.0f MB/s) vs PPU VMX=%.2f us (%.0f MB/s), fnv1a 0x%08x",
             med_spu_wall / 1000.0, spu_mbps, med_ppu / 1000.0, ppu_mbps, (unsigned)hash);
    ReportCaseTimeFrom(SUITE, NAME, CHECK_EXACT, REPORT_FROM_SPEC, parity, detail,
                       NsToUs(med_spu_wall));
}

static bool WaitRsxLabel(const volatile u32 *label_ptr, u32 expected) {
    const uint64_t deadline = NowTicks() + g_cellcost.timeout_ticks;
    while (*label_ptr != expected) {
        if (NowTicks() > deadline) {
            return false;
        }
    }
    return true;
}

static void ProbeRsxCopyAndGddr3Readback(void) {
    static const char *const NAME =
        "RSX NV0039 64 KiB local copy and clear vs PPU uncached GDDR3 readback";
    if (!BeginCase(NAME, false)) {
        return;
    }
    gcmContextData *const ctx = Ps3ScreenRsxContext();
    if (ctx == nullptr) {
        ReportSkip(SUITE, NAME, REPORT_REASON_UNAVAILABLE,
                   Ps3ScreenWhy()[0] != '\0' ? Ps3ScreenWhy()
                                             : "RSX context could not be initialised");
        return;
    }

    uint32_t *const rt0 = (uint32_t *)rsxMemalign(64u, 262144u);
    uint32_t *const rt_z = (uint32_t *)rsxMemalign(64u, 262144u);
    uint32_t *const rt_src = (uint32_t *)rsxMemalign(64u, SPU_COST_TILE_BYTES);
    uint32_t *const rt_dst = (uint32_t *)rsxMemalign(64u, SPU_COST_TILE_BYTES);
    uint32_t *const rt_wr = (uint32_t *)rsxMemalign(64u, SPU_COST_TILE_BYTES);
    uint32_t *const xdr_tmp = (uint32_t *)(g_cellcost.arena + ARENA_XDR_TMP);

    u32 off_rt0 = 0u;
    u32 off_rtz = 0u;
    u32 off_src = 0u;
    u32 off_dst = 0u;
    const bool alloc_ok = rt0 != nullptr && rt_z != nullptr && rt_src != nullptr &&
                          rt_dst != nullptr && rt_wr != nullptr &&
                          rsxAddressToOffset(rt0, &off_rt0) == 0 &&
                          rsxAddressToOffset(rt_z, &off_rtz) == 0 &&
                          rsxAddressToOffset(rt_src, &off_src) == 0 &&
                          rsxAddressToOffset(rt_dst, &off_dst) == 0;
    if (!alloc_ok) {
        if (rt_wr != nullptr) {
            rsxFree(rt_wr);
        }
        if (rt_dst != nullptr) {
            rsxFree(rt_dst);
        }
        if (rt_src != nullptr) {
            rsxFree(rt_src);
        }
        if (rt_z != nullptr) {
            rsxFree(rt_z);
        }
        if (rt0 != nullptr) {
            rsxFree(rt0);
        }
        ReportSkip(SUITE, NAME, REPORT_REASON_UNAVAILABLE,
                   "RSX VRAM buffers could not be allocated");
        return;
    }

    /* Write VRAM through volatile pointers so -O2 never lowers loops to memset/dcbz on uncached GDDR3. */
    volatile uint32_t *const vram_src_w = (volatile uint32_t *)rt_src;
    volatile uint32_t *const vram_dst_w = (volatile uint32_t *)rt_dst;
    volatile uint32_t *const vram_wr_w = (volatile uint32_t *)rt_wr;
    for (uint32_t i = 0u; i < COST_W2_FLOATS; ++i) {
        vram_src_w[i] = 0xAA000000u + i;
        vram_dst_w[i] = 0u;
        vram_wr_w[i] = 0u;
    }
    __asm__ volatile("sync" ::: "memory");

    gcmSurface surf = { 0 };
    surf.colorFormat = GCM_SURFACE_A8R8G8B8;
    surf.colorTarget = GCM_SURFACE_TARGET_0;
    for (uint32_t m = 0u; m < 4u; ++m) {
        surf.colorLocation[m] = GCM_LOCATION_RSX;
        surf.colorOffset[m] = off_rt0;
        surf.colorPitch[m] = 64u;
    }
    surf.colorPitch[0] = 256u * 4u;
    surf.depthFormat = GCM_SURFACE_ZETA_Z24S8;
    surf.depthLocation = GCM_LOCATION_RSX;
    surf.depthOffset = off_rtz;
    surf.depthPitch = 256u * 4u;
    surf.type = GCM_SURFACE_TYPE_LINEAR;
    surf.antiAlias = GCM_SURFACE_CENTER_1;
    surf.width = 256u;
    surf.height = 256u;

    volatile u32 *const label_ptr = gcmGetLabelAddress(COST_RSX_LABEL_IDX);
    *label_ptr = 0u;
    __asm__ volatile("sync" ::: "memory");

    /* Warmup: RSX clear + NV0039 64 KiB local-to-local copy + backend semaphore */
    rsxSetSurface(ctx, &surf);
    rsxSetScissor(ctx, 0u, 0u, 256u, 256u);
    rsxSetColorMask(ctx,
                    GCM_COLOR_MASK_R | GCM_COLOR_MASK_G | GCM_COLOR_MASK_B | GCM_COLOR_MASK_A);
    rsxSetColorMaskMrt(ctx, 0u);
    rsxSetClearColor(ctx, 0xFF224466u);
    rsxClearSurface(ctx, GCM_CLEAR_R | GCM_CLEAR_G | GCM_CLEAR_B | GCM_CLEAR_A);
    rsxSetTransferDataMode(ctx, GCM_TRANSFER_LOCAL_TO_LOCAL);
    rsxSetTransferDataFormat(ctx, 4096, 4096, 4096u, 16u, 1u, 1u);
    rsxSetTransferDataOffset(ctx, off_dst, off_src);
    const u32 warm_val = ++g_cellcost.rsx_label_val;
    rsxSetWriteBackendLabel(ctx, COST_RSX_LABEL_IDX, warm_val);
    rsxFlushBuffer(ctx);
    bool rsx_ok = WaitRsxLabel(label_ptr, warm_val);

    double copy_ns[COST_RUNS] = { 0 };
    double clear_copy_ns[COST_RUNS] = { 0 };
    double rb_ns[COST_RUNS] = { 0 };
    double wr_ns[COST_RUNS] = { 0 };

    for (uint32_t r = 0u; r < COST_RUNS && rsx_ok; ++r) {
        /* 1. NV0039 64 KiB local-to-local copy + backend label */
        const u32 v1 = ++g_cellcost.rsx_label_val;
        const uint64_t c0 = NowTicks();
        rsxSetTransferDataMode(ctx, GCM_TRANSFER_LOCAL_TO_LOCAL);
        rsxSetTransferDataFormat(ctx, 4096, 4096, 4096u, 16u, 1u, 1u);
        rsxSetTransferDataOffset(ctx, off_dst, off_src);
        rsxSetWriteBackendLabel(ctx, COST_RSX_LABEL_IDX, v1);
        rsxFlushBuffer(ctx);
        rsx_ok = WaitRsxLabel(label_ptr, v1);
        const uint64_t c1 = NowTicks();
        if (!rsx_ok) {
            break;
        }
        copy_ns[r] = TicksToNs((double)(c1 - c0));

        /* 2. RSX 256x256 clear + NV0039 64 KiB local-to-local copy + backend label */
        const u32 v2 = ++g_cellcost.rsx_label_val;
        const uint64_t f0 = NowTicks();
        rsxSetSurface(ctx, &surf);
        rsxSetClearColor(ctx, 0xFF224466u);
        rsxClearSurface(ctx, GCM_CLEAR_R | GCM_CLEAR_G | GCM_CLEAR_B | GCM_CLEAR_A);
        rsxSetTransferDataMode(ctx, GCM_TRANSFER_LOCAL_TO_LOCAL);
        rsxSetTransferDataFormat(ctx, 4096, 4096, 4096u, 16u, 1u, 1u);
        rsxSetTransferDataOffset(ctx, off_dst, off_src);
        rsxSetWriteBackendLabel(ctx, COST_RSX_LABEL_IDX, v2);
        rsxFlushBuffer(ctx);
        rsx_ok = WaitRsxLabel(label_ptr, v2);
        const uint64_t f1 = NowTicks();
        if (!rsx_ok) {
            break;
        }
        clear_copy_ns[r] = TicksToNs((double)(f1 - f0));

        /* 3. Direct uncached PPU 64 KiB GDDR3 readback + 64 KiB GDDR3 writeback (no memcpy/dcbz!) */
        const volatile uint32_t *const vram_src = (const volatile uint32_t *)rt_src;
        volatile uint32_t *const vram_wr = (volatile uint32_t *)rt_wr;
        const uint64_t rb0 = NowTicks();
        for (uint32_t i = 0u; i < COST_W2_FLOATS; ++i) {
            xdr_tmp[i] = vram_src[i];
        }
        const uint64_t rb1 = NowTicks();
        for (uint32_t i = 0u; i < COST_W2_FLOATS; ++i) {
            vram_wr[i] = xdr_tmp[i];
        }
        __asm__ volatile("sync" ::: "memory");
        const uint64_t wr1 = NowTicks();
        rb_ns[r] = TicksToNs((double)(rb1 - rb0));
        wr_ns[r] = TicksToNs((double)(wr1 - rb1));
    }

    /* Verify bit-exact NV0039 copy and PPU GDDR3 readback against expected pattern */
    bool parity = rsx_ok;
    const volatile uint32_t *const dst_v = (const volatile uint32_t *)rt_dst;
    uint32_t copy_hash = 0u;
    if (rsx_ok) {
        for (uint32_t i = 0u; i < COST_W2_FLOATS; ++i) {
            const uint32_t expect = 0xAA000000u + i;
            if (xdr_tmp[i] != expect) {
                parity = false;
                break;
            }
        }
        /* Sample first, middle, and last words directly from NV0039 destination in GDDR3 */
        if (dst_v[0] != 0xAA000000u || dst_v[COST_W2_FLOATS / 2u] != (0xAA000000u + COST_W2_FLOATS / 2u) ||
            dst_v[COST_W2_FLOATS - 1u] != (0xAA000000u + COST_W2_FLOATS - 1u)) {
            parity = false;
        }
        copy_hash = Fnv1aU32(xdr_tmp, COST_W2_FLOATS);
    }

    rsxFree(rt_wr);
    rsxFree(rt_dst);
    rsxFree(rt_src);
    rsxFree(rt_z);
    rsxFree(rt0);

    const double med_copy = Median5(copy_ns);
    const double med_clear_copy = Median5(clear_copy_ns);
    const double med_rb = Median5(rb_ns);
    const double med_wr = Median5(wr_ns);
    const double copy_mbps =
        med_copy > 0.0 ? (double)SPU_COST_TILE_BYTES / (med_copy * 1e-3) : 0.0;
    const double rb_mbps = med_rb > 0.0 ? (double)SPU_COST_TILE_BYTES / (med_rb * 1e-3) : 0.0;
    const double wr_mbps = med_wr > 0.0 ? (double)SPU_COST_TILE_BYTES / (med_wr * 1e-3) : 0.0;

    g_cellcost.profile.gpu_ok = parity;
    RecordMetric("rsx", "rsx_nv0039_copy_64k", "ns", SPU_COST_TILE_BYTES, copy_ns, med_copy,
                 copy_mbps, true, copy_hash, parity);
    RecordMetric("rsx", "rsx_clear_nv0039_64k", "ns", SPU_COST_TILE_BYTES, clear_copy_ns,
                 med_clear_copy, 0.0, true, copy_hash, parity);
    RecordMetric("ppu", "ppu_gddr3_readback_64k", "ns", SPU_COST_TILE_BYTES, rb_ns, med_rb,
                 rb_mbps, true, copy_hash, parity);
    RecordMetric("ppu", "ppu_gddr3_write_64k", "ns", SPU_COST_TILE_BYTES, wr_ns, med_wr, wr_mbps,
                 false, 0u, parity);

    if (parity) {
        AddProp("cell-ppu", ":gddr3-read-mbps", RoundPosU64(rb_mbps));
        AddProp("cell-ppu", ":gddr3-write-mbps", RoundPosU64(wr_mbps));
        AddProp("rsx-nv47", ":ppu-gddr3-read-mbps", RoundPosU64(rb_mbps));
        AddProp("rsx-nv47", ":ppu-gddr3-write-mbps", RoundPosU64(wr_mbps));
        AddProp("rsx-nv47", ":dma-setup-ns", RoundPosU64(med_copy));
        AddProp("rsx-nv47", ":fifo-submit-ns", RoundPosU64(med_copy));
        AddRate("(:ppu :read :gddr3)", CostMbpsToFsPerByte(rb_mbps));
        AddRate("(:ppu :write :gddr3)", CostMbpsToFsPerByte(wr_mbps));
        AddRate("(:rsx :copy :gddr3)", CostMbpsToFsPerByte(copy_mbps));
    }
    char detail[256];
    snprintf(detail, sizeof(detail),
             "NV0039 64K=%.2f us (%.0f MB/s), clear+copy=%.2f us; PPU GDDR3 rb=%.2f us (%.2f MB/s), "
             "wr=%.2f us (%.0f MB/s)%s",
             med_copy / 1000.0, copy_mbps, med_clear_copy / 1000.0, med_rb / 1000.0, rb_mbps,
             med_wr / 1000.0, wr_mbps, rsx_ok ? "" : "; RSX label wait timed out");
    ReportCaseTimeFrom(SUITE, NAME, CHECK_EXACT, REPORT_FROM_SPEC, parity, detail,
                       NsToUs(med_copy));
}

static void ExportFiles(void) {
    if (!g_cellcost.timing || g_cellcost.run_dir[0] == '\0' ||
        g_cellcost.profile.metric_count == 0u) {
        return;
    }
    char json_path[RUNNER_PATH_MAX + 32u];
    char lisp_path[RUNNER_PATH_MAX + 48u];
    const int jn =
        snprintf(json_path, sizeof(json_path), "%s/cost_profile.json", g_cellcost.run_dir);
    const int ln =
        snprintf(lisp_path, sizeof(lisp_path), "%s/xspe-cost-ps3-cell.lisp", g_cellcost.run_dir);
    const bool j_ok =
        jn > 0 && (size_t)jn < sizeof(json_path) && CostExportWriteJson(json_path, &g_cellcost.profile);
    const bool l_ok =
        ln > 0 && (size_t)ln < sizeof(lisp_path) && CostExportWriteLisp(lisp_path, &g_cellcost.profile);
    ReportNote("cellcost: exported drop-in calibration files in run folder "
               "(cost_profile.json=%s, xspe-cost-ps3-cell.lisp=%s)",
               j_ok ? "ok" : "failed", l_ok ? "ok" : "failed");
}

void RunPs3CellCost(void) {
    g_cellcost.tb_hz = sysGetTimebaseFrequency();
    if (g_cellcost.tb_hz == 0u) {
        g_cellcost.tb_hz = 79800000u;
    }
    g_cellcost.timeout_ticks = g_cellcost.tb_hz * COST_TIMEOUT_SEC;
    g_cellcost.profile = (CostProfile){
        .target = COST_TARGET_CELL,
        .slug = "ps3-cell",
        .hardware_model = "Cell Broadband Engine (PPE + 6x SPE + RSX)",
        .driver = "lv2",
        .amberlith_version = AMBERLITH_VERSION,
        .timebase_hz = g_cellcost.tb_hz,
        .cpu_cores = 2u,
        .spu_cores = SPU_THREADS,
        .gpu_ok = false,
    };

    if (g_cellcost.timing) {
        g_cellcost.arena = (uint8_t *)memalign(65536u, ARENA_BYTES);
        if (g_cellcost.arena == nullptr) {
            ReportNote("cellcost: memalign(%zu) failed; skipping hardware cost probes", ARENA_BYTES);
            return;
        }
    }

    ProbePpuTinyScalar();
    ProbeSpuMailboxAndTinyDma();
    ProbeSingleSpeAndDma16k();
    ProbeSixSpeStreaming2M();
    SpuStopGroup();
    ProbeRsxCopyAndGddr3Readback();
    ExportFiles();

    free(g_cellcost.arena);
    g_cellcost.arena = nullptr;
}
