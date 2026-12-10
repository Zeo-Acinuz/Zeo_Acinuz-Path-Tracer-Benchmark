# Zeo_Acinuz Path Tracer Benchmark V2.0

**A free, open-source, zero-dependency C++20 deterministic CPU Monte Carlo path-tracing benchmark for Windows x64 — engineered for the DDR5/LPDDR5 era across heterogeneous hybrid (`P`/`E`/`LP-E`) and symmetric multi-core CPUs (up to `2,048` cores/threads), with a portable 128-bit SIMD algorithmic blueprint for future non-x86 mobile and server ports.**

V2.0 delivers 0-byte SHA-256 parity across all 4 isolated SIMD backends (`Scalar`, `SSE4.2`, `AVX2`, `AVX-512`), across all 6 bucket sizes (`8x8` through `256x256`), across `--ramp-ms` modes (`0..2000 ms`), and across every cache tier (`D1` L1D through `D4` DRAM).

## What's New in V2.0
* **Strict Cross-Ecosystem DDR5/LPDDR5 Lowest-Common-Denominator (LCD) Cache Ladder (`src/core/scene_generator.cpp`):**
  * **`D1` (`32 KB` L1D/L0D floor — `118` tris, `0` textures, `~14.1–15.3 KB` total):** Streamlined faceted gallery exercising all 4 BSDF classes (`Matte`, `MetalGGX`, `Glass`, `Emissive`) with `16x16` auto-bucketing (`768 B` local RGB) so pure ALU/SIMD compute fits strictly inside a `32 KB` L1D/L0D cache across desktop, mobile, and efficiency cores.
  * **`D2` (`128 KB` L2 floor — `582` tris, `2x 32x32` RGB = `6 KB`, `~77.7–81.8 KB` total) [Official Preset Anchor]:** Full 21-object gallery sized to fit strictly inside the smallest `128 KB` DDR5/LPDDR5 L2 cache tier, including L3-less low-power efficiency cores, mainstream desktop/mobile cores, and wide non-SMT cores.
  * **`D3` (`4 MB` L3/SLC floor — `21,592` tris, `2x 256x256` RGB = `384 KB`, `~2.95–3.08 MB` total):** Deep 21-object SAH BVH fitting inside `4 MB+` shared L3 and system-level caches across entry-level, mobile, and desktop CPUs.
  * **`D4` (`> 512 MB` DRAM spill — `4,481,048` tris, `2x 4096x4096` RGB = `96 MB`, `~633–662 MB` total):** Canonical heavy geometry (`0xb932df290b7fac02`) designed to overflow consumer, mobile, workstation, and high-capacity stacked L3 (`96–192 MB`) caches to isolate DDR5/IMC throughput.
* **2-Way Continuous-Refill Secondary Traversal & Optimized Scalar Baseline (`src/isa/isa_scalar.cpp`, `isa_sse42.cpp`, `isa_avx2.cpp`, `isa_avx512.cpp`):**
  * Single-site pointer-swap continuous-refill 2-way pool (`1.66 KB` state, `~5%` of `32 KB` L1D) eliminates static-pair tail collapse, per-step `vzeroupper`/call overhead, and per-sample stack zero-fill storms across heterogeneous hybrid (`P`/`E`/`LP-E`), symmetric multi-core, and non-SMT wide cores.
  * LFB-safe branchless `1L` node / `1L` leaf `_MM_HINT_T0` prefetching prevents `D4` DRAM and 10-LFB efficiency-core queue saturation while maintaining zero hot-loop vector spills across 16-register SSE4.2/AVX2 and 32-register AVX-512.
  * `isa_sse42.cpp` (`CWBVH4` + 2-way continuous-refill + 4-wide XMM BSDF + lazy UV gather) serves as a portable 128-bit SIMD algorithmic blueprint; `isa_scalar.cpp` adds inlined HotBVH2 traversal with stack-top `tmin` pruning, conservative pre-division culling, lazy UV interpolation, and exact final-bounce emissive short-circuiting.
* **Up to `2,048`-Core / `2,048`-Thread Server Scaling & 3-Tier Hybrid Protection (`src/core/thread_scheduler.cpp`, `src/core/bench_config.cpp`):**
  * Preserves full 32-Windows-Processor-Group (`2,048C` / `2,048T`) support (`kMaxBenchThreads = 2048u`, `SetThreadGroupAffinity`, `parse_index_list("0-2047")`, `VirtualAllocExNuma` + optional 2 MB Large Pages).
  * Adds lock-free **adaptive batched tile claiming** (`fetch_add(4)` at `64T..511T`, `fetch_add(8)` at `512T..2,048T` across the bulk 75%, automatically dropping to `1`-by-`1` in the final 25% tail) to cut cross-socket atomic contention 4x–8x.
  * Scales Soft-Start / Soft-Stop waves automatically (`8` waves `<= 64T`, `16` waves `65..256T`, `32` waves `257..2,048T`) with 40 ms Wave-0 Vcore pull-down, Soft-Bridge Cooldown, deferred final SHA, and oversubscription safety.
  * Tightens 3-tier hybrid (`P`/`E`/`LP-E`) auto-bucketing (`24x` balance multiplier) and caps `D1` auto-bucketing to `16x16`.
* **Unified Empirical Scoring (`base = 500`) & Precision Telemetry (`src/core/bench_config.cpp`, `src/core/cpu_topology.cpp`, `src/core/io_export.cpp`, `src/ui/`):**
  * Calibrated `compute_score_pts()` (`base = 500.0`, empirical `D1..D4` multipliers `0.5508x / 1.0000x / 1.3856x / 2.6435x`, `8b = 1.1100x`, `10b = 1.1841x`) aligns `CLASSIC-1080P`, `XTREME-4K..32K`, and `D1..D4` onto one unified compute-equivalent numeric scale while surfacing raw `MRays/s` directly in the Win32 GUI score banner, footer status bar, CLI, and JSON exports.
  * `classify_cache_advisory()` evaluates full `Tree + Hot + ColdShade + Textures` against reported `L1D`, `min L2`, and `L3` slices (`L1D-RESIDENT`, `L2-RESIDENT`, `L3-RESIDENT`, `EXTREME DRAM/IMC SPILL`) and auto-formats `working_set_mb` in `KB` when `< 1 MB`.

## Official Locked Preset Ladder (`D2` — `128 KB` L2 LCD)
* **`XTREME-4K` (Default):** `3840x2160 @ 512 spp` | D2 (`582` tris, `128 KB` L2) | 8 bounces (`~34B` max rays, Locked Golden Full SHA `591f16e3...`)
* **`XTREME-8K`:** `7680x4320 @ 1024 spp` | D2 (`582` tris, `128 KB` L2) | 8 bounces (`~272B` max rays)
* **`XTREME-16K`:** `15360x8640 @ 2048 spp` | D2 (`582` tris, `128 KB` L2) | 8 bounces (`~2.17T` max rays)
* **`XTREME-32K`:** `30720x17280 @ 4096 spp` | D2 (`582` tris, `128 KB` L2) | 8 bounces (`~17.4T` max rays)
* **`CLASSIC-1080P`:** `1920x1080 @ 16 spp` | D2 (`582` tris, `128 KB` L2) | 6 bounces (Locked Golden Full SHA `5e341cbd...`)

## Building From Source (Windows x64 CMD)
Requires only the free **Visual Studio 2022 C++ Build Tools** (*Desktop development with C++*):

```cmd
:: Full clean build of all 4 static libraries + standalone executable (/MT /LTCG)
build.bat --nopause

:: Fast single-layer incremental rebuilds
build.bat core --nopause
build.bat isa --nopause
build.bat guard --nopause
build.bat ui --nopause
build.bat app --nopause
build.bat clean --nopause
```

Output: `build\ZeoAcinuzPathTracer_V20.exe` (statically linked `/MT`, imports only `KERNEL32`, `USER32`, `GDI32`, `COMDLG32`, `bcrypt`).

## Validation, SMT Scaling & Multi-Tier Telemetry Harnesses
```cmd
:: Full 10-gate validation (all ISAs, ramp parity, buckets 8..256, D1..D4, 1080p..32K, bounces, topo/pin, soak, negative CLI, + XTREME-4K)
tools\validate_v20.bat --nopause

:: Fast 9-gate validation (skips full 512-spp XTREME-4K render)
tools\validate_v20.bat --quick --nopause

:: 4-Topology SMT Compression & Strict-LCD Cache-Tier Matrix (All-Core, No-SMT, 1C/SMT, 1C/1T across D1..D4 & SSE4.2/AVX2/AVX-512)
tools\topo_smt_matrix_v20.bat --watts 85 --nopause
tools\topo_smt_matrix_v20.bat --quick --watts 85 --nopause

:: Multi-Tier ISA & Cache-Ladder Telemetry Sweep (Scalar/SSE4.2/AVX2/AVX-512 across D1..D4)
tools\telemetry_sweep_v20.bat --watts 85 --nopause
tools\telemetry_sweep_v20.bat --4topo --watts 85 --nopause
```

## V2.0 Canonical Reference Hashes
* **Geometry FNV-1a (`kExpectedGeomHash`):**
  * `D1` (`118` tris, `32 KB` L1D): `0x87a322b2b9a38fe5`
  * `D2` (`582` tris, `128 KB` L2 Official): `0xa13a711672c510e8`
  * `D3` (`21,592` tris, `4 MB` L3): `0x266d04f74562e7ce`
  * `D4` (`4,481,048` tris, DRAM): `0xb932df290b7fac02`
* **Golden Sentinel (`64x36 @ 4 spp, D2, 8b`):** `63c85c40ff78d8fbcaef60031a402e3a6a602502c70ad3b50c109b6b8fc210ec`
* **`CLASSIC-1080P` (`1920x1080 @ 16 spp, D2, 6b`):** `5e341cbdd52efdbfb39b552038ca001548af0e91e7bb04c8c64a9e8947a85191`
* **`XTREME-4K` Official (`3840x2160 @ 512 spp, D2, 8b`):** `591f16e3fe12a3c133309fb99f5cf7434554b536a335d56e376847c495616a4a`
* **Custom Detail 4 4K Reference (`3840x2160 @ 512 spp, D4, 8b`):** `680ff5a5df97abec7304d48ebb8dcb3482ba7ba3bffc9e9439a64346a6ad33a9`

## Acknowledgments & Algorithm Notices
* **PCG32 (XSH-RR) PRNG:** Per-pixel and per-sample random number generation implements the PCG32 algorithm designed by Melissa E. O'Neill (reference implementation licensed under Apache-2.0).
* **Filmic Tone Mapping:** The rational filmic curve fit (`2.51, 0.03, 2.43, 0.59, 0.14`) follows Krzysztof Narkowicz's public-domain (CC0) analytical approximation.
* **Geometry Integrity Hash (`kExpectedGeomHash`):** Uses 64-bit FNV-1a by Glenn Fowler, Landon Curt Noll, and Kiem-Phong Vo (Public Domain).
* **Seeding, Spatial & Procedural Texture Hashing:** Uses SplitMix64 mixing constants by Sebastiano Vigna (Public Domain / CC0), spatial-hash primes (`73856093`, `19349663`) from Teschner et al. (2003), and 32-bit mixing primes (`374761393`, `668265263`, `1274126177`) derived from Yann Collet's xxHash32 constants in procedural value-noise generation.
* **Core Path-Tracing & BVH Math:** Implements standard textbook graphics algorithms (Möller-Trumbore ray-triangle intersection, Christophe Schlick's Fresnel approximation, Walter et al. GGX microfacet distribution, and Surface Area Heuristic BVH construction).

Released under the **MIT License**. See `ARCHITECTURE_MAP.md` for module ownership, dependency boundaries, and scaling rules.
