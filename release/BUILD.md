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

## 2026-12-08 构建记录（P0/P1/P2 修复后）

| 项 | 值 |
| --- | --- |
| 工程 | thermal_guard_s31_full |
| 工具链 | ESP-IDF v6.1.0 / riscv32-esp-elf 15.2.0_20251204 |
| 构建路径 | `D:\esp\projects\thermal_guard\09-build\app-full`（ASCII，经 `09-build\build_module.ps1` 同步） |
| 结果 | **Project build complete** |
| 产物 | `thermal_guard_s31_full.bin` **0x785a0 字节（约 493 KB）** |
| 分区余量 | 53% |
| 组件 | 新增 `esp_codec_dev 2.0.0-beta2` + `cmake_utilities`（离线内置 managed_components） |

**烧录状态：❌ 未烧录** —— 构建时板卡已从电脑断开（设备列表无 CH343/COM8，仅剩 COM1）。
待插回后执行（不要用 `idf.py flash`，会触发全量重编译）：
```
cd D:\esp\projects\thermal_guard\09-build\app-full\build
python -m esptool --chip esp32s31 -p COM8 -b 460800 --before default-reset ^
  --after hard-reset --no-stub write-flash "@flash_args"
```

**宿主机单测**：P0-4 事件队列语义修复后仍全过（B1..B12 输出正常）。
