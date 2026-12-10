@echo off
chcp 65001 >nul 2>nul
setlocal
cd /d "%~dp0"

echo ============================================
echo   Thermal Guard Inspect Site
echo ============================================
echo.
echo   Starting local server (no Python needed)...
echo   Keep the next window OPEN.
echo.

powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0serve.ps1"

echo.
echo Server stopped.
pause
