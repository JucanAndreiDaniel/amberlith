// SPDX-FileCopyrightText: Copyright 2026 Amberlith contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/// Sets the active Amberlith run directory (for direct on-device cost_profile.json and
/// xspe-cost-android-<soc>.lisp export) and the display refresh rate reported by Java (0 if
/// headless / unavailable).
void AndroidSocCostSetContext(const char *run_dir, float display_refresh_hz);

/// Runs the universal Android all-subsystems hardware cost-calibration suite (`soccost`):
/// auto-discovers CPU clusters, measures A64/CPU ALU/NEON/branch/atomics/cache/RAM, GPU
/// KGSL/Vulkan transfer & compute dispatch, NPU/DSP FastRPC & NNAPI accelerators, storage,
/// OS/IPC, and display/audio, then exports zero-PII calibration files into the run folder.
void RunAndroidSocCost(void);

#ifdef __cplusplus
}
#endif
