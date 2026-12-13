// SPDX-FileCopyrightText: Copyright 2026 Amberlith contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#define COST_MANIFEST_DEFINE_TABLES
#include "costexport.h"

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

    fprintf(f, "  (defun apply-amberlith-cost-%s ()\n", slug);
    fprintf(f, "    \"Overlay hardware-measured Amberlith calibration properties onto loaded xspe registries.\"\n");
    const uint32_t pcount =
        profile->prop_count <= COST_PROPS_MAX ? profile->prop_count : COST_PROPS_MAX;
    bool any_prop = false;
    for (uint32_t i = 0u; i < pcount; ++i) {
        if (profile->props[i].model != NULL && profile->props[i].prop != NULL) {
            any_prop = true;
            break;
        }
    }
    if (any_prop) {
        fprintf(f, "    (labels ((patch-prop (model-name key val)\n");
        fprintf(f, "               (let ((m (find-cost-model model-name nil)))\n");
        fprintf(f, "                 (when m\n");
        fprintf(f, "                   (setf (getf (costm-props m) key) val)))))\n");
        for (uint32_t i = 0u; i < pcount; ++i) {
            if (profile->props[i].model == NULL || profile->props[i].prop == NULL) {
                continue;
            }
            fprintf(f, "      (patch-prop '%s %s %llu)\n", profile->props[i].model,
                    profile->props[i].prop, (unsigned long long)profile->props[i].value);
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
    fprintf(f, "    *amberlith-cost-profile-%s*)\n\n", slug);
    fprintf(f, "  (apply-amberlith-cost-%s))\n", slug);

    const bool ok = !ferror(f) && fflush(f) == 0;
    return fclose(f) == 0 && ok;
}
