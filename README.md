# Zeo_Acinuz Path Tracer Benchmark (V2.01 Unified 7-Port x86-64, ARM64, Linux, Android & macOS + Legacy V2.0 / V1.21 / V1.21X)

**A free, open-source, zero-dependency C++20 deterministic CPU Monte Carlo path-tracing benchmark for Windows x86-64, Windows ARM64, Mainline Linux x86-64, Mainline Linux ARM64, Android ARM64, and macOS Apple Silicon.**

Zeo_Acinuz Path Tracer Benchmark is built as a transparent, unrestricted CPU rendering benchmark for anyone to run, audit, compile, and share. It compiles into a standalone native binary (portable Windows `.exe`, distro-agnostic Linux static ELF, native Android ARM64 `.apk`, or CLI for Android, Linux, macOS Apple Silicon, and Windows ARM64) with zero external libraries, zero external scene or texture files, and cryptographic SHA-256 verification enforcing **0-byte identical frame output** across all 6 instruction sets (`Scalar`, `SSE4.2`, `AVX2`, `AVX-512`, `NEON`, `VLA SVE`) and CPU architectures.

## Editions Included

| Edition | Folder | Target Use Case | Default Workload |
| :--- | :--- | :--- | :--- |
| **V2.01 (Current — Unified 7-Port Hardened + Linux Static ELF)** | `v2.01/` | Full 7-port cross-architecture engine: Native Linux x86-64 & ARM64 (interactive menu + built-in 10-gate validator + `--static` ELF), Windows x64/ARM64 Win32 GUI + CLI, Android ARM64 APK + CLI, macOS Apple Silicon, Strict-LCD `D1`–`D4` cache ladder, `XTREME-4K`..`32K` + `CLASSIC-1080P`, 6 isolated SIMD backends, `2,048`-thread scaling, and full 23-TU / 16-script hardening | `XTREME-4K`: `3840x2160 @ 512 spp` · `D2` (`582` tris, `128 KB` L2 LCD) · `8` bounces (`~34B` max rays) |
| **V2.0 (Archived Universal x86-64 & ARM64)** | `v2.0/` | Initial V2.0 Universal release (Windows x64, Android ARM64 APK/CLI) — bit-exact canonical SHA-256 parity with V2.01 | `XTREME-4K`: `3840x2160 @ 512 spp` · `D2` (`582` tris, `128 KB` L2 LCD) · `8` bounces |
| **V1.21 (Legacy Standard)** | `standard-v1.21/` | Archived Windows x64 V1.21 standard release | `1920x1080 @ 16 spp` · `D1` (`203,032` tris) · `6` bounces |
| **V1.21X (Legacy Extreme)** | `xtreme-v1.21x/` | Archived Windows x64 V1.21X heavy DRAM/extreme release | `3840x2160 @ 256 spp` · `D4` (`4,481,048` tris) · `8` bounces (`17.0B` max rays) |

## What's New in V2.01

- **Distro-Agnostic Mainline Linux x86-64 & ARM64 Support (`--static` ELF + Interactive Menu):**
  - Zero X11/Wayland/GTK/Qt dependencies. Zero-argument launch opens a menu-driven interactive terminal console (with Official presets, topology/pinning controls, ISA/bucket overrides, live progress bar, zero-scroll Final Result summary box, and a built-in 10-gate C++ validator under Option `5`), while preserving full headless `--cli` automation.
  - Supports portable builds (`-static-libstdc++ -static-libgcc`) and fully static single-file binaries (`--static` via `musl-g++`, `zig c++`, or `g++` with `libc.a`), with `CPU_ALLOC` affinity `>1,024` CPUs, first-touch multi-socket NUMA BVH replication, and `musl`-safe `2 MB` worker stacks.
- **Unified 7-Port Hardening (All 23 `.cpp` TUs & All 16 `.bat`/`.sh` Scripts Audited):**
  - Removed remaining Windows `MAX_PATH` limits, fixed `0 MB L3` topology reporting on ARM64/VM hosts, unified Linux/Android core-tier keys, added OOM / thread-launch / 64-bit BMP overflow guards, hardened Android JNI thread safety (`s.running` TOCTOU fix + cancel/error BMP lockout), and separated `INVALID RUN - TIMER ERROR` from `CANCELLED`.
  - Unified validation harnesses across Windows x64/ARM64, Linux, minimal POSIX VMs/WSL2, Android CLI, and Android APK (`30/30` CLI flag coverage, `21–24` negative CLI rejection checks, automated live Win32 GUI & Android APK UI driving, Guest VM-aware Gate 12 anti-cheat checks, path-with-spaces quoting, and version-agnostic VS / NDK / SDK / JDK auto-discovery).
- **Strict Cross-Ecosystem Cache Ladder (`D1`–`D4`):**
  - **`D1` (`32 KB` L1D floor — `118` tris, `0` textures, `~14.1–15.3 KB`):** Pure ALU/SIMD compute fitting inside a `32 KB` L1D cache with `16x16` auto-bucketing.
  - **`D2` (`128 KB` L2 floor — `582` tris, `2x 32x32` RGB = `6 KB`, `~77.7–81.8 KB`) [Official Preset Anchor]:** Full 21-object gallery fitting inside a `128 KB` L2 cache across desktop, mobile, and L3-less efficiency cores.
  - **`D3` (`4 MB` L3/SLC floor — `21,592` tris, `2x 256x256` RGB = `384 KB`, `~2.95–3.08 MB`):** Shared L3/SLC compute-bound SAH BVH tier.
  - **`D4` (`> 512 MB` DRAM spill — `4,481,048` tris, `2x 4096x4096` RGB = `96 MB`, `~633–662 MB`):** Overflows consumer, workstation, and stacked L3 caches to isolate memory/IMC throughput.
- **6 Isolated Runtime SIMD Backends (0-Byte Cross-Architecture SHA-256 Parity):**
  - **x86-64:** `Scalar`, `SSE4.2` (`CWBVH4`), `AVX2` (`CWBVH8`), and `AVX-512` (512-bit ZMM + 32-YMM EVEX).
  - **ARM64:** `Scalar`, `NEON` (128-bit AdvSIMD + `CWBVH4`), and universal **VLA `SVE`** (vector-length-agnostic `128`/`256`/`512`-bit runtime scaling with `CWBVH4`/`CWBVH8`).
  - Compiled into strictly isolated non-LTO / non-`/GL` SIMD translation units with FP contraction disabled (`#pragma fp_contract(off)` / `-ffp-contract=off -mno-fma`) and zero weak/COMDAT symbol leakage.
- **Official Powers-of-2 Locked Ladder (`D2` — `128 KB` L2) & Zero-Mercy Integrity Guards:**
  - `XTREME-4K` (`3840x2160 @ 512 spp`, 8b — Locked Golden Full SHA), `XTREME-8K` (`7680x4320 @ 1024 spp`, 8b), `XTREME-16K` (`15360x8640 @ 2048 spp`, 8b), `XTREME-32K` (`30720x17280 @ 4096 spp`, 8b), and `CLASSIC-1080P` (`1920x1080 @ 16 spp`, 6b — Locked Golden Full SHA).
  - Dual-clock anti-skew timing (`QueryPerformanceCounter` + `GetTickCount64`/`RDTSC` on Windows; `CLOCK_MONOTONIC`/`RAW` + `RDTSC`/`CNTVCT_EL0` on Linux/ARM64), clean-room RFC 6234 / FIPS 180-4 SHA-256, Golden Sentinel, 64-pixel independent Scalar Spot-Verify, per-tile completion audit, debugger & hypervisor/VM checks, binary self-hashing (`dladdr()` APK self-hash on Android), `2,048`-thread scaling, sustained thermal soaks (`0`–`86,400 s`), Soft-Start/Soft-Stop VRM ramping (`0`–`2,000 ms`), and unified empirical scoring (`base = 500`) + live `MRays/s`.

## Quick Start (Download Pre-Built Binaries)

Open the **Releases** section on the right side of this page (`v2.01`) and choose your platform:

- **Windows 10/11 x86-64:** Download **`ZeoAcinuzPathTracer_V201_Win64.zip`**, extract it, and double-click **`ZeoAcinuzPathTracer_V20.exe`** to open the Win32 GUI (or run with `--cli --help` in Command Prompt).
- **Windows 11 ARM64 (Snapdragon X / WoA):** Download **`ZeoAcinuzPathTracer_V201_WinARM64.zip`**, extract it, and run **`ZeoAcinuzPathTracer_V20_ARM64.exe`**.
- **Linux x86-64 (Distro-Agnostic Static ELF — Ubuntu, Debian, Fedora, Arch, Alpine, SteamOS, WSL2):** Download **`ZeoAcinuzPathTracer_V201_Linux64-v3.zip`**, extract it, run `chmod +x zapt_v20_linux_x64`, and launch `./zapt_v20_linux_x64` for the interactive menu (or `--cli --help`).
- **Android 10–16+ ARM64 (Smartphones & Tablets):** Download **`ZeoAcinuzPathTracer_V20_ARM64.apk`** and sideload it directly on your device (or install via `adb install -r ZeoAcinuzPathTracer_V20_ARM64.apk`).
- **Android ARM64 CLI (ADB Shell):** Download **`zapt_v20_arm64`** directly to run headless CLI sweeps via `/data/local/tmp`.

> **Note on Windows SmartScreen / Android Sideloading / Antivirus:** Because this is a free, unsigned open-source community project, Windows SmartScreen, Android Play Protect, or heuristic AV engines may warn on first launch. Verify every binary's SHA-256 checksum against `SHA256SUMS.txt` on the Releases page (`certutil -hashfile <file> SHA256` / `sha256sum <file>`), or compile directly from the public clean-room source code in `v2.01/`.

## Building From Source (`v2.01/`)

All build scripts live inside the **`v2.01/`** folder and require zero CMake, Gradle, or third-party dependencies:

| Target Platform | Script (inside `v2.01/`) | Toolchain Required |
| :--- | :--- | :--- |
| **Windows x86-64 (GUI + CLI)** | `build.bat --nopause` | Visual Studio 2019/2022/2026 C++ Build Tools (MSVC) |
| **Windows ARM64 (GUI + CLI)** | `build_win_arm64.bat --nopause` | Visual Studio 2019/2022/2026 MSVC ARM64 Build Tools |
| **Android ARM64 `.apk` (GUI)** | `build_android_apk.bat --nopause` | Android NDK + Android SDK Build-Tools + OpenJDK 17+ |
| **Android ARM64 CLI (ADB)** | `build_android_arm64.bat --nopause` | Android NDK |
| **Linux x86-64 (Menu + CLI)** | `./build_linux_x64.sh` (add `--static` for static ELF) | GCC, Clang, or Zig (`-std=c++20`) |
| **Linux ARM64 (NEON + VLA SVE)** | `./build_linux_arm64.sh` (add `--static` for static ELF) | GCC, Clang, or Zig (`-std=c++20`) |
| **macOS Apple Silicon (M1–M5+)** | `./build_macos_arm64.sh` | Apple Clang / Xcode Command Line Tools |

See `v2.01/README.md` for full CLI flags and validation harnesses (`tools\validate_v20.bat`, `tools\validate_android_v20.bat`, `tools\validate_android_apk.bat`, `tools/validate_linux_v20.sh`, `tools/validate_linux_virtualmachine_v20.sh`), and `v2.01/ARCHITECTURE_MAP.md` for module boundaries and scaling internals.

## Hardware-Verified Reference Results (`V2.01`)

All four bare-metal ports below passed 100% of their master validation gates with **0-byte cross-ISA, cross-compiler, and cross-OS SHA-256 parity** (`CLASSIC-1080P`: `5e341cbd...a85191`, `XTREME-4K`: `591f16e3...95616a4a`):

| Platform & Toolchain | Test Hardware & ISA | Validation Gates | `CLASSIC-1080P` (Best ISA) | Official `XTREME-4K` (`33.97B` Rays) |
| :--- | :--- | :--- | :--- | :--- |
| **Linux x86-64 Static** (GCC, `120W` 5s / `90W` long PPT) | AMD Ryzen 9 9955HX (`16C/32T`, AVX-512) | `12/12` Master + `10/10` Built-In | `41,756 pts` (`83.51 MRays/s`, `2.41x`) | **`39,405 pts`** · `71.000 MRays/s` · `59.81 s` |
| **Windows 11 x86-64** (MSVC `/MT /LTCG`) | AMD Ryzen 9 9955HX (`16C/32T`, AVX-512) | `12/12` Master + `10/10` Built-In + `10/10` Win32 GUI | `37,081 pts` (`74.16 MRays/s`, `2.29x`) | **`34,846 pts`** CLI (`67.64 s`) / **`34,783 pts`** GUI |
| **Android ARM64 CLI** (NDK Clang) | Galaxy S22 / QTI SM8450 (`8C/8T` 3-tier, NEON) | `12/12` Master + `10/10` Built-In (`D1..D4`) | `2,121 pts` (`4.24 MRays/s`, `1.23x`) | **`1,957 pts`** · `3.526 MRays/s` · `1,204.38 s` |
| **Android ARM64 APK+GUI** (Pure SDK + JNI) | Galaxy S22 / QTI SM8450 (`8C/8T` 3-tier, NEON) | `10/10` APK+GUI (`47.78 s`, `0` logcat errors) | `2,063 pts` (`4.13 MRays/s`, `8.04 s`) | Verified via CLI + Gate 10 `1080p` Canonical Lock |

- **VM & Cross-Architecture Verification (`0`-Byte SHA-256 Parity & Anti-Cheat Guard Confirmed):**
  - **Windows 11 ARM64 (MSVC ARM64 `/MT /LTCG`, QEMU `virt-11.1` `8C/8T`):** `10/10` Built-In CLI (`D1..D4`), `21/21` Negative CLI, `1080p..32K` (`1,518.8 MB` FB) + odd `1921x1081`, `Win32 QPC + CNTVCT_EL0 (62.500 MHz)`, `GUEST VM (QEMU)` guard, and Win32 GUI Gates `1–9` PASS (use `--gui-selftest-quick` under slow emulation).
  - **High-Core Linux VM Scaling (WSL2 `2032C/2048T` & Cloud-Hypervisor KVM `2032C/2032T`):** Verified `pinned 2032/2032` (`CPU_ALLOC` `>1024`-CPU path), `10/10` Built-In Validator, `GUEST VM` guard (`Microsoft Hv` / `KVMKVMKVM`), and full `2,048`-thread `XTREME-4K` canonical render (`591f16e3...`, `65.91 s`, `64.43 MRays/s`).
  - *(Universal VLA `SVE` `128`/`256`/`512`-bit paths are verified bit-exact against `Scalar` and `NEON` across Golden Sentinel, `D1`–`D3`, and odd non-tile-aligned resolutions. Native Linux ARM64 and macOS Apple Silicon bare-metal community reports are welcome.)*

### V2.0 / V2.01 Canonical Reference Hashes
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

- **Clean-Room Source (MIT License):** All source files in `v2.01/src/` and `v2.01/android/` are original, clean-room C++20, pure Android SDK Java, and XML implementations with zero external or third-party library dependencies.
- **PCG32 (XSH-RR) PRNG:** Per-pixel and per-sample random number generation implements the published PCG32 algorithm designed by Melissa E. O'Neill (reference implementation licensed under Apache-2.0; implemented clean-room here).
- **SHA-256 (`v2.01/src/contracts/sha256.h`):** Clean-room implementation of the public FIPS 180-4 / RFC 6234 specification.
- **Filmic Tone Mapping:** The rational filmic curve fit (`2.51, 0.03, 2.43, 0.59, 0.14`) follows Krzysztof Narkowicz's public-domain (CC0) analytical approximation.
- **Geometry Integrity Hash (`kExpectedGeomHash`):** Uses 64-bit FNV-1a by Glenn Fowler, Landon Curt Noll, and Kiem-Phong Vo (Public Domain).
- **Seeding, Spatial & Procedural Texture Hashing:** Uses SplitMix64 mixing constants by Sebastiano Vigna (Public Domain / CC0), spatial-hash primes (`73856093`, `19349663`) from Teschner et al. (2003), and 32-bit mixing primes (`374761393`, `668265263`, `1274126177`) derived from Yann Collet's xxHash32 constants in procedural value-noise generation.
- **Core Path-Tracing & BVH Math:** Implements standard textbook graphics algorithms and published research concepts clean-room: Möller-Trumbore ray-triangle intersection, Christophe Schlick's Fresnel approximation, Walter et al. GGX microfacet distribution, Surface Area Heuristic (SAH) BVH construction, and quantized Compressed Wide BVH (`CWBVH4`/`CWBVH8`) layouts inspired by Henri Ylitie, Tero Karras, and Samuli Laine (HPG 2017, *"Efficient Incoherent Ray Traversal on GPUs Through Compressed Wide BVHs"*).
- **Hardware Intrinsics & Standard Platform Toolchains:** ARM64 SIMD kernels (`isa_neon.cpp`, `isa_sve.cpp`) use standard public Arm C Language Extensions (ACLE) intrinsics (`<arm_neon.h>`, `<arm64_neon.h>`, `<arm_sve.h>`). Compiled binaries link only against standard platform runtimes (Microsoft Visual C++ CRT `/MT` on Windows, LLVM `libc++` under Apache-2.0 with LLVM Exception on Android/macOS, and GCC `libstdc++`/`libgcc` under GPLv3 + GCC Runtime Library Exception v3.1 on Linux). Prebuilt `--static` Linux binaries linked against GNU `glibc` (`libc.a`, LGPL-2.1) are accompanied by full corresponding source code and build scripts in `v2.01/` per LGPL-2.1 §6 (building with `musl-g++` or `zig c++` produces an MIT-only static binary). External vendor toolchains (`adb`, Android NDK, Android SDK Build-Tools, OpenJDK, MSVC) are not redistributed in this repository.

Released under the **MIT License** — free for anyone to use, study, modify, benchmark, and redistribute without restriction.
