@echo off
setlocal EnableExtensions

rem ============================================================================
rem  Zeo_Acinuz Path Tracer Benchmark V2.0 - Universal Windows ARM64 Build (MSVC)
rem  Target: Windows 11 ARM64 laptops & desktops (Snapdragon X Elite / X Plus / etc.)
rem  Includes full native Win32 GUI + CLI + isolated ARM64 NEON kernel.
rem  Requires Visual Studio 2022/2026 "MSVC ARM64 build tools" component.
rem ============================================================================

cd /d "%~dp0"

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
    echo [ERROR] vswhere.exe not found. Install Visual Studio C++ ARM64 build tools.
    pause
    exit /b 1
)

set "VSINSTALL="
for /f "usebackq delims=" %%I in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.ARM64 -property installationPath`) do set "VSINSTALL=%%I"

if not defined VSINSTALL (
    echo [ERROR] MSVC ARM64 build tools not found.
    echo         In Visual Studio Installer, add "MSVC v143/v14x - VS C++ ARM64/ARM64EC build tools".
    pause
    exit /b 1
)

call "%VSINSTALL%\VC\Auxiliary\Build\vcvarsamd64_arm64.bat" >nul 2>&1
if errorlevel 1 call "%VSINSTALL%\VC\Auxiliary\Build\vcvarsarm64.bat" >nul 2>&1
if errorlevel 1 (
    echo [ERROR] Failed to initialize MSVC ARM64 environment.
    pause
    exit /b 1
)

if not exist build_win_arm64\obj mkdir build_win_arm64\obj

set "COMMON=/nologo /std:c++20 /O2 /Oi /Ot /Gy /EHsc /MT /W3 /fp:precise /Isrc /DZAPT_ENABLE_NEON /D_CRT_SECURE_NO_WARNINGS"
set "SIMD_NEON=/nologo /std:c++20 /O2 /Oi /Ot /Gy /EHsc /MT /W3 /fp:precise /Isrc /D_CRT_SECURE_NO_WARNINGS"

echo [1/4] Compiling isolated Windows ARM64 NEON kernel (Zero-COMDAT, no-FMA, no-LTCG)...
cl %SIMD_NEON% /c src\isa\isa_neon.cpp /Fobuild_win_arm64\obj\isa_neon.obj
if errorlevel 1 goto :fail

echo [2/4] Compiling Core + Guard + Scalar + Main (Windows ARM64)...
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
    cl %COMMON% /c %%F /Fobuild_win_arm64\obj\%%~nF.obj
    if errorlevel 1 goto :fail
)

echo [3/4] Compiling Native Win32 GUI modules (Windows ARM64)...
for %%F in (
    src\ui\gui_affinity_dlg.cpp
    src\ui\gui_controls.cpp
    src\ui\gui_runner.cpp
    src\ui\gui_viewport.cpp
) do (
    cl %COMMON% /c %%F /Fobuild_win_arm64\obj\%%~nF.obj
    if errorlevel 1 goto :fail
)

echo [4/4] Linking standalone build_win_arm64\ZeoAcinuzPathTracer_V20_ARM64.exe...
link /nologo /SUBSYSTEM:CONSOLE /OPT:REF /OPT:ICF /OUT:build_win_arm64\ZeoAcinuzPathTracer_V20_ARM64.exe ^
    build_win_arm64\obj\scene_generator.obj ^
    build_win_arm64\obj\bvh_builder.obj ^
    build_win_arm64\obj\bvh_wide.obj ^
    build_win_arm64\obj\shader_bsdf.obj ^
    build_win_arm64\obj\cpu_topology.obj ^
    build_win_arm64\obj\bench_config.obj ^
    build_win_arm64\obj\thread_scheduler.obj ^
    build_win_arm64\obj\io_export.obj ^
    build_win_arm64\obj\verify_guard.obj ^
    build_win_arm64\obj\verify_parity.obj ^
    build_win_arm64\obj\isa_scalar.obj ^
    build_win_arm64\obj\isa_neon.obj ^
    build_win_arm64\obj\gui_affinity_dlg.obj ^
    build_win_arm64\obj\gui_controls.obj ^
    build_win_arm64\obj\gui_runner.obj ^
    build_win_arm64\obj\gui_viewport.obj ^
    build_win_arm64\obj\main.obj ^
    user32.lib gdi32.lib comdlg32.lib advapi32.lib
if errorlevel 1 goto :fail

echo [OK] Build succeeded: build_win_arm64\ZeoAcinuzPathTracer_V20_ARM64.exe
pause
exit /b 0

:fail
echo [FAIL] Windows ARM64 build failed.
pause
exit /b 1
