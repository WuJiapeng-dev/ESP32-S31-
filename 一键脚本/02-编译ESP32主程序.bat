@echo off
chcp 936 >nul
cd /d "%~dp0.."
call "tools\build_esp32.bat" %*
