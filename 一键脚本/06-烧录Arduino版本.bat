@echo off
chcp 65001 >nul
cd /d "%~dp0.."
echo ============================================
echo   烧录 Arduino 版本
echo ============================================
echo.
if not exist "06-arduino-skeleton\build\thermal_guard_arduino.ino.bin" (
    echo [错误] 找不到 Arduino 产物: 06-arduino-skeleton\build\thermal_guard_arduino.ino.bin
    echo        请先运行 03-烧录Arduino版本.bat 的前置步骤: 06-烧录Arduino版本.bat 需要先编译
    echo        先执行: 02-编译ESP32主程序.bat 旁边的 tools\build_arduino.bat
    exit /b 1
)
where arduino-cli >nul 2>&1
if errorlevel 1 (
    echo [缺少工具链] arduino-cli 未安装
    echo   安装: winget install ArduinoSA.CLI
    echo   然后: arduino-cli core install esp32:esp32 --additional-urls https://espressif.github.io/arduino-esp32/package_esp32_index.json
    exit /b 1
)
set PORT=%~1
if "%PORT%"=="" set PORT=COM3
echo 正在烧录到 %PORT% ...
arduino-cli upload -p %PORT% --fqbn esp32:esp32:esp32s3 --input-dir "06-arduino-skeleton\build" "06-arduino-skeleton\thermal_guard_arduino"
if errorlevel 1 (
    echo [失败] 烧录失败
    exit /b 1
)
echo [成功] 烧录完成
