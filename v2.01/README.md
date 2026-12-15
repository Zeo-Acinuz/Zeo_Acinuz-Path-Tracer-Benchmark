# Zeo_Acinuz Path Tracer Benchmark V2.01 (x86-64 & ARM64)

**A free, open-source, zero-dependency C++20 deterministic CPU Monte Carlo path-tracing benchmark engineered for the DDR5/LPDDR5 era across Windows x86-64, Windows ARM64, Mainline Linux x86-64, Mainline Linux ARM64, Android ARM64, and macOS Apple Silicon — scaling from mobile big.LITTLE SoCs and heterogeneous hybrid (`P`/`E`/`LP-E`) desktops up to `2,048`-thread servers.**

V2.01 delivers **0-byte SHA-256 cross-architecture parity** across all 6 isolated ISA backends (`Scalar`, `SSE4.2`, `AVX2`, `AVX-512` on x86-64; `Scalar`, `NEON`, and Vector-Length-Agnostic `SVE` on ARM64), across all 6 bucket sizes (`8x8` through `256x256`), across `--ramp-ms` modes (`0..2000 ms`), and across every cache tier (`D1` L1D through `D4` DRAM).

---

## Supported Platforms & Build Matrix

| Target Platform | Build Script | Compiler | Runtime ISA Dispatch | Interface |
| :--- | :--- | :--- | :--- | :--- |
| **Windows x86-64** | `build.bat` | MSVC x64 | `Scalar` → `SSE4.2` → `AVX2` → `AVX-512` | Win32 GUI + CLI |
| **Windows ARM64 (Snapdragon X / WoA)** | `build_win_arm64.bat` | MSVC ARM64 | `Scalar` → `NEON` | Win32 GUI + CLI |
| **Android ARM64 CLI (API 29+ / Android 10–16+)** | `build_android_arm64.bat` | Android NDK r30 LTS (`clang++.exe`) | `Scalar` → `NEON` → `VLA SVE` (`HWCAP_SVE`) | CLI (ADB / Shell) |
| **Android ARM64 APK (API 29–35+ / 16 KB Aligned)** | `build_android_apk.bat` | NDK r30 LTS + JDK 17+ + SDK Build-Tools | `Scalar` → `NEON` → `VLA SVE` (`HWCAP_SVE`) | Native Android UI (JNI) |
| **Linux x86-64 (Ubuntu/Lubuntu, Debian, Fedora, Arch, Alpine, SteamOS, WSL2)** | `build_linux_x64.sh` | GCC / Clang / Zig (`musl`) | `Scalar` → `SSE4.2` → `AVX2` → `AVX-512` | Interactive Menu + CLI |
| **Linux ARM64 (Graviton, Grace, Ampere, Raspberry Pi 5, SBCs)** | `build_linux_arm64.sh` | GCC / Clang / Zig (`musl`) | `Scalar` → `NEON` → `VLA SVE` (`HWCAP_SVE`) | Interactive Menu + CLI |
| **macOS Apple Silicon (M1–M5+)** | `build_macos_arm64.sh` | Apple Clang (`-arch arm64`) | `Scalar` → `NEON` | Interactive Menu + CLI |

> **Distro-Agnostic Linux Note:** Both Linux x86-64 and Linux ARM64 are CLI-only (zero X11/Wayland/GTK/Qt dependencies) and launch a **menu-driven interactive terminal console** (with live progress bar, sticky submenus, zero-scroll Final Result summary box, and a built-in 10-gate C++ validator under Option `5`) when run with zero arguments (or `--menu`), while preserving full headless `--cli` automation. Default builds link `-static-libstdc++ -static-libgcc`; passing `--static` produces a zero-dependency fully static binary (via `musl-g++`, `zig c++`, or `g++` with `libc.a`) with explicit `2 MB` worker stacks.

---

## Key Architectural Features

* **Strict Cross-Ecosystem DDR5/LPDDR5 Lowest-Common-Denominator (LCD) Cache Ladder (`src/core/scene_generator.cpp`):**
  * **`D1` (`32 KB` L1D/L0D floor — `118` tris, `0` textures, `~14.1–15.3 KB` total):** Streamlined faceted gallery exercising all 4 BSDF classes (`Matte`, `MetalGGX`, `Glass`, `Emissive`) with `16x16` auto-bucketing (`768 B` local RGB) so pure ALU/SIMD compute fits strictly inside a `32 KB` L1D/L0D cache across desktop, mobile, and efficiency cores.
  * **`D2` (`128 KB` L2 floor — `582` tris, `2x 32x32` RGB = `6 KB`, `~77.7–81.8 KB` total) [Official Preset Anchor]:** Full 21-object gallery sized to fit strictly inside the smallest `128 KB` DDR5/LPDDR5 L2 cache tier, including L3-less low-power efficiency cores, mainstream desktop/mobile cores, and wide non-SMT cores.
  * **`D3` (`4 MB` L3/SLC floor — `21,592` tris, `2x 256x256` RGB = `384 KB`, `~2.95–3.08 MB` total):** Deep 21-object SAH BVH fitting inside `4 MB+` shared L3 and system-level caches across entry-level, mobile, and desktop CPUs.
  * **`D4` (`> 512 MB` DRAM spill — `4,481,048` tris, `2x 4096x4096` RGB = `96 MB`, `~633–662 MB` total):** Canonical heavy geometry (`0xb932df290b7fac02`) designed to overflow consumer, mobile, workstation, and high-capacity stacked L3 (`96–192 MB`) caches to isolate DDR5/IMC throughput.
* **Isolated Non-LTO SIMD Backends (`src/isa/`):**
  * **x86-64 (`isa_sse42.cpp`, `isa_avx2.cpp`, `isa_avx512.cpp`):** Isolated MSVC, GCC, and Clang translation units with single-site pointer-swap 2-way continuous-refill secondary traversal (`1.66 KB` state), branchless `1L/1L` prefetching, `CWBVH4`/`CWBVH8`, and vectorized 4/8/16-wide BSDFs with strict FP contraction disabled (`#pragma fp_contract(off)` / `#pragma STDC FP_CONTRACT OFF` / `-ffp-contract=off -mno-fma`) and zero COMDAT leakage.
  * **ARM64 NEON (`isa_neon.cpp`):** Universal baseline ARMv8-A/v9-A (`-march=armv8-a`) 128-bit AdvSIMD with `CWBVH4`, 2-way continuous-refill pool, 4-wide bit-exact BSDF, NaN-safe slab min/max, and exact `FDIV`/`FSQRT` (zero FMA, zero reciprocal estimates).
  * **ARM64 VLA SVE (`isa_sve.cpp`):** Isolated `+sve` Vector-Length-Agnostic TU gated at runtime via `getauxval(AT_HWCAP)` (`HWCAP_SVE`). Runs `CWBVH4` + 4-wide BSDF on 128-bit SVE/SVE2 CPUs (`svcntw() == 4`) and automatically scales to `CWBVH8` + 8-wide BSDF on 256-bit/512-bit+ SVE CPUs (`svcntw() >= 8`), using base `+sve` instructions only (zero SVE2-only opcodes, zero FMA).
  * **Reference Scalar (`isa_scalar.cpp`):** Optimized HotBVH2 baseline with stack-top `tmin` pruning, conservative pre-division culling, lazy UV interpolation, and exact final-bounce emissive short-circuiting.
* **Self-Contained Integrity Guard (`src/contracts/sha256.h`, `src/guard/`):**
  * Clean-room RFC 6234 / FIPS 180-4 SHA-256 with zero OS crypto dependencies (replaces `bcrypt.lib` on Windows and runs identically on Android, Linux, and macOS).
  * Pre-run Golden Sentinel (`64x36 @ 4 spp, D2, 8b`), post-run 64-pixel independent Scalar Spot-Verify, full tile completion audit, live debugger detection (Win32, Linux/Android `TracerPid`, macOS `P_TRACED`), hypervisor/bare-metal & Invariant-TSC detection (CPUID leaf `0x40000000`/`0x80000007`, Linux DMI/device-tree fallback, Windows ARM64 BIOS registry check, macOS `kern.hv_vmm_present`/Rosetta 2 check, and Android emulator detection via `__system_property_get`), self-executable SHA-256, and cross-clock anti-skew validation (`QPC`/`Tick64`/`TSC` on Windows; `CLOCK_MONOTONIC`/`RAW`/`RDTSC` or `CNTVCT_EL0` on Linux/ARM64).
* **Universal Topology Discovery & Up to `2,048`-Thread Scaling (`src/core/cpu_topology.cpp`, `src/core/thread_scheduler.cpp`):**
  * Automatically ranks heterogeneous hybrid clusters and SMT sibling topologies across Windows (`GetLogicalProcessorInformationEx` + `GetSystemCpuSetInformation` up to 32 Processor Groups / `2,048T` + `VirtualAllocExNuma` BVH replicas), Linux (`<cpuid.h>` + `xgetbv(0)`, `sysfs` `core_cpus_list`/`thread_siblings_list` SMT grouping, per-CPU NUMA `node*`, zero-dependency `mmap` first-touch multi-socket NUMA BVH replication, deduplicated L3 slices, `CPU_ALLOC` affinity `>1024` CPUs, and `musl`-safe `2 MB` POSIX worker stacks), Android (`ro.soc.model` + `ro.product.model` + `cpuinfo_max_freq` / `midr_el1`), and macOS Apple Silicon (`sysctlbyname` `hw.perflevel0/1`, Mach `host_statistics64(HOST_VM_INFO64)` available RAM, and `QOS_CLASS_USER_INITIATED` thread steering).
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
Requires Visual Studio 2019/2022/2026 C++ Build Tools (*Desktop development with C++*; auto-detected via `vswhere`, `VSINSTALLDIR`, standard/Preview/Insiders paths, and `vcvarsall.bat` fallback):

```cmd
:: Full clean build of all 4 static libraries + standalone executable (/MT /LTCG)
build.bat --nopause        :: add --werror for /WX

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
Requires Visual Studio 2019/2022/2026 C++ ARM64 build tools (`MSVC ARM64`; auto-detected across side-by-side toolsets via `-vcvars_ver` and `vcvarsall.bat` fallback):

```cmd
build_win_arm64.bat --nopause   :: /MT /LTCG on non-SIMD; supports --werror and clean
```

Output: `build_win_arm64\ZeoAcinuzPathTracer_V20_ARM64.exe` (native Win32 GUI + CLI, Scalar + NEON, imports only `KERNEL32`, `USER32`, `GDI32`, `COMDLG32`, `ADVAPI32`).

### 3. Android ARM64 (Windows CMD Cross-Build + ADB, Zero Phone Apps Required)
Requires **Android NDK** (tested with r30 LTS) and **Android SDK Platform-Tools (`adb.exe`)**. Both are auto-detected across `NDK_ROOT`, `ANDROID_NDK_*`, `ANDROID_SDK_ROOT`, `ANDROID_HOME`, `%LOCALAPPDATA%\Android\Sdk`, `C:\Android`, and `PATH`:

```cmd
:: Compile universal API 29+ (Android 10..16+, 16 KB page-aligned) static-libstdc++ binary (Scalar + NEON + VLA SVE)
build_android_arm64.bat --nopause   :: supports --werror, clean, and all

:: Push to connected USB or Wireless ADB device and run CLASSIC-1080P ISA parity check
run_android_adb.bat                 :: supports --serial <id> (or ADB_SERIAL) and --nopause
```

Output: `build_arm64\zapt_v20_arm64`.

### 3b. Android ARM64 Native `.apk` (Pure-CMD, Zero Android Studio / Zero Gradle)
Requires **Android NDK**, **JDK 17+**, and **Android SDK Build-Tools + Platform (API 29+)** — auto-detected across `NDK_ROOT`/`ANDROID_NDK_*`, `ANDROID_SDK_ROOT`/`ANDROID_HOME`/`%LOCALAPPDATA%\Android\Sdk`/`C:\Android` (latest complete Build-Tools and `android-35` or highest installed API 29+ platform), and `JAVA_HOME`/`C:\Android\jdk*`/`Program Files` JDKs/Android Studio JBR/`PATH`:

```cmd
:: Build 16 KB page-aligned, v2/v3 self-signed universal ARM64 APK (Scalar + NEON + VLA SVE)
build_android_apk.bat --nopause     :: supports --werror, clean, and all

:: Install over USB or Wireless ADB and launch the benchmark UI
install_android_apk.bat             :: supports --serial <id> (or ADB_SERIAL) and --nopause
```

Output: `build_apk\ZeoAcinuzPathTracer_V20_ARM64.apk` (packages uncompressed `lib/arm64-v8a/libzapt_v20.so` with `-Wl,-z,max-page-size=16384` and `zipalign -P 16`; `Engine SHA` hashes the installed `.apk` via `dladdr()`). Local self-signing generates `zapt_local.keystore` automatically on first run (ignored by `.gitignore`).

### 4. Mainline Linux x86-64 (Bash — Ubuntu/Lubuntu, Debian, Fedora, Arch, Alpine, SteamOS, WSL2)
```bash
chmod +x build_linux_x64.sh tools/validate_linux_v20.sh

# Portable glibc build (-static-libstdc++ -static-libgcc, runtime Scalar/SSE4.2/AVX2/AVX-512)
./build_linux_x64.sh

# Optional: zero-dependency fully static single binary (auto-uses musl-g++, zig, or g++ with libc.a)
./build_linux_x64.sh --static

# Launch interactive terminal menu (zero arguments; includes Built-In 10-Gate Validator)
./build_linux_x64/zapt_v20_linux_x64

# Or run the built-in 10-gate validator headlessly (saves 1-screen v20_validation_summary.txt)
./build_linux_x64/zapt_v20_linux_x64 --self-test-quick

# Or run headless CLI cross-ISA 0-byte SHA-256 parity gate directly
./build_linux_x64/zapt_v20_linux_x64 --cli --preset classic --verify-isa
```

### 5. Mainline Linux ARM64 (POSIX `sh` — Graviton, Grace, Ampere, Raspberry Pi 5, Alpine, SBCs, & Cross-Build)
```sh
chmod +x build_linux_arm64.sh tools/validate_linux_v20.sh tools/validate_linux_virtualmachine_v20.sh

# Portable glibc build (-static-libstdc++ -static-libgcc, runtime Scalar/NEON/VLA SVE)
./build_linux_arm64.sh

# Optional: zero-dependency fully static single binary (auto-uses musl-g++, zig, or g++ with libc.a)
./build_linux_arm64.sh --static

# Launch interactive benchmark menu (includes Built-In 10-Gate Validator)
./build_linux_arm64/zapt_v20_linux_arm64

# Or run built-in 10-gate validator / headless parity gate
./build_linux_arm64/zapt_v20_linux_arm64 --self-test-quick
./build_linux_arm64/zapt_v20_linux_arm64 --cli --preset classic --verify-isa
```

### 6. macOS Apple Silicon (POSIX `sh` / Zsh)
Requires Xcode Command Line Tools (`xcode-select --install`):
```bash
chmod +x build_macos_arm64.sh
./build_macos_arm64.sh
./build_macos_arm64/zapt_v20_macos_arm64 --cli --preset classic --verify-isa
```

---

## Validation, SMT Scaling & Telemetry Harnesses

All CLI, interactive menu, Win32 GUI, and Android APK harnesses were unified in **V2.01** to achieve **30/30 CLI flag coverage**, automated live GUI driving, and deep JSON/BMP/SHA-256 verification.

### Windows x86-64 & ARM64 (`tools\`)
```cmd
:: Full 12-gate master validation (30/30 CLI flags, 21 negative CLI rejections, full interactive menu + Option 4 + EOF,
:: built-in --self-test-quick, Gate 11 automated 10-gate Win32 GUI Self-Test incl. live Affinity Picker Dialog, + Gate 12 XTREME-4K)
tools\validate_v20.bat --nopause

:: Fast 11-gate validation (skips full 512-spp XTREME-4K render; runs --gui-selftest-quick in Gate 11)
tools\validate_v20.bat --quick --nopause

:: Windows 11 ARM64 validation (targets build_win_arm64\ZeoAcinuzPathTracer_V20_ARM64.exe; Guest VM-aware Gate 12)
tools\validate_v20.bat --arm64 --quick --nopause

:: Run the native Win32 GUI 10-Gate Self-Test standalone (drives all 23 HWNDs, Affinity Picker, clipboard, cancel lockout, & Official render)
build\ZeoAcinuzPathTracer_V20.exe --gui-selftest

:: 4-Topology SMT Compression & Strict-LCD Cache-Tier Matrix (All-Core, No-SMT, 1C/SMT, 1C/1T across D1..D4 & SSE4.2/AVX2/AVX-512)
tools\topo_smt_matrix_v20.bat --watts 85 --nopause          :: add --arm64 or --exe <path> for Win ARM64
tools\topo_smt_matrix_v20.bat --quick --watts 85 --nopause

:: Multi-Tier ISA & Cache-Ladder Telemetry Sweep (Scalar/SSE4.2/AVX2/AVX-512 across D1..D4)
tools\telemetry_sweep_v20.bat --watts 85 --nopause          :: add --arm64 or --exe <path> for Win ARM64
tools\telemetry_sweep_v20.bat --4topo --watts 85 --nopause
```

### Android ARM64 CLI (`tools\validate_android_v20.bat`)
```cmd
:: Full 12-gate master Android CLI validation over ADB (30/30 CLI flags, 24 negative CLI rejections, full interactive menu + Option 4 + EOF,
:: built-in --self-test-quick, deep pulled JSON/BMP verification, hybrid core pinning, + Guest VM/Emulator-aware Gate 12 XTREME-4K)
tools\validate_android_v20.bat --nopause

:: Fast 11-gate validation (skips full 512-spp XTREME-4K render; add --heavy for D4 DRAM spill, --serial <id> when multiple devices are attached)
tools\validate_android_v20.bat --quick --nopause
```

Full Android CLI validation logs are written to `tools\v20_android_validation_log.txt`.

### Android ARM64 APK + GUI (`tools\validate_android_apk.bat`)
```cmd
:: Full 10-gate on-device APK + GUI + SHA-256 validation (installs APK with automatic keystore-mismatch reinstall fallback,
:: drives real Button.performClick() across all 6 UI buttons via --es autotest full, verifies 0 logcat crashes/JNI errors, deep JSON/BMP, & dladdr() Engine SHA == local APK SHA-256)
tools\validate_android_apk.bat --nopause

:: Fast smoke suite (~30s) or full + D4 DRAM spill (--heavy; add --serial <id> when multiple devices are attached)
tools\validate_android_apk.bat --quick --nopause
tools\validate_android_apk.bat --heavy --nopause
```

Full APK validation logs are written to `tools\v20_apk_validation_log.txt`.

### Mainline Linux x86-64, Linux ARM64, macOS & Minimal VMs (`tools/validate_linux_v20.sh` & `tools/validate_linux_virtualmachine_v20.sh`)
```bash
# Full 12-gate master validation (30/30 CLI flags, 24 negative CLI rejections, full interactive menu + Option 4 + EOF,
# built-in --self-test-quick, read-only 0555 directory fallback, deep JSON/BMP verification, + Guest VM-aware Gate 12 XTREME-4K)
./tools/validate_linux_v20.sh

# Fast 11-gate validation (skips full 512-spp XTREME-4K render; add --no-32k on <16 GB RAM hosts)
./tools/validate_linux_v20.sh --quick --no-32k

# Strict POSIX #!/bin/sh validator for BusyBox/Alpine/WSL2/Cloud-Hypervisor/KVM VMs (Guest VM-aware Gate 12)
sh ./tools/validate_linux_virtualmachine_v20.sh --quick

# Validate a static binary explicitly
./tools/validate_linux_v20.sh --bin build_linux_x64/zapt_v20_linux_x64_static --quick
```

Full Linux validation logs are written to `tools/v20_linux_validation_log.txt` (`v20_linux_vm_validation_log.txt` for the VM validator) alongside a compact 1-screen forensic summary card in `tools/v20_linux_summary.txt` (`v20_linux_vm_summary.txt`). You can also run the built-in C++ 10-gate validator directly from any binary with zero scripts via Menu Option `5` or `--self-test` / `--self-test-quick` (saves `v20_validation_summary.txt` next to the executable).

---

## Verified Bare-Metal Hardware Reference (`V2.01`)

All four ports below passed 100% of their master validation gates on bare metal with **0-byte cross-ISA, cross-compiler, and cross-OS SHA-256 parity** (`CLASSIC-1080P`: `5e341cbd...a85191`, `XTREME-4K`: `591f16e3...95616a4a`):

| Platform & Toolchain | Test Hardware & ISA | Validation Gates | `CLASSIC-1080P` (Best ISA) | Official `XTREME-4K` (`33.97B` Rays) |
| :--- | :--- | :--- | :--- | :--- |
| **Linux x86-64 Static** (GCC, `120W` 5s / `90W` long PPT) | AMD Ryzen 9 9955HX (`16C/32T`, AVX-512) | `12/12` Master + `10/10` Built-In | `41,756 pts` (`83.51 MRays/s`, `2.41x`) | **`39,405 pts`** · `71.000 MRays/s` · `59.81 s` |
| **Windows 11 x86-64** (MSVC `/MT /LTCG`) | AMD Ryzen 9 9955HX (`16C/32T`, AVX-512) | `12/12` Master + `10/10` Built-In + `10/10` Win32 GUI | `37,081 pts` (`74.16 MRays/s`, `2.29x`) | **`34,846 pts`** CLI (`67.64 s`) / **`34,783 pts`** GUI |
| **Android ARM64 CLI** (NDK Clang) | Galaxy S22 / QTI SM8450 (`8C/8T` 3-tier, NEON) | `12/12` Master + `10/10` Built-In (`D1..D4`) | `2,121 pts` (`4.24 MRays/s`, `1.23x`) | **`1,957 pts`** · `3.526 MRays/s` · `1,204.38 s` |
| **Android ARM64 APK+GUI** (Pure SDK + JNI) | Galaxy S22 / QTI SM8450 (`8C/8T` 3-tier, NEON) | `10/10` APK+GUI (`47.78 s`, `0` logcat errors) | Multi-ISA UI PASS (`15.93 s`) | Verified via CLI + Gate 10 `1080p` Canonical Lock |

* **Additional VM & Emulation Cross-Architecture Verification (`0`-Byte SHA-256 Parity & Anti-Cheat Guard Confirmed):**
  * **Windows 11 ARM64 (MSVC ARM64 `/MT /LTCG`, QEMU `virt-11.1` `8C/8T`):** `10/10` Built-In CLI Validator (`D1..D4`), `21/21` Negative CLI, full `1080p..32K` (`1,518.8 MB` FB) + odd `1921x1081` NEON/Scalar parity, `Win32 QPC + CNTVCT_EL0 (62.500 MHz)`, `GUEST VM (QEMU)` guard, and Win32 GUI Gates `1–9` PASS (full GUI Gate 10 `XTREME-4K` exceeds the 20-minute self-test timeout under QEMU TCG emulation; use `--gui-selftest-quick` under emulation).
  * **High-Core Linux VM Scaling (WSL2 `2032C/2048T` & Cloud-Hypervisor KVM `2032C/2032T`):** Verified `pinned 2032/2032` (`CPU_ALLOC` `>1024`-CPU path), `10/10` Built-In Validator, `GUEST VM` anti-cheat guard (`Microsoft Hv` / `KVMKVMKVM`), and full `2,048`-thread `XTREME-4K` canonical render (`591f16e3...`, `65.91 s`, `64.43 MRays/s`).

---

## V2.01 Canonical Reference Hashes (Identical to V2.0)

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
* **Core Path-Tracing & BVH Math:** Implements standard textbook graphics algorithms and published research concepts clean-room: Möller-Trumbore ray-triangle intersection, Christophe Schlick's Fresnel approximation, Walter et al. GGX microfacet distribution, Surface Area Heuristic (SAH) binned BVH construction (J. David MacDonald & Kellogg S. Booth, 1990; Ingo Wald, RT 2007), and quantized Compressed Wide BVH (`CWBVH4`/`CWBVH8`) layouts inspired by Henri Ylitie, Tero Karras, and Samuli Laine (HPG 2017, *"Efficient Incoherent Ray Traversal on GPUs Through Compressed Wide BVHs"*).
* **Hardware Intrinsics & Standard Platform Toolchains:** ARM64 SIMD kernels (`isa_neon.cpp`, `isa_sve.cpp`) use standard public Arm C Language Extensions (ACLE) intrinsics (`<arm_neon.h>`, `<arm64_neon.h>`, `<arm_sve.h>`). Compiled binaries link only against standard platform runtimes:
  * **Windows:** Microsoft Visual C++ CRT (`/MT`).
  * **Android & macOS:** LLVM `libc++` (Apache-2.0 with LLVM Exception) and standard system libc.
  * **Linux Portable Builds (Default):** Dynamically links system `glibc` (`libc.so.6`/`libm.so.6`, LGPL-2.1 dynamic linkage) and statically links GCC `libstdc++`/`libgcc` under the GPLv3 + **GCC Runtime Library Exception v3.1**.
  * **Linux Static Builds (`--static`):** When built with `musl-g++` or `zig c++ -target *-linux-musl`, the embedded `musl` C library is **MIT-licensed**. When falling back to `g++ -static` against GNU `glibc` (`libc.a`, LGPL-2.1), redistributing that static binary publicly should accompany this source repository/build scripts per LGPL-2.1 §6.
  * External vendor toolchains (`adb`, Android NDK, Android SDK Build-Tools, OpenJDK, MSVC) are not redistributed in this repository.
* **Trademarks:** AMD, Ryzen, Intel, Arm, Apple, macOS, Qualcomm, Snapdragon, Samsung, Microsoft, Windows, Linux, and Android are trademarks or registered trademarks of their respective owners and are used solely for technical compatibility and hardware identification.

Released under the **MIT License**. See `ARCHITECTURE_MAP.md` for module ownership, dependency boundaries, and scaling rules.
