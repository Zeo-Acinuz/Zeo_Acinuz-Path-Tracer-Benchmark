@echo off
setlocal
cd /d "%~dp0"
set "WS=%~dp0.."
set "EXE=%WS%\build\ZeoAcinuzPathTracer_V121X.exe"
set "TOOLS=%~dp0"
set "CSV=%TOOLS%hwinfo_v121x.csv"
set "BUNDLE=%TOOLS%v121x_validation_bundle.txt"
set "TMPOUT=%TOOLS%_tmp_v121x.txt"

if not exist "%EXE%" (
    echo [ERROR] Executable not found: %EXE%
    echo Double-click build.bat in the xtreme-v1.21x folder first.
    pause
    exit /b 1
)

echo ========================================================================
echo  Zeo_Acinuz Path Tracer Benchmark V1.21X - Full Function Validation
echo ========================================================================
echo Executable: %EXE%
echo.
echo 8 Tests covering EVERY V1.21X feature (~4 mins total on 16-core CPU):
echo   [1/8] CLI Help + Verify Guard Environment + EXE Self-Hash
echo   [2/8] Official Classic Check All-Core (Golden Full SHA + Spot + JSON)
echo   [3/8] 4-ISA Parity + Golden Sentinel + 64-px Spot-Verify
echo   [4/8] Official Classic Check Single-Thread (1C/1T)
echo   [5/8] Official Classic Check Single-Core (1C/SMT)
echo   [6/8] Custom Diagnostic (Detail 3 2.67M tris, 8C/8T, 16x16, Unofficial Tag)
echo   [7/8] Official XTREME-1080P All-Core (1080p 128spp D4 4.48M tris 8b)
echo   [8/8] Official XTREME-4K All-Core (4K 256spp D4 4.48M tris 8b + BMP + JSON)
echo.
echo (Optional) Start HWiNFO64 Sensor Logging to:
echo   %CSV%
echo Press any key to start V1.21X Full Validation...
echo.
pause

> "%BUNDLE%" (
    echo === ZEO_ACINUZ PATH TRACER BENCHMARK V1.21X FULL VALIDATION BUNDLE ===
    echo START_WALL=%DATE% %TIME%
    echo --- EXE SHA-256 ---
)
certutil -hashfile "%EXE%" SHA256 >> "%BUNDLE%" 2>&1

call :run_case 1 V121X_Help_GuardEnv         --help
call :run_case 2 V121X_Official_Classic_All  --cli --preset classic --mode all --json "%TOOLS%v121x_classic.json"
call :run_case 3 V121X_Verify_4ISA_Sentinel  --cli --preset classic --verify-isa
call :run_case 4 V121X_Official_Classic_ST   --cli --preset classic --mode single-thread
call :run_case 5 V121X_Official_Classic_SC   --cli --preset classic --mode single-core
call :run_case 6 V121X_Custom_D3_8C8T_Bkt16  --cli --preset custom --res 1080p --spp 8 --detail 3 --bounces 6 --cores 8 --threads 8 --bucket 16 --json "%TOOLS%v121x_custom.json"
call :run_case 7 V121X_Official_Xtreme1080p  --cli --preset xtreme1080p --mode all --json "%TOOLS%v121x_1080p.json"
call :run_case 8 V121X_Official_Xtreme4K     --cli --preset xtreme4k --mode all --json "%TOOLS%v121x_4k.json" --bmp "%TOOLS%v121x_4k.bmp"

>> "%BUNDLE%" (
    echo.
    echo === OUTPUT FILE CHECKS ===
)
for %%F in ("%TOOLS%v121x_classic.json" "%TOOLS%v121x_custom.json" "%TOOLS%v121x_1080p.json" "%TOOLS%v121x_4k.json" "%TOOLS%v121x_4k.bmp") do (
    if exist "%%~F" (
        >> "%BUNDLE%" echo [OK] %%~nxF size=%%~zF bytes
    ) else (
        >> "%BUNDLE%" echo [MISSING] %%~nxF
    )
)
if exist "%TMPOUT%" del /q "%TMPOUT%"

echo.
echo ========================================================================
echo  All 8 V1.21X validation tests finished!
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
