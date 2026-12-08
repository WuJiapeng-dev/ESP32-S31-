@echo off
chcp 65001 >nul
set PYTHONUTF8=1
set PYTHONIOENCODING=utf-8
title 生成 Word 文档
cd /d "%~dp0"

echo ============================================
echo   把 Markdown 文档转换成 Word (.docx)
echo ============================================
echo.
echo   源: 根目录 *.md + docs\*.md + 各模块 README
echo   输出: docs\word\  （同名覆盖，不产生 _1 副本）
echo.
echo   注意: 若某个 .docx 正在 Word 里打开，会被跳过
echo         关掉 Word 后重跑即可
echo ============================================
echo.

powershell -NoProfile -ExecutionPolicy Bypass -Command ^
  "$py='C:\Users\yyn\.dsh\dsh-runtimes\dsh-primary-runtime\dependencies\python\python.exe'; if (-not (Test-Path $py)) { $py='python' }; $env:PYTHONUTF8='1'; $env:PYTHONIOENCODING='utf-8'; & $py '.\tools\gen_all_docx.py'"

echo.
echo ============================================
echo   完成。文档在: docs\word\
echo   双击 docs\word\00-阅读索引.docx 开始阅读
echo ============================================
pause