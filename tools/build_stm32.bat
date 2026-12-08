@echo off
chcp 65001 >nul
REM ============================================================
REM  build_stm32.bat - 用 Keil 命令行编译 MAG160 (STM32F103)
REM
REM  工程：C:\Users\yyn\Desktop\MAG160\Project.uvprojx
REM  产物：C:\Users\yyn\Desktop\MAG160\Objects\Project.hex / .axf
REM
REM  说明：MAG160 是提示词16 2.5 指定的 STM32 施工地
REM ============================================================
cd /d "%~dp0.."

set UV4=D:\Keil_v5\UV4\UV4.exe
set PROJ=C:\Users\yyn\Desktop\MAG160\Project.uvprojx
set LOG=C:\Users\yyn\Desktop\MAG160\build_uv4.log
set HEX=C:\Users\yyn\Desktop\MAG160\Objects\Project.hex
set AXF=C:\Users\yyn\Desktop\MAG160\Objects\Project.axf

echo ============================================
echo   编译 STM32F103 (MAG160)
echo ============================================
echo.

if not exist "%UV4%" (
    echo [ERROR] 找不到 Keil: %UV4%
    exit /b 1
)
if not exist "%PROJ%" (
    echo [ERROR] 找不到工程: %PROJ%
    exit /b 1
)

echo 正在编译 ...
"%UV4%" -r "%PROJ%" -j0 -o "%LOG%"

echo.
echo ============================================
echo   编译日志（末尾 15 行）
echo ============================================
powershell -NoProfile -Command "Get-Content '%LOG%' -ErrorAction SilentlyContinue | Select-Object -Last 15"

echo.
if exist "%HEX%" (
    echo [成功] 产物:
    for %%F in ("%HEX%") do echo        %%~nxF  %%~zF 字节  %%~tF
    if exist "%AXF%" for %%F in ("%AXF%") do echo        %%~nxF  %%~zF 字节
    exit /b 0
) else (
    echo [失败] 未生成 Project.hex
    exit /b 1
)
