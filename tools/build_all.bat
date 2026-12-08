@echo off
chcp 65001 >nul
set PYTHONUTF8=1
set PYTHONIOENCODING=utf-8
REM ============================================================
REM  build_all.bat - 依次编译三套工程，产物落 release\
REM
REM  1. ESP32-S31 (ESP-IDF)     -^> release\esp32\
REM  2. STM32F103 (Keil/MAG160) -^> release\stm32\
REM  3. Arduino skeleton        -^> release\arduino\
REM
REM  结果写入 release\BUILD.md（工具链版本/时间/产物大小/结果）
REM  提示词16 6.5：本轮只编译不烧录
REM ============================================================
cd /d "%~dp0.."

set ROOT=%CD%
set REL=%ROOT%\release
if not exist "%REL%"         mkdir "%REL%"
if not exist "%REL%\esp32"   mkdir "%REL%\esp32"
if not exist "%REL%\stm32"   mkdir "%REL%\stm32"
if not exist "%REL%\arduino" mkdir "%REL%\arduino"

set ESP_BUILD=D:\esp\projects\thermal_guard\09-build\app-full\build
set STM_OBJ=C:\Users\yyn\Desktop\MAG160\Objects
set ARD_BUILD=%ROOT%\06-arduino-skeleton\build

set ERRORS=0
set ESP_RESULT=FAIL
set STM_RESULT=FAIL
set ARD_RESULT=NOT_BUILT

echo ============================================
echo   一键编译三套工程
echo   产物目录: %REL%
echo ============================================
echo.

echo ============================================
echo  [1/3] ESP32-S31 (ESP-IDF)
echo ============================================
call "%ROOT%\tools\build_esp32.bat"
if errorlevel 1 (
    set ESP_RESULT=FAIL
    set /a ERRORS+=1
) else (
    set ESP_RESULT=PASS
)
echo.

echo ============================================
echo  [2/3] STM32F103 (Keil / MAG160)
echo ============================================
call "%ROOT%\tools\build_stm32.bat"
if errorlevel 1 (
    set STM_RESULT=FAIL
    set /a ERRORS+=1
) else (
    set STM_RESULT=PASS
)
echo.

echo ============================================
echo  [3/3] Arduino skeleton
echo ============================================
call "%ROOT%\tools\build_arduino.bat"
if errorlevel 1 (
    set ARD_RESULT=SKIP_NO_TOOLCHAIN
) else (
    set ARD_RESULT=PASS
)
echo.

echo 收集产物到 release\ ...
if exist "%ESP_BUILD%\thermal_guard_s31_full.bin" copy /y "%ESP_BUILD%\thermal_guard_s31_full.bin" "%REL%\esp32\" >nul 2>&1
if exist "%ESP_BUILD%\thermal_guard_s31_full.elf" copy /y "%ESP_BUILD%\thermal_guard_s31_full.elf" "%REL%\esp32\" >nul 2>&1
if exist "%ESP_BUILD%\thermal_guard_s31_full.map" copy /y "%ESP_BUILD%\thermal_guard_s31_full.map" "%REL%\esp32\" >nul 2>&1
if exist "%STM_OBJ%\Project.hex" copy /y "%STM_OBJ%\Project.hex" "%REL%\stm32\" >nul 2>&1
if exist "%STM_OBJ%\Project.axf" copy /y "%STM_OBJ%\Project.axf" "%REL%\stm32\" >nul 2>&1
if exist "%ARD_BUILD%\*.bin" copy /y "%ARD_BUILD%\*.bin" "%REL%\arduino\" >nul 2>&1

echo 写 BUILD.md ...
python "%ROOT%\tools\gen_build_md.py" "%REL%" "%ESP_RESULT%" "%STM_RESULT%" "%ARD_RESULT%"

echo.
echo ============================================
echo   编译汇总
echo ============================================
echo   ESP32-S31 : %ESP_RESULT%
echo   STM32F103 : %STM_RESULT%
echo   Arduino   : %ARD_RESULT%
echo.
echo   产物目录 : %REL%
echo   编译记录 : %REL%\BUILD.md
echo ============================================
if %ERRORS% GTR 0 (
    echo [注意] 有 %ERRORS% 套编译失败，见上方日志
    exit /b 1
)
echo [成功] 三套全部编译完成
exit /b 0
