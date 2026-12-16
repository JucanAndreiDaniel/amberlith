# SPDX-FileCopyrightText: Copyright 2026 Amberlith contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Unit tests for tools/xspe-cost-export.py across PS3 Cell, Android Adreno/Mali, and pace reports."""

import contextlib
import importlib.util
import io
import json
import os
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
SPEC = importlib.util.spec_from_file_location("xspe_cost_export", os.path.join(HERE, "xspe-cost-export.py"))
tool = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(tool)


def check_balanced_parens(lisp_text):
    depth = 0
    in_string = False
    escape = False
    for line in lisp_text.splitlines():
        for ch in line:
            if in_string:
                if escape:
                    escape = False
                elif ch == "\\":
                    escape = True
                elif ch == '"':
                    in_string = False
                continue
            if ch == ";":
                break
            if ch == '"':
                in_string = True
            elif ch == "(":
                depth += 1
            elif ch == ")":
                depth -= 1
                if depth < 0:
                    return False
    return depth == 0 and not in_string


CELL_REPORT = "\n".join(
    [
        json.dumps({"type": "note", "text": "Amberlith 1.32.0 (fixture) starting"}),
        json.dumps(
            {
                "type": "metric",
                "suite": "cellcost",
                "domain": "ppu",
                "metric": "ppu_tiny_scalar_128b",
                "unit": "ns",
                "bytes": 128,
                "ok": True,
                "median": 327.41,
                "samples": [278.35, 463.16, 327.41, 324.35, 449.81],
                "fnv1a": "0x83b9ac73",
            }
        ),
        json.dumps(
            {
                "type": "case",
                "suite": "cellcost",
                "name": "PPU tiny scalar control (128 B) and 79.8 MHz timebase",
                "tier": "exact",
                "expected_from": "spec",
                "result": "pass",
                "detail": "timebase=79800000 Hz; 128 B scalar median 327.41 ns",
                "us": 1,
            }
        ),
        json.dumps(
            {
                "type": "metric",
                "suite": "cellcost",
                "domain": "spu",
                "metric": "spu_tiny_offload_128b_wall",
                "unit": "ns",
                "bytes": 128,
                "ok": True,
                "median": 1887.09,
                "samples": [1482.71, 1887.09, 2136.47, 1856.27, 1891.23],
                "fnv1a": "0x83b9ac73",
            }
        ),
        json.dumps(
            {
                "type": "metric",
                "suite": "cellcost",
                "domain": "spu",
                "metric": "spu_tiny_offload_128b_dec",
                "unit": "ns",
                "bytes": 128,
                "ok": True,
                "median": 319.17,
                "samples": [317.92, 319.17, 317.92, 319.17, 319.17],
                "fnv1a": "0x83b9ac73",
            }
        ),
        json.dumps(
            {
                "type": "metric",
                "suite": "cellcost",
                "domain": "spu",
                "metric": "spu_6spe_stream_2m_wall",
                "unit": "ns",
                "bytes": 2097152,
                "ok": True,
                "median": 360037.59,
                "samples": [364548.87, 360037.59, 360914.79, 351942.36, 359423.56],
                "mbps": 11650.0,
                "fnv1a": "0x6b729dc5",
            }
        ),
        json.dumps(
            {
                "type": "metric",
                "suite": "cellcost",
                "domain": "ppu",
                "metric": "ppu_vmx_stream_2m",
                "unit": "ns",
                "bytes": 2097152,
                "ok": True,
                "median": 3545100.25,
                "samples": [3489298.25, 3830513.78, 3573345.86, 3545100.25, 2823383.46],
                "mbps": 1180.0,
                "fnv1a": "0x6b729dc5",
            }
        ),
        json.dumps(
            {
                "type": "metric",
                "suite": "cellcost",
                "domain": "rsx",
                "metric": "rsx_nv0039_copy_64k",
                "unit": "ns",
                "bytes": 65536,
                "ok": True,
                "median": 54624.06,
                "samples": [54323.31, 54624.06, 55639.10, 54373.43, 54924.81],
                "mbps": 1199.76,
            }
        ),
        json.dumps(
            {
                "type": "metric",
                "suite": "cellcost",
                "domain": "ppu",
                "metric": "ppu_gddr3_readback_64k",
                "unit": "ns",
                "bytes": 65536,
                "ok": True,
                "median": 8592443.61,
                "samples": [8459223.06, 8592443.61, 8672067.67, 8374799.50, 8845576.44],
                "mbps": 7.63,
            }
        ),
        json.dumps(
            {
                "type": "metric",
                "suite": "cellcost",
                "domain": "ppu",
                "metric": "ppu_gddr3_write_64k",
                "unit": "ns",
                "bytes": 65536,
                "ok": True,
                "median": 20000.0,
                "samples": [19900.0, 20000.0, 20100.0, 19950.0, 20050.0],
                "mbps": 3276.8,
            }
        ),
        json.dumps({"type": "summary", "passed": 5, "failed": 0, "skipped": 0, "crashed": 0}),
    ]
)

ADRENO_REPORT = "\n".join(
    [
        json.dumps({"type": "note", "text": "Amberlith 1.32.0 (fixture) starting"}),
        json.dumps(
            {
                "type": "note",
                "text": "adreno.device: manufacturer=Vendor; model=TestPhone; platform=bengal; soc=SM6115; android=16; sdk=36",
            }
        ),
        json.dumps(
            {
                "type": "note",
                "text": "adreno.kgsl: open=rw; chip_id=0x06010000; gpu_id=610; gmem_size=135168; ubwc_mode=1; highest_bank_bit=14",
            }
        ),
        json.dumps(
            {
                "type": "note",
                "text": "adreno.vulkan: vendor_id=0x5143; device_id=0x06010000; name=Adreno (TM) 610; driver=0x801f6000; cs_shared_mem=16384",
            }
        ),
        json.dumps(
            {
                "type": "note",
                "text": "adreno.kgsl_calls: samples=32; submit_median_ns=386459; submit_p99_ns=1128385; wait_median_ns=83542; wait_p99_ns=338958; fence_ok=0",
            }
        ),
    ]
)

PACE_REPORT = "\n".join(
    [
        json.dumps({"type": "note", "text": "Amberlith 1.32.0 (fixture) starting"}),
        json.dumps(
            {
                "type": "case",
                "suite": "pace-mem",
                "name": "sequential read",
                "tier": "none",
                "result": "pass",
                "detail": "",
                "us": 420,
            }
        ),
        json.dumps(
            {
                "type": "case",
                "suite": "pace-gpu",
                "name": "single quad",
                "tier": "none",
                "result": "pass",
                "detail": "",
                "us": 180,
            }
        ),
    ]
)


ANDROID_SOCCOST_REPORT = "\n".join(
    [
        json.dumps({"type": "note", "text": "Amberlith 1.32.0 (fixture) starting"}),
        json.dumps(
            {
                "type": "note",
                "text": "soccost.topology: soc=SM6115; platform=bengal; cpus=8; clusters=2; lse=0; cntfrq_hz=19200000; little=4x@1805MHz(0x51:0x801); big=4x@2016MHz(0x51:0x800)",
            }
        ),
        json.dumps(
            {
                "type": "note",
                "text": "hardware.profile: target=android; slug=android-sm6115; model=SM6115 (bengal, 4x@1805MHz, 4x@2016MHz, Adreno (TM) 610); driver=kgsl+vulkan+nnapi; timebase_hz=19200000; cpu_cores=8",
            }
        ),
        json.dumps(
            {
                "type": "metric",
                "suite": "soccost",
                "domain": "cpu",
                "metric": "cpu_big_alu_lat",
                "unit": "ns",
                "bytes": 0,
                "ok": True,
                "median": 0.501,
                "samples": [0.500, 0.501, 0.502, 0.501, 0.503],
            }
        ),
        json.dumps(
            {
                "type": "metric",
                "suite": "soccost",
                "domain": "cpu",
                "metric": "cpu_big_udiv_lat",
                "unit": "ns",
                "bytes": 0,
                "ok": True,
                "median": 6.250,
                "samples": [6.20, 6.25, 6.30, 6.24, 6.26],
            }
        ),
        json.dumps(
            {
                "type": "metric",
                "suite": "soccost",
                "domain": "cpu",
                "metric": "cpu_little_alu_lat",
                "unit": "ns",
                "bytes": 0,
                "ok": True,
                "median": 0.560,
                "samples": [0.558, 0.560, 0.561, 0.560, 0.562],
            }
        ),
        json.dumps(
            {
                "type": "metric",
                "suite": "soccost",
                "domain": "memory_bus",
                "metric": "mem_big_ram_read_16m",
                "unit": "mbps",
                "bytes": 16777216,
                "ok": True,
                "median": 8450.0,
                "samples": [8400.0, 8450.0, 8500.0, 8440.0, 8460.0],
                "mbps": 8450.0,
            }
        ),
        json.dumps(
            {
                "type": "metric",
                "suite": "soccost",
                "domain": "gpu",
                "metric": "vk_null_submit_wait",
                "unit": "ns",
                "bytes": 0,
                "ok": True,
                "median": 145000.0,
                "samples": [140000.0, 145000.0, 150000.0, 144000.0, 148000.0],
            }
        ),
        json.dumps(
            {
                "type": "metric",
                "suite": "soccost",
                "domain": "gpu",
                "metric": "vk_upload_1m",
                "unit": "mbps",
                "bytes": 1048576,
                "ok": True,
                "median": 2100.0,
                "samples": [2050.0, 2100.0, 2150.0, 2090.0, 2110.0],
                "mbps": 2100.0,
            }
        ),
        json.dumps(
            {
                "type": "metric",
                "suite": "soccost",
                "domain": "platform",
                "metric": "ipc_futex_wake",
                "unit": "ns",
                "bytes": 4,
                "ok": True,
                "median": 9200.0,
                "samples": [8900.0, 9200.0, 9800.0, 9100.0, 9300.0],
                "manifest_id": "apicall:android:kernel-wait:cpu",
            }
        ),
        json.dumps(
            {
                "type": "metric",
                "suite": "soccost",
                "domain": "storage_io",
                "metric": "storage_seq_read_1m",
                "unit": "mbps",
                "bytes": 1048576,
                "ok": True,
                "median": 620.0,
                "samples": [610.0, 620.0, 630.0, 618.0, 622.0],
                "mbps": 620.0,
            }
        ),
    ]
)


class XspeCostExportTests(unittest.TestCase):
    def test_ps3_cell_export_is_valid_drop_in_lisp_and_json(self):
        slug, profile, lisp = tool.export_report(CELL_REPORT)
        self.assertEqual(slug, "ps3-cell")
        self.assertEqual(profile["schema"], "amberlith-cost-profile-v1")
        self.assertEqual(profile["timebase_hz"], 79800000)
        self.assertTrue(profile["gpu_ok"])
        self.assertIn("(:ppu :read :gddr3)", profile["bufplan_rates_fs"])
        self.assertIn("(:spu :stream :xdr)", profile["bufplan_rates_fs"])
        self.assertIn("SPDX-License-Identifier: GPL-3.0-or-later", lisp)
        self.assertIn("(in-package :core)", lisp)
        self.assertIn("(patch-prop 'cell-spu :xdr-effective-mbps 11650)", lisp)
        self.assertIn("(patch-prop 'cell-ppu :gddr3-read-mbps 8)", lisp)
        self.assertIn("(patch-prop 'rsx-nv47 :ppu-gddr3-read-mbps 8)", lisp)
        self.assertIn("CELL-REGISTER-PASS-HOST", lisp)
        self.assertTrue(check_balanced_parens(lisp))

    def test_adreno_gpu_report_exports_drop_in_defmodel(self):
        slug, profile, lisp = tool.export_report(ADRENO_REPORT)
        self.assertEqual(slug, "a610")
        self.assertEqual(profile["target"], "gpu-adreno")
        self.assertIn("SPDX-License-Identifier: GPL-3.0-or-later", lisp)
        self.assertIn("(in-package :isa.adreno)", lisp)
        self.assertIn("(defmodel a610", lisp)
        self.assertIn("IOCTL_KGSL_GPU_COMMAND", lisp)
        self.assertTrue(check_balanced_parens(lisp))

    def test_android_soccost_exports_a64_gpu_ipc_storage_drop_in(self):
        slug, profile, lisp = tool.export_report(ANDROID_SOCCOST_REPORT)
        self.assertEqual(slug, "android-sm6115")
        self.assertEqual(profile["target"], "android")
        self.assertEqual(profile["timebase_hz"], 19200000)
        self.assertEqual(profile["cpu_cores"], 8)
        self.assertTrue(profile["gpu_ok"])
        self.assertIn("(:cpu :read :lpddr)", profile["bufplan_rates_fs"])
        self.assertIn("(:cpu :upload :gpu)", profile["bufplan_rates_fs"])
        self.assertIn("(:storage :seq-read)", profile["bufplan_rates_fs"])
        self.assertIn("(patch-prop 'a64 :alu-lat-ps 501)", lisp)
        self.assertIn("(patch-prop 'a64-little :alu-lat-ps 560)", lisp)
        self.assertIn("(patch-prop 'adreno :vk-upload-1m-mbps 2100)", lisp)
        self.assertIn('(register-api-call :android "kernel-wait"', lisp)
        self.assertIn("(register-contend 'soc-bus :share '((:lpddr :mbps 8450", lisp)
        self.assertTrue(check_balanced_parens(lisp))

    def test_pace_report_exports_valid_profile(self):
        slug, profile, lisp = tool.export_report(PACE_REPORT, slug_override="My Device 01!")
        self.assertEqual(slug, "my-device-01")
        self.assertEqual(len(profile["metrics"]), 2)
        self.assertIn("(:gpu :dispatch)", profile["bufplan_rates_fs"])
        self.assertTrue(check_balanced_parens(lisp))

    def test_sanitise_strips_paths_ips_and_macs(self):
        cleaned = tool.sanitise_text("user /home/alice/dev ip 198.51.100.42 mac aa:bb:cc:dd:ee:ff")
        self.assertNotIn("/home/", cleaned)
        self.assertNotIn("198.51.100.42", cleaned)
        self.assertNotIn("aa:bb:cc:dd:ee:ff", cleaned)

    def test_cli_writes_both_files_into_out_dir(self):
        with tempfile.TemporaryDirectory() as tmp:
            rep = os.path.join(tmp, "report.jsonl")
            out_dir = os.path.join(tmp, "out")
            with open(rep, "w", encoding="utf-8") as f:
                f.write(CELL_REPORT)
            rc = tool.main([rep, "--out-dir", out_dir])
            self.assertEqual(rc, 0)
            self.assertTrue(os.path.isfile(os.path.join(out_dir, "cost_profile.json")))
            self.assertTrue(os.path.isfile(os.path.join(out_dir, "xspe-cost-ps3-cell.lisp")))

    def test_cli_exits_1_on_empty_report(self):
        with tempfile.TemporaryDirectory() as tmp:
            rep = os.path.join(tmp, "empty.jsonl")
            with open(rep, "w", encoding="utf-8") as f:
                f.write('{"type":"summary","passed":0,"failed":0,"skipped":0,"crashed":0}\n')
            err = io.StringIO()
            with contextlib.redirect_stderr(err):
                rc = tool.main([rep])
            self.assertEqual(rc, 1)

    def test_cli_refuses_a_desktop_soccost_report_by_its_target(self):
        # a Linux desktop's soccost run writes its own export; the Android mirror says so, naming the target
        linux = ANDROID_SOCCOST_REPORT.replace("target=android; slug=android-sm6115", "target=linux; slug=linux-x")
        with tempfile.TemporaryDirectory() as tmp:
            rep = os.path.join(tmp, "report.jsonl")
            with open(rep, "w", encoding="utf-8") as f:
                f.write(linux)
            err = io.StringIO()
            with contextlib.redirect_stderr(err):
                rc = tool.main([rep, "--out-dir", os.path.join(tmp, "out")])
            self.assertEqual(rc, 1)
            self.assertIn("target=linux", err.getvalue())
            self.assertIn("target=android's export alone", err.getvalue())
            self.assertFalse(os.path.exists(os.path.join(tmp, "out")))


if __name__ == "__main__":
    unittest.main()
