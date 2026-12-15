@echo off
setlocal EnableExtensions

rem ============================================================================
rem  Zeo_Acinuz Path Tracer Benchmark V2.01 - Master 12-Gate Windows Validator
rem  Supports: Windows x86-64 (4-ISA + Win32 GUI) & Windows ARM64 (NEON + GUI)
rem
rem  Gates:
rem    Gate  1 : CLI Help (--help & -h) & Binary Identity
rem    Gate  2 : Cross-ISA 0-Byte Parity (CLASSIC-1080P, Golden SHA) + --isa
rem    Gate  3 : Soft-Start/Stop Ramp Parity (--ramp-ms 0/160/320 + --ramp)
rem    Gate  4 : Bucket Sweep (auto, 8..256 SHA-locked) + D1 & D3 Cache Checks
rem    Gate  5 : Strict-LCD Detail Ladder Cross-ISA Parity (D1..D4 @ 1080p 1spp)
rem    Gate  6 : Resolution Ladder (1080p..32K, 2048x1152, odd 1921x1081 ISA) &
rem              Full Bounce Ladder (1b, 6b, 8b, 10b, 16b)
rem    Gate  7 : Topology & Manual Pinning Matrix (All, 1C/SMT, 1C/1T, No-SMT,
rem              --cores/--threads, --pin-cores, range/dedup, --pin-threads, SHA-locked)
rem    Gate  8 : 5s Persistent Zero-Spike Soak (--duration & --loop alias) +
rem              Deep JSON Field & 24-bit BMP Verification
rem    Gate  9 : Comprehensive Negative CLI Rejection Suite (21 invalid commands)
rem    Gate 10 : Full Interactive Menu Walkthrough (--menu: 6/7/8/o/r/h/9/0) +
rem              Built-In C++ Validator (--self-test-quick)
rem    Gate 11 : Native Win32 GUI Automated 10-Gate Self-Test (--gui-selftest-quick
rem              or --gui-selftest; exercises all 23 HWNDs, Verify All ISAs,
rem              Copy Report clipboard, cancel lockout, soak & export)
rem              [skip with --no-gui on headless CI]
rem    Gate 12 : Official Locked XTREME-4K (4K 512spp D2 8b) [skipped w/ --quick]
rem
rem  Usage:
rem    tools\validate_v20.bat [--arm64] [--exe <path>] [--quick] [--no-32k]
rem                           [--no-gui] [--nopause]
rem ============================================================================

set "TOOLS_DIR=%~dp0"
if "%TOOLS_DIR:~-1%"=="\" set "TOOLS_DIR=%TOOLS_DIR:~0,-1%"
cd /d "%TOOLS_DIR%\.."

set "QUICK=0"
set "NO32K=0"
set "NOGUI=0"
set "NOPAUSE=0"
set "ARM64=0"
set "EXE="

:parse_args
if "%~1"=="" goto :args_done
if /I "%~1"=="--quick"   (set "QUICK=1"   & shift & goto :parse_args)
if /I "%~1"=="--no-32k"  (set "NO32K=1"   & shift & goto :parse_args)
if /I "%~1"=="--no-gui"  (set "NOGUI=1"   & shift & goto :parse_args)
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

if "%ARM64%"=="1" (
    set "LOG=%TOOLS_DIR%\v20_win_arm64_validation_log.txt"
) else (
    set "LOG=%TOOLS_DIR%\v20_validation_log.txt"
)
set "STEP_TMP=%TOOLS_DIR%\_v20_step.tmp"
set "MENU_IN=%TOOLS_DIR%\_v20_menu_in.tmp"
set "CANON_CLASSIC=5e341cbdd52efdbfb39b552038ca001548af0e91e7bb04c8c64a9e8947a85191"
set "CANON_4K=591f16e3fe12a3c133309fb99f5cf7434554b536a335d56e376847c495616a4a"

echo ======================================================================== > "%LOG%"
echo  Zeo_Acinuz Path Tracer Benchmark V2.01 - Master 12-Gate Validation       >> "%LOG%"
echo  Binary       : %EXE%                                                   >> "%LOG%"
echo  Log Directory: %TOOLS_DIR%                                             >> "%LOG%"
echo ======================================================================== >> "%LOG%"

echo ========================================================================
echo  Zeo_Acinuz Path Tracer Benchmark V2.01 - Master 12-Gate Windows Validator
echo  Binary: %EXE%
echo  Log   : %LOG%
echo ========================================================================

rem --- Gate 1: CLI Help (--help & -h) & Binary Identity ---
echo [Gate  1/12] CLI Help ^(--help ^& -h^) ^& Binary Identity...
call :run_step "%EXE%" --help
if errorlevel 1 goto :fail
set "IS_GUEST_VM=0"
findstr /L /c:"GUEST VM" "%STEP_TMP%" >nul 2>&1
if not errorlevel 1 set "IS_GUEST_VM=1"
call :run_step "%EXE%" -h
if errorlevel 1 goto :fail
findstr /L /c:"Official Locked Presets" "%STEP_TMP%" >nul 2>&1
if errorlevel 1 (
    echo [ERROR] Gate 1: -h help output missing expected usage text!
    goto :fail
)

rem --- Gate 2: Cross-ISA 0-Byte Parity + --isa scalar/auto ---
echo [Gate  2/12] Cross-ISA 0-Byte Parity ^(CLASSIC-1080P^) ^& --isa scalar/auto...
call :run_step "%EXE%" --cli --preset classic --verify-isa
if errorlevel 1 goto :fail
findstr /L /i /c:"%CANON_CLASSIC%" "%STEP_TMP%" >nul 2>&1
if errorlevel 1 (
    echo [ERROR] Gate 2: Canonical CLASSIC-1080P SHA-256 missing!
    goto :fail
)
findstr /L /i /c:"0xa13a711672c510e8" "%STEP_TMP%" >nul 2>&1
if errorlevel 1 (
    echo [ERROR] Gate 2: D2 Geometry Hash missing!
    goto :fail
)
call :run_step "%EXE%" --cli --res 1080p --spp 1 --detail 2 --bounces 6 --isa scalar
if errorlevel 1 goto :fail
call :grab_sha ISA_SCALAR_SHA
call :run_step "%EXE%" --cli --res 1080p --spp 1 --detail 2 --bounces 6 --isa auto
if errorlevel 1 goto :fail
call :grab_sha ISA_AUTO_SHA
if "%ISA_SCALAR_SHA%"=="" goto :fail
if /I not "%ISA_SCALAR_SHA%"=="%ISA_AUTO_SHA%" (
    echo [ERROR] Gate 2: --isa scalar vs --isa auto SHA mismatch!
    goto :fail
)

rem --- Gate 3: Soft-Start/Stop Ramp Parity (--ramp-ms 0/160/320 + --ramp) ---
echo [Gate  3/12] Soft-Start/Stop Ramp Parity ^(--ramp-ms 0/160/320 + --ramp^)...
call :run_step "%EXE%" --cli --preset classic --spp 1 --ramp-ms 0
if errorlevel 1 goto :fail
call :grab_sha RAMP0_SHA
call :run_step "%EXE%" --cli --preset classic --spp 1 --ramp-ms 160
if errorlevel 1 goto :fail
call :grab_sha RAMP160_SHA
call :run_step "%EXE%" --cli --preset classic --spp 1 --ramp-ms 320
if errorlevel 1 goto :fail
call :grab_sha RAMP320_SHA
call :run_step "%EXE%" --cli --preset classic --spp 1 --ramp 80
if errorlevel 1 goto :fail
call :grab_sha RAMP80_SHA
if "%RAMP0_SHA%"=="" (
    echo [ERROR] Gate 3: Failed to parse FRAME_SHA256 from ramp runs!
    goto :fail
)
if /I not "%RAMP0_SHA%"=="%RAMP160_SHA%" goto :fail_ramp
if /I not "%RAMP0_SHA%"=="%RAMP320_SHA%" goto :fail_ramp
if /I not "%RAMP0_SHA%"=="%RAMP80_SHA%"  goto :fail_ramp

rem --- Gate 4: Bucket Sweep (auto, 8..256 SHA-locked) + D1 & D3 ---
echo [Gate  4/12] Bucket Sweep ^(auto, 8..256 SHA-locked^) ^& D1/D3 Cache Checks...
call :run_step "%EXE%" --cli --preset classic --spp 1 --bucket auto
if errorlevel 1 goto :fail
call :grab_sha BKT_REF_SHA
if "%BKT_REF_SHA%"=="" goto :fail
for %%B in (8 16 32 64 128 256) do (
    call :run_step "%EXE%" --cli --preset classic --spp 1 --bucket %%B
    if errorlevel 1 goto :fail
    call :grab_sha BKT_CUR_SHA
    call :check_eq_sha BKT_CUR_SHA "%BKT_REF_SHA%" "Gate 4 Bucket %%B"
    if errorlevel 1 goto :fail
)
call :run_step "%EXE%" --cli --preset classic --spp 1 --detail 1
if errorlevel 1 goto :fail
findstr /L /i /c:"0x87a322b2b9a38fe5" "%STEP_TMP%" >nul 2>&1
if errorlevel 1 (
    echo [ERROR] Gate 4: D1 GeomHash mismatch!
    goto :fail
)
call :run_step "%EXE%" --cli --preset classic --spp 1 --detail 3
if errorlevel 1 goto :fail
findstr /L /i /c:"0x266d04f74562e7ce" "%STEP_TMP%" >nul 2>&1
if errorlevel 1 (
    echo [ERROR] Gate 4: D3 GeomHash mismatch!
    goto :fail
)

rem --- Gate 5: Strict-LCD Detail 1..4 Cross-ISA Parity ---
echo [Gate  5/12] Strict-LCD Detail 1..4 Cross-ISA Parity ^(1080p @ 1 spp, 6b^)...
for %%D in (1 2 3 4) do (
    call :run_step "%EXE%" --cli --res 1080p --spp 1 --detail %%D --bounces 6 --verify-isa
    if errorlevel 1 goto :fail
)

rem --- Gate 6: Resolution Ladder (1080p..32K + odd 1921x1081) & Bounces (1..16) ---
echo [Gate  6/12] Resolution Ladder ^(incl. odd 1921x1081 ISA^) ^& Bounces ^(1..16^)...
for %%R in (1080p 2k 4k 8k 16k) do (
    call :run_step "%EXE%" --cli --res %%R --spp 1 --detail 2 --bounces 6
    if errorlevel 1 goto :fail
)
if "%NO32K%"=="0" (
    call :run_step "%EXE%" --cli --res 32k --spp 1 --detail 2 --bounces 6
    if errorlevel 1 goto :fail
)
call :run_step "%EXE%" --cli --width 2048 --height 1152 --spp 1 --detail 2 --bounces 6
if errorlevel 1 goto :fail
call :run_step "%EXE%" --cli --width 1921 --height 1081 --spp 1 --detail 2 --bounces 6 --verify-isa
if errorlevel 1 goto :fail
for %%N in (1 6 8 10 16) do (
    call :run_step "%EXE%" --cli --res 1080p --spp 2 --detail 2 --bounces %%N
    if errorlevel 1 goto :fail
)

rem --- Gate 7: Topology & Manual Pinning Matrix (SHA-locked + JSON check) ---
echo [Gate  7/12] Topology ^& Manual Pinning Matrix ^(SHA-locked + JSON^)...
call :run_step "%EXE%" --cli --res 1080p --spp 2 --detail 2 --bounces 6 --mode all
if errorlevel 1 goto :fail
call :grab_sha ALL_SHA
if "%ALL_SHA%"=="" goto :fail
call :run_step "%EXE%" --cli --res 1080p --spp 2 --detail 2 --bounces 6 --mode single-core
if errorlevel 1 goto :fail
call :grab_sha CUR_SHA
call :check_eq_sha CUR_SHA "%ALL_SHA%" "Gate 7 single-core"
if errorlevel 1 goto :fail
call :run_step "%EXE%" --cli --res 1080p --spp 2 --detail 2 --bounces 6 --mode single-thread
if errorlevel 1 goto :fail
call :grab_sha CUR_SHA
call :check_eq_sha CUR_SHA "%ALL_SHA%" "Gate 7 single-thread"
if errorlevel 1 goto :fail
call :run_step "%EXE%" --cli --res 1080p --spp 2 --detail 2 --bounces 6 --mode nosmt
if errorlevel 1 goto :fail
call :grab_sha CUR_SHA
call :check_eq_sha CUR_SHA "%ALL_SHA%" "Gate 7 nosmt"
if errorlevel 1 goto :fail
call :run_step "%EXE%" --cli --res 1080p --spp 2 --detail 2 --bounces 6 --cores 1 --threads 1
if errorlevel 1 goto :fail
call :grab_sha CUR_SHA
call :check_eq_sha CUR_SHA "%ALL_SHA%" "Gate 7 cores=1 threads=1"
if errorlevel 1 goto :fail
if exist "%TOOLS_DIR%\pin_core0.json" del /q "%TOOLS_DIR%\pin_core0.json" >nul 2>&1
call :run_step "%EXE%" --cli --res 1080p --spp 2 --detail 2 --bounces 6 --pin-cores 0 --json "%TOOLS_DIR%\pin_core0.json"
if errorlevel 1 goto :fail
call :grab_sha CUR_SHA
call :check_eq_sha CUR_SHA "%ALL_SHA%" "Gate 7 pin-cores 0"
if errorlevel 1 goto :fail
call :check_json "%TOOLS_DIR%\pin_core0.json" "%ALL_SHA%"
if errorlevel 1 goto :fail
call :run_step "%EXE%" --cli --res 1080p --spp 2 --detail 2 --bounces 6 --pin-cores 0-0,0
if errorlevel 1 goto :fail
call :grab_sha CUR_SHA
call :check_eq_sha CUR_SHA "%ALL_SHA%" "Gate 7 pin-cores range/dedup"
if errorlevel 1 goto :fail
if exist "%TOOLS_DIR%\pin_thread0.json" del /q "%TOOLS_DIR%\pin_thread0.json" >nul 2>&1
call :run_step "%EXE%" --cli --res 1080p --spp 2 --detail 2 --bounces 6 --pin-threads 0 --json "%TOOLS_DIR%\pin_thread0.json"
if errorlevel 1 goto :fail
call :grab_sha CUR_SHA
call :check_eq_sha CUR_SHA "%ALL_SHA%" "Gate 7 pin-threads 0"
if errorlevel 1 goto :fail
call :check_json "%TOOLS_DIR%\pin_thread0.json" "%ALL_SHA%"
if errorlevel 1 goto :fail

rem --- Gate 8: 5s Persistent Zero-Spike Soak (--duration & --loop) + JSON/BMP ---
echo [Gate  8/12] 5s Persistent Soak ^(--duration ^& --loop^) + Deep JSON/BMP Checks...
if exist "%TOOLS_DIR%\soak_5s.json"        del /q "%TOOLS_DIR%\soak_5s.json"        >nul 2>&1
if exist "%TOOLS_DIR%\classic_1080p_d2.bmp" del /q "%TOOLS_DIR%\classic_1080p_d2.bmp" >nul 2>&1
call :run_step "%EXE%" --cli --preset classic --duration 5 --json "%TOOLS_DIR%\soak_5s.json" --bmp "%TOOLS_DIR%\classic_1080p_d2.bmp"
if errorlevel 1 goto :fail
call :grab_sha SOAK_SHA
if "%SOAK_SHA%"=="" (
    echo [ERROR] Gate 8: Failed to parse FRAME_SHA256 from 5s soak!
    goto :fail
)
if /I not "%SOAK_SHA%"=="%CANON_CLASSIC%" (
    echo [ERROR] Gate 8: 5s soak CLASSIC-1080P SHA mismatch! Got=%SOAK_SHA% Expected=%CANON_CLASSIC%
    goto :fail
)
call :check_json "%TOOLS_DIR%\soak_5s.json" "%SOAK_SHA%"
if errorlevel 1 goto :fail
call :check_bmp "%TOOLS_DIR%\classic_1080p_d2.bmp" 6220854
if errorlevel 1 goto :fail
call :run_step "%EXE%" --cli --res 1080p --spp 1 --detail 1 --bounces 6 --loop 2
if errorlevel 1 goto :fail
findstr /L /c:"SHA-Diff 0" "%STEP_TMP%" >nul 2>&1
if errorlevel 1 (
    echo [ERROR] Gate 8: --loop alias soak did not report SHA-Diff 0!
    goto :fail
)

rem --- Gate 9: Comprehensive Negative CLI Rejection Suite (21 invalid commands) ---
echo [Gate  9/12] Negative CLI Rejection Suite ^(21 invalid commands^)...
call :neg_test --cli --bucket 12
if errorlevel 1 goto :fail
call :neg_test --cli --preset invalid_tier
if errorlevel 1 goto :fail
call :neg_test --cli --isa avx999
if errorlevel 1 goto :fail
call :neg_test --cli --res 999p
if errorlevel 1 goto :fail
call :neg_test --cli --width 0
if errorlevel 1 goto :fail
call :neg_test --cli --height abc
if errorlevel 1 goto :fail
call :neg_test --cli --mode bogus_mode
if errorlevel 1 goto :fail
call :neg_test --cli --cores 0
if errorlevel 1 goto :fail
call :neg_test --cli --threads 0
if errorlevel 1 goto :fail
call :neg_test --cli --spp 0
if errorlevel 1 goto :fail
call :neg_test --cli --bounces 17
if errorlevel 1 goto :fail
call :neg_test --cli --detail 5
if errorlevel 1 goto :fail
call :neg_test --cli --duration 999999
if errorlevel 1 goto :fail
call :neg_test --cli --pin-cores abc
if errorlevel 1 goto :fail
call :neg_test --cli --pin-threads abc
if errorlevel 1 goto :fail
call :neg_test --cli --pin-cores 999999
if errorlevel 1 goto :fail
call :neg_test --cli --pin-cores 0 --pin-threads 0
if errorlevel 1 goto :fail
call :neg_test --cli --ramp-ms 5000
if errorlevel 1 goto :fail
call :neg_test --cli --ramp-ms abc
if errorlevel 1 goto :fail
call :neg_test --cli --preset
if errorlevel 1 goto :fail
call :neg_test --cli --bogus-flag
if errorlevel 1 goto :fail

rem --- Gate 10: Full Interactive Menu Walkthrough (--menu) & --self-test-quick ---
echo [Gate 10/12] Interactive Menu Walkthrough ^(--menu^) ^& Built-In --self-test-quick...
set "MENU_JSON=%TOOLS_DIR%\menu_val_win.json"
set "MENU_BMP=%TOOLS_DIR%\menu_val_win.bmp"
if exist "%MENU_JSON%" del /q "%MENU_JSON%" >nul 2>&1
if exist "%MENU_BMP%"  del /q "%MENU_BMP%"  >nul 2>&1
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
) > "%MENU_IN%"
>> "%MENU_IN%" echo %MENU_JSON%
>> "%MENU_IN%" echo 2
>> "%MENU_IN%" echo %MENU_BMP%
(
    echo 0
    echo 9
    echo 0
) >> "%MENU_IN%"
echo ^>^>^> "%EXE%" --menu ^< "%MENU_IN%" >> "%LOG%"
"%EXE%" --menu < "%MENU_IN%" > "%STEP_TMP%" 2>&1
set "RC=%ERRORLEVEL%"
type "%STEP_TMP%" >> "%LOG%"
if not "%RC%"=="0" goto :fail
findstr /L /c:"FINAL BENCHMARK RESULT" "%STEP_TMP%" >nul 2>&1
if errorlevel 1 (
    echo [ERROR] Gate 10: Interactive menu run missing FINAL BENCHMARK RESULT!
    goto :fail
)
findstr /L /c:"Equivalent CLI:" "%STEP_TMP%" >nul 2>&1
if errorlevel 1 (
    echo [ERROR] Gate 10: Interactive menu run missing Equivalent CLI!
    goto :fail
)
call :grab_sha MENU_SHA
if "%MENU_SHA%"=="" (
    echo [ERROR] Gate 10: Failed to parse FRAME_SHA256 from interactive menu run!
    goto :fail
)
call :check_json "%MENU_JSON%" "%MENU_SHA%"
if errorlevel 1 goto :fail
call :check_bmp "%MENU_BMP%" 6220854
if errorlevel 1 goto :fail

rem Verify Interactive Menu Option 4 (Cross-ISA Parity Sweep) & empty --menu EOF exit
(
    echo 4
    echo 0
) > "%MENU_IN%"
echo ^>^>^> "%EXE%" --menu ^< "%MENU_IN%" ^(Option 4 Parity^) >> "%LOG%"
"%EXE%" --menu < "%MENU_IN%" > "%STEP_TMP%" 2>&1
set "RC=%ERRORLEVEL%"
type "%STEP_TMP%" >> "%LOG%"
if not "%RC%"=="0" goto :fail
findstr /L /c:"CROSS-ISA PARITY : PASS" "%STEP_TMP%" >nul 2>&1
if errorlevel 1 (
    echo [ERROR] Gate 10: Interactive Menu Option 4 did not report CROSS-ISA PARITY : PASS!
    goto :fail
)
findstr /L /i /c:"%CANON_CLASSIC%" "%STEP_TMP%" >nul 2>&1
if errorlevel 1 (
    echo [ERROR] Gate 10: Interactive Menu Option 4 missing CLASSIC-1080P SHA!
    goto :fail
)
echo ^>^>^> type nul ^| "%EXE%" --menu ^(EOF exit^) >> "%LOG%"
type nul | "%EXE%" --menu > "%STEP_TMP%" 2>&1
set "RC=%ERRORLEVEL%"
type "%STEP_TMP%" >> "%LOG%"
if not "%RC%"=="0" (
    echo [ERROR] Gate 10: --menu EOF exit returned %RC%!
    goto :fail
)

call :run_step "%EXE%" --self-test-quick
if errorlevel 1 goto :fail
findstr /L /c:"ALL 10 GATES PASSED (EXIT=0)" "%STEP_TMP%" >nul 2>&1
if errorlevel 1 (
    echo [ERROR] Gate 10: Built-in --self-test-quick did not pass all 10 gates!
    goto :fail
)

rem --- Gate 11: Native Win32 GUI Automated 10-Gate Self-Test ---
if "%NOGUI%"=="1" (
    echo [Gate 11/12] Skipped Win32 GUI Self-Test ^(--no-gui mode^).
) else (
    if "%QUICK%"=="1" (
        echo [Gate 11/12] Native Win32 GUI 10-Gate Self-Test ^(--gui-selftest-quick^)...
        call :run_step "%EXE%" --gui-selftest-quick
    ) else (
        echo [Gate 11/12] Native Win32 GUI 10-Gate Self-Test ^(--gui-selftest^)...
        call :run_step "%EXE%" --gui-selftest
    )
    if errorlevel 1 goto :fail
    findstr /L /c:"ALL 10/10 GATES PASSED (EXIT=0)" "%STEP_TMP%" >nul 2>&1
    if errorlevel 1 (
        echo [ERROR] Gate 11: Win32 GUI 10-Gate Self-Test did not report PASS!
        goto :fail
    )
)

rem --- Gate 12: Official Locked XTREME-4K (4K 512spp D2 8b) ---
if "%QUICK%"=="1" (
    echo [Gate 12/12] Skipped full XTREME-4K ^(--quick mode^).
    goto :passed
)
echo [Gate 12/12] Official Locked XTREME-4K ^(4K 512spp D2 8b, 128KB L2^)...
if exist "%TOOLS_DIR%\xtreme4k_d2.json" del /q "%TOOLS_DIR%\xtreme4k_d2.json" >nul 2>&1
if exist "%TOOLS_DIR%\xtreme4k_d2.bmp"  del /q "%TOOLS_DIR%\xtreme4k_d2.bmp"  >nul 2>&1
call :run_step "%EXE%" --cli --preset xtreme4k --json "%TOOLS_DIR%\xtreme4k_d2.json" --bmp "%TOOLS_DIR%\xtreme4k_d2.bmp"
set "G12_RC=%ERRORLEVEL%"
if "%IS_GUEST_VM%"=="1" (
    if not "%G12_RC%"=="0" if not "%G12_RC%"=="1" (
        echo [ERROR] Gate 12: Guest VM XTREME-4K exited with unexpected code %G12_RC%!
        goto :fail
    )
) else (
    if not "%G12_RC%"=="0" goto :fail
)
findstr /L /i /c:"%CANON_4K%" "%STEP_TMP%" >nul 2>&1
if errorlevel 1 (
    echo [ERROR] Gate 12: Canonical XTREME-4K SHA-256 mismatch!
    goto :fail
)
call :check_json "%TOOLS_DIR%\xtreme4k_d2.json" "%CANON_4K%" 1
if errorlevel 1 goto :fail
call :check_bmp "%TOOLS_DIR%\xtreme4k_d2.bmp" 24883254
if errorlevel 1 goto :fail

:passed
if exist "%STEP_TMP%" del /q "%STEP_TMP%" >nul 2>&1
if exist "%MENU_IN%"  del /q "%MENU_IN%"  >nul 2>&1
echo. >> "%LOG%"
certutil -hashfile "%EXE%" SHA256 >> "%LOG%" 2>&1
echo.
echo ========================================================================
echo  ALL 12 MASTER V2.01 VALIDATION GATES PASSED ^(EXIT=0^)
echo  Binary: %EXE%
echo  Log   : %LOG%
echo ========================================================================
if "%NOPAUSE%"=="0" pause
exit /b 0

:run_step
echo ^>^>^> %* >> "%LOG%"
%* > "%STEP_TMP%" 2>&1
set "STEP_RC=%ERRORLEVEL%"
type "%STEP_TMP%" >> "%LOG%"
exit /b %STEP_RC%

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

:check_eq_sha
call set "VAL_A=%%%~1%%"
if "%VAL_A%"=="" (
    echo [ERROR] %~3 SHA missing ^(empty FRAME_SHA256^)!
    exit /b 1
)
if /I not "%VAL_A%"=="%~2" (
    echo [ERROR] %~3 SHA mismatch! Got=%VAL_A% Expected=%~2
    exit /b 1
)
exit /b 0

:check_json
if not exist "%~1" (
    echo [ERROR] JSON file missing: "%~1"
    exit /b 1
)
if "%~3"=="1" if "%IS_GUEST_VM%"=="1" goto :check_json_vm_official
findstr /L /c:"\"valid_score\": true" "%~1" >nul 2>&1
if errorlevel 1 (echo [ERROR] JSON missing valid_score=true: "%~1" & exit /b 1)
goto :check_json_common

:check_json_vm_official
findstr /L /c:"\"valid_score\": false" "%~1" >nul 2>&1
if errorlevel 1 (echo [ERROR] Guest VM Official JSON expected valid_score=false: "%~1" & exit /b 1)
findstr /L /c:"\"official_status\": \"INVALID RUN (REJECTED)\"" "%~1" >nul 2>&1
if errorlevel 1 (echo [ERROR] Guest VM Official JSON expected INVALID RUN ^(REJECTED^): "%~1" & exit /b 1)
findstr /L /c:"GUEST VM DETECTED" "%~1" >nul 2>&1
if errorlevel 1 (echo [ERROR] Guest VM Official JSON missing GUEST VM DETECTED reason: "%~1" & exit /b 1)

:check_json_common
findstr /L /c:"\"sentinel_ok\": true" "%~1" >nul 2>&1
if errorlevel 1 (echo [ERROR] JSON missing sentinel_ok=true: "%~1" & exit /b 1)
findstr /L /c:"63c85c40ff78d8fbcaef60031a402e3a6a602502c70ad3b50c109b6b8fc210ec" "%~1" >nul 2>&1
if errorlevel 1 (echo [ERROR] JSON missing Golden Sentinel SHA: "%~1" & exit /b 1)
findstr /L /c:"\"spot_verify_ok\": true" "%~1" >nul 2>&1
if errorlevel 1 (echo [ERROR] JSON missing spot_verify_ok=true: "%~1" & exit /b 1)
findstr /L /c:"\"sha_mismatches\": 0" "%~1" >nul 2>&1
if errorlevel 1 (echo [ERROR] JSON missing sha_mismatches=0: "%~1" & exit /b 1)
if not "%~2"=="" (
    findstr /L /i /c:"%~2" "%~1" >nul 2>&1
    if errorlevel 1 (echo [ERROR] JSON missing expected frame SHA %~2: "%~1" & exit /b 1)
)
exit /b 0

:check_bmp
if not exist "%~1" (
    echo [ERROR] BMP file missing: "%~1"
    exit /b 1
)
set "GOT_BMP_SZ=0"
for %%F in ("%~1") do set "GOT_BMP_SZ=%%~zF"
if "%GOT_BMP_SZ%"=="%~2" exit /b 0
echo [ERROR] BMP size mismatch: got %GOT_BMP_SZ%, expected %~2 ("%~1")
exit /b 1

:fail_ramp
echo [ERROR] Gate 3: Ramp SHA mismatch! 0ms=%RAMP0_SHA% 80ms=%RAMP80_SHA% 160ms=%RAMP160_SHA% 320ms=%RAMP320_SHA%
goto :fail

:fail
if exist "%STEP_TMP%" del /q "%STEP_TMP%" >nul 2>&1
if exist "%MENU_IN%"  del /q "%MENU_IN%"  >nul 2>&1
echo.
echo ========================================================================
echo  VALIDATION FAILED - Inspect %LOG%
echo ========================================================================
if "%NOPAUSE%"=="0" pause
exit /b 1
