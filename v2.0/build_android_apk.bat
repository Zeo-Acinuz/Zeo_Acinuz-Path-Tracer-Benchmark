@echo off
setlocal EnableExtensions

rem ============================================================================
rem  Zeo_Acinuz Path Tracer Benchmark V2.0 - Pure-CMD Android ARM64 APK Builder
rem  Zero Android Studio, zero Gradle, zero third-party dependencies.
rem  Target: All ARM64 Android 10..16+ devices (API 29..35+, 16 KB page aligned)
rem          Runtime ISA dispatch: Scalar -> NEON (mandatory) -> SVE (HWCAP_SVE)
rem  Requires:
rem    - Android NDK r30 LTS  (C:\Android\ndk-r30)
rem    - JDK 17+              (C:\Android\jdk-17)
rem    - SDK Build-Tools 35   (C:\Android\build-tools\35.0.0 or C:\Android\sdk\...)
rem    - SDK Platform 35      (C:\Android\platforms\android-35\android.jar)
rem ============================================================================

cd /d "%~dp0"

set "NO_PAUSE=0"
if /i "%~1"=="--nopause" set "NO_PAUSE=1"

rem --- 1. Auto-detect toolchain paths (supports C:\Android\... and C:\Android\sdk\...) ---
if not defined NDK_ROOT set "NDK_ROOT=C:\Android\ndk-r30"
set "NDK_BIN=%NDK_ROOT%\toolchains\llvm\prebuilt\windows-x86_64\bin"
set "CXX=%NDK_BIN%\clang++.exe"

if not defined JAVA_HOME (
    if exist "C:\Android\jdk-17\bin\javac.exe" set "JAVA_HOME=C:\Android\jdk-17"
)
if defined JAVA_HOME (
    set "PATH=%JAVA_HOME%\bin;%PATH%"
    set "JAVAC=%JAVA_HOME%\bin\javac.exe"
    set "JAR_EXE=%JAVA_HOME%\bin\jar.exe"
    set "KEYTOOL=%JAVA_HOME%\bin\keytool.exe"
    set "JAVA_EXE=%JAVA_HOME%\bin\java.exe"
) else (
    set "JAVAC=javac.exe"
    set "JAR_EXE=jar.exe"
    set "KEYTOOL=keytool.exe"
    set "JAVA_EXE=java.exe"
)

if not defined ANDROID_SDK_ROOT (
    if exist "C:\Android\build-tools\35.0.0\aapt2.exe" (
        set "ANDROID_SDK_ROOT=C:\Android"
    ) else if exist "C:\Android\sdk\build-tools\35.0.0\aapt2.exe" (
        set "ANDROID_SDK_ROOT=C:\Android\sdk"
    ) else (
        set "ANDROID_SDK_ROOT=C:\Android"
    )
)

set "BUILD_TOOLS=%ANDROID_SDK_ROOT%\build-tools\35.0.0"
set "ANDROID_JAR=%ANDROID_SDK_ROOT%\platforms\android-35\android.jar"
set "AAPT2=%BUILD_TOOLS%\aapt2.exe"
set "D8_BAT=%BUILD_TOOLS%\d8.bat"
set "ZIPALIGN=%BUILD_TOOLS%\zipalign.exe"
set "APKSIGNER_BAT=%BUILD_TOOLS%\apksigner.bat"

if not exist "%CXX%" (
    echo [ERROR] NDK clang++.exe not found at: %CXX%
    goto :fail
)
if not exist "%AAPT2%" (
    echo [ERROR] aapt2.exe not found at: %AAPT2%
    goto :fail
)
if not exist "%D8_BAT%" (
    echo [ERROR] d8.bat not found at: %D8_BAT%
    goto :fail
)
if not exist "%ANDROID_JAR%" (
    echo [ERROR] android.jar not found at: %ANDROID_JAR%
    goto :fail
)
if not exist "%ZIPALIGN%" (
    echo [ERROR] zipalign.exe not found at: %ZIPALIGN%
    goto :fail
)
if not exist "%APKSIGNER_BAT%" (
    echo [ERROR] apksigner.bat not found at: %APKSIGNER_BAT%
    goto :fail
)
if defined JAVA_HOME if not exist "%JAVAC%" (
    echo [ERROR] javac.exe not found at: %JAVAC%
    goto :fail
)
if defined JAVA_HOME if not exist "%JAR_EXE%" (
    echo [ERROR] jar.exe not found at: %JAR_EXE%
    goto :fail
)

set "OUT_DIR=build_apk"
set "OBJ_DIR=%OUT_DIR%\obj"
set "CLASSES_DIR=%OUT_DIR%\classes"
set "DEX_DIR=%OUT_DIR%\dex"
set "GEN_DIR=%OUT_DIR%\gen"
set "STAGE_DIR=%OUT_DIR%\stage"
set "LIB_ABI_DIR=%STAGE_DIR%\lib\arm64-v8a"

if exist "%OUT_DIR%" rmdir /s /q "%OUT_DIR%"
mkdir "%OBJ_DIR%" "%CLASSES_DIR%" "%DEX_DIR%" "%GEN_DIR%" "%LIB_ABI_DIR%"

rem --- 2. Compile isolated ARM64 NEON + VLA SVE + Core + Guard + JNI into libzapt_v20.so ---
set "TARGET=--target=aarch64-linux-android29"
set "COMMON=%TARGET% -march=armv8-a -std=c++20 -O3 -fPIC -ffp-contract=off -fno-fast-math -fno-lto -Wall -Isrc -DZAPT_ENABLE_NEON -DZAPT_ENABLE_SVE -DZAPT_ANDROID_JNI"
set "SIMD_NEON=%TARGET% -march=armv8-a -std=c++20 -O3 -fPIC -ffp-contract=off -fno-fast-math -fno-lto -Wall -Isrc"
set "SIMD_SVE=%TARGET% -march=armv8-a+sve -std=c++20 -O3 -fPIC -ffp-contract=off -fno-fast-math -fno-lto -Wall -Isrc"

echo [1/7] Compiling isolated ARM64 NEON kernel (-fPIC, no-FMA, no-LTO)...
"%CXX%" %SIMD_NEON% -c src\isa\isa_neon.cpp -o "%OBJ_DIR%\isa_neon.o"
if errorlevel 1 goto :fail

echo [2/7] Compiling isolated ARM64 VLA SVE kernel (-fPIC, no-FMA, no-LTO)...
"%CXX%" %SIMD_SVE% -c src\isa\isa_sve.cpp -o "%OBJ_DIR%\isa_sve.o"
if errorlevel 1 goto :fail

echo [3/7] Compiling Core + Guard + Scalar + JNI Bridge (API 29+)...
for %%F in (
    src\core\scene_generator.cpp
    src\core\bvh_builder.cpp
    src\core\bvh_wide.cpp
    src\core\shader_bsdf.cpp
    src\core\cpu_topology.cpp
    src\core\bench_config.cpp
    src\core\thread_scheduler.cpp
    src\core\io_export.cpp
    src\guard\verify_guard.cpp
    src\guard\verify_parity.cpp
    src\isa\isa_scalar.cpp
    src\android\jni_bridge.cpp
) do (
    "%CXX%" %COMMON% -c %%F -o "%OBJ_DIR%\%%~nF.o"
    if errorlevel 1 goto :fail
)

echo [4/7] Linking 16KB-page-aligned shared library libzapt_v20.so...
"%CXX%" %TARGET% -shared -fno-lto -static-libstdc++ -Wl,-z,max-page-size=16384 -Wl,--build-id=sha1 ^
    "%OBJ_DIR%\scene_generator.o" ^
    "%OBJ_DIR%\bvh_builder.o" ^
    "%OBJ_DIR%\bvh_wide.o" ^
    "%OBJ_DIR%\shader_bsdf.o" ^
    "%OBJ_DIR%\cpu_topology.o" ^
    "%OBJ_DIR%\bench_config.o" ^
    "%OBJ_DIR%\thread_scheduler.o" ^
    "%OBJ_DIR%\io_export.o" ^
    "%OBJ_DIR%\verify_guard.o" ^
    "%OBJ_DIR%\verify_parity.o" ^
    "%OBJ_DIR%\isa_scalar.o" ^
    "%OBJ_DIR%\isa_neon.o" ^
    "%OBJ_DIR%\isa_sve.o" ^
    "%OBJ_DIR%\jni_bridge.o" ^
    -llog -ldl -o "%LIB_ABI_DIR%\libzapt_v20.so"
if errorlevel 1 goto :fail

rem --- 3. Compile Android resources (aapt2) and Java UI (javac -> jar -> d8) ---
echo [5/7] Compiling resources (aapt2) and Java sources (javac + jar + d8)...
"%AAPT2%" compile --dir android\res -o "%OUT_DIR%\res_compiled.zip"
if errorlevel 1 goto :fail

"%AAPT2%" link -o "%OUT_DIR%\res_only.apk" ^
    -I "%ANDROID_JAR%" ^
    --manifest android\AndroidManifest.xml ^
    --java "%GEN_DIR%" ^
    --min-sdk-version 29 ^
    --target-sdk-version 35 ^
    --version-code 200 ^
    --version-name "2.0" ^
    "%OUT_DIR%\res_compiled.zip"
if errorlevel 1 goto :fail

"%JAVAC%" --release 11 -encoding UTF-8 ^
    -classpath "%ANDROID_JAR%" ^
    -d "%CLASSES_DIR%" ^
    "%GEN_DIR%\com\zeoacinuz\pathtracer\R.java" ^
    android\java\com\zeoacinuz\pathtracer\NativeEngine.java ^
    android\java\com\zeoacinuz\pathtracer\ApkSelfTest.java ^
    android\java\com\zeoacinuz\pathtracer\MainActivity.java
if errorlevel 1 goto :fail

"%JAR_EXE%" cf "%OUT_DIR%\classes.jar" -C "%CLASSES_DIR%" .
if errorlevel 1 goto :fail

call "%D8_BAT%" --release --min-api 29 --lib "%ANDROID_JAR%" --output "%DEX_DIR%" "%OUT_DIR%\classes.jar"
if errorlevel 1 goto :fail

rem --- 4. Assemble uncompressed .so + classes.dex into APK (STORE mode) ---
echo [6/7] Packaging APK with uncompressed 16KB-aligned native library...
copy /y "%DEX_DIR%\classes.dex" "%STAGE_DIR%\classes.dex" >nul
if errorlevel 1 goto :fail

"%JAVA_EXE%" android\PackApk.java "%OUT_DIR%\res_only.apk" "%OUT_DIR%\unaligned.apk" "%STAGE_DIR%\classes.dex" "%LIB_ABI_DIR%\libzapt_v20.so"
if errorlevel 1 goto :fail

rem --- 5. Page-align (-P 16) and sign with local self-signed keystore (APK Sig v1/v2/v3) ---
echo [7/7] Aligning (-P 16), signing (v1/v2/v3), and verifying APK...
"%ZIPALIGN%" -P 16 -f 4 "%OUT_DIR%\unaligned.apk" "%OUT_DIR%\aligned.apk"
if errorlevel 1 goto :fail

set "KEYSTORE=zapt_local.keystore"
if not exist "%KEYSTORE%" (
    echo       Generating local self-signed keystore ^(%KEYSTORE%^)...
    "%KEYTOOL%" -genkeypair -noprompt ^
        -keystore "%KEYSTORE%" ^
        -alias zapt_release ^
        -keyalg RSA -keysize 2048 -validity 10000 ^
        -storepass zapt2026 -keypass zapt2026 ^
        -dname "CN=Zeo_Acinuz, OU=PathTracer, O=Zeo_Acinuz, L=Local, ST=NA, C=US"
    if errorlevel 1 goto :fail
)

set "FINAL_APK=%OUT_DIR%\ZeoAcinuzPathTracer_V20_ARM64.apk"
call "%APKSIGNER_BAT%" sign ^
    --ks "%KEYSTORE%" ^
    --ks-key-alias zapt_release ^
    --ks-pass pass:zapt2026 ^
    --key-pass pass:zapt2026 ^
    --v1-signing-enabled false ^
    --v2-signing-enabled true ^
    --v3-signing-enabled true ^
    --out "%FINAL_APK%" ^
    "%OUT_DIR%\aligned.apk"
if errorlevel 1 goto :fail

call "%APKSIGNER_BAT%" verify --print-certs "%FINAL_APK%"
if errorlevel 1 goto :fail

"%ZIPALIGN%" -c -P 16 4 "%FINAL_APK%"
if errorlevel 1 goto :fail

echo.
echo [OK] Signed 16KB-aligned APK ready: %FINAL_APK%
certutil -hashfile "%FINAL_APK%" SHA256
if "%NO_PAUSE%"=="0" pause
exit /b 0

:fail
echo.
echo [FAIL] Android ARM64 APK build failed.
if "%NO_PAUSE%"=="0" pause
exit /b 1
