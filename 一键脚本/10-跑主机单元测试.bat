@echo off
chcp 65001 >nul
cd /d "%~dp0.."
call "跑主机单测.bat" %*
