@echo off
chcp 65001 >nul
title 生成 Word 文档
cd /d "%~dp0"

echo ============================================
echo   把 Markdown 文档转换成 Word (.docx)
echo ============================================
echo.
echo   源: docs/*.md + 根目录 *.md + 各模块 README
echo   输出: docs\word\
echo.
echo ============================================
echo.

powershell -NoProfile -ExecutionPolicy Bypass -Command ^
  "$py='C:\Users\yyn\.dsh\dsh-runtimes\dsh-primary-runtime\dependencies\python\python.exe'; if (-not (Test-Path $py)) { $py='python' }; $env:PYTHONUTF8='1'; & $py '.\09-build\md2docx.py' --all"

echo.
echo ============================================
echo   完成。文档在: docs\word\
echo   双击 docs\word\00-阅读索引.docx 开始阅读
echo ============================================
pause
