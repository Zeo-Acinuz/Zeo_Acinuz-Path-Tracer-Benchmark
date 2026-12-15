@echo off
setlocal EnableExtensions

rem ============================================================================
rem  Zeo_Acinuz Path Tracer Benchmark V2.01
rem  Multi-Tier ISA, Cache-Ladder & External Telemetry Sweep Harness
rem  Covers:
rem    - Tier 1: Scalar x64 Baseline (D2 128 KB L2, 1080p)
rem    - Tier 2: 128-bit SSE4.2 (D2 128 KB L2, 1080p & 4K)
rem    - Tier 3: 256-bit AVX2 (D3 4 MB L3, 2K & 4K)
rem    - Tier 4: 512-bit AVX-512 / Auto (D3 4 MB L3, 4K)
rem    - Tier 5: 256-bit AVX2 DRAM-Spill (D4 >512 MB, 4.48M tris, 4K)
rem    - Tier 6: V2.0 Official L2 Anchor (Auto D2 4K) & Pure-ALU L1D (Auto D1 4K)
rem
rem  Usage (pure Windows CMD):
rem    tools\telemetry_sweep_v20.bat [--arm64] [--exe <path>] [--4topo] [--watts 85] [--soak 20] [--ramp-ms 160] [--nopause]
rem ============================================================================

set "TOOLS_DIR=%~dp0"
if "%TOOLS_DIR:~-1%"=="\" set "TOOLS_DIR=%TOOLS_DIR:~0,-1%"
cd /d "%TOOLS_DIR%\.."

set "MODE_4TOPO=0"
set "NOPAUSE=0"
set "WATTS_TAG=85W"
set "SOAK_SEC=20"
set "RAMP_MS=160"
set "ARM64=0"
set "EXE="

:parse_args
if "%~1"=="" goto :args_done
if /I "%~1"=="--4topo"   (set "MODE_4TOPO=1" & shift & goto :parse_args)
if /I "%~1"=="--nopause" (set "NOPAUSE=1"    & shift & goto :parse_args)
if /I "%~1"=="--arm64"   (set "ARM64=1"      & shift & goto :parse_args)
if /I "%~1"=="--exe" (
    if "%~2"=="" (
        echo [ERROR] --exe requires a path argument.
        if "%NOPAUSE%"=="0" pause
        exit /b 1
    )
    set "EXE=%~2"
    shift
    shift
    goto :parse_args
)
if /I "%~1"=="--watts" (
    if "%~2"=="" (
        echo [ERROR] --watts requires a wattage argument ^(e.g. 85^).
        if "%NOPAUSE%"=="0" pause
        exit /b 1
    )
    set "W_RAW=%~2"
    shift
    shift
    call :normalize_watts
    goto :parse_args
)
if /I "%~1"=="--soak" (
    if "%~2"=="" (
        echo [ERROR] --soak requires a duration in seconds.
        if "%NOPAUSE%"=="0" pause
        exit /b 1
    )
    set "SOAK_SEC=%~2"
    shift
    shift
    goto :parse_args
)
if /I "%~1"=="--ramp-ms" (
    if "%~2"=="" (
        echo [ERROR] --ramp-ms requires a millisecond value.
        if "%NOPAUSE%"=="0" pause
        exit /b 1
    )
    set "RAMP_MS=%~2"
    shift
    shift
    goto :parse_args
)
echo [WARN] Ignoring unrecognized option: "%~1"
shift
goto :parse_args

:args_done
if not defined EXE (
    if "%ARM64%"=="1" (
        set "EXE=build_win_arm64\ZeoAcinuzPathTracer_V20_ARM64.exe"
    ) else (
        set "EXE=build\ZeoAcinuzPathTracer_V20.exe"
    )
)
if exist "%EXE%" goto :exe_found
if "%ARM64%"=="1" (
    echo [ERROR] "%EXE%" not found! Run build_win_arm64.bat --nopause first.
) else (
    echo [ERROR] "%EXE%" not found! Run build.bat --nopause first.
)
if "%NOPAUSE%"=="0" pause
exit /b 1
:exe_found

set "OUT_DIR=%TOOLS_DIR%\telem_sweep_%WATTS_TAG%_ramp%RAMP_MS%ms"
if not exist "%OUT_DIR%" mkdir "%OUT_DIR%"

set "LOG=%OUT_DIR%\v20_telem_sweep_%WATTS_TAG%_log.txt"
set "CSV=%OUT_DIR%\v20_telem_sweep_%WATTS_TAG%_markers.csv"

echo ======================================================================== > "%LOG%"
echo  Zeo_Acinuz V2.01 - Multi-Tier ISA ^& Telemetry Sweep Apparatus            >> "%LOG%"
echo  PPT: %WATTS_TAG% ^| 4-Topo: %MODE_4TOPO% ^| Soak: %SOAK_SEC%s ^| Ramp: %RAMP_MS%ms >> "%LOG%"
echo  Output : %OUT_DIR%                                                      >> "%LOG%"
echo ======================================================================== >> "%LOG%"
echo profile,topology,isa,detail,res,spp,bounces,bucket,duration_s,ramp_ms,start_date,start_time,end_date,end_time,json_file > "%CSV%"

echo ========================================================================
echo  Zeo_Acinuz V2.01 - Multi-Tier Telemetry Sweep [%WATTS_TAG% ^| Ramp %RAMP_MS%ms]
echo  Start your hardware telemetry CSV logger NOW ^(recommended 200-500 ms poll^).
echo  Output folder: %OUT_DIR%
echo ========================================================================
echo [INFO] Recording 4s baseline idle window for telemetry alignment...
timeout /t 4 /nobreak >nul 2>&1

if "%ARM64%"=="1" goto :sweep_arm64

rem 1. Scalar x64 baseline on L2-resident D2 (1080p)
call :run_case "Tier_Scalar_D2_1080p"   "all" "scalar" "2" "1080p" "16" "6" "auto" "%SOAK_SEC%"
if errorlevel 1 goto :fail

rem 2. 128-bit SSE4.2 + 2-Way Continuous-Refill on L2-resident D2 (1080p)
call :run_case "Tier_SSE42_D2_1080p"    "all" "sse42"  "2" "1080p" "16" "6" "auto" "%SOAK_SEC%"
if errorlevel 1 goto :fail

rem 3. 128-bit SSE4.2 at 4x pixel resolution on L2-resident D2 (4K)
call :run_case "Tier_SSE42_D2_4K"       "all" "sse42"  "2" "4k"    "16" "6" "auto" "%SOAK_SEC%"
if errorlevel 1 goto :fail

rem 4. 256-bit AVX2 8-wide on L3-resident D3 (4 MB LCD, 2K)
call :run_case "Tier_AVX2_D3_2K"        "all" "avx2"   "3" "2k"    "32" "8" "auto" "%SOAK_SEC%"
if errorlevel 1 goto :fail

rem 5. 256-bit AVX2 8-wide sustained soak on L3-resident D3 (4K)
call :run_case "Tier_AVX2_D3_4K"        "all" "avx2"   "3" "4k"    "64" "8" "auto" "%SOAK_SEC%"
if errorlevel 1 goto :fail

rem 6. 512-bit AVX-512 / Auto sustained soak on L3-resident D3 (4K)
call :run_case "Tier_AVX512_D3_4K"      "all" "auto"   "3" "4k"    "64" "8" "auto" "%SOAK_SEC%"
if errorlevel 1 goto :fail

rem 7. 256-bit AVX2 heavy DRAM-spill soak on D4 (4.48M tris, >512 MB working set, 4K)
call :run_case "Tier_AVX2_D4_4K"        "all" "avx2"   "4" "4k"    "32" "8" "auto" "%SOAK_SEC%"
if errorlevel 1 goto :fail

rem 8. V2.0 Official L2-Resident Tier (D2 128 KB LCD, Auto ISA, 4K)
call :run_case "V20_Official_D2_4K"     "all" "auto"   "2" "4k"    "64" "8" "auto" "%SOAK_SEC%"
if errorlevel 1 goto :fail

rem 9. V2.0 Pure-ALU L1D-Resident Tier (D1 32 KB LCD, Auto ISA, 4K)
call :run_case "V20_L1D_PureALU_D1_4K"  "all" "auto"   "1" "4k"    "64" "8" "auto" "%SOAK_SEC%"
if errorlevel 1 goto :fail

if "%MODE_4TOPO%"=="0" goto :finish

echo.
echo ========================================================================
echo  Running --4topo Matrix ^(SMT-OFF / 1C-SMT / 1C-1T^) for Scaling Ratios
echo ========================================================================

for %%M in (nosmt single-core single-thread) do (
    call :run_case "Tier_Scalar_D2_1080p"   "%%M" "scalar" "2" "1080p" "4"  "6" "auto" "0"
    if errorlevel 1 goto :fail
    call :run_case "Tier_SSE42_D2_1080p"    "%%M" "sse42"  "2" "1080p" "8"  "6" "auto" "0"
    if errorlevel 1 goto :fail
    call :run_case "Tier_AVX2_D3_1080p"     "%%M" "avx2"   "3" "1080p" "16" "8" "auto" "0"
    if errorlevel 1 goto :fail
    call :run_case "Tier_AVX512_D3_1080p"   "%%M" "auto"   "3" "1080p" "16" "8" "auto" "0"
    if errorlevel 1 goto :fail
    call :run_case "Tier_AVX2_D4_1080p"     "%%M" "avx2"   "4" "1080p" "8"  "8" "auto" "0"
    if errorlevel 1 goto :fail
    call :run_case "V20_Official_D2_1080p"  "%%M" "auto"   "2" "1080p" "16" "8" "auto" "0"
    if errorlevel 1 goto :fail
    call :run_case "V20_L1D_PureALU_D1_1080p" "%%M" "auto" "1" "1080p" "16" "8" "auto" "0"
    if errorlevel 1 goto :fail
)
goto :finish

:sweep_arm64
call :run_case "Tier_Scalar_D2_1080p"   "all" "scalar" "2" "1080p" "16" "6" "auto" "%SOAK_SEC%"
if errorlevel 1 goto :fail
call :run_case "Tier_NEON_D2_1080p"     "all" "neon"   "2" "1080p" "16" "6" "auto" "%SOAK_SEC%"
if errorlevel 1 goto :fail
call :run_case "Tier_NEON_D2_4K"        "all" "neon"   "2" "4k"    "16" "6" "auto" "%SOAK_SEC%"
if errorlevel 1 goto :fail
call :run_case "Tier_NEON_D3_2K"        "all" "neon"   "3" "2k"    "32" "8" "auto" "%SOAK_SEC%"
if errorlevel 1 goto :fail
call :run_case "Tier_NEON_D3_4K"        "all" "neon"   "3" "4k"    "64" "8" "auto" "%SOAK_SEC%"
if errorlevel 1 goto :fail
call :run_case "Tier_NEON_D4_4K"        "all" "neon"   "4" "4k"    "32" "8" "auto" "%SOAK_SEC%"
if errorlevel 1 goto :fail
call :run_case "V20_Official_D2_4K"     "all" "auto"   "2" "4k"    "64" "8" "auto" "%SOAK_SEC%"
if errorlevel 1 goto :fail
call :run_case "V20_L1D_PureALU_D1_4K"  "all" "auto"   "1" "4k"    "64" "8" "auto" "%SOAK_SEC%"
if errorlevel 1 goto :fail
if "%MODE_4TOPO%"=="0" goto :finish
for %%M in (nosmt single-core single-thread) do (
    call :run_case "Tier_Scalar_D2_1080p"   "%%M" "scalar" "2" "1080p" "4"  "6" "auto" "0"
    if errorlevel 1 goto :fail
    call :run_case "Tier_NEON_D2_1080p"     "%%M" "neon"   "2" "1080p" "8"  "6" "auto" "0"
    if errorlevel 1 goto :fail
    call :run_case "Tier_NEON_D3_1080p"     "%%M" "neon"   "3" "1080p" "16" "8" "auto" "0"
    if errorlevel 1 goto :fail
    call :run_case "Tier_NEON_D4_1080p"     "%%M" "neon"   "4" "1080p" "8"  "8" "auto" "0"
    if errorlevel 1 goto :fail
    call :run_case "V20_Official_D2_1080p"  "%%M" "auto"   "2" "1080p" "16" "8" "auto" "0"
    if errorlevel 1 goto :fail
    call :run_case "V20_L1D_PureALU_D1_1080p" "%%M" "auto" "1" "1080p" "16" "8" "auto" "0"
    if errorlevel 1 goto :fail
)

:finish
echo [INFO] Recording final 4s idle tail for telemetry alignment...
timeout /t 4 /nobreak >nul 2>&1
echo. >> "%LOG%"
certutil -hashfile "%EXE%" SHA256 >> "%LOG%" 2>&1

echo.
echo ========================================================================
echo  V2.01 TELEMETRY SWEEP COMPLETE [%WATTS_TAG% ^| Ramp %RAMP_MS%ms] ^(EXIT=0^)
echo  Log    : %LOG%
echo  Markers: %CSV%
echo  JSONs  : %OUT_DIR%\*.json
echo ========================================================================
if "%NOPAUSE%"=="0" pause
exit /b 0

:normalize_watts
if /I "%W_RAW:~-1%"=="W" set "W_RAW=%W_RAW:~0,-1%"
set "WATTS_TAG=%W_RAW%W"
exit /b 0

:run_case
set "P_NAME=%~1"
set "P_MODE=%~2"
set "P_ISA=%~3"
set "P_DET=%~4"
set "P_RES=%~5"
set "P_SPP=%~6"
set "P_BNC=%~7"
set "P_BKT=%~8"
set "P_DUR=%~9"
set "P_JSON=%OUT_DIR%\%P_NAME%_%P_MODE%.json"

set "S_DATE=%DATE%"
set "S_TIME=%TIME%"
echo.
echo [RUN] %P_NAME% ^| mode=%P_MODE% ^| isa=%P_ISA% ^| D%P_DET% ^| %P_RES% @ %P_SPP%spp %P_BNC%b ^| soak=%P_DUR%s ^| ramp=%RAMP_MS%ms
echo ======================================================================== >> "%LOG%"
echo [MARKER_START] %P_NAME% ^| mode=%P_MODE% ^| %S_DATE% %S_TIME% >> "%LOG%"

"%EXE%" --cli --mode %P_MODE% --isa %P_ISA% --detail %P_DET% --res %P_RES% --spp %P_SPP% --bounces %P_BNC% --bucket %P_BKT% --duration %P_DUR% --ramp-ms %RAMP_MS% --json "%P_JSON%" >> "%LOG%" 2>&1
if errorlevel 1 (
    echo [ERROR] Failed on %P_NAME% ^(%P_MODE%^) - inspect "%LOG%"
    exit /b 1
)

set "E_DATE=%DATE%"
set "E_TIME=%TIME%"
echo [MARKER_END]   %P_NAME% ^| mode=%P_MODE% ^| %E_DATE% %E_TIME% >> "%LOG%"
echo %P_NAME%,%P_MODE%,%P_ISA%,%P_DET%,%P_RES%,%P_SPP%,%P_BNC%,%P_BKT%,%P_DUR%,%RAMP_MS%,%S_DATE%,%S_TIME%,%E_DATE%,%E_TIME%,"%P_JSON%" >> "%CSV%"

timeout /t 4 /nobreak >nul 2>&1
exit /b 0

:fail
echo.
echo ========================================================================
echo  V2.01 TELEMETRY SWEEP FAILED - Inspect %LOG%
echo ========================================================================
if "%NOPAUSE%"=="0" pause
exit /b 1
