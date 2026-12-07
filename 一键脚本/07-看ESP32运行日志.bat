@echo off
chcp 936 >nul
cd /d "%~dp0.."
call "00-shared\tools\serial\log-esp32.bat" %*
