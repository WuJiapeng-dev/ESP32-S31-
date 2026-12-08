@echo off
chcp 65001 >nul
cd /d "%~dp0"
:MENU
cls
echo ============================================================
echo   电路板过热保护器 - 脚本总菜单
echo ============================================================
echo.
echo   01. 编译全部固件          （三套依次编译）
echo   02. 编译ESP32主程序       （ESP-IDF）
echo   03. 编译STM32显示板       （Keil / MAG160）
echo   04. 烧录ESP32主程序       （COM 口）
echo   05. 烧录STM32显示板       （ST-Link）
echo   06. 烧录Arduino版本       （arduino-cli）
echo   07. 看ESP32运行日志       （串口监视）
echo   08. 看STM32运行日志       （串口监视）
echo   09. 看语音调试日志        （语音链路）
echo   10. 跑主机单元测试        （无需接板）
echo   11. 打开主程序文件夹      （源码目录）
echo   12. 打开接线表            （WIRING.md）
echo   13. 打开检验网站          （热像+可见光）
echo   14. 生成Word文档          （md 转 docx）
echo.
echo   Q.  退出
echo.
echo ============================================================
set /p CHOICE=请输入编号（01-14 或 Q）:
echo.
rem 输入被重定向且读到 EOF 时 CHOICE 为空，直接退出，避免死循环
if not defined CHOICE goto :EOF

if /i "%CHOICE%"=="Q" goto :EOF
if "%CHOICE%"=="0" goto :MENU

if "%CHOICE%"=="01" call "01-编译全部固件.bat"
chcp 65001 >nul
if "%CHOICE%"=="02" call "02-编译ESP32主程序.bat"
chcp 65001 >nul
if "%CHOICE%"=="03" call "03-编译STM32显示板.bat"
chcp 65001 >nul
if "%CHOICE%"=="04" call "04-烧录ESP32主程序.bat"
chcp 65001 >nul
if "%CHOICE%"=="05" call "05-烧录STM32显示板.bat"
chcp 65001 >nul
if "%CHOICE%"=="06" call "06-烧录Arduino版本.bat"
chcp 65001 >nul
if "%CHOICE%"=="07" call "07-看ESP32运行日志.bat"
chcp 65001 >nul
if "%CHOICE%"=="08" call "08-看STM32运行日志.bat"
chcp 65001 >nul
if "%CHOICE%"=="09" call "09-看语音调试日志.bat"
chcp 65001 >nul
if "%CHOICE%"=="10" call "10-跑主机单元测试.bat"
chcp 65001 >nul
if "%CHOICE%"=="11" call "11-打开主程序文件夹.bat"
chcp 65001 >nul
if "%CHOICE%"=="12" call "12-打开接线表.bat"
chcp 65001 >nul
if "%CHOICE%"=="13" call "13-打开检验网站.bat"
chcp 65001 >nul
if "%CHOICE%"=="14" call "14-生成Word文档.bat"
chcp 65001 >nul
echo.
echo ------------------------------------------------------------
echo 非法编号或已返回菜单，请重新输入。
pause
goto :MENU
