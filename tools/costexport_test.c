// SPDX-FileCopyrightText: Copyright 2026 Amberlith contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "costexport.h"

static char g_last_line[2048];

size_t ReportEscape(char *out, size_t out_size, const char *text) {
    if (out == NULL || out_size == 0u) {
        return 0u;
    }
    const int n = snprintf(out, out_size, "%s", text != NULL ? text : "");
    return n > 0 ? ((size_t)n < out_size ? (size_t)n : out_size - 1u) : 0u;
}

void ReportLine(const char *line) {
    snprintf(g_last_line, sizeof(g_last_line), "%s", line != NULL ? line : "");
}

static void Fail(const char *msg) {
    fprintf(stderr, "costexport_test: %s\n", msg);
    exit(1);
}

static char *ReadWhole(const char *path) {
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        Fail("could not open written file");
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        Fail("fseek failed");
    }
    const long len = ftell(f);
    if (len < 0) {
        fclose(f);
        Fail("ftell failed");
    }
    rewind(f);
    char *buf = (char *)malloc((size_t)len + 1u);
    if (buf == NULL) {
        fclose(f);
        Fail("malloc failed");
    }
    if (fread(buf, 1u, (size_t)len, f) != (size_t)len) {
        free(buf);
        fclose(f);
        Fail("fread failed");
    }
    buf[len] = '\0';
    fclose(f);
    return buf;
}

static void CheckParensBalanced(const char *lisp) {
    int depth = 0;
    bool in_str = false;
    bool esc = false;
    for (const char *p = lisp; *p != '\0'; ++p) {
        if (*p == '\n') {
            continue;
        }
        if (in_str) {
            if (esc) {
                esc = false;
            } else if (*p == '\\') {
                esc = true;
            } else if (*p == '"') {
                in_str = false;
            }
            continue;
        }
        if (*p == ';') {
            while (*p != '\0' && *p != '\n') {
                ++p;
            }
            if (*p == '\0') {
                break;
            }
            continue;
        }
        if (*p == '"') {
            in_str = true;
        } else if (*p == '(') {
            ++depth;
        } else if (*p == ')') {
            --depth;
            if (depth < 0) {
                Fail("unbalanced ')' in generated Lisp");
            }
        }
    }
    if (depth != 0 || in_str) {
        Fail("unclosed paren or string in generated Lisp");
    }
}

int main(void) {
    char slug[64];
    if (CostExportSlug(slug, sizeof(slug), "PS3 / Cell BE!!") == 0u ||
        strcmp(slug, "ps3-cell-be") != 0) {
        Fail("CostExportSlug failed normal case");
    }
    if (CostExportSlug(slug, sizeof(slug), "///") == 0u || strcmp(slug, "device") != 0) {
        Fail("CostExportSlug failed empty fallback");
    }
    if (CostMbpsToFsPerByte(1000.0) != 1000000u || CostMbpsToFsPerByte(0.0) != 0u) {
        Fail("CostMbpsToFsPerByte failed");
    }

    /* The x86 cost model each core takes, as xspe's XSPE_COST_CPU=auto takes it: the Steam Deck's
     * VanGogh (Zen 2), a Ryzen 5 7500F (Zen 4), a Ryzen 7 5825U (Zen 3), an i5-9400 (Coffee
     * Lake), a Raptor Lake, and a Haswell and a VIA, which no xspe model is of */
    static const struct {
        const char *vendor;
        uint32_t family;
        uint32_t model;
        const char *want;
    } X86[] = {
        { "AuthenticAMD", 0x17u, 0x90u, "znver2" }, { "AuthenticAMD", 0x19u, 0x61u, "znver4" },
        { "AuthenticAMD", 0x19u, 0x50u, "znver3" }, { "GenuineIntel", 6u, 0x9eu, "skl" },
        { "GenuineIntel", 6u, 0xb7u, "rpl" },       { "AuthenticAMD", 0x17u, 0x18u, "znver1" },
        { "AuthenticAMD", 0x1au, 0x44u, "znver5" }, { "GenuineIntel", 6u, 0x3cu, "generic-cpu" },
        { "CentaurHauls", 6u, 0x0fu, "generic-cpu" },
    };
    for (size_t i = 0u; i < sizeof(X86) / sizeof(X86[0]); ++i) {
        char from[192];
        const char *got = CostExportX86Model(X86[i].vendor, X86[i].family, X86[i].model, from,
                                             sizeof(from));
        if (got == NULL || strcmp(got, X86[i].want) != 0 || strstr(from, X86[i].vendor) == NULL) {
            fprintf(stderr, "%s family 0x%x model 0x%x: %s (%s), want %s\n", X86[i].vendor,
                    (unsigned)X86[i].family, (unsigned)X86[i].model, got != NULL ? got : "NULL",
                    from, X86[i].want);
            Fail("CostExportX86Model gave another model");
        }
    }

    /* Verify synced xspe cost-manifest tables compiled into every Amberlith executable */
    if (strcmp(CostExportManifestSchema(), "xspe-cost-manifest-v1") != 0 ||
        CostExportManifestDomainCount() < 10u || CostExportManifestProbeCount() < 50u) {
        Fail("CostExportManifest metadata unexpected");
    }
    if (CostExportManifestFindDomain("fastrpc") == NULL ||
        CostExportManifestFindDomain("media") == NULL ||
        CostExportManifestFindDomain("contend") == NULL) {
        Fail("CostExportManifestFindDomain failed");
    }
    const CostManifestProbeSpec *fastrpc_probe =
        CostExportManifestFindProbe("apicall:fastrpc:FASTRPC_IOCTL_INVOKE:cpu");
    if (fastrpc_probe == NULL || strcmp(fastrpc_probe->domain, "fastrpc") != 0) {
        Fail("CostExportManifestFindProbe missed Hexagon FastRPC probe");
    }
    const CostManifestProbeSpec *spu_probe =
        CostExportManifestFindProbe("cost_model:cell-spu:prop:dispatch-overhead-ns");
    if (spu_probe == NULL || strcmp(spu_probe->domain, "spu") != 0) {
        Fail("CostExportManifestFindProbe missed Cell SPU probe");
    }

    CostProfile p;
    memset(&p, 0, sizeof(p));
    p.target = COST_TARGET_CELL;
    p.slug = "ps3-cell";
    p.hardware_model = "Cell Broadband Engine (PPE + 6x SPE + RSX)";
    p.driver = "lv2";
    p.amberlith_version = "1.32.0";
    p.timebase_hz = 79800000u;
    p.cpu_cores = 2u;
    p.spu_cores = 6u;
    p.gpu_ok = true;
    p.metric_count = 1u;
    p.metrics[0] = (CostMetric){
        .domain = "spu",
        .name = "spu_6spe_stream_2m_wall",
        .unit = "ns",
        .bytes = 2097152u,
        .median = 360037.59,
        .samples = { 364548.87, 360037.59, 360914.79, 351942.36, 359423.56 },
        .sample_count = 5u,
        .mbps = 11650.0,
        .fs_per_byte = CostMbpsToFsPerByte(11650.0),
        .fnv1a = 0x6b729dc5u,
        .has_fnv1a = true,
        .ok = true,
    };
    p.rate_count = 2u;
    p.rates[0] = (CostRate){ "(:spu :stream :xdr)", CostMbpsToFsPerByte(11650.0) };
    p.rates[1] = (CostRate){ "(:ppu :read :gddr3)", CostMbpsToFsPerByte(7.63) };
    p.prop_count = 2u;
    p.props[0] = (CostModelProp){ "cell-spu", ":xdr-effective-mbps", 11650u };
    p.props[1] = (CostModelProp){ "cell-ppu", ":gddr3-read-mbps", 8u };

    CostExportEmitMetricLine("cellcost", &p.metrics[0]);
    if (strstr(g_last_line, "\"type\":\"metric\"") == NULL ||
        strstr(g_last_line, "\"suite\":\"cellcost\"") == NULL ||
        strstr(g_last_line, "\"metric\":\"spu_6spe_stream_2m_wall\"") == NULL ||
        strstr(g_last_line, "\"fnv1a\":\"0x6b729dc5\"") == NULL) {
        Fail("CostExportEmitMetricLine output missing expected fields");
    }

    const char *json_path = "build-host/test-cost-profile.json";
    const char *lisp_path = "build-host/test-xspe-cost-ps3-cell.lisp";
    if (!CostExportWriteJson(json_path, &p)) {
        Fail("CostExportWriteJson failed");
    }
    if (!CostExportWriteLisp(lisp_path, &p)) {
        Fail("CostExportWriteLisp failed");
    }

    char *json = ReadWhole(json_path);
    char *lisp = ReadWhole(lisp_path);
    if (strstr(json, "\"schema\": \"amberlith-cost-profile-v1\"") == NULL ||
        strstr(json, "\"spu_6spe_stream_2m_wall\"") == NULL ||
        strstr(json, "\"(:ppu :read :gddr3)\"") == NULL) {
        Fail("JSON output missing expected fields");
    }
    if (strstr(lisp, "SPDX-License-Identifier: GPL-3.0-or-later") == NULL ||
        strstr(lisp, "(in-package :core)") == NULL ||
        strstr(lisp, "(patch-prop 'cell-spu :xdr-effective-mbps 11650)") == NULL ||
        strstr(lisp, "CELL-REGISTER-PASS-HOST") == NULL) {
        Fail("Lisp output missing expected forms");
    }
    CheckParensBalanced(lisp);
    free(json);
    free(lisp);

    /* Also verify non-Cell GPU target with no props omits patch-prop cleanly */
    p.target = COST_TARGET_GPU_VK;
    p.slug = "vk-desktop";
    p.hardware_model = "Generic Vulkan GPU";
    p.prop_count = 0u;
    const char *gpu_lisp_path = "build-host/test-xspe-cost-vk.lisp";
    if (!CostExportWriteLisp(gpu_lisp_path, &p)) {
        Fail("CostExportWriteLisp(GPU) failed");
    }
    char *gpu_lisp = ReadWhole(gpu_lisp_path);
    if (strstr(gpu_lisp, ":target :gpu-vk") == NULL ||
        strstr(gpu_lisp, "patch-prop") != NULL) {
        Fail("GPU Lisp output unexpected");
    }
    CheckParensBalanced(gpu_lisp);
    free(gpu_lisp);

    /* Also verify unified multi-peripheral target (Android A64 + GPU + Hexagon NPU + LPDDR bus) */
    CostProfile uni;
    memset(&uni, 0, sizeof(uni));
    uni.target = COST_TARGET_ANDROID;
    uni.slug = "sm6115-unified";
    uni.hardware_model = "Snapdragon 662 (A64 + Adreno 610 + Hexagon 683)";
    uni.driver = "kgsl+fastrpc";
    uni.amberlith_version = "1.32.0";
    uni.cpu_cores = 8u;
    uni.gpu_ok = true;
    uni.metric_count = 1u;
    uni.metrics[0] = (CostMetric){
        .domain = "npu_dsp",
        .name = "fastrpc_invoke",
        .unit = "ns",
        .median = 31200.0,
        .samples = { 29800.0, 31200.0, 44900.0 },
        .sample_count = 3u,
        .ok = true,
        .manifest_id = "apicall:fastrpc:FASTRPC_IOCTL_INVOKE:cpu",
    };
    uni.apicall_count = 1u;
    uni.apicalls[0] = (CostApiCall){
        .api = "fastrpc",
        .command = "FASTRPC_IOCTL_INVOKE",
        .kind = "sync",
        .cpu_ns = 31200u,
        .p99_ns = 44900u,
    };
    uni.contend_count = 1u;
    uni.contends[0] = (CostContendResource){
        .model = "soc-bus",
        .resource = "lpddr4x",
        .mbps = 14900u,
        .efficiency_permille = 780u,
    };
    const char *uni_json_path = "build-host/test-cost-uni.json";
    const char *uni_lisp_path = "build-host/test-xspe-cost-uni.lisp";
    if (!CostExportWriteJson(uni_json_path, &uni) || !CostExportWriteLisp(uni_lisp_path, &uni)) {
        Fail("CostExportWrite*(unified) failed");
    }
    char *uni_json = ReadWhole(uni_json_path);
    char *uni_lisp = ReadWhole(uni_lisp_path);
    if (strstr(uni_json, "\"manifest_schema\": \"xspe-cost-manifest-v1\"") == NULL ||
        strstr(uni_json, "\"FASTRPC_IOCTL_INVOKE\"") == NULL ||
        strstr(uni_json, "\"lpddr4x\"") == NULL) {
        Fail("Unified JSON missing peripheral fields");
    }
    if (strstr(uni_lisp, "(register-api-call :fastrpc \"FASTRPC_IOCTL_INVOKE\"") == NULL ||
        strstr(uni_lisp, "(register-contend 'soc-bus :share '((:lpddr4x :mbps 14900") == NULL) {
        Fail("Unified Lisp missing peripheral overlay forms");
    }
    CheckParensBalanced(uni_lisp);
    free(uni_json);
    free(uni_lisp);
    remove(uni_json_path);
    remove(uni_lisp_path);

    /* A desktop's profile: the CPU's xspe model named, the GPU's props and vkcost fits given to
     * the model xspe's table resolves for the Vulkan device when the file loads */
    CostProfile desk;
    memset(&desk, 0, sizeof(desk));
    desk.target = COST_TARGET_LINUX;
    desk.slug = "linux-amd-custom-apu-0405";
    desk.hardware_model = "AMD Custom APU 0405 (Jupiter, 8x@3500MHz, AMD Custom GPU 0405 (RADV VANGOGH))";
    desk.driver = "linux+vulkan";
    desk.amberlith_version = "1.32.0";
    desk.cpu_cores = 8u;
    desk.gpu_ok = true;
    desk.metric_count = 1u;
    desk.metrics[0] = (CostMetric){ .domain = "gpu", .name = "vk_ts_copy_1m", .unit = "ns",
                                    .median = 9000.0, .sample_count = 1u, .ok = true };
    desk.cpu_model = "znver2";
    desk.cpu_model_from = "CPUID AuthenticAMD family 0x17 model 0x90 -> -march=native znver2 -> model znver2";
    desk.gpu_vendor_id = 0x1002u;
    desk.gpu_device_id = 0x163fu;
    desk.gpu_name = "AMD Custom GPU 0405 (RADV VANGOGH)";
    desk.prop_count = 2u;
    desk.props[0] = (CostModelProp){ "znver2", ":l1-hit-ps", 1100u };
    desk.props[1] = (CostModelProp){ COST_MODEL_VK_DEVICE, ":vk-submit-wait-ns", 60000u };
    desk.vkfit_count = 2u;
    desk.vkfits[0] = (CostVkFit){ .command = "vkCmdCopyBuffer", .group = "src device-local",
                                  .gpu = true, .points = 2u, .resid = 0.01, .term_count = 2u,
                                  .terms = { { "a", 61.5, 16.6 }, { "bytes", 0.00175, 0.0005 } } };
    desk.vkfits[1] = (CostVkFit){ .command = "vkWaitForFences", .group = "submit+wait round trip",
                                  .gpu = false, .points = 1u, .term_count = 1u,
                                  .terms = { { "a", 60000.0, 120.0 } } };
    const char *desk_json_path = "build-host/test-cost-desk.json";
    const char *desk_lisp_path = "build-host/test-xspe-cost-desk.lisp";
    if (!CostExportWriteJson(desk_json_path, &desk) || !CostExportWriteLisp(desk_lisp_path, &desk)) {
        Fail("CostExportWrite*(desktop) failed");
    }
    char *desk_json = ReadWhole(desk_json_path);
    char *desk_lisp = ReadWhole(desk_lisp_path);
    if (strstr(desk_json, "\"target\": \"linux\"") == NULL ||
        strstr(desk_json, "\"cpu_model\": \"znver2\"") == NULL ||
        strstr(desk_json, "\"device_id\": \"0x163f\"") == NULL ||
        strstr(desk_json, "\"command\": \"vkCmdCopyBuffer\"") == NULL) {
        Fail("Desktop JSON missing the models or the vkcost fits");
    }
    if (strstr(desk_lisp, ":cpu-model znver2") == NULL ||
        strstr(desk_lisp, "(funcall f #x1002 #x163f \"AMD Custom GPU 0405 (RADV VANGOGH)\")") == NULL ||
        strstr(desk_lisp, "(patch-prop 'znver2 :l1-hit-ps 1100)") == NULL ||
        strstr(desk_lisp, "(patch-prop gpu :vk-submit-wait-ns 60000)") == NULL ||
        strstr(desk_lisp, "(patch-vk \"vkCmdCopyBuffer\" \"src device-local\"\n"
                          "                '(:points 2 :resid 0.010 :terms ((:a 61.5 16.6) "
                          "(:bytes 0.00175 0.0005))) nil)") == NULL ||
        strstr(desk_lisp, "nil '(:points 1 :resid 0.000 :terms ((:a 60000 120))))") == NULL) {
        Fail("Desktop Lisp missing the parent models or the vkcost fits");
    }
    CheckParensBalanced(desk_lisp);
    free(desk_json);
    free(desk_lisp);
    remove(desk_json_path);
    remove(desk_lisp_path);

    remove(json_path);
    remove(lisp_path);
    remove(gpu_lisp_path);
    printf("costexport host test: ok\n");
    return 0;
}
