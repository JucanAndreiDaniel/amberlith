// SPDX-FileCopyrightText: Copyright 2026 Amberlith contributors
// SPDX-License-Identifier: GPL-3.0-or-later

/* Android's part of the cost probes (`soccost`, source/soccost.h): its machine's names from the
 * system properties, and what only Android has, run between the shared probes: Adreno's KGSL
 * before the Vulkan case, the Hexagon DSP through FastRPC and NNAPI's accelerators after it, and
 * the display's refresh rate and AAudio's bursts last. */

#define _GNU_SOURCE

#include "soccost_android.h"

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <linux/ioctl.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/system_properties.h>
#include <unistd.h>

#include "report.h"
#include "runner.h"
#include "soccost.h"

static struct {
    char run_dir[RUNNER_PATH_MAX];
    float display_refresh_hz;
    bool has_kgsl;
    bool has_fastrpc;
    bool has_nnapi;
} g_android;

void AndroidSocCostSetContext(const char *run_dir, float display_refresh_hz) {
    memset(&g_android, 0, sizeof(g_android));
    if (run_dir != NULL) {
        snprintf(g_android.run_dir, sizeof(g_android.run_dir), "%s", run_dir);
    }
    g_android.display_refresh_hz = display_refresh_hz;
}

static bool ReadSysprop(const char *key, char *out, size_t out_size) {
    char tmp[PROP_VALUE_MAX];
    memset(tmp, 0, sizeof(tmp));
    const int n = __system_property_get(key, tmp);
    if (n > 0) {
        SocCostSanitizeToken(tmp);
        snprintf(out, out_size, "%s", tmp);
        return true;
    }
    if (out_size > 0u) {
        out[0] = '\0';
    }
    return false;
}

static void Identify(char *soc, size_t soc_size, char *platform, size_t platform_size,
                     char *hardware, size_t hardware_size) {
    ReadSysprop("ro.soc.model", soc, soc_size);
    ReadSysprop("ro.board.platform", platform, platform_size);
    ReadSysprop("ro.hardware", hardware, hardware_size);
}

/* ---- Subsystem 2: Adreno KGSL (the shared Vulkan probe is source/soccost.c's) ---- */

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

        const uint64_t s0 = SocCostNowNs();
        if (ioctl(kfd, SOC_IOCTL_KGSL_GPU_CMD, &cmd) != 0) {
            ok = false;
            break;
        }
        const uint64_t s1 = SocCostNowNs();

        struct soc_kgsl_wait wt = { dc.drawctxt_id, cmd.timestamp, 2000u };
        const uint64_t w0 = SocCostNowNs();
        if (ioctl(kfd, SOC_IOCTL_KGSL_WAIT, &wt) != 0) {
            ok = false;
            break;
        }
        const uint64_t w1 = SocCostNowNs();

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

    g_android.has_kgsl = true;
    SocCostGpuOk();
    const double sub_med = SocCostMedianN(sub_all, N);
    const double sub_max = SocCostMaxN(sub_all, N);
    const double wt_med = SocCostMedianN(wt_all, N);
    const double wt_max = SocCostMaxN(wt_all, N);
    double sub5[SOC_RUNS], wt5[SOC_RUNS];
    for (uint32_t i = 0u; i < SOC_RUNS; ++i) {
        sub5[i] = sub_all[i * 4u];
        wt5[i] = wt_all[i * 4u];
    }

    SocCostRecordMetric("gpu", "kgsl_gpu_command_submit", "ns", 4u, sub5, SOC_RUNS, sub_med, 0.0, false,
                 0u, true, NULL);
    SocCostRecordMetric("gpu", "kgsl_wait_timestamp", "ns", 0u, wt5, SOC_RUNS, wt_med, 0.0, false, 0u,
                 true, NULL);
    SocCostAddProp("adreno", ":kgsl-submit-ns", SocCostRoundPosU64(sub_med));
    SocCostAddProp("adreno", ":kgsl-wait-ns", SocCostRoundPosU64(wt_med));
    SocCostAddApiCall("adreno", "IOCTL_KGSL_GPU_COMMAND", "issue", SocCostRoundPosU64(sub_med), SocCostRoundPosU64(sub_max));
    SocCostAddApiCall("adreno", "IOCTL_KGSL_DEVICE_WAITTIMESTAMP_CTXTID", "sync", SocCostRoundPosU64(wt_med),
               SocCostRoundPosU64(wt_max));
    SocCostAddRate("(:submit :handle)", SocCostRoundPosU64(sub_med) * 1000000ULL);
    SocCostAddRate("(:gpu :wait)", SocCostRoundPosU64(wt_med) * 1000000ULL);

    char detail[192];
    snprintf(detail, sizeof(detail), "KGSL submit=%.1f us (max %.1f us), wait=%.1f us (max %.1f us)",
             sub_med / 1000.0, sub_max / 1000.0, wt_med / 1000.0, wt_max / 1000.0);
    ReportCaseTimeFrom(SOC_SUITE, NAME, CHECK_EXACT, REPORT_FROM_SPEC, true, detail,
                       SocCostNsToUs(sub_med + wt_med));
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
                const uint64_t t0 = SocCostNowNs();
                (void)ioctl(open_fd, SOC_FASTRPC_IOCTL_GET_DSP_INFO, &cap);
                const uint64_t t1 = SocCostNowNs();
                info_samples[r] = (double)(t1 - t0);
            }
        } else {
            ioctl_err = errno;
            uint32_t info_arg = 0u;
            if (ioctl(open_fd, SOC_ADSPRPC_IOCTL_GETINFO, &info_arg) == 0) {
                ioctl_ok = true;
                dsp_cap = info_arg;
                for (uint32_t r = 0u; r < SOC_RUNS; ++r) {
                    const uint64_t t0 = SocCostNowNs();
                    (void)ioctl(open_fd, SOC_ADSPRPC_IOCTL_GETINFO, &info_arg);
                    const uint64_t t1 = SocCostNowNs();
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
        g_android.has_fastrpc = true;
        const double med = SocCostMedianN(info_samples, SOC_RUNS);
        const double p99 = SocCostMaxN(info_samples, SOC_RUNS);
        SocCostRecordMetric("npu_dsp", "fastrpc_get_dsp_info", "ns", 0u, info_samples, SOC_RUNS, med, 0.0,
                     false, 0u, true, "apicall:fastrpc:FASTRPC_IOCTL_GET_DSP_INFO:cpu");
        SocCostAddApiCall("fastrpc", "FASTRPC_IOCTL_GET_DSP_INFO", "sync", SocCostRoundPosU64(med),
                   SocCostRoundPosU64(p99));
        SocCostAddProp("hexagon-cdsp", ":fastrpc-info-ns", SocCostRoundPosU64(med));
        char detail[192];
        snprintf(detail, sizeof(detail), "%s (%s) ioctl=%.1f us, lib=%s, cap=0x%x", found_node,
                 open_mode, med / 1000.0, loaded_lib, (unsigned)dsp_cap);
        ReportCaseTimeFrom(SOC_SUITE, NAME, CHECK_EXACT, REPORT_FROM_SPEC, true, detail, SocCostNsToUs(med));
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
                const uint64_t t0 = SocCostNowNs();
                rc = nn->exec_set_in(ex, 0, NULL, a, N * sizeof(float));
                if (rc == 0) rc = nn->exec_set_in(ex, 1, NULL, b, N * sizeof(float));
                if (rc == 0) rc = nn->exec_set_out(ex, 0, NULL, c, N * sizeof(float));
                if (rc == 0) rc = nn->exec_compute(ex);
                const uint64_t t1 = SocCostNowNs();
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
                const uint64_t t0 = SocCostNowNs();
                rc = nn->exec_set_in(ex, 0, NULL, in_x, M * K * sizeof(float));
                if (rc == 0) rc = nn->exec_set_out(ex, 0, NULL, out_y, M * N * sizeof(float));
                if (rc == 0) rc = nn->exec_compute(ex);
                const uint64_t t1 = SocCostNowNs();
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

    g_android.has_nnapi = true;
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
        SocCostSanitizeToken(clean_name);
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
            const double med = SocCostMedianN(add_s, SOC_RUNS);
            const double p99 = SocCostMaxN(add_s, SOC_RUNS);
            char mname[64];
            snprintf(mname, sizeof(mname), "nnapi_%s_%u_add_64k", tag, (unsigned)i);
            SocCostRecordMetric("npu_dsp", mname, "ns", 65536u, add_s, SOC_RUNS, med,
                         med > 0.0 ? 65536.0 / (med * 1e-3) : 0.0, false, 0u, true, NULL);
            if (dtype == SOC_NN_DEV_ACCEL) {
                SocCostAddProp("hexagon-cdsp", ":nnapi-add-ns", SocCostRoundPosU64(med));
                SocCostAddApiCall("nnapi", "ANeuralNetworksExecution_compute_add", "work", SocCostRoundPosU64(med),
                           SocCostRoundPosU64(p99));
            }
            any_bench = true;
        }
        if (BenchNnapiGemm(&nn, dev, gemm_s, &gemm_rc)) {
            const double med = SocCostMedianN(gemm_s, SOC_RUNS);
            const double p99 = SocCostMaxN(gemm_s, SOC_RUNS);
            char mname[64];
            snprintf(mname, sizeof(mname), "nnapi_%s_%u_gemm_64x64", tag, (unsigned)i);
            SocCostRecordMetric("npu_dsp", mname, "ns", 16384u, gemm_s, SOC_RUNS, med, 0.0, false, 0u,
                         true, NULL);
            if (dtype == SOC_NN_DEV_ACCEL) {
                SocCostAddProp("hexagon-cdsp", ":nnapi-gemm-ns", SocCostRoundPosU64(med));
                SocCostAddApiCall("nnapi", "ANeuralNetworksExecution_compute_gemm", "work", SocCostRoundPosU64(med),
                           SocCostRoundPosU64(p99));
            }
            any_bench = true;
        }
    }

    ReportNote("soccost.nnapi: count=%u; accelerators=%u; gpus=%u; devices=[%s]",
               (unsigned)dev_count, (unsigned)accel_count, (unsigned)gpu_count, dev_summary);
    SocCostAddProp("hexagon-cdsp", ":nnapi-device-count", dev_count);
    if (accel_count > 0u) {
        SocCostAddProp("hexagon-cdsp", ":nnapi-accel-count", accel_count);
    }

    char detail[256];
    snprintf(detail, sizeof(detail), "devices=%u (accel=%u, gpu=%u): %s", (unsigned)dev_count,
             (unsigned)accel_count, (unsigned)gpu_count, dev_summary);
    ReportCaseTimeFrom(SOC_SUITE, NAME, CHECK_EXACT, REPORT_FROM_SPEC, any_bench || dev_count > 0u,
                       detail, 0u);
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
    double hz = (double)g_android.display_refresh_hz;
    if (hz > 1.0 && hz < 1000.0) {
        double s[1] = { hz };
        SocCostRecordMetric("window_display", "display_refresh_hz", "hz", 0u, s, 1u, hz, 0.0, false, 0u,
                     true, NULL);
        const double frame_ns = 1e9 / hz;
        double fn[1] = { frame_ns };
        SocCostRecordMetric("window_display", "display_vsync_period_ns", "ns", 0u, fn, 1u, frame_ns, 0.0,
                     false, 0u, true, "hostisa:android-surface:source:vsync:latch");
        SocCostAddProp("android-surface", ":refresh-hz", SocCostRoundPosU64(hz));
        SocCostAddProp("android-surface", ":vsync-period-ns", SocCostRoundPosU64(frame_ns));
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
                        SocCostRecordMetric("audio", "audio_aaudio_burst_ns", "ns",
                                     (uint32_t)frames_per_burst, bs, 1u, burst_ns, 0.0, false, 0u,
                                     true, NULL);
                        SocCostAddProp("android-audio", ":sample-rate-hz", (uint64_t)sample_rate);
                        SocCostAddProp("android-audio", ":frames-per-burst", (uint64_t)frames_per_burst);
                        SocCostAddProp("android-audio", ":burst-ns", SocCostRoundPosU64(burst_ns));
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


static void AfterVulkan(void) {
    ProbeDspFastrpc();
    ProbeNpuNnapi();
}

static void DriverLabel(char *out, size_t out_size, bool has_vulkan) {
    snprintf(out, out_size, "%s%s%s%s", g_android.has_kgsl ? "kgsl" : "android",
             has_vulkan ? "+vulkan" : "", g_android.has_fastrpc ? "+fastrpc" : "",
             g_android.has_nnapi ? "+nnapi" : "");
}

static const SocCostPlatform ANDROID_PLATFORM = {
    .target = COST_TARGET_ANDROID,
    .slug_prefix = "android",
    .cpu_model = "a64",
    .cpu_model_from = NULL,
    .memory = "lpddr",
    .contend_model = "soc-bus",
    .api_platform = "android",
    .vulkan_library = "libvulkan.so",
    .storage_in_run_dir = false,
    .identify = Identify,
    .before_vulkan = ProbeGpuKgslDirect,
    .after_vulkan = AfterVulkan,
    .last = ProbeDisplayAndAudio,
    .driver_label = DriverLabel,
};

void RunAndroidSocCost(void) {
    SocCostRun(&ANDROID_PLATFORM, g_android.run_dir);
}
