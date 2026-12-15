@echo off
setlocal EnableExtensions
cd /d "%~dp0"

set "NOPAUSE=0"
:parse_args
if "%~1"=="" goto :args_done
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

if not exist build_arm64\zapt_v20_arm64 (
    echo [ERROR] build_arm64\zapt_v20_arm64 not found. Run build_android_arm64.bat first.
    if "%NOPAUSE%"=="0" pause
    exit /b 1
)

set "TMP_BASE=%TEMP%"
if not defined TMP_BASE set "TMP_BASE=%~dp0"
if "%TMP_BASE:~-1%"=="\" set "TMP_BASE=%TMP_BASE:~0,-1%"
set "DEV_TMP=%TMP_BASE%\_zapt_run_dev_%RANDOM%.tmp"

echo [1/3] Checking connected Android device...
"%ADB%" devices > "%DEV_TMP%" 2>&1
type "%DEV_TMP%"
if defined ADB_SERIAL goto :check_state
set "DEV_COUNT=0"
for /f "usebackq skip=1 tokens=1,2" %%A in ("%DEV_TMP%") do (
    if /i "%%B"=="device" set /a DEV_COUNT+=1
)
if %DEV_COUNT% EQU 0 (
    echo [FAIL] No authorized Android device detected. Check USB or Wireless ADB connection.
    goto :fail
)
if %DEV_COUNT% GTR 1 (
    echo [FAIL] Multiple Android devices detected ^(%DEV_COUNT%^). Pass --serial ^<id^> or set ADB_SERIAL.
    goto :fail
)

:check_state
"%ADB%" %ADB_ARGS% get-state >nul 2>&1
if errorlevel 1 (
    echo [FAIL] Target Android device is not online. Check USB or Wireless ADB connection.
    goto :fail
)

echo [2/3] Pushing zapt_v20_arm64 to /data/local/tmp/ ...
"%ADB%" %ADB_ARGS% push build_arm64\zapt_v20_arm64 /data/local/tmp/zapt_v20_arm64
if errorlevel 1 (
    echo [FAIL] ADB push failed.
    goto :fail
)
"%ADB%" %ADB_ARGS% shell chmod +x /data/local/tmp/zapt_v20_arm64
if errorlevel 1 (
    echo [FAIL] ADB chmod +x failed.
    goto :fail
)

echo [3/3] Running CLASSIC-1080P parity check ^(all supported ARM64 ISAs^)...
"%ADB%" %ADB_ARGS% shell "/data/local/tmp/zapt_v20_arm64 --cli --preset classic --verify-isa"
if errorlevel 1 (
    echo [FAIL] On-device benchmark parity run failed.
    goto :fail
)

if exist "%DEV_TMP%" del /q "%DEV_TMP%" >nul 2>&1
if "%NOPAUSE%"=="0" pause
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
if exist "%DEV_TMP%" del /q "%DEV_TMP%" >nul 2>&1
if "%NOPAUSE%"=="0" pause
exit /b 1
