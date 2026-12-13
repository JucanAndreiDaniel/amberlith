// SPDX-FileCopyrightText: Copyright 2026 Amberlith contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

/// Configures the PS3 Cell/SPU/RSX hardware cost-calibration suite before RunnerSteps runs it:
/// @p run_directory is where `cost_profile.json` and the drop-in `xspe-cost-ps3-cell.lisp` are
/// written (may be nullptr to skip file export); @p timing is false under `notime`, which skips
/// every timed calibration case with reason `asked`.
void Ps3CellCostConfigure(const char *run_directory, bool timing);

/// Runs the PS3 Cell/SPU/RSX hardware cost-calibration suite (`cellcost`, pace family):
///   1. PPU tiny scalar control (128 B) and 79.8 MHz hardware timebase (`mftb`)
///   2. SPU mailbox/kickoff round-trip and 128 B MFC DMA latency (wall + SPU decrementer)
///   3. 1x SPE 16 KiB MFC DMA and 64 KiB SIMD SAXPY vs PPU VMX
///   4. 6x SPE 2 MiB double-buffered XDR streaming vs PPU VMX L2-thrashing baseline
///   5. RSX NV0039 64 KiB local-to-local copy + clear vs uncached PPU 64 KiB GDDR3 readback
/// Every SPU and RSX poll loop has a bounded `mftb` timeout guard.
void RunPs3CellCost(void);
