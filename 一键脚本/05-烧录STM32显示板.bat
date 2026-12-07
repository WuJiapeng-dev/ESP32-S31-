@echo off
chcp 936 >nul
cd /d "%~dp0.."
call "tools\flash_stm32.bat" %*
