# Zeo_Acinuz Path Tracer Benchmark V2.01 — Architecture Map (x86-64 & ARM64)

> **AI & Contributor Contract:** Read this file first before modifying any source module.
> Every `.cpp` module enforces a strict one-way `#include` graph across **5 architectural layers** (`23` `.cpp` + `18` `.h` C++ files + pure-SDK Android Java UI). On Windows x64 (`build.bat`), layers compile into 4 internal static libraries (`zapt_core.lib`, `zapt_isa.lib`, `zapt_guard.lib`, `zapt_ui.lib`) linked via `/LTCG` into one standalone `/MT` executable (`ZeoAcinuzPathTracer_V20.exe`). On Mainline Linux x86-64 (`build_linux_x64.sh`), the same shared Contracts, Core, and Guard layers link against isolated non-LTO GCC/Clang x86-64 SIMD translation units (`isa_sse42.cpp`, `isa_avx2.cpp`, `isa_avx512.cpp`). On Windows ARM64, Android ARM64, Mainline Linux ARM64, and macOS Apple Silicon, they link against isolated non-LTO ARM64 SIMD translation units (`isa_neon.cpp`, `isa_sve.cpp`).

---

## 1. Non-Negotiable Invariants
1. **Bit-Exact Cross-ISA, Cross-Arch, Cross-Bucket & Cross-Ramp Determinism:** `Scalar`, `SSE4.2`, `AVX2`, `AVX-512` (x86-64), `NEON`, and `VLA SVE` (`128-bit` `CWBVH4` / `>=256-bit` `CWBVH8` on ARM64) — across every bucket size (`8x8`–`256x256`), every ramp mode (`--ramp-ms 0..2000`), persistent multi-pass soaks, and every core/thread topology (`1T` up to `2,048C / 2,048T` across 32 Windows Processor Groups) — MUST produce 0-byte identical RGB24 framebuffers and matching SHA-256 hashes.
2. **FP Contraction Disabled:** Every math/traversal/shading translation unit MUST disable FMA contraction (`#pragma fp_contract(off)` / `/fp:precise` on MSVC; `-ffp-contract=off -fno-fast-math` + `#pragma STDC FP_CONTRACT OFF` on GCC/Clang) and use `src/contracts/det_math.h` or `src/contracts/bsdf_pod.h` (never CRT `sinf`/`cosf`/`powf`, FMA contraction, or reciprocal estimates).
3. **Zero External Dependencies:** Pure C++20 + native OS APIs only (clean-room `src/contracts/sha256.h` replaces `bcrypt.lib`).
   - **Windows x64 (`/MT`):** `KERNEL32`, `USER32`, `GDI32`, `COMDLG32` only.
   - **Windows ARM64 (`/MT`):** `KERNEL32`, `USER32`, `GDI32`, `COMDLG32`, `ADVAPI32` (`RegGetValueA` CPU brand query).
   - **Mainline Linux (x86-64 & ARM64):** Portable glibc (`-static-libstdc++ -static-libgcc`, only `libc`/`libm`/`libpthread`) or zero-dependency `--static` ELF via `musl-g++`/`zig c++`/`g++ -static` (`-Wl,-z,stack-size=2097152` + `2 MB` `pthread_attr_setstacksize`).
   - **Android / macOS ARM64:** Standard platform libc/pthreads only (`-static-libstdc++` on Android API 29+).
4. **Coarse Per-Bucket Isolated Non-LTO SIMD Units (Zero-COMDAT Guarantee):** `isa_sse42.cpp` (baseline x64), `isa_avx2.cpp` (`/arch:AVX2`), `isa_avx512.cpp` (`/arch:AVX512`), `isa_neon.cpp` (baseline `-march=armv8-a`), and `isa_sve.cpp` (`-march=armv8-a+sve`) MUST disable LTO (`/GL` omitted on MSVC, `-fno-lto` on GCC/Clang), define `#define ZAPT_SIMD_KERNEL_ONLY` before including `contracts/accel_types.h` and `contracts/bsdf_pod.h`, and MUST NOT include STL containers or OS headers. Each SIMD `.obj`/`.o` exports strictly its ABI entrypoints (`render_bucket_*`, `intersect_packet_*`, `intersect_single_*`, `kernel_isa_tag_*`, plus `query_sve_vl_bytes_sve` for SVE) and **0 weak/inline COMDAT symbols**.
5. **Single-Thread Core Saturation (SMT-Less Wide-Core Fairness):** All five SIMD backends (`SSE4.2`, `AVX2`, `AVX-512`, `NEON`, `SVE`) run a single-site pointer-swap **2-way continuous-refill secondary BVH pool** with branchless `1L/1L` L1 prefetching (`1.66 KB` L1D footprint, `0` hot-loop vector reloads/per-step `vzeroupper`, hoisted per-tile scratch buffers) so non-SMT heterogeneous hybrid (`P`/`E`/`LP-E`, big.LITTLE) and wide cores hide L2/L3/DRAM latency inside 1 thread without thrashing `32 KB` L1D caches or `10`-LFB prefetch queues.
6. **Telemetry-Safe Priority, Persistent Zero-Spike Soak & 2,048T Scaling:** On Windows, `verify_guard.cpp` sets `NORMAL_PRIORITY_CLASS`, persistent worker threads run at `THREAD_PRIORITY_BELOW_NORMAL` with OS power-throttling opt-out active (`SetThreadInformation`), and the Win32 GUI thread runs at `THREAD_PRIORITY_ABOVE_NORMAL`. `render_soak_mt()` scales Soft-Start/Soft-Stop waves (`8` `<= 64T`, `16` `<= 256T`, `32` `<= 2,048T`) with 40 ms Wave-0 Vcore pull-down, Soft-Bridge Cooldown, deferred final SHA, oversubscription safety, and adaptive lock-free batched tile claiming (`4`/`8` tiles bulk → `1` tail).

---

## 2. Strict-LCD DDR5/LPDDR5 Cache Ladder & Canonical Reference Hashes
- **Geometry FNV-1a (`kExpectedGeomHash`) & Exact Measured Working Sets (`Tree + Hot + ColdShade + Textures`):**
  - `D1` (`32 KB` L1D/L0D floor — `118` tris, `0` textures): `0x87a322b2b9a38fe5` (`14.12 KB` 8-wide / `15.27 KB` 4-wide / `14.74 KB` Scalar)
  - `D2` (`128 KB` L2 floor — `582` tris, `2x 32x32` RGB = `6 KB`) **[Official Anchor]**: `0xa13a711672c510e8` (`77.69 KB` 8-wide / `81.75 KB` 4-wide / `78.87 KB` Scalar)
  - `D3` (`4 MB` L3/SLC floor — `21,592` tris, `2x 256x256` RGB = `384 KB`): `0x266d04f74562e7ce` (`2.95 MB` 8-wide / `3.00 MB` 4-wide / `3.08 MB` Scalar)
  - `D4` (`> 512 MB` DRAM spill — `4,481,048` tris, `2x 4096x4096` RGB = `96 MB`): `0xb932df290b7fac02` (`~633 MB` 8-wide / `~637 MB` 4-wide / `~662 MB` Scalar)
- **Canonical Full-Frame & Sentinel SHA-256 (Locked Across x86-64 & ARM64):**
  - Golden Sentinel (`64x36 @ 4 spp, D2, 8b`): `63c85c40ff78d8fbcaef60031a402e3a6a602502c70ad3b50c109b6b8fc210ec`
  - `CLASSIC-1080P` (`1920x1080 @ 16 spp, D2, 6b`): `5e341cbdd52efdbfb39b552038ca001548af0e91e7bb04c8c64a9e8947a85191`
  - `XTREME-4K` Official (`3840x2160 @ 512 spp, D2, 8b`): `591f16e3fe12a3c133309fb99f5cf7434554b536a335d56e376847c495616a4a`
  - Custom Detail 4 4K Reference (`3840x2160 @ 512 spp, D4, 8b`): `680ff5a5df97abec7304d48ebb8dcb3482ba7ba3bffc9e9439a64346a6ad33a9`

---

## 3. Module Map & Strict One-Way Dependency Rules (23 `.cpp` + 18 Headers + Android APK Layer)

### Layer 0 — Frozen Contracts (`src/contracts/`, Headers Only)
| File | Owns | Forbidden Includes |
| :--- | :--- | :--- |
| `contracts/types.h` | Shared POD/data structs (`Vec3`, `Ray`, `Scene`, `CpuInfo` incl. `l2_min_kb`/`has_neon`/`has_sve`/`sve_vl_bytes`, `BenchRequest`, `BenchResult`, `GuardEnv`), `IsaPath` (`Scalar..SVE`), `OfficialPreset` (`D2`), `PinMode`, `is_valid_bucket_size()` (`8..256`), limits (`kBenchVersion="V2.01"`, `kMaxBenchThreads=2048`, `kDefaultRampMs=160`, `kMaxRampMs=2000`, `kMaxBenchSpp=16384`, `kMaxDurationSec=86400`) | Any project header, `<windows.h>` |
| `contracts/det_math.h` | Deterministic float32 `det_sincos`, `det_log2f`, `det_exp2f`, `det_gamma_22`, `exp2_i8`, `xor_sign_f32` | Any project header, `<windows.h>` |
| `contracts/sha256.h` | Clean-room RFC 6234 / FIPS 180-4 `sha256_hex()` (zero OS crypto dependencies across Windows, Android, Linux, macOS) | Any project header, `<windows.h>` |
| `contracts/accel_types.h` | `HotTri`, `ColdShade`, `HotBvh2Node`, `QBvh4Node`, `QBvh8Node`, `TriBlock4`, `TriBlock8`, `AccelView`, `PacketRay16`, `FastAccel`, coarse per-bucket SIMD ABI (`render_bucket_*`, `intersect_packet_*`, `intersect_single_*`, `query_sve_vl_bytes_sve`) | `core/*`, `guard/*`, `ui/*`, `<windows.h>` |
| `contracts/bsdf_pod.h` | Pure-POD, zero-STL, `static inline` internal-linkage `MaterialPod`, `TexturePodView`, `CameraPod`, `BucketTaskPod`, PCG32, deterministic math (`_mm_sqrt_ss` on x86, `vsqrt_f32` via `<arm_neon.h>`/`<arm64_neon.h>` on ARM64), BSDF, RGB24 encode, & UB-free cancel polling | Any STL/OS header (`<vector>`, `<cmath>`, `<windows.h>`) |

### Layer 1 — Core Engine (`src/core/` → `build\lib\zapt_core.lib` on Win64)
| Module | Owns | Allowed Local Includes |
| :--- | :--- | :--- |
| `core/scene_generator.h/.cpp` | Strict-LCD `D1` (`32 KB` L1D, `118` tris, `0` tex), `D2` (`128 KB` L2, `582` tris, `32x32` tex), `D3` (`4 MB` L3, `21,592` tris, `256x256` tex), `D4` (DRAM, `4.48M` tris, `4096x4096` tex), FNV-1a geometry hash | `contracts/types.h`, `contracts/det_math.h` |
| `core/bvh_builder.h/.cpp` | 3-axis 12-bin SAH binary BVH + reference `intersect_bvh()` | `contracts/types.h`, `contracts/det_math.h` |
| `core/bvh_wide.h/.cpp` | `build_fast_accel()`, `ensure_qbvh4()`, `ensure_qbvh8()` | `contracts/accel_types.h`, `contracts/det_math.h` |
| `core/shader_bsdf.h/.cpp` | Reference & Spot-Verify BSDF shading, camera basis, filmic tonemap | `contracts/types.h`, `contracts/accel_types.h`, `contracts/det_math.h` |
| `core/cpu_topology.h/.cpp` | Cross-platform CPU identity, ISA caps (Win32 `__cpuid`/`_xgetbv`, Linux `<cpuid.h>`/`xgetbv(0)`, ARM64 `getauxval(AT_HWCAP)`/`HWCAP_SVE`), cache/SMT/NUMA/hybrid ranking (Win32 `CpuSet`/`RelationCache` with zero-L3 summary parity, Linux sysfs `core_cpus_list`/`thread_siblings_list`/`node*`/`shared_cpu_list`, Win ARM64 Registry, Android `ro.soc.model` + uniform `cpuinfo_max_freq`/`midr_el1` tier key space, macOS `sysctlbyname` `hw.perflevel0/1` + Mach `host_statistics64(HOST_VM_INFO64)` available RAM (Linux sysfs guarded out of `__APPLE__`)), `resolve_thread_slots()`, texture-inclusive `classify_cache_advisory()` | `contracts/types.h`, `contracts/accel_types.h`, `guard/verify_guard.h` |
| `core/bench_config.h/.cpp` | Official `D2` preset ladder + `CLASSIC-1080P`, `D1` `16x16` cap, 3-tier hybrid `24x` balance, `32->16->8` up to `2,048T`, `parse_index_list()` (`0-2047`), `resolve_isa()`, calibrated `base=500` empirical `D1..D4` & bounce scoring, `finalize_bench_result()` (dynamic non-truncating canonical `result_sha256` & distinct `TIMER ERROR` vs. `CANCELLED` status) | `contracts/types.h`, `contracts/sha256.h`, `core/cpu_topology.h`, `core/thread_scheduler.h`, `guard/verify_guard.h` |
| `core/thread_scheduler.h/.cpp` | `FastAccel` cache, Win32 `VirtualAllocExNuma` (+ Large Pages) & Linux zero-dependency `mmap` first-touch (`MADV_HUGEPAGE`) multi-socket NUMA BVH replicas, spiral tile queue, adaptive batched tile claiming (`4`/`8` bulk → `1` tail), scalable `8/16/32`-wave Soft-Start/Soft-Bridge/Soft-Stop (`<= 2,048T`), last-worker `ctx.pass_clk.end()` + OOM-safe ping-pong & `<= 32 MB` Pass-1 reference `memcmp` soak verification with post-cooldown SHA-256 cross-check, checked Win32 `CreateEventA` fallback, POSIX `pthread_create` (`>= 2 MB` musl-safe stack) + `PosixEvent` + `sched_setaffinity` (`CPU_ALLOC` for `>1024` CPUs) + macOS `QOS_CLASS_USER_INITIATED` steering, portable `zapt_atomic_store_u8`, oversubscription guard | `contracts/*`, `core/bvh_wide.h`, `core/shader_bsdf.h`, `guard/verify_guard.h` |
| `core/io_export.h/.cpp` | 64-bit overflow-guarded 24-bit BMP writer (`write_bmp24`) + signed JSON exporter (`write_result_json`, incl. `ramp_ms`, `accel_tex_mb`, `working_set_mb`) | `contracts/types.h`, `core/bench_config.h` |

### Layer 2 — Isolated Per-Bucket ISA Kernels (`src/isa/` → `build\lib\zapt_isa.lib` on Win64)
| Module | Compiler Flags | Allowed Local Includes |
| :--- | :--- | :--- |
| `isa/isa_scalar.h/.cpp` | Baseline x64 / ARM64 — Inlined HotBVH2 (`tmin` pop pruning + pre-div cull) + Lazy-UV ColdShade + Final-Bounce Short-Circuit | `contracts/accel_types.h`, `contracts/bsdf_pod.h`, `contracts/det_math.h`, `core/bvh_builder.h`, `core/shader_bsdf.h` |
| `isa/isa_sse42.cpp` | Win64 Baseline (NO `/GL`, NO `/arch:AVX*`) / Linux `-march=x86-64 -msse4.2 -fno-lto` — 4-wide XMM RayGen + **2-Way Continuous-Refill CWBVH4** + 4-Wide XMM BSDF + Lazy UV Gather | `#define ZAPT_SIMD_KERNEL_ONLY` + `contracts/accel_types.h` + `contracts/bsdf_pod.h` ONLY |
| `isa/isa_avx2.cpp` | Win64 `/arch:AVX2` (NO `/GL`) / Linux `-mavx2 -mno-fma -fno-lto` — 8-wide YMM RayGen + **2-Way Continuous-Refill CWBVH8** + 8-Wide YMM BSDF + Integer-Port PCG32 + Lazy UV Gather | `#define ZAPT_SIMD_KERNEL_ONLY` + `contracts/accel_types.h` + `contracts/bsdf_pod.h` ONLY |
| `isa/isa_avx512.cpp` | Win64 `/arch:AVX512` (NO `/GL`) / Linux `-mavx512f -mavx512dq -mavx512cd -mavx512bw -mavx512vl -mno-fma -fno-lto` — 16-wide ZMM RayGen + Coherent Octant ZMM + **Cross-Octant & Bounce 2+ 2-Way Continuous-Refill 32-YMM EVEX** + 16-Wide ZMM BSDF + Integer-Port PCG32 | `#define ZAPT_SIMD_KERNEL_ONLY` + `contracts/accel_types.h` + `contracts/bsdf_pod.h` ONLY |
| `isa/isa_neon.cpp` | ARM64 Baseline (`-march=armv8-a -fno-lto` / MSVC ARM64 no-LTCG) — 4-wide AdvSIMD RayGen + **2-Way Continuous-Refill CWBVH4** + 4-Wide NEON BSDF + NaN-safe slab min/max (zero FMA) | `#define ZAPT_SIMD_KERNEL_ONLY` + `contracts/accel_types.h` + `contracts/bsdf_pod.h` ONLY |
| `isa/isa_sve.cpp` | ARM64 VLA (`-march=armv8-a+sve -fno-lto`, runtime-gated via `HWCAP_SVE`) — Predicated VLA RayGen + **Dual-Path 2-Way Continuous-Refill `CWBVH4` (128b) / `CWBVH8` (>=256b)** + Unified VLA BSDF (base `+sve` only, zero FMA) | `#define ZAPT_SIMD_KERNEL_ONLY` + `contracts/accel_types.h` + `contracts/bsdf_pod.h` ONLY |

### Layer 3 — Integrity & Parity (`src/guard/` → `build\lib\zapt_guard.lib` on Win64)
| Module | Owns |
| :--- | :--- |
| `guard/verify_guard.h/.cpp` | Cross-platform guard: Win64 & Linux x86-64 VBS/Hyper-V-safe bare-metal vs. Guest VM & Invariant-TSC CPUID checks (+ Linux DMI/device-tree, Win ARM64 BIOS registry, macOS `kern.hv_vmm_present`/Rosetta 2, and Android `__system_property_get` emulator detection), Win ARM64 `_ReadStatusReg(ARM64_CNTVCT)`, POSIX `CLOCK_MONOTONIC`/`RAW`/`RDTSC`/`CNTVCT_EL0`, debugger checks (Win32, Linux/Android `TracerPid`, macOS `P_TRACED`), self `EXE_SHA256` (dynamic long-path `GetModuleFileNameA` on Windows; hashes `.so`/`.apk` via `dladdr()` when `ZAPT_ANDROID_JNI` is defined), `TripleClockSpan`, telemetry-safe `NORMAL_PRIORITY_CLASS`, V2.0/V2.01 `D2`/`D4` canonical SHA table |
| `guard/verify_parity.h/.cpp` | `spot_verify_framebuffer()` (64-px scalar diff), `run_golden_sentinel()` (`64x36 @ 4 spp, D2, 8b`), `run_4isa_parity_suite()` (tests all hardware-supported x86-64 or ARM64 ISAs with optional live per-ISA progress callbacks) |

### Layer 4 — Native Win32 GUI (`src/ui/` → `build\lib\zapt_ui.lib` on Windows x64 & Windows ARM64)
| Module | Owns |
| :--- | :--- |
| `ui/gui_win32.h`, `ui/gui_state.h` | Public GUI entrypoint, `IDC_ED_RAMP`, `std::atomic<int64_t> run_start_ns`, shared `AppState` |
| `ui/gui_controls.cpp` | Sidebar controls, V2.01 `D2` Official preset ladder, `D1..D4` strict-LCD cache labels, `1`/`6`/`8`/`10`/`16` bounce selector, arch-aware ISA dropdown (`AVX-512/AVX2/SSE4.2/Scalar` on x64, `NEON/Scalar` on Win ARM64), `8x8..256x256` bucket selector, strict unsigned numeric parsing (`read_edit_u32`), `Soak(s)` & `Ramp(ms)`, `"Pin Cores/Threads..."`, `KB`/`MB` WorkSet formatting |
| `ui/gui_affinity_dlg.cpp` | Pure Win32 (`USER32`/`GDI32`) dark-mode modal core/thread affinity picker (`WM_QUIT`-safe, with live `autotest_active` self-test driver) |
| `ui/gui_viewport.cpp` | Double-buffered GDI banner (incl. `pts` + `MRays/s` + `QPC` + `"CANCELLING..."`), `DT_CALCRECT`-centered V2.01 splash, live framebuffer scaling/blit, `atomic_ref` amber active-tile boxes, footer progress + `MRays/s` + live soak SHA status |
| `ui/gui_runner.cpp` | `THREAD_PRIORITY_ABOVE_NORMAL` flicker-free (`WM_ERASEBKGND`) Win32 message loop, exception-guarded persistent `render_soak_mt()` worker spawn, 125 ms preview timer, 5x clipboard retry, thread-safe Save BMP/JSON dialogs |
| `ui/gui_selftest.cpp` | Automated 10-gate native Win32 GUI self-test (`--gui-selftest` / `--gui-selftest-quick`): drives all 23 HWNDs, 5 Official preset locks, live `C`/`T`/`W`/`H` `EN_CHANGE`, live modal `Manual Core / Thread Affinity Picker` dialog, Verify All ISAs, clipboard readback, Bench + Verify-ISA cancel export lockout, 3s soak JSON/BMP exports, and canonical Official render |

### Layer 4b — Native Android ARM64 APK UI & JNI Bridge (`src/android/`, `android/`)
| Module | Owns |
| :--- | :--- |
| `src/android/jni_bridge.cpp` | Thin C++20 JNI bridge (`libzapt_v20.so`, compiled with `-fPIC -DZAPT_ANDROID_JNI` and `-Wl,-z,max-page-size=16384`) exposing 15 `NativeEngine` methods across Layers 0–3: init, SoC/topology telemetry, ranked Core Map Legend (`nativeGetCoreLegend`), live engine-resolved execution plan (`nativePreviewPlan`), caps, Golden Sentinel, mutex-serialized & exception-guarded `render_soak_mt()` benchmark worker and Multi-ISA Parity Suite, cancel/error JSON+BMP export lockout, live bucket progress, overflow/OOM-guarded ARGB preview downsample with amber active-tile outlines, JSON/BMP export, and clean shutdown |
| `android/java/.../NativeEngine.java` | 1-to-1 JNI declarations (`15/15` methods) and enum/poll constants for `libzapt_v20.so` (zero third-party deps) |
| `android/java/.../MainActivity.java` | Pure Android SDK `Activity` (API 29–35+, edge-to-edge `WindowInsets`, rotation-safe `configChanges`, `FLAG_KEEP_SCREEN_ON`) with hard-locked Official presets, quick Custom `Resolution Preset` spinner (`1080p..32K` + `Custom`), single mutually-exclusive CPU Allocation selector, always-visible engine-resolved `ACTIVE EXECUTION PLAN` card, live `640x360` progressive viewport, OOM warning on Run & Verify All ISAs, clipboard copy, app-storage JSON/BMP export, and `--es autotest` hook |
| `android/java/.../ApkSelfTest.java` | Automated 10-gate on-device APK + GUI + SHA-256 self-test harness (`quick`/`full`/`heavy`) driven via ADB Intent |
| `android/AndroidManifest.xml`, `android/res/`, `android/PackApk.java` | API 29–35 manifest (`extractNativeLibs="false"`), dark theme & vector launcher icon, and JDK 17 single-file `STORED` APK assembler |

### Layer 5 — Thin Entrypoint (`src/main.cpp`)
- Parses CLI flags (`--preset`, `--mode`, `--pin-cores`, `--pin-threads`, `--isa`, `--bucket`, `--duration`, `--ramp-ms`, `--verify-isa`, `--json`, `--bmp`, `--menu`, `--gui`, `--self-test`, `--self-test-quick`, `--gui-selftest`, `--gui-selftest-quick`). Zero-argument launch invokes `zapt::run_gui()` on Windows and launches the **menu-driven interactive terminal console** (`run_interactive_menu()`, zero external deps, live progress bar, sticky submenus, zero-scroll Final Result summary box, and built-in 10-gate C++ validator `run_builtin_validation()` saving `v20_validation_summary.txt` next to the binary) on Linux/macOS/Android (also accessible via `--menu` on Windows), while explicit flags execute headlessly for scripts and CI.

---

## 4. Build, Validation & Telemetry Scripts

| Script | Purpose |
| :--- | :--- |
| `build.bat` | Windows x86-64 full/incremental build (VS 2019/2022/2026 temp-file `vswhere -all -prerelease` + `VSINSTALLDIR` + `vcvarsall.bat` fallback, x64 `cl.exe` verify, space/paren-safe, `--werror`, `--nopause`, `core`/`isa`/`guard`/`ui`/`app`/`clean`/`--clean`) |
| `build_win_arm64.bat` | Windows ARM64 standalone Win32 GUI + CLI build (VS 2019/2022/2026 temp-file `vswhere -all -prerelease` + single-shot `-vcvars_ver` + `vcvarsall.bat` fallback, ARM64 `cl.exe` verify, space/paren-safe, `/MT /LTCG` on non-SIMD, Scalar + NEON, `--werror`, `clean`/`--clean`) |
| `build_android_arm64.bat` | Android ARM64 API 29+ 16 KB page-aligned cross-build (auto-detects NDK across `NDK_ROOT`, `ANDROID_NDK_*`, SDK dirs, `C:\Android`; Scalar + NEON + VLA SVE, `--werror`, `--nopause`, `clean`/`all`, SHA-256) |
| `run_android_adb.bat` | Quick Android ADB push & `CLASSIC-1080P --verify-isa` parity check (auto-detects ADB, multi-device guard, `--serial`, `--nopause`, full error checking) |
| `build_android_apk.bat` | Pure-CMD universal ARM64 `.apk` builder (auto-detects SDK, NDK, latest complete Build-Tools, API 29+ Platform, and JDK 17+ with preflight checks; 16 KB page-aligned, v2/v3 signed, `--werror`, `--nopause`, `clean`/`all`) |
| `install_android_apk.bat` | Installs `build_apk\ZeoAcinuzPathTracer_V20_ARM64.apk` via `adb install -r` and verifies launch (`--serial`, `--nopause`, multi-device & `am start` error checks) |
| `build_linux_x64.sh` | Mainline Linux x86-64 universal build (space-safe `$CXX`, portable glibc `-static-libstdc++` or `--static` via musl/Zig/`g++ -static`, Scalar + SSE4.2 + AVX2 + AVX-512) |
| `build_linux_arm64.sh` | Strict POSIX `#!/bin/sh` Mainline Linux ARM64 native & cross-build (Alpine/BusyBox safe, space-safe `$CXX`, `uname -m` + `-dumpmachine` guard, portable or `--static` via musl/Zig/cross-GCC, Scalar + NEON + VLA SVE) |
| `build_macos_arm64.sh` | Strict POSIX `#!/bin/sh` macOS Apple Silicon build (space-safe `$CXX`, `Darwin` + `xcode-select -p` stub guard, Apple Clang `-arch arm64` / Homebrew GCC `-march=armv8-a`, Scalar + NEON) |
| `tools\validate_v20.bat` | Windows x86-64/ARM64 master 12-gate validation (`--arm64`, space/paren-safe paths, Guest VM-aware Gate 12 `INVALID RUN (REJECTED)` check, 30/30 CLI flags, 21 neg CLI, full menu + Opt 4 + EOF, `--self-test-quick`, Gate 11 Win32 GUI 10-gate self-test, Gate 12 `XTREME-4K`) |
| `tools\validate_android_v20.bat` | Android ARM64 CLI master 12-gate ADB validation (auto-detects ADB, `--serial`, Emulator/Guest VM-aware Gate 12, 30/30 CLI flags, 24 neg CLI, full menu + Opt 4 + EOF, `--self-test-quick`, pulled JSON/BMP, Gate 12 `XTREME-4K`) |
| `tools\validate_android_apk.bat` | Android ARM64 APK 10-gate GUI + ISA + SHA-256 + multi-line logcat + Engine-SHA validator (`--serial`, `--quick`, `--heavy`, `--no-install`, `--nopause`) |
| `tools/validate_linux_v20.sh` | Mainline Linux x86-64/ARM64 & macOS master 12-gate Bash validation (30/30 CLI flags, 24 neg CLI, full menu + Opt 4 + EOF, `--self-test-quick`, read-only `0555` dir fallback, Guest VM-aware Gate 12 `XTREME-4K`) |
| `tools/validate_linux_virtualmachine_v20.sh` | 100% strict IEEE POSIX `#!/bin/sh` master 12-gate validator for BusyBox/Alpine/WSL2/Cloud-Hypervisor/KVM VMs (zero Bashisms, Guest VM-aware Gate 12 `INVALID RUN (REJECTED)` JSON guard check) |
| `tools\topo_smt_matrix_v20.bat` | Windows x64/ARM64 4-topology SMT compression & strict-LCD cache-tier matrix (`--arm64`, `--exe`, `--watts 85`, `--quick`) |
| `tools\telemetry_sweep_v20.bat` | Windows x64/ARM64 multi-tier ISA & cache-ladder telemetry sweep (`--arm64`, `--exe`, `--watts 85`, `--4topo`, `--ramp-ms 0`) |
