@echo off
chcp 65001 >nul
title 跑主机单元测试（不需要板子）
cd /d "%~dp0"

echo ============================================
echo   主机单元测试 - 667 项断言
echo   纯电脑运算，不碰任何板子
echo ============================================
echo.

powershell -NoProfile -ExecutionPolicy Bypass -File ".\09-build\run_host_tests.ps1"

echo.
echo ============================================
echo   全部通过会显示: HOST TESTS: ALL PASS
echo ============================================
pause
