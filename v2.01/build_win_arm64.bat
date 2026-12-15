@echo off
setlocal EnableExtensions

rem ============================================================================
rem  Zeo_Acinuz Path Tracer Benchmark V2.01 - Universal Windows ARM64 Build (MSVC)
rem  Target: Windows 11 ARM64 laptops & desktops (Snapdragon X Elite / X Plus / etc.)
rem  Includes full native Win32 GUI + CLI + isolated ARM64 NEON kernel.
rem  Requires Visual Studio 2019/2022/2026 "MSVC ARM64 build tools" component.
rem
rem  Usage:
rem    build_win_arm64.bat [--werror] [--nopause]  Full build (build_win_arm64\)
rem    build_win_arm64.bat clean [--nopause]       Remove build_win_arm64\ directory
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
    if exist build_win_arm64 rmdir /s /q build_win_arm64
    echo [CLEAN] Removed build_win_arm64\ directory.
    if "%NOPAUSE%"=="0" pause
    exit /b 0
)

rem 1. Fast path: if an ARM64 cl.exe is ALREADY active in PATH, use it directly
where cl.exe >nul 2>&1
if not errorlevel 1 (
    cl.exe 2>&1 | findstr /I /L /C:"ARM64" >nul 2>&1
    if not errorlevel 1 goto :msvc_ready
)

set "VCVARS="
set "VCVARS_ARCH="
set "VCVARS_VER="
set "FOUND_ANY_VS=0"

rem 2. Check existing VSINSTALLDIR hint first
if defined VSINSTALLDIR (
    call :strip_path VSINSTALLDIR
)
if defined VSINSTALLDIR call :probe_vs_dir "%VSINSTALLDIR%"
if defined VCVARS goto :init_vcvars

rem 3. Query vswhere across ALL VS installations (temp-file parse: 100% space & paren safe)
set "TMP_BASE=%TEMP%"
if not defined TMP_BASE set "TMP_BASE=%REPO_DIR%"
call :strip_path TMP_BASE
set "VSW_PATH_TMP=%TMP_BASE%\_zapt_arm64_vswpath_%RANDOM%.tmp"
set "VSW_OUT_TMP=%TMP_BASE%\_zapt_arm64_vswout_%RANDOM%.tmp"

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
    echo [ERROR] Visual Studio was found, but the MSVC ARM64 cross-compiler ^(cl.exe for ARM64^) is missing.
    echo         In Visual Studio Installer -^> Modify -^> Individual components, install:
    echo         "MSVC v143/v14x - VS C++ ARM64/ARM64EC build tools"
) else (
    echo [ERROR] Could not locate Visual Studio 2019/2022/2026 with MSVC ARM64 build tools.
    echo         In Visual Studio Installer, add "MSVC v143/v14x - VS C++ ARM64/ARM64EC build tools".
)
if "%NOPAUSE%"=="0" pause
exit /b 1

:init_vcvars
rem Use explicit -vcvars_ver first when probe_vs_dir identified an ARM64-capable toolset (avoids double vcvars init)
if defined VCVARS_VER (
    if defined VCVARS_ARCH (
        call "%VCVARS%" %VCVARS_ARCH% -vcvars_ver=%VCVARS_VER% >nul 2>&1
    ) else (
        call "%VCVARS%" -vcvars_ver=%VCVARS_VER% >nul 2>&1
    )
    if not errorlevel 1 (
        where cl.exe >nul 2>&1
        if not errorlevel 1 (
            cl.exe 2>&1 | findstr /I /L /C:"ARM64" >nul 2>&1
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

:vcvars_verify_final
rem 5. Verify active cl.exe directly targets ARM64
where cl.exe >nul 2>&1
if errorlevel 1 goto :cl_missing
cl.exe 2>&1 | findstr /I /L /C:"ARM64" >nul 2>&1
if errorlevel 1 goto :cl_not_arm64
goto :msvc_ready

:vcvars_fail
echo [ERROR] Failed to initialize MSVC ARM64 environment via:
echo         "%VCVARS%"
if "%NOPAUSE%"=="0" pause
exit /b 1

:cl_missing
echo [ERROR] cl.exe not found in PATH after initializing:
echo         "%VCVARS%"
if "%NOPAUSE%"=="0" pause
exit /b 1

:cl_not_arm64
echo [ERROR] Active cl.exe does not target ARM64 ^(verify MSVC ARM64/ARM64EC build tools are installed^).
if "%NOPAUSE%"=="0" pause
exit /b 1

:msvc_ready
rem Re-anchor working directory in case VsDevCmd/vcvars changed it
cd /d "%REPO_DIR%"

if not exist build_win_arm64\obj mkdir build_win_arm64\obj

set "WARN_EXTRA="
if "%WERROR%"=="1" set "WARN_EXTRA=/WX"
set "COMMON=/nologo /std:c++20 /O2 /Oi /Ot /Gy /GL /EHsc /MT /W3 %WARN_EXTRA% /fp:precise /Isrc /DZAPT_ENABLE_NEON /D_CRT_SECURE_NO_WARNINGS"
set "SIMD_NEON=/nologo /std:c++20 /O2 /Oi /Ot /EHsc /MT /W3 %WARN_EXTRA% /fp:precise /Isrc /D_CRT_SECURE_NO_WARNINGS"

echo [1/4] Compiling isolated Windows ARM64 NEON kernel ^(Zero-COMDAT, no-FMA, no-LTCG^)...
cl %SIMD_NEON% /c "src\isa\isa_neon.cpp" "/Fobuild_win_arm64\obj\isa_neon.obj"
if errorlevel 1 goto :fail

echo [2/4] Compiling Core + Guard + Scalar + Main ^(Windows ARM64^)...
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
    cl %COMMON% /c "%%~F" "/Fobuild_win_arm64\obj\%%~nF.obj"
    if errorlevel 1 goto :fail
)

echo [3/4] Compiling Native Win32 GUI modules ^(Windows ARM64^)...
for %%F in (
    src\ui\gui_affinity_dlg.cpp
    src\ui\gui_controls.cpp
    src\ui\gui_runner.cpp
    src\ui\gui_viewport.cpp
    src\ui\gui_selftest.cpp
) do (
    cl %COMMON% /c "%%~F" "/Fobuild_win_arm64\obj\%%~nF.obj"
    if errorlevel 1 goto :fail
)

echo [4/4] Linking standalone build_win_arm64\ZeoAcinuzPathTracer_V20_ARM64.exe...
link /nologo /LTCG /SUBSYSTEM:CONSOLE /OPT:REF /OPT:ICF /OUT:build_win_arm64\ZeoAcinuzPathTracer_V20_ARM64.exe ^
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
    build_win_arm64\obj\gui_selftest.obj ^
    build_win_arm64\obj\main.obj ^
    user32.lib gdi32.lib comdlg32.lib advapi32.lib
if errorlevel 1 goto :fail

echo [OK] Build succeeded: build_win_arm64\ZeoAcinuzPathTracer_V20_ARM64.exe
certutil -hashfile build_win_arm64\ZeoAcinuzPathTracer_V20_ARM64.exe SHA256
if "%NOPAUSE%"=="0" pause
exit /b 0

:probe_vs_dir
set "VS_CAND=%~1"
call :strip_path VS_CAND
if not exist "%VS_CAND%\VC\Auxiliary\Build" exit /b 0
set "FOUND_ANY_VS=1"
set "VER_HOSTX64="
set "VER_HOSTARM64="
set "VER_HOSTX86="
for /d %%V in ("%VS_CAND%\VC\Tools\MSVC\*") do (
    if exist "%%V\bin\Hostx64\arm64\cl.exe" set "VER_HOSTX64=%%~nxV"
    if exist "%%V\bin\Hostarm64\arm64\cl.exe" set "VER_HOSTARM64=%%~nxV"
    if exist "%%V\bin\Hostx86\arm64\cl.exe" set "VER_HOSTX86=%%~nxV"
)
if /I "%PROCESSOR_ARCHITECTURE%"=="ARM64" (
    if defined VER_HOSTARM64 (
        if exist "%VS_CAND%\VC\Auxiliary\Build\vcvarsarm64.bat" (
            set "VCVARS=%VS_CAND%\VC\Auxiliary\Build\vcvarsarm64.bat"
            set "VCVARS_ARCH="
            set "VCVARS_VER=%VER_HOSTARM64%"
            exit /b 0
        )
        if exist "%VS_CAND%\VC\Auxiliary\Build\vcvarsall.bat" (
            set "VCVARS=%VS_CAND%\VC\Auxiliary\Build\vcvarsall.bat"
            set "VCVARS_ARCH=arm64"
            set "VCVARS_VER=%VER_HOSTARM64%"
            exit /b 0
        )
    )
)
if defined VER_HOSTX64 (
    if exist "%VS_CAND%\VC\Auxiliary\Build\vcvarsamd64_arm64.bat" (
        set "VCVARS=%VS_CAND%\VC\Auxiliary\Build\vcvarsamd64_arm64.bat"
        set "VCVARS_ARCH="
        set "VCVARS_VER=%VER_HOSTX64%"
        exit /b 0
    )
    if exist "%VS_CAND%\VC\Auxiliary\Build\vcvarsall.bat" (
        set "VCVARS=%VS_CAND%\VC\Auxiliary\Build\vcvarsall.bat"
        set "VCVARS_ARCH=amd64_arm64"
        set "VCVARS_VER=%VER_HOSTX64%"
        exit /b 0
    )
)
if defined VER_HOSTARM64 (
    if exist "%VS_CAND%\VC\Auxiliary\Build\vcvarsarm64.bat" (
        set "VCVARS=%VS_CAND%\VC\Auxiliary\Build\vcvarsarm64.bat"
        set "VCVARS_ARCH="
        set "VCVARS_VER=%VER_HOSTARM64%"
        exit /b 0
    )
    if exist "%VS_CAND%\VC\Auxiliary\Build\vcvarsall.bat" (
        set "VCVARS=%VS_CAND%\VC\Auxiliary\Build\vcvarsall.bat"
        set "VCVARS_ARCH=arm64"
        set "VCVARS_VER=%VER_HOSTARM64%"
        exit /b 0
    )
)
if defined VER_HOSTX86 (
    if exist "%VS_CAND%\VC\Auxiliary\Build\vcvarsx86_arm64.bat" (
        set "VCVARS=%VS_CAND%\VC\Auxiliary\Build\vcvarsx86_arm64.bat"
        set "VCVARS_ARCH="
        set "VCVARS_VER=%VER_HOSTX86%"
        exit /b 0
    )
    if exist "%VS_CAND%\VC\Auxiliary\Build\vcvarsall.bat" (
        set "VCVARS=%VS_CAND%\VC\Auxiliary\Build\vcvarsall.bat"
        set "VCVARS_ARCH=x86_arm64"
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
echo [FAIL] Windows ARM64 build failed.
if "%NOPAUSE%"=="0" pause
exit /b 1
