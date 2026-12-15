@echo off
setlocal EnableExtensions

rem ============================================================================
rem  Zeo_Acinuz Path Tracer Benchmark V2.01
rem  4-Topology SMT Uplift Compression & Strict-LCD Cache-Tier Matrix
rem
rem  Measures All-Core, No-SMT, Single-Core (1C/SMT), and Single-Thread (1C/1T)
rem  across:
rem    - Strict-LCD Cache Ladder: D1 (32KB L1D), D2 (128KB L2), D3 (4MB L3), D4 (DRAM)
rem    - SIMD Backends          : SSE4.2 (128-bit), AVX2 (256-bit), Auto/AVX-512 (512-bit)
rem
rem  Designed to verify:
rem    1) 2-Way Continuous-Refill single-thread vs. SMT core saturation
rem    2) Empirical D1/D2/D3/D4 scaling ratios for Round 9 final scoring calibration
rem    3) Non-SMT single-thread core saturation (heterogeneous hybrid & wide-core fairness)
rem
rem  Usage (pure Windows CMD):
rem    tools\topo_smt_matrix_v20.bat [--arm64] [--exe <path>] [--quick] [--watts 85] [--ramp-ms 160] [--nopause]
rem ============================================================================

set "TOOLS_DIR=%~dp0"
if "%TOOLS_DIR:~-1%"=="\" set "TOOLS_DIR=%TOOLS_DIR:~0,-1%"
cd /d "%TOOLS_DIR%\.."

set "QUICK=0"
set "NOPAUSE=0"
set "WATTS_TAG=85W"
set "RAMP_MS=160"
set "ARM64=0"
set "EXE="

:parse_args
if "%~1"=="" goto :args_done
if /I "%~1"=="--quick"   (set "QUICK=1"   & shift & goto :parse_args)
if /I "%~1"=="--nopause" (set "NOPAUSE=1" & shift & goto :parse_args)
if /I "%~1"=="--arm64"   (set "ARM64=1"   & shift & goto :parse_args)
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

set "OUT_DIR=%TOOLS_DIR%\topo_smt_%WATTS_TAG%_ramp%RAMP_MS%ms"
if not exist "%OUT_DIR%" mkdir "%OUT_DIR%"

set "LOG=%OUT_DIR%\v20_topo_smt_matrix_%WATTS_TAG%_log.txt"
set "CSV=%OUT_DIR%\v20_topo_smt_matrix_%WATTS_TAG%_markers.csv"

echo ======================================================================== > "%LOG%"
echo  Zeo_Acinuz V2.01 - 4-Topology SMT Compression ^& Cache-Tier Matrix        >> "%LOG%"
echo  PPT: %WATTS_TAG% ^| Quick: %QUICK% ^| Ramp: %RAMP_MS%ms                     >> "%LOG%"
echo  Output : %OUT_DIR%                                                      >> "%LOG%"
echo ======================================================================== >> "%LOG%"
echo label,detail,isa,topology,spp,bounces,ramp_ms,start_date,start_time,end_date,end_time,json_file > "%CSV%"

echo ========================================================================
echo  Zeo_Acinuz V2.01 - 4-Topology SMT Compression Matrix [%WATTS_TAG% ^| Ramp %RAMP_MS%ms]
echo  Output folder: %OUT_DIR%
echo ========================================================================
echo [INFO] Recording 3s baseline idle window...
timeout /t 3 /nobreak >nul 2>&1

rem --- SPP budgets (calibrated so MC runs ~2-6s and 1T runs ~6-15s on a 16-core CPU) ---
set "SPP_MC_D12=64"
set "SPP_ST_D12=16"
set "SPP_MC_D3=48"
set "SPP_ST_D3=12"
set "SPP_MC_D4=24"
set "SPP_ST_D4=4"
if "%QUICK%"=="1" (
    set "SPP_MC_D12=32"
    set "SPP_ST_D12=8"
    set "SPP_MC_D3=24"
    set "SPP_ST_D3=6"
    set "SPP_MC_D4=12"
    set "SPP_ST_D4=2"
)

echo.
if "%ARM64%"=="1" (
    set "SEC1_ISAS=scalar neon"
    set "SEC2_ISA=neon"
    set "SEC3_LBL=Auto/NEON"
    echo [SECTION 1/3] Official D2 ^(128KB L2 LCD^) Across Scalar ^& NEON ^(4 Topologies^)...
) else (
    set "SEC1_ISAS=sse42 avx2 auto"
    set "SEC2_ISA=avx2"
    set "SEC3_LBL=Auto/AVX-512"
    echo [SECTION 1/3] Official D2 ^(128KB L2 LCD^) Across SSE4.2, AVX2 ^& Auto/AVX-512 ^(4 Topologies^)...
)
for %%I in (%SEC1_ISAS%) do (
    call :run_topo "D2_%%I" "2" "%%I" "all"           "%SPP_MC_D12%" "6"
    if errorlevel 1 goto :fail
    call :run_topo "D2_%%I" "2" "%%I" "nosmt"         "%SPP_MC_D12%" "6"
    if errorlevel 1 goto :fail
    call :run_topo "D2_%%I" "2" "%%I" "single-core"   "%SPP_ST_D12%" "6"
    if errorlevel 1 goto :fail
    call :run_topo "D2_%%I" "2" "%%I" "single-thread" "%SPP_ST_D12%" "6"
    if errorlevel 1 goto :fail
)

echo.
echo [SECTION 2/3] Cache-Tier Ladder ^(D1 L1D, D3 L3, D4 DRAM^) on %SEC2_ISA%...
call :run_topo "D1_%SEC2_ISA%" "1" "%SEC2_ISA%" "all"           "%SPP_MC_D12%" "8"
if errorlevel 1 goto :fail
call :run_topo "D1_%SEC2_ISA%" "1" "%SEC2_ISA%" "nosmt"         "%SPP_MC_D12%" "8"
if errorlevel 1 goto :fail
call :run_topo "D1_%SEC2_ISA%" "1" "%SEC2_ISA%" "single-core"   "%SPP_ST_D12%" "8"
if errorlevel 1 goto :fail
call :run_topo "D1_%SEC2_ISA%" "1" "%SEC2_ISA%" "single-thread" "%SPP_ST_D12%" "8"
if errorlevel 1 goto :fail

call :run_topo "D3_%SEC2_ISA%" "3" "%SEC2_ISA%" "all"           "%SPP_MC_D3%"  "8"
if errorlevel 1 goto :fail
call :run_topo "D3_%SEC2_ISA%" "3" "%SEC2_ISA%" "nosmt"         "%SPP_MC_D3%"  "8"
if errorlevel 1 goto :fail
call :run_topo "D3_%SEC2_ISA%" "3" "%SEC2_ISA%" "single-core"   "%SPP_ST_D3%"  "8"
if errorlevel 1 goto :fail
call :run_topo "D3_%SEC2_ISA%" "3" "%SEC2_ISA%" "single-thread" "%SPP_ST_D3%"  "8"
if errorlevel 1 goto :fail

call :run_topo "D4_%SEC2_ISA%" "4" "%SEC2_ISA%" "all"           "%SPP_MC_D4%"  "8"
if errorlevel 1 goto :fail
call :run_topo "D4_%SEC2_ISA%" "4" "%SEC2_ISA%" "nosmt"         "%SPP_MC_D4%"  "8"
if errorlevel 1 goto :fail
call :run_topo "D4_%SEC2_ISA%" "4" "%SEC2_ISA%" "single-core"   "%SPP_ST_D4%"  "8"
if errorlevel 1 goto :fail
call :run_topo "D4_%SEC2_ISA%" "4" "%SEC2_ISA%" "single-thread" "%SPP_ST_D4%"  "8"
if errorlevel 1 goto :fail

echo.
echo [SECTION 3/3] Cache-Tier Ladder ^(D1 L1D, D2 L2, D3 L3, D4 DRAM^) on %SEC3_LBL% ^(8 Bounces^)...
for %%D in (1 2 3 4) do (
    set "CUR_MC=%SPP_MC_D12%"
    set "CUR_ST=%SPP_ST_D12%"
    if "%%D"=="3" (set "CUR_MC=%SPP_MC_D3%" & set "CUR_ST=%SPP_ST_D3%")
    if "%%D"=="4" (set "CUR_MC=%SPP_MC_D4%" & set "CUR_ST=%SPP_ST_D4%")
    call :run_auto_detail "%%D"
    if errorlevel 1 goto :fail
)

echo [INFO] Recording final 3s idle tail...
timeout /t 3 /nobreak >nul 2>&1
echo. >> "%LOG%"
certutil -hashfile "%EXE%" SHA256 >> "%LOG%" 2>&1

echo.
echo ========================================================================
echo  V2.01 4-TOPOLOGY SMT MATRIX COMPLETE [%WATTS_TAG% ^| Ramp %RAMP_MS%ms] ^(EXIT=0^)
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

:run_auto_detail
set "AD_DET=%~1"
call :run_topo "D%AD_DET%_auto_8b" "%AD_DET%" "auto" "all"           "%CUR_MC%" "8"
if errorlevel 1 exit /b 1
call :run_topo "D%AD_DET%_auto_8b" "%AD_DET%" "auto" "nosmt"         "%CUR_MC%" "8"
if errorlevel 1 exit /b 1
call :run_topo "D%AD_DET%_auto_8b" "%AD_DET%" "auto" "single-core"   "%CUR_ST%" "8"
if errorlevel 1 exit /b 1
call :run_topo "D%AD_DET%_auto_8b" "%AD_DET%" "auto" "single-thread" "%CUR_ST%" "8"
if errorlevel 1 exit /b 1
exit /b 0

:run_topo
set "T_LBL=%~1"
set "T_DET=%~2"
set "T_ISA=%~3"
set "T_MODE=%~4"
set "T_SPP=%~5"
set "T_BNC=%~6"
set "T_JSON=%OUT_DIR%\%T_LBL%_%T_MODE%.json"

set "S_DATE=%DATE%"
set "S_TIME=%TIME%"
echo   [RUN] %T_LBL% ^| mode=%T_MODE% ^| D%T_DET% ^| isa=%T_ISA% ^| 1080p @ %T_SPP%spp %T_BNC%b
echo ======================================================================== >> "%LOG%"
echo [MARKER_START] %T_LBL% ^| mode=%T_MODE% ^| %S_DATE% %S_TIME% >> "%LOG%"

"%EXE%" --cli --mode %T_MODE% --isa %T_ISA% --detail %T_DET% --res 1080p --spp %T_SPP% --bounces %T_BNC% --ramp-ms %RAMP_MS% --json "%T_JSON%" >> "%LOG%" 2>&1
if errorlevel 1 (
    echo [ERROR] Failed on %T_LBL% ^(%T_MODE%^) - inspect "%LOG%"
    exit /b 1
)

set "E_DATE=%DATE%"
set "E_TIME=%TIME%"
echo [MARKER_END]   %T_LBL% ^| mode=%T_MODE% ^| %E_DATE% %E_TIME% >> "%LOG%"
echo %T_LBL%,%T_DET%,%T_ISA%,%T_MODE%,%T_SPP%,%T_BNC%,%RAMP_MS%,%S_DATE%,%S_TIME%,%E_DATE%,%E_TIME%,"%T_JSON%" >> "%CSV%"
timeout /t 2 /nobreak >nul 2>&1
exit /b 0

:fail
echo.
echo ========================================================================
echo  V2.01 4-TOPOLOGY SMT MATRIX FAILED - Inspect %LOG%
echo ========================================================================
if "%NOPAUSE%"=="0" pause
exit /b 1
