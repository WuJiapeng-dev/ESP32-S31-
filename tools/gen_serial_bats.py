# -*- coding: utf-8 -*-
"""
生成 00-shared/tools/serial/ 下的 .bat，统一 GBK+CRLF。

关键修复：原脚本直接调 `python`，但系统 python（C:\\Espressif\\tools\\python\\python.exe）
没装 pyserial，导致报 "pyserial missing"。现改为按优先级探测解释器：
  1) 环境变量 SERIAL_PYTHON 指定的
  2) ESP-IDF venv 的 python（自带 pyserial 3.5）
  3) 任意 python 且能 import serial
"""
import os

ROOT = r"C:\Users\yyn\Desktop\电路板过热保护器"
DEST = os.path.join(ROOT, "00-shared", "tools", "serial")

# 解释器探测块（多个 bat 共用）
PY_PROBE = r"""
rem ---------- 选择带 pyserial 的 python ----------
set PYBIN=
if not "%SERIAL_PYTHON%"=="" if exist "%SERIAL_PYTHON%" set PYBIN=%SERIAL_PYTHON%
if "%PYBIN%"=="" if exist "C:\Espressif\tools\python\v6.1\venv\Scripts\python.exe" set PYBIN=C:\Espressif\tools\python\v6.1\venv\Scripts\python.exe
if "%PYBIN%"=="" (
  for /f "delims=" %%P in ('where python 2^>nul') do (
    "%%P" -c "import serial" >nul 2>&1 && set PYBIN=%%P
    if not "!PYBIN!"=="" goto :got_py
  )
)
:got_py
if "%PYBIN%"=="" (
  echo [错误] 找不到带 pyserial 的 python 解释器
  echo.
  echo   已尝试:
  echo     1. 环境变量 SERIAL_PYTHON
  echo     2. C:\Espressif\tools\python\v6.1\venv\Scripts\python.exe
  echo     3. 系统 PATH 中的 python
  echo.
  echo   怎么修（任选其一）:
  echo     a^) set SERIAL_PYTHON=C:\Espressif\tools\python\v6.1\venv\Scripts\python.exe
  echo     b^) pip install pyserial
  exit /b 1
)
"""

LOG_ESP32 = """@echo off
chcp 936 >nul
rem View ESP32-S31 serial log (USB CDC). Auto-pick COM or pass: log-esp32.bat COM5
setlocal
cd /d "%~dp0"
""" + PY_PROBE + r"""
if "%~1"=="" (
  "%PYBIN%" serial_log.py --tag esp32 --baud 115200
) else (
  "%PYBIN%" serial_log.py --tag esp32 --baud 115200 --port %~1
)
if errorlevel 1 pause
endlocal
"""

LOG_STM32 = """@echo off
chcp 936 >nul
rem View STM32F103 serial log (USB-TTL). Auto-pick COM or pass: log-stm32.bat COM5
setlocal
cd /d "%~dp0"
""" + PY_PROBE + r"""
if "%~1"=="" (
  "%PYBIN%" serial_log.py --tag stm32 --baud 115200
) else (
  "%PYBIN%" serial_log.py --tag stm32 --baud 115200 --port %~1
)
if errorlevel 1 pause
endlocal
"""

LOG_VOICE = """@echo off
chcp 936 >nul
rem Voice debug log: tag-filtered + outbound bytes hex + per-turn summary
rem usage: log-voice.bat [COM5] [--sim <cmdId>]
setlocal
cd /d "%~dp0"
""" + PY_PROBE + r"""
"%PYBIN%" voice_probe.py %*
if errorlevel 1 pause
endlocal
"""


def w(name, content):
    p = os.path.join(DEST, name)
    content = content.replace("\r\n", "\n").replace("\n", "\r\n")
    with open(p, "wb") as f:
        f.write(content.encode("gbk", errors="replace"))
    print("[ok] %-20s %d bytes" % (name, os.path.getsize(p)))


if __name__ == "__main__":
    os.makedirs(DEST, exist_ok=True)
    w("log-esp32.bat", LOG_ESP32)
    w("log-stm32.bat", LOG_STM32)
    w("log-voice.bat", LOG_VOICE)
    print("\n已写入 %s" % DEST)
