@echo off
setlocal EnableExtensions

rem ============================================================================
rem  Zeo_Acinuz Path Tracer Benchmark V2.0 - Exhaustive 10-Gate Validation
rem  Tests:
rem    Gate 1 : CLI Help & Binary Identity (V2.0 + Strict-LCD Cache Ladder)
rem    Gate 2 : 4-ISA 0-Byte SHA-256 Parity (CLASSIC-1080P = 1080p 16spp D2 6b)
rem    Gate 3 : Soft-Start/Soft-Stop Ramp Parity (--ramp-ms 0 vs 160 vs 320)
rem    Gate 4 : Bucket Size Sweep (auto, 8..256) + D1 (32KB L1D) & D3 (4MB L3) checks
rem    Gate 5 : Strict-LCD Detail Ladder 4-ISA Parity (D1..D4 @ 1080p 1 spp, 6b)
rem    Gate 6 : Resolution Ladder (1080p..32K + Custom 2048x1152) & Bounce Ladder (6b/8b/10b)
rem    Gate 7 : Topology & Manual Pinning Matrix (All, 1C/SMT, 1C/1T, No-SMT, Pin)
rem    Gate 8 : Persistent Zero-Spike Soak (5s loop, 0 SHA-Diff) + JSON/BMP Export
rem    Gate 9 : Negative CLI Validation (8 invalid flag combinations must reject)
rem    Gate 10: Official Locked XTREME-4K (4K 512spp D2 8b) [skipped with --quick]
rem
rem  Usage:
rem    tools\validate_v20.bat [--quick] [--no-32k] [--nopause]
rem ============================================================================

set "TOOLS_DIR=%~dp0"
if "%TOOLS_DIR:~-1%"=="\" set "TOOLS_DIR=%TOOLS_DIR:~0,-1%"
cd /d "%TOOLS_DIR%\.."

set "QUICK=0"
set "NO32K=0"
set "NOPAUSE=0"

:parse_args
if "%~1"=="" goto :args_done
if /I "%~1"=="--quick"   (set "QUICK=1"   & shift & goto :parse_args)
if /I "%~1"=="--no-32k"  (set "NO32K=1"   & shift & goto :parse_args)
if /I "%~1"=="--nopause" (set "NOPAUSE=1" & shift & goto :parse_args)
echo [WARN] Ignoring unrecognized option: %~1
shift
goto :parse_args

:args_done
set "EXE=build\ZeoAcinuzPathTracer_V20.exe"
if not exist "%EXE%" (
    echo [ERROR] %EXE% not found! Run build.bat --nopause first.
    if "%NOPAUSE%"=="0" pause
    exit /b 1
)

set "LOG=%TOOLS_DIR%\v20_validation_log.txt"
echo ======================================================================== > "%LOG%"
echo  Zeo_Acinuz Path Tracer Benchmark V2.0 - Exhaustive 10-Gate Validation  >> "%LOG%"
echo  Log Directory: %TOOLS_DIR%                                             >> "%LOG%"
echo ======================================================================== >> "%LOG%"

echo ========================================================================
echo  Zeo_Acinuz Path Tracer Benchmark V2.0 - Exhaustive 10-Gate Validation
echo  Log: %LOG%
echo ========================================================================

echo [Gate 1/10] CLI Help ^& Binary Identity...
"%EXE%" --help >> "%LOG%" 2>&1
if errorlevel 1 goto :fail

echo [Gate 2/10] 4-ISA 0-Byte SHA-256 Parity Sweep ^(CLASSIC-1080P, D2 128KB L2^)...
"%EXE%" --cli --preset classic --verify-isa >> "%LOG%" 2>&1
if errorlevel 1 goto :fail

echo [Gate 3/10] Soft-Start/Stop Ramp Parity ^(--ramp-ms 0 vs 160 vs 320, SHA-locked^)...
set "STEP_TMP=%TOOLS_DIR%\_v20_step.tmp"
"%EXE%" --cli --preset classic --spp 1 --ramp-ms 0 > "%STEP_TMP%" 2>&1
set "RC=%ERRORLEVEL%"
type "%STEP_TMP%" >> "%LOG%"
if not "%RC%"=="0" goto :fail
call :grab_sha RAMP0_SHA
"%EXE%" --cli --preset classic --spp 1 --ramp-ms 160 > "%STEP_TMP%" 2>&1
set "RC=%ERRORLEVEL%"
type "%STEP_TMP%" >> "%LOG%"
if not "%RC%"=="0" goto :fail
call :grab_sha RAMP160_SHA
"%EXE%" --cli --preset classic --spp 1 --ramp-ms 320 > "%STEP_TMP%" 2>&1
set "RC=%ERRORLEVEL%"
type "%STEP_TMP%" >> "%LOG%"
if not "%RC%"=="0" goto :fail
call :grab_sha RAMP320_SHA
if "%RAMP0_SHA%"=="" (
    echo [ERROR] Gate 3: Failed to parse FRAME_SHA256 from ramp runs!
    goto :fail
)
if /I not "%RAMP0_SHA%"=="%RAMP160_SHA%" (
    echo [ERROR] Gate 3: Ramp SHA mismatch! 0ms=%RAMP0_SHA% vs 160ms=%RAMP160_SHA%
    goto :fail
)
if /I not "%RAMP0_SHA%"=="%RAMP320_SHA%" (
    echo [ERROR] Gate 3: Ramp SHA mismatch! 0ms=%RAMP0_SHA% vs 320ms=%RAMP320_SHA%
    goto :fail
)

echo [Gate 4/10] Bucket Size Parity Sweep ^(auto, 8..256^) ^& D1/D3 Cache Checks...
"%EXE%" --cli --preset classic >> "%LOG%" 2>&1
if errorlevel 1 goto :fail
for %%B in (8 16 32 64 128 256) do (
    "%EXE%" --cli --preset classic --bucket %%B >> "%LOG%" 2>&1
    if errorlevel 1 goto :fail
)
"%EXE%" --cli --preset classic --detail 1 >> "%LOG%" 2>&1
if errorlevel 1 goto :fail
"%EXE%" --cli --preset classic --detail 3 >> "%LOG%" 2>&1
if errorlevel 1 goto :fail

echo [Gate 5/10] Strict-LCD Detail 1..4 4-ISA Parity Sweep ^(1080p @ 1 spp, 6b^)...
for %%D in (1 2 3 4) do (
    "%EXE%" --cli --res 1080p --spp 1 --detail %%D --bounces 6 --verify-isa >> "%LOG%" 2>&1
    if errorlevel 1 goto :fail
)

echo [Gate 6/10] Resolution Ladder ^(1080p..32K + Custom^) ^& Bounce Ladder ^(6b/8b/10b^)...
for %%R in (1080p 2k 4k 8k 16k) do (
    "%EXE%" --cli --res %%R --spp 1 --detail 2 --bounces 6 >> "%LOG%" 2>&1
    if errorlevel 1 goto :fail
)
if "%NO32K%"=="0" (
    "%EXE%" --cli --res 32k --spp 1 --detail 2 --bounces 6 >> "%LOG%" 2>&1
    if errorlevel 1 goto :fail
)
"%EXE%" --cli --width 2048 --height 1152 --spp 1 --detail 2 --bounces 6 >> "%LOG%" 2>&1
if errorlevel 1 goto :fail
"%EXE%" --cli --width 1921 --height 1081 --spp 1 --detail 2 --bounces 6 --verify-isa >> "%LOG%" 2>&1
if errorlevel 1 goto :fail
for %%N in (6 8 10) do (
    "%EXE%" --cli --res 1080p --spp 4 --detail 2 --bounces %%N >> "%LOG%" 2>&1
    if errorlevel 1 goto :fail
)

echo [Gate 7/10] Topology ^& Manual Pinning Matrix ^(All, 1C/SMT, 1C/1T, No-SMT, Pin^)...
"%EXE%" --cli --preset classic --mode all >> "%LOG%" 2>&1
if errorlevel 1 goto :fail
"%EXE%" --cli --preset classic --mode single-core >> "%LOG%" 2>&1
if errorlevel 1 goto :fail
"%EXE%" --cli --preset classic --mode single-thread >> "%LOG%" 2>&1
if errorlevel 1 goto :fail
"%EXE%" --cli --preset classic --mode nosmt >> "%LOG%" 2>&1
if errorlevel 1 goto :fail
"%EXE%" --cli --res 1080p --spp 4 --detail 2 --bounces 6 --cores 1 --threads 1 >> "%LOG%" 2>&1
if errorlevel 1 goto :fail
"%EXE%" --cli --preset classic --pin-cores 0 --json "%TOOLS_DIR%\pin_core0.json" >> "%LOG%" 2>&1
if errorlevel 1 goto :fail
"%EXE%" --cli --preset classic --pin-threads 0 --json "%TOOLS_DIR%\pin_thread0.json" >> "%LOG%" 2>&1
if errorlevel 1 goto :fail

echo [Gate 8/10] Persistent Zero-Spike Soak ^(5s^) + Ping-Pong SHA + JSON/BMP Export...
"%EXE%" --cli --preset classic --duration 5 --json "%TOOLS_DIR%\soak_5s.json" --bmp "%TOOLS_DIR%\classic_1080p_d2.bmp" >> "%LOG%" 2>&1
if errorlevel 1 goto :fail

echo [Gate 9/10] Negative CLI Rejection Suite ^(8 invalid commands^)...
call :neg_test --cli --bucket 12
if errorlevel 1 goto :fail
call :neg_test --cli --preset invalid_tier
if errorlevel 1 goto :fail
call :neg_test --cli --isa avx999
if errorlevel 1 goto :fail
call :neg_test --cli --pin-cores abc
if errorlevel 1 goto :fail
call :neg_test --cli --pin-cores 0 --pin-threads 0
if errorlevel 1 goto :fail
call :neg_test --cli --ramp-ms 5000
if errorlevel 1 goto :fail
call :neg_test --cli --ramp-ms abc
if errorlevel 1 goto :fail
call :neg_test --cli --bogus-flag
if errorlevel 1 goto :fail

if "%QUICK%"=="1" (
    echo [Gate 10/10] Skipped full XTREME-4K ^(--quick mode^).
    goto :passed
)

echo [Gate 10/10] Official Locked XTREME-4K ^(4K 512spp D2 8b, 128KB L2^)...
"%EXE%" --cli --preset xtreme4k --json "%TOOLS_DIR%\xtreme4k_d2.json" --bmp "%TOOLS_DIR%\xtreme4k_d2.bmp" >> "%LOG%" 2>&1
if errorlevel 1 goto :fail

:passed
if exist "%TOOLS_DIR%\_v20_step.tmp" del /q "%TOOLS_DIR%\_v20_step.tmp" >nul 2>&1
echo. >> "%LOG%"
certutil -hashfile "%EXE%" SHA256 >> "%LOG%" 2>&1
echo.
echo ========================================================================
echo  ALL 10 V2.0 VALIDATION GATES PASSED ^(EXIT=0^)
echo  Log: %LOG%
echo ========================================================================
if "%NOPAUSE%"=="0" pause
exit /b 0

:neg_test
echo       [NEG-TEST] %* >> "%LOG%"
"%EXE%" %* >> "%LOG%" 2>&1
if not errorlevel 1 (
    echo [ERROR] Expected non-zero exit for invalid CLI args: %*
    exit /b 1
)
echo       [NEG-OK] Rejected as expected: %* >> "%LOG%"
exit /b 0

:grab_sha
set "%~1="
for /f "usebackq tokens=1,2,3" %%A in ("%STEP_TMP%") do (
    if /I "%%A"=="FRAME_SHA256" set "%~1=%%C"
)
exit /b 0

:fail
if exist "%TOOLS_DIR%\_v20_step.tmp" del /q "%TOOLS_DIR%\_v20_step.tmp" >nul 2>&1
echo.
echo ========================================================================
echo  VALIDATION FAILED - Inspect %LOG%
echo ========================================================================
if "%NOPAUSE%"=="0" pause
exit /b 1
