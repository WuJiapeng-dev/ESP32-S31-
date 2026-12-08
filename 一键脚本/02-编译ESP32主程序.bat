@echo off
chcp 65001 >nul
cd /d "%~dp0.."
call "tools\build_esp32.bat" %*
