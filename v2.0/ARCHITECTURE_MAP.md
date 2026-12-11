# Zeo_Acinuz Path Tracer Benchmark V2.0 — Architecture Map (x86-64 & ARM64)

> **AI & Contributor Contract:** Read this file first before modifying any source module.
> Every `.cpp` module enforces a strict one-way `#include` graph across **5 architectural layers** (`22` `.cpp` + `18` `.h` C++ files + pure-SDK Android Java UI). On Windows x64 (`build.bat`), layers compile into 4 internal static libraries (`zapt_core.lib`, `zapt_isa.lib`, `zapt_guard.lib`, `zapt_ui.lib`) linked via `/LTCG` into one standalone `/MT` executable (`ZeoAcinuzPathTracer_V20.exe`). On Windows ARM64, Android ARM64, Linux ARM64, and macOS Apple Silicon, the same shared Contracts, Core, and Guard layers link against isolated non-LTO ARM64 SIMD translation units (`isa_neon.cpp`, `isa_sve.cpp`).

---

## 1. Non-Negotiable Invariants
1. **Bit-Exact Cross-ISA, Cross-Arch, Cross-Bucket & Cross-Ramp Determinism:** `Scalar`, `SSE4.2`, `AVX2`, `AVX-512` (x86-64), `NEON`, and `VLA SVE` (`128-bit` `CWBVH4` / `>=256-bit` `CWBVH8` on ARM64) — across every bucket size (`8x8`–`256x256`), every ramp mode (`--ramp-ms 0..2000`), persistent multi-pass soaks, and every core/thread topology (`1T` up to `2,048C / 2,048T` across 32 Windows Processor Groups) — MUST produce 0-byte identical RGB24 framebuffers and matching SHA-256 hashes.
2. **FP Contraction Disabled:** Every math/traversal/shading translation unit MUST disable FMA contraction (`#pragma fp_contract(off)` / `/fp:precise` on MSVC; `-ffp-contract=off -fno-fast-math` + `#pragma STDC FP_CONTRACT OFF` on GCC/Clang) and use `src/contracts/det_math.h` or `src/contracts/bsdf_pod.h` (never CRT `sinf`/`cosf`/`powf`, FMA contraction, or reciprocal estimates).
3. **Zero External Dependencies:** Pure C++20 + native OS APIs only (clean-room `src/contracts/sha256.h` replaces `bcrypt.lib`).
   - **Windows x64 (`/MT`):** `KERNEL32`, `USER32`, `GDI32`, `COMDLG32` only.
   - **Windows ARM64 (`/MT`):** `KERNEL32`, `USER32`, `GDI32`, `COMDLG32`, `ADVAPI32` (`RegGetValueA` CPU brand query).
   - **Android / Linux / macOS ARM64:** Standard platform libc/pthreads only (`-static-libstdc++` on Android API 29+).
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

## 3. Module Map & Strict One-Way Dependency Rules (22 `.cpp` + 18 Headers + Android APK Layer)

### Layer 0 — Frozen Contracts (`src/contracts/`, Headers Only)
| File | Owns | Forbidden Includes |
| :--- | :--- | :--- |
| `contracts/types.h` | Shared POD/data structs (`Vec3`, `Ray`, `Scene`, `CpuInfo` incl. `l2_min_kb`/`has_neon`/`has_sve`/`sve_vl_bytes`, `BenchRequest`, `BenchResult`, `GuardEnv`), `IsaPath` (`Scalar..SVE`), `OfficialPreset` (`D2`), `PinMode`, `is_valid_bucket_size()` (`8..256`), limits (`kBenchVersion="V2.0"`, `kMaxBenchThreads=2048`, `kDefaultRampMs=160`, `kMaxRampMs=2000`, `kMaxBenchSpp=16384`, `kMaxDurationSec=86400`) | Any project header, `<windows.h>` |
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
| `core/cpu_topology.h/.cpp` | Cross-platform CPU identity, ISA caps (`__cpuid`, `getauxval(AT_HWCAP)`, `HWCAP_SVE`), cache/hybrid ranking (Win32 `CpuSet`/`RelationCache`, Win ARM64 Registry, Android `ro.soc.model` + sysfs `cpuinfo_max_freq`/`midr_el1`, macOS `sysctlbyname` `hw.perflevel0/1` + `hw.memsize`), `resolve_thread_slots()`, texture-inclusive `classify_cache_advisory()` | `contracts/types.h`, `contracts/accel_types.h`, `guard/verify_guard.h` |
| `core/bench_config.h/.cpp` | Official `D2` preset ladder + `CLASSIC-1080P`, `D1` `16x16` cap, 3-tier hybrid `24x` balance, `32->16->8` up to `2,048T`, `parse_index_list()` (`0-2047`), `resolve_isa()`, calibrated `base=500` empirical `D1..D4` & bounce scoring, `finalize_bench_result()` | `contracts/types.h`, `contracts/sha256.h`, `core/cpu_topology.h`, `core/thread_scheduler.h`, `guard/verify_guard.h` |
| `core/thread_scheduler.h/.cpp` | `FastAccel` cache, Win32 `VirtualAllocExNuma` replicas (+ Large Pages), spiral tile queue, adaptive batched tile claiming (`4`/`8` bulk → `1` tail), scalable `8/16/32`-wave Soft-Start/Soft-Bridge/Soft-Stop (`<= 2,048T`), POSIX `PosixEvent` + `sched_setaffinity`, portable `zapt_atomic_store_u8` (`__atomic_store_n` on GCC/Clang, `std::atomic_ref` on MSVC), oversubscription guard, deferred final SHA | `contracts/*`, `core/bvh_wide.h`, `core/shader_bsdf.h`, `guard/verify_guard.h` |
| `core/io_export.h/.cpp` | 24-bit BMP writer (`write_bmp24`) + signed JSON exporter (`write_result_json`, incl. `ramp_ms`, `accel_tex_mb`, `working_set_mb`) | `contracts/types.h`, `core/bench_config.h` |

### Layer 2 — Isolated Per-Bucket ISA Kernels (`src/isa/` → `build\lib\zapt_isa.lib` on Win64)
| Module | Compiler Flags | Allowed Local Includes |
| :--- | :--- | :--- |
| `isa/isa_scalar.h/.cpp` | Baseline x64 / ARM64 — Inlined HotBVH2 (`tmin` pop pruning + pre-div cull) + Lazy-UV ColdShade + Final-Bounce Short-Circuit | `contracts/accel_types.h`, `contracts/bsdf_pod.h`, `contracts/det_math.h`, `core/bvh_builder.h`, `core/shader_bsdf.h` |
| `isa/isa_sse42.cpp` | Win64 Baseline (NO `/GL`, NO `/arch:AVX*`) — 4-wide XMM RayGen + **2-Way Continuous-Refill CWBVH4** + 4-Wide XMM BSDF + Lazy UV Gather | `#define ZAPT_SIMD_KERNEL_ONLY` + `contracts/accel_types.h` + `contracts/bsdf_pod.h` ONLY |
| `isa/isa_avx2.cpp` | Win64 `/arch:AVX2` (NO `/GL`) — 8-wide YMM RayGen + **2-Way Continuous-Refill CWBVH8** + 8-Wide YMM BSDF + Integer-Port PCG32 + Lazy UV Gather | `#define ZAPT_SIMD_KERNEL_ONLY` + `contracts/accel_types.h` + `contracts/bsdf_pod.h` ONLY |
| `isa/isa_avx512.cpp` | Win64 `/arch:AVX512` (NO `/GL`) — 16-wide ZMM RayGen + Coherent Octant ZMM + **Cross-Octant & Bounce 2+ 2-Way Continuous-Refill 32-YMM EVEX** + 16-Wide ZMM BSDF + Integer-Port PCG32 | `#define ZAPT_SIMD_KERNEL_ONLY` + `contracts/accel_types.h` + `contracts/bsdf_pod.h` ONLY |
| `isa/isa_neon.cpp` | ARM64 Baseline (`-march=armv8-a -fno-lto` / MSVC ARM64 no-LTCG) — 4-wide AdvSIMD RayGen + **2-Way Continuous-Refill CWBVH4** + 4-Wide NEON BSDF + NaN-safe slab min/max (zero FMA) | `#define ZAPT_SIMD_KERNEL_ONLY` + `contracts/accel_types.h` + `contracts/bsdf_pod.h` ONLY |
| `isa/isa_sve.cpp` | ARM64 VLA (`-march=armv8-a+sve -fno-lto`, runtime-gated via `HWCAP_SVE`) — Predicated VLA RayGen + **Dual-Path 2-Way Continuous-Refill `CWBVH4` (128b) / `CWBVH8` (>=256b)** + Unified VLA BSDF (base `+sve` only, zero FMA) | `#define ZAPT_SIMD_KERNEL_ONLY` + `contracts/accel_types.h` + `contracts/bsdf_pod.h` ONLY |

### Layer 3 — Integrity & Parity (`src/guard/` → `build\lib\zapt_guard.lib` on Win64)
| Module | Owns |
| :--- | :--- |
| `guard/verify_guard.h/.cpp` | Cross-platform guard: Win64 VBS-safe bare-metal vs. Guest VM check, Win ARM64 `_ReadStatusReg(ARM64_CNTVCT)`, POSIX `CLOCK_MONOTONIC`/`RAW`/`CNTVCT_EL0`, debugger checks (Win32, Linux/Android `TracerPid`, macOS `P_TRACED`), self `EXE_SHA256` (hashes `.so`/`.apk` via `dladdr()` when `ZAPT_ANDROID_JNI` is defined), `TripleClockSpan`, telemetry-safe `NORMAL_PRIORITY_CLASS`, V2.0 `D2`/`D4` canonical SHA table |
| `guard/verify_parity.h/.cpp` | `spot_verify_framebuffer()` (64-px scalar diff), `run_golden_sentinel()` (`64x36 @ 4 spp, D2, 8b`), `run_4isa_parity_suite()` (tests all hardware-supported x86-64 or ARM64 ISAs) |

### Layer 4 — Native Win32 GUI (`src/ui/` → `build\lib\zapt_ui.lib` on Windows x64 & Windows ARM64)
| Module | Owns |
| :--- | :--- |
| `ui/gui_win32.h`, `ui/gui_state.h` | Public GUI entrypoint, `IDC_ED_RAMP`, `std::atomic<int64_t> run_start_ns`, shared `AppState` |
| `ui/gui_controls.cpp` | Sidebar controls, V2.0 `D2` Official preset ladder, `D1..D4` strict-LCD cache labels, arch-aware ISA dropdown (`AVX-512/AVX2/SSE4.2/Scalar` on x64, `NEON/Scalar` on Win ARM64), `8x8..256x256` bucket selector, numeric `Soak(s)` & `Ramp(ms)`, `"Pin Cores/Threads..."`, `KB`/`MB` WorkSet formatting |
| `ui/gui_affinity_dlg.cpp` | Pure Win32 (`USER32`/`GDI32`) dark-mode modal core/thread affinity picker (`WM_QUIT`-safe) |
| `ui/gui_viewport.cpp` | Double-buffered GDI banner (incl. `pts` + `MRays/s` + `QPC` + `"CANCELLING..."`), `DT_CALCRECT`-centered V2.0 splash, live framebuffer scaling/blit, `atomic_ref` amber active-tile boxes, footer progress + `MRays/s` + live soak SHA status |
| `ui/gui_runner.cpp` | `THREAD_PRIORITY_ABOVE_NORMAL` flicker-free (`WM_ERASEBKGND`) Win32 message loop, persistent `render_soak_mt()` worker, 125 ms preview timer, thread-safe Save BMP/JSON dialogs |

### Layer 4b — Native Android ARM64 APK UI & JNI Bridge (`src/android/`, `android/`)
| Module | Owns |
| :--- | :--- |
| `src/android/jni_bridge.cpp` | Thin C++20 JNI bridge (`libzapt_v20.so`, compiled with `-fPIC -DZAPT_ANDROID_JNI` and `-Wl,-z,max-page-size=16384`) exposing 15 `NativeEngine` methods across Layers 0–3: init, SoC/topology telemetry, ranked Core Map Legend (`nativeGetCoreLegend`), live engine-resolved execution plan (`nativePreviewPlan`), caps, Golden Sentinel, OOM-guarded `render_soak_mt()` benchmark worker, Multi-ISA Parity Suite, cancel, live bucket progress, ARGB preview downsample with amber active-tile outlines, JSON/BMP export, and clean shutdown |
| `android/java/.../NativeEngine.java` | 1-to-1 JNI declarations (`15/15` methods) and enum/poll constants for `libzapt_v20.so` (zero third-party deps) |
| `android/java/.../MainActivity.java` | Pure Android SDK `Activity` (API 29–35+, edge-to-edge `WindowInsets`, rotation-safe `configChanges`, `FLAG_KEEP_SCREEN_ON`) with hard-locked Official presets, single mutually-exclusive CPU Allocation selector, always-visible engine-resolved `ACTIVE EXECUTION PLAN` card, live `640x360` progressive viewport, OOM warning on Run & Verify All ISAs, clipboard copy, app-storage JSON/BMP export, and `--es autotest` hook |
| `android/java/.../ApkSelfTest.java` | Automated 10-gate on-device APK + GUI + SHA-256 self-test harness (`quick`/`full`/`heavy`) driven via ADB Intent |
| `android/AndroidManifest.xml`, `android/res/`, `android/PackApk.java` | API 29–35 manifest (`extractNativeLibs="false"`), dark theme & vector launcher icon, and JDK 17 single-file `STORED` APK assembler |

### Layer 5 — Thin Entrypoint (`src/main.cpp`)
- Parses CLI flags (`--preset`, `--mode`, `--pin-cores`, `--pin-threads`, `--isa`, `--bucket`, `--duration`, `--ramp-ms`, `--verify-isa`, `--json`, `--bmp`), invokes `zapt::run_gui()` on Windows (when launched with no args or `--gui`) or runs headless CLI on all platforms.

---

## 4. Build, Validation & Telemetry Scripts

| Script | Purpose |
| :--- | :--- |
| `build.bat` | Windows x86-64 full/incremental build (`--nopause`, `core`/`isa`/`guard`/`ui`/`app`/`clean`) |
| `build_win_arm64.bat` | Windows ARM64 standalone Win32 GUI + CLI build (MSVC ARM64, Scalar + NEON) |
| `build_android_arm64.bat` | Android ARM64 API 29+ cross-build via NDK r30 LTS (Scalar + NEON + VLA SVE) |
| `run_android_adb.bat` | Quick Android ADB push & `CLASSIC-1080P --verify-isa` parity check |
| `build_android_apk.bat` | Pure-CMD universal ARM64 `.apk` builder (NDK r30 + JDK 17 + Build-Tools 35, 16 KB page-aligned, v1/v2/v3 signed) |
| `install_android_apk.bat` | Installs `build_apk\ZeoAcinuzPathTracer_V20_ARM64.apk` via `adb install -r` and launches `MainActivity` |
| `build_linux_arm64.sh` | Linux ARM64 universal build (GCC/Clang, Scalar + NEON + VLA SVE) |
| `build_macos_arm64.sh` | macOS Apple Silicon universal build (Apple Clang `-arch arm64`, Scalar + NEON) |
| `tools\validate_v20.bat` | Windows x86-64 exhaustive 10-gate validation (`--quick`, `--no-32k`, `--nopause`) |
| `tools\validate_android_v20.bat` | Android ARM64 CLI ADB 7-gate validation (`--heavy`, `--nopause`) |
| `tools\validate_android_apk.bat` | Android ARM64 APK 10-gate GUI + ISA + SHA-256 + logcat + Engine-SHA validator (`--quick`, `--heavy`, `--no-install`, `--nopause`) |
| `tools\topo_smt_matrix_v20.bat` | Windows 4-topology SMT compression & strict-LCD cache-tier matrix (`--watts 85`, `--quick`) |
| `tools\telemetry_sweep_v20.bat` | Windows multi-tier ISA & cache-ladder telemetry sweep (`--watts 85`, `--4topo`, `--ramp-ms 0`) |
