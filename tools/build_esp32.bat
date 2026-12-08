@echo off
chcp 65001 >nul
REM ============================================================
REM  build_esp32.bat - 编译 ESP32-S31 整机固件（ESP-IDF）
REM
REM  工程：01-host-esp32s31\main\main.cpp（整机装配）
REM  构建：09-build\build_module.ps1 -Target app-full
REM        （自动同步到 ASCII 暂存目录再编译，因 ESP-IDF 不支持中文路径）
REM  产物：D:\esp\projects\thermal_guard\09-build\app-full\build\
REM ============================================================
cd /d "%~dp0.."

echo ============================================
echo   编译 ESP32-S31 整机固件
echo ============================================
echo.

if not exist "09-build\build_module.ps1" (
    echo [错误] 找不到 09-build\build_module.ps1
    exit /b 1
)

powershell -NoProfile -ExecutionPolicy Bypass -File "09-build\build_module.ps1" -Target app-full -Action build

set BIN=D:\esp\projects\thermal_guard\09-build\app-full\build\thermal_guard_s31_full.bin
set ELF=D:\esp\projects\thermal_guard\09-build\app-full\build\thermal_guard_s31_full.elf

echo.
if exist "%BIN%" (
    echo [成功] 产物:
    for %%F in ("%BIN%") do echo        %%~nxF  %%~zF 字节
    if exist "%ELF%" for %%F in ("%ELF%") do echo        %%~nxF  %%~zF 字节
    exit /b 0
) else (
    echo [失败] 未生成 bin，请检查上方日志
    exit /b 1
)
