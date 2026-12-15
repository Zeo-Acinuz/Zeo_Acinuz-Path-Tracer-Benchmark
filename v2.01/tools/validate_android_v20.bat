@echo off
setlocal EnableExtensions

rem ============================================================================
rem  Zeo_Acinuz Path Tracer Benchmark V2.01 - Master 12-Gate Android CLI Validator
rem  Drives build_arm64\zapt_v20_arm64 on any connected ARM64 Android device
rem  over USB or Wireless ADB (zero phone apps required).
rem
rem  Gates:
rem    Gate  1 : CLI Help (--help & -h) & SoC / Binary Identity
rem    Gate  2 : Cross-ISA 0-Byte Parity (CLASSIC-1080P, Golden SHA) + --isa
rem    Gate  3 : Soft-Start/Stop Ramp Parity (--ramp-ms 0/160/320 + --ramp)
rem    Gate  4 : Bucket Sweep (auto, 8..256 SHA-locked) + D1 & D3 Cache Checks
rem    Gate  5 : Strict-LCD Detail Ladder Cross-ISA Parity (D1..D3 [+ D4 --heavy])
rem    Gate  6 : Resolution Ladder (1080p..4K [+8K --heavy], 2048x1152, odd
rem              1921x1081 ISA) & Full Bounce Ladder (1b, 6b, 8b, 10b, 16b)
rem    Gate  7 : Hybrid Topology & Pinning Matrix (All, 1C/SMT, 1C/1T, No-SMT,
rem              --cores/--threads, --pin-cores 0, range/dedup 0-0,0,
rem              --pin-threads 0, Cluster 4-7 on >=8C - all SHA-locked + JSON)
rem    Gate  8 : 5s Persistent Zero-Spike Soak (--duration & --loop alias) +
rem              Deep Pulled JSON Field & 24-bit BMP Verification
rem    Gate  9 : Comprehensive Negative CLI Rejection Suite (24 invalid commands)
rem    Gate 10 : Full Interactive Menu Walkthrough (6/7/8/o/r/h/9/0 + --menu EOF)
rem              & Built-In C++ Validator (--self-test-quick)
rem    Gate 11 : Interactive Menu Option 4 (Parity Sweep) & Summary .txt Check
rem    Gate 12 : Official Locked XTREME-4K (4K 512spp D2 8b) [skipped w/ --quick]
rem
rem  Usage:
rem    tools\validate_android_v20.bat [--serial <id>] [--quick] [--heavy] [--nopause]
rem ============================================================================

set "TOOLS_DIR=%~dp0"
if "%TOOLS_DIR:~-1%"=="\" set "TOOLS_DIR=%TOOLS_DIR:~0,-1%"
cd /d "%TOOLS_DIR%\.."

set "QUICK=0"
set "HEAVY=0"
set "NOPAUSE=0"

:parse_args
if "%~1"=="" goto :args_done
if /I "%~1"=="--quick"   (set "QUICK=1"   & shift & goto :parse_args)
if /I "%~1"=="--heavy"   (set "HEAVY=1"   & shift & goto :parse_args)
if /I "%~1"=="--nopause" (set "NOPAUSE=1" & shift & goto :parse_args)
if /I "%~1"=="--serial" (
    if "%~2"=="" (
        echo [ERROR] --serial requires an ADB device serial argument.
        if "%NOPAUSE%"=="0" pause
        exit /b 1
    )
    set "ADB_SERIAL=%~2"
    shift
    shift
    goto :parse_args
)
echo [WARN] Ignoring unrecognized option: "%~1"
shift
goto :parse_args

:args_done
call :strip_path ADB
call :strip_path ANDROID_SDK_ROOT
call :strip_path ANDROID_HOME
if not defined ADB (
    if defined ANDROID_SDK_ROOT if exist "%ANDROID_SDK_ROOT%\platform-tools\adb.exe" set "ADB=%ANDROID_SDK_ROOT%\platform-tools\adb.exe"
)
if not defined ADB (
    if defined ANDROID_HOME if exist "%ANDROID_HOME%\platform-tools\adb.exe" set "ADB=%ANDROID_HOME%\platform-tools\adb.exe"
)
if not defined ADB (
    if defined LOCALAPPDATA if exist "%LOCALAPPDATA%\Android\Sdk\platform-tools\adb.exe" set "ADB=%LOCALAPPDATA%\Android\Sdk\platform-tools\adb.exe"
)
if not defined ADB (
    if defined USERPROFILE if exist "%USERPROFILE%\Android\Sdk\platform-tools\adb.exe" set "ADB=%USERPROFILE%\Android\Sdk\platform-tools\adb.exe"
)
if not defined ADB (
    if exist "C:\Android\platform-tools\adb.exe" (
        set "ADB=C:\Android\platform-tools\adb.exe"
    ) else if exist "C:\Android\sdk\platform-tools\adb.exe" (
        set "ADB=C:\Android\sdk\platform-tools\adb.exe"
    ) else (
        set "ADB=adb"
    )
)
if /I "%ADB%"=="adb" (
    where adb >nul 2>&1
    if errorlevel 1 (
        echo [ERROR] adb.exe not found in ANDROID_SDK_ROOT, ANDROID_HOME, LOCALAPPDATA\Android\Sdk, C:\Android, or PATH.
        if "%NOPAUSE%"=="0" pause
        exit /b 1
    )
) else if not exist "%ADB%" (
    echo [ERROR] ADB not found at: "%ADB%"
    if "%NOPAUSE%"=="0" pause
    exit /b 1
)

set "ADB_ARGS="
if defined ADB_SERIAL set "ADB_ARGS=-s "%ADB_SERIAL%""

set "LOCAL_BIN=build_arm64\zapt_v20_arm64"
set "REMOTE_BIN=/data/local/tmp/zapt_v20_arm64"
set "REMOTE_JSON=/data/local/tmp/zapt_val_out.json"
set "REMOTE_BMP=/data/local/tmp/zapt_val_out.bmp"
set "REMOTE_MENU_IN=/data/local/tmp/zapt_menu_in.txt"
set "REMOTE_MENU_JSON=/data/local/tmp/zapt_menu_out.json"
set "REMOTE_MENU_BMP=/data/local/tmp/zapt_menu_out.bmp"
set "REMOTE_SUM=/data/local/tmp/v20_validation_summary.txt"
set "LOG=%TOOLS_DIR%\v20_android_validation_log.txt"
set "STEP_TMP=%TOOLS_DIR%\_adb_step.tmp"
set "PULL_JSON=%TOOLS_DIR%\_adb_pull.json"
set "PULL_BMP=%TOOLS_DIR%\_adb_pull.bmp"
set "LOCAL_MENU_IN=%TOOLS_DIR%\_adb_menu_in.tmp"
set "CANON_CLASSIC=5e341cbdd52efdbfb39b552038ca001548af0e91e7bb04c8c64a9e8947a85191"
set "CANON_4K=591f16e3fe12a3c133309fb99f5cf7434554b536a335d56e376847c495616a4a"

if not exist "%LOCAL_BIN%" (
    echo [ERROR] "%LOCAL_BIN%" not found! Run build_android_arm64.bat first.
    if "%NOPAUSE%"=="0" pause
    exit /b 1
)

echo ======================================================================== > "%LOG%"
echo  Zeo_Acinuz Path Tracer Benchmark V2.01 - Master 12-Gate Android CLI      >> "%LOG%"
echo ======================================================================== >> "%LOG%"

echo ========================================================================
echo  Zeo_Acinuz Path Tracer Benchmark V2.01 - Master 12-Gate Android CLI
echo  Log: %LOG%
echo ========================================================================

echo [Setup] Checking ADB device ^& pushing %LOCAL_BIN%...
if not defined ADB_SERIAL (
    "%ADB%" devices > "%STEP_TMP%" 2>&1
    set "DEV_COUNT=0"
    for /f "usebackq skip=1 tokens=1,2" %%A in ("%STEP_TMP%") do (
        if /i "%%B"=="device" set /a DEV_COUNT+=1
    )
)
if defined ADB_SERIAL goto :setup_get_state
if %DEV_COUNT% EQU 0 (
    echo [ERROR] No authorized ADB device detected. Check USB or Wireless ADB connection.
    type "%STEP_TMP%"
    goto :fail
)
if %DEV_COUNT% GTR 1 (
    echo [ERROR] Multiple ADB devices detected ^(%DEV_COUNT%^). Pass --serial ^<id^> or set ADB_SERIAL.
    type "%STEP_TMP%"
    goto :fail
)

:setup_get_state
"%ADB%" %ADB_ARGS% get-state >> "%LOG%" 2>&1
if errorlevel 1 (
    echo [ERROR] No online ADB device detected. Check USB or Wireless ADB connection.
    "%ADB%" devices
    goto :fail
)
call :cleanup_remote
"%ADB%" %ADB_ARGS% push "%LOCAL_BIN%" "%REMOTE_BIN%" >> "%LOG%" 2>&1
if errorlevel 1 goto :fail
"%ADB%" %ADB_ARGS% shell chmod +x "%REMOTE_BIN%" >> "%LOG%" 2>&1
if errorlevel 1 goto :fail

set "DEV_CPUS=4"
set "RAW_CPUS="
"%ADB%" %ADB_ARGS% shell "nproc | tr -d '\r'" > "%STEP_TMP%" 2>&1
for /f "usebackq tokens=1" %%N in ("%STEP_TMP%") do if not defined RAW_CPUS set "RAW_CPUS=%%N"
set "BAD_CPU="
for /f "delims=0123456789" %%X in ("%RAW_CPUS%") do set "BAD_CPU=%%X"
if defined RAW_CPUS if not defined BAD_CPU (
    set /a DEV_CPUS=%RAW_CPUS%+0 >nul 2>&1
)
if %DEV_CPUS% LSS 1 set "DEV_CPUS=4"
echo [Setup] Device online ^(nproc=%DEV_CPUS%^). Starting 12-Gate Master Suite...

rem --- Gate 1: CLI Help (--help & -h) & SoC / Binary Identity ---
echo [Gate  1/12] CLI Help ^(--help ^& -h^) ^& SoC Identity...
call :run_ok "%REMOTE_BIN% --help"
if errorlevel 1 goto :fail
set "IS_GUEST_VM=0"
findstr /L /C:"GUEST VM" "%STEP_TMP%" >nul 2>&1
if not errorlevel 1 set "IS_GUEST_VM=1"
call :run_ok "%REMOTE_BIN% -h"
if errorlevel 1 goto :fail
findstr /L /C:"Official Locked Presets" "%STEP_TMP%" >nul 2>&1
if errorlevel 1 (
    echo [FAIL] Gate 1: -h help output missing expected usage text!
    goto :fail
)

rem --- Gate 2: Cross-ISA 0-Byte Parity (CLASSIC-1080P) & --isa scalar/auto ---
echo [Gate  2/12] Cross-ISA 0-Byte Parity ^(CLASSIC-1080P^) ^& --isa scalar/auto...
call :run_ok "%REMOTE_BIN% --cli --preset classic --verify-isa"
if errorlevel 1 goto :fail
findstr /L /I /C:"%CANON_CLASSIC%" "%STEP_TMP%" >nul 2>&1
if errorlevel 1 (
    echo [FAIL] Gate 2: CLASSIC-1080P Golden SHA-256 mismatch!
    goto :fail
)
findstr /L /I /C:"0xa13a711672c510e8" "%STEP_TMP%" >nul 2>&1
if errorlevel 1 (
    echo [FAIL] Gate 2: D2 Geometry Hash missing!
    goto :fail
)
call :run_ok "%REMOTE_BIN% --cli --res 1080p --spp 1 --detail 2 --bounces 6 --isa scalar"
if errorlevel 1 goto :fail
call :extract_sha ISA_SCALAR_SHA
call :run_ok "%REMOTE_BIN% --cli --res 1080p --spp 1 --detail 2 --bounces 6 --isa auto"
if errorlevel 1 goto :fail
call :extract_sha ISA_AUTO_SHA
if "%ISA_SCALAR_SHA%"=="" goto :fail
if /I not "%ISA_SCALAR_SHA%"=="%ISA_AUTO_SHA%" (
    echo [FAIL] Gate 2: --isa scalar vs --isa auto SHA mismatch!
    goto :fail
)

rem --- Gate 3: Soft-Start/Stop Ramp Parity (--ramp-ms 0/160/320 + --ramp 80) ---
echo [Gate  3/12] Soft-Start/Stop Ramp Parity ^(--ramp-ms 0/160/320 + --ramp^)...
call :run_ok "%REMOTE_BIN% --cli --res 1080p --spp 1 --detail 2 --bounces 6 --ramp-ms 0"
if errorlevel 1 goto :fail
call :extract_sha RAMP0_SHA
if "%RAMP0_SHA%"=="" goto :fail
call :run_ok "%REMOTE_BIN% --cli --res 1080p --spp 1 --detail 2 --bounces 6 --ramp-ms 160"
if errorlevel 1 goto :fail
call :extract_sha RAMP160_SHA
call :run_ok "%REMOTE_BIN% --cli --res 1080p --spp 1 --detail 2 --bounces 6 --ramp-ms 320"
if errorlevel 1 goto :fail
call :extract_sha RAMP320_SHA
call :run_ok "%REMOTE_BIN% --cli --res 1080p --spp 1 --detail 2 --bounces 6 --ramp 80"
if errorlevel 1 goto :fail
call :extract_sha RAMP80_SHA
if /I not "%RAMP0_SHA%"=="%RAMP160_SHA%" goto :fail_ramp
if /I not "%RAMP0_SHA%"=="%RAMP320_SHA%" goto :fail_ramp
if /I not "%RAMP0_SHA%"=="%RAMP80_SHA%"  goto :fail_ramp

rem --- Gate 4: Bucket Sweep (auto, 8..256 SHA-locked) & D1/D3 Cache Checks ---
echo [Gate  4/12] Bucket Sweep ^(auto, 8..256 SHA-locked^) ^& D1/D3 Cache Checks...
call :run_ok "%REMOTE_BIN% --cli --res 1080p --spp 1 --detail 2 --bounces 6 --bucket auto --ramp-ms 0"
if errorlevel 1 goto :fail
call :check_sha_eq "auto" "%RAMP0_SHA%" "Gate 4 Bucket auto"
if errorlevel 1 goto :fail
for %%B in (8 16 32 64 128 256) do (
    call :run_ok "%REMOTE_BIN% --cli --res 1080p --spp 1 --detail 2 --bounces 6 --bucket %%B --ramp-ms 0"
    if errorlevel 1 goto :fail
    call :check_sha_eq "%%B" "%RAMP0_SHA%" "Gate 4 Bucket %%B"
    if errorlevel 1 goto :fail
)
call :run_ok "%REMOTE_BIN% --cli --res 1080p --spp 1 --detail 1 --bounces 6 --ramp-ms 0"
if errorlevel 1 goto :fail
findstr /L /I /C:"0x87a322b2b9a38fe5" "%STEP_TMP%" >nul 2>&1
if errorlevel 1 (
    echo [FAIL] Gate 4: D1 GeomHash mismatch!
    goto :fail
)
call :run_ok "%REMOTE_BIN% --cli --res 1080p --spp 1 --detail 3 --bounces 6 --ramp-ms 0"
if errorlevel 1 goto :fail
findstr /L /I /C:"0x266d04f74562e7ce" "%STEP_TMP%" >nul 2>&1
if errorlevel 1 (
    echo [FAIL] Gate 4: D3 GeomHash mismatch!
    goto :fail
)

rem --- Gate 5: Strict-LCD Cache Ladder Cross-ISA Parity (D1..D3 [+ D4]) ---
echo [Gate  5/12] Strict-LCD Cache Ladder Cross-ISA Parity ^(D1..D3^)...
for %%D in (1 2 3) do (
    call :run_ok "%REMOTE_BIN% --cli --res 1080p --spp 1 --detail %%D --bounces 6 --verify-isa"
    if errorlevel 1 goto :fail
)
if "%HEAVY%"=="1" (
    echo [Gate  5/12+] Optional --heavy D4 DRAM Spill Cross-ISA Parity ^(1080p 1spp^)...
    call :run_ok "%REMOTE_BIN% --cli --res 1080p --spp 1 --detail 4 --bounces 6 --verify-isa"
    if errorlevel 1 goto :fail
)

rem --- Gate 6: Resolution Ladder (incl. odd 1921x1081 ISA) & Bounces (1..16) ---
echo [Gate  6/12] Resolution Ladder ^(incl. odd 1921x1081 ISA^) ^& Bounces ^(1..16^)...
for %%R in (1080p 2k 4k) do (
    call :run_ok "%REMOTE_BIN% --cli --res %%R --spp 1 --detail 2 --bounces 6 --ramp-ms 0"
    if errorlevel 1 goto :fail
)
if "%HEAVY%"=="1" (
    call :run_ok "%REMOTE_BIN% --cli --res 8k --spp 1 --detail 2 --bounces 6 --ramp-ms 0"
    if errorlevel 1 goto :fail
)
call :run_ok "%REMOTE_BIN% --cli --width 2048 --height 1152 --spp 1 --detail 2 --bounces 6 --ramp-ms 0"
if errorlevel 1 goto :fail
call :run_ok "%REMOTE_BIN% --cli --width 1921 --height 1081 --spp 1 --detail 2 --bounces 6 --verify-isa"
if errorlevel 1 goto :fail
for %%N in (1 6 8 10 16) do (
    call :run_ok "%REMOTE_BIN% --cli --res 1080p --spp 1 --detail 2 --bounces %%N --verify-isa"
    if errorlevel 1 goto :fail
)

rem --- Gate 7: Hybrid Topology & Pinning Matrix (All SHA-locked + JSON) ---
echo [Gate  7/12] Hybrid Topology ^& Affinity Pinning Matrix ^(SHA-locked + JSON^)...
call :run_ok "%REMOTE_BIN% --cli --res 1080p --spp 1 --detail 2 --bounces 6 --mode all --ramp-ms 0"
if errorlevel 1 goto :fail
call :check_sha_eq "all" "%RAMP0_SHA%" "Gate 7 mode all"
if errorlevel 1 goto :fail
call :run_ok "%REMOTE_BIN% --cli --res 1080p --spp 1 --detail 2 --bounces 6 --mode single-core --ramp-ms 0"
if errorlevel 1 goto :fail
call :check_sha_eq "single-core" "%RAMP0_SHA%" "Gate 7 single-core"
if errorlevel 1 goto :fail
call :run_ok "%REMOTE_BIN% --cli --res 1080p --spp 1 --detail 2 --bounces 6 --mode single-thread --ramp-ms 0"
if errorlevel 1 goto :fail
call :check_sha_eq "single-thread" "%RAMP0_SHA%" "Gate 7 single-thread"
if errorlevel 1 goto :fail
call :run_ok "%REMOTE_BIN% --cli --res 1080p --spp 1 --detail 2 --bounces 6 --mode nosmt --ramp-ms 0"
if errorlevel 1 goto :fail
call :check_sha_eq "nosmt" "%RAMP0_SHA%" "Gate 7 nosmt"
if errorlevel 1 goto :fail
call :run_ok "%REMOTE_BIN% --cli --res 1080p --spp 1 --detail 2 --bounces 6 --cores 1 --threads 1 --ramp-ms 0"
if errorlevel 1 goto :fail
call :check_sha_eq "cores=1" "%RAMP0_SHA%" "Gate 7 cores=1 threads=1"
if errorlevel 1 goto :fail
"%ADB%" %ADB_ARGS% shell "rm -f %REMOTE_JSON%" >nul 2>&1
call :run_ok "%REMOTE_BIN% --cli --res 1080p --spp 1 --detail 2 --bounces 6 --pin-cores 0 --ramp-ms 0 --json %REMOTE_JSON%"
if errorlevel 1 goto :fail
call :check_sha_eq "pin-cores 0" "%RAMP0_SHA%" "Gate 7 pin-cores 0"
if errorlevel 1 goto :fail
call :pull_and_check_json "%REMOTE_JSON%" "%RAMP0_SHA%"
if errorlevel 1 goto :fail
call :run_ok "%REMOTE_BIN% --cli --res 1080p --spp 1 --detail 2 --bounces 6 --pin-cores 0-0,0 --ramp-ms 0"
if errorlevel 1 goto :fail
call :check_sha_eq "pin-cores range" "%RAMP0_SHA%" "Gate 7 pin-cores range/dedup"
if errorlevel 1 goto :fail
call :run_ok "%REMOTE_BIN% --cli --res 1080p --spp 1 --detail 2 --bounces 6 --pin-threads 0 --ramp-ms 0"
if errorlevel 1 goto :fail
call :check_sha_eq "pin-threads 0" "%RAMP0_SHA%" "Gate 7 pin-threads 0"
if errorlevel 1 goto :fail
if %DEV_CPUS% GEQ 8 (
    call :run_ok "%REMOTE_BIN% --cli --res 1080p --spp 1 --detail 2 --bounces 6 --pin-cores 4-7 --ramp-ms 0"
    if errorlevel 1 goto :fail
    call :check_sha_eq "pin-cores 4-7" "%RAMP0_SHA%" "Gate 7 cluster 4-7"
    if errorlevel 1 goto :fail
) else (
    call :run_ok "%REMOTE_BIN% --cli --res 1080p --spp 1 --detail 2 --bounces 6 --pin-cores 0-1 --ramp-ms 0"
    if errorlevel 1 goto :fail
    call :check_sha_eq "pin-cores 0-1" "%RAMP0_SHA%" "Gate 7 cluster 0-1"
    if errorlevel 1 goto :fail
)

rem --- Gate 8: 5s Persistent Zero-Spike Soak (--duration & --loop) + JSON/BMP ---
echo [Gate  8/12] 5s Persistent Soak ^(--duration ^& --loop^) + Deep JSON/BMP Checks...
"%ADB%" %ADB_ARGS% shell "rm -f %REMOTE_JSON% %REMOTE_BMP%" >nul 2>&1
call :run_ok "%REMOTE_BIN% --cli --res 1080p --spp 2 --detail 2 --bounces 6 --duration 5 --json %REMOTE_JSON% --bmp %REMOTE_BMP%"
if errorlevel 1 goto :fail
findstr /L /C:"SHA-Diff 0" "%STEP_TMP%" >nul 2>&1
if errorlevel 1 (
    echo [FAIL] Gate 8: Thermal soak reported SHA drift!
    goto :fail
)
call :extract_sha SOAK_SHA
if "%SOAK_SHA%"=="" (
    echo [FAIL] Gate 8: Failed to parse FRAME_SHA256 from 5s soak!
    goto :fail
)
call :pull_and_check_json "%REMOTE_JSON%" "%SOAK_SHA%"
if errorlevel 1 goto :fail
call :pull_and_check_bmp "%REMOTE_BMP%" 6220854
if errorlevel 1 goto :fail

call :run_ok "%REMOTE_BIN% --cli --res 1080p --spp 1 --detail 1 --bounces 6 --loop 2"
if errorlevel 1 goto :fail
findstr /L /C:"SHA-Diff 0" "%STEP_TMP%" >nul 2>&1
if errorlevel 1 (
    echo [FAIL] Gate 8: --loop alias soak reported SHA drift!
    goto :fail
)

rem --- Gate 9: Comprehensive Negative CLI Rejection Suite (24 invalid commands) ---
echo [Gate  9/12] Negative CLI Rejection Suite ^(24 invalid commands^)...
call :run_expect_fail "%REMOTE_BIN% --cli --bucket 12"
if errorlevel 1 goto :fail
call :run_expect_fail "%REMOTE_BIN% --cli --preset invalid_tier"
if errorlevel 1 goto :fail
call :run_expect_fail "%REMOTE_BIN% --cli --isa bogus"
if errorlevel 1 goto :fail
call :run_expect_fail "%REMOTE_BIN% --cli --res 999p"
if errorlevel 1 goto :fail
call :run_expect_fail "%REMOTE_BIN% --cli --width 0"
if errorlevel 1 goto :fail
call :run_expect_fail "%REMOTE_BIN% --cli --height abc"
if errorlevel 1 goto :fail
call :run_expect_fail "%REMOTE_BIN% --cli --mode bogus_mode"
if errorlevel 1 goto :fail
call :run_expect_fail "%REMOTE_BIN% --cli --cores 0"
if errorlevel 1 goto :fail
call :run_expect_fail "%REMOTE_BIN% --cli --threads 0"
if errorlevel 1 goto :fail
call :run_expect_fail "%REMOTE_BIN% --cli --spp 0"
if errorlevel 1 goto :fail
call :run_expect_fail "%REMOTE_BIN% --cli --bounces 17"
if errorlevel 1 goto :fail
call :run_expect_fail "%REMOTE_BIN% --cli --detail 5"
if errorlevel 1 goto :fail
call :run_expect_fail "%REMOTE_BIN% --cli --duration 999999"
if errorlevel 1 goto :fail
call :run_expect_fail "%REMOTE_BIN% --cli --pin-cores abc"
if errorlevel 1 goto :fail
call :run_expect_fail "%REMOTE_BIN% --cli --pin-threads abc"
if errorlevel 1 goto :fail
call :run_expect_fail "%REMOTE_BIN% --cli --pin-cores 999999"
if errorlevel 1 goto :fail
call :run_expect_fail "%REMOTE_BIN% --cli --pin-cores 0 --pin-threads 0"
if errorlevel 1 goto :fail
call :run_expect_fail "%REMOTE_BIN% --cli --ramp-ms 5000"
if errorlevel 1 goto :fail
call :run_expect_fail "%REMOTE_BIN% --cli --ramp-ms abc"
if errorlevel 1 goto :fail
call :run_expect_fail "%REMOTE_BIN% --cli --preset"
if errorlevel 1 goto :fail
call :run_expect_fail "%REMOTE_BIN% --cli --bogus-flag"
if errorlevel 1 goto :fail
call :run_expect_fail "%REMOTE_BIN% --gui"
if errorlevel 1 goto :fail
call :run_expect_fail "%REMOTE_BIN% --gui-selftest"
if errorlevel 1 goto :fail
call :run_expect_fail "%REMOTE_BIN% --gui-selftest-quick"
if errorlevel 1 goto :fail

rem --- Gate 10: Full Interactive Menu Walkthrough + Built-In --self-test-quick ---
echo [Gate 10/12] Full Interactive Menu Walkthrough ^& Built-In --self-test-quick...
(
    echo xyz
    echo r
    echo h
    echo 6
    echo 3
    echo 6
    echo 0
    echo 0
    echo 7
    echo b
    echo 16
    echo 0
    echo 8
    echo 1
    echo 1080p
    echo 2
    echo 1
    echo 3
    echo 6
    echo 4
    echo 1
    echo 5
    echo 0
    echo 6
    echo 0
    echo 0
    echo o
    echo 1
    echo %REMOTE_MENU_JSON%
    echo 2
    echo %REMOTE_MENU_BMP%
    echo 0
    echo 9
    echo 0
) > "%LOCAL_MENU_IN%"
"%ADB%" %ADB_ARGS% shell "rm -f %REMOTE_MENU_JSON% %REMOTE_MENU_BMP% %REMOTE_SUM%" >nul 2>&1
"%ADB%" %ADB_ARGS% push "%LOCAL_MENU_IN%" "%REMOTE_MENU_IN%" >> "%LOG%" 2>&1
if errorlevel 1 goto :fail
"%ADB%" %ADB_ARGS% shell "tr -d '\r' < %REMOTE_MENU_IN% | %REMOTE_BIN%" > "%STEP_TMP%" 2>&1
set "RC=%ERRORLEVEL%"
type "%STEP_TMP%" >> "%LOG%"
if not "%RC%"=="0" goto :fail
findstr /L /C:"FINAL BENCHMARK RESULT" "%STEP_TMP%" >nul 2>&1
if errorlevel 1 (
    echo [FAIL] Gate 10: Interactive menu run missing FINAL BENCHMARK RESULT!
    goto :fail
)
findstr /L /C:"Equivalent CLI:" "%STEP_TMP%" >nul 2>&1
if errorlevel 1 (
    echo [FAIL] Gate 10: Interactive menu run missing Equivalent CLI!
    goto :fail
)
call :extract_sha MENU_SHA
if "%MENU_SHA%"=="" (
    echo [FAIL] Gate 10: Failed to parse FRAME_SHA256 from interactive menu run!
    goto :fail
)
call :pull_and_check_json "%REMOTE_MENU_JSON%" "%MENU_SHA%"
if errorlevel 1 goto :fail
call :pull_and_check_bmp "%REMOTE_MENU_BMP%" 6220854
if errorlevel 1 goto :fail

call :run_ok "printf '' | %REMOTE_BIN% --menu"
if errorlevel 1 goto :fail
call :run_ok "%REMOTE_BIN% --self-test-quick"
if errorlevel 1 goto :fail
findstr /L /C:"ALL 10 GATES PASSED (EXIT=0)" "%STEP_TMP%" >nul 2>&1
if errorlevel 1 (
    echo [FAIL] Gate 10: Built-in --self-test-quick failed on Android!
    goto :fail
)

rem --- Gate 11: Interactive Menu Option 4 (Parity Sweep) & Summary .txt Check ---
echo [Gate 11/12] Interactive Menu Option 4 ^(Parity Sweep^) ^& Summary .txt Check...
call :run_ok "printf '4\n0\n' | %REMOTE_BIN%"
if errorlevel 1 goto :fail
findstr /L /C:"CROSS-ISA PARITY : PASS" "%STEP_TMP%" >nul 2>&1
if errorlevel 1 (
    echo [FAIL] Gate 11: Interactive Menu Option 4 did not report CROSS-ISA PARITY : PASS!
    goto :fail
)
findstr /L /I /C:"%CANON_CLASSIC%" "%STEP_TMP%" >nul 2>&1
if errorlevel 1 (
    echo [FAIL] Gate 11: Interactive Menu Option 4 missing CLASSIC-1080P SHA!
    goto :fail
)
"%ADB%" %ADB_ARGS% shell "test -s %REMOTE_SUM%" >> "%LOG%" 2>&1
if errorlevel 1 (
    echo [FAIL] Gate 11: %REMOTE_SUM% not created by --self-test-quick!
    goto :fail
)

rem --- Gate 12: Official Locked XTREME-4K (skipped with --quick) ---
if "%QUICK%"=="1" (
    echo [Gate 12/12] Skipped full XTREME-4K ^(--quick mode^).
    goto :passed
)
echo [Gate 12/12] Official Locked XTREME-4K ^(4K 512spp D2 8b, 128KB L2^)...
"%ADB%" %ADB_ARGS% shell "rm -f %REMOTE_JSON% %REMOTE_BMP%" >nul 2>&1
call :run_vm_official "%REMOTE_BIN% --cli --preset xtreme4k --json %REMOTE_JSON% --bmp %REMOTE_BMP%"
if errorlevel 1 goto :fail
findstr /L /I /C:"%CANON_4K%" "%STEP_TMP%" >nul 2>&1
if errorlevel 1 (
    echo [FAIL] Gate 12: Canonical XTREME-4K SHA-256 mismatch!
    goto :fail
)
call :pull_and_check_json "%REMOTE_JSON%" "%CANON_4K%" 1
if errorlevel 1 goto :fail
call :pull_and_check_bmp "%REMOTE_BMP%" 24883254
if errorlevel 1 goto :fail

:passed
call :cleanup_remote
if exist "%STEP_TMP%"      del /q "%STEP_TMP%"      >nul 2>&1
if exist "%PULL_JSON%"     del /q "%PULL_JSON%"     >nul 2>&1
if exist "%PULL_BMP%"      del /q "%PULL_BMP%"      >nul 2>&1
if exist "%LOCAL_MENU_IN%" del /q "%LOCAL_MENU_IN%" >nul 2>&1
echo. >> "%LOG%"
certutil -hashfile "%LOCAL_BIN%" SHA256 >> "%LOG%" 2>&1
echo.
echo ========================================================================
echo  [PASS] ALL 12 MASTER ANDROID ARM64 CLI VALIDATION GATES PASSED!
echo  Full log saved to: %LOG%
echo ========================================================================
if "%NOPAUSE%"=="0" pause
exit /b 0

:cleanup_remote
"%ADB%" %ADB_ARGS% shell "rm -f %REMOTE_JSON% %REMOTE_BMP% %REMOTE_MENU_IN% %REMOTE_MENU_JSON% %REMOTE_MENU_BMP% %REMOTE_SUM%" >nul 2>&1
exit /b 0

:run_ok
echo. >> "%LOG%"
echo ^>^>^> "%~1" >> "%LOG%"
"%ADB%" %ADB_ARGS% shell "%~1" > "%STEP_TMP%" 2>&1
set "RC=%ERRORLEVEL%"
type "%STEP_TMP%" >> "%LOG%"
if not "%RC%"=="0" (
    echo [FAIL] Command returned exit code %RC%: "%~1"
    exit /b 1
)
exit /b 0

:run_vm_official
echo. >> "%LOG%"
echo ^>^>^> "%~1" >> "%LOG%"
"%ADB%" %ADB_ARGS% shell "%~1" > "%STEP_TMP%" 2>&1
set "RC=%ERRORLEVEL%"
type "%STEP_TMP%" >> "%LOG%"
if "%IS_GUEST_VM%"=="1" (
    if not "%RC%"=="0" if not "%RC%"=="1" (
        echo [FAIL] Guest VM official command returned unexpected exit code %RC%: "%~1"
        exit /b 1
    )
    exit /b 0
)
if not "%RC%"=="0" (
    echo [FAIL] Command returned exit code %RC%: "%~1"
    exit /b 1
)
exit /b 0

:run_expect_fail
echo. >> "%LOG%"
echo ^>^>^> [EXPECT-FAIL] "%~1" >> "%LOG%"
"%ADB%" %ADB_ARGS% shell "%~1" > "%STEP_TMP%" 2>&1
set "RC=%ERRORLEVEL%"
type "%STEP_TMP%" >> "%LOG%"
if "%RC%"=="0" (
    echo [FAIL] Negative CLI test unexpectedly succeeded: "%~1"
    exit /b 1
)
exit /b 0

:extract_sha
set "%~1="
for /f "usebackq tokens=1,2,3" %%A in ("%STEP_TMP%") do (
    if /I "%%A"=="FRAME_SHA256" set "%~1=%%C"
)
exit /b 0

:check_sha_eq
set "CUR_SHA="
for /f "usebackq tokens=1,2,3" %%A in ("%STEP_TMP%") do (
    if /I "%%A"=="FRAME_SHA256" set "CUR_SHA=%%C"
)
if "%CUR_SHA%"=="" (
    echo [FAIL] %~3 SHA missing ^(empty FRAME_SHA256^)!
    exit /b 1
)
if /I not "%CUR_SHA%"=="%~2" (
    echo [FAIL] %~3 SHA mismatch! Got=%CUR_SHA% Ref=%~2
    exit /b 1
)
exit /b 0

:pull_and_check_json
if exist "%PULL_JSON%" del /q "%PULL_JSON%" >nul 2>&1
"%ADB%" %ADB_ARGS% pull "%~1" "%PULL_JSON%" >> "%LOG%" 2>&1
if errorlevel 1 (echo [FAIL] Failed to pull JSON %~1 & exit /b 1)
if "%~3"=="1" if "%IS_GUEST_VM%"=="1" goto :pull_json_vm_official
findstr /L /c:"\"valid_score\": true" "%PULL_JSON%" >nul 2>&1
if errorlevel 1 (echo [FAIL] JSON missing valid_score=true & exit /b 1)
goto :pull_json_common

:pull_json_vm_official
findstr /L /c:"\"valid_score\": false" "%PULL_JSON%" >nul 2>&1
if errorlevel 1 (echo [FAIL] Guest VM Official JSON expected valid_score=false & exit /b 1)
findstr /L /c:"\"official_status\": \"INVALID RUN (REJECTED)\"" "%PULL_JSON%" >nul 2>&1
if errorlevel 1 (echo [FAIL] Guest VM Official JSON expected INVALID RUN ^(REJECTED^) & exit /b 1)
findstr /L /c:"GUEST VM DETECTED" "%PULL_JSON%" >nul 2>&1
if errorlevel 1 (echo [FAIL] Guest VM Official JSON missing GUEST VM DETECTED reason & exit /b 1)

:pull_json_common
findstr /L /c:"\"sentinel_ok\": true" "%PULL_JSON%" >nul 2>&1
if errorlevel 1 (echo [FAIL] JSON missing sentinel_ok=true & exit /b 1)
findstr /L /c:"63c85c40ff78d8fbcaef60031a402e3a6a602502c70ad3b50c109b6b8fc210ec" "%PULL_JSON%" >nul 2>&1
if errorlevel 1 (echo [FAIL] JSON missing Golden Sentinel SHA & exit /b 1)
findstr /L /c:"\"spot_verify_ok\": true" "%PULL_JSON%" >nul 2>&1
if errorlevel 1 (echo [FAIL] JSON missing spot_verify_ok=true & exit /b 1)
findstr /L /c:"\"sha_mismatches\": 0" "%PULL_JSON%" >nul 2>&1
if errorlevel 1 (echo [FAIL] JSON missing sha_mismatches=0 & exit /b 1)
if not "%~2"=="" (
    findstr /L /I /C:"%~2" "%PULL_JSON%" >nul 2>&1
    if errorlevel 1 (echo [FAIL] JSON missing expected frame SHA %~2 & exit /b 1)
)
exit /b 0

:pull_and_check_bmp
if exist "%PULL_BMP%" del /q "%PULL_BMP%" >nul 2>&1
"%ADB%" %ADB_ARGS% pull "%~1" "%PULL_BMP%" >> "%LOG%" 2>&1
if errorlevel 1 (echo [FAIL] Failed to pull BMP %~1 & exit /b 1)
set "GOT_BMP_SZ=0"
for %%F in ("%PULL_BMP%") do set "GOT_BMP_SZ=%%~zF"
if not "%GOT_BMP_SZ%"=="%~2" (
    echo [FAIL] Pulled BMP size=%GOT_BMP_SZ%, expected %~2
    exit /b 1
)
exit /b 0

:fail_ramp
echo [FAIL] Gate 3: Ramp SHA mismatch! 0ms=%RAMP0_SHA% 80ms=%RAMP80_SHA% 160ms=%RAMP160_SHA% 320ms=%RAMP320_SHA%
goto :fail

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
call :cleanup_remote
if exist "%STEP_TMP%"      del /q "%STEP_TMP%"      >nul 2>&1
if exist "%PULL_JSON%"     del /q "%PULL_JSON%"     >nul 2>&1
if exist "%PULL_BMP%"      del /q "%PULL_BMP%"      >nul 2>&1
if exist "%LOCAL_MENU_IN%" del /q "%LOCAL_MENU_IN%" >nul 2>&1
echo.
echo ========================================================================
echo  [VALIDATION FAILED] Inspect %LOG% for exact failure details.
echo ========================================================================
if "%NOPAUSE%"=="0" pause
exit /b 1
