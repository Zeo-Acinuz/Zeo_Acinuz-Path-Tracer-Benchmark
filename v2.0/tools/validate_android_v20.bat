@echo off
setlocal EnableExtensions

rem ============================================================================
rem  Zeo_Acinuz Path Tracer Benchmark V2.0 - Universal Android ADB 7-Gate Suite
rem  Drives build_arm64\zapt_v20_arm64 on any connected ARM64 Android device
rem  over USB or Wireless ADB (zero phone apps required).
rem
rem  Gates:
rem    Gate 1 : CLI Help, SoC Identity & Official CLASSIC-1080P ISA Parity
rem    Gate 2 : Ramp Parity (--ramp-ms 0 vs 160, SHA-locked) + 10s Thermal Soak
rem    Gate 3 : All 6 Bucket Sizes (8, 16, 32, 64, 128, 256 - SHA-locked)
rem    Gate 4 : Strict-LCD Cache Ladder ISA Parity (D1, D2, D3 [+ D4 w/ --heavy])
rem    Gate 5 : Bounce Depth ISA Parity (1b, 6b, 8b, 10b)
rem    Gate 6 : Hybrid Topology & Core Pinning (All, 1T, Prime Core 0, Cluster)
rem    Gate 7 : JSON Export Verification & 6 Negative CLI Rejection Checks
rem
rem  Usage:
rem    tools\validate_android_v20.bat [--heavy] [--nopause]
rem ============================================================================

set "TOOLS_DIR=%~dp0"
if "%TOOLS_DIR:~-1%"=="\" set "TOOLS_DIR=%TOOLS_DIR:~0,-1%"
cd /d "%TOOLS_DIR%\.."

set "HEAVY=0"
set "NOPAUSE=0"

:parse_args
if "%~1"=="" goto :args_done
if /I "%~1"=="--heavy"   (set "HEAVY=1"   & shift & goto :parse_args)
if /I "%~1"=="--nopause" (set "NOPAUSE=1" & shift & goto :parse_args)
echo [WARN] Ignoring unrecognized option: %~1
shift
goto :parse_args

:args_done
if not defined ADB set "ADB=C:\Android\platform-tools\adb.exe"
if not exist "%ADB%" set "ADB=adb"

set "LOCAL_BIN=build_arm64\zapt_v20_arm64"
set "REMOTE_BIN=/data/local/tmp/zapt_v20_arm64"
set "REMOTE_JSON=/data/local/tmp/zapt_val_out.json"
set "LOG=%TOOLS_DIR%\v20_android_validation_log.txt"
set "TMP=%TOOLS_DIR%\_adb_step.tmp"

if not exist "%LOCAL_BIN%" (
    echo [ERROR] %LOCAL_BIN% not found! Run build_android_arm64.bat first.
    if "%NOPAUSE%"=="0" pause
    exit /b 1
)

echo ======================================================================== > "%LOG%"
echo  Zeo_Acinuz Path Tracer Benchmark V2.0 - Android ARM64 7-Gate Suite     >> "%LOG%"
echo ======================================================================== >> "%LOG%"

echo ========================================================================
echo  Zeo_Acinuz Path Tracer Benchmark V2.0 - Android ARM64 7-Gate Suite
echo  Log: %LOG%
echo ========================================================================

echo [Setup] Checking ADB device ^& pushing %LOCAL_BIN%...
"%ADB%" get-state >> "%LOG%" 2>&1
if errorlevel 1 (
    echo [ERROR] No online ADB device detected. Check USB or Wireless ADB connection.
    "%ADB%" devices
    if "%NOPAUSE%"=="0" pause
    exit /b 1
)
"%ADB%" push "%LOCAL_BIN%" "%REMOTE_BIN%" >> "%LOG%" 2>&1
if errorlevel 1 goto :fail
"%ADB%" shell chmod +x "%REMOTE_BIN%" >> "%LOG%" 2>&1
if errorlevel 1 goto :fail

set "DEV_CPUS=4"
for /f "usebackq tokens=1" %%N in (`"%ADB%" shell nproc`) do set "DEV_CPUS=%%N"
echo [Setup] Device online (nproc=%DEV_CPUS%). Starting 7-Gate Suite...

rem ----------------------------------------------------------------------------
rem  Gate 1: CLI Help, SoC Identity & Official CLASSIC-1080P ISA Parity
rem ----------------------------------------------------------------------------
echo [Gate 1/7] CLI Help ^& Official CLASSIC-1080P ISA Parity ^(Scalar == NEON[/SVE]^)...
call :run_ok "%REMOTE_BIN% --help"
if errorlevel 1 goto :fail
call :run_ok "%REMOTE_BIN% --cli --preset classic --verify-isa"
if errorlevel 1 goto :fail
findstr /C:"5e341cbdd52efdbfb39b552038ca001548af0e91e7bb04c8c64a9e8947a85191" "%TMP%" >nul
if errorlevel 1 (
    echo [FAIL] Gate 1: CLASSIC-1080P Golden SHA-256 mismatch!
    goto :fail
)

rem ----------------------------------------------------------------------------
rem  Gate 2: Ramp Parity (--ramp-ms 0 vs 160) + 10s Multi-Pass Thermal Soak
rem ----------------------------------------------------------------------------
echo [Gate 2/7] Ramp Parity ^(--ramp-ms 0 vs 160^) ^& 10s Thermal Soak...
call :run_ok "%REMOTE_BIN% --cli --res 1080p --spp 1 --detail 2 --bounces 6 --ramp-ms 0"
if errorlevel 1 goto :fail
call :extract_sha RAMP0_SHA
if "%RAMP0_SHA%"=="" goto :fail

call :run_ok "%REMOTE_BIN% --cli --res 1080p --spp 1 --detail 2 --bounces 6 --ramp-ms 160"
if errorlevel 1 goto :fail
call :extract_sha RAMP160_SHA
if /I not "%RAMP0_SHA%"=="%RAMP160_SHA%" (
    echo [FAIL] Gate 2: Ramp SHA mismatch! 0ms=%RAMP0_SHA% vs 160ms=%RAMP160_SHA%
    goto :fail
)

call :run_ok "%REMOTE_BIN% --cli --res 1080p --spp 2 --detail 2 --bounces 6 --duration 10"
if errorlevel 1 goto :fail
findstr /C:"SHA-Diff 0" "%TMP%" >nul
if errorlevel 1 (
    echo [FAIL] Gate 2: Thermal soak reported SHA drift!
    goto :fail
)

rem ----------------------------------------------------------------------------
rem  Gate 3: All 6 Bucket Sizes (8, 16, 32, 64, 128, 256) - Exact SHA Lock
rem ----------------------------------------------------------------------------
echo [Gate 3/7] Bucket Size Parity Sweep ^(8, 16, 32, 64, 128, 256^)...
set "BKT_REF_SHA=%RAMP0_SHA%"
for %%B in (8 16 32 64 128 256) do (
    call :run_ok "%REMOTE_BIN% --cli --res 1080p --spp 1 --detail 2 --bounces 6 --bucket %%B --ramp-ms 0"
    if errorlevel 1 goto :fail
    call :check_sha_eq "%%B" "%BKT_REF_SHA%"
    if errorlevel 1 goto :fail
)

rem ----------------------------------------------------------------------------
rem  Gate 4: Strict-LCD Cache Ladder ISA Parity (D1, D2, D3 [+ D4 w/ --heavy])
rem ----------------------------------------------------------------------------
echo [Gate 4/7] Strict-LCD Cache Ladder ISA Parity ^(D1, D2, D3^)...
for %%D in (1 2 3) do (
    call :run_ok "%REMOTE_BIN% --cli --res 1080p --spp 1 --detail %%D --bounces 6 --verify-isa"
    if errorlevel 1 goto :fail
)
if "%HEAVY%"=="1" (
    echo [Gate 4/7+] Optional --heavy D4 DRAM Spill ISA Parity ^(1080p 1spp^)...
    call :run_ok "%REMOTE_BIN% --cli --res 1080p --spp 1 --detail 4 --bounces 6 --verify-isa"
    if errorlevel 1 goto :fail
)

rem ----------------------------------------------------------------------------
rem  Gate 5: Bounce Depth ISA Parity (1b, 6b, 8b, 10b)
rem ----------------------------------------------------------------------------
echo [Gate 5/7] Bounce Depth ISA Parity ^(1b, 6b, 8b, 10b^)...
for %%N in (1 6 8 10) do (
    call :run_ok "%REMOTE_BIN% --cli --res 1080p --spp 1 --detail 2 --bounces %%N --verify-isa"
    if errorlevel 1 goto :fail
)

rem ----------------------------------------------------------------------------
rem  Gate 6: Hybrid Topology & Affinity Pinning
rem ----------------------------------------------------------------------------
echo [Gate 6/7] Hybrid Topology ^& Affinity Pinning ^(All, 1T, Prime 0, Cluster^)...
call :run_ok "%REMOTE_BIN% --cli --res 1080p --spp 1 --detail 2 --bounces 6 --mode all --ramp-ms 0"
if errorlevel 1 goto :fail
call :run_ok "%REMOTE_BIN% --cli --res 1080p --spp 1 --detail 2 --bounces 6 --mode single-thread --ramp-ms 0"
if errorlevel 1 goto :fail
call :run_ok "%REMOTE_BIN% --cli --res 1080p --spp 1 --detail 2 --bounces 6 --pin-cores 0 --verify-isa"
if errorlevel 1 goto :fail
if %DEV_CPUS% GEQ 8 (
    call :run_ok "%REMOTE_BIN% --cli --res 1080p --spp 1 --detail 2 --bounces 6 --pin-cores 4-7 --ramp-ms 0"
    if errorlevel 1 goto :fail
) else (
    call :run_ok "%REMOTE_BIN% --cli --res 1080p --spp 1 --detail 2 --bounces 6 --pin-cores 0-1 --ramp-ms 0"
    if errorlevel 1 goto :fail
)

rem ----------------------------------------------------------------------------
rem  Gate 7: JSON Export & Negative CLI Rejection Checks
rem ----------------------------------------------------------------------------
echo [Gate 7/7] JSON Export ^& Negative CLI Rejection Checks...
call :run_ok "%REMOTE_BIN% --cli --res 1080p --spp 1 --detail 2 --bounces 6 --ramp-ms 0 --json %REMOTE_JSON%"
if errorlevel 1 goto :fail
"%ADB%" shell "test -s %REMOTE_JSON%" >> "%LOG%" 2>&1
if errorlevel 1 (
    echo [FAIL] Gate 7: JSON file missing or empty on device!
    goto :fail
)
"%ADB%" shell "rm -f %REMOTE_JSON%" >nul 2>&1

call :run_expect_fail "%REMOTE_BIN% --cli --bucket 12"
if errorlevel 1 goto :fail
call :run_expect_fail "%REMOTE_BIN% --cli --pin-cores 999"
if errorlevel 1 goto :fail
call :run_expect_fail "%REMOTE_BIN% --cli --detail 9"
if errorlevel 1 goto :fail
call :run_expect_fail "%REMOTE_BIN% --cli --bounces 99"
if errorlevel 1 goto :fail
call :run_expect_fail "%REMOTE_BIN% --cli --pin-cores 0 --pin-threads 0"
if errorlevel 1 goto :fail
call :run_expect_fail "%REMOTE_BIN% --cli --isa bogus"
if errorlevel 1 goto :fail

if exist "%TMP%" del /q "%TMP%" >nul 2>&1
echo.
echo ========================================================================
echo  [PASS] ALL 7 ANDROID ARM64 VALIDATION GATES PASSED (0-BYTE PARITY)!
echo  Full log saved to: %LOG%
echo ========================================================================
if "%NOPAUSE%"=="0" pause
exit /b 0

:run_ok
echo. >> "%LOG%"
echo ^>^>^> %~1 >> "%LOG%"
"%ADB%" shell "%~1" > "%TMP%" 2>&1
set "RC=%ERRORLEVEL%"
type "%TMP%" >> "%LOG%"
if not "%RC%"=="0" (
    echo [FAIL] Command returned exit code %RC%: %~1
    exit /b 1
)
exit /b 0

:run_expect_fail
echo. >> "%LOG%"
echo ^>^>^> [EXPECT-FAIL] %~1 >> "%LOG%"
"%ADB%" shell "%~1" > "%TMP%" 2>&1
set "RC=%ERRORLEVEL%"
type "%TMP%" >> "%LOG%"
if "%RC%"=="0" (
    echo [FAIL] Negative CLI test unexpectedly succeeded: %~1
    exit /b 1
)
exit /b 0

:extract_sha
set "%~1="
for /f "tokens=3" %%S in ('findstr /B /C:"FRAME_SHA256" "%TMP%"') do set "%~1=%%S"
exit /b 0

:check_sha_eq
set "CUR_BKT_SHA="
for /f "tokens=3" %%S in ('findstr /B /C:"FRAME_SHA256" "%TMP%"') do set "CUR_BKT_SHA=%%S"
if /I not "%CUR_BKT_SHA%"=="%~2" (
    echo [FAIL] Gate 3: Bucket %~1 SHA mismatch! Got=%CUR_BKT_SHA% Ref=%~2
    exit /b 1
)
exit /b 0

:fail
if exist "%TMP%" del /q "%TMP%" >nul 2>&1
echo.
echo ========================================================================
echo  [VALIDATION FAILED] Inspect %LOG% for exact failure details.
echo ========================================================================
if "%NOPAUSE%"=="0" pause
exit /b 1
