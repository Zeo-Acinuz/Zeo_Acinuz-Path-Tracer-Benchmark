# Zeo_Acinuz Path Tracer Benchmark (V2.0 Unified & Legacy V1.21 / V1.21X)

**A free, open-source, zero-dependency C++20 deterministic CPU Monte Carlo path-tracing benchmark for Windows x64.**

Zeo_Acinuz Path Tracer Benchmark is built as a transparent, unrestricted CPU rendering benchmark for anyone to run, audit, compile, and share. It compiles into a single portable `.exe` with zero external DLLs, zero external scene or texture files, a native Win32 GUI + CLI, and cryptographic SHA-256 verification enforcing 0-byte identical frame output across instruction sets (`Scalar`, `SSE4.2`, `AVX2`, `AVX-512`) and CPU generations.

## Editions Included

| Edition | Folder | Target Use Case | Default Workload |
| :--- | :--- | :--- | :--- |
| **V2.0 (Current — Unified Edition)** | `v2.0/` | Replaces separate Standard/Extreme builds with one modular engine: Strict-LCD `D1`–`D4` cache ladder, `XTREME-4K`..`32K` + `CLASSIC-1080P`, 2-way continuous-refill SIMD traversal, scalable `8`/`16`/`32`-wave soak, per-core/thread pinning, and Zero-Mercy integrity guards | `XTREME-4K`: `3840x2160 @ 512 spp` · `D2` (`582` tris, `128 KB` L2 LCD) · `8` bounces (`~34B` max rays) |
| **V1.21 (Legacy Standard)** | `standard-v1.21/` | Archived V1.21 standard release | `1920x1080 @ 16 spp` · `D1` (`203,032` tris) · `6` bounces |
| **V1.21X (Legacy Extreme)** | `xtreme-v1.21x/` | Archived V1.21X heavy DRAM/extreme release | `3840x2160 @ 256 spp` · `D4` (`4,481,048` tris) · `8` bounces (`17.0B` max rays) |

## What's New in V2.0

* **Strict Cross-Ecosystem Cache Ladder (`D1`–`D4`):**
  * **`D1` (`32 KB` L1D floor — `118` tris, `0` textures, `~14.1–15.3 KB`):** Pure ALU/SIMD compute fitting inside a `32 KB` L1D cache with `16x16` auto-bucketing.
  * **`D2` (`128 KB` L2 floor — `582` tris, `2x 32x32` RGB = `6 KB`, `~77.7–81.8 KB`) [Official Preset Anchor]:** Full 21-object gallery fitting inside a `128 KB` L2 cache across desktop, mobile, and L3-less efficiency cores.
  * **`D3` (`4 MB` L3/SLC floor — `21,592` tris, `2x 256x256` RGB = `384 KB`, `~2.95–3.08 MB`):** Shared L3/SLC compute-bound SAH BVH tier.
  * **`D4` (`> 512 MB` DRAM spill — `4,481,048` tris, `2x 4096x4096` RGB = `96 MB`, `~633–662 MB`):** Overflows consumer, workstation, and stacked L3 caches to isolate memory/IMC throughput.
* **4 Isolated Runtime SIMD Backends (0-Byte Cross-ISA Parity):**
  * `Scalar`, `SSE4.2` (`CWBVH4`), `AVX2` (`CWBVH8`), and `AVX-512` (512-bit ZMM + 32-YMM EVEX) compiled into separate non-`/GL` SIMD translation units with `#pragma fp_contract(off)` and zero-overhead build-time degenerate-triangle neutralization (`|e1 x e2|^2 < 1e-14f`).
  * Single-site pointer-swap **2-way continuous-refill secondary traversal** with branchless `1L/1L` `_MM_HINT_T0` prefetching (`1.66 KB` state) for high single-thread saturation across symmetric and non-SMT wide cores.
* **Official Powers-of-2 Locked Ladder (`D2` — `128 KB` L2):**
  * `XTREME-4K` (`3840x2160 @ 512 spp`, 8b — Locked Golden Full SHA)
  * `XTREME-8K` (`7680x4320 @ 1024 spp`, 8b)
  * `XTREME-16K` (`15360x8640 @ 2048 spp`, 8b)
  * `XTREME-32K` (`30720x17280 @ 4096 spp`, 8b)
  * `CLASSIC-1080P` (`1920x1080 @ 16 spp`, 6b — Locked Golden Full SHA)
* **Zero-Mercy Integrity Guards & Up to 2,048-Thread Scaling:**
  * Single-shot Win32 `QueryPerformanceCounter` render timer cross-checked against `GetTickCount64()` and hardware `RDTSC` (latches timer skew across every soak pass).
  * Hardcoded 4-ISA Golden Sentinel + post-render 64-pixel independent Scalar Spot-Verify + per-tile completion audit + VBS-safe bare-metal/Guest VM detection + debugger checks + self `EXE_SHA256` + signed `RESULT_SHA256`.
  * Supports 32 Windows Processor Groups (`1`–`2,048` threads), multi-NUMA read-only acceleration replication (`VirtualAllocExNuma`), OS power-throttling opt-out, telemetry-safe `NORMAL`/`BELOW_NORMAL` worker priority, adaptive batched tile claiming, customizable bucket sizes (`8x8`..`256x256`), sustained thermal soaks (`0`–`86,400 s`), scalable `8`/`16`/`32`-wave Soft-Start/Soft-Stop ramping (`0`–`2,000 ms`), and manual core/thread affinity pinning.
* **Unified Empirical Scoring (`base = 500`) & Live `MRays/s`:**
  * Calibrated `D1`–`D4` and bounce work curves place `CLASSIC-1080P`, `XTREME-4K`..`32K`, and all four cache tiers onto one unified scale while displaying raw `MRays/s` directly in the Win32 GUI banner, footer, CLI, and JSON export.

## Quick Start (Download Pre-Built Executables)

1. Open the **Releases** section on the right side of this page.
2. Download **`ZeoAcinuzPathTracer_V20_Win64.zip`** (recommended) or legacy V1.21 / V1.21X builds.
3. Extract the ZIP to any folder and double-click **`ZeoAcinuzPathTracer_V20.exe`** to open the GUI (or run with `--cli --help` in Command Prompt).

> **Note on Windows SmartScreen / Antivirus:** Because this is a free, unsigned open-source community project, Windows Defender SmartScreen may display *"Windows protected your PC"* on first launch. Verify the `.exe` SHA-256 checksum against the Releases page using `certutil -hashfile ZeoAcinuzPathTracer_V20.exe SHA256`, or compile directly from the public source code in under 30 seconds using `build.bat`.

## Building From Source (Windows x64)

Only the free **Visual Studio 2022 Build Tools** (*Desktop development with C++* workload) is required. No CMake or external libraries needed.

1. Download this repository (**Code → Download ZIP**) and extract it.
2. Open the **`v2.0`** folder.
3. Double-click **`build.bat`** (or run `build.bat --nopause` in Command Prompt).
4. Your standalone executable is created at `build\ZeoAcinuzPathTracer_V20.exe`.

See `v2.0/README.md` for CLI flags and validation harnesses, and `v2.0/ARCHITECTURE_MAP.md` for module boundaries and scaling internals.

## Hardware-Verified Reference Results (V2.0)

*Measured on AMD Ryzen 9 9955HX (16C/32T, 128 GB DDR5-5600, Windows 11 bare-metal) at `45W PPT` steady-state unless noted (`EXE_SHA256`: `25571d9a72ba2d405e8a76dadf74503e696e84351723547423c4810379ff737e`).*

| Workload & Topology (`9955HX`, `45W PPT`) | Scalar | SSE4.2 | AVX2 | AVX-512 | Frame SHA-256 Parity |
| :--- | :---: | :---: | :---: | :---: | :---: |
| **`XTREME-4K` (`4K @ 512 spp, D2, 8b`) — All-Core (16C/32T)** | — | — | — | `23,793 pts` (`42.87 MRays/s`, `99.06 s`) | `591f16e3...` (**4-ISA MATCH**) |
| **`CLASSIC-1080P` (`1080p @ 16 spp, D2, 6b`) — All-Core (16C/32T)** | `10,600 pts` (`21.20 MRays/s`) | `14,837 pts` (`29.67 MRays/s`) | `21,375 pts` (`42.75 MRays/s`) | `22,573–23,305 pts` (`45.15–46.61 MRays/s`) | `5e341cbd...` (**4-ISA MATCH**) |
| **`CLASSIC-1080P` — Single-Core (`1C/2T`) / Single-Thread (`1C/1T`)** | — | `1,827` / `1,162 pts` | `2,677` / `1,722 pts` | `2,889` / `1,809 pts` | `5e341cbd...` (**SHA-MATCH**) |
| **Cache-Tier Ladder (`D1` / `D2` / `D3` / `D4`, 8b) — All-Core AVX-512** | — | — | — | `24,350` / `23,660` / `23,117` / `23,553 pts` | **SHA-MATCH** |

### V2.0 Canonical Reference Hashes
* **Geometry FNV-1a (`kExpectedGeomHash`):**
  * `D1` (`118` tris, `32 KB` L1D): `0x87a322b2b9a38fe5`
  * `D2` (`582` tris, `128 KB` L2 Official): `0xa13a711672c510e8`
  * `D3` (`21,592` tris, `4 MB` L3): `0x266d04f74562e7ce`
  * `D4` (`4,481,048` tris, DRAM): `0xb932df290b7fac02`
* **Golden Sentinel (`64x36 @ 4 spp, D2, 8b`):** `63c85c40ff78d8fbcaef60031a402e3a6a602502c70ad3b50c109b6b8fc210ec`
* **`CLASSIC-1080P` (`1920x1080 @ 16 spp, D2, 6b`):** `5e341cbdd52efdbfb39b552038ca001548af0e91e7bb04c8c64a9e8947a85191`
* **`XTREME-4K` Official (`3840x2160 @ 512 spp, D2, 8b`):** `591f16e3fe12a3c133309fb99f5cf7434554b536a335d56e376847c495616a4a`
* **Custom Detail 4 4K Reference (`3840x2160 @ 512 spp, D4, 8b`):** `680ff5a5df97abec7304d48ebb8dcb3482ba7ba3bffc9e9439a64346a6ad33a9`

<details>
<summary><strong>Legacy V1.21 Hardware-Verified Reference Results & Hashes</strong></summary>

| CPU & Configuration | Workload (`1080p @ 16 spp, D1`) | Scalar | SSE4.2 | AVX2 | AVX-512 | Frame SHA-256 Parity |
| :--- | :--- | :---: | :---: | :---: | :---: | :---: |
| AMD Ryzen 9 9955HX (`16C/32T`, `85W PPT`, tuned) | All-Core (`16C/32T`) | `15,262` | `26,491` | `34,185` | `35,713` (`60s` avg: `35,548`) | SHA-MATCH |
| AMD Ryzen 9 9955HX (`16C/32T`, `85W PPT`, tuned) | Single-Core (`1C/2T`) / Single-Thread (`1C/1T`) | — | — | `2,714` / `1,667` | `2,819` / `1,725` | SHA-MATCH |
| AMD Ryzen 9 5900HX (`8C/16T`, Zen 3) | All-Core (`8C/16T`) | `6,000` | `11,000` | `13,744` | *(fallback to AVX2)* | SHA-MATCH (matches 9955HX) |

* Canonical V1.21 Detail 1 Frame SHA-256 (`1920x1080 @ 16 spp, 6b`): `a650b4f3e7567c4b5336607171f5c79e74494d3d12cbe82a9dd90cbcf0ceac7c`
* Canonical V1.21 Detail 2 Frame SHA-256 (`1920x1080 @ 16 spp, 6b`): `6280ab0aee14fbdc8a10a905095e358b5e69ed80a4b9155796e6d37b8b5774ee`
* Canonical V1.21X Golden Sentinel SHA-256 (`64x36 @ 4 spp, D1, 8b`): `98f23ef980e3ce053a5e9a61207cadc5bf0a25be32dad785c366af9f1c6f59be`

</details>

## Acknowledgments & Development Transparency

This project was created by Zeo_Acinuz with AI-assisted code generation and iteratively validated on physical AMD Ryzen Zen 3 and Zen 5 hardware with full sensor telemetry and bit-exact cross-ISA / cross-generation SHA-256 verification.

* **PCG32 (XSH-RR) PRNG:** Per-pixel and per-sample random number generation implements the PCG32 algorithm designed by Melissa E. O'Neill (reference implementation licensed under Apache-2.0).
* **Filmic Tone Mapping:** The rational filmic curve fit (`2.51, 0.03, 2.43, 0.59, 0.14`) follows Krzysztof Narkowicz's public-domain (CC0) analytical approximation.
* **Geometry Integrity Hash (`kExpectedGeomHash`):** Uses 64-bit FNV-1a by Glenn Fowler, Landon Curt Noll, and Kiem-Phong Vo (Public Domain).
* **Seeding, Spatial & Procedural Texture Hashing:** Uses SplitMix64 mixing constants by Sebastiano Vigna (Public Domain / CC0), spatial-hash primes (`73856093`, `19349663`) from Teschner et al. (2003), and 32-bit mixing primes (`374761393`, `668265263`, `1274126177`) derived from Yann Collet's xxHash32 constants in procedural value-noise generation.
* **Core Path-Tracing & BVH Math:** Implements standard textbook graphics algorithms (Möller-Trumbore ray-triangle intersection, Christophe Schlick's Fresnel approximation, Walter et al. GGX microfacet distribution, and Surface Area Heuristic BVH construction).

Released under the **MIT License** — free for anyone to use, study, modify, benchmark, and redistribute without restriction.
