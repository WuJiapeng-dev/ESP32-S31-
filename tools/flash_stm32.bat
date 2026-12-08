@echo off
chcp 65001 >nul
REM ============================================================
REM  flash_stm32.bat - 用 ST-Link 烧录 STM32F103（MAG160 产物）
REM
REM  用法：flash_stm32.bat              正常烧录
REM        flash_stm32.bat --dry-run    只打印命令，不写板
REM
REM  提示词16 6.5：本轮只编译不烧录，故默认配合 --dry-run 使用
REM ============================================================
cd /d "%~dp0.."

set STLINK_CLI=D:\Keil_v5\ARM\STLink\ST-LINK_CLI.exe
set STLINK_CLI2=C:\Program Files (x86)\STMicroelectronics\STM32 ST-LINK Utility\ST-LINK Utility\ST-LINK_CLI.exe
set HEX=C:\Users\yyn\Desktop\MAG160\Objects\Project.hex

echo ============================================
echo   烧录 STM32F103 (ST-Link / SWD)
echo ============================================
echo.

if not exist "%HEX%" (
    echo [错误] 找不到产物: %HEX%
    echo        请先运行 03-编译STM32显示板.bat
    exit /b 1
)
echo 产物: %HEX%
for %%F in ("%HEX%") do echo       大小 %%~zF 字节  时间 %%~tF
echo.

if exist "%STLINK_CLI%" (
    set CLI="%STLINK_CLI%"
) else if exist "%STLINK_CLI2%" (
    set CLI="%STLINK_CLI2%"
) else (
    where STM32_Programmer_CLI.exe >nul 2>&1
    if errorlevel 1 (
        echo [错误] 未找到 ST-Link 命令行工具
        echo        需要以下任一：
        echo          - Keil 自带 ST-LINK_CLI.exe
        echo          - STM32 ST-LINK Utility
        echo          - STM32CubeProgrammer
        exit /b 1
    )
    set CLI=STM32_Programmer_CLI.exe
)

echo 使用工具: %CLI%
echo.

if /i "%~1"=="--dry-run" (
    echo [dry-run] 本轮不烧录（提示词16 6.5）
    echo [dry-run] 实际会执行:
    echo            %CLI% -c port=SWD -w "%HEX%" -v -rst
    exit /b 0
)

echo 开始烧录 ...
%CLI% -c port=SWD -w "%HEX%" -v -rst
if errorlevel 1 (
    echo [失败] 烧录失败，检查 ST-Link 连接与供电
    exit /b 1
)
echo [成功] 烧录完成
exit /b 0
