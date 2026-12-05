# 模块 07 · 3.7 F103 显示与底盘运动 —— 交付说明

> 模块号：**07**；大纲章节：§3.7 / §11.1（0x01/0x02/0x05、cmd 1–12）/ §17；提示词：`docs/提示词/07-3.7-F103显示运动.md`
> 交付日期：Final-2026-12-05

## 1. 交付物清单

| 文件 | 说明 |
| --- | --- |
| `02-slave-stm32f103/User/board_pins.h` | **F103 引脚集中配置（§17 逐条落值）** |
| `02-slave-stm32f103/User/config.h` | 集中配置：波特率/watchdog/GPIO/PWM/时基/软到站超时（禁写死） |
| `02-slave-stm32f103/User/display/display.h/.c` | **ILI9341 驱动**：SPI1、初始化序列、5×7 字库、热像 80×60×4、可见光 160×120×2、识别框叠加、屏显文字策略 |
| `02-slave-stm32f103/User/motion/motion.h/.c` | **TB6612 差速控制**：TIM1 20 kHz PWM、显式真值表（前进/后退/左转/右转/停止/制动）、电源门控 |
| `02-slave-stm32f103/User/key/key.h/.c` | **按键**：PB0 短按/长按≥2 s、PB1 急停（最高优先级 + 软件锁存 + 中断内硬断电） |
| `02-slave-stm32f103/User/protect/protect.h/.c` | **执行端**：继电器 PB5（低吸合，上电断开）、负载开关 PB6（高=通，上电断）、急停本地动作、链路 fail-safe |
| `02-slave-stm32f103/User/timebase.c/h` | 1 ms SysTick 时基 |
| `02-slave-stm32f103/User/stm32f10x_it.c/h` | 中断向量（SysTick/USART1/DMA1_Ch5/EXTI0/EXTI1 统一入口） |
| `02-slave-stm32f103/User/main.c` | 主程序：link_poll → 按键 → 状态帧 1 Hz → 软到站超时 → 显示限帧刷新 |
| `02-slave-stm32f103/User/stm32f10x_conf.h` | 标准外设库裁剪（只启用 GPIO/RCC/USART/DMA/SPI/TIM/EXTI） |
| `02-slave-stm32f103/thermal_guard_f103.sct` | 分散加载：128 KB flash / 20 KB SRAM |
| `09-build/build_f103.ps1` | **一键 Keil AC5 构建**（armcc + armasm + armlink，含 StdPeriph 库） |

## 2. 本模块接线表（信号 → STM32F103 引脚 → 模块端子 → 电平/备注）

| 功能 | F103 引脚 | 模块端子 | 电平 / 备注 |
| --- | --- | --- | --- |
| USART1 TX → S31 | **PA9** | S31 IO13 (UART1_RX) | 4.5 Mbps 8N1；S31 侧 IO13 装 10K 上拉 |
| USART1 RX ← S31 | **PA10** | S31 IO38 (UART1_TX) | 同上 |
| ILI9341 SCK | **PA5** | LCD SCK | SPI1，36 MHz（72 MHz / 2） |
| ILI9341 SDI(MOSI) | **PA7** | LCD SDI | 只写；**SDO 不接** |
| ILI9341 CS | **PA1** | LCD CS | 低有效 |
| ILI9341 DC | **PA2** | LCD DC | 0=命令 1=数据 |
| ILI9341 RES | **PA0** | LCD RESET | 低复位 |
| ILI9341 LED | **PA4** | LCD 背光 | 高=亮 |
| ILI9341 VCC | 3.3V | LCD VCC | **禁接 5V** |
| TB6612 PWMA | **PA8** | PWMA | TIM1_CH1，20 kHz |
| TB6612 PWMB | **PA11** | PWMB | TIM1_CH4，20 kHz |
| TB6612 AIN1 / AIN2 | **PB13 / PB14** | AIN1 / AIN2 | 左轮方向 |
| TB6612 BIN1 / BIN2 | **PB12 / PB15** | BIN1 / BIN2 | 右轮方向 |
| TB6612 STBY | 3.3V | STBY | 直连，不受 MCU 控制 |
| TB6612 VM | SYS_5V 经负载开关 | VM | 由 PB6 控制通断 |
| 备用键 | **PB0** | — | 内部上拉，对地，100 nF；短按切换继电器 / 长按 ≥2 s 清锁定 |
| 急停键 | **PB1** | — | 内部上拉，对地，100 nF；**最高优先级** |
| 继电器 IN | **PB5** | 继电器模块 IN | **低=吸合**；上电默认高=断开 |
| 负载开关 EN | **PB6** | AO3401 栅极驱动 | **高=通**；上电默认低=断 |
| 到站传感器 | PB7 | — | 一期预留不装 |
| SWD | PA13 / PA14 | SWDIO / SWCLK | 下载调试 |

> **偏差说明**：参考工程 `S31-main1` 的 STM32 侧把 LCD 的 CS/DC/RST/BL 放在 **PB12–PB15**，
> 而 §17 把 PB12/PB13/PB14/PB15 分配给 TB6612。**本实现一律以 §17 为准**（CS=PA1、DC=PA2、RES=PA0、LED=PA4），
> 参考实现仅借鉴代码思路，引脚不得沿用。

## 3. 验收对照（大纲 §7）

| 验收条 | 实现方式 | 状态 |
| --- | --- | --- |
| §7.3 ILI9341 实时显示热像 ≥9 fps 与最高温，报警热点高亮 | `display_draw_thermal()` 80×60×4 放大；`display_draw_status()` 右上角 `T=xx.xC`；`highlight` 参数画红框 | 代码完成，**待接屏实测** |
| §7.4 底盘按工位移动、到站固定后监测，工位切换加载对应标定 | `app_on_move_cmd()` 定时 + `CONFIG_MOVE_TIMEOUT_MS` 超时；`app_on_dock_cmd()` 标记 DOCK；标定加载在 S31 侧（模块 06/09） | 代码完成，**待接电机实测** |
| §7.10 语音"前进"行进、"停止"即停；MONITOR 拒绝运动命令 | `app_on_motion_cmd()` 按 cmd4–8 映射；MONITOR 拒绝由 S31 侧判定（模块 06） | 代码完成 |
| §7.11 短按切换继电器、长按清锁定，事件经链路到 S31 并回 ack | `key_poll()` 短按→cmd10、长按→cmd11（先本地恢复再发帧）；ack 由 `link.c` 回 0x04 | 代码完成，**待接按键实测** |
| §7.15 急停任何状态 ≤200 ms 断继电器+电机 | `key_exti1_irq_handler()` **中断内**直接 `protect_estop_local()`；再经 poll 发 cmd12 | 代码完成，**待接按键实测** |

## 4. 自验证证据

| 项 | 结果 | 说明 |
| --- | --- | --- |
| **Keil AC5 全工程编译** | **0 error / 0 warning** | 11 个项目源 + 8 个 StdPeriph 模块 + startup，`armcc --cpu Cortex-M3 -O2 --c99` |
| **armlink 链接（128 KB flash / 20 KB SRAM 分散加载）** | **成功** | `thermal_guard_f103.sct` |
| **ROM 占用** | **16,144 B 代码 + 748 B RO + 124 B RW = 16,892 B**（≈ 16.5 KB，占 128 KB 的 13 %） | `fromelf --text -z` |
| **RAM 占用** | **RW 124 B + ZI 15,084 B ≈ 14.8 KB**（占 20 KB 的 74 %，余 ≈5.4 KB） | 同上 |
| 接板实测（屏/电机/按键） | **缺实物** | F103 板、ILI9341、TB6612、按键均未接入；按索引以编译+链接+静态审查顶替 |

## 5. 已知问题与修复清单（§13.3 参考≠复制）

| # | 问题 | 处理 |
| --- | --- | --- |
| 1 | 参考实现 `motor_brake()/motor_coast()` **用 `sign` 反推方向脚**，导致 `sign=0 → (1,1)` 短路制动、`sign=+1 → (1,0)` 正转，语义互换 → **上电即冲出**（其交接文档 §4.9 记录） | 改为**显式真值表**：正转(1,0)/反转(0,1)/短路制动(1,1)/滑行(0,0)，按方向枚举分别写左右轮 |
| 2 | 参考实现 LCD 引脚在 PB12–PB15，**与 §17 的 TB6612 引脚冲突** | 一律按 §17：CS=PA1、DC=PA2、RES=PA0、LED=PA4 |
| 3 | **`s_frame_buf` 按 §11.1 全局 max payload 40007 B 分配 → F103 20 KB RAM 撑爆**（armlink `L6406E`，总需求 66 KB） | 引入 `F103_LINK_MAX_RX_FRAME = 9607 B`（热像帧），DMA 环 4 KB→2 KB，发送缓冲 9.7 KB→128 B |
| 4 | **`s_thermal_buf` 与 `s_frame_buf` 重复存同一帧**（9600 B 冗余），总 RW 24 KB 仍超限 | 热像像素直接指向 `s_frame_buf + LINK_HEADER_BYTES`，删除独立缓冲；总 RW 24 KB→14.8 KB |
| 5 | `display.c` 三处 `uint16_t row[LCD_W]`（640 B）压在小栈上 | 改为文件级静态 `g_row[]` |
| 6 | 参考实现按键在 EXTI 中断内直接判定，易抖动误触发 | 中断仅清标志；**急停**例外（中断内直接硬断电，保证 ≤200 ms），其余在 `key_poll()` 中 20 ms 消抖 |
| 7 | `USART1_IRQHandler`/`DMA1_Ch5_IRQHandler` 曾在 `link_port.c` 与 `stm32f10x_it.c` 重复定义（armlink `L6200E`） | 统一在 `stm32f10x_it.c` 定义并转发，`link_port.c` 移除 |

## 6. 已知限制

- **L-01 可见光帧 38400 B 超出 F103 20 KB SRAM**：F103 无法整帧缓存 0x05 帧。一期采用"S31 侧降采样/分块下发"（模块 01 联调时细化），F103 端保留首行占位并计数丢弃。**判定不受影响**（判定在 S31 侧 160×120 完成）。
- **L-02 软到站基准帧比对**：需摄像头帧与 NVS 基准帧，属 S31 侧能力（模块 01/06），F103 只负责运动定时与状态上报。
- **L-03 中文字模**：当前仅 5×7 ASCII（参考实现 76 个 12×12 汉字、非完整字库）。屏显文字策略（待机同步语音文字等）在上屏时若含中文需降级为拼音/英文缩写，或后续扩展字库。一期先保证状态/温度/元件位号（ASCII）可读。

## 7. 下一步

07 代码级门禁通过（全工程 armcc 编译 + 链接 + 内存预算达标）；接板项（屏/电机/按键）缺实物，按索引"不因此停线"继续。进入 **03（异常判定）**。
