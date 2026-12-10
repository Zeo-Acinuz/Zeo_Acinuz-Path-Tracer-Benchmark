# Zeo_Acinuz Path Tracer Benchmark V2.0 — Architecture Map

> **AI & Contributor Contract:** Read this file first before modifying any source module.
> Every `.cpp` module enforces a strict one-way `#include` graph and compiles into 4 internal static libraries (`zapt_core.lib`, `zapt_isa.lib`, `zapt_guard.lib`, `zapt_ui.lib`) linked via `/LTCG` into one zero-dependency Win64 `/MT` executable (`ZeoAcinuzPathTracer_V20.exe`).

---

## 1. Non-Negotiable Invariants
1. **Bit-Exact Cross-ISA, Cross-Bucket & Cross-Ramp Determinism:** Scalar, SSE4.2, AVX2, and AVX-512 — across every bucket size (`8x8`–`256x256`), every ramp mode (`--ramp-ms 0..2000`), persistent multi-pass soaks, and every core/thread topology (`1T` up to `2,048C / 2,048T` across 32 Windows Processor Groups) — MUST produce 0-byte identical RGB24 framebuffers and matching SHA-256 hashes.
2. **FP Contraction Disabled:** Every math/traversal/shading translation unit MUST specify `#pragma fp_contract(off)` under MSVC (and `-ffp-contract=off` under GCC/Clang) and use `src/contracts/det_math.h` or `src/contracts/bsdf_pod.h` (never CRT `sinf`/`cosf`/`powf` or FMA contraction).
3. **Zero External Dependencies:** Pure C++20 + Win32 statically linked via `/MT`. Allowed system DLLs only: `KERNEL32`, `USER32`, `GDI32`, `COMDLG32`, `bcrypt`.
4. **Coarse Per-Bucket Isolated Non-`/GL` SIMD Units (Zero-COMDAT Guarantee):** `isa_sse42.cpp` (baseline x64), `isa_avx2.cpp` (`/arch:AVX2`), and `isa_avx512.cpp` (`/arch:AVX512`) MUST omit `/GL`, define `#define ZAPT_SIMD_KERNEL_ONLY` before including `contracts/accel_types.h` and `contracts/bsdf_pod.h`, and MUST NOT include STL containers or OS headers. Each SIMD `.obj` exports **strictly 4 `[T]` ABI symbols** (`render_bucket_*`, `intersect_packet_*`, `intersect_single_*`, `kernel_isa_tag_*`) and **0 weak/inline COMDAT symbols**.
5. **Single-Thread Core Saturation (SMT-Less Wide-Core Fairness):** All three SIMD backends (`SSE4.2`, `AVX2`, `AVX-512`) run a single-site pointer-swap **2-way continuous-refill secondary BVH pool** with branchless `1L/1L` `_MM_HINT_T0` prefetching (`1.66 KB` L1D footprint, `0` hot-loop vector reloads/per-step `vzeroupper`, hoisted per-tile scratch buffers) so non-SMT heterogeneous hybrid (`P`/`E`/`LP-E`) and wide cores hide L2/L3/DRAM latency inside 1 thread without thrashing `32 KB` L1D caches or `10`-LFB prefetch queues.
6. **Telemetry-Safe Priority, Persistent Zero-Spike Soak & 2,048T Scaling:** `verify_guard.cpp` sets `NORMAL_PRIORITY_CLASS`, persistent worker threads run at `THREAD_PRIORITY_BELOW_NORMAL` with OS power-throttling opt-out active (`SetThreadInformation`), and the Win32 GUI thread runs at `THREAD_PRIORITY_ABOVE_NORMAL`. `render_soak_mt()` scales Soft-Start/Soft-Stop waves (`8` `<= 64T`, `16` `<= 256T`, `32` `<= 2,048T`) with 40 ms Wave-0 Vcore pull-down, Soft-Bridge Cooldown, deferred final SHA, oversubscription safety, and adaptive lock-free batched tile claiming (`4`/`8` tiles bulk → `1` tail).

---

## 2. Strict-LCD DDR5/LPDDR5 Cache Ladder & Canonical Reference Hashes
- **Geometry FNV-1a (`kExpectedGeomHash`) & Exact Measured Working Sets (`Tree + Hot + ColdShade + Textures`):**
  - `D1` (`32 KB` L1D/L0D floor — `118` tris, `0` textures): `0x87a322b2b9a38fe5` (`14.12 KB` AVX / `15.27 KB` SSE / `14.74 KB` Scalar)
  - `D2` (`128 KB` L2 floor — `582` tris, `2x 32x32` RGB = `6 KB`) **[Official Anchor]**: `0xa13a711672c510e8` (`77.69 KB` AVX / `81.75 KB` SSE / `78.87 KB` Scalar)
  - `D3` (`4 MB` L3/SLC floor — `21,592` tris, `2x 256x256` RGB = `384 KB`): `0x266d04f74562e7ce` (`2.95 MB` AVX / `3.00 MB` SSE / `3.08 MB` Scalar)
  - `D4` (`> 512 MB` DRAM spill — `4,481,048` tris, `2x 4096x4096` RGB = `96 MB`): `0xb932df290b7fac02` (`~633 MB` AVX / `~637 MB` SSE / `~662 MB` Scalar)
- **Canonical Full-Frame & Sentinel SHA-256 (Locked):**
  - Golden Sentinel (`64x36 @ 4 spp, D2, 8b`): `63c85c40ff78d8fbcaef60031a402e3a6a602502c70ad3b50c109b6b8fc210ec`
  - `CLASSIC-1080P` (`1920x1080 @ 16 spp, D2, 6b`): `5e341cbdd52efdbfb39b552038ca001548af0e91e7bb04c8c64a9e8947a85191`
  - `XTREME-4K` Official (`3840x2160 @ 512 spp, D2, 8b`): `591f16e3fe12a3c133309fb99f5cf7434554b536a335d56e376847c495616a4a`
  - Custom Detail 4 4K Reference (`3840x2160 @ 512 spp, D4, 8b`): `680ff5a5df97abec7304d48ebb8dcb3482ba7ba3bffc9e9439a64346a6ad33a9`

---

## 3. Module Map & Strict One-Way Dependency Rules (19 `.cpp` + 18 Headers)

### Layer 0 — Frozen Contracts (`src/contracts/`, Headers Only)
| File | Owns | Forbidden Includes |
| :--- | :--- | :--- |
| `contracts/types.h` | Shared POD/data structs (`Vec3`, `Ray`, `Scene`, `CpuInfo` incl. `l2_min_kb`, `BenchRequest`, `BenchResult` incl. `accel_tex_mb`/`working_set_mb`, `GuardEnv`), `OfficialPreset` (`D2`), `PinMode`, `is_valid_bucket_size()` (`8..256`), limits (`kBenchVersion="V2.0"`, `kMaxBenchThreads=2048`, `kDefaultRampMs=160`, `kMaxRampMs=2000`, `kMaxBenchSpp=16384`, `kMaxDurationSec=86400`) | Any project header, `<windows.h>` |
| `contracts/det_math.h` | Deterministic float32 `det_sincos`, `det_log2f`, `det_exp2f`, `det_gamma_22`, `exp2_i8`, `xor_sign_f32` | Any project header, `<windows.h>` |
| `contracts/sha256.h` | Windows `bcrypt.dll` streaming `sha256_hex()` | Any project header |
| `contracts/accel_types.h` | `HotTri`, `ColdShade`, `HotBvh2Node`, `QBvh4Node`, `QBvh8Node`, `TriBlock4`, `TriBlock8`, `AccelView`, `PacketRay16`, `FastAccel`, coarse per-bucket SIMD ABI (`render_bucket_*`, `intersect_packet_*`, `intersect_single_*`) | `core/*`, `guard/*`, `ui/*`, `<windows.h>` |
| `contracts/bsdf_pod.h` | Pure-POD, zero-STL, `static inline` internal-linkage `MaterialPod`, `TexturePodView`, `CameraPod`, `BucketTaskPod`, PCG32, deterministic math, BSDF, RGB24 encode, & UB-free cancel polling | Any STL/OS header (`<vector>`, `<cmath>`, `<windows.h>`) |

### Layer 1 — Core Engine (`src/core/` → `build\lib\zapt_core.lib`, `/GL /LTCG`)
| Module | Owns | Allowed Local Includes |
| :--- | :--- | :--- |
| `core/scene_generator.h/.cpp` | Strict-LCD `D1` (`32 KB` L1D, `118` tris, `0` tex), `D2` (`128 KB` L2, `582` tris, `32x32` tex), `D3` (`4 MB` L3, `21,592` tris, `256x256` tex), `D4` (DRAM, `4.48M` tris, `4096x4096` tex), FNV-1a geometry hash | `contracts/types.h`, `contracts/det_math.h` |
| `core/bvh_builder.h/.cpp` | 3-axis 12-bin SAH binary BVH + reference `intersect_bvh()` | `contracts/types.h`, `contracts/det_math.h` |
| `core/bvh_wide.h/.cpp` | `build_fast_accel()`, `ensure_qbvh4()`, `ensure_qbvh8()` | `contracts/accel_types.h`, `contracts/det_math.h` |
| `core/shader_bsdf.h/.cpp` | Reference & Spot-Verify BSDF shading, camera basis, filmic tonemap | `contracts/types.h`, `contracts/accel_types.h`, `contracts/det_math.h` |
| `core/cpu_topology.h/.cpp` | CPUID brand/ISA, L1D/min-L2/L3 cache map, hybrid ranking, OS power-throttling opt-out, `build_thread_slots()`, `build_manual_thread_slots()`, `resolve_thread_slots()`, texture-inclusive `classify_cache_advisory()` | `contracts/types.h`, `guard/verify_guard.h` |
| `core/bench_config.h/.cpp` | Official `D2` preset ladder + `CLASSIC-1080P`, `D1` `16x16` cap, 3-tier hybrid `24x` balance, `32->16->8` up to `2,048T`, `parse_index_list()` (`0-2047`), calibrated `base=500` empirical `D1..D4` & bounce scoring, `finalize_bench_result()` | `contracts/types.h`, `contracts/sha256.h`, `core/cpu_topology.h`, `core/thread_scheduler.h`, `guard/verify_guard.h` |
| `core/thread_scheduler.h/.cpp` | `FastAccel` cache, `VirtualAllocExNuma` replicas (+ Large Pages), spiral tile queue, adaptive batched tile claiming (`4`/`8` bulk → `1` tail), scalable `8/16/32`-wave Soft-Start/Soft-Bridge/Soft-Stop (`<= 2,048T`), oversubscription guard, deferred final SHA, C++20 `atomic_ref` bucket states | `contracts/*`, `core/bvh_wide.h`, `core/shader_bsdf.h`, `guard/verify_guard.h` |
| `core/io_export.h/.cpp` | 24-bit BMP writer (`write_bmp24`) + signed JSON exporter (`write_result_json`, incl. `ramp_ms`, `accel_tex_mb`, `working_set_mb`) | `contracts/types.h`, `core/bench_config.h` |

### Layer 2 — Isolated Per-Bucket ISA Kernels (`src/isa/` → `build\lib\zapt_isa.lib`)
| Module | Compiler Flags | Allowed Local Includes |
| :--- | :--- | :--- |
| `isa/isa_scalar.h/.cpp` | Baseline x64 (`/O2 /GL /MT`) — Inlined HotBVH2 (`tmin` pop pruning + pre-div cull) + Lazy-UV ColdShade + Final-Bounce Short-Circuit | `contracts/accel_types.h`, `contracts/bsdf_pod.h`, `contracts/det_math.h`, `core/bvh_builder.h`, `core/shader_bsdf.h` |
| `isa/isa_sse42.cpp` | Baseline x64 (NO `/GL`, NO `/arch:AVX*`) — 4-wide XMM RayGen + **2-Way Continuous-Refill CWBVH4** + 4-Wide XMM BSDF + Lazy UV Gather *(Portable 128-bit SIMD Blueprint)* | `#define ZAPT_SIMD_KERNEL_ONLY` + `contracts/accel_types.h` + `contracts/bsdf_pod.h` ONLY |
| `isa/isa_avx2.cpp` | `/arch:AVX2` (NO `/GL`) — 8-wide YMM RayGen + **2-Way Continuous-Refill CWBVH8** + 8-Wide YMM BSDF + Integer-Port PCG32 + Lazy UV Gather *(Mainstream/Hybrid 256-bit Primary)* | `#define ZAPT_SIMD_KERNEL_ONLY` + `contracts/accel_types.h` + `contracts/bsdf_pod.h` ONLY |
| `isa/isa_avx512.cpp` | `/arch:AVX512` (NO `/GL`) — 16-wide ZMM RayGen + Coherent Octant ZMM + **Cross-Octant & Bounce 2+ 2-Way Continuous-Refill 32-YMM EVEX** + 16-Wide ZMM BSDF + Integer-Port PCG32 | `#define ZAPT_SIMD_KERNEL_ONLY` + `contracts/accel_types.h` + `contracts/bsdf_pod.h` ONLY |

### Layer 3 — Integrity & Parity (`src/guard/` → `build\lib\zapt_guard.lib`, `/GL /LTCG`)
| Module | Owns |
| :--- | :--- |
| `guard/verify_guard.h/.cpp` | VBS-safe bare-metal vs. Guest VM check, debugger check, self `EXE_SHA256`, `TripleClockSpan`, telemetry-safe `NORMAL_PRIORITY_CLASS`, V2.0 `D2`/`D4` canonical SHA table |
| `guard/verify_parity.h/.cpp` | `spot_verify_framebuffer()` (64-px scalar diff), `run_golden_sentinel()` (`64x36 @ 4 spp, D2, 8b`), `run_4isa_parity_suite()` |

### Layer 4 — Split Win32 GUI (`src/ui/` → `build\lib\zapt_ui.lib`, `/GL /LTCG`)
| Module | Owns |
| :--- | :--- |
| `ui/gui_win32.h`, `ui/gui_state.h` | Public GUI entrypoint, `IDC_ED_RAMP`, `std::atomic<int64_t> run_start_ns`, shared `AppState` |
| `ui/gui_controls.cpp` | Sidebar controls, V2.0 `D2` Official preset ladder, `D1..D4` strict-LCD cache labels, `8x8..256x256` bucket selector, numeric `Soak(s)` & `Ramp(ms)`, `"Pin Cores/Threads..."`, `KB`/`MB` WorkSet formatting |
| `ui/gui_affinity_dlg.cpp` | Pure Win32 (`USER32`/`GDI32`) dark-mode modal core/thread affinity picker (`WM_QUIT`-safe) |
| `ui/gui_viewport.cpp` | Double-buffered GDI banner (incl. `pts` + `MRays/s` + `QPC` + `"CANCELLING..."`), `DT_CALCRECT`-centered V2.0 splash, live framebuffer scaling/blit, `atomic_ref` amber active-tile boxes, footer progress + `MRays/s` + live soak SHA status |
| `ui/gui_runner.cpp` | `THREAD_PRIORITY_ABOVE_NORMAL` flicker-free (`WM_ERASEBKGND`) Win32 message loop, persistent `render_soak_mt()` worker, 125 ms preview timer, thread-safe Save BMP/JSON dialogs |

### Layer 5 — Thin Entrypoint (`src/main.cpp`, `/GL /LTCG`)
- Parses CLI flags (`--preset`, `--mode`, `--pin-cores`, `--pin-threads`, `--bucket`, `--duration`, `--ramp-ms`, `--verify-isa`, `--json`, `--bmp`), invokes `zapt::run_gui()` or headless CLI runner (`render_soak_mt`), links all 4 `.lib` archives into `build\ZeoAcinuzPathTracer_V20.exe`.

---

## 4. Build, Validation & SMT Matrix Commands (Pure Windows CMD)
- Full rebuild: `build.bat --nopause`
- Fast single-layer rebuild: `build.bat core --nopause` | `build.bat isa --nopause` | `build.bat guard --nopause` | `build.bat ui --nopause` | `build.bat app --nopause`
- Exhaustive 10-gate validation: `tools\validate_v20.bat --nopause` (or `--quick`, `--no-32k`)
- 4-Topology SMT Compression & Cache-Tier Matrix: `tools\topo_smt_matrix_v20.bat --watts 85 --nopause` (or `--quick`)
- Multi-tier ISA & cache-ladder telemetry sweep: `tools\telemetry_sweep_v20.bat --watts 85 --nopause` (or `--4topo`, `--ramp-ms 0`)
