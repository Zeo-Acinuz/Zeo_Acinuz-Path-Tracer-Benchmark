@echo off
setlocal EnableExtensions

rem ============================================================================
rem  Zeo_Acinuz Path Tracer Benchmark V2.01 - Pure-CMD Android ARM64 APK Builder
rem  Zero Android Studio, zero Gradle, zero third-party dependencies.
rem  Target: All ARM64 Android 10..16+ devices (API 29..35+, 16 KB page aligned)
rem          Runtime ISA dispatch: Scalar -> NEON (mandatory) -> SVE (HWCAP_SVE)
rem  Auto-detects Android NDK, SDK Build-Tools (latest complete), SDK Platform
rem  (android-35 or latest API 29+), and JDK 17+ from standard env vars & paths.
rem
rem  Usage:
rem    build_android_apk.bat [--werror] [--nopause]  Full APK build (build_apk\)
rem    build_android_apk.bat clean [--nopause]       Remove build_apk\ directory
rem ============================================================================

set "REPO_DIR=%~dp0"
if "%REPO_DIR:~-1%"=="\" set "REPO_DIR=%REPO_DIR:~0,-1%"
cd /d "%REPO_DIR%"

set "TARGET_ACT=all"
set "NO_PAUSE=0"
set "WERROR=0"

:parse_args
if "%~1"=="" goto :args_done
if /i "%~1"=="--nopause" (
    set "NO_PAUSE=1"
    shift
    goto :parse_args
)
if /i "%~1"=="--werror" (
    set "WERROR=1"
    shift
    goto :parse_args
)
if /i "%~1"=="clean" (
    set "TARGET_ACT=clean"
    shift
    goto :parse_args
)
if /i "%~1"=="--clean" (
    set "TARGET_ACT=clean"
    shift
    goto :parse_args
)
if /i "%~1"=="all" (
    set "TARGET_ACT=all"
    shift
    goto :parse_args
)
echo [WARN] Ignoring unrecognized option: "%~1"
shift
goto :parse_args

:args_done
if /i "%TARGET_ACT%"=="clean" (
    if exist build_apk rmdir /s /q build_apk
    echo [CLEAN] Removed build_apk\ directory.
    if "%NO_PAUSE%"=="0" pause
    exit /b 0
)

rem --- 1. Normalize env hints & auto-detect SDK, NDK, Build-Tools, Platform, JDK ---
call :strip_path NDK_ROOT
call :strip_path ANDROID_NDK_ROOT
call :strip_path ANDROID_NDK_HOME
call :strip_path ANDROID_NDK
call :strip_path ANDROID_SDK_ROOT
call :strip_path ANDROID_HOME
call :strip_path JAVA_HOME

rem 1a. Android SDK root
set "RESOLVED_SDK="
if defined ANDROID_SDK_ROOT call :probe_sdk_dir "%ANDROID_SDK_ROOT%"
if not defined RESOLVED_SDK if defined ANDROID_HOME call :probe_sdk_dir "%ANDROID_HOME%"
if not defined RESOLVED_SDK if defined LOCALAPPDATA call :probe_sdk_dir "%LOCALAPPDATA%\Android\Sdk"
if not defined RESOLVED_SDK if defined USERPROFILE  call :probe_sdk_dir "%USERPROFILE%\Android\Sdk"
if not defined RESOLVED_SDK call :probe_sdk_dir "C:\Android\sdk"
if not defined RESOLVED_SDK call :probe_sdk_dir "C:\Android"
if not defined RESOLVED_SDK (
    echo [ERROR] Android SDK not found ^(checked ANDROID_SDK_ROOT, ANDROID_HOME, LOCALAPPDATA\Android\Sdk, C:\Android^).
    echo         Set ANDROID_SDK_ROOT=C:\path\to\Android\Sdk and retry.
    goto :fail
)
set "ANDROID_SDK_ROOT=%RESOLVED_SDK%"

rem 1b. Android NDK clang++.exe
set "CXX="
set "RESOLVED_NDK="
if defined NDK_ROOT         call :probe_ndk_dir "%NDK_ROOT%"
if not defined CXX if defined ANDROID_NDK_ROOT call :probe_ndk_dir "%ANDROID_NDK_ROOT%"
if not defined CXX if defined ANDROID_NDK_HOME call :probe_ndk_dir "%ANDROID_NDK_HOME%"
if not defined CXX if defined ANDROID_NDK      call :probe_ndk_dir "%ANDROID_NDK%"
if not defined CXX call :scan_ndk_parent "%ANDROID_SDK_ROOT%"
if not defined CXX if defined ANDROID_HOME     call :scan_ndk_parent "%ANDROID_HOME%"
if not defined CXX if defined LOCALAPPDATA     call :scan_ndk_parent "%LOCALAPPDATA%\Android\Sdk"
if not defined CXX if defined USERPROFILE      call :scan_ndk_parent "%USERPROFILE%\Android\Sdk"
if not defined CXX call :scan_ndk_parent "C:\Android\sdk"
if not defined CXX call :scan_ndk_parent "C:\Android"
if not defined CXX call :probe_ndk_dir "C:\Android\ndk-r30"
if not defined CXX (
    for /d %%D in ("C:\Android\ndk*" "C:\Android\android-ndk*" "%ProgramFiles%\Android\ndk*" "%ProgramFiles%\Android\android-ndk*") do (
        call :probe_ndk_dir "%%~D"
    )
)
if not defined CXX (
    echo [ERROR] Android NDK clang++.exe not found ^(checked NDK_ROOT, ANDROID_NDK_*, SDK\ndk, C:\Android^).
    echo         Set NDK_ROOT=C:\path\to\android-ndk and retry.
    goto :fail
)

rem 1c. SDK Build-Tools (pick latest complete version containing aapt2, d8, zipalign, apksigner)
set "BUILD_TOOLS="
if exist "%ANDROID_SDK_ROOT%\build-tools" (
    for /d %%B in ("%ANDROID_SDK_ROOT%\build-tools\*") do (
        if exist "%%~B\aapt2.exe" if exist "%%~B\d8.bat" if exist "%%~B\zipalign.exe" if exist "%%~B\apksigner.bat" (
            set "BUILD_TOOLS=%%~B"
        )
    )
)
if not defined BUILD_TOOLS (
    echo [ERROR] Complete Android SDK Build-Tools ^(aapt2, d8, zipalign, apksigner^) not found under:
    echo         "%ANDROID_SDK_ROOT%\build-tools"
    goto :fail
)
set "AAPT2=%BUILD_TOOLS%\aapt2.exe"
set "D8_BAT=%BUILD_TOOLS%\d8.bat"
set "ZIPALIGN=%BUILD_TOOLS%\zipalign.exe"
set "APKSIGNER_BAT=%BUILD_TOOLS%\apksigner.bat"

rem 1d. SDK Platform android.jar (prefer android-35, else highest installed API 29+)
set "ANDROID_JAR="
if exist "%ANDROID_SDK_ROOT%\platforms\android-35\android.jar" (
    set "ANDROID_JAR=%ANDROID_SDK_ROOT%\platforms\android-35\android.jar"
)
if not defined ANDROID_JAR (
    for %%A in (37 36 35 34 33 32 31 30 29) do (
        if not defined ANDROID_JAR if exist "%ANDROID_SDK_ROOT%\platforms\android-%%A\android.jar" (
            set "ANDROID_JAR=%ANDROID_SDK_ROOT%\platforms\android-%%A\android.jar"
        )
    )
)
if not defined ANDROID_JAR if exist "%ANDROID_SDK_ROOT%\platforms" (
    for /d %%P in ("%ANDROID_SDK_ROOT%\platforms\android-*") do (
        if exist "%%~P\android.jar" set "ANDROID_JAR=%%~P\android.jar"
    )
)
if not defined ANDROID_JAR (
    echo [ERROR] Android SDK platform android.jar ^(API 29+^) not found under:
    echo         "%ANDROID_SDK_ROOT%\platforms"
    goto :fail
)

rem 1e. JDK 17+ (check JAVA_HOME, C:\Android\jdk*, Program Files JDKs, Android Studio JBR, PATH)
set "RESOLVED_JDK="
if defined JAVA_HOME call :probe_jdk_dir "%JAVA_HOME%"
if not defined RESOLVED_JDK call :probe_jdk_dir "C:\Android\jdk-17"
if not defined RESOLVED_JDK for /d %%J in ("C:\Android\jdk*") do call :probe_jdk_dir "%%~J"
if not defined RESOLVED_JDK for /d %%J in ("%ProgramFiles%\Java\jdk*") do call :probe_jdk_dir "%%~J"
if not defined RESOLVED_JDK for /d %%J in ("%ProgramFiles%\Eclipse Adoptium\jdk*") do call :probe_jdk_dir "%%~J"
if not defined RESOLVED_JDK for /d %%J in ("%ProgramFiles%\Microsoft\jdk*") do call :probe_jdk_dir "%%~J"
if not defined RESOLVED_JDK for /d %%J in ("%ProgramFiles%\Zulu\zulu*") do call :probe_jdk_dir "%%~J"
if not defined RESOLVED_JDK for /d %%J in ("%ProgramFiles%\BellSoft\LibericaJDK*") do call :probe_jdk_dir "%%~J"
if not defined RESOLVED_JDK call :probe_jdk_dir "%ProgramFiles%\Android\Android Studio\jbr"

if not defined RESOLVED_JDK goto :java_from_path
set "JAVA_HOME=%RESOLVED_JDK%"
rem Flat line (outside parens) keeps PATH update immune to parens/quotes in existing PATH
set "PATH=%JAVA_HOME%\bin;%PATH%"
set "JAVAC=%JAVA_HOME%\bin\javac.exe"
set "JAR_EXE=%JAVA_HOME%\bin\jar.exe"
set "KEYTOOL=%JAVA_HOME%\bin\keytool.exe"
set "JAVA_EXE=%JAVA_HOME%\bin\java.exe"
goto :toolchain_ready

:java_from_path
set "JAVAC=javac.exe"
set "JAR_EXE=jar.exe"
set "KEYTOOL=keytool.exe"
set "JAVA_EXE=java.exe"
where javac.exe >nul 2>&1 || (echo [ERROR] javac.exe not found in PATH and no JDK was auto-detected. & goto :fail)
where jar.exe >nul 2>&1 || (echo [ERROR] jar.exe not found in PATH and no JDK was auto-detected. & goto :fail)
where java.exe >nul 2>&1 || (echo [ERROR] java.exe not found in PATH and no JDK was auto-detected. & goto :fail)
where keytool.exe >nul 2>&1 || (echo [ERROR] keytool.exe not found in PATH and no JDK was auto-detected. & goto :fail)

:toolchain_ready
echo [SDK] NDK        : "%RESOLVED_NDK%"
echo [SDK] BuildTools : "%BUILD_TOOLS%"
echo [SDK] Platform   : "%ANDROID_JAR%"
if defined JAVA_HOME (
    echo [SDK] JDK        : "%JAVA_HOME%"
) else (
    echo [SDK] JDK        : ^(from PATH^)
)

set "OUT_DIR=build_apk"
set "OBJ_DIR=%OUT_DIR%\obj"
set "CLASSES_DIR=%OUT_DIR%\classes"
set "DEX_DIR=%OUT_DIR%\dex"
set "GEN_DIR=%OUT_DIR%\gen"
set "STAGE_DIR=%OUT_DIR%\stage"
set "LIB_ABI_DIR=%STAGE_DIR%\lib\arm64-v8a"

if exist "%OUT_DIR%" (
    rmdir /s /q "%OUT_DIR%"
    if errorlevel 1 (
        echo [ERROR] Failed to clean existing "%OUT_DIR%" directory ^(close locked files/Explorer windows^).
        goto :fail
    )
)
mkdir "%OBJ_DIR%" "%CLASSES_DIR%" "%DEX_DIR%" "%GEN_DIR%" "%LIB_ABI_DIR%"
if errorlevel 1 (
    echo [ERROR] Failed to create staging directories under "%OUT_DIR%".
    goto :fail
)

rem --- 2. Compile isolated ARM64 NEON + VLA SVE + Core + Guard + JNI into libzapt_v20.so ---
set "WARN_FLAGS=-Wall -Wextra"
if "%WERROR%"=="1" set "WARN_FLAGS=-Wall -Wextra -Werror"

set "TARGET=--target=aarch64-linux-android29"
set "COMMON=%TARGET% -march=armv8-a -std=c++20 -O3 -fPIC -ffp-contract=off -fno-fast-math -fno-lto %WARN_FLAGS% -Isrc -DZAPT_ENABLE_NEON -DZAPT_ENABLE_SVE -DZAPT_ANDROID_JNI"
set "SIMD_NEON=%TARGET% -march=armv8-a -std=c++20 -O3 -fPIC -ffp-contract=off -fno-fast-math -fno-lto %WARN_FLAGS% -Isrc"
set "SIMD_SVE=%TARGET% -march=armv8-a+sve -std=c++20 -O3 -fPIC -ffp-contract=off -fno-fast-math -fno-lto %WARN_FLAGS% -Isrc"

echo [1/7] Compiling isolated ARM64 NEON kernel ^(-fPIC, no-FMA, no-LTO^)...
"%CXX%" %SIMD_NEON% -c "src\isa\isa_neon.cpp" -o "%OBJ_DIR%\isa_neon.o"
if errorlevel 1 goto :fail

echo [2/7] Compiling isolated ARM64 VLA SVE kernel ^(-fPIC, no-FMA, no-LTO^)...
"%CXX%" %SIMD_SVE% -c "src\isa\isa_sve.cpp" -o "%OBJ_DIR%\isa_sve.o"
if errorlevel 1 goto :fail

echo [3/7] Compiling Core + Guard + Scalar + JNI Bridge ^(API 29+^)...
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
    "%CXX%" %COMMON% -c "%%~F" -o "%OBJ_DIR%\%%~nF.o"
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
echo [5/7] Compiling resources ^(aapt2^) and Java sources ^(javac + jar + d8^)...
"%AAPT2%" compile --dir android\res -o "%OUT_DIR%\res_compiled.zip"
if errorlevel 1 goto :fail

"%AAPT2%" link -o "%OUT_DIR%\res_only.apk" ^
    -I "%ANDROID_JAR%" ^
    --manifest android\AndroidManifest.xml ^
    --java "%GEN_DIR%" ^
    --min-sdk-version 29 ^
    --target-sdk-version 35 ^
    --version-code 201 ^
    --version-name "2.01" ^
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

rem --- 5. Page-align (-P 16) and sign with local self-signed keystore (APK Sig v2/v3) ---
echo [7/7] Aligning ^(-P 16^), signing ^(v2/v3^), and verifying APK...
"%ZIPALIGN%" -P 16 -f 4 "%OUT_DIR%\unaligned.apk" "%OUT_DIR%\aligned.apk"
if errorlevel 1 goto :fail

set "KEYSTORE=zapt_local.keystore"
if not exist "%KEYSTORE%" (
    echo       Generating local self-signed keystore ^("%KEYSTORE%"^)...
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
echo [OK] Signed 16KB-aligned APK ready: "%FINAL_APK%"
certutil -hashfile "%FINAL_APK%" SHA256
if "%NO_PAUSE%"=="0" pause
exit /b 0

:probe_sdk_dir
set "_PSD=%~1"
call :strip_path _PSD
if exist "%_PSD%\build-tools" (
    set "RESOLVED_SDK=%_PSD%"
    exit /b 0
)
if exist "%_PSD%\platforms" (
    set "RESOLVED_SDK=%_PSD%"
    exit /b 0
)
exit /b 0

:scan_ndk_parent
set "_SNP=%~1"
call :strip_path _SNP
if exist "%_SNP%\ndk" (
    for /d %%N in ("%_SNP%\ndk\*") do call :probe_ndk_dir "%%~N"
)
if not defined CXX if exist "%_SNP%\ndk-bundle" call :probe_ndk_dir "%_SNP%\ndk-bundle"
exit /b 0

:probe_ndk_dir
set "_PND=%~1"
call :strip_path _PND
if exist "%_PND%\toolchains\llvm\prebuilt\windows-x86_64\bin\clang++.exe" (
    set "RESOLVED_NDK=%_PND%"
    set "CXX=%_PND%\toolchains\llvm\prebuilt\windows-x86_64\bin\clang++.exe"
    exit /b 0
)
if exist "%_PND%\toolchains\llvm\prebuilt\windows\bin\clang++.exe" (
    set "RESOLVED_NDK=%_PND%"
    set "CXX=%_PND%\toolchains\llvm\prebuilt\windows\bin\clang++.exe"
    exit /b 0
)
exit /b 0

:probe_jdk_dir
set "_PJD=%~1"
call :strip_path _PJD
if exist "%_PJD%\bin\javac.exe" if exist "%_PJD%\bin\jar.exe" if exist "%_PJD%\bin\java.exe" if exist "%_PJD%\bin\keytool.exe" (
    set "RESOLVED_JDK=%_PJD%"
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
echo [FAIL] Android ARM64 APK build failed.
if "%NO_PAUSE%"=="0" pause
exit /b 1
