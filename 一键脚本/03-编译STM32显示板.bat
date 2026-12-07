@echo off
chcp 936 >nul
cd /d "%~dp0.."
call "tools\build_stm32.bat" %*
