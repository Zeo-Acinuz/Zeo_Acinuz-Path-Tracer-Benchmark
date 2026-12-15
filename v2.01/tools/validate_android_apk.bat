@echo off
setlocal EnableExtensions

rem ============================================================================
rem  Zeo_Acinuz Path Tracer Benchmark V2.01 - 10-Gate Android APK+GUI Validator
rem  Drives the real installed APK UI via ADB Intent (--es autotest <mode>),
rem  verifies all 10 GUI + ISA + SHA-256 + Export gates, checks logcat for zero
rem  crashes, and cross-checks on-device Engine SHA against local signed APK.
rem
rem  Usage:
rem    tools\validate_android_apk.bat                   (full 10-gate suite)
rem    tools\validate_android_apk.bat --quick           (fast smoke test)
rem    tools\validate_android_apk.bat --heavy           (full + D4 DRAM spill)
rem    tools\validate_android_apk.bat --no-install      (skip adb install -r)
rem    tools\validate_android_apk.bat --serial <id>     (target ADB serial)
rem    tools\validate_android_apk.bat --nopause         (non-interactive exit)
rem ============================================================================

cd /d "%~dp0\.."

set "MODE=full"
set "DO_INSTALL=1"
set "NO_PAUSE=0"

:parse_args
if "%~1"=="" goto :args_done
if /i "%~1"=="--quick"      (set "MODE=quick"  & shift & goto :parse_args)
if /i "%~1"=="--heavy"      (set "MODE=heavy"  & shift & goto :parse_args)
if /i "%~1"=="--no-install" (set "DO_INSTALL=0" & shift & goto :parse_args)
if /i "%~1"=="--nopause"    (set "NO_PAUSE=1"  & shift & goto :parse_args)
if /i "%~1"=="--serial" (
    if "%~2"=="" (
        echo [ERROR] --serial requires an ADB device serial argument.
        if "%NO_PAUSE%"=="0" pause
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
        if "%NO_PAUSE%"=="0" pause
        exit /b 1
    )
) else if not exist "%ADB%" (
    echo [ERROR] ADB not found at: "%ADB%"
    if "%NO_PAUSE%"=="0" pause
    exit /b 1
)

set "ADB_ARGS="
if defined ADB_SERIAL set "ADB_ARGS=-s "%ADB_SERIAL%""

set "PKG=com.zeoacinuz.pathtracer"
set "APK=build_apk\ZeoAcinuzPathTracer_V20_ARM64.apk"
set "REMOTE_DIR=/storage/emulated/0/Android/data/%PKG%/files"
set "PULL_DIR=tools\apk_selftest_pull"
set "LOG=tools\v20_apk_validation_log.txt"
set "DEV_LOG=%PULL_DIR%\adb_devices.tmp"
set "START_LOG=%PULL_DIR%\am_start.tmp"
set "SHA_LOG=%PULL_DIR%\apk_sha.tmp"
set "CRASH_LOG=%PULL_DIR%\logcat_crash.txt"
set "ERR_LOG=%PULL_DIR%\logcat_errors.txt"
set "FATAL_LOG=%PULL_DIR%\logcat_fatal.txt"

echo ========================================================================
echo  Zeo_Acinuz Path Tracer V2.01 - Android APK 10-Gate GUI+SHA Validator
echo  Mode: %MODE%
echo ========================================================================

if exist "%PULL_DIR%" (
    rmdir /s /q "%PULL_DIR%"
    if errorlevel 1 (
        echo [ERROR] Failed to clean existing "%PULL_DIR%" directory.
        goto :fail
    )
)
mkdir "%PULL_DIR%"
if errorlevel 1 (
    echo [ERROR] Failed to create "%PULL_DIR%" directory.
    goto :fail
)
if exist "%LOG%" del /q "%LOG%" >nul 2>&1

rem --- 1. Confirm connected ADB device (temp-file parse avoids for /f quote bugs) ---
"%ADB%" devices > "%DEV_LOG%" 2>&1
if defined ADB_SERIAL goto :check_dev_state
set "DEV_COUNT=0"
for /f "usebackq skip=1 tokens=1,2" %%A in ("%DEV_LOG%") do (
    if /i "%%B"=="device" set /a DEV_COUNT+=1
)
if %DEV_COUNT% EQU 0 (
    echo [ERROR] No authorized Android device detected by ADB.
    type "%DEV_LOG%"
    goto :fail
)
if %DEV_COUNT% GTR 1 (
    echo [ERROR] Multiple Android devices detected ^(%DEV_COUNT%^). Pass --serial ^<id^> or set ADB_SERIAL.
    type "%DEV_LOG%"
    goto :fail
)

:check_dev_state
"%ADB%" %ADB_ARGS% get-state >nul 2>&1
if errorlevel 1 (
    echo [ERROR] Target Android device is not online. Check USB or Wireless ADB connection.
    type "%DEV_LOG%"
    goto :fail
)

rem --- 2. Install latest built APK (unless --no-install) ---
if "%DO_INSTALL%"=="1" (
    if not exist "%APK%" (
        echo [ERROR] "%APK%" not found. Run build_android_apk.bat first ^(or pass --no-install^).
        goto :fail
    )
    echo [1/5] Installing "%APK%" via ADB...
    "%ADB%" %ADB_ARGS% install -r "%APK%"
    if errorlevel 1 (
        echo       [INFO] Reinstall rejected ^(likely new folder signing key^); uninstalling old package and retrying...
        "%ADB%" %ADB_ARGS% uninstall %PKG% >nul 2>&1
        "%ADB%" %ADB_ARGS% install "%APK%"
        if errorlevel 1 (
            echo [FAIL] adb install failed after clean uninstall.
            goto :fail
        )
    )
) else (
    echo [1/5] Skipping APK install ^(--no-install^)...
)

rem --- 3. Clean stale remote markers, clear logcat, and launch autotest Intent ---
echo [2/5] Resetting app state, clearing logcat, and launching --es autotest %MODE%...
"%ADB%" %ADB_ARGS% shell am force-stop %PKG%
"%ADB%" %ADB_ARGS% shell "rm -f %REMOTE_DIR%/zapt_apk_selftest_done.txt %REMOTE_DIR%/zapt_apk_selftest_report.txt %REMOTE_DIR%/zapt_selftest_export.json %REMOTE_DIR%/zapt_selftest_export.bmp"
"%ADB%" %ADB_ARGS% logcat -c
"%ADB%" %ADB_ARGS% shell am start -W -n %PKG%/.MainActivity --es autotest %MODE% > "%START_LOG%" 2>&1
set "START_RC=%ERRORLEVEL%"
type "%START_LOG%"
if not "%START_RC%"=="0" (
    echo [FAIL] Failed to launch %PKG%/.MainActivity via ADB ^(exit=%START_RC%^).
    goto :fail
)
findstr /L /I /C:"Error:" /C:"Exception" "%START_LOG%" >nul 2>&1
if not errorlevel 1 (
    echo [FAIL] Android ActivityManager reported an error launching %PKG%/.MainActivity!
    goto :fail
)

rem --- 4. Wait for completion marker (polls every 2s, up to 600s) ---
echo [3/5] Running 10-gate on-device GUI + ISA + SHA harness ^(watch phone screen^)...
set /a ELAPSED=0
:wait_loop
timeout /t 2 /nobreak >nul 2>&1
set /a ELAPSED+=2
"%ADB%" %ADB_ARGS% get-state >nul 2>&1
if errorlevel 1 (
    echo [FAIL] ADB connection lost after %ELAPSED%s while waiting for on-device test!
    goto :fail
)
"%ADB%" %ADB_ARGS% shell "ls %REMOTE_DIR%/zapt_apk_selftest_done.txt" >nul 2>&1
if not errorlevel 1 goto :test_done

rem Fail fast if crash buffer contains our package
"%ADB%" %ADB_ARGS% logcat -b crash -d > "%CRASH_LOG%" 2>&1
findstr /L /i /c:"%PKG%" /c:"libzapt_v20.so" "%CRASH_LOG%" >nul 2>&1
if not errorlevel 1 (
    echo [FAIL] Crash detected in logcat -b crash after %ELAPSED%s!
    type "%CRASH_LOG%"
    goto :fail
)
if %ELAPSED% GEQ 600 (
    echo [FAIL] Timed out after 600s waiting for zapt_apk_selftest_done.txt.
    goto :fail
)
goto :wait_loop

:test_done
echo [4/5] Pulling report, JSON/BMP exports, and logcat buffers...
"%ADB%" %ADB_ARGS% pull "%REMOTE_DIR%/zapt_apk_selftest_done.txt" "%PULL_DIR%\zapt_apk_selftest_done.txt" >nul
if errorlevel 1 (echo [FAIL] Failed to pull zapt_apk_selftest_done.txt! & goto :fail)
"%ADB%" %ADB_ARGS% pull "%REMOTE_DIR%/zapt_apk_selftest_report.txt" "%LOG%" >nul
if errorlevel 1 (echo [FAIL] Failed to pull zapt_apk_selftest_report.txt! & goto :fail)
"%ADB%" %ADB_ARGS% pull "%REMOTE_DIR%/zapt_selftest_export.json" "%PULL_DIR%\zapt_selftest_export.json" >nul
if errorlevel 1 (echo [FAIL] Failed to pull zapt_selftest_export.json! & goto :fail)
"%ADB%" %ADB_ARGS% pull "%REMOTE_DIR%/zapt_selftest_export.bmp" "%PULL_DIR%\zapt_selftest_export.bmp" >nul
if errorlevel 1 (echo [FAIL] Failed to pull zapt_selftest_export.bmp! & goto :fail)
"%ADB%" %ADB_ARGS% logcat -b crash -d > "%CRASH_LOG%" 2>&1
"%ADB%" %ADB_ARGS% logcat -d *:E AndroidRuntime:E libc:F DEBUG:F > "%ERR_LOG%" 2>&1
"%ADB%" %ADB_ARGS% logcat -d AndroidRuntime:E libc:F DEBUG:F art:E > "%FATAL_LOG%" 2>&1

echo.
type "%LOG%"
echo.

rem --- 5. Host-side independent verification gates ---
echo [5/5] Running host-side independent integrity checks...
set "HOST_FAIL=0"

findstr /L /b /c:"PASS" "%PULL_DIR%\zapt_apk_selftest_done.txt" >nul 2>&1
if errorlevel 1 (
    echo [FAIL] On-device 10-gate harness reported FAIL. See "%LOG%".
    set "HOST_FAIL=1"
) else (
    echo [OK] On-device 10/10 gates marker = PASS
)

findstr /L /i /c:"%PKG%" /c:"libzapt_v20.so" "%CRASH_LOG%" >nul 2>&1
if not errorlevel 1 (
    echo [FAIL] Crash entries found in logcat -b crash!
    set "HOST_FAIL=1"
) else (
    echo [OK] Logcat crash buffer clean ^(0 crashes^)
)

rem Multi-line safe fatal/JNI check: AndroidRuntime/libc/DEBUG/art logs split header & package across lines
set "APP_FATAL_HIT=0"
findstr /L /i /c:"%PKG%" /c:"libzapt_v20.so" "%FATAL_LOG%" >nul 2>&1
if not errorlevel 1 (
    findstr /L /i /c:"FATAL EXCEPTION" /c:"SIGSEGV" /c:"SIGILL" /c:"SIGABRT" /c:"JNI DETECTED ERROR" "%FATAL_LOG%" >nul 2>&1
    if not errorlevel 1 set "APP_FATAL_HIT=1"
)
if "%APP_FATAL_HIT%"=="1" (
    echo [FAIL] Fatal error / JNI error detected for app in logcat!
    type "%FATAL_LOG%"
    set "HOST_FAIL=1"
) else (
    echo [OK] Logcat fatal/JNI buffer clean ^(0 FATAL/SIGSEGV/SIGILL/SIGABRT/JNI errors for app^)
)

set "BMP_SZ=0"
if exist "%PULL_DIR%\zapt_selftest_export.bmp" (
    for %%F in ("%PULL_DIR%\zapt_selftest_export.bmp") do set "BMP_SZ=%%~zF"
)
if not "%BMP_SZ%"=="6220854" (
    echo [FAIL] Pulled 1080p BMP size=%BMP_SZ% ^(expected 6220854 bytes^)
    set "HOST_FAIL=1"
) else (
    echo [OK] Pulled 1080p BMP exact size = 6,220,854 bytes
)

if exist "%PULL_DIR%\zapt_selftest_export.json" (
    call :check_json_fields "%PULL_DIR%\zapt_selftest_export.json"
) else (
    echo [FAIL] Pulled JSON export zapt_selftest_export.json missing!
    set "HOST_FAIL=1"
)
if exist "%APK%" if exist "%PULL_DIR%\zapt_selftest_export.json" call :check_apk_sha

if "%HOST_FAIL%"=="1" goto :fail

echo.
echo ========================================================================
echo  [PASS] ALL 10 ANDROID APK + GUI + HASH INTEGRITY GATES PASSED!
echo  Full log saved to: %LOG%
echo ========================================================================
if "%NO_PAUSE%"=="0" pause
exit /b 0

:check_json_fields
findstr /L /c:"\"official_status\": \"OFFICIAL [VERIFIED]\"" "%~1" >nul 2>&1
if errorlevel 1 (echo [FAIL] JSON missing OFFICIAL [VERIFIED] status & set "HOST_FAIL=1" & exit /b 0)
findstr /L /c:"\"valid_score\": true" "%~1" >nul 2>&1
if errorlevel 1 (echo [FAIL] JSON missing valid_score=true & set "HOST_FAIL=1" & exit /b 0)
findstr /L /c:"\"sentinel_ok\": true" "%~1" >nul 2>&1
if errorlevel 1 (echo [FAIL] JSON missing sentinel_ok=true & set "HOST_FAIL=1" & exit /b 0)
findstr /L /c:"63c85c40ff78d8fbcaef60031a402e3a6a602502c70ad3b50c109b6b8fc210ec" "%~1" >nul 2>&1
if errorlevel 1 (echo [FAIL] JSON missing Golden Sentinel SHA & set "HOST_FAIL=1" & exit /b 0)
findstr /L /i /c:"5e341cbdd52efdbfb39b552038ca001548af0e91e7bb04c8c64a9e8947a85191" "%~1" >nul 2>&1
if errorlevel 1 (echo [FAIL] JSON missing CLASSIC-1080P Golden SHA & set "HOST_FAIL=1" & exit /b 0)
findstr /L /c:"\"spot_verify_mismatched\": 0" "%~1" >nul 2>&1
if errorlevel 1 (echo [FAIL] JSON spot_verify_mismatched != 0 & set "HOST_FAIL=1" & exit /b 0)
findstr /L /c:"\"sha_mismatches\": 0" "%~1" >nul 2>&1
if errorlevel 1 (echo [FAIL] JSON sha_mismatches != 0 & set "HOST_FAIL=1" & exit /b 0)
echo [OK] Pulled JSON export passed all 7 deep schema ^& SHA checks
exit /b 0

:check_apk_sha
certutil -hashfile "%APK%" SHA256 > "%SHA_LOG%" 2>&1
if errorlevel 1 (
    echo [FAIL] certutil failed to hash local APK "%APK%"!
    set "HOST_FAIL=1"
    exit /b 0
)
set "APK_SHA="
for /f "usebackq skip=1 delims=" %%H in ("%SHA_LOG%") do (
    if not defined APK_SHA set "APK_SHA=%%H"
)
if not defined APK_SHA (
    echo [FAIL] Failed to extract local APK SHA-256 from certutil output!
    set "HOST_FAIL=1"
    exit /b 0
)
set "APK_SHA=%APK_SHA: =%"
findstr /L /i /c:"%APK_SHA%" "%PULL_DIR%\zapt_selftest_export.json" >nul 2>&1
if errorlevel 1 (
    echo [FAIL] On-device exe_sha256 in JSON does not match local APK SHA-256!
    echo        Local APK SHA: %APK_SHA%
    set "HOST_FAIL=1"
) else (
    echo [OK] On-device dladdr^(^) Engine SHA matches local APK SHA-256 ^(%APK_SHA%^)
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
echo ========================================================================
echo  [FAIL] ANDROID APK VALIDATION FAILED. Inspect %LOG% and %PULL_DIR%
echo ========================================================================
if "%NO_PAUSE%"=="0" pause
exit /b 1
