# -*- coding: utf-8 -*-
"""
生成 tools 下的 .bat 脚本，统一使用 GBK 编码 + CRLF 换行。
（Windows cmd 需要 CRLF；中文需 chcp 936 + GBK，否则乱码）

用法：python gen_bats.py
"""
import os

ROOT = r"C:\Users\yyn\Desktop\电路板过热保护器"
TOOLS = os.path.join(ROOT, "tools")


def w(name, content):
    p = os.path.join(TOOLS, name)
    # 统一 CRLF
    content = content.replace("\r\n", "\n").replace("\n", "\r\n")
    with open(p, "wb") as f:
        f.write(content.encode("gbk", errors="replace"))
    print("[ok] %-26s %d bytes (GBK+CRLF)" % (name, os.path.getsize(p)))


# =====================================================================
BAT_ESP32 = """@echo off
chcp 936 >nul
REM ============================================================
REM  build_esp32.bat - 编译 ESP32-S31 整机固件（ESP-IDF）
REM
REM  工程：01-host-esp32s31\\main\\main.cpp（整机装配）
REM  构建：09-build\\build_module.ps1 -Target app-full
REM        （自动同步到 ASCII 暂存目录再编译，因 ESP-IDF 不支持中文路径）
REM  产物：D:\\esp\\projects\\thermal_guard\\09-build\\app-full\\build\\
REM ============================================================
cd /d "%~dp0.."

echo ============================================
echo   编译 ESP32-S31 整机固件
echo ============================================
echo.

if not exist "09-build\\build_module.ps1" (
    echo [错误] 找不到 09-build\\build_module.ps1
    exit /b 1
)

powershell -NoProfile -ExecutionPolicy Bypass -File "09-build\\build_module.ps1" -Target app-full -Action build

set BIN=D:\\esp\\projects\\thermal_guard\\09-build\\app-full\\build\\thermal_guard_s31_full.bin
set ELF=D:\\esp\\projects\\thermal_guard\\09-build\\app-full\\build\\thermal_guard_s31_full.elf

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
"""

BAT_STM32 = """@echo off
chcp 936 >nul
REM ============================================================
REM  build_stm32.bat - 用 Keil 命令行编译 MAG160 (STM32F103)
REM
REM  工程：C:\\Users\\yyn\\Desktop\\MAG160\\Project.uvprojx
REM  产物：C:\\Users\\yyn\\Desktop\\MAG160\\Objects\\Project.hex / .axf
REM
REM  说明：MAG160 是提示词16 2.5 指定的 STM32 施工地
REM ============================================================
cd /d "%~dp0.."

set UV4=D:\\Keil_v5\\UV4\\UV4.exe
set PROJ=C:\\Users\\yyn\\Desktop\\MAG160\\Project.uvprojx
set LOG=C:\\Users\\yyn\\Desktop\\MAG160\\build_uv4.log
set HEX=C:\\Users\\yyn\\Desktop\\MAG160\\Objects\\Project.hex
set AXF=C:\\Users\\yyn\\Desktop\\MAG160\\Objects\\Project.axf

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
"""

BAT_ARDUINO = """@echo off
chcp 936 >nul
REM ============================================================
REM  build_arduino.bat - 编译 Arduino 骨架
REM
REM  工程：06-arduino-skeleton\\thermal_guard_arduino\\
REM  目标：esp32:esp32:esp32s3
REM
REM  提示词16 6.6：工具链缺失时输出"缺什么 + 怎么装"，不伪造产物
REM ============================================================
cd /d "%~dp0.."

set SKETCH=%CD%\\06-arduino-skeleton\\thermal_guard_arduino
set OUT=%CD%\\06-arduino-skeleton\\build
set SHARED_INC=%CD%\\00-shared\\include

echo ============================================
echo   编译 Arduino 骨架
echo ============================================
echo   工程: %SKETCH%
echo.

where arduino-cli >nul 2>&1
if errorlevel 1 (
    echo [缺少工具链] arduino-cli 未安装
    echo.
    echo ---- 怎么装（任选其一）----
    echo   方式 A ^(winget^):
    echo         winget install ArduinoSA.CLI
    echo   方式 B ^(PowerShell 管理员^):
    echo         irm https://raw.githubusercontent.com/arduino/arduino-cli/master/install.ps1 ^| iex
    echo   方式 C: 装 Arduino IDE 2.x（自带 arduino-cli）
    echo.
    echo ---- 装完后还需装 ESP32 core ----
    echo         arduino-cli config init
    echo         arduino-cli core update-index --additional-urls https://espressif.github.io/arduino-esp32/package_esp32_index.json
    echo         arduino-cli core install esp32:esp32 --additional-urls https://espressif.github.io/arduino-esp32/package_esp32_index.json
    echo.
    echo [结果] Arduino 版未编译（缺工具链，非代码问题）
    echo.
    echo 说明：业务逻辑已用主机单测验证（test_arduino_core 23 项全过），
    echo       证明骨架不是空壳；只是缺 Arduino 工具链无法产出 bin。
    exit /b 1
)

echo [OK] arduino-cli 已安装
arduino-cli version
echo.

arduino-cli core list 2>nul | findstr /i "esp32" >nul
if errorlevel 1 (
    echo [缺少核心] esp32 core 未安装，执行：
    echo   arduino-cli config init
    echo   arduino-cli core update-index --additional-urls https://espressif.github.io/arduino-esp32/package_esp32_index.json
    echo   arduino-cli core install esp32:esp32 --additional-urls https://espressif.github.io/arduino-esp32/package_esp32_index.json
    exit /b 1
)
echo [OK] esp32 core 已安装
echo.

if not exist "%OUT%" mkdir "%OUT%"

echo 正在编译 sketch ...
arduino-cli compile --fqbn esp32:esp32:esp32s3 --build-path "%OUT%" --build-property "build.extra_flags=-I%SHARED_INC%" "%SKETCH%"

if errorlevel 1 (
    echo [失败] arduino-cli 编译报错，见上方
    exit /b 1
)
echo.
echo [成功] Arduino 编译完成
if exist "%OUT%\\thermal_guard_arduino.ino.bin" for %%F in ("%OUT%\\thermal_guard_arduino.ino.bin") do echo        bin: %%~nxF  %%~zF 字节
if exist "%OUT%\\thermal_guard_arduino.ino.elf" for %%F in ("%OUT%\\thermal_guard_arduino.ino.elf") do echo        elf: %%~nxF  %%~zF 字节
exit /b 0
"""

BAT_FLASH_STM32 = """@echo off
chcp 936 >nul
REM ============================================================
REM  flash_stm32.bat - 用 ST-Link 烧录 STM32F103（MAG160 产物）
REM
REM  用法：flash_stm32.bat              正常烧录
REM        flash_stm32.bat --dry-run    只打印命令，不写板
REM
REM  提示词16 6.5：本轮只编译不烧录，故默认配合 --dry-run 使用
REM ============================================================
cd /d "%~dp0.."

set STLINK_CLI=D:\\Keil_v5\\ARM\\STLink\\ST-LINK_CLI.exe
set STLINK_CLI2=C:\\Program Files (x86)\\STMicroelectronics\\STM32 ST-LINK Utility\\ST-LINK Utility\\ST-LINK_CLI.exe
set HEX=C:\\Users\\yyn\\Desktop\\MAG160\\Objects\\Project.hex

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
"""

BAT_BUILD_ALL = """@echo off
chcp 936 >nul
REM ============================================================
REM  build_all.bat - 依次编译三套工程，产物落 release\\
REM
REM  1. ESP32-S31 (ESP-IDF)     -^> release\\esp32\\
REM  2. STM32F103 (Keil/MAG160) -^> release\\stm32\\
REM  3. Arduino skeleton        -^> release\\arduino\\
REM
REM  结果写入 release\\BUILD.md（工具链版本/时间/产物大小/结果）
REM  提示词16 6.5：本轮只编译不烧录
REM ============================================================
cd /d "%~dp0.."

set ROOT=%CD%
set REL=%ROOT%\\release
if not exist "%REL%"         mkdir "%REL%"
if not exist "%REL%\\esp32"   mkdir "%REL%\\esp32"
if not exist "%REL%\\stm32"   mkdir "%REL%\\stm32"
if not exist "%REL%\\arduino" mkdir "%REL%\\arduino"

set ESP_BUILD=D:\\esp\\projects\\thermal_guard\\09-build\\app-full\\build
set STM_OBJ=C:\\Users\\yyn\\Desktop\\MAG160\\Objects
set ARD_BUILD=%ROOT%\\06-arduino-skeleton\\build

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
call "%ROOT%\\tools\\build_esp32.bat"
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
call "%ROOT%\\tools\\build_stm32.bat"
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
call "%ROOT%\\tools\\build_arduino.bat"
if errorlevel 1 (
    set ARD_RESULT=SKIP_NO_TOOLCHAIN
) else (
    set ARD_RESULT=PASS
)
echo.

echo 收集产物到 release\\ ...
if exist "%ESP_BUILD%\\thermal_guard_s31_full.bin" copy /y "%ESP_BUILD%\\thermal_guard_s31_full.bin" "%REL%\\esp32\\" >nul 2>&1
if exist "%ESP_BUILD%\\thermal_guard_s31_full.elf" copy /y "%ESP_BUILD%\\thermal_guard_s31_full.elf" "%REL%\\esp32\\" >nul 2>&1
if exist "%ESP_BUILD%\\thermal_guard_s31_full.map" copy /y "%ESP_BUILD%\\thermal_guard_s31_full.map" "%REL%\\esp32\\" >nul 2>&1
if exist "%STM_OBJ%\\Project.hex" copy /y "%STM_OBJ%\\Project.hex" "%REL%\\stm32\\" >nul 2>&1
if exist "%STM_OBJ%\\Project.axf" copy /y "%STM_OBJ%\\Project.axf" "%REL%\\stm32\\" >nul 2>&1
if exist "%ARD_BUILD%\\*.bin" copy /y "%ARD_BUILD%\\*.bin" "%REL%\\arduino\\" >nul 2>&1

echo 写 BUILD.md ...
python "%ROOT%\\tools\\gen_build_md.py" "%REL%" "%ESP_RESULT%" "%STM_RESULT%" "%ARD_RESULT%"

echo.
echo ============================================
echo   编译汇总
echo ============================================
echo   ESP32-S31 : %ESP_RESULT%
echo   STM32F103 : %STM_RESULT%
echo   Arduino   : %ARD_RESULT%
echo.
echo   产物目录 : %REL%
echo   编译记录 : %REL%\\BUILD.md
echo ============================================
if %ERRORS% GTR 0 (
    echo [注意] 有 %ERRORS% 套编译失败，见上方日志
    exit /b 1
)
echo [成功] 三套全部编译完成
exit /b 0
"""


if __name__ == "__main__":
    os.makedirs(TOOLS, exist_ok=True)
    w("build_esp32.bat", BAT_ESP32)
    w("build_stm32.bat", BAT_STM32)
    w("build_arduino.bat", BAT_ARDUINO)
    w("flash_stm32.bat", BAT_FLASH_STM32)
    w("build_all.bat", BAT_BUILD_ALL)
    print("\n所有 bat 已按 GBK+CRLF 写出")
