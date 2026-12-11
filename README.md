# Zeo_Acinuz Path Tracer Benchmark (V2.0 Universal x86-64 & ARM64 + Legacy V1.21 / V1.21X)

**A free, open-source, zero-dependency C++20 deterministic CPU Monte Carlo path-tracing benchmark for x86-64, ARM64, and Android.**

Zeo_Acinuz Path Tracer Benchmark is built as a transparent, unrestricted CPU rendering benchmark for anyone to run, audit, compile, and share. It compiles into a standalone native binary (portable Windows `.exe`, native Android ARM64 `.apk`, or ARM64 CLI for Android, Linux, macOS Apple Silicon, and Windows ARM64) with zero external libraries, zero external scene or texture files, and cryptographic SHA-256 verification enforcing **0-byte identical frame output** across instruction sets (`Scalar`, `SSE4.2`, `AVX2`, `AVX-512`, `NEON`, `VLA SVE`) and CPU architectures.

## Editions Included

| Edition | Folder | Target Use Case | Default Workload |
| :--- | :--- | :--- | :--- |
| **V2.0 (Current — Universal x86-64 & ARM64 + Android APK)** | `v2.0/` | Unified cross-architecture engine: Strict-LCD `D1`–`D4` cache ladder, `XTREME-4K`..`32K` + `CLASSIC-1080P`, 6 isolated SIMD backends (`Scalar`, `SSE4.2`, `AVX2`, `AVX-512`, `NEON`, `VLA SVE`), native Win32 GUI + Android ARM64 APK + CLI, scalable `8`/`16`/`32`-wave soak, per-core/thread pinning, and Zero-Mercy integrity guards | `XTREME-4K`: `3840x2160 @ 512 spp` · `D2` (`582` tris, `128 KB` L2 LCD) · `8` bounces (`~34B` max rays) |
| **V1.21 (Legacy Standard)** | `standard-v1.21/` | Archived Windows x64 V1.21 standard release | `1920x1080 @ 16 spp` · `D1` (`203,032` tris) · `6` bounces |
| **V1.21X (Legacy Extreme)** | `xtreme-v1.21x/` | Archived Windows x64 V1.21X heavy DRAM/extreme release | `3840x2160 @ 256 spp` · `D4` (`4,481,048` tris) · `8` bounces (`17.0B` max rays) |

## What's New in V2.0 (x86-64, ARM64 & Android APK)

- **Strict Cross-Ecosystem Cache Ladder (`D1`–`D4`):**
  - **`D1` (`32 KB` L1D floor — `118` tris, `0` textures, `~14.1–15.3 KB`):** Pure ALU/SIMD compute fitting inside a `32 KB` L1D cache with `16x16` auto-bucketing.
  - **`D2` (`128 KB` L2 floor — `582` tris, `2x 32x32` RGB = `6 KB`, `~77.7–81.8 KB`) [Official Preset Anchor]:** Full 21-object gallery fitting inside a `128 KB` L2 cache across desktop, mobile, and L3-less efficiency cores.
  - **`D3` (`4 MB` L3/SLC floor — `21,592` tris, `2x 256x256` RGB = `384 KB`, `~2.95–3.08 MB`):** Shared L3/SLC compute-bound SAH BVH tier.
  - **`D4` (`> 512 MB` DRAM spill — `4,481,048` tris, `2x 4096x4096` RGB = `96 MB`, `~633–662 MB`):** Overflows consumer, workstation, and stacked L3 caches to isolate memory/IMC throughput.
- **6 Isolated Runtime SIMD Backends (0-Byte Cross-Architecture SHA-256 Parity):**
  - **x86-64:** `Scalar`, `SSE4.2` (`CWBVH4`), `AVX2` (`CWBVH8`), and `AVX-512` (512-bit ZMM + 32-YMM EVEX).
  - **ARM64:** `Scalar`, `NEON` (128-bit AdvSIMD + `CWBVH4`), and universal **VLA `SVE`** (vector-length-agnostic `128`/`256`/`512`-bit runtime scaling with `CWBVH4`/`CWBVH8`).
  - Compiled into strictly isolated non-LTO/non-`/GL` SIMD translation units with FP contraction disabled (`#pragma fp_contract(off)` / `-ffp-contract=off`), zero-overhead build-time degenerate-triangle neutralization (`|e1 x e2|^2 < 1e-14f`), and single-site pointer-swap **2-way continuous-refill secondary traversal**.
- **Native Android ARM64 APK (Pure Android SDK — Zero AndroidX / Zero Gradle):**
  - Targets Android 10–15+ (`API 29–35`), 16 KB page-aligned (`extractNativeLibs="false"`), built offline from pure Windows CMD (`build_android_apk.bat`).
  - Features hard-locked Official presets, a single mutually-exclusive **CPU Core / Thread Allocation** selector (with ranked core-to-OS-CPU mapping), an always-visible engine-resolved **`ACTIVE EXECUTION PLAN`** card, live `640x360` progressive viewport, OOM pre-checks and worker exception guards, JSON/BMP export, and an automated 10-gate on-device GUI + SHA-256 validation harness (`tools\validate_android_apk.bat`).
- **Official Powers-of-2 Locked Ladder (`D2` — `128 KB` L2):**
  - `XTREME-4K` (`3840x2160 @ 512 spp`, 8b — Locked Golden Full SHA)
  - `XTREME-8K` (`7680x4320 @ 1024 spp`, 8b)
  - `XTREME-16K` (`15360x8640 @ 2048 spp`, 8b)
  - `XTREME-32K` (`30720x17280 @ 4096 spp`, 8b)
  - `CLASSIC-1080P` (`1920x1080 @ 16 spp`, 6b — Locked Golden Full SHA)
- **Zero-Mercy Integrity Guards & Up to 2,048-Thread Scaling:**
  - Dual-clock render timing (`QueryPerformanceCounter` + `GetTickCount64`/`RDTSC` on Windows; `CLOCK_MONOTONIC` + `CNTVCT_EL0` on ARM64) with per-pass skew latching.
  - Clean-room RFC 6234 / FIPS 180-4 SHA-256, hardcoded Golden Sentinel, post-render 64-pixel independent Scalar Spot-Verify, per-tile completion audit, bare-metal/VM and debugger checks, self `EXE_SHA256` (`dladdr()` APK self-hash on Android), and signed `RESULT_SHA256`.
  - Supports up to `2,048` threads across 32 Windows Processor Groups, multi-NUMA read-only acceleration replication, hybrid P/E/Prime core ranking, customizable bucket sizes (`8x8`..`256x256`), sustained thermal soaks (`0`–`86,400 s`), scalable Soft-Start/Soft-Stop ramping (`0`–`2,000 ms`), and manual core/thread affinity pinning.
- **Unified Empirical Scoring (`base = 500`) & Live `MRays/s`:**
  - Calibrated `D1`–`D4` and bounce work curves place `CLASSIC-1080P`, `XTREME-4K`..`32K`, and all four cache tiers onto one unified scale while displaying raw `MRays/s` across the Win32 GUI, Android APK, CLI, and JSON exports.

## Quick Start (Download Pre-Built Binaries)

Open the **Releases** section on the right side of this page and choose your platform:

- **Windows 10/11 x86-64:** Download **`ZeoAcinuzPathTracer_V20_Win64.zip`**, extract it, and double-click **`ZeoAcinuzPathTracer_V20.exe`** to open the Win32 GUI (or run with `--cli --help` in Command Prompt).
- **Android 10–15+ ARM64 (Smartphones & Tablets):** Download **`ZeoAcinuzPathTracer_V20_ARM64.apk`** and sideload it directly on your device (or install via `adb install -r ZeoAcinuzPathTracer_V20_ARM64.apk`).
- **Android ARM64 CLI (ADB Shell):** Download **`zapt_v20_arm64`** to run headless CLI sweeps via `/data/local/tmp`.

> **Note on Windows SmartScreen / Android Sideloading / Antivirus:** Because this is a free, unsigned open-source community project, Windows SmartScreen, Android Play Protect, or heuristic AV engines may warn on first launch. Verify every binary's SHA-256 checksum against `SHA256SUMS.txt` on the Releases page (`certutil -hashfile <file> SHA256`), or compile directly from the public clean-room source code in `v2.0/`.

## Building From Source (`v2.0/`)

All build scripts live inside the **`v2.0/`** folder and require zero CMake, Gradle, or third-party dependencies:

| Target Platform | Script (inside `v2.0/`) | Toolchain Required |
| :--- | :--- | :--- |
| **Windows x86-64 (GUI + CLI)** | `build.bat --nopause` | Visual Studio 2022/2026 C++ Build Tools (MSVC) |
| **Android ARM64 `.apk` (GUI)** | `build_android_apk.bat` | Android NDK + Android SDK Build-Tools + OpenJDK 17+ |
| **Android ARM64 CLI (ADB)** | `build_android_arm64.bat` | Android NDK |
| **Windows ARM64 (GUI + CLI)** | `build_win_arm64.bat` | Visual Studio 2022/2026 MSVC ARM64 Build Tools |
| **Linux ARM64 (NEON + VLA SVE)** | `./build_linux_arm64.sh` | GCC or Clang (`-std=c++20`) |
| **macOS Apple Silicon (M1–M4+)** | `./build_macos_arm64.sh` | Apple Clang / Xcode Command Line Tools |

See `v2.0/README.md` for full CLI flags and validation harnesses (`tools\validate_v20.bat`, `tools\validate_android_v20.bat`, `tools\validate_android_apk.bat`), and `v2.0/ARCHITECTURE_MAP.md` for module boundaries and scaling internals.

## Hardware-Verified Reference Results (V2.0)

### Desktop x86-64 — AMD Ryzen 9 9955HX (`16C/32T`, `128 GB` DDR5-5600, Windows 11, `45W PPT` steady-state)

| Workload & Topology (`9955HX`, `45W PPT`) | Scalar | SSE4.2 | AVX2 | AVX-512 | Frame SHA-256 Parity |
| :--- | :---: | :---: | :---: | :---: | :---: |
| **`XTREME-4K` (`4K @ 512 spp, D2, 8b`) — All-Core (16C/32T)** | — | — | — | `23,793 pts` (`42.87 MRays/s`, `99.06 s`) | `591f16e3...` (**4-ISA MATCH**) |
| **`CLASSIC-1080P` (`1080p @ 16 spp, D2, 6b`) — All-Core (16C/32T)** | `10,600 pts` (`21.20 MRays/s`) | `14,837 pts` (`29.67 MRays/s`) | `21,375 pts` (`42.75 MRays/s`) | `22,573–23,305 pts` (`45.15–46.61 MRays/s`) | `5e341cbd...` (**4-ISA MATCH**) |
| **`CLASSIC-1080P` — Single-Core (`1C/2T`) / Single-Thread (`1C/1T`)** | — | `1,827` / `1,162 pts` | `2,677` / `1,722 pts` | `2,889` / `1,809 pts` | `5e341cbd...` (**SHA-MATCH**) |
| **Cache-Tier Ladder (`D1` / `D2` / `D3` / `D4`, 8b) — All-Core AVX-512** | — | — | — | `24,350` / `23,660` / `23,117` / `23,553 pts` | **SHA-MATCH** |

### Mobile ARM64 — Samsung Galaxy S22 (`Snapdragon 8 Gen 1 / QTI SM8450`, Hybrid `8C/8T`, Android ARM64 APK)

| Workload & Topology (`Snapdragon 8 Gen 1`, Bare-Metal APK) | Scalar | NEON (128-bit) | Cross-Arch Frame SHA-256 Parity |
| :--- | :---: | :---: | :---: |
| **`XTREME-4K` (`4K @ 512 spp, D2, 8b`) — All-Core (8C/8T)** | — | `2,067 pts` (`3.72 MRays/s`, `1,140.16 s`) | `591f16e3...` (**EXACT 0-BYTE MATCH vs x86-64**) |
| **`CLASSIC-1080P` (`1080p @ 16 spp, D2, 6b`) — All-Core (8C/8T)** | `1,823 pts` | `2,321–2,354 pts` (`4.64–4.71 MRays/s`, `~7.1 s`) | `5e341cbd...` (**EXACT 0-BYTE MATCH vs x86-64**) |
| **`CLASSIC-1080P` — Single-Core (`1C/1T` Prime Core 0)** | — | `697 pts` (`1.39 MRays/s`, `23.80 s`) | `5e341cbd...` (**EXACT 0-BYTE MATCH vs x86-64**) |

*(Universal VLA `SVE` 128-bit, 256-bit, and 512-bit paths are verified bit-exact against `Scalar` and `NEON` across Golden Sentinel, `D1`–`D3`, and odd non-tile-aligned resolutions.)*

### V2.0 Canonical Reference Hashes
- **Geometry FNV-1a (`kExpectedGeomHash`):**
  - `D1` (`118` tris, `32 KB` L1D): `0x87a322b2b9a38fe5`
  - `D2` (`582` tris, `128 KB` L2 Official): `0xa13a711672c510e8`
  - `D3` (`21,592` tris, `4 MB` L3): `0x266d04f74562e7ce`
  - `D4` (`4,481,048` tris, DRAM): `0xb932df290b7fac02`
- **Golden Sentinel (`64x36 @ 4 spp, D2, 8b`):** `63c85c40ff78d8fbcaef60031a402e3a6a602502c70ad3b50c109b6b8fc210ec`
- **`CLASSIC-1080P` (`1920x1080 @ 16 spp, D2, 6b`):** `5e341cbdd52efdbfb39b552038ca001548af0e91e7bb04c8c64a9e8947a85191`
- **`XTREME-4K` Official (`3840x2160 @ 512 spp, D2, 8b`):** `591f16e3fe12a3c133309fb99f5cf7434554b536a335d56e376847c495616a4a`
- **Custom Detail 4 4K Reference (`3840x2160 @ 512 spp, D4, 8b`):** `680ff5a5df97abec7304d48ebb8dcb3482ba7ba3bffc9e9439a64346a6ad33a9`

<details>
<summary><strong>Legacy V1.21 Hardware-Verified Reference Results & Hashes</strong></summary>

| CPU & Configuration | Workload (`1080p @ 16 spp, D1`) | Scalar | SSE4.2 | AVX2 | AVX-512 | Frame SHA-256 Parity |
| :--- | :--- | :---: | :---: | :---: | :---: | :---: |
| AMD Ryzen 9 9955HX (`16C/32T`, `85W PPT`, tuned) | All-Core (`16C/32T`) | `15,262` | `26,491` | `34,185` | `35,713` (`60s` avg: `35,548`) | SHA-MATCH |
| AMD Ryzen 9 9955HX (`16C/32T`, `85W PPT`, tuned) | Single-Core (`1C/2T`) / Single-Thread (`1C/1T`) | — | — | `2,714` / `1,667` | `2,819` / `1,725` | SHA-MATCH |
| AMD Ryzen 9 5900HX (`8C/16T`, Zen 3) | All-Core (`8C/16T`) | `6,000` | `11,000` | `13,744` | *(fallback to AVX2)* | SHA-MATCH (matches 9955HX) |

- Canonical V1.21 Detail 1 Frame SHA-256 (`1920x1080 @ 16 spp, 6b`): `a650b4f3e7567c4b5336607171f5c79e74494d3d12cbe82a9dd90cbcf0ceac7c`
- Canonical V1.21 Detail 2 Frame SHA-256 (`1920x1080 @ 16 spp, 6b`): `6280ab0aee14fbdc8a10a905095e358b5e69ed80a4b9155796e6d37b8b5774ee`
- Canonical V1.21X Golden Sentinel SHA-256 (`64x36 @ 4 spp, D1, 8b`): `98f23ef980e3ce053a5e9a61207cadc5bf0a25be32dad785c366af9f1c6f59be`

</details>

## Acknowledgments, Clean-Room & Development Transparency

This project was created by Zeo_Acinuz with AI-assisted code generation and iteratively validated on physical AMD Ryzen (Zen 3 & Zen 5) and Qualcomm Snapdragon 8 Gen 1 (ARM64) hardware with full sensor telemetry and bit-exact cross-ISA / cross-architecture SHA-256 verification.

- **Clean-Room Source (MIT License):** All source files in `v2.0/src/` and `v2.0/android/` are original, clean-room C++20, pure Android SDK Java, and XML implementations with zero external or third-party library dependencies.
- **PCG32 (XSH-RR) PRNG:** Per-pixel and per-sample random number generation implements the published PCG32 algorithm designed by Melissa E. O'Neill (reference implementation licensed under Apache-2.0; implemented clean-room here).
- **SHA-256 (`v2.0/src/contracts/sha256.h`):** Clean-room implementation of the public FIPS 180-4 / RFC 6234 specification.
- **Filmic Tone Mapping:** The rational filmic curve fit (`2.51, 0.03, 2.43, 0.59, 0.14`) follows Krzysztof Narkowicz's public-domain (CC0) analytical approximation.
- **Geometry Integrity Hash (`kExpectedGeomHash`):** Uses 64-bit FNV-1a by Glenn Fowler, Landon Curt Noll, and Kiem-Phong Vo (Public Domain).
- **Seeding, Spatial & Procedural Texture Hashing:** Uses SplitMix64 mixing constants by Sebastiano Vigna (Public Domain / CC0), spatial-hash primes (`73856093`, `19349663`) from Teschner et al. (2003), and 32-bit mixing primes (`374761393`, `668265263`, `1274126177`) derived from Yann Collet's xxHash32 constants in procedural value-noise generation.
- **Core Path-Tracing & BVH Math:** Implements standard textbook graphics algorithms and published research concepts clean-room: Möller-Trumbore ray-triangle intersection, Christophe Schlick's Fresnel approximation, Walter et al. GGX microfacet distribution, Surface Area Heuristic (SAH) BVH construction, and quantized Compressed Wide BVH (`CWBVH4`/`CWBVH8`) layouts inspired by Henri Ylitie, Tero Karras, and Samuli Laine (HPG 2017, *"Efficient Incoherent Ray Traversal on GPUs Through Compressed Wide BVHs"*).
- **Hardware Intrinsics & Standard Platform Toolchains:** ARM64 SIMD kernels (`isa_neon.cpp`, `isa_sve.cpp`) use standard public Arm C Language Extensions (ACLE) intrinsics (`<arm_neon.h>`, `<arm64_neon.h>`, `<arm_sve.h>`). Compiled binaries link only against standard platform runtimes (Microsoft Visual C++ CRT on Windows, LLVM `libc++` under Apache-2.0 with LLVM Exception on Android/macOS, and GCC `libstdc++` under GPLv3 with GCC Runtime Library Exception on Linux). External vendor toolchains (`adb`, Android NDK, Android SDK Build-Tools, OpenJDK, MSVC) are not redistributed in this repository.

Released under the **MIT License** — free for anyone to use, study, modify, benchmark, and redistribute without restriction.
