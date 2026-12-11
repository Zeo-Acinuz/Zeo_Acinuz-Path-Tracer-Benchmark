@echo off
setlocal EnableExtensions
cd /d "%~dp0"

if not defined ADB set "ADB=C:\Android\platform-tools\adb.exe"
if not exist "%ADB%" set "ADB=adb"

set "APK=build_apk\ZeoAcinuzPathTracer_V20_ARM64.apk"
if not exist "%APK%" (
    echo [ERROR] %APK% not found. Run build_android_apk.bat first.
    pause
    exit /b 1
)

echo [1/3] Checking connected Android device via ADB...
"%ADB%" devices

echo [2/3] Installing %APK% (-r replace existing)...
"%ADB%" install -r "%APK%"
if errorlevel 1 (
    echo [FAIL] ADB install failed. Check USB/Wireless ADB connection.
    pause
    exit /b 1
)

echo [3/3] Launching Zeo_Acinuz Path Tracer Benchmark V2.0...
"%ADB%" shell am start -n com.zeoacinuz.pathtracer/.MainActivity

echo [OK] App launched on device.
pause
exit /b 0
