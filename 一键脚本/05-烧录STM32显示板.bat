@echo off
chcp 65001 >nul
cd /d "%~dp0.."
call "tools\flash_stm32.bat" %*
