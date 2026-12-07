# -*- coding: utf-8 -*-
"""
生成 一键脚本\\ 目录（提示词 16 §10）

规则：
  · 新建 一键脚本\\ 目录，把散落的 bat 复制进去
  · 原件一个字节不改、不删不移
  · 副本是四行跳板：chcp 936 / cd /d "%~dp0.." / call 原相对路径 %*
  · 文件名全中文 + 序号，不用英文/拼音/缩写
  · 编码统一 GBK + chcp 936 + CRLF
"""
import os

ROOT = r"C:\Users\yyn\Desktop\电路板过热保护器"
DEST = os.path.join(ROOT, "一键脚本")

# 跳板模板（四行 + 必要提示）
JUMP = """@echo off
chcp 936 >nul
cd /d "%~dp0.."
call "{rel}" %*
"""

# 非 bat 的跳板（打开文件 / 起服务）
OPEN_MD = """@echo off
chcp 936 >nul
cd /d "%~dp0.."
echo 正在打开: {rel}
start "" "{rel}"
"""

OPEN_SITE = """@echo off
chcp 936 >nul
cd /d "%~dp0.."
echo ============================================
echo   打开检验网站（热像 + 可见光同屏）
echo ============================================
echo.
echo 提示：必须走 http://localhost，不能双击 index.html
echo       WebSerial 只在安全上下文可用
echo.
echo 正在启动本地 http 服务（端口 8000）...
start "检验网站服务" cmd /c python -m http.server 8000 --directory 03-web-verify
timeout /t 2 /nobreak >nul
echo 正在打开浏览器...
start "" http://localhost:8000/index.html
echo.
echo 服务已启动。关闭本窗口不会停止服务，需手动关掉那个命令行窗口。
"""

MENU = """@echo off
chcp 936 >nul
cd /d "%~dp0"
:MENU
cls
echo ============================================================
echo   电路板过热保护器 - 脚本总菜单
echo ============================================================
echo.
echo   01. 编译全部固件          （三套依次编译）
echo   02. 编译ESP32主程序       （ESP-IDF）
echo   03. 编译STM32显示板       （Keil / MAG160）
echo   04. 烧录ESP32主程序       （COM 口）
echo   05. 烧录STM32显示板       （ST-Link）
echo   06. 烧录Arduino版本       （arduino-cli）
echo   07. 看ESP32运行日志       （串口监视）
echo   08. 看STM32运行日志       （串口监视）
echo   09. 看语音调试日志        （语音链路）
echo   10. 跑主机单元测试        （无需接板）
echo   11. 打开主程序文件夹      （源码目录）
echo   12. 打开接线表            （WIRING.md）
echo   13. 打开检验网站          （热像+可见光）
echo   14. 生成Word文档          （md 转 docx）
echo.
echo   Q.  退出
echo.
echo ============================================================
set /p CHOICE=请输入编号（01-14 或 Q）:
echo.

if /i "%CHOICE%"=="Q" goto :EOF
if "%CHOICE%"=="0" goto :MENU

if "%CHOICE%"=="01" call "01-编译全部固件.bat"
if "%CHOICE%"=="02" call "02-编译ESP32主程序.bat"
if "%CHOICE%"=="03" call "03-编译STM32显示板.bat"
if "%CHOICE%"=="04" call "04-烧录ESP32主程序.bat"
if "%CHOICE%"=="05" call "05-烧录STM32显示板.bat"
if "%CHOICE%"=="06" call "06-烧录Arduino版本.bat"
if "%CHOICE%"=="07" call "07-看ESP32运行日志.bat"
if "%CHOICE%"=="08" call "08-看STM32运行日志.bat"
if "%CHOICE%"=="09" call "09-看语音调试日志.bat"
if "%CHOICE%"=="10" call "10-跑主机单元测试.bat"
if "%CHOICE%"=="11" call "11-打开主程序文件夹.bat"
if "%CHOICE%"=="12" call "12-打开接线表.bat"
if "%CHOICE%"=="13" call "13-打开检验网站.bat"
if "%CHOICE%"=="14" call "14-生成Word文档.bat"

echo.
echo ------------------------------------------------------------
echo 非法编号或已返回菜单，请重新输入。
pause
goto :MENU
"""

# 文件名 -> (类型, 目标)
SCRIPTS = [
    ("01-编译全部固件.bat",      "call", r"tools\build_all.bat"),
    ("02-编译ESP32主程序.bat",   "call", r"tools\build_esp32.bat"),
    ("03-编译STM32显示板.bat",   "call", r"tools\build_stm32.bat"),
    ("04-烧录ESP32主程序.bat",   "call", r"烧录ESP32-热像.bat"),
    ("05-烧录STM32显示板.bat",   "call", r"tools\flash_stm32.bat"),
    ("06-烧录Arduino版本.bat",   "custom", "arduino"),
    ("07-看ESP32运行日志.bat",   "call", r"00-shared\tools\serial\log-esp32.bat"),
    ("08-看STM32运行日志.bat",   "call", r"00-shared\tools\serial\log-stm32.bat"),
    ("09-看语音调试日志.bat",    "call", r"00-shared\tools\serial\log-voice.bat"),
    ("10-跑主机单元测试.bat",    "call", r"跑主机单测.bat"),
    ("11-打开主程序文件夹.bat",  "call", r"打开主程序文件夹.bat"),
    ("12-打开接线表.bat",        "openmd", r"WIRING.md"),
    ("13-打开检验网站.bat",      "site", ""),
    ("14-生成Word文档.bat",      "call", r"生成Word文档.bat"),
    ("00-脚本总菜单.bat",        "menu", ""),
]

ARDUINO_JUMP = """@echo off
chcp 936 >nul
cd /d "%~dp0.."
echo ============================================
echo   烧录 Arduino 版本
echo ============================================
echo.
if not exist "06-arduino-skeleton\\build\\thermal_guard_arduino.ino.bin" (
    echo [错误] 找不到 Arduino 产物: 06-arduino-skeleton\\build\\thermal_guard_arduino.ino.bin
    echo        请先运行 03-烧录Arduino版本.bat 的前置步骤: 06-烧录Arduino版本.bat 需要先编译
    echo        先执行: 02-编译ESP32主程序.bat 旁边的 tools\\build_arduino.bat
    exit /b 1
)
where arduino-cli >nul 2>&1
if errorlevel 1 (
    echo [缺少工具链] arduino-cli 未安装
    echo   安装: winget install ArduinoSA.CLI
    echo   然后: arduino-cli core install esp32:esp32 --additional-urls https://espressif.github.io/arduino-esp32/package_esp32_index.json
    exit /b 1
)
set PORT=%~1
if "%PORT%"=="" set PORT=COM3
echo 正在烧录到 %PORT% ...
arduino-cli upload -p %PORT% --fqbn esp32:esp32:esp32s3 --input-dir "06-arduino-skeleton\\build" "06-arduino-skeleton\\thermal_guard_arduino"
if errorlevel 1 (
    echo [失败] 烧录失败
    exit /b 1
)
echo [成功] 烧录完成
"""


def write_gbk(path, content):
    content = content.replace("\r\n", "\n").replace("\n", "\r\n")
    with open(path, "wb") as f:
        f.write(content.encode("gbk", errors="replace"))


def main():
    os.makedirs(DEST, exist_ok=True)
    created = []

    for name, kind, target in SCRIPTS:
        p = os.path.join(DEST, name)
        if kind == "call":
            write_gbk(p, JUMP.format(rel=target))
        elif kind == "openmd":
            write_gbk(p, OPEN_MD.format(rel=target))
        elif kind == "site":
            write_gbk(p, OPEN_SITE)
        elif kind == "menu":
            write_gbk(p, MENU)
        elif kind == "custom" and target == "arduino":
            write_gbk(p, ARDUINO_JUMP)
        created.append(name)
        print("[ok] %-28s %d bytes" % (name, os.path.getsize(p)))

    print("\n共创建 %d 个跳板脚本 -> %s" % (len(created), DEST))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
