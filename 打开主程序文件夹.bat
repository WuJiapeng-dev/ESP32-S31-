@echo off
chcp 65001 >nul
title 打开主程序所在文件夹
cd /d "%~dp0"

:menu
cls
echo ============================================
echo   快速定位主程序
echo ============================================
echo.
echo   [1] ESP32-S31 热像主程序  (smoke-02\main\main.cpp)
echo   [2] ESP32-S31 所有固件目录 (09-build)
echo   [3] STM32F103 主程序       (User\main.c)
echo   [4] STM32F103 整个工程     (02-slave-stm32f103)
echo   [5] Word 文档目录          (docs\word)
echo   [6] 接线表                 (WIRING.md 所在目录)
echo   [0] 退出
echo.
echo ============================================
set /p choice=请输入序号:
if not defined choice goto :EOF

if "%choice%"=="1" (
    start "" "09-build\smoke-02\main"
    goto menu
)
if "%choice%"=="2" (
    start "" "09-build"
    goto menu
)
if "%choice%"=="3" (
    start "" "02-slave-stm32f103\User"
    goto menu
)
if "%choice%"=="4" (
    start "" "02-slave-stm32f103"
    goto menu
)
if "%choice%"=="5" (
    start "" "docs\word"
    goto menu
)
if "%choice%"=="6" (
    start "" "."
    goto menu
)
if "%choice%"=="0" exit /b 0

goto menu
