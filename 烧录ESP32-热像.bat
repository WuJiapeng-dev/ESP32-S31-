@echo off
chcp 65001 >nul
title 烧录 ESP32 热像固件
cd /d "%~dp0"

echo ============================================
echo   烧录 ESP32-S31 热像固件 (smoke-02)
echo ============================================
echo.
echo   这一步会: 编译 -^> 烧录 -^> 抓 45 秒日志
echo   需要约 3-5 分钟
echo.
echo ============================================
echo.

powershell -NoProfile -ExecutionPolicy Bypass -File ".\09-build\flash_and_log.ps1" -Target smoke-02 -Port COM8 -Seconds 45

echo.
echo ============================================
echo   完成。查看上方日志中是否出现:
echo     MAG160Core connected  热像已连接
echo     fps=15.10             帧率正常
echo     SMOKE02 RESULT=PASS   通过
echo ============================================
pause
