@echo off
setlocal EnableExtensions

rem ============================================================================
rem  Zeo_Acinuz Path Tracer Benchmark V2.0 - Modular Win64 MSVC Build Script
rem  Zero dependencies (pure Windows CMD + MSVC 2022 C++20 /MT /LTCG)
rem
rem  Usage:
rem    build.bat [--nopause]                  Full clean build (all 4 libs + EXE)
rem    build.bat core|isa|guard|ui|app        Incremental single-layer rebuild
rem    build.bat clean [--nopause]            Remove build\ directory
rem ============================================================================

cd /d "%~dp0"

set "TARGET=all"
set "NOPAUSE=0"

:parse_args
if "%~1"=="" goto :args_done
if /I "%~1"=="--nopause" (
    set "NOPAUSE=1"
    shift
    goto :parse_args
)
if /I "%~1"=="clean" (
    set "TARGET=clean"
    shift
    goto :parse_args
)
if /I "%~1"=="core" (
    set "TARGET=core"
    shift
    goto :parse_args
)
if /I "%~1"=="isa" (
    set "TARGET=isa"
    shift
    goto :parse_args
)
if /I "%~1"=="guard" (
    set "TARGET=guard"
    shift
    goto :parse_args
)
if /I "%~1"=="ui" (
    set "TARGET=ui"
    shift
    goto :parse_args
)
if /I "%~1"=="app" (
    set "TARGET=app"
    shift
    goto :parse_args
)
if /I "%~1"=="all" (
    set "TARGET=all"
    shift
    goto :parse_args
)
echo [WARN] Ignoring unrecognized option: %~1
shift
goto :parse_args

:args_done
if /I "%TARGET%"=="clean" (
    if exist build rmdir /s /q build
    echo [CLEAN] Removed build\ directory.
    if "%NOPAUSE%"=="0" pause
    exit /b 0
)

rem Locate Visual Studio 2022 Build Tools / Community / Professional / Enterprise (vcvars64.bat)
where cl.exe >nul 2>&1
if not errorlevel 1 goto :msvc_ready

set "VCVARS="
for %%Y in (2026 2022) do (
    for %%E in (BuildTools Community Professional Enterprise) do (
        if not defined VCVARS (
            if exist "%ProgramFiles%\Microsoft Visual Studio\%%Y\%%E\VC\Auxiliary\Build\vcvars64.bat" (
                set "VCVARS=%ProgramFiles%\Microsoft Visual Studio\%%Y\%%E\VC\Auxiliary\Build\vcvars64.bat"
            )
        )
        if not defined VCVARS (
            if exist "%ProgramFiles(x86)%\Microsoft Visual Studio\%%Y\%%E\VC\Auxiliary\Build\vcvars64.bat" (
                set "VCVARS=%ProgramFiles(x86)%\Microsoft Visual Studio\%%Y\%%E\VC\Auxiliary\Build\vcvars64.bat"
            )
        )
    )
)
if not defined VCVARS (
    echo [ERROR] Could not locate Visual Studio 2022 vcvars64.bat or cl.exe!
    echo         Install "Desktop development with C++" via Visual Studio 2022 Build Tools.
    if "%NOPAUSE%"=="0" pause
    exit /b 1
)
call "%VCVARS%" >nul
if errorlevel 1 (
    echo [ERROR] Failed to initialize MSVC x64 environment.
    if "%NOPAUSE%"=="0" pause
    exit /b 1
)

:msvc_ready
if not exist build\obj\core  mkdir build\obj\core
if not exist build\obj\isa   mkdir build\obj\isa
if not exist build\obj\guard mkdir build\obj\guard
if not exist build\obj\ui    mkdir build\obj\ui
if not exist build\obj\app   mkdir build\obj\app
if not exist build\lib       mkdir build\lib

set "COMMON_GL=/nologo /std:c++20 /O2 /Oi /Ot /GL /MT /EHsc /fp:precise /W3 /Isrc /D_CRT_SECURE_NO_WARNINGS"
set "SIMD_NOGL=/nologo /std:c++20 /O2 /Oi /Ot /MT /EHsc /fp:precise /W3 /Isrc /D_CRT_SECURE_NO_WARNINGS"

if /I "%TARGET%"=="all"   goto :build_core
if /I "%TARGET%"=="core"  goto :build_core
if /I "%TARGET%"=="isa"   goto :build_isa
if /I "%TARGET%"=="guard" goto :build_guard
if /I "%TARGET%"=="ui"    goto :build_ui
if /I "%TARGET%"=="app"   goto :build_app

:build_core
echo [1/5] Building Layer 1: zapt_core.lib ^(8 modules, /GL^)...
cl %COMMON_GL% /c ^
    src\core\scene_generator.cpp ^
    src\core\bvh_builder.cpp ^
    src\core\bvh_wide.cpp ^
    src\core\shader_bsdf.cpp ^
    src\core\cpu_topology.cpp ^
    src\core\bench_config.cpp ^
    src\core\thread_scheduler.cpp ^
    src\core\io_export.cpp ^
    /Fobuild\obj\core\
if errorlevel 1 goto :fail
lib /nologo /LTCG /OUT:build\lib\zapt_core.lib build\obj\core\*.obj
if errorlevel 1 goto :fail
if /I "%TARGET%"=="core" goto :link_exe

:build_isa
echo [2/5] Building Layer 2: zapt_isa.lib ^(4 isolated SIMD kernels, NO /GL on SIMD^)...
cl %COMMON_GL% /c src\isa\isa_scalar.cpp /Fobuild\obj\isa\isa_scalar.obj
if errorlevel 1 goto :fail
rem CRITICAL x86-AGNOSTIC ISOLATION: NO /GL on SSE4.2, AVX2, AVX-512 (Zero-COMDAT cross-ISA hybrid safety)
cl %SIMD_NOGL% /c src\isa\isa_sse42.cpp /Fobuild\obj\isa\isa_sse42.obj
if errorlevel 1 goto :fail
cl %SIMD_NOGL% /arch:AVX2 /c src\isa\isa_avx2.cpp /Fobuild\obj\isa\isa_avx2.obj
if errorlevel 1 goto :fail
cl %SIMD_NOGL% /arch:AVX512 /c src\isa\isa_avx512.cpp /Fobuild\obj\isa\isa_avx512.obj
if errorlevel 1 goto :fail
lib /nologo /LTCG /OUT:build\lib\zapt_isa.lib build\obj\isa\*.obj
if errorlevel 1 goto :fail
if /I "%TARGET%"=="isa" goto :link_exe

:build_guard
echo [3/5] Building Layer 3: zapt_guard.lib ^(2 integrity modules, /GL^)...
cl %COMMON_GL% /c ^
    src\guard\verify_guard.cpp ^
    src\guard\verify_parity.cpp ^
    /Fobuild\obj\guard\
if errorlevel 1 goto :fail
lib /nologo /LTCG /OUT:build\lib\zapt_guard.lib build\obj\guard\*.obj
if errorlevel 1 goto :fail
if /I "%TARGET%"=="guard" goto :link_exe

:build_ui
echo [4/5] Building Layer 4: zapt_ui.lib ^(4 Win32 GUI modules, /GL^)...
cl %COMMON_GL% /c ^
    src\ui\gui_controls.cpp ^
    src\ui\gui_viewport.cpp ^
    src\ui\gui_runner.cpp ^
    src\ui\gui_affinity_dlg.cpp ^
    /Fobuild\obj\ui\
if errorlevel 1 goto :fail
lib /nologo /LTCG /OUT:build\lib\zapt_ui.lib build\obj\ui\*.obj
if errorlevel 1 goto :fail
if /I "%TARGET%"=="ui" goto :link_exe

:build_app
echo [5/5] Compiling Layer 5: main.cpp ^& Linking ZeoAcinuzPathTracer_V20.exe...
cl %COMMON_GL% /c src\main.cpp /Fobuild\obj\app\main.obj
if errorlevel 1 goto :fail

:link_exe
if not exist build\lib\zapt_core.lib  (echo [ERROR] Missing zapt_core.lib - run build.bat with no target first. & goto :fail)
if not exist build\lib\zapt_isa.lib   (echo [ERROR] Missing zapt_isa.lib - run build.bat with no target first. & goto :fail)
if not exist build\lib\zapt_guard.lib (echo [ERROR] Missing zapt_guard.lib - run build.bat with no target first. & goto :fail)
if not exist build\lib\zapt_ui.lib    (echo [ERROR] Missing zapt_ui.lib - run build.bat with no target first. & goto :fail)
if not exist build\obj\app\main.obj   (echo [ERROR] Missing main.obj - run build.bat with no target first. & goto :fail)

link /nologo /LTCG /OPT:REF /OPT:ICF /SUBSYSTEM:CONSOLE ^
    /OUT:build\ZeoAcinuzPathTracer_V20.exe ^
    build\obj\app\main.obj ^
    build\lib\zapt_ui.lib ^
    build\lib\zapt_guard.lib ^
    build\lib\zapt_core.lib ^
    build\lib\zapt_isa.lib ^
    user32.lib gdi32.lib comdlg32.lib
if errorlevel 1 goto :fail

echo.
echo [SUCCESS] Built build\ZeoAcinuzPathTracer_V20.exe
certutil -hashfile build\ZeoAcinuzPathTracer_V20.exe SHA256
if "%NOPAUSE%"=="0" pause
exit /b 0

:fail
echo.
echo [BUILD FAILED] See compiler/linker output above.
if "%NOPAUSE%"=="0" pause
exit /b 1
