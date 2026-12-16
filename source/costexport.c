// SPDX-FileCopyrightText: Copyright 2026 Amberlith contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#define COST_MANIFEST_DEFINE_TABLES
#include "costexport.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "report.h"

const char *CostExportManifestSchema(void) {
    return COST_MANIFEST_SCHEMA;
}

uint32_t CostExportManifestDomainCount(void) {
    return COST_MANIFEST_DOMAIN_COUNT;
}

const CostManifestDomainSpec *CostExportManifestDomain(uint32_t index) {
    if (index >= COST_MANIFEST_DOMAIN_COUNT) {
        return NULL;
    }
    return &kCostManifestDomains[index];
}

const CostManifestDomainSpec *CostExportManifestFindDomain(const char *name) {
    if (name == NULL || name[0] == '\0') {
        return NULL;
    }
    for (uint32_t i = 0u; i < COST_MANIFEST_DOMAIN_COUNT; ++i) {
        if (strcmp(kCostManifestDomains[i].name, name) == 0) {
            return &kCostManifestDomains[i];
        }
    }
    return NULL;
}

uint32_t CostExportManifestProbeCount(void) {
    return COST_MANIFEST_HEADER_PROBE_COUNT;
}

const CostManifestProbeSpec *CostExportManifestProbe(uint32_t index) {
    if (index >= COST_MANIFEST_HEADER_PROBE_COUNT) {
        return NULL;
    }
    return &kCostManifestProbes[index];
}

const CostManifestProbeSpec *CostExportManifestFindProbe(const char *id) {
    if (id == NULL || id[0] == '\0') {
        return NULL;
    }
    for (uint32_t i = 0u; i < COST_MANIFEST_HEADER_PROBE_COUNT; ++i) {
        if (strcmp(kCostManifestProbes[i].id, id) == 0) {
            return &kCostManifestProbes[i];
        }
    }
    return NULL;
}

static const char *TargetWord(CostTargetKind target) {
    switch (target) {
    case COST_TARGET_CELL:
        return "ps3-cell";
    case COST_TARGET_GPU_VK:
        return "gpu-vk";
    case COST_TARGET_GPU_ADRENO:
        return "gpu-adreno";
    case COST_TARGET_GPU_MALI:
        return "gpu-mali";
    case COST_TARGET_SWITCH:
        return "switch";
    case COST_TARGET_OUNCE:
        return "ounce";
    case COST_TARGET_VITA:
        return "vita";
    case COST_TARGET_PS4:
        return "ps4";
    case COST_TARGET_PS2:
        return "ps2";
    case COST_TARGET_PS1:
        return "ps1";
    case COST_TARGET_GC:
        return "gc";
    case COST_TARGET_3DS:
        return "3ds";
    case COST_TARGET_NDS:
        return "nds";
    case COST_TARGET_GBA:
        return "gba";
    case COST_TARGET_ANDROID:
        return "android";
    case COST_TARGET_LINUX:
        return "linux";
    case COST_TARGET_GENERIC:
        return "generic";
    case COST_TARGET_HOST:
    default:
        return "host";
    }
}

size_t CostExportSlug(char *out, size_t out_size, const char *raw) {
    if (out == NULL || out_size == 0u) {
        return 0u;
    }
    size_t n = 0u;
    bool prev_dash = true;
    if (raw != NULL) {
        for (size_t i = 0u; raw[i] != '\0' && n + 1u < out_size; ++i) {
            unsigned char c = (unsigned char)raw[i];
            if (c >= 'A' && c <= 'Z') {
                c = (unsigned char)(c - 'A' + 'a');
            }
            if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
                out[n++] = (char)c;
                prev_dash = false;
            } else if (!prev_dash) {
                out[n++] = '-';
                prev_dash = true;
            }
        }
    }
    while (n > 0u && out[n - 1u] == '-') {
        --n;
    }
    if (n == 0u) {
        const int wrote = snprintf(out, out_size, "device");
        return wrote > 0 ? (size_t)wrote : 0u;
    }
    out[n] = '\0';
    return n;
}

/* The core name -march=native gives a CPUID family and model (LLVM's getHostCPUName,
 * llvm/lib/TargetParser/Host.cpp, and GCC's driver-i386.cc agree on these), for the cores xspe has
 * a model of, and the model xspe's cmake/costauto.cmake (xspe_cost_cpu_gcc) maps that name to. A
 * core not here is generic there too, the model core's Lisp names generic-cpu. */
typedef struct {
    bool amd;
    uint32_t family;
    uint32_t model_lo;
    uint32_t model_hi;
    const char *march;
    const char *model;
} X86Core;

static const X86Core X86_CORES[] = {
    /* AMD family 17h: Zen 2's models (Starship, Cardinal, Renoir, Lucienne, Matisse, ProjectX,
     * VanGogh, Mero, Mendocino), else Zen and Zen+ */
    { true, 0x17u, 0x30u, 0x3fu, "znver2", "znver2" },
    { true, 0x17u, 0x47u, 0x47u, "znver2", "znver2" },
    { true, 0x17u, 0x60u, 0x7fu, "znver2", "znver2" },
    { true, 0x17u, 0x84u, 0x87u, "znver2", "znver2" },
    { true, 0x17u, 0x90u, 0xafu, "znver2", "znver2" },
    { true, 0x17u, 0x00u, 0xffu, "znver1", "znver1" },
    /* AMD family 19h: Zen 4's models (Stones, Raphael, Phoenix, Stones-Dense), else Zen 3 */
    { true, 0x19u, 0x10u, 0x1fu, "znver4", "znver4" },
    { true, 0x19u, 0x60u, 0x7fu, "znver4", "znver4" },
    { true, 0x19u, 0xa0u, 0xafu, "znver4", "znver4" },
    { true, 0x19u, 0x00u, 0xffu, "znver3", "znver3" },
    /* AMD family 1Ah: Zen 5 */
    { true, 0x1au, 0x00u, 0xffu, "znver5", "znver5" },
    /* Intel family 6: Skylake and its client successors, Skylake-X and its server ones, Alder
     * Lake and Sapphire/Emerald Rapids, Raptor and Meteor Lake */
    { false, 6u, 0x4eu, 0x4eu, "skylake", "skl" },
    { false, 6u, 0x5eu, 0x5eu, "skylake", "skl" },
    { false, 6u, 0x8eu, 0x8eu, "skylake", "skl" },
    { false, 6u, 0x9eu, 0x9eu, "skylake", "skl" },
    { false, 6u, 0xa5u, 0xa6u, "skylake", "skl" },
    { false, 6u, 0x55u, 0x55u, "skylake-avx512 (or cascadelake, cooperlake)", "skx" },
    { false, 6u, 0x97u, 0x97u, "alderlake", "glc" },
    { false, 6u, 0x9au, 0x9au, "alderlake", "glc" },
    { false, 6u, 0x8fu, 0x8fu, "sapphirerapids", "glc" },
    { false, 6u, 0xcfu, 0xcfu, "emeraldrapids", "glc" },
    { false, 6u, 0xb7u, 0xb7u, "raptorlake", "rpl" },
    { false, 6u, 0xbau, 0xbau, "raptorlake", "rpl" },
    { false, 6u, 0xbfu, 0xbfu, "raptorlake", "rpl" },
    { false, 6u, 0xaau, 0xaau, "meteorlake", "rpl" },
    { false, 6u, 0xacu, 0xacu, "meteorlake", "rpl" },
};

const char *CostExportX86Model(const char *vendor, uint32_t family, uint32_t model, char *from,
                               size_t from_size) {
    const bool amd = vendor != NULL && strcmp(vendor, "AuthenticAMD") == 0;
    const bool intel = vendor != NULL && strcmp(vendor, "GenuineIntel") == 0;
    for (size_t i = 0u; (amd || intel) && i < sizeof(X86_CORES) / sizeof(X86_CORES[0]); ++i) {
        const X86Core *c = &X86_CORES[i];
        if (c->amd == amd && c->family == family && model >= c->model_lo && model <= c->model_hi) {
            snprintf(from, from_size,
                     "CPUID %s family 0x%x model 0x%x -> -march=native %s -> model %s", vendor,
                     (unsigned)family, (unsigned)model, c->march, c->model);
            return c->model;
        }
    }
    snprintf(from, from_size,
             "CPUID %s family 0x%x model 0x%x -> no core of an xspe model (cmake/costauto.cmake) "
             "-> generic (core's generic-cpu)",
             vendor != NULL ? vendor : "(none)", (unsigned)family, (unsigned)model);
    return "generic-cpu";
}

uint64_t CostMbpsToFsPerByte(double mbps) {
    if (!(mbps > 0.0)) {
        return 0u;
    }
    /* 1 MB/s = 10^6 B/s -> 10^15 / (mbps * 10^6) = 10^9 / mbps fs/B */
    const double fs = (1e9 / mbps) + 0.5;
    if (fs >= 1.8e19) {
        return UINT64_MAX;
    }
    return (uint64_t)fs;
}

static void WriteJsonString(FILE *f, const char *s) {
    fputc('"', f);
    if (s != NULL) {
        for (const unsigned char *p = (const unsigned char *)s; *p != '\0'; ++p) {
            if (*p == '"' || *p == '\\') {
                fputc('\\', f);
                fputc((int)*p, f);
            } else if (*p >= 0x20u && *p < 0x7fu) {
                fputc((int)*p, f);
            }
        }
    }
    fputc('"', f);
}

static void WriteLispSafe(FILE *f, const char *s) {
    if (s == NULL) {
        return;
    }
    for (const unsigned char *p = (const unsigned char *)s; *p != '\0'; ++p) {
        if (*p == '"' || *p == '\\') {
            fputc('\\', f);
            fputc((int)*p, f);
        } else if (*p >= 0x20u && *p < 0x7fu) {
            fputc((int)*p, f);
        }
    }
}

static void WriteLispSymbolSafe(FILE *f, const char *s) {
    if (s == NULL) {
        return;
    }
    for (const unsigned char *p = (const unsigned char *)s; *p != '\0'; ++p) {
        unsigned char c = *p;
        if (c >= 'A' && c <= 'Z') {
            c = (unsigned char)(c - 'A' + 'a');
        }
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_') {
            fputc((int)c, f);
        }
    }
}

void CostExportEmitMetricLine(const char *suite, const CostMetric *metric) {
    if (suite == NULL || metric == NULL || metric->name == NULL) {
        return;
    }
    char esc_suite[64];
    char esc_domain[64];
    char esc_name[128];
    char esc_unit[32];
    (void)ReportEscape(esc_suite, sizeof(esc_suite), suite);
    (void)ReportEscape(esc_domain, sizeof(esc_domain),
                       metric->domain != NULL ? metric->domain : "host");
    (void)ReportEscape(esc_name, sizeof(esc_name), metric->name);
    (void)ReportEscape(esc_unit, sizeof(esc_unit), metric->unit != NULL ? metric->unit : "ns");

    char line[REPORT_LINE_MAX];
    int at = snprintf(line, sizeof(line),
                      "{\"type\":\"metric\",\"suite\":\"%s\",\"domain\":\"%s\",\"metric\":\"%s\","
                      "\"unit\":\"%s\",\"bytes\":%u,\"ok\":%s,\"median\":%.3f,\"samples\":[",
                      esc_suite, esc_domain, esc_name, esc_unit, (unsigned)metric->bytes,
                      metric->ok ? "true" : "false", metric->median);
    if (at <= 0 || (size_t)at >= sizeof(line)) {
        return;
    }
    const uint32_t count =
        metric->sample_count <= COST_SAMPLES_MAX ? metric->sample_count : COST_SAMPLES_MAX;
    for (uint32_t i = 0u; i < count; ++i) {
        const int wrote = snprintf(line + at, sizeof(line) - (size_t)at, "%s%.3f",
                                   i > 0u ? "," : "", metric->samples[i]);
        if (wrote <= 0 || (size_t)(at + wrote) >= sizeof(line)) {
            return;
        }
        at += wrote;
    }
    int wrote = snprintf(line + at, sizeof(line) - (size_t)at, "]");
    if (wrote <= 0 || (size_t)(at + wrote) >= sizeof(line)) {
        return;
    }
    at += wrote;
    if (metric->mbps > 0.0) {
        wrote = snprintf(line + at, sizeof(line) - (size_t)at, ",\"mbps\":%.2f", metric->mbps);
        if (wrote <= 0 || (size_t)(at + wrote) >= sizeof(line)) {
            return;
        }
        at += wrote;
    }
    if (metric->fs_per_byte > 0u) {
        wrote = snprintf(line + at, sizeof(line) - (size_t)at, ",\"fs_per_byte\":%llu",
                         (unsigned long long)metric->fs_per_byte);
        if (wrote <= 0 || (size_t)(at + wrote) >= sizeof(line)) {
            return;
        }
        at += wrote;
    }
    if (metric->has_fnv1a) {
        wrote = snprintf(line + at, sizeof(line) - (size_t)at, ",\"fnv1a\":\"0x%08x\"",
                         (unsigned)metric->fnv1a);
        if (wrote <= 0 || (size_t)(at + wrote) >= sizeof(line)) {
            return;
        }
        at += wrote;
    }
    if (metric->manifest_id != NULL && metric->manifest_id[0] != '\0') {
        char esc_mid[160];
        (void)ReportEscape(esc_mid, sizeof(esc_mid), metric->manifest_id);
        wrote = snprintf(line + at, sizeof(line) - (size_t)at, ",\"manifest_id\":\"%s\"", esc_mid);
        if (wrote <= 0 || (size_t)(at + wrote) >= sizeof(line)) {
            return;
        }
        at += wrote;
    }
    wrote = snprintf(line + at, sizeof(line) - (size_t)at, "}");
    if (wrote <= 0 || (size_t)(at + wrote) >= sizeof(line)) {
        return;
    }
    ReportLine(line);
}

bool CostExportWriteJson(const char *path, const CostProfile *profile) {
    if (path == NULL || profile == NULL) {
        return false;
    }
    FILE *f = fopen(path, "w");
    if (f == NULL) {
        return false;
    }
    char slug[64];
    CostExportSlug(slug, sizeof(slug),
                   profile->slug != NULL ? profile->slug : TargetWord(profile->target));

    fprintf(f, "{\n");
    fprintf(f, "  \"schema\": \"amberlith-cost-profile-v1\",\n");
    fprintf(f, "  \"manifest_schema\": ");
    WriteJsonString(f, COST_MANIFEST_SCHEMA);
    fprintf(f, ",\n");
    fprintf(f, "  \"target\": ");
    WriteJsonString(f, TargetWord(profile->target));
    fprintf(f, ",\n");
    fprintf(f, "  \"slug\": ");
    WriteJsonString(f, slug);
    fprintf(f, ",\n");
    fprintf(f, "  \"hardware_model\": ");
    WriteJsonString(f, profile->hardware_model != NULL ? profile->hardware_model : "unknown");
    fprintf(f, ",\n");
    if (profile->driver != NULL && profile->driver[0] != '\0') {
        fprintf(f, "  \"driver\": ");
        WriteJsonString(f, profile->driver);
        fprintf(f, ",\n");
    }
    fprintf(f, "  \"amberlith_version\": ");
    WriteJsonString(f, profile->amberlith_version != NULL ? profile->amberlith_version : "unknown");
    fprintf(f, ",\n");
    fprintf(f, "  \"timebase_hz\": %llu,\n", (unsigned long long)profile->timebase_hz);
    fprintf(f, "  \"cpu_cores\": %u,\n", (unsigned)profile->cpu_cores);
    if (profile->target == COST_TARGET_CELL) {
        fprintf(f, "  \"spu_cores\": %u,\n", (unsigned)profile->spu_cores);
    }
    fprintf(f, "  \"gpu_ok\": %s,\n", profile->gpu_ok ? "true" : "false");
    if (profile->cpu_model != NULL) {
        fprintf(f, "  \"cpu_model\": ");
        WriteJsonString(f, profile->cpu_model);
        fprintf(f, ",\n");
    }
    if (profile->cpu_model_from != NULL) {
        fprintf(f, "  \"cpu_model_from\": ");
        WriteJsonString(f, profile->cpu_model_from);
        fprintf(f, ",\n");
    }
    if (profile->gpu_vendor_id != 0u) {
        fprintf(f, "  \"gpu_device\": {\"vendor_id\": \"0x%04x\", \"device_id\": \"0x%04x\", \"name\": ",
                (unsigned)profile->gpu_vendor_id, (unsigned)profile->gpu_device_id);
        WriteJsonString(f, profile->gpu_name);
        fprintf(f, "},\n");
    }
    if (profile->vkfit_count > 0u) {
        fprintf(f, "  \"vkcost_fits\": [\n");
        const uint32_t vcount =
            profile->vkfit_count <= COST_VKFITS_MAX ? profile->vkfit_count : COST_VKFITS_MAX;
        for (uint32_t i = 0u; i < vcount; ++i) {
            const CostVkFit *v = &profile->vkfits[i];
            fprintf(f, "    {\"metric\": \"%s\", \"command\": ", v->gpu ? "gpu" : "cpu");
            WriteJsonString(f, v->command);
            fprintf(f, ", \"group\": ");
            WriteJsonString(f, v->group);
            fprintf(f, ", \"points\": %u, \"resid\": %.3f, \"terms\": [", (unsigned)v->points,
                    v->resid);
            for (uint32_t t = 0u; t < v->term_count && t < COST_VKFIT_TERMS_MAX; ++t) {
                fprintf(f, "%s{\"category\": ", t > 0u ? ", " : "");
                WriteJsonString(f, v->terms[t].category);
                fprintf(f, ", \"ns\": %.6g, \"stderr_ns\": %.3g}", v->terms[t].value_ns,
                        v->terms[t].stderr_ns);
            }
            fprintf(f, "]}%s\n", i + 1u < vcount ? "," : "");
        }
        fprintf(f, "  ],\n");
    }

    fprintf(f, "  \"metrics\": [\n");
    const uint32_t mcount =
        profile->metric_count <= COST_METRICS_MAX ? profile->metric_count : COST_METRICS_MAX;
    for (uint32_t i = 0u; i < mcount; ++i) {
        const CostMetric *m = &profile->metrics[i];
        fprintf(f, "    {\n");
        fprintf(f, "      \"domain\": ");
        WriteJsonString(f, m->domain != NULL ? m->domain : "host");
        fprintf(f, ",\n");
        fprintf(f, "      \"metric\": ");
        WriteJsonString(f, m->name != NULL ? m->name : "unknown");
        fprintf(f, ",\n");
        fprintf(f, "      \"unit\": ");
        WriteJsonString(f, m->unit != NULL ? m->unit : "ns");
        fprintf(f, ",\n");
        fprintf(f, "      \"bytes\": %u,\n", (unsigned)m->bytes);
        fprintf(f, "      \"ok\": %s,\n", m->ok ? "true" : "false");
        fprintf(f, "      \"median\": %.3f,\n", m->median);
        fprintf(f, "      \"samples\": [");
        const uint32_t scount =
            m->sample_count <= COST_SAMPLES_MAX ? m->sample_count : COST_SAMPLES_MAX;
        for (uint32_t s = 0u; s < scount; ++s) {
            fprintf(f, "%s%.3f", s > 0u ? ", " : "", m->samples[s]);
        }
        fprintf(f, "]");
        if (m->mbps > 0.0) {
            fprintf(f, ",\n      \"mbps\": %.2f", m->mbps);
        }
        if (m->fs_per_byte > 0u) {
            fprintf(f, ",\n      \"fs_per_byte\": %llu", (unsigned long long)m->fs_per_byte);
        }
        if (m->has_fnv1a) {
            fprintf(f, ",\n      \"fnv1a\": \"0x%08x\"", (unsigned)m->fnv1a);
        }
        if (m->manifest_id != NULL && m->manifest_id[0] != '\0') {
            fprintf(f, ",\n      \"manifest_id\": ");
            WriteJsonString(f, m->manifest_id);
        }
        fprintf(f, "\n    }%s\n", i + 1u < mcount ? "," : "");
    }
    fprintf(f, "  ],\n");

    fprintf(f, "  \"bufplan_rates_fs\": {\n");
    const uint32_t rcount =
        profile->rate_count <= COST_RATES_MAX ? profile->rate_count : COST_RATES_MAX;
    bool first_rate = true;
    for (uint32_t i = 0u; i < rcount; ++i) {
        if (profile->rates[i].key_lisp == NULL || profile->rates[i].fs_value == 0u) {
            continue;
        }
        if (!first_rate) {
            fprintf(f, ",\n");
        }
        fprintf(f, "    ");
        WriteJsonString(f, profile->rates[i].key_lisp);
        fprintf(f, ": %llu", (unsigned long long)profile->rates[i].fs_value);
        first_rate = false;
    }
    fprintf(f, "%s  },\n", first_rate ? "" : "\n");

    fprintf(f, "  \"xspe_cost_props\": [\n");
    const uint32_t pcount =
        profile->prop_count <= COST_PROPS_MAX ? profile->prop_count : COST_PROPS_MAX;
    bool first_prop = true;
    for (uint32_t i = 0u; i < pcount; ++i) {
        if (profile->props[i].model == NULL || profile->props[i].prop == NULL) {
            continue;
        }
        if (!first_prop) {
            fprintf(f, ",\n");
        }
        fprintf(f, "    {\"model\": ");
        WriteJsonString(f, profile->props[i].model);
        fprintf(f, ", \"prop\": ");
        WriteJsonString(f, profile->props[i].prop);
        fprintf(f, ", \"value\": %llu}", (unsigned long long)profile->props[i].value);
        first_prop = false;
    }
    fprintf(f, "%s  ],\n", first_prop ? "" : "\n");

    fprintf(f, "  \"xspe_api_calls\": [\n");
    const uint32_t acount =
        profile->apicall_count <= COST_APICALLS_MAX ? profile->apicall_count : COST_APICALLS_MAX;
    bool first_api = true;
    for (uint32_t i = 0u; i < acount; ++i) {
        const CostApiCall *a = &profile->apicalls[i];
        if (a->api == NULL || a->command == NULL) {
            continue;
        }
        if (!first_api) {
            fprintf(f, ",\n");
        }
        fprintf(f, "    {\"api\": ");
        WriteJsonString(f, a->api);
        fprintf(f, ", \"command\": ");
        WriteJsonString(f, a->command);
        fprintf(f, ", \"kind\": ");
        WriteJsonString(f, a->kind != NULL ? a->kind : "sync");
        fprintf(f, ", \"cpu_ns\": %llu", (unsigned long long)a->cpu_ns);
        if (a->p99_ns > 0u) {
            fprintf(f, ", \"p99_ns\": %llu", (unsigned long long)a->p99_ns);
        }
        fprintf(f, "}");
        first_api = false;
    }
    fprintf(f, "%s  ],\n", first_api ? "" : "\n");

    fprintf(f, "  \"xspe_contend_resources\": [\n");
    const uint32_t ccount =
        profile->contend_count <= COST_CONTENDS_MAX ? profile->contend_count : COST_CONTENDS_MAX;
    bool first_contend = true;
    for (uint32_t i = 0u; i < ccount; ++i) {
        const CostContendResource *c = &profile->contends[i];
        if (c->model == NULL || c->resource == NULL || c->mbps == 0u) {
            continue;
        }
        if (!first_contend) {
            fprintf(f, ",\n");
        }
        fprintf(f, "    {\"model\": ");
        WriteJsonString(f, c->model);
        fprintf(f, ", \"resource\": ");
        WriteJsonString(f, c->resource);
        fprintf(f, ", \"mbps\": %llu, \"efficiency_permille\": %u}",
                (unsigned long long)c->mbps,
                (unsigned)(c->efficiency_permille > 0u ? c->efficiency_permille : 1000u));
        first_contend = false;
    }
    fprintf(f, "%s  ]\n", first_contend ? "" : "\n");
    fprintf(f, "}\n");
    const bool ok = !ferror(f) && fflush(f) == 0;
    return fclose(f) == 0 && ok;
}

/// A vkcost fit as costgen writes it in a DEFVKCOST: (:points N :resid R :terms ((:a A E) ...)).
static bool WriteLispVkFit(FILE *f, const CostVkFit *v) {
    for (uint32_t t = 0u; t < v->term_count && t < COST_VKFIT_TERMS_MAX; ++t) {
        if (!isfinite(v->terms[t].value_ns) || !isfinite(v->terms[t].stderr_ns)) {
            return false;
        }
    }
    fprintf(f, "'(:points %u :resid %.3f :terms (", (unsigned)v->points,
            isfinite(v->resid) ? v->resid : 0.0);
    for (uint32_t t = 0u; t < v->term_count && t < COST_VKFIT_TERMS_MAX; ++t) {
        fprintf(f, "%s(:", t > 0u ? " " : "");
        WriteLispSymbolSafe(f, v->terms[t].category);
        fprintf(f, " %.6g %.3g)", v->terms[t].value_ns, v->terms[t].stderr_ns);
    }
    fprintf(f, "))");
    return true;
}

bool CostExportWriteLisp(const char *path, const CostProfile *profile) {
    if (path == NULL || profile == NULL) {
        return false;
    }
    FILE *f = fopen(path, "w");
    if (f == NULL) {
        return false;
    }
    char slug[64];
    CostExportSlug(slug, sizeof(slug),
                   profile->slug != NULL ? profile->slug : TargetWord(profile->target));
    // The Vulkan device the profile names: its GPU props and fits go to the model xspe's own table
    // gives it, which the file asks when it loads
    const bool has_device = profile->gpu_vendor_id != 0u;

    fprintf(f, ";;;; xspe-cost-%s.lisp - hardware cost-calibration profile for xspe.\n", slug);
    fprintf(f, ";;;; SPDX-License-Identifier: GPL-3.0-or-later\n");
    fprintf(f, ";;;;\n");
    fprintf(f, ";;;; Generated directly by Amberlith %s on ",
            profile->amberlith_version != NULL ? profile->amberlith_version : "unknown");
    WriteLispSafe(f, profile->hardware_model != NULL ? profile->hardware_model : slug);
    fprintf(f, ".\n");
    if (profile->driver != NULL && profile->driver[0] != '\0') {
        fprintf(f, ";;;; Driver / firmware: ");
        WriteLispSafe(f, profile->driver);
        fprintf(f, "\n");
    }
    fprintf(f, ";;;; Manifest schema: %s (%u probes tracked).\n", COST_MANIFEST_SCHEMA,
            (unsigned)COST_MANIFEST_TOTAL_PROBES);
    fprintf(f, ";;;; Hardware metrics only (no local paths, serials, MACs, or IP addresses).\n");
    fprintf(f, ";;;; Ready to drop straight into an xspe PR with zero manual editing.\n");
    if (profile->target == COST_TARGET_CELL) {
        fprintf(f, ";;;; Applies hardware-calibrated :props to CELL-PPU, CELL-SPU, and RSX-NV47\n");
        fprintf(f, ";;;; (src/isa/ppc/cost.lisp, src/isa/spu/cost.lisp, src/isa/rsx/cost.lisp)\n");
        fprintf(f, ";;;; and exports bufplan :rates in femtoseconds per byte/op.\n");
    } else {
        fprintf(f, ";;;; Exports calibrated hardware :props, bufplan :rates, peripheral defapicall\n");
        fprintf(f, ";;;; latencies, and shared-bus defcontend capacities for xspe.\n");
    }
    if (profile->cpu_model != NULL) {
        fprintf(f, ";;;; The CPU's props calibrate xspe's cost model ");
        WriteLispSymbolSafe(f, profile->cpu_model);
        if (profile->cpu_model_from != NULL) {
            fprintf(f, " (");
            WriteLispSafe(f, profile->cpu_model_from);
            fprintf(f, ")");
        }
        fprintf(f, ".\n");
    }
    if (has_device) {
        fprintf(f, ";;;; The GPU's props and vkcost fits (DEFVKCOST's) go to the model xspe's table\n");
        fprintf(f, ";;;; (src/isa/vk/gpus.lisp) gives Vulkan device %04x:%04x, asked when this loads.\n",
                (unsigned)profile->gpu_vendor_id, (unsigned)profile->gpu_device_id);
    }
    fprintf(f, ";;;; A model this build has not loaded is named on standard output, not patched.\n");
    fprintf(f, "\n");
    fprintf(f, "(in-package :core)\n\n");
    fprintf(f, "(eval-when (:compile-toplevel :load-toplevel :execute)\n\n");

    fprintf(f, "  (defparameter *amberlith-cost-profile-%s*\n", slug);
    fprintf(f, "    '(:schema \"amberlith-cost-profile-v1\"\n");
    fprintf(f, "      :manifest-schema \"%s\"\n", COST_MANIFEST_SCHEMA);
    fprintf(f, "      :target :%s\n", TargetWord(profile->target));
    fprintf(f, "      :hardware-model \"");
    WriteLispSafe(f, profile->hardware_model != NULL ? profile->hardware_model : slug);
    fprintf(f, "\"\n");
    if (profile->driver != NULL && profile->driver[0] != '\0') {
        fprintf(f, "      :driver \"");
        WriteLispSafe(f, profile->driver);
        fprintf(f, "\"\n");
    }
    fprintf(f, "      :timebase-hz %llu\n", (unsigned long long)profile->timebase_hz);
    fprintf(f, "      :cpu-cores %u\n", (unsigned)profile->cpu_cores);
    if (profile->target == COST_TARGET_CELL) {
        fprintf(f, "      :spu-cores %u\n", (unsigned)profile->spu_cores);
    }
    if (profile->cpu_model != NULL) {
        fprintf(f, "      :cpu-model ");
        WriteLispSymbolSafe(f, profile->cpu_model);
        fprintf(f, "\n");
    }
    if (profile->cpu_model_from != NULL) {
        fprintf(f, "      :cpu-model-from \"");
        WriteLispSafe(f, profile->cpu_model_from);
        fprintf(f, "\"\n");
    }
    if (has_device) {
        fprintf(f, "      :gpu-device (:vendor-id #x%04x :device-id #x%04x :name \"",
                (unsigned)profile->gpu_vendor_id, (unsigned)profile->gpu_device_id);
        WriteLispSafe(f, profile->gpu_name);
        fprintf(f, "\")\n");
    }
    fprintf(f, "      :gpu-ok %s\n", profile->gpu_ok ? "t" : "nil");
    fprintf(f, "      :rates (");
    const uint32_t rcount =
        profile->rate_count <= COST_RATES_MAX ? profile->rate_count : COST_RATES_MAX;
    bool first_rate = true;
    for (uint32_t i = 0u; i < rcount; ++i) {
        if (profile->rates[i].key_lisp == NULL || profile->rates[i].fs_value == 0u) {
            continue;
        }
        if (!first_rate) {
            fprintf(f, "\n              ");
        }
        fprintf(f, "(%s %llu)", profile->rates[i].key_lisp,
                (unsigned long long)profile->rates[i].fs_value);
        first_rate = false;
    }
    fprintf(f, ")))\n\n");

    if (has_device) {
        fprintf(f, "  (defun amberlith-cost-gpu-model-%s ()\n", slug);
        fprintf(f, "    \"the cost model xspe's table gives the profile's Vulkan device, and why; the table's\n");
        fprintf(f, "     generic is core's generic-gpu (docs/cost.md)\"\n");
        fprintf(f, "    (let ((f (and (find-package :isa.vk) (find-symbol \"VK-GPU-COST-MODEL\" :isa.vk))))\n");
        fprintf(f, "      (if (and f (fboundp f))\n");
        fprintf(f, "          (multiple-value-bind (model why) (funcall f #x%04x #x%04x \"",
                (unsigned)profile->gpu_vendor_id, (unsigned)profile->gpu_device_id);
        WriteLispSafe(f, profile->gpu_name);
        fprintf(f, "\")\n");
        fprintf(f, "            (values (if (and model (string-equal (symbol-name model) \"GENERIC\")) 'generic-gpu model) why))\n");
        fprintf(f, "          (values nil \"src/isa/vk/gpus.lisp is not loaded\"))))\n\n");
    }

    fprintf(f, "  (defun apply-amberlith-cost-%s ()\n", slug);
    fprintf(f, "    \"Overlay hardware-measured Amberlith calibration properties onto loaded xspe registries.\"\n");
    if (has_device) {
        fprintf(f, "    (multiple-value-bind (gpu gpu-why) (amberlith-cost-gpu-model-%s)\n", slug);
    } else {
        fprintf(f, "    (let ((gpu nil) (gpu-why nil))\n");
    }
    fprintf(f, "    (let ((missing nil))\n");
    const uint32_t pcount =
        profile->prop_count <= COST_PROPS_MAX ? profile->prop_count : COST_PROPS_MAX;
    const uint32_t vcount =
        profile->vkfit_count <= COST_VKFITS_MAX ? profile->vkfit_count : COST_VKFITS_MAX;
    bool any_patch = has_device && vcount > 0u;
    for (uint32_t i = 0u; i < pcount && !any_patch; ++i) {
        any_patch = profile->props[i].model != NULL && profile->props[i].prop != NULL;
    }
    if (any_patch) {
        fprintf(f, "    (labels ((patch-prop (model-name key val)\n");
        fprintf(f, "               (let ((m (and model-name (find-cost-model model-name nil))))\n");
        fprintf(f, "                 (if m\n");
        fprintf(f, "                     (setf (getf (costm-props m) key) val)\n");
        fprintf(f, "                     (pushnew (or model-name :vk-device) missing))))\n");
        fprintf(f, "             (patch-vk (command group gpu-fit cpu-fit)\n");
        fprintf(f, "               (let ((m (and gpu (find-cost-model gpu nil))))\n");
        fprintf(f, "                 (if m\n");
        fprintf(f, "                     (let ((old (find (cons command group) (costm-commands m) :key #'car :test #'equal)))\n");
        fprintf(f, "                       (register-command-cost gpu command group (or gpu-fit (second old)) (or cpu-fit (third old))))\n");
        fprintf(f, "                     (pushnew (or gpu :vk-device) missing)))))\n");
        for (uint32_t i = 0u; i < pcount; ++i) {
            if (profile->props[i].model == NULL || profile->props[i].prop == NULL) {
                continue;
            }
            if (has_device && strcmp(profile->props[i].model, COST_MODEL_VK_DEVICE) == 0) {
                fprintf(f, "      (patch-prop gpu %s %llu)\n", profile->props[i].prop,
                        (unsigned long long)profile->props[i].value);
            } else {
                fprintf(f, "      (patch-prop '%s %s %llu)\n", profile->props[i].model,
                        profile->props[i].prop, (unsigned long long)profile->props[i].value);
            }
        }
        for (uint32_t i = 0u; has_device && i < vcount; ++i) {
            const CostVkFit *v = &profile->vkfits[i];
            if (v->command == NULL || v->group == NULL) {
                continue;
            }
            fprintf(f, "      (patch-vk \"");
            WriteLispSafe(f, v->command);
            fprintf(f, "\" \"");
            WriteLispSafe(f, v->group);
            fprintf(f, "\"\n                ");
            if (v->gpu) {
                if (!WriteLispVkFit(f, v)) {
                    fprintf(f, "nil");
                }
                fprintf(f, " nil)\n");
            } else {
                fprintf(f, "nil ");
                if (!WriteLispVkFit(f, v)) {
                    fprintf(f, "nil");
                }
                fprintf(f, ")\n");
            }
        }
        fprintf(f, "      nil)\n");
    }

    const uint32_t acount =
        profile->apicall_count <= COST_APICALLS_MAX ? profile->apicall_count : COST_APICALLS_MAX;
    for (uint32_t i = 0u; i < acount; ++i) {
        const CostApiCall *a = &profile->apicalls[i];
        if (a->api == NULL || a->command == NULL) {
            continue;
        }
        fprintf(f, "    (when (fboundp 'register-api-call)\n");
        fprintf(f, "      (register-api-call :");
        WriteLispSymbolSafe(f, a->api);
        fprintf(f, " \"");
        WriteLispSafe(f, a->command);
        fprintf(f, "\" '(:kind :");
        WriteLispSymbolSafe(f, a->kind != NULL ? a->kind : "sync");
        fprintf(f, " :cost (:cpu %llu", (unsigned long long)a->cpu_ns);
        if (a->p99_ns > 0u) {
            fprintf(f, " :p99 %llu", (unsigned long long)a->p99_ns);
        }
        fprintf(f, "))))\n");
    }

    const uint32_t ccount =
        profile->contend_count <= COST_CONTENDS_MAX ? profile->contend_count : COST_CONTENDS_MAX;
    for (uint32_t i = 0u; i < ccount; ++i) {
        const CostContendResource *c = &profile->contends[i];
        if (c->model == NULL || c->resource == NULL || c->mbps == 0u) {
            continue;
        }
        const uint32_t eff = c->efficiency_permille > 0u ? c->efficiency_permille : 1000u;
        fprintf(f, "    (when (fboundp 'register-contend)\n");
        fprintf(f, "      (register-contend '");
        WriteLispSymbolSafe(f, c->model);
        fprintf(f, " :share '((:");
        WriteLispSymbolSafe(f, c->resource);
        fprintf(f, " :mbps %llu :efficiency-permille %u))))\n",
                (unsigned long long)c->mbps, (unsigned)eff);
    }

    if (profile->target == COST_TARGET_CELL) {
        fprintf(f, "    (let ((fn (and (find-package :isa.rsx)\n");
        fprintf(f, "                   (find-symbol \"CELL-REGISTER-PASS-HOST\" :isa.rsx))))\n");
        fprintf(f, "      (when (and fn (fboundp fn))\n");
        fprintf(f, "        (funcall fn :cell)))\n");
    }
    fprintf(f, "    (dolist (name missing)\n");
    fprintf(f, "      (if (eq name :vk-device)\n");
    fprintf(f, "          (format t \";; xspe-cost-%s.lisp: the Vulkan device's model is not known here (~a), so its GPU props are not applied~%%\" gpu-why)\n",
            slug);
    fprintf(f, "          (format t \";; xspe-cost-%s.lisp: cost model ~(~a~) is not loaded in this build (CPU model ~(~a~), GPU model ~(~a~)), so its props are not applied~%%\" name *cost-cpu* *cost-gpu*)))\n",
            slug);
    fprintf(f, "    (list :cpu-model ");
    if (profile->cpu_model != NULL) {
        fprintf(f, "'");
        WriteLispSymbolSafe(f, profile->cpu_model);
    } else {
        fprintf(f, "nil");
    }
    fprintf(f, " :gpu-model gpu :gpu-why gpu-why :not-loaded missing))))\n\n");
    fprintf(f, "  (apply-amberlith-cost-%s))\n", slug);

    const bool ok = !ferror(f) && fflush(f) == 0;
    return fclose(f) == 0 && ok;
}
