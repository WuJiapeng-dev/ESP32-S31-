# 电路板过热保护器 · 工程仓库

双 MCU：**主机 ESP32-S31**（视觉/测温/判定/语音/断电）＋ **从机 STM32F103**（显示/运动/按键）。
核心保护链完全脱机；S31↔F103 链路 = **硬件 UART1（IO38/IO13 ↔ PA9/PA10，4.5 Mbps 8N1 + DMA）**。

> 本仓库为下游（DeepSeek harness 子 Agent）**唯一允许修改**的输出目录。
> 例外：STM32 端施工地为 `C:\Users\yyn\Desktop\MAG160`（提示词 16 §2.5 指定）。

---

## 快速开始（三步）

```
双击 一键脚本\01-编译全部固件.bat      → 三套工程全编译
双击 一键脚本\04-烧录ESP32主程序.bat   → 烧 ESP32
双击 一键脚本\07-看ESP32运行日志.bat   → 看串口
```

不确定做什么？双击 **`一键脚本\00-脚本总菜单.bat`**，输数字即可。
详细说明见 [`一键脚本/使用说明.md`](一键脚本/使用说明.md)。

---

## 三套工程（都可以独立打开/编译/烧录）

| 套 | 位置 | 工具链 | 产物 | 怎么开 |
| --- | --- | --- | --- | --- |
| **ESP-IDF**（主） | `01-host-esp32s31/` | ESP-IDF v6.1 | `.bin` `.elf` `.map` | **VS Code 直接打开此目录** |
| **Keil**（从机） | `02-slave-stm32f103/`<br>施工地 `C:\Users\yyn\Desktop\MAG160` | Keil MDK 5 / ARMCC 5.06u5 | `.hex` `.axf` | 双击 `MAG160\Project.uvprojx` |
| **Arduino**（骨架） | `06-arduino-skeleton/` | arduino-cli + esp32 core | `.bin` `.elf` | `arduino-cli compile` |

### VS Code 打开 ESP32 工程

`01-host-esp32s31/` 已配好 `.vscode/`：
- `tasks.json`：6 个任务（编译 / 编译并烧录 / 只看串口 / 编 STM32 / 主机单测 / 编译全部）
- `settings.json`：编码、搜索排除、`idf.port=COM8`、`idf.target=esp32s31`
- `c_cpp_properties.json`：IntelliSense 路径

按 `Ctrl+Shift+B` 直接编译。

### 产物汇总

三套产物统一收集到 `release/`：

```
release/
├── BUILD.md                          ← 编译记录（工具链版本/时间/大小/结果）
├── esp32/thermal_guard_s31_full.bin  ← 409,104 B
└── stm32/Project.hex                 ← 36,530 B
```

> ESP32 侧**没有 .hex**（esptool 只出 bin）。要合并镜像用
> `esptool.py --chip esp32s31 merge_bin -o factory.bin @flash_args`。

---

## 目录结构

```
电路板过热保护器/
├── 00-shared/                  契约唯一源 + 单测 + 串口工具
│   ├── include/                link_proto.h / contract.h / event_bus.h
│   ├── src/                    契约实现（纯 C，三端共用）
│   ├── test/                   10 个单测文件（734 项断言）
│   └── tools/serial/           log-esp32 / log-stm32 / log-voice
├── 01-host-esp32s31/           主机 ESP-IDF 工程
│   ├── .vscode/                VS Code 三件套
│   └── main/
│       ├── main.cpp            整机固件入口（8 模块装配）
│       ├── link/               08 UART 链路
│       ├── thermal/            02 MAG160 测温
│       ├── judge/              03 异常判定
│       ├── protect/            05 断电保护
│       ├── audio/              04 语音
│       ├── recog/              01 识别 + 摄像头（SCCB/DVP）
│       ├── app/                06 主状态机
│       ├── boards/cb_v1_1/     §17 引脚集中配置
│       └── tools/calib/        09 标定工具
├── 02-slave-stm32f103/         从机 Keil 工程（与 MAG160 同源）
├── 03-web-verify/              检验网站（热像 + 可见光同屏）
│   └── src/                    frames.js / render.js / protocol.js / mock_device.js
├── 04-phase2-iot/              二期占位
├── 06-arduino-skeleton/        Arduino 骨架
├── 09-build/                   构建入口 + 真机自测工程
│   ├── build_module.ps1         S31 编译（自动同步 ASCII 路径）
│   ├── build_f103.ps1           F103 编译
│   ├── app-full/                整机固件工程
│   ├── sim-16-p1selftest/       P1 逐脚自检（提示词16 §3.1）
│   ├── sim-16-dvpmatrix/        DVP matrix spike（§3.2）
│   └── selftest-0X/             各模块单测固件
├── tools/                      全部脚本（.bat/.ps1/.py）
│   ├── build_all.bat            一键编译三套
│   ├── build_esp32.bat          ESP32
│   ├── build_stm32.bat          STM32
│   ├── build_arduino.bat        Arduino
│   ├── flash_stm32.bat          ST-Link 烧录
│   ├── logic_check.py           双端逻辑一致性核查
│   ├── gen_build_md.py          BUILD.md 生成
│   ├── gen_bats.py              bat 编码生成（GBK+CRLF）
│   ├── gen_serial_bats.py       串口脚本生成
│   ├── gen_quick_scripts.py     一键脚本目录生成
│   └── update_mag160_project.py MAG160 工程更新
├── docs/
│   ├── evidence/               每个模块的验证证据
│   │   ├── 01/ 02/ 03/ 04/ 05/ 06/ 08/ 09/ 16/
│   │   ├── app/                整机集成验证
│   │   └── selftest/           真机自测日志
│   ├── word/                   Word 版文档（16 份）
│   ├── 提示词/                 13 条提示词（只读）
│   ├── 一期交付总览.md
│   ├── 使用说明书.md
│   └── 用说明书.md
├── 一键脚本/                   中文双击入口（跳板，不改原件）
│   ├── 00-脚本总菜单.bat
│   ├── 01..14-*.bat
│   └── 使用说明.md
├── release/                    编译产物 + BUILD.md
├── WIRING.md                   唯一接线表（与大纲 §17 同源）
├── 项目总起大纲.md              需求书（§17.x 偏差记录）
└── README.md                   本文件
```

---

## 验证状态

| 项 | 结果 |
| --- | --- |
| 主机单元测试 | **734 项断言全过**（10 个测试文件） |
| 双端逻辑一致性 | **35/35 一致**（`tools/logic_check.py`） |
| ESP32 整机固件 | 编译通过，真机运行（8 模块初始化 OK） |
| STM32 固件 | 编译通过（0 error，`MAG160\Objects\Project.hex`） |
| Arduino 骨架 | 逻辑验证 23 项过；编译待 arduino-cli |
| 检验网站 | 编解码 67 项过；演示模式 9 项过 |
| 摄像头 P1 迁移 | P1 16 脚全 PASS；DVP matrix 可行；驱动已接 |

---

## 观测工具

### 串口日志（终端）

```
一键脚本\07-看ESP32运行日志.bat [COM5]     # 看 S31
一键脚本\08-看STM32运行日志.bat [COM5]     # 看 F103
一键脚本\09-看语音调试日志.bat [COM5]      # 语音标签 + 出站 hex
```

脚本会自动找带 pyserial 的 python（优先 ESP-IDF venv）。

### 检验网站（图形）

```
一键脚本\13-打开检验网站.bat
```

起本地 http 服务并打开 `http://localhost:8000/index.html`。

**必须走 localhost**：WebSerial 只在安全上下文可用，双击 `index.html` 不行。

没板子也能看：
```powershell
cd 03-web-verify
node src\mock_device.js --ws 8080 --demo    # 演示设备
```
然后连 `ws://127.0.0.1:8080`，切「画面」页签即可看到热像和可见光在动。

---

## 串行观测工具（分机台）

- `00-shared/tools/serial/log-esp32.bat`：看 ESP32-S31 串口日志（USB CDC）
- `log-stm32.bat`：看 STM32 串口日志（USB-TTL）
- `log-voice.bat`：语音标签过滤 + 出站字节 hex + 每轮总结
- 传参覆盖端口：`log-esp32.bat COM5`

---

## Git 规范

- 每完成一个阶段立即 `git commit`（中文信息 + 模块号 + 范围）
- 自验证通过后可直接 `git push`（用户长期授权 2026-12-03）
- 远程：`https://github.com/WuJiapeng-dev/ESP32-S31-`

---

## 参考≠复制（硬约定）

开源仓库与桌面源码含已知 bug，仅作思路参考；必须**审查→修复→优化**后再用，
接口以大纲 §11 契约为唯一准绳；每个被参考模块产出"已知问题与修复清单"。

---

## 文档

| 文档 | 说明 |
| --- | --- |
| `docs/一期交付总览.md` | 10 个模块交付情况 |
| `docs/使用说明书.md` | 手把手操作 |
| `docs/word/` | 16 份 Word 版文档 |
| `WIRING.md` | **接线表（第 0 部分是"照此接线"）** |
| `项目总起大纲.md` | 需求书（§17 偏差记录） |

---

## 本轮改动（2026-12-08）

### 缺陷修复
| 编号 | 问题 | 修复 |
| --- | --- | --- |
| P0-1 | 断流保护在收到首帧后永久失效 | `GetLatestFrame` 按帧时间戳判龄（>2 s 判无效）；断流判断移出 `else-if`，与 `ComputeHotspot` 返回值解耦 |
| P0-2 | 重连后可能永久不再取帧 | `CloseDevice` 无条件复位 `g_image_in_flight`；`StartImageStream` 强制重新提交 |
| P0-3 | 同一 USB client 被两个任务并发处理事件 | 事件处理收归 EventTask 独占（任务身份判定，避免自身死锁） |
| P0-4 | 事件队列满时丢的是最旧事件而非 EVT_FRAME_RX | 改为真正按类型丢帧事件；全关键事件时丢新事件，计数如实 |
| P0-5 | 热像坏点导致 t_max 恒定 146℃、永远 CUTOFF | 孤立坏点剔除（8 邻域 + 1500 counts 门限），保留原始极值供诊断 |
| P1-6 | 日志 fps 是字面量 | 改用 `stats_.fps_x10` 真实值 |
| P1-7 | SendCommand 同步等 ack 阻塞判温 | 新增命令队列 + 独立 CmdTask，AppTask 只非阻塞投递 |
| P1-8 | 无任务看门狗 | AppTask/CmdTask 注册 TWDT（10 s，超时 panic 复位） |
| P1-9 | 掉线后仍对已消失设备发停止命令 | `device_gone_` 为真时跳过停止命令 |
| P2-10 | TTS 播放进度盲加，`[TTS] done` 偏乐观 | 按 I2S 实际写入帧数推进 |
| P2-11 | TTS 持锁最长 2.5 s | 加注释标注隐患（接入识别后需重新设计） |
| P2-12 | 两个 `AudioTask` 同名 | 改为 `TtsTask` / `AudioPollTask` |

### 功能启用
- **麦克风**：`BOARD_MIC_PRESENT=1`，ES8389 ADC 打开、30 dB 增益，每秒打印
  `rms0/rms1/peak0/peak1`（实测 92~2095 随声音变化）。
  声道按原理图**交叉**标注（板载 MIC1→codec MIC2，MIC2→MIC1）。
- **扬声器**：ES8389 DAC 打开，`Es8389SetDacRef()` 做 ADC/DAC 的 PLL 切换；
  播报前后 IO7 拉高/拉低控制双功放；开机播 1 kHz/300 ms 自检音。
- **USB 掉线可观测**：每秒打印 `disc=N reconn=N`，不允许用重试掩盖。

### 脚本与文档
- 29 个 `.bat` 统一 UTF-8(无BOM)+CRLF+`chcp 65001`；根目录 6 个 LF→CRLF；
  Python 脚本注入 `PYTHONUTF8`；菜单 call 后复位 chcp；Word 改覆盖式生成。

### 工具
| 脚本 | 用途 |
| --- | --- |
| `tools/normalize_bat_encoding.py` | bat 编码归一化（可 `--check`） |
| `tools/gen_all_docx.py` | 全部 md → docx（覆盖式） |
| `tools/dump_wiring.py` | 从源码提取接线表 |
| `tools/md2docx_general.py` | 通用 md → docx（A4 横向、表格零溢出） |

---

## 【2026-12-08 架构变更】屏幕出图改走 SPI（160×120 原生显示）

屏幕出图从 **UART1 传 80×60 RGB565** 改为 **SPI 传 160×120 8bit 伪彩索引**，
依据并移植开源参考实现 [llc-5/STM-ESP-MAG160](https://github.com/llc-5/STM-ESP-MAG160)。

**新增 4 根线（P1 排针）**：

| 信号 | ESP32-S31 | F103 | 方向 |
| --- | --- | --- | --- |
| SCK | IO9 | PB13（SPI2_SCK） | S31 → F103 |
| MOSI | IO8 | PB15（SPI2_MOSI） | S31 → F103 |
| CS | IO12 | PB12（SPI2_NSS） | S31 → F103 |
| READY | IO15 | PB10 | F103 → S31 |

**UART1（IO38/IO13）保留**，仍用于控制命令/状态上报/按键。

**同时修正**：测温改用 	emp_lut.h 双线性查表 + FFC 校正（室温由误读 63~67℃ 修正为 **27℃**）；
坏点剔除改用参考的 9 邻域均值 + 裁边 14 px；USB Host intr_flags 改为 ESP_INTR_FLAG_LEVEL1。

**完整说明见 [docs/架构变更-SPI显示.md](docs/架构变更-SPI显示.md)。**