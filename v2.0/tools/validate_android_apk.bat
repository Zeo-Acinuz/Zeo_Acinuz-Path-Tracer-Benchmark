@echo off
setlocal EnableExtensions

rem ============================================================================
rem  Zeo_Acinuz Path Tracer Benchmark V2.0 - 10-Gate Android APK+GUI Validator
rem  Drives the real installed APK UI via ADB Intent (--es autotest <mode>),
rem  verifies all 10 GUI + ISA + SHA-256 + Export gates, checks logcat for zero
rem  crashes, and cross-checks on-device Engine SHA against local signed APK.
rem
rem  Usage:
rem    tools\validate_android_apk.bat              (full 10-gate suite)
rem    tools\validate_android_apk.bat --quick      (fast smoke test)
rem    tools\validate_android_apk.bat --heavy      (full + D4 DRAM spill)
rem    tools\validate_android_apk.bat --no-install (skip adb install -r)
rem    tools\validate_android_apk.bat --nopause    (non-interactive exit)
rem ============================================================================

cd /d "%~dp0\.."

set "MODE=full"
set "DO_INSTALL=1"
set "NO_PAUSE=0"
:parse_args
if "%~1"=="" goto :args_done
if /i "%~1"=="--quick" set "MODE=quick"
if /i "%~1"=="--heavy" set "MODE=heavy"
if /i "%~1"=="--no-install" set "DO_INSTALL=0"
if /i "%~1"=="--nopause" set "NO_PAUSE=1"
shift
goto :parse_args
:args_done

if not defined ADB set "ADB=C:\Android\platform-tools\adb.exe"
if not exist "%ADB%" set "ADB=adb"

set "PKG=com.zeoacinuz.pathtracer"
set "APK=build_apk\ZeoAcinuzPathTracer_V20_ARM64.apk"
set "REMOTE_DIR=/storage/emulated/0/Android/data/%PKG%/files"
set "PULL_DIR=tools\apk_selftest_pull"
set "LOG=tools\v20_apk_validation_log.txt"
set "DEV_LOG=%PULL_DIR%\adb_devices.tmp"
set "SHA_LOG=%PULL_DIR%\apk_sha.tmp"
set "CRASH_LOG=%PULL_DIR%\logcat_crash.txt"
set "ERR_LOG=%PULL_DIR%\logcat_errors.txt"

echo ========================================================================
echo  Zeo_Acinuz Path Tracer V2.0 - Android APK 10-Gate GUI+SHA Validator
echo  Mode: %MODE%
echo ========================================================================

if exist "%PULL_DIR%" rmdir /s /q "%PULL_DIR%"
mkdir "%PULL_DIR%"

rem --- 1. Confirm connected ADB device (temp-file parse avoids for /f quote bugs) ---
"%ADB%" devices > "%DEV_LOG%" 2>&1
set "DEV_OK=0"
for /f "usebackq skip=1 tokens=1,2" %%A in ("%DEV_LOG%") do (
    if /i "%%B"=="device" set "DEV_OK=1"
)
if "%DEV_OK%"=="0" (
    echo [ERROR] No authorized Android device detected by ADB.
    type "%DEV_LOG%"
    goto :fail
)

rem --- 2. Install latest built APK (unless --no-install) ---
if "%DO_INSTALL%"=="1" (
    if not exist "%APK%" (
        echo [ERROR] %APK% not found. Run build_android_apk.bat first ^(or pass --no-install^).
        goto :fail
    )
    echo [1/5] Installing %APK% via ADB...
    "%ADB%" install -r "%APK%"
    if errorlevel 1 (
        echo [FAIL] adb install -r failed.
        goto :fail
    )
) else (
    echo [1/5] Skipping APK install ^(--no-install^)...
)

rem --- 3. Clean stale remote markers, clear logcat, and launch autotest Intent ---
echo [2/5] Resetting app state, clearing logcat, and launching --es autotest %MODE%...
"%ADB%" shell am force-stop %PKG%
"%ADB%" shell "rm -f %REMOTE_DIR%/zapt_apk_selftest_done.txt %REMOTE_DIR%/zapt_apk_selftest_report.txt %REMOTE_DIR%/zapt_selftest_export.json %REMOTE_DIR%/zapt_selftest_export.bmp"
"%ADB%" logcat -c
"%ADB%" shell am start -W -n %PKG%/.MainActivity --es autotest %MODE%
if errorlevel 1 (
    echo [FAIL] Failed to launch %PKG%/.MainActivity via ADB.
    goto :fail
)

rem --- 4. Wait for completion marker (polls every 2s, up to 600s) ---
echo [3/5] Running 10-gate on-device GUI + ISA + SHA harness ^(watch phone screen^)...
set /a ELAPSED=0
:wait_loop
timeout /t 2 /nobreak >nul
set /a ELAPSED+=2
"%ADB%" shell "ls %REMOTE_DIR%/zapt_apk_selftest_done.txt" >nul 2>&1
if not errorlevel 1 goto :test_done

rem Fail fast if crash buffer contains our package
"%ADB%" logcat -b crash -d > "%CRASH_LOG%" 2>&1
findstr /i "%PKG% libzapt_v20.so" "%CRASH_LOG%" >nul 2>&1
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
"%ADB%" pull "%REMOTE_DIR%/zapt_apk_selftest_done.txt" "%PULL_DIR%\zapt_apk_selftest_done.txt" >nul
"%ADB%" pull "%REMOTE_DIR%/zapt_apk_selftest_report.txt" "%LOG%" >nul
"%ADB%" pull "%REMOTE_DIR%/zapt_selftest_export.json" "%PULL_DIR%\zapt_selftest_export.json" >nul
"%ADB%" pull "%REMOTE_DIR%/zapt_selftest_export.bmp" "%PULL_DIR%\zapt_selftest_export.bmp" >nul
"%ADB%" logcat -b crash -d > "%CRASH_LOG%" 2>&1
"%ADB%" logcat -d *:E AndroidRuntime:E libc:F DEBUG:F > "%ERR_LOG%" 2>&1

echo.
type "%LOG%"
echo.

rem --- 5. Host-side independent verification gates ---
echo [5/5] Running host-side independent integrity checks...
set "HOST_FAIL=0"

findstr /b /c:"PASS" "%PULL_DIR%\zapt_apk_selftest_done.txt" >nul 2>&1
if errorlevel 1 (
    echo [FAIL] On-device 10-gate harness reported FAIL. See %LOG%.
    set "HOST_FAIL=1"
) else (
    echo [OK] On-device 10/10 gates marker = PASS
)

findstr /i "%PKG% libzapt_v20.so" "%CRASH_LOG%" >nul 2>&1
if not errorlevel 1 (
    echo [FAIL] Crash entries found in logcat -b crash!
    set "HOST_FAIL=1"
) else (
    echo [OK] Logcat crash buffer clean ^(0 crashes^)
)

findstr /i /c:"FATAL EXCEPTION" /c:"SIGSEGV" /c:"SIGILL" /c:"JNI DETECTED ERROR" "%ERR_LOG%" | findstr /i "%PKG% libzapt_v20.so" >nul 2>&1
if not errorlevel 1 (
    echo [FAIL] Fatal error / JNI error detected in logcat!
    set "HOST_FAIL=1"
) else (
    echo [OK] Logcat error buffer clean ^(0 FATAL/SIGSEGV/SIGILL/JNI errors for app^)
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

if exist "%APK%" if exist "%PULL_DIR%\zapt_selftest_export.json" call :check_apk_sha

if "%HOST_FAIL%"=="1" goto :fail

echo.
echo ========================================================================
echo  [PASS] ALL 10 ANDROID APK + GUI + HASH INTEGRITY GATES PASSED!
echo  Full log saved to: %LOG%
echo ========================================================================
if "%NO_PAUSE%"=="0" pause
exit /b 0

:check_apk_sha
certutil -hashfile "%APK%" SHA256 > "%SHA_LOG%" 2>&1
set "APK_SHA="
for /f "usebackq skip=1 delims=" %%H in ("%SHA_LOG%") do (
    if not defined APK_SHA set "APK_SHA=%%H"
)
set "APK_SHA=%APK_SHA: =%"
findstr /i "%APK_SHA%" "%PULL_DIR%\zapt_selftest_export.json" >nul 2>&1
if errorlevel 1 (
    echo [FAIL] On-device exe_sha256 in JSON does not match local APK SHA-256!
    echo        Local APK SHA: %APK_SHA%
    set "HOST_FAIL=1"
) else (
    echo [OK] On-device dladdr^(^) Engine SHA matches local APK SHA-256 ^(%APK_SHA%^)
)
exit /b 0

:fail
echo.
echo ========================================================================
echo  [FAIL] ANDROID APK VALIDATION FAILED. Inspect %LOG% and %PULL_DIR%
echo ========================================================================
if "%NO_PAUSE%"=="0" pause
exit /b 1
