# 接线表 WIRING（Final-2026-12-05）

> 与《项目总起大纲》§17 同源；**改引脚必须同改§17与本表**。下游每模块交付须附本模块接线表并汇总更新本文件。

---

# 第 0 部分 · 照此接线（执行表）

> 本节按**接线先后顺序**组织，接线时只看这一节即可。第 1 部分起是按模块归档的溯源表（与本节同源，供查证）。

## 0.1 接线前须知（必读）

| 项 | 说明 |
| --- | --- |
| **断电量线** | 全程断电接线，接完复查再上电。 |
| **共地** | S31 / F103 / 各模块 **必须共地**，否则电平无效。 |
| **5V 与 3.3V 严禁接错** | 只有继电器模块挂 5V；ILI9341、F103、TB6612 逻辑侧均为 **3.3V**。**ILI9341 VCC 禁接 5V**。 |
| **S31 不可用引脚** | `IO16 / IO17 / IO18` 芯片 NC，**任何一个都不要接**。 |
| **S31 被板载占用的 P1 引脚** | P1 的 `IO46/IO54/IO55/IO56/IO57/IO42` 已给板载 DVP 用，P1 上不可再复用。 |
| **供电** | 一期只有 COM USB-C 一条 5V（SYS_5V）。**不接电池、不做额外供电**。 |

## 0.2 第一步：上电骨架（做好这一步，S31 就能跑起来自检）

| # | 从 | 到 | 说明 |
| --- | --- | --- | --- |
| 1 | COM USB-C 线 | 电脑 USB 口 | 唯一供电入口，插上即上电 |
| 2 | — | — | 此时 S31 可独立运行：`log-esp32.bat COM8` 应看到启动日志 |

## 0.3 第二步：S31 ↔ F103 链路（核心，4 根线）

> 这是整机最关键的一段。**先接这个，再上电**。

| # | S31 侧 | 线 | F103 侧 | 电平 / 注意 |
| --- | --- | --- | --- | --- |
| 1 | **IO38**（P1 第 13 脚） | 杜邦线 | **PA10**（USART1_RX） | 3.3V TTL，S31 TX → F103 RX |
| 2 | **IO13**（P1 第 5 脚） | 杜邦线 | **PA9**（USART1_TX） | 3.3V TTL，S31 RX ← F103 TX |
| 3 | GND（P1 第 17 或 20 脚） | 杜邦线 | GND | **必须共地** |
| 4 | 3.3V（P1 第 18 或 19 脚） | 杜邦线 | 3.3V / VCC | 给 F103 供电，≥500 mA |

**两个必须做的小件：**

| 件 | 装在哪 | 为什么 |
| --- | --- | --- |
| **10K 电阻** | IO13 ↔ 3.3V | §17 强制。链路空闲态钳位，防误收 |
| 走线长度 | — | **超过 20 cm 时，两端都要降到 3 Mbps**：S31 改 `BOARD_LINK_LONG_WIRE_20CM=1`，F103 改 `CFG_LINK_LONG_WIRE=1` |

## 0.4 第三步：执行端（继电器 + 负载开关）→ 接 F103

> §17 已把执行端从 S31 移交到 F103。**这 2 根是 F103 输出**，不要接 S31。

| # | F103 侧 | 到 | 电平 / 注意 |
| --- | --- | --- | --- |
| 1 | **PB5** | 继电器模块 **IN** | **低电平吸合**；上电默认高 = 被测板不带电（安全） |
| 2 | **PB6** | 负载开关（AO3401+2N7002）栅极驱动 | **高=通**；上电默认低 = 电机断电 |
| — | — | PB7 | 到站传感器，**一期不装** |

## 0.5 第四步：显示 + 运动 → 接 F103

**ILI9341（SPI1）**

| F103 | LCD | 注意 |
| --- | --- | --- |
| PA5 | SCK | |
| PA7 | SDI（MOSI） | |
| **SDO / MISO** | **不接** | 只写不读 |
| PA1 | CS | 低有效 |
| PA2 | DC | 0=命令，1=数据 |
| PA0 | RESET | |
| PA4 | LED（背光） | 高=亮 |
| 3.3V | VCC | **禁接 5V** |

**TB6612（双 H 桥）**

| F103 | TB6612 | 注意 |
| --- | --- | --- |
| PA8 | PWMA | TIM1_CH1，20 kHz |
| PA11 | PWMB | TIM1_CH4 |
| PB13 / PB14 | AIN1 / AIN2 | 左轮方向 |
| PB12 / PB15 | BIN1 / BIN2 | 右轮方向 |
| 3.3V | STBY | 直连，不受 MCU 控制 |
| — | VM | **经负载开关**接 SYS_5V（不是直连 5V！） |

## 0.6 第五步：按键 → 接 F103

| F103 | 接法 | 注意 |
| --- | --- | --- |
| **PB0** | 备用键：6×6 轻触 → 另一端到 GND | 内部上拉，松开=高；并 **100 nF** 消抖 |
| **PB1** | 急停键：6×6 轻触 → 另一端到 GND | 同上；**最高优先级** |

## 0.7 第六步：继电器模块 + 负载开关（模块侧）——这是"真正断电"的地方

| 模块 | 接线 | 关键点 |
| --- | --- | --- |
| **继电器模块**（SRD-05VDC-SL-C，5V 光耦） | VCC = SYS_5V；GND = 共地；IN = F103 PB5 | 触点 **COM–NO 常开串入被测电路板的供电回路**。只有这样才能"断被测板、不断自己" |
| **负载开关**（AO3401 + 2N7002） | P-MOS 源 = SYS_5V；漏 = TB6612 VM；栅极 10K 上拉到源极 + 2N7002 下拉（栅 = PB6） | VM 侧并 **100 µF 电解**；PB6 高=通、默认低=断 |

## 0.8 第七步：板载座（不用接线，插上即可）

| 座 | 插什么 | 备注 |
| --- | --- | --- |
| 板载 DVP 18pin | **OV2640** | 板载座，不占 P1 |
| 板载 TF 槽 | 32 GB microSD（FAT32） | SDMMC 4-bit，无 CD 检测 |
| 板载 USB-A | **MAG160Core** | USB Host 直连，VID=0x833C |
| 板载 ES8389 | 麦克风（**未到货**） | `BOARD_MIC_PRESENT=0` + `sim` 注入 |
| SPKL / SPKR | **单只喇叭**，插任一座 | L=R 同发，两座等效 |

## 0.9 上电前复查清单

- [ ] 5V 只进了继电器模块和负载开关，**没有进 ILI9341**
- [ ] 没有用到 IO16 / IO17 / IO18
- [ ] 两板共地已接
- [ ] IO13 的 10K 上拉已装
- [ ] 继电器 COM–NO 是**串进被测板供电回路**，不是在回路外
- [ ] TB6612 VM 是从**负载开关输出**来的，不是直连 5V
- [ ] 走线已量过：>20 cm 的话两端都已改成 3 Mbps

## 0.10 上电后按此顺序验证

| 步 | 做什么 | 期望 |
| --- | --- | --- |
| 1 | S31 单独上电，`log-esp32.bat COM8` | 有启动日志，PSRAM 16 MB |
| 2 | 接过 MAG160，跑 `smoke-02` | `MAG160Core connected VID=0x833C`，约 15 fps |
| 3 | 接 F103，烧 `thermal_guard_f103.axf` | F103 屏亮，显示 `F103 READY` |
| 4 | 观察链路 | S31 侧 `UART1 ready: TX=IO38 RX=IO13 baud=4500000` |
| 5 | 按急停键 | 继电器保持断开、电机断电 |

---

# 第 1 部分起 · 按模块归档的接线溯源表

## 1. ESP32-S31（慧勤智远 CB V1.1，N16R16V）

### 1.1 P1 外露排针
| P1 脚 | GPIO | 接向 | 备注 |
| --- | --- | --- | --- |
| 13 | IO38 | → F103 PA10 (USART1_RX) | UART1 TX，4.5Mbps 8N1 |
| 5 | IO13 | ← F103 PA9 (USART1_TX) | UART1 RX，**装 10K 上拉到 3.3V** |
| 3 | IO12 | 总负载监督/深睡指示 | 深睡前发 cmd 断负载 |
| 1 / 2 / 4 / 7 / 14 / 12 | IO9 / IO8 / IO15 / IO19 / IO37 / IO39 | 备用 | 一期不接 |
| 6 | IO18 | **空脚** | 芯片 NC，不可用 |
| 8/9/10/11/15/16 | IO46/54/55/56/57/42 | 已被板载 DVP 占用 | P1 上不可再用 |
| 17 / 20 | GND | 共地 | 与 F103/模块共地 |
| 18 / 19 | 3.3V | 供 F103/屏 | ≥500mA |

### 1.2 板载座（不占 P1）
| 座 | 信号 → GPIO |
| --- | --- |
| DVP 18pin（OV2640） | SDA=IO0、SCL=IO1、D0–D7=IO46–53、PCLK=IO54、VSYNC=IO56、HSYNC=IO57、PWDN=IO42、RESET=IO60（与 LCD_RST 同网络）、LED_EN 悬空 |
| TF 槽（32GB FAT32） | SDMMC 4-bit：D0=IO22、D1=IO23、D2=IO20、D3=IO21、CLK=IO24、CMD=IO25；CD 接地无检测 |
| 音频 | ES8389 I2C=IO0/IO1（与 SCCB 共用总线）；I2S 板载固定；PA_CTRL=IO7 同使能 U4/U5；SPKL/SPKR 双座同发单声道，单喇叭插任一座 |
| USB-A | MAG160Core（供电+数据） |
| COM USB-C | 整机 5V（SYS_5V）单路供电 |

## 2. STM32F103CBT6
| 外设 | 引脚 | 备注 |
| --- | --- | --- |
| USART1 | PA9=TX→IO13、PA10=RX←IO38 | 4.5Mbps 8N1+DMA；>20cm 降 3Mbps |
| ILI9341 SPI1 | PA5=SCK、PA7=SDI、PA1=CS、PA2=DC、PA0=RES、PA4=LED | SDO 不接；VCC=3.3V 禁 5V |
| TB6612 | PA8=PWMA、PA11=PWMB、PB13=AIN1、PB14=AIN2、PB12=BIN1、PB15=BIN2、STBY=3.3V | VM=SYS_5V 经负载开关 |
| 备用键 / 急停键 | PB0 / PB1 | 6×6 轻触对地+100nF，内部上拉 |
| 继电器 IN | PB5 | 低电平吸合 |
| 负载开关 EN | PB6 | 高=通 |
| 到站传感器 | PB7 | 后期预留，一期不装 |
| SWD | PA13=SWDIO、PA14=SWCLK | 下载调试 |

## 3. 模块侧接线
| 模块 | 接线 |
| --- | --- |
| 继电器模块（SRD-05VDC-SL-C 5V 光耦） | VCC=SYS_5V、GND 共地、IN=F103 PB5；触点 COM–NO 常开**串入被测电路板供电回路**；PB5=0 吸合、=1 断开（默认断） |
| 负载开关（AO3401+2N7002） | P-MOS 源=SYS_5V、漏=TB6612 VM；栅极 10K 上拉到源极 + 2N7002 下拉（栅=PB6）；PB6 高=通、默认低=断；VM 侧 100µF 电解 |
| 链路 | IO38→PA10、IO13←PA9、两板共地；IO13 10K 上拉；位 bang 退路同引脚（CLK/DATA/READY 另议） |
| 喇叭 | 单只插 SPKL 或 SPKR 均可（双座同发 L=R 单声道） |
| 麦克风 | 板载双 MEMS；未到货期 BOARD_MIC_PRESENT=0 + sim 注入 |

## 4. 不可用 / 预留
- IO16/IO17/IO18 芯片 NC（P1 第 6 脚空脚）。
- S31 备用：IO9/IO8/IO15/IO19/IO37/IO39；F103 后期：PB7。
- 一期不做电池/额外供电/功率预算设计。

## 5. 模块交付接线表（按 bring-up 顺序汇总，每模块追加一节）

### 5.1 模块 08 · 3.8 S31↔F103 硬件 UART 链路（Final-2026-12-05）

| 信号 | S31 引脚 | F103 引脚 | 电平 / 备注 |
| --- | --- | --- | --- |
| S31 TX → F103 RX | **IO38**（P1 第 13 脚） | **PA10**（USART1_RX） | 3.3V TTL，4.5 Mbps 8N1，TX/RX 均 DMA |
| S31 RX ← F103 TX | **IO13**（P1 第 5 脚） | **PA9**（USART1_TX） | **IO13 装 10K 上拉到 3.3V** |
| 共地 | GND（P1 17 / 20） | GND | 必须共地 |
| 供电 | 3.3V（P1 18 / 19） | 3.3V | ≥500 mA（供 F103 + ILI9341） |

- 走线 **>20 cm** 时两端同时降 **3 Mbps**：S31 置 `BOARD_LINK_LONG_WIRE_20CM=1`（`boards/cb_v1_1/board_pins.h`），F103 置 `CFG_LINK_LONG_WIRE=1`（`User/config.h`）。
- F103 侧串口日志（`log-stm32.bat`）另行接一路 USB-TTL 到 PA9/PA10 之外的调试口，不与链路共线。
- 位 bang 退路（默认关，`BOARD_LINK_BITBANG=0`）：CLK=IO38 / DATA=IO13 / READY=IO12，三线握手，仅在 UART 吞吐不达标时启用。
- 代码文件头引脚注释：`01-host-esp32s31/main/link/uart_link.h`、`02-slave-stm32f103/User/link/link.h/.c`、`boards/cb_v1_1/board_pins.h`、`User/config.h`。
- 本模块未改动 §17 引脚落值（无偏差）；**新增环境约束**：ESP-IDF v6.1 无法在中文路径下编译，构建走 `09-build/build_module.ps1` 同步到 ASCII 暂存目录（详见 `01-host-esp32s31/main/link/README_08.md` §6 D-01）。

### 5.2 模块 02 · 3.2 MAG160 USB Host 直连测温（Final-2026-12-05）

**MAG160Core 走板载 USB-A（USB Host 直连），不占用 P1 任何 GPIO。**

| 信号 | S31 引脚 | 模块端子 | 电平 / 备注 |
| --- | --- | --- | --- |
| USB VBUS / D+ / D- / GND | 板载 USB-A 座（USB OTG FS） | MAG160Core USB 插头 | 5 V VBUS 板载供电；**VID=0x833C**、PID=0x0001 |
| 热像输出 → F103 屏 | 经模块 08 链路（IO38/IO13 → PA9/PA10） | — | §11.1 0x01 帧，80×60 RGB565 9600 B |

- 协议端点（§3.2）：`0x03` 写命令 / `0x82` 读 ack / `0x81` 收帧 / `0x84` 校准；帧 38456 B = 28 + 38400 + 28。
- **本模块无 P1 引脚，未改动 §17 落值（无偏差）。**
- 操作约束：**FFC（SetShutterState 0x6BB6B672）仅 WAIT_ARM 允许**，其余状态拒绝（真机实测 MONITOR 被拒）。
- 代码文件头引脚注释：`01-host-esp32s31/main/thermal/thermal_camera.h/.cpp`（本模块无 GPIO，注明 USB-A 走线）。
- 交付与 spike 报告：`01-host-esp32s31/main/thermal/README_02.md`。

### 5.3 离线第三方组件（构建依赖，非接线项）

| 组件 | 位置 | 说明 |
| --- | --- | --- |
| `usb`（espressif/usb v1.6.0） | `D:\esp\projects\thermal_guard\managed_components\usb` | IDF v6.1 已把 USB Host 移出核心，须组件管理器提供；离线暂存，`idf_component.yml`→`.offline` 避免联网 |

### 5.4 模块 07 · 3.7 F103 显示与底盘运动（Final-2026-12-05）

**引脚全部按 §17 落值，无偏差。** 分散加载：128 KB flash / 20 KB SRAM。

| 功能 | F103 引脚 | 模块端子 | 电平 / 备注 |
| --- | --- | --- | --- |
| USART1 TX → S31 | PA9 | S31 IO13 (UART1_RX) | 4.5 Mbps 8N1 |
| USART1 RX ← S31 | PA10 | S31 IO38 (UART1_TX) | 同上 |
| ILI9341 SCK / SDI | PA5 / PA7 | LCD SCK / SDI | SPI1 36 MHz；**SDO 不接** |
| ILI9341 CS / DC / RES / LED | PA1 / PA2 / PA0 / PA4 | LCD 同名 | CS 低有效；DC 0=命令；LED 高=亮 |
| ILI9341 VCC | 3.3V | LCD VCC | **禁接 5V** |
| TB6612 PWMA / PWMB | PA8 / PA11 | PWMA / PWMB | TIM1_CH1/CH4，20 kHz |
| TB6612 AIN1/AIN2、BIN1/BIN2 | PB13/PB14、PB12/PB15 | 同名 | 左/右轮方向 |
| TB6612 STBY | 3.3V 直连 | STBY | 不受 MCU 控制 |
| TB6612 VM | SYS_5V 经负载开关 | VM | 由 PB6 控制通断 |
| 备用键 / 急停键 | PB0 / PB1 | — | 内部上拉，对地，100 nF；急停最高优先级 |
| 继电器 IN | PB5 | 继电器模块 IN | **低=吸合**；上电默认高=断开 |
| 负载开关 EN | PB6 | AO3401 栅极驱动 | **高=通**；上电默认低=断 |
| 到站传感器 | PB7 | — | 一期预留不装 |
| SWD | PA13 / PA14 | SWDIO / SWCLK | 下载调试 |

- **重要差异（相对参考工程）**：参考工程 `S31-main1` 把 LCD 的 CS/DC/RST/BL 放在 **PB12–PB15**，与 §17 的 TB6612 引脚（PB12/PB13/PB14/PB15）**冲突**。本项目一律以 §17 为准，参考实现只借鉴代码思路。
- 内存预算（实测 armlink + fromelf）：ROM 16,892 B（占 128 KB 的 13 %）；RAM RW 124 B + ZI 15,084 B ≈ 14.8 KB（占 20 KB 的 74 %，余 ≈5.4 KB）。
- 构建：`09-build/build_f103.ps1`（armcc + armasm + armlink，含 StdPeriph 库与 startup）。
- 代码文件头引脚注释：`User/board_pins.h`、`User/display/display.h/.c`、`User/motion/motion.h/.c`、`User/key/key.h/.c`、`User/protect/protect.h/.c`、`User/main.c`。
- 交付说明：`02-slave-stm32f103/User/README_07.md`。

### 5.5 模块 04 · 3.4 语音（板载座，不占 P1，Final-2026-12-05）

| 信号 | S31 引脚 | 模块端子 | 电平 / 备注 |
| --- | --- | --- | --- |
| ES8389 I2C SDA | **IO0** | codec SDA | 与 OV2640 SCCB **共用总线**（地址不同不冲突） |
| ES8389 I2C SCL | **IO1** | codec SCL | 同上 |
| 音频 I2S BCLK/WS/DOUT/DIN | 板载固定 | codec I2S | 16 kHz / 16 bit / **立体声帧 L=R=同一路单声道 PCM** |
| 功放使能 PA_CTRL | **IO7** | U4/U5 EN | **双功放同使能**，不得只使能一路 |
| 喇叭 SPKL / SPKR | — | 双座 | 单只喇叭插任一座均响（L=R 复制） |
| 麦克风 | 板载双 MEMS | — | **未到货**：`BOARD_MIC_PRESENT=0` + 串口 `sim <cmdId>` 注入 |

- **本模块未改动 §17 落值（无偏差）**；实测日志：`audio ready: 16k/16bit/stereo L=R, PA_CTRL=IO7, mic_present=0`、`i2s bytes written=28672`。
- 交付说明：`01-host-esp32s31/main/audio/README_04.md`。
### 5.6 模块 01 · 3.1 OV2640 识别（板载 DVP 18pin 座，不占 P1，Final-2026-12-05）

| 信号 | S31 引脚 | 备注 |
| --- | --- | --- |
| SCCB SDA / SCL | **IO0 / IO1** | 与 ES8389 I2C **共用总线**（地址不同不冲突） |
| D0–D7 | **IO46–IO53** | 8 位并口数据 |
| PCLK | **IO54** | 像素时钟 |
| VSYNC / HSYNC | **IO56 / IO57** | 场/行同步 |
| PWDN | **IO42** | 掉电控制 |
| RESET | **IO60** | 与 LCD_RST 同网络 |
| LED_EN | 悬空 | R45 NC |

- **本模块未改动 §17 落值（无偏差）**；交付为地图契约 / 原子存储 / 识别流程层（纯逻辑 + HAL 抽象）。
- 交付说明：`01-host-esp32s31/main/recog/README_01.md`。