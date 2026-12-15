#pragma once
#include "contracts/types.h"

namespace zapt {

// Launches the native Win32 dark-mode benchmark GUI.
int run_gui(const CpuInfo& cpu);

// Launches the native Win32 GUI and executes the automated 10-gate GUI self-test
// (exercises every Win32 control, official locks, Verify All ISAs, Copy Report,
// cancel/restart safety, soak, and JSON/BMP export). Returns 0 on PASS, 1 on FAIL.
int run_gui_selftest(const CpuInfo& cpu, bool quick_mode);

} // namespace zapt
