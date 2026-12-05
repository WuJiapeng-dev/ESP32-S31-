@echo off
chcp 65001 >nul
title 编译 STM32F103 固件
cd /d "%~dp0"

set UV4=D:\Keil_v5\UV4\UV4.exe

echo ============================================
echo   编译 STM32F103 从机固件
echo ============================================
echo.

if not exist "%UV4%" (
    echo [错误] 找不到 Keil: %UV4%
    echo        请确认 Keil 安装路径，或改用 Keil 图形界面打开工程
    echo.
    pause
    exit /b 1
)

if not exist "02-slave-stm32f103\thermal_guard_f103.uvprojx" (
    echo [错误] 找不到工程文件 thermal_guard_f103.uvprojx
    echo.
    pause
    exit /b 1
)

echo 正在编译...
"%UV4%" -r "%~dp002-slave-stm32f103\thermal_guard_f103.uvprojx" -j0 -o "%~dp002-slave-stm32f103\build_uv4.log"

echo.
echo ============================================
echo   编译日志（末尾）:
echo ============================================
powershell -NoProfile -Command "Get-Content '02-slave-stm32f103\build_uv4.log' -ErrorAction SilentlyContinue | Select-Object -Last 15"

echo.
if exist "02-slave-stm32f103\Objects\thermal_guard_f103.hex" (
    echo [成功] 已生成 hex 文件:
    echo        02-slave-stm32f103\Objects\thermal_guard_f103.hex
    echo.
    echo        用 ST-Link Utility / STM32CubeProgrammer 烧录此文件
    echo        或双击打开 thermal_guard_f103.uvprojx 按 F8
) else (
    echo [失败] 未生成 hex，请检查上方日志
)
echo ============================================
pause
