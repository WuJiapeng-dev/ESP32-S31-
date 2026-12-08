@echo off
chcp 65001 >nul
set PYTHONUTF8=1
set PYTHONIOENCODING=utf-8
cd /d "%~dp0.."
echo ============================================
echo   打开检验网站（热像 + 可见光同屏）
echo ============================================
echo.
echo 提示：必须走 http://localhost，不能双击 index.html
echo       WebSerial 只在安全上下文可用
echo.
echo 正在启动本地 http 服务（端口 8000）...
start "检验网站服务" cmd /c python -m http.server 8000 --directory 03-web-verify
timeout /t 2 /nobreak >nul
echo 正在打开浏览器...
start "" http://localhost:8000/index.html
echo.
echo 服务已启动。关闭本窗口不会停止服务，需手动关掉那个命令行窗口。
