@echo off
chcp 65001 >nul
cd /d "%~dp0.."
call "生成Word文档.bat" %*
