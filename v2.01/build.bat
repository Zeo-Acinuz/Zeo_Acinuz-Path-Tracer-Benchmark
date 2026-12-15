@echo off
setlocal EnableExtensions

rem ============================================================================
rem  Zeo_Acinuz Path Tracer Benchmark V2.01 - Modular Win64 MSVC Build Script
rem  Zero dependencies (pure Windows CMD + MSVC 2019/2022/2026 C++20 /MT /LTCG)
rem
rem  Usage:
rem    build.bat [--werror] [--nopause]       Full clean build (all 4 libs + EXE)
rem    build.bat core|isa|guard|ui|app        Incremental single-layer rebuild
rem    build.bat clean [--nopause]            Remove build\ directory
rem ============================================================================

set "REPO_DIR=%~dp0"
if "%REPO_DIR:~-1%"=="\" set "REPO_DIR=%REPO_DIR:~0,-1%"
cd /d "%REPO_DIR%"

set "TARGET=all"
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
    set "TARGET=clean"
    shift
    goto :parse_args
)
if /I "%~1"=="--clean" (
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
echo [WARN] Ignoring unrecognized option: "%~1"
shift
goto :parse_args

:args_done
if /I "%TARGET%"=="clean" (
    if exist build rmdir /s /q build
    echo [CLEAN] Removed build\ directory.
    if "%NOPAUSE%"=="0" pause
    exit /b 0
)

rem 1. Fast path: if an x64 cl.exe is ALREADY active in PATH, use it directly
where cl.exe >nul 2>&1
if not errorlevel 1 (
    cl.exe 2>&1 | findstr /I /L /C:"x64" >nul 2>&1
    if not errorlevel 1 goto :msvc_ready
)

set "VCVARS="
set "VCVARS_ARCH="
set "VCVARS_VER="
set "FOUND_ANY_VS=0"

rem 2. Check existing VSINSTALLDIR / VCINSTALLDIR environment hints first
if defined VSINSTALLDIR (
    call :strip_path VSINSTALLDIR
)
if defined VSINSTALLDIR call :probe_vs_dir "%VSINSTALLDIR%"
if defined VCVARS goto :init_vcvars

rem 3. Query vswhere across ALL VS installations (temp-file parse: 100% space & paren safe)
set "TMP_BASE=%TEMP%"
if not defined TMP_BASE set "TMP_BASE=%REPO_DIR%"
call :strip_path TMP_BASE
set "VSW_PATH_TMP=%TMP_BASE%\_zapt_vswpath_%RANDOM%.tmp"
set "VSW_OUT_TMP=%TMP_BASE%\_zapt_vswout_%RANDOM%.tmp"

set "VSWHERE="
if exist "%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" (
    set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
) else if exist "%ProgramFiles%\Microsoft Visual Studio\Installer\vswhere.exe" (
    set "VSWHERE=%ProgramFiles%\Microsoft Visual Studio\Installer\vswhere.exe"
) else (
    where vswhere.exe > "%VSW_PATH_TMP%" 2>nul
    if not errorlevel 1 (
        for /f "usebackq delims=" %%W in ("%VSW_PATH_TMP%") do if not defined VSWHERE set "VSWHERE=%%W"
    )
)
if exist "%VSW_PATH_TMP%" del /q "%VSW_PATH_TMP%" >nul 2>&1

if defined VSWHERE (
    "%VSWHERE%" -all -prerelease -products * -sort -property installationPath > "%VSW_OUT_TMP%" 2>nul
    if exist "%VSW_OUT_TMP%" (
        for /f "usebackq delims=" %%I in ("%VSW_OUT_TMP%") do (
            if not defined VCVARS call :probe_vs_dir "%%I"
        )
        del /q "%VSW_OUT_TMP%" >nul 2>&1
    )
)
if defined VCVARS goto :init_vcvars

rem 4. Direct scan of standard VS 2026 (18) / 2022 / 2019 install paths
for %%Y in (18 2026 2022 2019) do (
    for %%E in (BuildTools Community Professional Enterprise Preview Insiders) do (
        if not defined VCVARS (
            if exist "%ProgramFiles%\Microsoft Visual Studio\%%Y\%%E\VC\Auxiliary\Build" (
                call :probe_vs_dir "%ProgramFiles%\Microsoft Visual Studio\%%Y\%%E"
            )
        )
        if not defined VCVARS (
            if exist "%ProgramFiles(x86)%\Microsoft Visual Studio\%%Y\%%E\VC\Auxiliary\Build" (
                call :probe_vs_dir "%ProgramFiles(x86)%\Microsoft Visual Studio\%%Y\%%E"
            )
        )
    )
)

:check_vcvars
if defined VCVARS goto :init_vcvars
if "%FOUND_ANY_VS%"=="1" (
    echo [ERROR] Visual Studio was found, but the MSVC x64 C++ compiler ^(cl.exe for x64^) is missing.
    echo         In Visual Studio Installer -^> Modify, install "Desktop development with C++".
) else (
    echo [ERROR] Could not locate Visual Studio 2019/2022/2026 with MSVC x64 build tools!
    echo         Install "Desktop development with C++" via Visual Studio Build Tools.
)
if "%NOPAUSE%"=="0" pause
exit /b 1

:init_vcvars
rem Initialize with explicit -vcvars_ver first when probe_vs_dir identified an x64-capable toolset
if defined VCVARS_VER (
    if defined VCVARS_ARCH (
        call "%VCVARS%" %VCVARS_ARCH% -vcvars_ver=%VCVARS_VER% >nul 2>&1
    ) else (
        call "%VCVARS%" -vcvars_ver=%VCVARS_VER% >nul 2>&1
    )
    if not errorlevel 1 (
        where cl.exe >nul 2>&1
        if not errorlevel 1 (
            cl.exe 2>&1 | findstr /I /L /C:"x64" >nul 2>&1
            if not errorlevel 1 goto :msvc_ready
        )
    )
)
if defined VCVARS_ARCH (
    call "%VCVARS%" %VCVARS_ARCH% >nul 2>&1
) else (
    call "%VCVARS%" >nul 2>&1
)
if errorlevel 1 goto :vcvars_fail

where cl.exe >nul 2>&1
if errorlevel 1 goto :cl_missing
cl.exe 2>&1 | findstr /I /L /C:"x64" >nul 2>&1
if errorlevel 1 goto :cl_not_x64
goto :msvc_ready

:vcvars_fail
echo [ERROR] Failed to initialize MSVC x64 environment via:
echo         "%VCVARS%"
if "%NOPAUSE%"=="0" pause
exit /b 1

:cl_missing
echo [ERROR] cl.exe not found in PATH after initializing:
echo         "%VCVARS%"
if "%NOPAUSE%"=="0" pause
exit /b 1

:cl_not_x64
echo [ERROR] Active cl.exe does not target x64 ^(verify MSVC x64 C++ build tools are installed^).
if "%NOPAUSE%"=="0" pause
exit /b 1

:msvc_ready
rem Re-anchor working directory in case VsDevCmd/vcvars changed it
cd /d "%REPO_DIR%"

if not exist build\obj\core  mkdir build\obj\core
if not exist build\obj\isa   mkdir build\obj\isa
if not exist build\obj\guard mkdir build\obj\guard
if not exist build\obj\ui    mkdir build\obj\ui
if not exist build\obj\app   mkdir build\obj\app
if not exist build\lib       mkdir build\lib

set "WARN_EXTRA="
if "%WERROR%"=="1" set "WARN_EXTRA=/WX"
set "COMMON_GL=/nologo /std:c++20 /O2 /Oi /Ot /GL /MT /EHsc /fp:precise /W3 %WARN_EXTRA% /Isrc /D_CRT_SECURE_NO_WARNINGS"
set "SIMD_NOGL=/nologo /std:c++20 /O2 /Oi /Ot /MT /EHsc /fp:precise /W3 %WARN_EXTRA% /Isrc /D_CRT_SECURE_NO_WARNINGS"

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
echo [4/5] Building Layer 4: zapt_ui.lib ^(5 Win32 GUI modules, /GL^)...
cl %COMMON_GL% /c ^
    src\ui\gui_controls.cpp ^
    src\ui\gui_viewport.cpp ^
    src\ui\gui_runner.cpp ^
    src\ui\gui_affinity_dlg.cpp ^
    src\ui\gui_selftest.cpp ^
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

:probe_vs_dir
set "VS_CAND=%~1"
call :strip_path VS_CAND
if not exist "%VS_CAND%\VC\Auxiliary\Build" exit /b 0
set "FOUND_ANY_VS=1"
set "VER_HOSTX64="
set "VER_HOSTX86="
for /d %%V in ("%VS_CAND%\VC\Tools\MSVC\*") do (
    if exist "%%V\bin\Hostx64\x64\cl.exe" set "VER_HOSTX64=%%~nxV"
    if exist "%%V\bin\Hostx86\x64\cl.exe" set "VER_HOSTX86=%%~nxV"
)
if defined VER_HOSTX64 (
    if exist "%VS_CAND%\VC\Auxiliary\Build\vcvars64.bat" (
        set "VCVARS=%VS_CAND%\VC\Auxiliary\Build\vcvars64.bat"
        set "VCVARS_ARCH="
        set "VCVARS_VER=%VER_HOSTX64%"
        exit /b 0
    )
    if exist "%VS_CAND%\VC\Auxiliary\Build\vcvarsall.bat" (
        set "VCVARS=%VS_CAND%\VC\Auxiliary\Build\vcvarsall.bat"
        set "VCVARS_ARCH=x64"
        set "VCVARS_VER=%VER_HOSTX64%"
        exit /b 0
    )
)
if defined VER_HOSTX86 (
    if exist "%VS_CAND%\VC\Auxiliary\Build\vcvarsx86_amd64.bat" (
        set "VCVARS=%VS_CAND%\VC\Auxiliary\Build\vcvarsx86_amd64.bat"
        set "VCVARS_ARCH="
        set "VCVARS_VER=%VER_HOSTX86%"
        exit /b 0
    )
    if exist "%VS_CAND%\VC\Auxiliary\Build\vcvarsall.bat" (
        set "VCVARS=%VS_CAND%\VC\Auxiliary\Build\vcvarsall.bat"
        set "VCVARS_ARCH=x86_amd64"
        set "VCVARS_VER=%VER_HOSTX86%"
        exit /b 0
    )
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
echo.
echo [BUILD FAILED] See compiler/linker output above.
if "%NOPAUSE%"=="0" pause
exit /b 1
