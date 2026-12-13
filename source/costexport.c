// SPDX-FileCopyrightText: Copyright 2026 Amberlith contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "costexport.h"

#include <stdio.h>
#include <string.h>

#include "report.h"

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
                      "\"unit\":\"%s\",\"bytes\":%u,\"ok\":%s,\"median\":%.2f,\"samples\":[",
                      esc_suite, esc_domain, esc_name, esc_unit, (unsigned)metric->bytes,
                      metric->ok ? "true" : "false", metric->median);
    if (at <= 0 || (size_t)at >= sizeof(line)) {
        return;
    }
    const uint32_t count =
        metric->sample_count <= COST_SAMPLES_MAX ? metric->sample_count : COST_SAMPLES_MAX;
    for (uint32_t i = 0u; i < count; ++i) {
        const int wrote = snprintf(line + at, sizeof(line) - (size_t)at, "%s%.2f",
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
        fprintf(f, "      \"median\": %.2f,\n", m->median);
        fprintf(f, "      \"samples\": [");
        const uint32_t scount =
            m->sample_count <= COST_SAMPLES_MAX ? m->sample_count : COST_SAMPLES_MAX;
        for (uint32_t s = 0u; s < scount; ++s) {
            fprintf(f, "%s%.2f", s > 0u ? ", " : "", m->samples[s]);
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
    fprintf(f, "%s  ]\n", first_prop ? "" : "\n");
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
    fprintf(f, ";;;; Hardware metrics only (no local paths, serials, MACs, or IP addresses).\n");
    fprintf(f, ";;;; Ready to drop straight into an xspe PR with zero manual editing.\n");
    if (profile->target == COST_TARGET_CELL) {
        fprintf(f, ";;;; Applies hardware-calibrated :props to CELL-PPU, CELL-SPU, and RSX-NV47\n");
        fprintf(f, ";;;; (src/isa/ppc/cost.lisp, src/isa/spu/cost.lisp, src/isa/rsx/cost.lisp)\n");
        fprintf(f, ";;;; and exports bufplan :rates in femtoseconds per byte/op.\n");
    } else {
        fprintf(f, ";;;; Exports calibrated hardware :props and bufplan :rates (femtoseconds\n");
        fprintf(f, ";;;; per byte/op) matching src/core/cost.lisp and src/core/bufplan.lisp.\n");
    }
    fprintf(f, "\n");
    fprintf(f, "(in-package :core)\n\n");
    fprintf(f, "(eval-when (:compile-toplevel :load-toplevel :execute)\n\n");

    fprintf(f, "  (defparameter *amberlith-cost-profile-%s*\n", slug);
    fprintf(f, "    '(:schema \"amberlith-cost-profile-v1\"\n");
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
    fprintf(f, "    \"Overlay hardware-measured Amberlith calibration properties onto loaded xspe cost models.\"\n");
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
