# 三套工程编译记录

> 由 tools/build_all.bat 自动生成的，勿手改

## 编译时间

2026-12-07 09:16:52

## 工具链

| 套 | 工具链 | 版本 |
| --- | --- | --- |
| ESP32-S31 | ESP-IDF | 6.1.0 |
| STM32F103 | Keil ARMCC | V5.06 update 5 (build 528) |
| Arduino | arduino-cli | NOT_INSTALLED |

## 编译结果

| 套 | 结果 | 说明 |
| --- | --- | --- |
| ESP32-S31 | PASS | 整机固件 01-host-esp32s31/main/main.cpp |
| STM32F103 | PASS | Keil 工程 C:\Users\yyn\Desktop\MAG160\Project.uvprojx |
| Arduino | SKIP | 缺 arduino-cli，见 tools/build_arduino.bat 安装说明 |

## 产物清单

| 文件 | 大小 (B) | 时间 |
| --- | --- | --- |
| esp32\thermal_guard_s31_full.bin | 409104 | 2026-12-07 09:02:49 |
| esp32\thermal_guard_s31_full.elf | 7341844 | 2026-12-07 09:02:49 |
| esp32\thermal_guard_s31_full.map | 3963262 | 2026-12-07 09:02:49 |
| stm32\Project.axf | 532076 | 2026-12-07 09:16:51 |
| stm32\Project.hex | 36530 | 2026-12-07 09:16:51 |

## 编译命令

```
tools\build_all.bat            # 全部三套
tools\build_esp32.bat          # 只编 ESP32
tools\build_stm32.bat          # 只编 STM32（MAG160）
tools\build_arduino.bat        # 只编 Arduino
```

## 说明

* ESP32 侧无 .hex（esptool 只出 bin）。合并镜像用 esptool merge_bin
* STM32 侧产物在 MAG160\Objects\，本脚本复制到 release\stm32\
* 本轮（提示词16 §6.5）只编译，不烧录