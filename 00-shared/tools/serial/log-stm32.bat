@echo off
rem View STM32F103 serial log (USB-TTL). Auto-pick COM or pass: log-stm32.bat COM6
setlocal
cd /d "%~dp0"
if "%~1"=="" (
  python serial_log.py --tag stm32 --baud 115200
) else (
  python serial_log.py --tag stm32 --baud 115200 --port %~1
)
if errorlevel 1 pause
endlocal