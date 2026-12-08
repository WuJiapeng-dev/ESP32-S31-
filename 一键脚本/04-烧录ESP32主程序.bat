@echo off
chcp 65001 >nul
cd /d "%~dp0.."
call "烧录ESP32-热像.bat" %*
