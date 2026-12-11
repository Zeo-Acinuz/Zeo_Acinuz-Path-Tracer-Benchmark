@echo off
setlocal EnableExtensions
cd /d "%~dp0"

if not defined ADB set "ADB=C:\Android\platform-tools\adb.exe"
if not exist "%ADB%" set "ADB=adb"

if not exist build_arm64\zapt_v20_arm64 (
    echo [ERROR] build_arm64\zapt_v20_arm64 not found. Run build_android_arm64.bat first.
    pause
    exit /b 1
)

echo [1/3] Checking connected Android device...
"%ADB%" devices

echo [2/3] Pushing zapt_v20_arm64 to /data/local/tmp/ ...
"%ADB%" push build_arm64\zapt_v20_arm64 /data/local/tmp/zapt_v20_arm64
"%ADB%" shell chmod +x /data/local/tmp/zapt_v20_arm64

echo [3/3] Running CLASSIC-1080P parity check (all supported ARM64 ISAs)...
"%ADB%" shell "/data/local/tmp/zapt_v20_arm64 --cli --preset classic --verify-isa"

pause
exit /b 0
