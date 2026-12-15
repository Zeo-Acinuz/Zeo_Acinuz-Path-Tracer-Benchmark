@echo off
setlocal EnableExtensions

rem ============================================================================
rem  Zeo_Acinuz Path Tracer Benchmark V2.01 - Universal Android ARM64 Cross-Build
rem  Target: All ARM64 Android 10..16+ devices (API 29+, 16 KB page aligned)
rem          Runtime ISA dispatch: Scalar -> NEON (mandatory) -> SVE (HWCAP_SVE)
rem  Auto-detects Android NDK (NDK_ROOT, ANDROID_NDK_ROOT, ANDROID_NDK_HOME,
rem  ANDROID_SDK_ROOT/ANDROID_HOME/LOCALAPPDATA\Android\Sdk\ndk\*, C:\Android\*).
rem
rem  Usage:
rem    build_android_arm64.bat [--werror] [--nopause]  Full build (build_arm64\)
rem    build_android_arm64.bat clean [--nopause]       Remove build_arm64\
rem ============================================================================

set "REPO_DIR=%~dp0"
if "%REPO_DIR:~-1%"=="\" set "REPO_DIR=%REPO_DIR:~0,-1%"
cd /d "%REPO_DIR%"

set "TARGET_ACT=all"
set "NOPAUSE=0"
set "WERROR=0"

:parse_args
if "%~1"=="" goto :args_done
if /I "%~1"=="--nopause" (
    set "NOPAUSE=1"
    shift
    goto :parse_args
)
if /I "%~1"=="--werror" (
    set "WERROR=1"
    shift
    goto :parse_args
)
if /I "%~1"=="clean" (
    set "TARGET_ACT=clean"
    shift
    goto :parse_args
)
if /I "%~1"=="--clean" (
    set "TARGET_ACT=clean"
    shift
    goto :parse_args
)
if /I "%~1"=="all" (
    set "TARGET_ACT=all"
    shift
    goto :parse_args
)
echo [WARN] Ignoring unrecognized option: "%~1"
shift
goto :parse_args

:args_done
if /I "%TARGET_ACT%"=="clean" (
    if exist build_arm64 rmdir /s /q build_arm64
    echo [CLEAN] Removed build_arm64\ directory.
    if "%NOPAUSE%"=="0" pause
    exit /b 0
)

rem --- Auto-detect Android NDK (strips quotes/trailing \, checks env + SDK + standard dirs) ---
call :strip_path NDK_ROOT
call :strip_path ANDROID_NDK_ROOT
call :strip_path ANDROID_NDK_HOME
call :strip_path ANDROID_NDK
call :strip_path ANDROID_SDK_ROOT
call :strip_path ANDROID_HOME

set "CXX="
set "RESOLVED_NDK="

if defined NDK_ROOT         call :probe_ndk_dir "%NDK_ROOT%"
if not defined CXX if defined ANDROID_NDK_ROOT call :probe_ndk_dir "%ANDROID_NDK_ROOT%"
if not defined CXX if defined ANDROID_NDK_HOME call :probe_ndk_dir "%ANDROID_NDK_HOME%"
if not defined CXX if defined ANDROID_NDK      call :probe_ndk_dir "%ANDROID_NDK%"

if not defined CXX if defined ANDROID_SDK_ROOT call :scan_ndk_parent "%ANDROID_SDK_ROOT%"
if not defined CXX if defined ANDROID_HOME     call :scan_ndk_parent "%ANDROID_HOME%"
if not defined CXX if defined LOCALAPPDATA     call :scan_ndk_parent "%LOCALAPPDATA%\Android\Sdk"
if not defined CXX if defined USERPROFILE      call :scan_ndk_parent "%USERPROFILE%\Android\Sdk"
if not defined CXX call :scan_ndk_parent "C:\Android\sdk"
if not defined CXX call :scan_ndk_parent "C:\Android"
if not defined CXX call :probe_ndk_dir "C:\Android\ndk-r30"
if not defined CXX (
    for /d %%D in ("C:\Android\ndk*" "C:\Android\android-ndk*" "%ProgramFiles%\Android\ndk*" "%ProgramFiles%\Android\android-ndk*") do (
        call :probe_ndk_dir "%%~D"
    )
)

if not defined CXX (
    echo [ERROR] Android NDK clang++.exe not found in NDK_ROOT, ANDROID_NDK_*, Android SDK, or C:\Android.
    echo         Set NDK_ROOT=C:\path\to\android-ndk and retry.
    if "%NOPAUSE%"=="0" pause
    exit /b 1
)

echo [NDK] Using "%CXX%"

if not exist build_arm64\obj mkdir build_arm64\obj

set "WARN_FLAGS=-Wall -Wextra"
if "%WERROR%"=="1" set "WARN_FLAGS=-Wall -Wextra -Werror"

set "TARGET=--target=aarch64-linux-android29"
set "COMMON=%TARGET% -march=armv8-a -std=c++20 -O3 -ffp-contract=off -fno-fast-math -fno-lto %WARN_FLAGS% -Isrc -DZAPT_ENABLE_NEON -DZAPT_ENABLE_SVE"
set "SIMD_NEON=%TARGET% -march=armv8-a -std=c++20 -O3 -ffp-contract=off -fno-fast-math -fno-lto %WARN_FLAGS% -Isrc"
set "SIMD_SVE=%TARGET% -march=armv8-a+sve -std=c++20 -O3 -ffp-contract=off -fno-fast-math -fno-lto %WARN_FLAGS% -Isrc"

echo [1/4] Compiling isolated ARM64 NEON kernel ^(baseline armv8-a, no-FMA, no-LTO^)...
"%CXX%" %SIMD_NEON% -c "src\isa\isa_neon.cpp" -o "build_arm64\obj\isa_neon.o"
if errorlevel 1 goto :fail

echo [2/4] Compiling isolated ARM64 SVE kernel ^(universal VLA armv8-a+sve, no-FMA, no-LTO^)...
"%CXX%" %SIMD_SVE% -c "src\isa\isa_sve.cpp" -o "build_arm64\obj\isa_sve.o"
if errorlevel 1 goto :fail

echo [3/4] Compiling Core + Guard + Scalar + Main ^(ARM64 Android API 29^)...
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
    "%CXX%" %COMMON% -c "%%~F" -o "build_arm64\obj\%%~nF.o"
    if errorlevel 1 goto :fail
)

echo [4/4] Linking universal standalone build_arm64\zapt_v20_arm64 ^(-static-libstdc++, 16KB-aligned^)...
"%CXX%" %TARGET% -fno-lto -static-libstdc++ -Wl,-z,max-page-size=16384 ^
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
certutil -hashfile build_arm64\zapt_v20_arm64 SHA256
if "%NOPAUSE%"=="0" pause
exit /b 0

:scan_ndk_parent
set "_SNP=%~1"
call :strip_path _SNP
if exist "%_SNP%\ndk" (
    for /d %%N in ("%_SNP%\ndk\*") do call :probe_ndk_dir "%%~N"
)
if not defined CXX if exist "%_SNP%\ndk-bundle" call :probe_ndk_dir "%_SNP%\ndk-bundle"
exit /b 0

:probe_ndk_dir
set "_PND=%~1"
call :strip_path _PND
if exist "%_PND%\toolchains\llvm\prebuilt\windows-x86_64\bin\clang++.exe" (
    set "RESOLVED_NDK=%_PND%"
    set "CXX=%_PND%\toolchains\llvm\prebuilt\windows-x86_64\bin\clang++.exe"
    exit /b 0
)
if exist "%_PND%\toolchains\llvm\prebuilt\windows\bin\clang++.exe" (
    set "RESOLVED_NDK=%_PND%"
    set "CXX=%_PND%\toolchains\llvm\prebuilt\windows\bin\clang++.exe"
    exit /b 0
)
exit /b 0

:strip_path
call set "_SP_VAL=%%%~1%%"
if not defined _SP_VAL exit /b 0
set "_SP_VAL=%_SP_VAL:"=%"
if not defined _SP_VAL (set "%~1=" & exit /b 0)
:strip_path_loop
if "%_SP_VAL:~-1%"=="\" if not "%_SP_VAL:~-2%"==":\" (
    set "_SP_VAL=%_SP_VAL:~0,-1%"
    if defined _SP_VAL goto :strip_path_loop
)
set "%~1=%_SP_VAL%"
exit /b 0

:fail
echo [FAIL] Android ARM64 build failed.
if "%NOPAUSE%"=="0" pause
exit /b 1
