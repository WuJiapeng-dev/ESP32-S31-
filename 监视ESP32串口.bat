@echo off
chcp 65001 >nul
title 监视 ESP32 串口日志
cd /d "%~dp0"

set PORT=%~1
if "%PORT%"=="" set PORT=COM8

echo ============================================
echo   监视 ESP32-S31 串口日志
echo   端口: %PORT%   波特率: 115200
echo ============================================
echo.
echo   提示: 按板子上的 RST 键可看到启动日志
echo         按 Ctrl+C 退出
echo.
echo ============================================
echo.

powershell -NoProfile -ExecutionPolicy Bypass -Command ^
  "$p='%PORT%'; try { $port=New-Object System.IO.Ports.SerialPort($p,115200,None,8,One); $port.Open(); $port.DtrEnable=$false; $port.RtsEnable=$false; while($true) { try { $line=$port.ReadLine(); Write-Host $line } catch { Start-Sleep -Milliseconds 50 } } } catch { Write-Host ('[错误] 无法打开 ' + $p + ': ' + $_.Exception.Message) -ForegroundColor Red; Write-Host ''; Write-Host '可能原因: 1) 端口号不对(设备管理器确认) 2) 被其他程序占用' -ForegroundColor Yellow; Write-Host ''; Read-Host '按回车退出' }"

pause
