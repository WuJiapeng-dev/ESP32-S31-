@echo off
rem Watch AI-dialogue output bytes/text (mic absent ok). Usage: log-voice.bat [COM5] [simCmdId]
rem   log-voice.bat            -> auto-pick COM, filter voice tags
rem   log-voice.bat COM5       -> fixed port
rem   log-voice.bat COM5 7     -> also inject "sim 7" (run dialogue without mic)
setlocal
cd /d "%~dp0"
set ARGS=
if not "%~1"=="" set ARGS=%ARGS% --port %~1
if not "%~2"=="" set ARGS=%ARGS% --send "sim %~2"
python voice_probe.py --baud 115200 %ARGS%
if errorlevel 1 pause
endlocal