# Zeo_Acinuz Path Tracer Benchmark V2.0 (x86-64 & ARM64)

**A free, open-source, zero-dependency C++20 deterministic CPU Monte Carlo path-tracing benchmark engineered for the DDR5/LPDDR5 era across Windows x86-64, Windows ARM64, Android ARM64, Linux ARM64, and macOS Apple Silicon — scaling from mobile big.LITTLE SoCs and heterogeneous hybrid (`P`/`E`/`LP-E`) desktops up to `2,048`-thread servers.**

V2.0 delivers **0-byte SHA-256 cross-architecture parity** across all 6 isolated ISA backends (`Scalar`, `SSE4.2`, `AVX2`, `AVX-512` on x86-64; `Scalar`, `NEON`, and Vector-Length-Agnostic `SVE` on ARM64), across all 6 bucket sizes (`8x8` through `256x256`), across `--ramp-ms` modes (`0..2000 ms`), and across every cache tier (`D1` L1D through `D4` DRAM).

---

## Supported Platforms & Build Matrix

| Target Platform | Build Script | Compiler | Runtime ISA Dispatch | Interface |
| :--- | :--- | :--- | :--- | :--- |
| **Windows x86-64** | `build.bat` | MSVC x64 | `Scalar` → `SSE4.2` → `AVX2` → `AVX-512` | Win32 GUI + CLI |
| **Windows ARM64 (Snapdragon X / WoA)** | `build_win_arm64.bat` | MSVC ARM64 | `Scalar` → `NEON` | Win32 GUI + CLI |
| **Android ARM64 CLI (API 29+ / Android 10–16+)** | `build_android_arm64.bat` | Android NDK r30 LTS (`clang++.exe`) | `Scalar` → `NEON` → `VLA SVE` (`HWCAP_SVE`) | CLI (ADB / Shell) |
| **Android ARM64 APK (API 29–35+ / 16 KB Aligned)** | `build_android_apk.bat` | NDK r30 LTS + JDK 17 + Build-Tools 35 | `Scalar` → `NEON` → `VLA SVE` (`HWCAP_SVE`) | Native Android UI (JNI) |
| **Linux ARM64 (Graviton, Grace, Ampere, SBCs)** | `build_linux_arm64.sh` | GCC / Clang `aarch64` | `Scalar` → `NEON` → `VLA SVE` (`HWCAP_SVE`) | CLI |
| **macOS Apple Silicon (M1–M5+)** | `build_macos_arm64.sh` | Apple Clang (`-arch arm64`) | `Scalar` → `NEON` | CLI |

> **Platform Scope Note:** This package includes full SIMD builds for Windows x86-64 and all four ARM64 operating systems above. Linux x86-64 is not currently packaged with a dedicated SIMD build script (core/scalar POSIX compiles cleanly, while x86-64 SIMD TUs currently target MSVC on Windows).

---

## Key Architectural Features

* **Strict Cross-Ecosystem DDR5/LPDDR5 Lowest-Common-Denominator (LCD) Cache Ladder (`src/core/scene_generator.cpp`):**
  * **`D1` (`32 KB` L1D/L0D floor — `118` tris, `0` textures, `~14.1–15.3 KB` total):** Streamlined faceted gallery exercising all 4 BSDF classes (`Matte`, `MetalGGX`, `Glass`, `Emissive`) with `16x16` auto-bucketing (`768 B` local RGB) so pure ALU/SIMD compute fits strictly inside a `32 KB` L1D/L0D cache across desktop, mobile, and efficiency cores.
  * **`D2` (`128 KB` L2 floor — `582` tris, `2x 32x32` RGB = `6 KB`, `~77.7–81.8 KB` total) [Official Preset Anchor]:** Full 21-object gallery sized to fit strictly inside the smallest `128 KB` DDR5/LPDDR5 L2 cache tier, including L3-less low-power efficiency cores, mainstream desktop/mobile cores, and wide non-SMT cores.
  * **`D3` (`4 MB` L3/SLC floor — `21,592` tris, `2x 256x256` RGB = `384 KB`, `~2.95–3.08 MB` total):** Deep 21-object SAH BVH fitting inside `4 MB+` shared L3 and system-level caches across entry-level, mobile, and desktop CPUs.
  * **`D4` (`> 512 MB` DRAM spill — `4,481,048` tris, `2x 4096x4096` RGB = `96 MB`, `~633–662 MB` total):** Canonical heavy geometry (`0xb932df290b7fac02`) designed to overflow consumer, mobile, workstation, and high-capacity stacked L3 (`96–192 MB`) caches to isolate DDR5/IMC throughput.
* **Isolated Non-LTO SIMD Backends (`src/isa/`):**
  * **x86-64 (`isa_sse42.cpp`, `isa_avx2.cpp`, `isa_avx512.cpp`):** Single-site pointer-swap 2-way continuous-refill secondary traversal (`1.66 KB` state), branchless `1L/1L` prefetching, `CWBVH4`/`CWBVH8`, and vectorized 4/8/16-wide BSDFs with strict `#pragma fp_contract(off)` and zero COMDAT leakage.
  * **ARM64 NEON (`isa_neon.cpp`):** Universal baseline ARMv8-A/v9-A (`-march=armv8-a`) 128-bit AdvSIMD with `CWBVH4`, 2-way continuous-refill pool, 4-wide bit-exact BSDF, NaN-safe slab min/max, and exact `FDIV`/`FSQRT` (zero FMA, zero reciprocal estimates).
  * **ARM64 VLA SVE (`isa_sve.cpp`):** Isolated `+sve` Vector-Length-Agnostic TU gated at runtime via `getauxval(AT_HWCAP)` (`HWCAP_SVE`). Runs `CWBVH4` + 4-wide BSDF on 128-bit SVE/SVE2 CPUs (`svcntw() == 4`) and automatically scales to `CWBVH8` + 8-wide BSDF on 256-bit/512-bit+ SVE CPUs (`svcntw() >= 8`), using base `+sve` instructions only (zero SVE2-only opcodes, zero FMA).
  * **Reference Scalar (`isa_scalar.cpp`):** Optimized HotBVH2 baseline with stack-top `tmin` pruning, conservative pre-division culling, lazy UV interpolation, and exact final-bounce emissive short-circuiting.
* **Self-Contained Integrity Guard (`src/contracts/sha256.h`, `src/guard/`):**
  * Clean-room RFC 6234 / FIPS 180-4 SHA-256 with zero OS crypto dependencies (replaces `bcrypt.lib` on Windows and runs identically on Android, Linux, and macOS).
  * Pre-run Golden Sentinel (`64x36 @ 4 spp, D2, 8b`), post-run 64-pixel independent Scalar Spot-Verify, full tile completion audit, live debugger detection (Win32, Linux/Android `TracerPid`, macOS `P_TRACED`), self-executable SHA-256, and cross-clock anti-skew validation (`QPC`/`Tick64`/`TSC` on Windows; `CLOCK_MONOTONIC`/`RAW`/`CNTVCT_EL0` on ARM64).
* **Universal Topology Discovery & Up to `2,048`-Thread Scaling (`src/core/cpu_topology.cpp`, `src/core/thread_scheduler.cpp`):**
  * Automatically ranks heterogeneous hybrid clusters across Windows (`GetLogicalProcessorInformationEx` + `GetSystemCpuSetInformation` up to 32 Processor Groups / `2,048T`), Android (`ro.soc.model` + `ro.product.model` + sysfs `cpuinfo_max_freq` / `midr_el1`), Linux sysfs, and macOS Apple Silicon (`sysctlbyname` `hw.perflevel0/1` + `hw.memsize`).
  * Adaptive lock-free batched tile claiming (`fetch_add(4)` at `64T..511T`, `fetch_add(8)` at `512T..2,048T` across the bulk 75%, dropping to `1`-by-`1` for tail balance) and scalable `8/16/32`-wave VRM Soft-Start / Soft-Bridge / Soft-Stop ramping (`--ramp-ms 0..2000`).
* **Unified Empirical Scoring (`base = 500`) & Precision Telemetry (`src/core/bench_config.cpp`, `src/core/io_export.cpp`, `src/ui/`):**
  * Calibrated `compute_score_pts()` (`base = 500.0`, empirical `D1..D4` multipliers `0.5508x / 1.0000x / 1.3856x / 2.6435x`, `8b = 1.1100x`, `10b = 1.1841x`) aligns `CLASSIC-1080P`, `XTREME-4K..32K`, and `D1..D4` onto one unified compute-equivalent scale while reporting raw `MRays/s` and cache residency (`L1D`, `L2`, `L3`, `DRAM`) in GUI, CLI, and JSON outputs.

---

## Official Locked Preset Ladder (`D2` — `128 KB` L2 LCD)

* **`XTREME-4K` (Default):** `3840x2160 @ 512 spp` | D2 (`582` tris, `128 KB` L2) | 8 bounces (`~34B` max rays, Locked Golden Full SHA `591f16e3...`)
* **`XTREME-8K`:** `7680x4320 @ 1024 spp` | D2 (`582` tris, `128 KB` L2) | 8 bounces (`~272B` max rays)
* **`XTREME-16K`:** `15360x8640 @ 2048 spp` | D2 (`582` tris, `128 KB` L2) | 8 bounces (`~2.17T` max rays)
* **`XTREME-32K`:** `30720x17280 @ 4096 spp` | D2 (`582` tris, `128 KB` L2) | 8 bounces (`~17.4T` max rays)
* **`CLASSIC-1080P`:** `1920x1080 @ 16 spp` | D2 (`582` tris, `128 KB` L2) | 6 bounces (Locked Golden Full SHA `5e341cbd...`)

---

## Building From Source

### 1. Windows x86-64 (CMD)
Requires Visual Studio 2022/2026 C++ Build Tools (*Desktop development with C++*):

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

Output: `build\ZeoAcinuzPathTracer_V20.exe` (statically linked `/MT`, imports only `KERNEL32`, `USER32`, `GDI32`, `COMDLG32`).

### 2. Windows ARM64 (CMD)
Requires Visual Studio C++ ARM64 build tools (`MSVC ARM64`):

```cmd
build_win_arm64.bat
```

Output: `build_win_arm64\ZeoAcinuzPathTracer_V20_ARM64.exe` (native Win32 GUI + CLI, Scalar + NEON, imports only `KERNEL32`, `USER32`, `GDI32`, `COMDLG32`, `ADVAPI32`).

### 3. Android ARM64 (Windows CMD Cross-Build + ADB, Zero Phone Apps Required)
Requires **Android NDK r30 LTS** (default path `C:\Android\ndk-r30`, override via `NDK_ROOT`) and **Android SDK Platform-Tools (`adb.exe`)**:

```cmd
:: Compile universal API 29+ (Android 10..16+) static-libstdc++ binary (Scalar + NEON + VLA SVE)
build_android_arm64.bat

:: Push to connected USB or Wireless ADB device and run CLASSIC-1080P ISA parity check
run_android_adb.bat
```

Output: `build_arm64\zapt_v20_arm64`.

### 3b. Android ARM64 Native `.apk` (Pure-CMD, Zero Android Studio / Zero Gradle)
Requires **Android NDK r30 LTS** (`C:\Android\ndk-r30`), **JDK 17+** (`C:\Android\jdk-17`), and **SDK Build-Tools 35.0.0 + Platform 35** (`C:\Android\build-tools\35.0.0` and `C:\Android\platforms\android-35\android.jar`, or under `C:\Android\sdk\`):

```cmd
:: Build 16 KB page-aligned, v1/v2/v3 self-signed universal ARM64 APK (Scalar + NEON + VLA SVE)
build_android_apk.bat

:: Install over USB or Wireless ADB and launch the benchmark UI
install_android_apk.bat
```

Output: `build_apk\ZeoAcinuzPathTracer_V20_ARM64.apk` (packages uncompressed `lib/arm64-v8a/libzapt_v20.so` with `-Wl,-z,max-page-size=16384` and `zipalign -P 16`; `Engine SHA` hashes the installed `.apk` via `dladdr()`). Local self-signing generates `zapt_local.keystore` automatically on first run (ignored by `.gitignore`).

### 4. Linux ARM64 (Bash)
```bash
chmod +x build_linux_arm64.sh
./build_linux_arm64.sh
./build_linux_arm64/zapt_v20_linux_arm64 --cli --preset classic --verify-isa
```

### 5. macOS Apple Silicon (Bash / Zsh)
Requires Xcode Command Line Tools (`xcode-select --install`):
```bash
chmod +x build_macos_arm64.sh
./build_macos_arm64.sh
./build_macos_arm64/zapt_v20_macos_arm64 --cli --preset classic --verify-isa
```

---

## Validation, SMT Scaling & Telemetry Harnesses

### Windows x86-64 (`tools\`)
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

### Android ARM64 (`tools\validate_android_v20.bat`)
```cmd
:: Full 7-gate Android ADB validation (CLASSIC-1080P ISA parity, ramp & 10s thermal soak, buckets 8..256, D1..D3, bounces 1/6/8/10, hybrid core pinning, JSON & negative CLI)
tools\validate_android_v20.bat

:: Include optional D4 DRAM spill gate on 8 GB+ RAM Android devices
tools\validate_android_v20.bat --heavy
```

Full Android CLI validation logs are written to `tools\v20_android_validation_log.txt`.

### Android ARM64 APK + GUI (`tools\validate_android_apk.bat`)
```cmd
:: Full 10-gate on-device APK + GUI + SHA-256 validation (installs APK, drives real UI via --es autotest full, verifies 0 logcat crashes & dladdr() Engine SHA == local APK SHA-256)
tools\validate_android_apk.bat

:: Fast smoke suite (~30s) or full + D4 DRAM spill (--heavy)
tools\validate_android_apk.bat --quick
tools\validate_android_apk.bat --heavy
```

Full APK validation logs are written to `tools\v20_apk_validation_log.txt`.

---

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

---

## Hardware & Thermal Notice

Sustained benchmark loops (`--duration`) and high-sample presets (`XTREME-4K`–`XTREME-32K`) drive desktop, laptop, and mobile CPUs/SoCs and VRMs at continuous full load. Ensure adequate cooling and power delivery before running extended thermal soaks, particularly on compact laptops or smartphones. Provided "AS IS" under the MIT License without warranty.

---

## Acknowledgments, Clean-Room & Runtime Licensing

* **Clean-Room Source (MIT License):** All source files in `src/` and `android/` are original, clean-room C++20, pure Android SDK Java, and XML implementations with zero external or third-party library dependencies.
* **PCG32 (XSH-RR) PRNG:** Per-pixel and per-sample random number generation implements the published PCG32 algorithm designed by Melissa E. O'Neill (reference library licensed under Apache-2.0; implemented clean-room here).
* **SHA-256 (`src/contracts/sha256.h`):** Clean-room implementation of the public FIPS 180-4 / RFC 6234 specification.
* **Filmic Tone Mapping:** The rational filmic curve fit (`2.51, 0.03, 2.43, 0.59, 0.14`) follows Krzysztof Narkowicz's public-domain (CC0) analytical approximation.
* **Geometry Integrity Hash (`kExpectedGeomHash`):** Uses 64-bit FNV-1a by Glenn Fowler, Landon Curt Noll, and Kiem-Phong Vo (Public Domain).
* **Seeding, Spatial & Procedural Texture Hashing:** Uses SplitMix64 mixing constants by Sebastiano Vigna (Public Domain / CC0), spatial-hash primes (`73856093`, `19349663`) from Teschner et al. (2003), and 32-bit mixing primes (`374761393`, `668265263`, `1274126177`) derived from Yann Collet's xxHash32 constants in procedural value-noise generation.
* **Core Path-Tracing & BVH Math:** Implements standard textbook graphics algorithms and published research concepts clean-room: Möller-Trumbore ray-triangle intersection, Christophe Schlick's Fresnel approximation, Walter et al. GGX microfacet distribution, Surface Area Heuristic (SAH) BVH construction, and quantized Compressed Wide BVH (`CWBVH4`/`CWBVH8`) layouts inspired by Henri Ylitie, Tero Karras, and Samuli Laine (HPG 2017, *"Efficient Incoherent Ray Traversal on GPUs Through Compressed Wide BVHs"*).
* **Hardware Intrinsics & Standard Platform Toolchains:** ARM64 SIMD kernels (`isa_neon.cpp`, `isa_sve.cpp`) use standard public Arm C Language Extensions (ACLE) intrinsics (`<arm_neon.h>`, `<arm64_neon.h>`, `<arm_sve.h>`). Compiled binaries link only against standard platform runtimes (Microsoft Visual C++ CRT on Windows, LLVM `libc++` under Apache-2.0 with LLVM Exception on Android/macOS, and GCC `libstdc++` under GPLv3 with GCC Runtime Library Exception on Linux). External vendor toolchains (`adb`, Android NDK, Android SDK Build-Tools, OpenJDK, MSVC) are not redistributed in this repository.

Released under the **MIT License**. See `ARCHITECTURE_MAP.md` for module ownership, dependency boundaries, and scaling rules.
