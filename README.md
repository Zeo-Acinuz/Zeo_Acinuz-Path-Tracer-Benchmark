# Zeo_Acinuz Path Tracer Benchmark (V1.21 & V1.21X)

**A free, open-source, zero-dependency C++20 deterministic CPU Monte Carlo path-tracing benchmark for Windows x64.**

Zeo_Acinuz Path Tracer Benchmark is built as a transparent, unrestricted CPU rendering benchmark for anyone to run, audit, compile, and share. It compiles into a single portable `.exe` with **zero external DLLs**, **zero external scene or texture files**, a native Win32 GUI + CLI, and cryptographic **SHA-256 frame verification** that enforces bit-for-bit identical image output across instruction sets and CPU generations.

---

## Two Editions Included

| Edition | Folder | Target Use Case | Default Workload |
| :--- | :--- | :--- | :--- |
| **Zeo_Acinuz Path Tracer Benchmark V1.21** | [`standard-v1.21/`](standard-v1.21/) | Everyday CPU benchmarking, SIMD ISA scaling tests, undervolt/thermal stability soaks, and open engine development | `1920x1080` @ `16 spp` · Detail 1 (`203,032` tris) · 6 bounces |
| **Zeo_Acinuz Path Tracer Benchmark V1.21X** | [`xtreme-v1.21x/`](xtreme-v1.21x/) | High-core-count workstation/HEDT CPUs, extreme overclocking validation, and zero-mercy anti-corruption verification | `3840x2160` (4K) @ `256 spp` · Detail 4 (`4,481,048` tris) · 8 bounces (`17.0B` max rays) |

---

## Key Features

* **100% Self-Contained & Portable:** Single Win32 `.exe` statically linked with `/MT`. No installers, no runtime redistributables, and no external `.dll` dependencies.
* **Physically Based Monte Carlo Path Tracer:** Procedurally generates a 3D gallery (metallic GGX torus knot, brushed-metal rings, refractive dielectric glass spheres with Schlick Fresnel reflection/refraction, fluted stone columns, textured walls/floor, and emissive area lights) rendered with cosine-weighted hemisphere diffuse sampling, multi-bounce global illumination, and ACES filmic tone mapping.
* **4 Isolated Runtime SIMD Paths:** `Scalar`, `SSE4.2`, `AVX2`, and `AVX-512` compiled into separate translation units and dispatched safely at runtime with automatic fallback.
* **Cross-CPU Bit-Exact Determinism:** Self-contained IEEE-754 float32 math (`det_math.h`) and `#pragma fp_contract(off)` eliminate C-runtime ISA dispatch drift. Verified **0-byte difference** across all 4 SIMD paths and across AMD Zen 3 and Zen 5 generations.
* **Modern Core & Hybrid Topology Scaling (1 to 2,048 Threads):** Supports Windows processor groups, multi-NUMA read-only acceleration replication (`VirtualAllocExNuma`), EcoQoS opt-out, and vendor-neutral core ranking across symmetric and hybrid (P / E / L3-less LP-E) CPUs.
* **Standard Categories & Sustained Soaks:** Supports `All-Core`, `Single-Core (SMT)`, `Single-Thread (1T)`, No-SMT, custom core/thread pinning, and 60-second / 10-minute sustained thermal loops.
* **Zero-Mercy Integrity Guards (V1.21X Edition):**
  * Locked Official Presets (`XTREME-4K`, `XTREME-1080P`, `CLASSIC-CHECK`).
  * Single-shot Win32 `QueryPerformanceCounter` render timer cross-checked against `GetTickCount64()` and hardware `RDTSC` (flags timer skew).
  * Hardcoded 4-ISA **Golden Sentinel** check + post-render **64-pixel independent Scalar Spot-Verify** + per-tile completion audit (rejects dropped tiles or 1-bit silent instability with `INVALID RUN`).
  * VBS-safe bare-metal / Guest VM detection, debugger checks, and executable SHA-256 self-hashing.

---

## Quick Start (Download Pre-Built Executables)

1. Open the **[Releases](../../releases)** section on the right side of this page.
2. Download `ZeoAcinuzPathTracer_V121_Win64.zip` and/or `ZeoAcinuzPathTracer_V121X_Win64.zip`.
3. Extract the ZIP to any folder and double-click the `.exe` to open the GUI.

> **Note on Windows SmartScreen / Antivirus:** Because this is a free, unsigned open-source community project, Windows Defender SmartScreen may display *"Windows protected your PC"* on first launch. You can verify the `.exe` SHA-256 checksum against the Releases page using `certutil -hashfile <file>.exe SHA256`, or compile directly from the public source code in under 30 seconds using `build.bat`.

---

## Building From Source (Windows x64)

Only the free **Visual Studio 2022 Build Tools** (*"Desktop development with C++"* workload) is required. No CMake or external libraries needed.

1. Download this repository (Code → Download ZIP) and extract it.
2. Open either `standard-v1.21` or `xtreme-v1.21x`.
3. Double-click **`build.bat`**.
4. Your standalone executable is created at `build\ZeoAcinuzPathTracer_V121.exe` or `build\ZeoAcinuzPathTracer_V121X.exe`.

See [`docs/USER_GUIDE.md`](docs/USER_GUIDE.md) for GUI/CLI usage and [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) for engine internals.

---

## Hardware-Verified Reference Results (V1.21)

| CPU & Configuration | Workload (1080p @ 16 spp, D1) | Scalar | SSE4.2 | AVX2 | AVX-512 | Frame SHA-256 Parity |
| :--- | :--- | :---: | :---: | :---: | :---: | :---: |
| **AMD Ryzen 9 9955HX** (16C/32T, 85W PPT, tuned) | All-Core (16C/32T) | 15,262 | 26,491 | 34,185 | **35,713** *(60s avg: 35,548)* | `SHA-MATCH` |
| **AMD Ryzen 9 9955HX** (16C/32T, 85W PPT, tuned) | Single-Core (1C/2T) / Single-Thread (1C/1T) | — | — | 2,714 / 1,667 | **2,819** / **1,725** | `SHA-MATCH` |
| **AMD Ryzen 9 5900HX** (8C/16T, Zen 3) | All-Core (8C/16T) | 6,000 | 11,000 | **13,744** | *(fallback to AVX2)* | `SHA-MATCH` (matches 9955HX) |

* **Canonical Detail 1 Frame SHA-256 (`1920x1080 @ 16 spp, 6 bounces`):**
  `a650b4f3e7567c4b5336607171f5c79e74494d3d12cbe82a9dd90cbcf0ceac7c`
* **Canonical Detail 2 Frame SHA-256 (`1920x1080 @ 16 spp, 6 bounces`):**
  `6280ab0aee14fbdc8a10a905095e358b5e69ed80a4b9155796e6d37b8b5774ee`
* **Canonical V1.21X Golden Sentinel SHA-256 (`64x36 @ 4 spp, D1, 8 bounces`):**
  `98f23ef980e3ce053a5e9a61207cadc5bf0a25be32dad785c366af9f1c6f59be`

---

## Development Transparency & License

This project was created by **Zeo_Acinuz** with AI-assisted code generation and iteratively validated on physical AMD Ryzen Zen 3 and Zen 5 hardware with full sensor telemetry and bit-exact cross-ISA / cross-generation SHA-256 verification.

Released under the **[MIT License](LICENSE)** — free for anyone to use, study, modify, benchmark, and redistribute without restriction.
