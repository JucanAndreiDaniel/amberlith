#!/usr/bin/env python3
# SPDX-FileCopyrightText: Copyright 2026 Amberlith contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Convert any Amberlith hardware report into a drop-in, PR-ready xspe calibration file.

    python3 tools/xspe-cost-export.py REPORT [--out-dir DIR] [--format lisp|json|both] [--slug SLUG]

Reads an Amberlith report.jsonl (or TTY/logcat capture carrying Amberlith JSON lines) from any
supported target:
  - PS3 Cell/SPU/RSX (`cellcost` suite `type: "metric"` / `type: "case"` records)
  - Android Adreno GPU (`adreno.*` notes and KGSL call latencies)
  - Android Mali GPU (`mali.*` notes and kbase/Vulkan properties)
  - Console / host timing (`pace-*` suite records)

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
JSON_START_RE = re.compile(r'\{.*"type"\s*:')
SLUG_BAD_RE = re.compile(r"[^a-z0-9]+")
PERSONAL_PATH_RE = re.compile(r"(?:/home/|/Users/|[A-Za-z]:\\)")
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


def sanitise_slug(raw, fallback="device"):
    text = SLUG_BAD_RE.sub("-", (raw or "").strip().lower()).strip("-")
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


def extract_cell_profile(objects, version):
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

    clean_metrics = []
    for m in metrics:
        rec = {
            "domain": sanitise_text(m.get("domain", "cell")),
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
        clean_metrics.append(rec)

    return {
        "schema": "amberlith-cost-profile-v1",
        "target": "ps3-cell",
        "slug": "ps3-cell",
        "hardware_model": "Cell Broadband Engine (PPE + 6x SPE + RSX)",
        "driver": "lv2",
        "amberlith_version": version,
        "timebase_hz": timebase_hz,
        "cpu_cores": 2,
        "spu_cores": 6,
        "gpu_ok": gpu_ok,
        "metrics": clean_metrics,
        "bufplan_rates_fs": rates,
        "xspe_cost_props": props,
    }


def extract_gpu_profile(text, version):
    gpu = load_gpu_reporter()
    data = gpu.parse_report(text)
    if not gpu.has_gpu_data(data):
        return None, None
    vendor = gpu.detect_vendor(data)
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
        for call_name, med_ns, _p99_ns in model.get("kgsl_calls") or []:
            if call_name == "IOCTL_KGSL_GPU_COMMAND":
                rates["(:submit :handle)"] = int(med_ns) * 1000000
            elif call_name == "IOCTL_KGSL_DEVICE_WAITTIMESTAMP_CTXTID":
                rates["(:gpu :wait)"] = int(med_ns) * 1000000

    profile = {
        "schema": "amberlith-cost-profile-v1",
        "target": target,
        "slug": slug,
        "hardware_model": hw_label,
        "driver": driver,
        "amberlith_version": version,
        "timebase_hz": 0,
        "cpu_cores": 0,
        "gpu_ok": True,
        "model": model,
        "metrics": [],
        "bufplan_rates_fs": rates,
        "xspe_cost_props": [],
    }
    return profile, lisp


def extract_pace_profile(objects, version):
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
    for c in cases:
        suite = sanitise_text(c.get("suite", "pace"))
        name = sanitise_text(c.get("name", ""))
        us = float(c["us"])
        metrics.append(
            {
                "domain": suite.removeprefix("pace-"),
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
        "target": "host",
        "slug": "pace-profile",
        "hardware_model": "Amberlith pace target",
        "driver": "",
        "amberlith_version": version,
        "timebase_hz": 0,
        "cpu_cores": 0,
        "gpu_ok": any(m["domain"] == "gpu" for m in metrics),
        "metrics": metrics,
        "bufplan_rates_fs": rates,
        "xspe_cost_props": [],
    }


def render_cell_or_host_lisp(profile):
    slug = sanitise_slug(profile.get("slug"), "device")
    target = sanitise_slug(profile.get("target"), "host")
    hw = sanitise_text(profile.get("hardware_model") or slug)
    driver = sanitise_text(profile.get("driver") or "")
    version = sanitise_text(profile.get("amberlith_version") or "unknown")
    rates = profile.get("bufplan_rates_fs") or {}
    props = profile.get("xspe_cost_props") or []

    lines = [
        f";;;; xspe-cost-{slug}.lisp - hardware cost-calibration profile for xspe.",
        ";;;; SPDX-License-Identifier: GPL-3.0-or-later",
        ";;;;",
        f";;;; Generated by Amberlith {version} on {hw}.",
    ]
    if driver:
        lines.append(f";;;; Driver / firmware: {driver}")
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
            f"      :target :{target}",
            f'      :hardware-model "{hw}"',
        ]
    )
    if driver:
        lines.append(f'      :driver "{driver}"')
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
            '    "Overlay hardware-measured Amberlith calibration properties onto loaded xspe cost models."',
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
            lines.append(f"      (patch-prop '{p['model']} {p['prop']} {int(p['value'])})")
        lines.append("      nil)")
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


def export_report(text, slug_override=None):
    """Parses report text and returns (slug, profile_dict, lisp_text) or None."""
    objects = list(iter_json_objects(text))
    version = parse_version(objects)

    profile = extract_cell_profile(objects, version)
    lisp = None
    if profile is not None:
        if slug_override:
            profile["slug"] = sanitise_slug(slug_override, profile["slug"])
        lisp = render_cell_or_host_lisp(profile)
        return profile["slug"], profile, lisp

    gpu_profile, gpu_lisp = extract_gpu_profile(text, version)
    if gpu_profile is not None:
        if slug_override:
            gpu_profile["slug"] = sanitise_slug(slug_override, gpu_profile["slug"])
        return gpu_profile["slug"], gpu_profile, gpu_lisp

    pace_profile = extract_pace_profile(objects, version)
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
    args = parser.parse_args(argv)

    try:
        with open(args.report, "rb") as f:
            text = f.read().decode("utf-8", "replace")
    except OSError as err:
        print(f"xspe-cost-export: {err}", file=sys.stderr)
        return 2

    exported = export_report(text, slug_override=args.slug)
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
