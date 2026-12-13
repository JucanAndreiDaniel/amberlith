#!/usr/bin/env python3
# SPDX-FileCopyrightText: Copyright 2026 Amberlith contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Convert any Amberlith hardware report into a drop-in, PR-ready xspe calibration file.

    python3 tools/xspe-cost-export.py REPORT [--out-dir DIR] [--format lisp|json|both]
                                             [--slug SLUG] [--manifest PATH]

Reads an Amberlith report.jsonl (or TTY/logcat capture carrying Amberlith JSON lines) from any
supported target and peripheral domain:
  - PS3 Cell/SPU/RSX (`cellcost` suite `type: "metric"` / `type: "case"` records)
  - Android Adreno / Mali GPU (`adreno.*` / `mali.*` notes and KGSL/kbase latencies)
  - Universal manifest-driven peripherals (`type: "metric"` across cpu, gpu, npu_dsp, coproc,
    memory_bus, storage_io, media, network, window_display, input, timer_wait, peripheral)
  - Console / host timing (`pace-*` suite records)

Automatically maps metrics carrying `manifest_id` (or matching keys in xspe's synced
`cost-manifest.json`, schema `xspe-cost-manifest-v1`) onto xspe's declarative Lisp overlays
(`defcostmodel` `:props`, `bufplan` `:rates`, `defapicall`, `defcontend`).

Writes sanitised, directly-deployable files containing hardware metrics only (no local paths,
serial numbers, MAC addresses, or IP addresses):
  - `xspe-cost-<slug>.lisp`  ready to drop straight into an xspe PR with zero manual editing
  - `cost_profile.json`      structured hardware metrics with medians and individual samples

Exit 0 on success, 1 when the report holds no exportable hardware calibration data, 2 on I/O or
usage error. Standard library only."""

import argparse
import importlib.util
import json
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_HEADER = os.path.join(os.path.dirname(HERE), "source", "costmanifest_gen.h")
HEADER_SCHEMA_RE = re.compile(r'#define\s+COST_MANIFEST_SCHEMA\s+"([^"]+)"')
HEADER_PROBE_RE = re.compile(
    r'\{\s*"((?:\\.|[^"\\])*)"\s*,\s*"((?:\\.|[^"\\])*)"\s*,\s*"((?:\\.|[^"\\])*)"\s*,'
    r'\s*"((?:\\.|[^"\\])*)"\s*,\s*"((?:\\.|[^"\\])*)"\s*,\s*"((?:\\.|[^"\\])*)"\s*,'
    r'\s*"((?:\\.|[^"\\])*)"\s*,\s*(true|false)\s*,\s*"((?:\\.|[^"\\])*)"\s*,'
    r'\s*"((?:\\.|[^"\\])*)"\s*,\s*"((?:\\.|[^"\\])*)"\s*,\s*"((?:\\.|[^"\\])*)"\s*\}'
)
JSON_START_RE = re.compile(r'\{.*"type"\s*:')
SLUG_BAD_RE = re.compile(r"[^a-z0-9]+")
SYM_BAD_RE = re.compile(r"[^a-z0-9_-]+")
PERSONAL_PATH_RE = re.compile(r"(?:/home/|/Users/|(?<![A-Za-z0-9_])[A-Za-z]:\\(?![\"']))")
IPV4_RE = re.compile(r"\b(?:\d{1,3}\.){3}\d{1,3}\b")
MAC_RE = re.compile(r"\b(?:[0-9a-fA-F]{2}:){5}[0-9a-fA-F]{2}\b")


def load_gpu_reporter():
    """Loads tools/adreno-model-report.py so Adreno and Mali inference stays single-sourced."""
    spec = importlib.util.spec_from_file_location(
        "adreno_model_report", os.path.join(HERE, "adreno-model-report.py")
    )
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def _c_unescape(s):
    return s.replace('\\"', '"').replace("\\\\", "\\")


def load_manifest_from_header(header_path=DEFAULT_HEADER):
    """Parses the synced C fallback header source/costmanifest_gen.h (zero duplicate JSON blob)."""
    if not header_path or not os.path.isfile(header_path):
        return None, {}, {}
    with open(header_path, encoding="utf-8") as f:
        text = f.read()
    m_schema = HEADER_SCHEMA_RE.search(text)
    schema = m_schema.group(1) if m_schema else "xspe-cost-manifest-v1"
    by_id = {}
    by_owner_key = {}
    for m in HEADER_PROBE_RE.finditer(text):
        (pid, dom, reg, kind, owner, key, unit, meas, form, lown, lsec, lkey) = [
            _c_unescape(g) for g in m.groups()
        ]
        probe = {
            "id": pid,
            "domain": dom,
            "registry": reg,
            "target_kind": kind,
            "owner": owner,
            "key": key,
            "unit": unit,
            "measured": meas == "true",
            "lisp_target": {
                "form": form,
                "owner": lown,
                "section": lsec,
                "key": lkey,
            },
        }
        by_id[pid] = probe
        by_owner_key[(owner.lower(), key.lower())] = probe
    return schema, by_id, by_owner_key


def load_manifest(manifest_path=None):
    """Loads xspe's cost-manifest.json, or falls back to synced source/costmanifest_gen.h."""
    if manifest_path is None:
        return load_manifest_from_header(DEFAULT_HEADER)
    if not manifest_path or not os.path.isfile(manifest_path):
        return None, {}, {}
    with open(manifest_path, encoding="utf-8") as f:
        data = json.load(f)
    schema = data.get("schema")
    by_id = {}
    by_owner_key = {}
    for probe in data.get("probes") or []:
        pid = probe.get("id")
        if pid:
            by_id[pid] = probe
        owner = str(probe.get("owner", "")).lower()
        key = str(probe.get("key", "")).lower()
        if owner and key:
            by_owner_key[(owner, key)] = probe
    return schema, by_id, by_owner_key


def sanitise_slug(raw, fallback="device"):
    text = SLUG_BAD_RE.sub("-", (raw or "").strip().lower()).strip("-")
    return text or fallback


def sanitise_sym(raw, fallback="unknown"):
    text = SYM_BAD_RE.sub("-", (raw or "").strip().lower()).strip("-")
    return text or fallback


def sanitise_text(raw):
    """Strips control chars, local user paths, IPv4 addresses, and MAC addresses."""
    if not raw:
        return ""
    text = "".join(ch for ch in str(raw) if 0x20 <= ord(ch) < 0x7F)
    text = PERSONAL_PATH_RE.sub("<path>/", text)
    text = IPV4_RE.sub("<ip>", text)
    text = MAC_RE.sub("<mac>", text)
    return text.replace("\\", "/").replace('"', "'").strip()


def mbps_to_fs_per_byte(mbps):
    if mbps is None or mbps <= 0.0:
        return 0
    return int(round(1e9 / float(mbps)))


def round_pos(value):
    if value is None or value <= 0.0:
        return 1
    return max(1, int(round(float(value))))


def iter_json_objects(text):
    for raw in text.splitlines():
        line = raw.strip()
        if not line:
            continue
        if not line.startswith("{"):
            match = JSON_START_RE.search(line)
            if not match:
                continue
            line = line[match.start() :]
        try:
            obj = json.loads(line)
        except ValueError:
            continue
        if isinstance(obj, dict):
            yield obj


def parse_version(objects):
    for obj in objects:
        if obj.get("type") == "note":
            text = obj.get("text", "")
            if text.startswith("Amberlith "):
                parts = text.split()
                if len(parts) >= 2:
                    return sanitise_text(parts[1])
    return "unknown"


def metric_to_ns(metric):
    med = float(metric.get("median", 0.0))
    unit = str(metric.get("unit", "ns")).lower()
    if unit == "us":
        return med * 1000.0
    if unit == "ms":
        return med * 1e6
    return med


def metric_p99_ns(metric):
    samples = [float(x) for x in (metric.get("samples") or []) if float(x) > 0.0]
    if not samples:
        return 0
    samples.sort()
    val = samples[-1]
    unit = str(metric.get("unit", "ns")).lower()
    if unit == "us":
        val *= 1000.0
    elif unit == "ms":
        val *= 1e6
    return round_pos(val)


def apply_manifest_probe_mapping(metric, probe, props, rates, api_calls, contends):
    """Maps one measured Amberlith metric onto the exact xspe overlay declared by cost-manifest.json."""
    lt = probe.get("lisp_target") or {}
    form = lt.get("form", "")
    owner = sanitise_sym(lt.get("owner", "").lstrip(":"))
    section = lt.get("section", "")
    lkey = lt.get("key", "")
    unit = str(probe.get("unit", "")).lower()

    if form == "defcostmodel" and section == ":props" and owner and lkey:
        if unit == "mbps" and float(metric.get("mbps", 0.0)) > 0.0:
            val = round_pos(metric["mbps"])
        elif unit == "ns":
            val = round_pos(metric_to_ns(metric))
        else:
            val = round_pos(metric.get("median", 0.0))
        prop_kw = lkey if lkey.startswith(":") else f":{lkey}"
        props.append({"model": owner, "prop": prop_kw, "value": val})
        return True

    if form == "define-buffer-host" and section == ":rates" and lkey:
        if float(metric.get("fs_per_byte", 0)) > 0:
            fs_val = int(metric["fs_per_byte"])
        elif float(metric.get("mbps", 0.0)) > 0.0:
            fs_val = mbps_to_fs_per_byte(metric["mbps"])
        else:
            # ns -> femtoseconds per call (1 ns = 10^6 fs)
            fs_val = round_pos(metric_to_ns(metric) * 1e6)
        if fs_val > 0:
            rates[lkey] = fs_val
            return True

    if form == "defapicall" and owner and lkey:
        cmd_match = re.match(r'^"([^"]+)"', lkey)
        cmd = sanitise_text(cmd_match.group(1) if cmd_match else metric.get("metric", "call"))
        cpu_ns = round_pos(metric_to_ns(metric))
        p99_ns = metric_p99_ns(metric)
        entry = {
            "api": owner,
            "command": cmd,
            "kind": "sync",
            "cpu_ns": cpu_ns,
        }
        if p99_ns > 0:
            entry["p99_ns"] = p99_ns
        api_calls.append(entry)
        return True

    if form == "defcontend" and owner and lkey:
        res_match = re.match(r"^\(:([a-z0-9_-]+)\b", lkey.lower())
        res = sanitise_sym(res_match.group(1) if res_match else metric.get("metric", "bus"))
        mbps = float(metric.get("mbps", 0.0)) or float(metric.get("median", 0.0))
        if mbps > 0.0:
            contends.append(
                {
                    "model": owner,
                    "resource": res,
                    "mbps": round_pos(mbps),
                    "efficiency_permille": int(metric.get("efficiency_permille", 1000) or 1000),
                }
            )
            return True

    return False


def clean_metric_record(m):
    rec = {
        "domain": sanitise_text(m.get("domain", "peripheral")),
        "metric": sanitise_text(m.get("metric", "")),
        "unit": sanitise_text(m.get("unit", "ns")),
        "bytes": int(m.get("bytes", 0)),
        "ok": bool(m.get("ok", False)),
        "median": float(m.get("median", 0.0)),
        "samples": [float(x) for x in (m.get("samples") or [])],
    }
    if m.get("mbps") is not None and float(m["mbps"]) > 0.0:
        rec["mbps"] = float(m["mbps"])
    if m.get("fs_per_byte") is not None and int(m["fs_per_byte"]) > 0:
        rec["fs_per_byte"] = int(m["fs_per_byte"])
    if m.get("fnv1a"):
        rec["fnv1a"] = sanitise_text(m["fnv1a"])
    if m.get("manifest_id"):
        rec["manifest_id"] = sanitise_text(m["manifest_id"])
    return rec


def extract_manifest_metrics(objects, manifest_by_id, manifest_by_ok):
    """Extracts generic peripheral metrics (CPU/GPU/NPU/storage/media/network/bus/display/input/timer)."""
    metrics = []
    props = []
    rates = {}
    api_calls = []
    contends = []
    domains = set()

    for obj in objects:
        if obj.get("type") != "metric":
            continue
        if obj.get("suite") == "cellcost":
            continue
        metrics.append(clean_metric_record(obj))
        dom = sanitise_text(obj.get("domain", "peripheral"))
        if dom:
            domains.add(dom)
        if not obj.get("ok", True):
            continue

        probe = None
        mid = obj.get("manifest_id")
        if mid and mid in manifest_by_id:
            probe = manifest_by_id[mid]
        elif obj.get("owner") and obj.get("key"):
            probe = manifest_by_ok.get((str(obj["owner"]).lower(), str(obj["key"]).lower()))

        if probe is not None:
            apply_manifest_probe_mapping(obj, probe, props, rates, api_calls, contends)
            continue

        # Fallback for metrics without a manifest_id: preserve rate/prop/api metadata cleanly
        if obj.get("xspe_model") and obj.get("xspe_prop"):
            prop_kw = str(obj["xspe_prop"])
            if not prop_kw.startswith(":"):
                prop_kw = f":{prop_kw}"
            val = float(obj.get("mbps", 0.0)) if str(obj.get("unit", "")).lower() == "mbps" else metric_to_ns(obj)
            props.append({"model": sanitise_sym(obj["xspe_model"]), "prop": prop_kw, "value": round_pos(val)})
        elif obj.get("xspe_api") and obj.get("xspe_command"):
            entry = {
                "api": sanitise_sym(obj["xspe_api"]),
                "command": sanitise_text(obj["xspe_command"]),
                "kind": sanitise_sym(obj.get("xspe_kind", "sync")),
                "cpu_ns": round_pos(metric_to_ns(obj)),
            }
            p99 = metric_p99_ns(obj)
            if p99 > 0:
                entry["p99_ns"] = p99
            api_calls.append(entry)
        elif obj.get("xspe_rate"):
            fs_v = int(obj.get("fs_per_byte") or 0) or mbps_to_fs_per_byte(obj.get("mbps"))
            if fs_v > 0:
                rates[str(obj["xspe_rate"])] = fs_v
        elif obj.get("xspe_contend_model") and obj.get("xspe_contend_resource"):
            mbps = float(obj.get("mbps", 0.0)) or float(obj.get("median", 0.0))
            if mbps > 0.0:
                contends.append(
                    {
                        "model": sanitise_sym(obj["xspe_contend_model"]),
                        "resource": sanitise_sym(obj["xspe_contend_resource"]),
                        "mbps": round_pos(mbps),
                        "efficiency_permille": int(obj.get("efficiency_permille", 1000) or 1000),
                    }
                )
        elif float(obj.get("mbps", 0.0)) > 0.0:
            rkey = f"(:{sanitise_sym(dom)} :{sanitise_sym(obj.get('metric', 'stream'))})"
            rates[rkey] = mbps_to_fs_per_byte(obj["mbps"])

    return metrics, props, rates, api_calls, contends, sorted(domains)


def extract_cell_profile(objects, version, manifest_schema=None):
    metrics = []
    timebase_hz = 79800000
    for obj in objects:
        kind = obj.get("type")
        if kind == "metric" and obj.get("suite") == "cellcost":
            metrics.append(obj)
        elif kind == "case" and obj.get("suite") == "cellcost":
            detail = obj.get("detail", "")
            m = re.search(r"timebase=(\d+)\s*Hz", detail)
            if m:
                timebase_hz = int(m.group(1))
    if not metrics:
        return None

    by_name = {m.get("metric"): m for m in metrics if m.get("ok", True)}
    props = []
    rates = {}

    tiny_wall = by_name.get("spu_tiny_offload_128b_wall")
    tiny_dec = by_name.get("spu_tiny_offload_128b_dec")
    if tiny_wall and tiny_dec:
        w = float(tiny_wall.get("median", 0.0))
        d = float(tiny_dec.get("median", 0.0))
        kick = w - d if w > d else w
        props.append({"model": "cell-ppu", "prop": ":spu-mbox-kick-ns", "value": round_pos(kick)})
        props.append({"model": "cell-spu", "prop": ":dispatch-overhead-ns", "value": round_pos(kick)})
        props.append({"model": "cell-spu", "prop": ":mfc-setup-ns", "value": round_pos(d)})
        rates["(:spu :kick)"] = round_pos(kick * 1e6)

    spu_1spe = by_name.get("spu_1spe_simd_64k_wall")
    if spu_1spe and float(spu_1spe.get("mbps", 0.0)) > 0.0:
        rates["(:spu :stream :xdr-1spe)"] = mbps_to_fs_per_byte(float(spu_1spe["mbps"]))

    spu_6spe = by_name.get("spu_6spe_stream_2m_wall")
    if spu_6spe and float(spu_6spe.get("mbps", 0.0)) > 0.0:
        mbps = float(spu_6spe["mbps"])
        props.append({"model": "cell-spu", "prop": ":xdr-effective-mbps", "value": round_pos(mbps)})
        rates["(:spu :stream :xdr)"] = mbps_to_fs_per_byte(mbps)

    ppu_2m = by_name.get("ppu_vmx_stream_2m")
    if ppu_2m and float(ppu_2m.get("mbps", 0.0)) > 0.0:
        mbps = float(ppu_2m["mbps"])
        props.append({"model": "cell-ppu", "prop": ":xdr-stream-mbps", "value": round_pos(mbps)})
        rates["(:ppu :stream :xdr)"] = mbps_to_fs_per_byte(mbps)

    rsx_copy = by_name.get("rsx_nv0039_copy_64k")
    ppu_rb = by_name.get("ppu_gddr3_readback_64k")
    ppu_wr = by_name.get("ppu_gddr3_write_64k")
    gpu_ok = bool(rsx_copy and ppu_rb)
    if ppu_rb and float(ppu_rb.get("mbps", 0.0)) > 0.0:
        mbps = float(ppu_rb["mbps"])
        props.append({"model": "cell-ppu", "prop": ":gddr3-read-mbps", "value": round_pos(mbps)})
        props.append({"model": "rsx-nv47", "prop": ":ppu-gddr3-read-mbps", "value": round_pos(mbps)})
        rates["(:ppu :read :gddr3)"] = mbps_to_fs_per_byte(mbps)
    if ppu_wr and float(ppu_wr.get("mbps", 0.0)) > 0.0:
        mbps = float(ppu_wr["mbps"])
        props.append({"model": "cell-ppu", "prop": ":gddr3-write-mbps", "value": round_pos(mbps)})
        props.append({"model": "rsx-nv47", "prop": ":ppu-gddr3-write-mbps", "value": round_pos(mbps)})
        rates["(:ppu :write :gddr3)"] = mbps_to_fs_per_byte(mbps)
    if rsx_copy:
        med = float(rsx_copy.get("median", 0.0))
        if med > 0.0:
            props.append({"model": "rsx-nv47", "prop": ":dma-setup-ns", "value": round_pos(med)})
            props.append({"model": "rsx-nv47", "prop": ":fifo-submit-ns", "value": round_pos(med)})
        if float(rsx_copy.get("mbps", 0.0)) > 0.0:
            rates["(:rsx :copy :gddr3)"] = mbps_to_fs_per_byte(float(rsx_copy["mbps"]))

    clean_metrics = [clean_metric_record(m) for m in metrics]

    return {
        "schema": "amberlith-cost-profile-v1",
        "manifest_schema": manifest_schema or "xspe-cost-manifest-v1",
        "target": "ps3-cell",
        "slug": "ps3-cell",
        "hardware_model": "Cell Broadband Engine (PPE + 6x SPE + RSX)",
        "driver": "lv2",
        "amberlith_version": version,
        "timebase_hz": timebase_hz,
        "cpu_cores": 2,
        "spu_cores": 6,
        "gpu_ok": gpu_ok,
        "domains": ["coproc", "cpu", "gpu", "memory_bus"],
        "metrics": clean_metrics,
        "bufplan_rates_fs": rates,
        "xspe_cost_props": props,
        "xspe_api_calls": [],
        "xspe_contend_resources": [],
    }


def extract_gpu_profile(text, version, manifest_schema=None):
    gpu = load_gpu_reporter()
    data = gpu.parse_report(text)
    if not gpu.has_gpu_data(data):
        return None, None
    vendor = gpu.detect_vendor(data)
    api_calls = []
    if vendor == "mali":
        model = gpu.infer_mali_model(data)
        lisp = gpu.render_mali_lisp(data)
        vk = (data.get("mali") or {}).get("vulkan") or {}
        slug = sanitise_slug(model.get("symbol"), "mali-gpu")
        hw_label = sanitise_text(vk.get("name") or slug)
        driver = sanitise_text(vk.get("driver") or "kbase")
        target = "gpu-mali"
        rates = {}
    else:
        model = gpu.infer_model(data)
        lisp = gpu.render_lisp(data)
        vk = data.get("vulkan") or {}
        slug = sanitise_slug(model.get("symbol"), "adreno-gpu")
        hw_label = sanitise_text(vk.get("name") or slug)
        driver = sanitise_text(vk.get("driver") or "kgsl")
        target = "gpu-adreno"
        rates = {}
        for call_name, med_ns, p99_ns in model.get("kgsl_calls") or []:
            api_calls.append(
                {
                    "api": "adreno",
                    "command": sanitise_text(call_name),
                    "kind": "sync" if "WAIT" in call_name else "issue",
                    "cpu_ns": int(med_ns),
                    "p99_ns": int(p99_ns),
                }
            )
            if call_name == "IOCTL_KGSL_GPU_COMMAND":
                rates["(:submit :handle)"] = int(med_ns) * 1000000
            elif call_name == "IOCTL_KGSL_DEVICE_WAITTIMESTAMP_CTXTID":
                rates["(:gpu :wait)"] = int(med_ns) * 1000000

    profile = {
        "schema": "amberlith-cost-profile-v1",
        "manifest_schema": manifest_schema or "xspe-cost-manifest-v1",
        "target": target,
        "slug": slug,
        "hardware_model": hw_label,
        "driver": driver,
        "amberlith_version": version,
        "timebase_hz": 0,
        "cpu_cores": 0,
        "gpu_ok": True,
        "domains": ["gpu"],
        "model": model,
        "metrics": [],
        "bufplan_rates_fs": rates,
        "xspe_cost_props": [],
        "xspe_api_calls": api_calls,
        "xspe_contend_resources": [],
    }
    return profile, lisp


def extract_pace_profile(objects, version, manifest_schema=None):
    cases = [
        obj
        for obj in objects
        if obj.get("type") == "case"
        and str(obj.get("suite", "")).startswith("pace-")
        and obj.get("result") == "pass"
        and obj.get("us") is not None
    ]
    if not cases:
        return None
    metrics = []
    rates = {}
    domains = set()
    for c in cases:
        suite = sanitise_text(c.get("suite", "pace"))
        name = sanitise_text(c.get("name", ""))
        us = float(c["us"])
        dom = suite.removeprefix("pace-")
        domains.add(dom)
        metrics.append(
            {
                "domain": dom,
                "metric": sanitise_slug(f"{suite}-{name}"),
                "unit": "us",
                "bytes": 0,
                "ok": True,
                "median": us,
                "samples": [us],
            }
        )
        if suite == "pace-gpu" and "(:gpu :dispatch)" not in rates:
            rates["(:gpu :dispatch)"] = int(round(us * 1e9))
    return {
        "schema": "amberlith-cost-profile-v1",
        "manifest_schema": manifest_schema or "xspe-cost-manifest-v1",
        "target": "host",
        "slug": "pace-profile",
        "hardware_model": "Amberlith pace target",
        "driver": "",
        "amberlith_version": version,
        "timebase_hz": 0,
        "cpu_cores": 0,
        "gpu_ok": any(m["domain"] == "gpu" for m in metrics),
        "domains": sorted(domains),
        "metrics": metrics,
        "bufplan_rates_fs": rates,
        "xspe_cost_props": [],
        "xspe_api_calls": [],
        "xspe_contend_resources": [],
    }


def render_cell_or_host_lisp(profile):
    slug = sanitise_slug(profile.get("slug"), "device")
    target = sanitise_slug(profile.get("target"), "host")
    hw = sanitise_text(profile.get("hardware_model") or slug)
    driver = sanitise_text(profile.get("driver") or "")
    version = sanitise_text(profile.get("amberlith_version") or "unknown")
    manifest_schema = sanitise_text(profile.get("manifest_schema") or "xspe-cost-manifest-v1")
    rates = profile.get("bufplan_rates_fs") or {}
    props = profile.get("xspe_cost_props") or []
    api_calls = profile.get("xspe_api_calls") or []
    contends = profile.get("xspe_contend_resources") or []
    domains = sorted(set(profile.get("domains") or []))

    lines = [
        f";;;; xspe-cost-{slug}.lisp - hardware cost-calibration profile for xspe.",
        ";;;; SPDX-License-Identifier: GPL-3.0-or-later",
        ";;;;",
        f";;;; Generated by Amberlith {version} on {hw}.",
    ]
    if driver:
        lines.append(f";;;; Driver / firmware: {driver}")
    lines.append(f";;;; Manifest schema: {manifest_schema}")
    if domains:
        lines.append(f";;;; Peripheral domains: {', '.join(domains)}")
    lines.extend(
        [
            ";;;; Hardware metrics only (no local paths, serials, MACs, or IP addresses).",
            ";;;; Ready to drop straight into an xspe PR with zero manual editing.",
            "",
            "(in-package :core)",
            "",
            "(eval-when (:compile-toplevel :load-toplevel :execute)",
            "",
            f"  (defparameter *amberlith-cost-profile-{slug}*",
            '    \'(:schema "amberlith-cost-profile-v1"',
            f'      :manifest-schema "{manifest_schema}"',
            f"      :target :{target}",
            f'      :hardware-model "{hw}"',
        ]
    )
    if driver:
        lines.append(f'      :driver "{driver}"')
    if domains:
        dom_kw = " ".join(f":{sanitise_sym(d)}" for d in domains)
        lines.append(f"      :domains ({dom_kw})")
    lines.append(f"      :timebase-hz {int(profile.get('timebase_hz', 0))}")
    lines.append(f"      :cpu-cores {int(profile.get('cpu_cores', 0))}")
    if target == "ps3-cell":
        lines.append(f"      :spu-cores {int(profile.get('spu_cores', 6))}")
    lines.append(f"      :gpu-ok {'t' if profile.get('gpu_ok') else 'nil'}")

    rate_items = [(k, int(v)) for k, v in rates.items() if int(v) > 0]
    if rate_items:
        first_k, first_v = rate_items[0]
        if len(rate_items) == 1:
            lines.append(f"      :rates (({first_k} {first_v}))))")
        else:
            lines.append(f"      :rates (({first_k} {first_v})")
            for idx, (k, v) in enumerate(rate_items[1:], start=1):
                end = ")))" if idx == len(rate_items) - 1 else ""
                lines.append(f"              ({k} {v}){end}")
    else:
        lines.append("      :rates ()))")

    lines.extend(
        [
            "",
            f"  (defun apply-amberlith-cost-{slug} ()",
            '    "Overlay hardware-measured Amberlith calibration properties onto loaded xspe registries."',
        ]
    )
    if props:
        lines.extend(
            [
                "    (labels ((patch-prop (model-name key val)",
                "               (let ((m (find-cost-model model-name nil)))",
                "                 (when m",
                "                   (setf (getf (costm-props m) key) val)))))",
            ]
        )
        for p in props:
            lines.append(f"      (patch-prop '{sanitise_sym(p['model'])} {p['prop']} {int(p['value'])})")
        lines.append("      nil)")

    for a in api_calls:
        api_sym = sanitise_sym(a.get("api", "peripheral"))
        cmd = sanitise_text(a.get("command", "call"))
        kind = sanitise_sym(a.get("kind", "sync"))
        cpu_ns = int(a.get("cpu_ns", 0))
        p99_ns = int(a.get("p99_ns", 0) or 0)
        p99_part = f" :p99 {p99_ns}" if p99_ns > 0 else ""
        lines.extend(
            [
                "    (when (fboundp 'register-api-call)",
                f'      (register-api-call :{api_sym} "{cmd}" \'(:kind :{kind} :cost (:cpu {cpu_ns}{p99_part}))))',
            ]
        )

    for c in contends:
        m_sym = sanitise_sym(c.get("model", "host-bus"))
        r_sym = sanitise_sym(c.get("resource", "dram"))
        mbps = int(c.get("mbps", 0))
        eff = int(c.get("efficiency_permille", 1000) or 1000)
        if mbps > 0:
            lines.extend(
                [
                    "    (when (fboundp 'register-contend)",
                    f"      (register-contend '{m_sym} :share '((:{r_sym} :mbps {mbps} :efficiency-permille {eff}))))",
                ]
            )

    if target == "ps3-cell":
        lines.extend(
            [
                "    (let ((fn (and (find-package :isa.rsx)",
                '                   (find-symbol "CELL-REGISTER-PASS-HOST" :isa.rsx))))',
                "      (when (and fn (fboundp fn))",
                "        (funcall fn :cell)))",
            ]
        )
    lines.extend(
        [
            f"    *amberlith-cost-profile-{slug}*)",
            "",
            f"  (apply-amberlith-cost-{slug}))",
            "",
        ]
    )
    return "\n".join(lines)


def merge_peripheral_overlays(profile, p_metrics, p_props, p_rates, p_apis, p_contends, p_domains):
    if p_metrics:
        profile.setdefault("metrics", []).extend(p_metrics)
    if p_props:
        profile.setdefault("xspe_cost_props", []).extend(p_props)
    if p_rates:
        profile.setdefault("bufplan_rates_fs", {}).update(p_rates)
    if p_apis:
        profile.setdefault("xspe_api_calls", []).extend(p_apis)
    if p_contends:
        profile.setdefault("xspe_contend_resources", []).extend(p_contends)
    if p_domains:
        existing = set(profile.get("domains") or [])
        existing.update(p_domains)
        profile["domains"] = sorted(existing)


def export_report(text, slug_override=None, manifest_path=None):
    """Parses report text and returns (slug, profile_dict, lisp_text) or None."""
    objects = list(iter_json_objects(text))
    version = parse_version(objects)
    manifest_schema, manifest_by_id, manifest_by_ok = load_manifest(manifest_path)

    p_metrics, p_props, p_rates, p_apis, p_contends, p_domains = extract_manifest_metrics(
        objects, manifest_by_id, manifest_by_ok
    )

    profile = extract_cell_profile(objects, version, manifest_schema)
    if profile is not None:
        merge_peripheral_overlays(profile, p_metrics, p_props, p_rates, p_apis, p_contends, p_domains)
        if slug_override:
            profile["slug"] = sanitise_slug(slug_override, profile["slug"])
        lisp = render_cell_or_host_lisp(profile)
        return profile["slug"], profile, lisp

    gpu_profile, gpu_lisp = extract_gpu_profile(text, version, manifest_schema)
    if gpu_profile is not None:
        if p_metrics or p_props or p_rates or p_apis or p_contends:
            merge_peripheral_overlays(
                gpu_profile, p_metrics, p_props, p_rates, p_apis, p_contends, p_domains
            )
            if slug_override:
                gpu_profile["slug"] = sanitise_slug(slug_override, gpu_profile["slug"])
            # Unified multi-domain drop-in (GPU + CPU + NPU/DSP + memory/storage/media/network/...)
            return gpu_profile["slug"], gpu_profile, render_cell_or_host_lisp(gpu_profile)
        if slug_override:
            gpu_profile["slug"] = sanitise_slug(slug_override, gpu_profile["slug"])
        return gpu_profile["slug"], gpu_profile, gpu_lisp

    if p_metrics:
        hw_model = "Amberlith Universal Hardware Target"
        driver = ""
        target = "generic"
        slug = "hardware-profile"
        for obj in objects:
            if obj.get("type") == "note":
                txt = obj.get("text", "")
                if txt.startswith("hardware.profile:"):
                    m_hw = re.search(r"model=([^;]+)", txt)
                    m_drv = re.search(r"driver=([^;]+)", txt)
                    m_tgt = re.search(r"target=([^;]+)", txt)
                    m_slug = re.search(r"slug=([^;]+)", txt)
                    if m_hw:
                        hw_model = sanitise_text(m_hw.group(1))
                    if m_drv:
                        driver = sanitise_text(m_drv.group(1))
                    if m_tgt:
                        target = sanitise_slug(m_tgt.group(1), "generic")
                    if m_slug:
                        slug = sanitise_slug(m_slug.group(1), slug)
        if slug_override:
            slug = sanitise_slug(slug_override, slug)
        uni_profile = {
            "schema": "amberlith-cost-profile-v1",
            "manifest_schema": manifest_schema or "xspe-cost-manifest-v1",
            "target": target,
            "slug": slug,
            "hardware_model": hw_model,
            "driver": driver,
            "amberlith_version": version,
            "timebase_hz": 0,
            "cpu_cores": 0,
            "gpu_ok": "gpu" in p_domains,
            "domains": p_domains,
            "metrics": p_metrics,
            "bufplan_rates_fs": p_rates,
            "xspe_cost_props": p_props,
            "xspe_api_calls": p_apis,
            "xspe_contend_resources": p_contends,
        }
        return uni_profile["slug"], uni_profile, render_cell_or_host_lisp(uni_profile)

    pace_profile = extract_pace_profile(objects, version, manifest_schema)
    if pace_profile is not None:
        if slug_override:
            pace_profile["slug"] = sanitise_slug(slug_override, pace_profile["slug"])
        lisp = render_cell_or_host_lisp(pace_profile)
        return pace_profile["slug"], pace_profile, lisp

    return None


def main(argv=None):
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument("report", help="Amberlith report.jsonl or log capture")
    parser.add_argument(
        "--out-dir",
        help="directory to write cost_profile.json and xspe-cost-<slug>.lisp (stdout if omitted)",
    )
    parser.add_argument(
        "--format",
        choices=("lisp", "json", "both"),
        default="both",
        help="output format (default: both when --out-dir is set, lisp on stdout)",
    )
    parser.add_argument("--slug", help="override device slug in xspe-cost-<slug>.lisp")
    parser.add_argument(
        "--manifest",
        help="path to xspe cost-manifest.json (defaults to tools/xspe-cost-manifest.json if present)",
    )
    args = parser.parse_args(argv)

    try:
        with open(args.report, "rb") as f:
            text = f.read().decode("utf-8", "replace")
    except OSError as err:
        print(f"xspe-cost-export: {err}", file=sys.stderr)
        return 2

    exported = export_report(text, slug_override=args.slug, manifest_path=args.manifest)
    if exported is None:
        print(f"xspe-cost-export: no cost calibration or GPU probe data in {args.report}", file=sys.stderr)
        return 1

    slug, profile, lisp_text = exported
    json_text = json.dumps(profile, indent=2, sort_keys=False) + "\n"

    if args.out_dir:
        try:
            os.makedirs(args.out_dir, exist_ok=True)
            if args.format in ("json", "both"):
                with open(os.path.join(args.out_dir, "cost_profile.json"), "w", encoding="utf-8") as f:
                    f.write(json_text)
            if args.format in ("lisp", "both"):
                with open(os.path.join(args.out_dir, f"xspe-cost-{slug}.lisp"), "w", encoding="utf-8") as f:
                    f.write(lisp_text)
        except OSError as err:
            print(f"xspe-cost-export: {err}", file=sys.stderr)
            return 2
        return 0

    if args.format == "json":
        sys.stdout.write(json_text)
    else:
        sys.stdout.write(lisp_text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
