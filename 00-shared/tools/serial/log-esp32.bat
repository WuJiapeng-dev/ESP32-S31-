@echo off
rem View ESP32-S31 serial log (USB CDC). Auto-pick COM or pass: log-esp32.bat COM5
setlocal
cd /d "%~dp0"
if "%~1"=="" (
  python serial_log.py --tag esp32 --baud 115200
) else (
  python serial_log.py --tag esp32 --baud 115200 --port %~1
)
if errorlevel 1 pause
endlocal