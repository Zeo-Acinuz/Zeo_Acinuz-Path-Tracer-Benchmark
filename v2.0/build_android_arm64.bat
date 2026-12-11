@echo off
setlocal EnableExtensions

rem ============================================================================
rem  Zeo_Acinuz Path Tracer Benchmark V2.0 - Universal Android ARM64 Cross-Build
rem  Target: All ARM64 Android 10..16+ devices (API 29+)
rem          Runtime ISA dispatch: Scalar -> NEON (mandatory) -> SVE (HWCAP_SVE)
rem  Requires Android NDK r30 LTS (no Android Studio needed).
rem  Edit NDK_ROOT below if extracted elsewhere.
rem ============================================================================

cd /d "%~dp0"

if not defined NDK_ROOT set "NDK_ROOT=C:\Android\ndk-r30"
set "TOOLCHAIN=%NDK_ROOT%\toolchains\llvm\prebuilt\windows-x86_64\bin"
set "CXX=%TOOLCHAIN%\clang++.exe"

if not exist "%CXX%" (
    echo [ERROR] Android NDK clang++.exe not found at:
    echo         %CXX%
    echo         Set NDK_ROOT=C:\path\to\android-ndk-r30 and retry.
    pause
    exit /b 1
)

if not exist build_arm64\obj mkdir build_arm64\obj

set "TARGET=--target=aarch64-linux-android29"
set "COMMON=%TARGET% -march=armv8-a -std=c++20 -O3 -ffp-contract=off -fno-fast-math -fno-lto -Wall -Isrc -DZAPT_ENABLE_NEON -DZAPT_ENABLE_SVE"
set "SIMD_NEON=%TARGET% -march=armv8-a -std=c++20 -O3 -ffp-contract=off -fno-fast-math -fno-lto -Wall -Isrc"
set "SIMD_SVE=%TARGET% -march=armv8-a+sve -std=c++20 -O3 -ffp-contract=off -fno-fast-math -fno-lto -Wall -Isrc"

echo [1/4] Compiling isolated ARM64 NEON kernel (baseline armv8-a, no-FMA, no-LTO)...
"%CXX%" %SIMD_NEON% -c src\isa\isa_neon.cpp -o build_arm64\obj\isa_neon.o
if errorlevel 1 goto :fail

echo [2/4] Compiling isolated ARM64 SVE kernel (universal VLA armv8-a+sve, no-FMA, no-LTO)...
"%CXX%" %SIMD_SVE% -c src\isa\isa_sve.cpp -o build_arm64\obj\isa_sve.o
if errorlevel 1 goto :fail

echo [3/4] Compiling Core + Guard + Scalar + Main (ARM64 Android API 29)...
for %%F in (
    src\core\scene_generator.cpp
    src\core\bvh_builder.cpp
    src\core\bvh_wide.cpp
    src\core\shader_bsdf.cpp
    src\core\cpu_topology.cpp
    src\core\bench_config.cpp
    src\core\thread_scheduler.cpp
    src\core\io_export.cpp
    src\guard\verify_guard.cpp
    src\guard\verify_parity.cpp
    src\isa\isa_scalar.cpp
    src\main.cpp
) do (
    "%CXX%" %COMMON% -c %%F -o build_arm64\obj\%%~nF.o
    if errorlevel 1 goto :fail
)

echo [4/4] Linking universal standalone build_arm64\zapt_v20_arm64 (-static-libstdc++)...
"%CXX%" %TARGET% -fno-lto -static-libstdc++ ^
    build_arm64\obj\scene_generator.o ^
    build_arm64\obj\bvh_builder.o ^
    build_arm64\obj\bvh_wide.o ^
    build_arm64\obj\shader_bsdf.o ^
    build_arm64\obj\cpu_topology.o ^
    build_arm64\obj\bench_config.o ^
    build_arm64\obj\thread_scheduler.o ^
    build_arm64\obj\io_export.o ^
    build_arm64\obj\verify_guard.o ^
    build_arm64\obj\verify_parity.o ^
    build_arm64\obj\isa_scalar.o ^
    build_arm64\obj\isa_neon.o ^
    build_arm64\obj\isa_sve.o ^
    build_arm64\obj\main.o ^
    -o build_arm64\zapt_v20_arm64
if errorlevel 1 goto :fail

echo [OK] Build succeeded: build_arm64\zapt_v20_arm64
pause
exit /b 0

:fail
echo [FAIL] Android ARM64 build failed.
pause
exit /b 1
