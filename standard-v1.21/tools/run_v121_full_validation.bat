@echo off
setlocal
cd /d "%~dp0"
set "WS=%~dp0.."
set "EXE=%WS%\build\ZeoAcinuzPathTracer_V121.exe"
set "TOOLS=%~dp0"
set "CSV=%TOOLS%hwinfo_v121.csv"
set "BUNDLE=%TOOLS%v121_validation_bundle.txt"
set "TMPOUT=%TOOLS%_tmp_v121.txt"

if not exist "%EXE%" (
    echo [ERROR] Executable not found: %EXE%
    echo Double-click build.bat in the standard-v1.21 folder first.
    pause
    exit /b 1
)

echo ========================================================================
echo  Zeo_Acinuz Path Tracer Benchmark V1.21 - Full Function Validation
echo ========================================================================
echo Executable: %EXE%
echo.
echo 8 Tests covering EVERY V1.21 feature (~2 mins total on 16-core CPU):
echo   [1/8] CLI Help + CPU/Topology/ISA Detection
echo   [2/8] 4-ISA Bit-Exact Parity (Scalar, SSE4.2, AVX2, AVX-512)
echo   [3/8] Single-Thread (1C/1T) + JSON Export
echo   [4/8] Single-Core (1C/SMT)
echo   [5/8] All-Core No-SMT (Physical Cores Only)
echo   [6/8] Custom Pinning (4C/8T) + 16x16 Bucket Size Override
echo   [7/8] 2K Resolution + Detail 2 (981k tris) + BMP & JSON Export
echo   [8/8] 60s Sustained Thermal Loop + Multi-Pass SHA Stability
echo.
echo (Optional) Start HWiNFO64 Sensor Logging to:
echo   %CSV%
echo Press any key to start V1.21 Full Validation...
echo.
pause

> "%BUNDLE%" (
    echo === ZEO_ACINUZ PATH TRACER BENCHMARK V1.21 FULL VALIDATION BUNDLE ===
    echo START_WALL=%DATE% %TIME%
    echo --- EXE SHA-256 ---
)
certutil -hashfile "%EXE%" SHA256 >> "%BUNDLE%" 2>&1

call :run_case 1 V121_Help_SystemDetect     --help
call :run_case 2 V121_Verify_4ISA_D1        --cli --verify-isa --res 1080p --spp 16 --detail 1
call :run_case 3 V121_SingleThread_1C1T     --cli --mode single-thread --res 1080p --spp 16 --detail 1 --json "%TOOLS%v121_st.json"
call :run_case 4 V121_SingleCore_1CSMT      --cli --mode single-core --res 1080p --spp 16 --detail 1
call :run_case 5 V121_AllCore_NoSMT         --cli --mode nosmt --res 1080p --spp 16 --detail 1
call :run_case 6 V121_Custom_4C8T_Bkt16     --cli --cores 4 --threads 8 --bucket 16 --res 1080p --spp 16 --detail 1
call :run_case 7 V121_2K_Detail2_BMP_JSON   --cli --res 2k --spp 8 --detail 2 --bmp "%TOOLS%v121_2k_d2.bmp" --json "%TOOLS%v121_2k_d2.json"
call :run_case 8 V121_Sustained_60s_Soak    --cli --res 1080p --spp 16 --detail 1 --duration 60

>> "%BUNDLE%" (
    echo.
    echo === OUTPUT FILE CHECKS ===
)
for %%F in ("%TOOLS%v121_st.json" "%TOOLS%v121_2k_d2.json" "%TOOLS%v121_2k_d2.bmp") do (
    if exist "%%~F" (
        >> "%BUNDLE%" echo [OK] %%~nxF size=%%~zF bytes
    ) else (
        >> "%BUNDLE%" echo [MISSING] %%~nxF
    )
)
if exist "%TMPOUT%" del /q "%TMPOUT%"

echo.
echo ========================================================================
echo  All 8 V1.21 validation tests finished!
echo  Stop HWiNFO64 logging (if running), then press any key to finalize bundle.
echo ========================================================================
pause

if exist "%CSV%" (
    >> "%BUNDLE%" echo.
    >> "%BUNDLE%" echo === BEGIN HWINFO64 CSV ===
    type "%CSV%" >> "%BUNDLE%"
    >> "%BUNDLE%" echo.
    >> "%BUNDLE%" echo === END HWINFO64 CSV ===
) else (
    >> "%BUNDLE%" echo.
    >> "%BUNDLE%" echo === HWINFO64 CSV NOT FOUND AT %CSV% ===
)
echo [OK] Saved bundle: %BUNDLE%
pause
exit /b 0

:run_case
set "IDX=%~1"
set "NAME=%~2"
shift
shift
set "ARGS="
:arg_loop
if "%~1"=="" goto arg_done
if defined ARGS (set "ARGS=%ARGS% %1") else (set "ARGS=%1")
shift
goto arg_loop
:arg_done
echo.
echo [%IDX%/8] Running %NAME% ...
set "T_START=%DATE% %TIME%"
"%EXE%" %ARGS% > "%TMPOUT%" 2>&1
set "RC=%ERRORLEVEL%"
set "T_END=%DATE% %TIME%"
type "%TMPOUT%"
>> "%BUNDLE%" (
    echo.
    echo === RUN_START %NAME% ===
    echo ARGS=%ARGS%
    echo START=%T_START%
    echo END=%T_END%
    echo EXIT=%RC%
)
type "%TMPOUT%" >> "%BUNDLE%"
>> "%BUNDLE%" echo === RUN_END %NAME% ===
echo     -^> Finished %NAME% (exit %RC%)
if not "%IDX%"=="8" ping -n 4 127.0.0.1 >nul
exit /b 0
