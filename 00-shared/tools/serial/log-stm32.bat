@echo off
chcp 65001 >nul
set PYTHONUTF8=1
set PYTHONIOENCODING=utf-8
rem View STM32F103 serial log (USB-TTL). Auto-pick COM or pass: log-stm32.bat COM5
setlocal
cd /d "%~dp0"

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

if "%~1"=="" (
  "%PYBIN%" serial_log.py --tag stm32 --baud 115200
) else (
  "%PYBIN%" serial_log.py --tag stm32 --baud 115200 --port %~1
)
if errorlevel 1 pause
endlocal
