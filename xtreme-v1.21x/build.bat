@echo off
setlocal
cd /d "%~dp0"
echo ========================================================================
echo  Zeo_Acinuz Path Tracer Benchmark V1.21X - MSVC x64 C++20 Build
echo ========================================================================
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
    echo [ERROR] vswhere.exe not found. Install Visual Studio 2022 Build Tools with C++ workload.
    if /I not "%~1"=="--nopause" pause
    exit /b 1
)
set "VSDIR="
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do (
    set "VSDIR=%%i"
)
if "%VSDIR%"=="" (
    echo [ERROR] MSVC x64 C++ Build Tools not found.
    if /I not "%~1"=="--nopause" pause
    exit /b 1
)
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 (
    echo [ERROR] Failed to initialize vcvars64.bat.
    if /I not "%~1"=="--nopause" pause
    exit /b 1
)
if not exist build mkdir build
if exist build\*.obj del /q build\*.obj

echo [1/4] Compiling baseline x64 + SSE4.2 + Verify Guard + GUI/CLI units...
cl /c /nologo /std:c++20 /O2 /MT /W4 /EHsc /Isrc ^
    src\scene_bvh.cpp src\accel_bvh4.cpp src\renderer.cpp src\verify_guard.cpp ^
    src\buckets.cpp src\isa_sse42.cpp src\bench_core.cpp src\gui_win32.cpp src\main.cpp ^
    /Fo:build\
if errorlevel 1 (
    echo [ERROR] Baseline compilation failed.
    if /I not "%~1"=="--nopause" pause
    exit /b 1
)

echo [2/4] Compiling AVX2 unit...
cl /c /nologo /std:c++20 /O2 /MT /W4 /EHsc /arch:AVX2 /Isrc ^
    src\isa_avx2.cpp /Fo:build\isa_avx2.obj
if errorlevel 1 (
    echo [ERROR] AVX2 compilation failed.
    if /I not "%~1"=="--nopause" pause
    exit /b 1
)

echo [3/4] Compiling AVX-512 unit...
cl /c /nologo /std:c++20 /O2 /MT /W4 /EHsc /arch:AVX512 /Isrc ^
    src\isa_avx512.cpp /Fo:build\isa_avx512.obj
if errorlevel 1 (
    echo [ERROR] AVX-512 compilation failed.
    if /I not "%~1"=="--nopause" pause
    exit /b 1
)

echo [4/4] Linking standalone build\ZeoAcinuzPathTracer_V121X.exe...
cl /nologo /MT ^
    build\scene_bvh.obj build\accel_bvh4.obj build\renderer.obj build\verify_guard.obj ^
    build\buckets.obj build\isa_sse42.obj build\isa_avx2.obj build\isa_avx512.obj ^
    build\bench_core.obj build\gui_win32.obj build\main.obj ^
    /Fe:build\ZeoAcinuzPathTracer_V121X.exe ^
    /link advapi32.lib bcrypt.lib user32.lib gdi32.lib comdlg32.lib
if errorlevel 1 (
    echo [ERROR] Linking failed.
    if /I not "%~1"=="--nopause" pause
    exit /b 1
)

echo.
echo [OK] Build succeeded: build\ZeoAcinuzPathTracer_V121X.exe
echo      Double-click build\ZeoAcinuzPathTracer_V121X.exe for GUI,
echo      or double-click tools\run_v121x_full_validation.bat to validate all functions.
echo.
if /I not "%~1"=="--nopause" pause
exit /b 0
