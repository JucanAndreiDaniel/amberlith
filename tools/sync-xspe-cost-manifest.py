#!/usr/bin/env python3
# SPDX-FileCopyrightText: Copyright 2026 Amberlith contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Sync xspe's declarative cost-probe manifest into Amberlith's portable C header and exporter catalog.

    python3 tools/sync-xspe-cost-manifest.py --manifest PATH [--out-header H] [--out-json J] [--check]
    python3 tools/sync-xspe-cost-manifest.py --xspe-src DIR --xspe-build DIR [--out-header H] [--out-json J]

Reads xspe's versioned universal cost manifest (`schema: "xspe-cost-manifest-v1"`, emitted by
xspe's `tools/cost-manifest.lisp`) with zero hardcoded domain or peripheral tables, and generates:
  - `source/costmanifest_gen.h`: compact, C11+C23-portable ROM-only probe & domain registry compiled
    into every Amberlith target executable (Host, Switch, Ounce, Android, PS4, PS3, PS2, PS1, Vita,
    GameCube, 3DS, NDS, GBA).
  - `tools/xspe-cost-manifest.json`: sanitised, deterministic manifest snapshot consumed by
    `tools/xspe-cost-export.py` so newly added xspe cost keys flow automatically into drop-in
    `xspe-cost-<hardware-slug>.lisp` files.

Standard library only."""

import argparse
import glob
import json
import os
import re
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEFAULT_HEADER = os.path.join(ROOT, "source", "costmanifest_gen.h")
DEFAULT_JSON = ""

EXPECTED_SCHEMA = "xspe-cost-manifest-v1"
PII_PATH_RE = re.compile(r"(?:/home/|/Users/|(?<![A-Za-z0-9_])[A-Za-z]:\\(?![\"']))")

# Compact target kinds embedded directly into C ROM tables (full insn-class / vkcost tables stay
# in tools/xspe-cost-manifest.json so constrained targets like GBA/NDS/PS1 keep minimal .rodata).
C_HEADER_KINDS = frozenset(
    {
        "prop",
        "rate",
        "api-call",
        "codec-cost",
        "size-cost",
        "source-latch",
        "contend-resource",
        "transfer",
    }
)


def c_escape(text):
    out = []
    for ch in str(text or ""):
        code = ord(ch)
        if ch == "\\":
            out.append("\\\\")
        elif ch == '"':
            out.append('\\"')
        elif 0x20 <= code < 0x7F:
            out.append(ch)
    return "".join(out)


def validate_manifest(data):
    if not isinstance(data, dict):
        raise ValueError("manifest root must be a JSON object")
    schema = data.get("schema")
    if schema != EXPECTED_SCHEMA:
        raise ValueError(f"unsupported manifest schema {schema!r} (expected {EXPECTED_SCHEMA!r})")
    probes = data.get("probes")
    if not isinstance(probes, list) or not probes:
        raise ValueError("manifest must contain a non-empty 'probes' array")
    raw_dump = json.dumps(data)
    if PII_PATH_RE.search(raw_dump):
        raise ValueError("manifest contains local filesystem path (must be zero-PII)")
    for idx, p in enumerate(probes):
        if not isinstance(p, dict):
            raise ValueError(f"probe[{idx}] is not an object")
        for req in ("id", "domain", "target_kind", "owner", "key", "unit", "measured", "lisp_target"):
            if req not in p:
                raise ValueError(f"probe[{idx}] missing required field {req!r}")
    return data


# A Lisp file a files.cmake names, or a files.cmake it includes, both from its own folder
CMAKE_LISP_TOKEN = re.compile(
    r"\$\{CMAKE_CURRENT_LIST_DIR\}/([A-Za-z0-9_./-]+\.lisp)"
    r"|include\s*\(\s*\$\{CMAKE_CURRENT_LIST_DIR\}/([A-Za-z0-9_./-]+files\.cmake)\s*\)"
)


def cmake_lisp_files(text, base):
    """The .lisp files TEXT (a files.cmake's, in folder BASE) names, in order, each files.cmake it includes giving
    its own in their place, as CMake appends them to XSPE_LISP"""
    out = []
    for m in CMAKE_LISP_TOKEN.finditer(text):
        if m.group(1):
            out.append(os.path.join(base, m.group(1)))
        else:
            included = os.path.join(base, m.group(2))
            with open(included, encoding="utf-8") as f:
                out.extend(cmake_lisp_files(f.read(), os.path.dirname(included)))
    return out


def collect_xspe_inputs(xspe_src):
    """Collects xspe core + ISA cost + hostisa peripheral files without requiring a CMake test driver. XSPE_CORE is
    src/files.cmake's XSPE_LISP up to set(XSPE_CORE ...), the files.cmake it includes on the way (core/gfx,
    core/audio) read in their place; an extra the tree lacks is said on standard error, not skipped silently."""
    files_cmake = os.path.join(xspe_src, "src", "files.cmake")
    if not os.path.isfile(files_cmake):
        raise FileNotFoundError(f"not an xspe source tree (missing {files_cmake})")

    core_files = []
    with open(files_cmake, encoding="utf-8") as f:
        text = f.read()
    m = re.search(r"set\s*\(\s*XSPE_LISP\b(.*?)\n\s*set\s*\(\s*XSPE_CORE\b", text, re.S)
    if not m:
        raise ValueError("could not find XSPE_LISP -> XSPE_CORE block in src/files.cmake")
    for p in cmake_lisp_files(m.group(1), os.path.dirname(files_cmake)):
        if not os.path.isfile(p):
            raise FileNotFoundError(f"src/files.cmake names {p}, which the tree lacks")
        if p not in core_files:
            core_files.append(p)

    missing = []
    for extra in (
        "src/core/gfx/bufplan.lisp",
        "src/core/contend.lisp",
        "src/isa/x86/package.lisp",
        "src/isa/x86/cost/znver4.lisp",
        "src/isa/spirv/package.lisp",
        "src/isa/spirv/cost/amd/rdna2/navi22.lisp",
        "src/isa/ppc/package.lisp",
        "src/isa/ppc/cost.lisp",
        "src/isa/spu/package.lisp",
        "src/isa/spu/cost.lisp",
        "src/isa/rsx/package.lisp",
        "src/isa/rsx/cost.lisp",
        "src/isa/adreno/package.lisp",
        "src/isa/adreno/cost.lisp",
        "src/isa/rdna/package.lisp",
        "src/isa/rdna/cost.lisp",
        "src/isa/hexagon/package.lisp",
        "src/isa/hexagon/cost.lisp",
        "src/isa/air/package.lisp",
        "src/isa/air/cost/apple-m5.lisp",
        "src/isa/i915/package.lisp",
        "src/isa/i915/wait.lisp",
        "src/isa/mali/package.lisp",
        "src/isa/mali/wait.lisp",
        "src/isa/mtl/package.lisp",
        "src/isa/mtl/wait.lisp",
        "src/isel/package.lisp",
        "src/isel/grv.lisp",
        "src/isel/hostisa.lisp",
    ):
        p = os.path.join(xspe_src, extra)
        if not os.path.isfile(p):
            missing.append(extra)
        elif p not in core_files:
            core_files.append(p)
    if missing:
        print(f"sync-xspe-cost-manifest: the xspe tree lacks {', '.join(missing)}; their registries are not read",
              file=sys.stderr)

    for sub in ("media", "wait", "input", "window", "platform", "gpu"):
        for p in sorted(glob.glob(os.path.join(xspe_src, "src", "hostisa", sub, "*.lisp"))):
            if os.path.basename(p).startswith("d3dkmt"):
                continue
            if p not in core_files:
                core_files.append(p)

    manifest_lisp = os.path.join(xspe_src, "tools", "cost-manifest.lisp")
    if not os.path.isfile(manifest_lisp):
        raise FileNotFoundError(f"xspe tree missing {manifest_lisp}")
    core_files.append(manifest_lisp)
    return core_files


def fetch_manifest_from_xspe(xspe_src, xspe_build):
    ctil = os.path.join(xspe_build, "tools", "ctil", "ctil")
    if not os.path.isfile(ctil):
        raise FileNotFoundError(f"ctil binary not found at {ctil}")
    inputs = collect_xspe_inputs(xspe_src)
    with tempfile.NamedTemporaryFile("w", suffix=".lisp", delete=False, encoding="utf-8") as tf:
        tf.write("(core::emit-cost-manifest *standard-output*)\n")
        driver = tf.name
    try:
        proc = subprocess.run(
            [ctil, "--eval", *inputs, driver],
            capture_output=True,
            text=True,
            check=False,
        )
        if proc.returncode != 0:
            raise RuntimeError(f"ctil --eval failed (rc={proc.returncode}):\n{proc.stderr}")
        return validate_manifest(json.loads(proc.stdout))
    finally:
        try:
            os.unlink(driver)
        except OSError:
            pass


def select_header_probes(data):
    """Selects deterministic, compact probe entries for C ROM tables."""
    selected = []
    for p in data["probes"]:
        kind = p.get("target_kind", "")
        measured = bool(p.get("measured"))
        if kind in C_HEADER_KINDS or (not measured and kind != "command-fit"):
            selected.append(p)
    selected.sort(key=lambda x: str(x["id"]))
    return selected


def render_c_header(data):
    summary = data.get("summary") or {}
    probes = data.get("probes") or []
    header_probes = select_header_probes(data)

    domain_total = {}
    domain_unmeas = {}
    for p in probes:
        dom = str(p.get("domain", "peripheral"))
        domain_total[dom] = domain_total.get(dom, 0) + 1
        if not p.get("measured"):
            domain_unmeas[dom] = domain_unmeas.get(dom, 0) + 1
    domains = sorted(domain_total.keys())

    lines = [
        "// SPDX-FileCopyrightText: Copyright 2026 Amberlith contributors",
        "// SPDX-License-Identifier: GPL-3.0-or-later",
        "//",
        "// Auto-generated by tools/sync-xspe-cost-manifest.py from xspe's declarative",
        "// tools/cost-manifest.lisp (schema xspe-cost-manifest-v1). Do not hand-edit.",
        "// Portable C11 + C23 ROM-only catalog compiled into every Amberlith target executable.",
        "",
        "#pragma once",
        "",
        "#include <stdbool.h>",
        "#include <stddef.h>",
        "#include <stdint.h>",
        "",
        "#ifdef __cplusplus",
        'extern "C" {',
        "#endif",
        "",
        f'#define COST_MANIFEST_SCHEMA "{c_escape(data["schema"])}"',
        f"#define COST_MANIFEST_TOTAL_PROBES {int(summary.get('total_probes', len(probes)))}u",
        f"#define COST_MANIFEST_MEASURED_PROBES {int(summary.get('measured_probes', 0))}u",
        f"#define COST_MANIFEST_UNMEASURED_PROBES {int(summary.get('unmeasured_probes', 0))}u",
        f"#define COST_MANIFEST_DOMAIN_COUNT {len(domains)}u",
        f"#define COST_MANIFEST_HEADER_PROBE_COUNT {len(header_probes)}u",
        "",
        "typedef struct {",
        "    const char *name;",
        "    uint32_t total_probes;",
        "    uint32_t unmeasured_probes;",
        "} CostManifestDomainSpec;",
        "",
        "typedef struct {",
        "    const char *id;",
        "    const char *domain;",
        "    const char *registry;",
        "    const char *target_kind;",
        "    const char *owner;",
        "    const char *key;",
        "    const char *unit;",
        "    bool measured;",
        "    const char *lisp_form;",
        "    const char *lisp_owner;",
        "    const char *lisp_section;",
        "    const char *lisp_key;",
        "} CostManifestProbeSpec;",
        "",
        "#ifdef COST_MANIFEST_DEFINE_TABLES",
        "static const CostManifestDomainSpec kCostManifestDomains[COST_MANIFEST_DOMAIN_COUNT] = {",
    ]
    for dname in domains:
        lines.append(
            f'    {{ "{c_escape(dname)}", {domain_total[dname]}u, {domain_unmeas.get(dname, 0)}u }},'
        )
    lines.extend(
        [
            "};",
            "",
            "static const CostManifestProbeSpec kCostManifestProbes[COST_MANIFEST_HEADER_PROBE_COUNT] = {",
        ]
    )
    for p in header_probes:
        lt = p.get("lisp_target") or {}
        reg = p.get("registry") or p.get("source_registry") or ""
        meas = "true" if p.get("measured") else "false"
        lines.append(
            "    {"
            f' "{c_escape(p["id"])}", "{c_escape(p["domain"])}", "{c_escape(reg)}",'
            f' "{c_escape(p["target_kind"])}", "{c_escape(p["owner"])}", "{c_escape(p["key"])}",'
            f' "{c_escape(p["unit"])}", {meas}, "{c_escape(lt.get("form", ""))}",'
            f' "{c_escape(lt.get("owner", ""))}", "{c_escape(lt.get("section", ""))}",'
            f' "{c_escape(lt.get("key", ""))}"'
            " },"
        )
    lines.extend(
        [
            "};",
            "#endif",
            "",
            "#ifdef __cplusplus",
            "}",
            "#endif",
            "",
        ]
    )
    return "\n".join(lines)


def render_compact_json(data):
    """Writes a deterministic, zero-PII manifest snapshot for tools/xspe-cost-export.py."""
    return json.dumps(data, indent=2, sort_keys=False) + "\n"


def main(argv=None):
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    src_group = parser.add_mutually_exclusive_group(required=True)
    src_group.add_argument("--manifest", help="Path to xspe cost-manifest.json")
    src_group.add_argument("--xspe-src", help="Path to local xspe source checkout")
    parser.add_argument(
        "--xspe-build",
        help="Path to local xspe build directory containing tools/ctil/ctil (required with --xspe-src)",
    )
    parser.add_argument(
        "--out-header",
        default=DEFAULT_HEADER,
        help="Output C header path (default: source/costmanifest_gen.h)",
    )
    parser.add_argument(
        "--out-json",
        default=DEFAULT_JSON,
        help="Output manifest JSON snapshot path (default: tools/xspe-cost-manifest.json; pass '' to skip)",
    )
    parser.add_argument(
        "--check",
        action="store_true",
        help="Verify generated files match disk without writing (exit 1 on drift)",
    )
    args = parser.parse_args(argv)

    try:
        if args.manifest:
            with open(args.manifest, encoding="utf-8") as f:
                data = validate_manifest(json.load(f))
        else:
            if not args.xspe_build:
                parser.error("--xspe-build is required with --xspe-src")
            data = fetch_manifest_from_xspe(args.xspe_src, args.xspe_build)
    except (OSError, ValueError, RuntimeError) as err:
        print(f"sync-xspe-cost-manifest: {err}", file=sys.stderr)
        return 2

    header_text = render_c_header(data)
    json_text = render_compact_json(data) if args.out_json else None

    if args.check:
        drift = []
        if not os.path.isfile(args.out_header):
            drift.append(f"missing {args.out_header}")
        else:
            with open(args.out_header, encoding="utf-8") as f:
                if f.read() != header_text:
                    drift.append(f"drift in {args.out_header}")
        if json_text is not None:
            if not os.path.isfile(args.out_json):
                drift.append(f"missing {args.out_json}")
            else:
                with open(args.out_json, encoding="utf-8") as f:
                    if f.read() != json_text:
                        drift.append(f"drift in {args.out_json}")
        if drift:
            for d in drift:
                print(f"sync-xspe-cost-manifest: {d}", file=sys.stderr)
            return 1
        print(
            f"sync-xspe-cost-manifest: OK ({data['summary']['total_probes']} probes, "
            f"{len(select_header_probes(data))} in C header)"
        )
        return 0

    os.makedirs(os.path.dirname(os.path.abspath(args.out_header)), exist_ok=True)
    with open(args.out_header, "w", encoding="utf-8") as f:
        f.write(header_text)
    if json_text is not None:
        os.makedirs(os.path.dirname(os.path.abspath(args.out_json)), exist_ok=True)
        with open(args.out_json, "w", encoding="utf-8") as f:
            f.write(json_text)

    print(
        f"sync-xspe-cost-manifest: wrote {args.out_header} "
        f"({data['summary']['total_probes']} total probes, {len(select_header_probes(data))} in C header)"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
