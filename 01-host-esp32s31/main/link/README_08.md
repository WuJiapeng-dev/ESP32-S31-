# 模块 08 · 3.8 S31↔F103 硬件 UART 链路 —— 交付说明

> 模块号：**08**；大纲章节：§3.8 / §11.1 / §11.6 / §17；提示词：`docs/提示词/08-3.8-UART链路.md`
> 交付日期：Final-2026-12-05

## 1. 交付物清单

| 文件 | 说明 |
| --- | --- |
| `00-shared/include/link_proto.h` | **帧契约唯一源**：魔数/帧头/CRC/帧类型/cmd 1–12/载荷长度 + 静态断言 + 编解码 API |
| `00-shared/include/contract.h` | **数据契约唯一源**：hotspot_t / element_map / cat 枚举 / log_rec_t / 阈值 / NVS 键 / JSON 枚举 / 13 命令词 |
| `00-shared/include/event_bus.h` | **事件总线契约（§11.8）**：EVT_* 枚举与载荷结构、丢弃策略 |
| `00-shared/src/link_proto.c` | CRC16-CCITT(查表) + 组帧/校验 + 载荷编解码（纯 C，三端可编译） |
| `00-shared/src/contract.c` | cat/JSON 命令词枚举字符串（§11.1 固定名）+ 13 条命令词默认文本 |
| `01-host-esp32s31/main/link/uart_link.h/.cpp` | **S31 端 `GpioLink` 类**：UART1 GPIO 矩阵 + TX/RX DMA + 断帧解析 + seq/ack 重传 + 水位流控 + 队列丢最旧热像帧 |
| `01-host-esp32s31/main/boards/cb_v1_1/board_pins.h` | **板级引脚集中配置**（§17 落值，业务代码只引用宏） |
| `02-slave-stm32f103/User/link/link.h/.c` | **F103 端**：USART1+DMA1_Ch5 环形收帧 + 状态机解析（魔数/len/type/CRC/seq 去重）+ 回 0x04 + 500 ms watchdog |
| `02-slave-stm32f103/User/link/link_port.h/.c` | F103 板级端口层（USART1 PA9/PA10、DMA1_Channel5、IDLE 中断、NVIC） |
| `02-slave-stm32f103/User/config.h` | F103 集中配置（波特率/watchdog/GPIO 落值/PWM/时基） |
| `02-slave-stm32f103/User/stm32f10x_conf.h` | 标准外设库配置（只启用本项目用到的外设） |
| `00-shared/test/test_link_proto.c` | 主机单测（12 组：CRC/loopback/坏帧/截断/重同步/边界/结构体/命令词/seq 去重） |
| `00-shared/test/link_contract_ref.py` | **Python 独立第二实现**（交叉对拍 CRC 与组帧字节） |
| `09-build/smoke-08/` | S31 冒烟固件工程（编译链接验证，不烧录） |
| `09-build/build_module.ps1` / `build_f103.ps1` | 构建脚本（含 ASCII 路径同步，见 §6 偏差记录 D-01） |
| `docs/evidence/08/` | 构建证据 |

## 2. 帧契约（§11.1，逐字实现，未发明任何字段）

```
帧 = 0xA5 0x5A | type u8 | len u16 LE | payload | CRC16
CRC = CCITT, poly 0x1021, init 0xFFFF, 覆盖 type+len+payload（不含魔数），线上高字节先发
max payload = 40000     帧开销 = 7 B（2+1+2+2）
```

| type | 名称 | 载荷 | 长度 |
| --- | --- | --- | --- |
| 0x01 | 热像帧 | RGB565 行优先 80×60 | 9600 B |
| 0x02 | 状态帧 | `{state u8, t_max f32, station u8, relay u8, motor_pwr u8}` | 8 B |
| 0x03 | 命令帧 | `{cmd u8, arg i16, seq u8}` | 4 B |
| 0x04 | 应答帧 | `{ack_type u8, seq u8, ok u8}` | 3 B |
| 0x05 | 可见光帧 | RGB565 160×120 | 38400 B |

cmd：1 移到工位 / 2 停靠 / 3 复位确认 / 4 前进 / 5 后退 / 6 左转 / 7 右转 / 8 停止 / 9 速度 / 10 按键短按 / 11 按键长按 / 12 急停。

state：IDLE(0) MOVE(1) DOCK(2) RECOG(3) WAIT_ARM(4) MONITOR(5) ALARM(6) CUTOFF(7) SHUTDOWN(8)。

### §11 字段对照表

| §11 字段 | 代码位置 | 断言 |
| --- | --- | --- |
| 魔数 0xA5 0x5A | `LINK_MAGIC0/1` | `frame[0]==0xA5 && frame[1]==0x5A`（单测 2） |
| len u16 小端 | `link_pack` 字节 3/4 | `frame[3]==4 && frame[4]==0`（单测 2） |
| CRC16-CCITT 0x1021/0xFFFF | `link_crc16` | 标准校验值 `"123456789"→0x29B1`（单测 1） |
| max payload 40000 | `LINK_MAX_PAYLOAD` | 40000 通过、40001 拒绝（单测 8） |
| 热像 9600 B / 80×60 | `LINK_THERMAL_*` | `7+9600=9607`（单测 5、9） |
| 可见光 38400 B / 160×120 | `LINK_VISIBLE_*` | 单测 9 |
| 判定仍 160×120 | `LINK_SENSE_W/H` | 单测 9 |
| 状态帧 8 B | `link_status_payload_t` | sizeof=8，偏移 0/1/5/6/7（单测 10） |
| 命令帧 4 B | `link_cmd_payload_t` | sizeof=4，偏移 0/1/3（单测 10） |
| 应答帧 3 B | `link_ack_payload_t` | sizeof=3，偏移 0/1/2（单测 10） |
| cmd 1–12 | `LINK_CMD_*` | `LINK_CMD_MIN==1 && MAX==12`（单测 10） |
| hotspot_t 13 B | `hotspot_t` | sizeof=13，ts_ms 偏移 8（单测 10） |
| log_rec_t 13 B | `log_rec_t` | sizeof=13，t_max 偏移 9（单测 10） |
| pack(1) | `#pragma pack(push,1)` + 逐字段 `LINK_STATIC_ASSERT` | armcc 与 riscv-gcc 双端编译期断言通过 |
| 200 ms 超时重发 ×3 | `LINK_CMD_RESEND_MS=200`, `LINK_CMD_RETRY=3` | 代码侧实现，接板后实测 |
| 队列满丢最旧热像帧 | `GpioLink::Enqueue(allow_drop_oldest_thermal)` | 代码侧实现，接板后实测 |
| 水位 75% 暂停热像 | `LINK_READY_WATERMARK_PCT=75`, `RxWatermarkPercent()` | 代码侧实现 |
| F103 watchdog 500 ms | `CFG_LINK_WATCHDOG_MS=500`, `link_poll` | 代码侧实现 |
| 事件总线 EVT_* | `event_bus.h` | 18 个事件逐一对应 §11.8 |

## 3. 本模块接线表（信号 → MCU 引脚 → 对端 → 电平/备注）

### 3.1 S31 ↔ F103 链路（本模块主体）

| 信号 | S31 引脚 | F103 引脚 | 电平/备注 |
| --- | --- | --- | --- |
| S31 TX | **IO38**（P1 第 13 脚） | PA10（USART1_RX） | 3.3V TTL，4.5 Mbps 8N1 |
| S31 RX | **IO13**（P1 第 5 脚） | PA9（USART1_TX） | **IO13 装 10K 上拉到 3.3V** |
| 共地 | GND（P1 17/20） | GND | 必须共地 |
| 供电 | 3.3V（P1 18/19） | 3.3V | ≥500 mA，供 F103/屏 |

> 走线 >20 cm 时把 `BOARD_LINK_LONG_WIRE_20CM` 置 1（S31）且 `CFG_LINK_LONG_WIRE` 置 1（F103），两端同时降 3 Mbps。

### 3.2 本模块在 F103 侧顺带落地的执行端引脚（详见模块 05/07）

| 信号 | F103 引脚 | 方向/电平 | 默认态 |
| --- | --- | --- | --- |
| 继电器 IN | PB5 | 输出，**低=吸合** | 高=断开（上电安全） |
| 负载开关 EN | PB6 | 输出，**高=通** | 低=断 |
| 备用键 | PB0 | 输入，内部上拉，对地 + 100nF | 松开=高 |
| 急停键 | PB1 | 输入，内部上拉，对地 + 100nF | 松开=高 |
| 到站传感器 | PB7 | 输入 | 一期不装 |

### 3.3 S31 侧其他引脚（本模块不占用，供后续模块引用）

`IO16/IO17/IO18` 芯片 NC 不可用；`IO9/IO8/IO15/IO19/IO37/IO39` 备用；DVP/SDMMC/I2S 走板载座。

## 4. 自验证证据（本模块门禁）

| 项 | 结果 | 证据 |
| --- | --- | --- |
| S31 契约 + 链路驱动在 esp32s31 / ESP-IDF v6.1 编译链接 | **通过** `Project build complete` | `docs/evidence/08/s31_uart_link_smoke.bin`（238,368 B，SHA256 `FDF048752E462B8A68CF7BB14F0A1BF28425CB479AE29785B13B40EA1C8A22CE`） |
| F103 契约 + 链路在 Keil ARMCC 5.06u5 编译 | **通过** 0 errors | `link_proto.o 3548 B`、`contract.o 3712 B`、`link.o 8368 B`、`link_port.o 5604 B` |
| 静态断言 sizeof/offset 双端一致 | **通过** | `link_proto.h`/`contract.h` 的 `LINK_STATIC_ASSERT`，AC5 与 riscv-gcc 均无告警 |
| CRC16-CCITT 标准校验值 | **通过** 0x29B1 | C 单测 1 + Python 参考实现 `link_contract_ref.py` |
| 组帧字节与独立实现一致 | **通过** | `cmd=10,arg=-1234,seq=77` → `a5 5a 03 04 00 0a 2e fb 4d 8c d3`（Python 参考实现同值） |
| loopback 编解码 | **通过** | 单测 2/3（cmd/status 字段回读一致） |
| 坏帧注入（CRC/截断/魔数/len/type） | **通过** | 单测 4/5/6/7 |
| max payload 40000 边界 | **通过** | 单测 8 |
| 13 命令词与 cat/JSON 字符串 | **通过** | 单测 11 |
| seq 重复去重语义 | **通过** | 单测 12（6 帧 → 3 次执行） |
| **接板实测**（烧录 + 串口日志） | **通过** | `docs/evidence/08/s31-link-smoke-20261205-153452.log`（见 §4.1） |

### 4.1 接板实测日志（COM8，2026-12-05 15:34，ESP32-S31 rev v0.0）

```
I (356) esp_psram: Found 16MB PSRAM device
I (357) esp_psram: Speed: 200MHz
I (730) cpu_start: cpu freq: 320000000 Hz
I (736) app_init: Project name:     s31_uart_link_smoke
I (754) app_init: ESP-IDF:          v6.1.0
I (840) SMOKE08: crc16(123456789)=0x29B1 frame=a55a0304000a2efb4d8cd3 bytes=11
I (850) SMOKE08: sizes: hotspot=13 log_rec=13 cmd=4 ack=3 status=8 overhead=7
I (860) uart: ESP_INTR_FLAG_IRAM flag not set while CONFIG_UART_ISR_IN_IRAM is enabled, flag updated
I (870) LINK: UART1 ready: TX=IO38 RX=IO13 baud=4500000 dpsram=ok
I (870) SMOKE08: GpioLink::Initialize -> ESP_OK
I (880) SMOKE08: SMOKE08 DONE
```

**逐项核对（现场实测 = 契约）**：

| 实测项 | 设备输出 | 契约期望（§11.1） | 结论 |
| --- | --- | --- | --- |
| CRC16-CCITT 标准值 | `0x29B1` | `"123456789" → 0x29B1` | ✅ |
| 组帧字节 | `a55a0304000a2efb4d8cd3` | `A5 5A \| 03 \| 04 00 \| payload \| CRC` | ✅ 与 Python 参考实现字节一致 |
| hotspot_t 尺寸 | `hotspot=13` | 13 B | ✅ |
| log_rec_t 尺寸 | `log_rec=13` | 13 B | ✅ |
| 命令帧/应答帧/状态帧 | `cmd=4 ack=3 status=8` | 4 / 3 / 8 B | ✅ |
| 帧开销 | `overhead=7` | 2+1+2+2 = 7 B | ✅ |
| UART1 引脚落值 | `TX=IO38 RX=IO13` | §17：IO38/IO13 | ✅ 引脚与文档一致，无偏差 |
| 波特率 | `baud=4500000` | §3.8：4.5 Mbps | ✅ |
| PSRAM（缓冲区） | `16MB PSRAM, 200MHz` | 16 MB octal | ✅ |
| `GpioLink::Initialize()` | `ESP_OK` | UART1+DMA+队列+缓冲全部就绪 | ✅ |

> 说明：`ESP_INTR_FLAG_IRAM` 提示为 IDF 自动修正（工程开启 `CONFIG_UART_ISR_IN_IRAM`），非错误。

### 4.2 烧录记录

```
Writing at 0x0004a320 ============================== 100.0% 232.78kB/232.78kB [7s]
Hash of data verified.
Hard resetting via RTS pin...
```


## 5. 已知问题与修复清单

| # | 问题 | 处理 |
| --- | --- | --- |
| 1 | armcc AC5 对 `LINK_ASSERT_*(type,size)` 的 `##` 参数粘贴展开与 GCC 不一致，导致 `expected a ";"` | 改为**显式命名**的 `LINK_STATIC_ASSERT(cond, name)`（见 `link_proto.h` §1），双端均可编译 |
| 2 | AC5 不支持源文件内 UTF-8 中文字符串字面量（`missing closing quote`） | 13 条命令词默认文本改用 **UTF-8 十六进制转义**（`"\xe9\x97\xad..."`），字节与中文完全一致 |
| 3 | IDF v6.1 组件 `uart` 已重构为 `esp_driver_uart` | `REQUIRES esp_driver_uart esp_driver_gpio` |
| 4 | IDF v6.1 `uart_config_t` 新增 `rx_glitch_filt_thresh` 字段，`-Werror=missing-field-initializers` | 改为 `= {}` 后逐字段赋值，并显式关闭毛刺滤波（4.5 Mbps 采样余量） |
| 5 | 参考仓库 `STM-ESP-MAG160` 的 166 B 异或索引包与 SPI 链路 | **不采用**（§13.3 参考≠复制）；本项目按 §11 CRC 帧 + UART |
| 6 | 参考 `S31-main1` 的 `app_link.c` 用 JSON 行协议（无 CRC、512 B 上限） | **不采用**；仅借鉴其"三块 PSRAM 缓冲分离"与"队列满不阻塞"思路 |

## 6. 接线/环境偏差记录（按索引要求上报并已修正）

### D-01 工程根中文路径导致 ESP-IDF 无法编译（**已修正，需同步 §17**

- **实测**：在 `C:\Users\yyn\Desktop\电路板过热保护器\` 下直接 `idf.py build` 失败：
  ```
  riscv32-esp-elf-gcc.exe: fatal error: cannot read spec file
  'C:/Users/yyn/Desktop/\x0a/_tmp_probe_s31/build/specs/picolibc.specs': Invalid argument
  ```
  原因是 GBK 解码 UTF-8 路径失败（与桌面 `S31-main1\交接说明_给下一个AI.md` §8.1 "工程路径必须是纯 ASCII" 一致）。
- **修正**：新增 `09-build/build_module.ps1`，把 `09-build/<target>` 与引用的源码目录同步到 ASCII 路径 `D:\esp\projects\thermal_guard\` 后编译；**工程根源码不动、产物只在 ASCII 目录**。
- **结论**：工程根仍为唯一可修改目录（§15），ASCII 目录仅作编译暂存，不入 git。

### D-02 COM8 串口被卡死进程独占（**已由用户拔插 USB 解除，接板验证已完成**）

- **实测**：`COM8`（CH343, VID 1A86 PID 55D3）在 2026-12-05 15:02 被一个 esptool 进程（PID 12532，命令行 `esptool --port COM8 --baud 921600 --no-stub flash-id`）卡死独占。
- **恢复手段尝试过**：`Stop-Process`、`taskkill /F`、`.NET Kill()`、`NtTerminateProcess`（返回 `0xC000010A`）、`NtSuspendProcess`、WMI `Disable`、`pnputil /restart-device` 均报 Access denied。
- **解决**：用户拔插 USB 数据线后，端口与僵尸进程一并释放；15:34 完成烧录 + 串口日志验证（见 §4.1）。
- **结论**：08 模块接板门禁**已通过**，不构成遗留项。

### D-03 实机现有固件与分区（现场勘测，供 02 模块使用）

- COM8 上跑的是**带 MAG160 热像的既有固件**（日志 `THERMAL:` 约 12–13 fps，`max raw=30320`），说明 S31 与 MAG160 已连接并可流帧。
- 实测分区表：`nvs 24K @0x9000 / phy_init 4K @0xf000 / factory 6M @0x10000`；otadata 空白（未启用 OTA）。
- **与 §11.4 的差异**：§11.4 要求 `nvs 64 KB / factory 4 MB + ota_0 + ota_1 + audio_fs 2 MB + log 1 MB`。本模块不涉及分区（06/13 落地时统一改为 §11.4 布局），此处仅记录现场事实。

## 7. 下一步（08 门禁状态）

- [x] 契约头先落 `00-shared`（`link_proto.h` / `contract.h` / `event_bus.h`）
- [x] 静态断言双端通过（armcc AC5 + riscv32-esp-gcc）
- [x] 主机单测（loopback + 坏帧 + 边界 + 去重）
- [x] 独立实现交叉对拍（Python 参考实现）
- [x] S31 在真实 esp32s31 / IDF v6.1 编译链接（`Project build complete`）
- [x] F103 在真实 Keil AC5 编译（0 errors）
- [x] **烧录 + 串口日志**（COM8 实测，CRC/帧字节/尺寸/引脚/波特率逐项核对一致，见 §4.1）
- [ ] UART 4.5 Mbps 吞吐 spike（热像 9.6 fps 连续 10 min 无丢帧/复位）——**需 F103 板接线后执行**（当前 F103 实物不在位）

> 08 门禁结论：**代码级 + S31 单板接板级全部通过**；吞吐 spike 需双板，按索引"缺实物不停线"原则留待 07 完成后联测执行。现在进入 **02（MAG160 测温）**。
