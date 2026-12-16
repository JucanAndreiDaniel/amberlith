# SPDX-FileCopyrightText: Copyright 2026 Amberlith contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Unit tests for tools/sync-xspe-cost-manifest.py and manifest-driven peripheral export."""

import contextlib
import importlib.util
import io
import json
import os
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)


def load_tool(name, filename):
    spec = importlib.util.spec_from_file_location(name, os.path.join(HERE, filename))
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


sync_tool = load_tool("sync_xspe_cost_manifest", "sync-xspe-cost-manifest.py")
export_tool = load_tool("xspe_cost_export", "xspe-cost-export.py")


SYNTHETIC_MANIFEST = {
    "schema": "xspe-cost-manifest-v1",
    "domains": [
        "cpu",
        "gpu",
        "npu_dsp",
        "coproc",
        "memory_bus",
        "storage_io",
        "media",
        "network",
        "window_display",
        "input",
        "timer_wait",
        "peripheral",
    ],
    "summary": {
        "total_probes": 7,
        "measured_probes": 4,
        "unmeasured_probes": 3,
    },
    "probes": [
        {
            "id": "cost_model:a64-host:prop:l2-miss-ns",
            "domain": "cpu",
            "peripheral_class": "cpu",
            "source_registry": "cost-models",
            "target_kind": "prop",
            "owner": "a64-host",
            "key": "l2-miss-ns",
            "unit": "ns",
            "measured": False,
            "value": None,
            "lisp_target": {
                "form": "defcostmodel",
                "owner": "a64-host",
                "section": ":props",
                "key": ":l2-miss-ns",
            },
        },
        {
            "id": "bufplan:adreno:rate:gpu.read.host-wb",
            "domain": "memory_bus",
            "peripheral_class": "memory_bus",
            "source_registry": "bufplan-hosts",
            "target_kind": "rate",
            "owner": "adreno",
            "key": "gpu.read.host-wb",
            "unit": "fs-per-byte",
            "measured": True,
            "value": 50000,
            "lisp_target": {
                "form": "define-buffer-host",
                "owner": ":adreno",
                "section": ":rates",
                "key": "(:gpu :read :host-wb)",
            },
        },
        {
            "id": "apicall:fastrpc:FASTRPC_IOCTL_INVOKE:cpu",
            "domain": "npu_dsp",
            "peripheral_class": "npu_dsp",
            "source_registry": "api-calls",
            "target_kind": "api-call",
            "owner": "fastrpc",
            "key": "FASTRPC_IOCTL_INVOKE.cpu",
            "unit": "ns",
            "measured": True,
            "value": 35000,
            "lisp_target": {
                "form": "defapicall",
                "owner": ":fastrpc",
                "section": ":cost",
                "key": '"FASTRPC_IOCTL_INVOKE" :cpu',
            },
        },
        {
            "id": "apicall:storage:nvme_rand_read_4k:cpu",
            "domain": "storage_io",
            "peripheral_class": "storage_io",
            "source_registry": "api-calls",
            "target_kind": "api-call",
            "owner": "storage",
            "key": "nvme_rand_read_4k.cpu",
            "unit": "ns",
            "measured": False,
            "value": None,
            "lisp_target": {
                "form": "defapicall",
                "owner": ":storage",
                "section": ":cost",
                "key": '"nvme_rand_read_4k" :cpu',
            },
        },
        {
            "id": "apicall:ffmpeg:send-packet:codec:h264",
            "domain": "media",
            "peripheral_class": "media",
            "source_registry": "api-calls",
            "target_kind": "codec-cost",
            "owner": "ffmpeg",
            "key": "send-packet.codec.h264",
            "unit": "ns",
            "measured": True,
            "value": 92472,
            "lisp_target": {
                "form": "defapicall",
                "owner": ":ffmpeg",
                "section": ":cost-by-codec",
                "key": '"send-packet" h264',
            },
        },
        {
            "id": "apicall:network:udp_loopback_rtt:cpu",
            "domain": "network",
            "peripheral_class": "network",
            "source_registry": "api-calls",
            "target_kind": "api-call",
            "owner": "network",
            "key": "udp_loopback_rtt.cpu",
            "unit": "ns",
            "measured": True,
            "value": 4200,
            "lisp_target": {
                "form": "defapicall",
                "owner": ":network",
                "section": ":cost",
                "key": '"udp_loopback_rtt" :cpu',
            },
        },
        {
            "id": "contend:soc-bus:resource:lpddr4x:mbps",
            "domain": "memory_bus",
            "peripheral_class": "memory_bus",
            "source_registry": "contend-models",
            "target_kind": "contend-resource",
            "owner": "soc-bus",
            "key": "lpddr4x.mbps",
            "unit": "mbps",
            "measured": False,
            "value": None,
            "lisp_target": {
                "form": "defcontend",
                "owner": "soc-bus",
                "section": ":resources",
                "key": "(:lpddr4x :mbps)",
            },
        },
    ],
}


class SyncXspeCostManifestTests(unittest.TestCase):
    def test_checked_in_header_loads_into_exporter_fallback(self):
        schema, by_id, _by_ok = export_tool.load_manifest(None)
        self.assertEqual(schema, "xspe-cost-manifest-v1")
        self.assertGreaterEqual(len(by_id), 100)
        self.assertIn("apicall:fastrpc:FASTRPC_IOCTL_INVOKE:cpu", by_id)
        self.assertIn("cost_model:cell-spu:prop:dispatch-overhead-ns", by_id)

    def test_core_list_follows_the_files_cmake_it_includes(self):
        # xspe's src/files.cmake as main has it: core/gfx's and core/audio's files.cmake included in the middle of
        # XSPE_LISP, their files in their place, before set(XSPE_CORE ...)
        with tempfile.TemporaryDirectory() as tmp:
            src = os.path.join(tmp, "src")
            for rel in ("core/package.lisp", "core/gfx/gfx.lisp", "core/audio/audio.lisp", "core/shade.lisp",
                        "core/cost.lisp", "core/gfx/bufplan.lisp", "core/contend.lisp"):
                os.makedirs(os.path.dirname(os.path.join(src, rel)), exist_ok=True)
                with open(os.path.join(src, rel), "w", encoding="utf-8") as f:
                    f.write("(in-package :core)\n")
            with open(os.path.join(src, "core", "gfx", "files.cmake"), "w", encoding="utf-8") as f:
                f.write("list(APPEND XSPE_LISP\n    ${CMAKE_CURRENT_LIST_DIR}/gfx.lisp)\n")
            with open(os.path.join(src, "core", "audio", "files.cmake"), "w", encoding="utf-8") as f:
                f.write("list(APPEND XSPE_LISP\n    ${CMAKE_CURRENT_LIST_DIR}/audio.lisp)\n")
            with open(os.path.join(src, "files.cmake"), "w", encoding="utf-8") as f:
                f.write(
                    "set(XSPE_LISP\n    ${CMAKE_CURRENT_LIST_DIR}/core/package.lisp)\n"
                    "include(${CMAKE_CURRENT_LIST_DIR}/core/gfx/files.cmake)\n"
                    "include(${CMAKE_CURRENT_LIST_DIR}/core/audio/files.cmake)\n"
                    "list(APPEND XSPE_LISP\n    ${CMAKE_CURRENT_LIST_DIR}/core/shade.lisp\n"
                    "    ${CMAKE_CURRENT_LIST_DIR}/core/cost.lisp)\n"
                    "set(XSPE_CORE ${XSPE_LISP})\n"
                )
            os.makedirs(os.path.join(tmp, "tools"))
            with open(os.path.join(tmp, "tools", "cost-manifest.lisp"), "w", encoding="utf-8") as f:
                f.write("(in-package :core)\n")
            said = io.StringIO()
            with contextlib.redirect_stderr(said):
                files = sync_tool.collect_xspe_inputs(tmp)
            rel = [os.path.relpath(p, tmp) for p in files]
            self.assertEqual(
                rel[:7],
                ["src/core/package.lisp", "src/core/gfx/gfx.lisp", "src/core/audio/audio.lisp",
                 "src/core/shade.lisp", "src/core/cost.lisp", "src/core/gfx/bufplan.lisp", "src/core/contend.lisp"],
            )
            self.assertEqual(rel[-1], "tools/cost-manifest.lisp")
            # the extras this fake tree lacks are said, not skipped in silence
            self.assertIn("lacks src/isa/x86/package.lisp", said.getvalue())

    def test_rejects_bad_schema_and_local_paths(self):
        with self.assertRaises(ValueError):
            sync_tool.validate_manifest({"schema": "wrong-v0", "probes": []})
        leaky = json.loads(json.dumps(SYNTHETIC_MANIFEST))
        leaky["probes"][0]["key"] = "/home/alice/secret"
        with self.assertRaises(ValueError):
            sync_tool.validate_manifest(leaky)

    def test_sync_generates_deterministic_header_and_detects_drift(self):
        with tempfile.TemporaryDirectory() as tmp:
            mpath = os.path.join(tmp, "manifest.json")
            hpath = os.path.join(tmp, "costmanifest_gen.h")
            jpath = os.path.join(tmp, "synced.json")
            with open(mpath, "w", encoding="utf-8") as f:
                json.dump(SYNTHETIC_MANIFEST, f)

            buf = io.StringIO()
            with contextlib.redirect_stdout(buf):
                rc = sync_tool.main(
                    ["--manifest", mpath, "--out-header", hpath, "--out-json", jpath]
                )
            self.assertEqual(rc, 0)
            with open(hpath, encoding="utf-8") as f:
                header = f.read()
            self.assertIn('#define COST_MANIFEST_SCHEMA "xspe-cost-manifest-v1"', header)
            self.assertIn('"npu_dsp"', header)
            self.assertIn('"storage_io"', header)
            self.assertIn('"network"', header)
            self.assertIn("apicall:fastrpc:FASTRPC_IOCTL_INVOKE:cpu", header)
            self.assertIn("apicall:storage:nvme_rand_read_4k:cpu", header)
            self.assertIn("apicall:network:udp_loopback_rtt:cpu", header)
            self.assertIn("contend:soc-bus:resource:lpddr4x:mbps", header)

            # --check passes cleanly
            with contextlib.redirect_stdout(io.StringIO()):
                rc_ok = sync_tool.main(
                    ["--manifest", mpath, "--out-header", hpath, "--out-json", jpath, "--check"]
                )
            self.assertEqual(rc_ok, 0)

            # Mutating header causes --check to fail with rc=1
            with open(hpath, "a", encoding="utf-8") as f:
                f.write("// drift\n")
            with contextlib.redirect_stderr(io.StringIO()):
                rc_drift = sync_tool.main(
                    ["--manifest", mpath, "--out-header", hpath, "--out-json", jpath, "--check"]
                )
            self.assertEqual(rc_drift, 1)

    def test_unified_multi_peripheral_export_from_synced_manifest(self):
        report = "\n".join(
            [
                json.dumps({"type": "note", "text": "Amberlith 1.32.0 (fixture) starting"}),
                json.dumps(
                    {
                        "type": "note",
                        "text": "hardware.profile: target=android; slug=sm6115-unified; model=Snapdragon 662 (A64 + Adreno 610 + Hexagon 683); driver=kgsl+fastrpc",
                    }
                ),
                json.dumps(
                    {
                        "type": "metric",
                        "suite": "periphcost",
                        "domain": "cpu",
                        "metric": "a64_l2_miss",
                        "unit": "ns",
                        "bytes": 64,
                        "ok": True,
                        "median": 48.5,
                        "samples": [47.0, 48.5, 51.0],
                        "manifest_id": "cost_model:a64-host:prop:l2-miss-ns",
                    }
                ),
                json.dumps(
                    {
                        "type": "metric",
                        "suite": "periphcost",
                        "domain": "gpu",
                        "metric": "adreno_gpu_read_wb",
                        "unit": "ns",
                        "bytes": 65536,
                        "ok": True,
                        "median": 3200.0,
                        "samples": [3100.0, 3200.0, 3400.0],
                        "mbps": 20480.0,
                        "manifest_id": "bufplan:adreno:rate:gpu.read.host-wb",
                    }
                ),
                json.dumps(
                    {
                        "type": "metric",
                        "suite": "periphcost",
                        "domain": "npu_dsp",
                        "metric": "hexagon_fastrpc_invoke",
                        "unit": "ns",
                        "bytes": 0,
                        "ok": True,
                        "median": 31200.0,
                        "samples": [29800.0, 31200.0, 44900.0],
                        "manifest_id": "apicall:fastrpc:FASTRPC_IOCTL_INVOKE:cpu",
                    }
                ),
                json.dumps(
                    {
                        "type": "metric",
                        "suite": "periphcost",
                        "domain": "storage_io",
                        "metric": "ufs_rand_read_4k",
                        "unit": "ns",
                        "bytes": 4096,
                        "ok": True,
                        "median": 85000.0,
                        "samples": [80000.0, 85000.0, 120000.0],
                        "manifest_id": "apicall:storage:nvme_rand_read_4k:cpu",
                    }
                ),
                json.dumps(
                    {
                        "type": "metric",
                        "suite": "periphcost",
                        "domain": "media",
                        "metric": "h264_decode_frame",
                        "unit": "ns",
                        "bytes": 0,
                        "ok": True,
                        "median": 74000.0,
                        "samples": [71000.0, 74000.0, 99000.0],
                        "manifest_id": "apicall:ffmpeg:send-packet:codec:h264",
                    }
                ),
                json.dumps(
                    {
                        "type": "metric",
                        "suite": "periphcost",
                        "domain": "network",
                        "metric": "udp_loopback",
                        "unit": "ns",
                        "bytes": 64,
                        "ok": True,
                        "median": 3900.0,
                        "samples": [3600.0, 3900.0, 6200.0],
                        "manifest_id": "apicall:network:udp_loopback_rtt:cpu",
                    }
                ),
                json.dumps(
                    {
                        "type": "metric",
                        "suite": "periphcost",
                        "domain": "memory_bus",
                        "metric": "lpddr4x_stream",
                        "unit": "mbps",
                        "bytes": 4194304,
                        "ok": True,
                        "median": 14900.0,
                        "samples": [14700.0, 14900.0, 15100.0],
                        "mbps": 14900.0,
                        "manifest_id": "contend:soc-bus:resource:lpddr4x:mbps",
                    }
                ),
            ]
        )
        with tempfile.TemporaryDirectory() as tmp:
            mpath = os.path.join(tmp, "manifest.json")
            with open(mpath, "w", encoding="utf-8") as f:
                json.dump(SYNTHETIC_MANIFEST, f)

            slug, profile, lisp = export_tool.export_report(report, manifest_path=mpath)
            self.assertEqual(slug, "sm6115-unified")
            self.assertEqual(profile["manifest_schema"], "xspe-cost-manifest-v1")
            for dom in ("cpu", "gpu", "npu_dsp", "storage_io", "media", "network", "memory_bus"):
                self.assertIn(dom, profile["domains"])
            self.assertIn("(:gpu :read :host-wb)", profile["bufplan_rates_fs"])
            self.assertIn("(patch-prop 'a64-host :l2-miss-ns 48)", lisp)
            self.assertIn('(register-api-call :fastrpc "FASTRPC_IOCTL_INVOKE"', lisp)
            self.assertIn('(register-api-call :storage "nvme_rand_read_4k"', lisp)
            self.assertIn('(register-api-call :ffmpeg "send-packet"', lisp)
            self.assertIn('(register-api-call :network "udp_loopback_rtt"', lisp)
            self.assertIn("(register-contend 'soc-bus :share '((:lpddr4x :mbps 14900", lisp)
            self.assertNotIn("/home/", lisp)


if __name__ == "__main__":
    unittest.main()
