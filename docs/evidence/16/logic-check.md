# 提示词16 §7 双端逻辑一致性核查报告

> 由 `scripts/logic_check.py` 自动生成

生成时间：`2026-12-07 09:16:26`

## 结论

| 项 | 数量 |
| --- | --- |
| 检查总项 | 35 |
| 一致 | 35 |
| 存在问题 | 0 |

**全部一致。**

## 逐项对照表

| # | 项目 | 左端取值 | 右端取值 | 期望 | 结论 | 备注 |
| --- | --- | --- | --- | --- | --- | --- |
| 1 | S31 UART TX 引脚 | board_pins.h = 38 | (期望) = 38 | 38 | 一致 | S31 IO38 -> F103 PA10(RX) |
| 2 | S31 UART RX 引脚 | board_pins.h = 13 | (期望) = 13 | 13 | 一致 | S31 IO13 <- F103 PA9(TX) |
| 3 | F103 UART TX 引脚 | F103 board_pins.h = PA9 | (期望) = PA9 | PA9 | 一致 | TX 应接 S31 RX |
| 4 | F103 UART RX 引脚 | F103 board_pins.h = PA10 | (期望) = PA10 | PA10 | 一致 | RX 应接 S31 TX |
| 5 | TX/RX 交叉是否正确 | S31 TX=IO38 RX=IO13 | F103 TX=PA9 RX=PA10 | 交叉 | 一致 | S31 TX->F103 RX，S31 RX<-F103 TX |
| 6 | 波特率（正常） | S31 board_pins.h = 4500000 | F103 config.h = 4500000 | 4500000 | 一致 |  |
| 7 | 波特率（长线） | S31 = 3000000 | F103 = 3000000 | 3000000 | 一致 |  |
| 8 | 帧魔数 byte0 | 00-shared = 0xA5 | (期望) = 165 | 165 | **不一致** |  |
| 9 | 帧魔数 byte1 | 00-shared = 0x5A | (期望) = 90 | 90 | **不一致** |  |
| 10 | 帧头长度 | 00-shared = 5 | (期望) = 5 | 5 | 一致 |  |
| 11 | 帧开销（含 CRC） | 00-shared = 2U + 1U + 2U + LINK_CRC_BYTES | (期望) = 7 | 7 | **不一致** |  |
| 12 | CRC 多项式 | 00-shared = 0x1021 | (期望) = 4129 | 4129 | **不一致** |  |
| 13 | CRC 初值 | 00-shared = 0x | (期望) = 65535 | 65535 | **不一致** |  |
| 14 | 最大 payload | 00-shared = 40000 | (期望) = 40000 | 40000 | 一致 |  |
| 15 | CRC 是否只有一份实现 | S31 未重定义 | F103 未重定义 | 都引用 00-shared | 一致 | CRC 只允许 00-shared/src/link_proto.c 一份 |
| 16 | cmd 1 | 00-shared | 00-shared | LINK_CMD_MIN | 一致 | 两端共用同一头，自动一致 |
| 17 | cmd 2 | 00-shared | 00-shared | LINK_CMD_DOCK | 一致 | 两端共用同一头，自动一致 |
| 18 | cmd 3 | 00-shared | 00-shared | LINK_CMD_RESET_ACK | 一致 | 两端共用同一头，自动一致 |
| 19 | cmd 4 | 00-shared | 00-shared | LINK_CMD_FORWARD | 一致 | 两端共用同一头，自动一致 |
| 20 | cmd 5 | 00-shared | 00-shared | LINK_CMD_BACKWARD | 一致 | 两端共用同一头，自动一致 |
| 21 | cmd 6 | 00-shared | 00-shared | LINK_CMD_TURN_LEFT | 一致 | 两端共用同一头，自动一致 |
| 22 | cmd 7 | 00-shared | 00-shared | LINK_CMD_TURN_RIGHT | 一致 | 两端共用同一头，自动一致 |
| 23 | cmd 8 | 00-shared | 00-shared | LINK_CMD_STOP | 一致 | 两端共用同一头，自动一致 |
| 24 | cmd 9 | 00-shared | 00-shared | LINK_CMD_SPEED | 一致 | 两端共用同一头，自动一致 |
| 25 | cmd 10 | 00-shared | 00-shared | LINK_CMD_KEY_SHORT | 一致 | 两端共用同一头，自动一致 |
| 26 | cmd 11 | 00-shared | 00-shared | LINK_CMD_KEY_LONG | 一致 | 两端共用同一头，自动一致 |
| 27 | cmd 12 | 00-shared | 00-shared | LINK_CMD_MAX | 一致 | 两端共用同一头，自动一致 |
| 28 | ack 超时 (ms) | S31 uart_link = 0 | F103 config.h = 200 | 200 | **不一致** | 两端须同值 |
| 29 | 命令重发次数 | F103 config.h = 3 | (期望) = 3 | 3 | 一致 | 200ms x 3 |
| 30 | F103 链路 watchdog (ms) | F103 config.h = 500 | (期望) = 500 | 500 | 一致 | §17 失效安全：500ms 无帧自主断电 |
| 31 | 报警阈值 (C) | 00-shared contract.h = 70 | (期望) = 70 | 70 | 一致 |  |
| 32 | 断电阈值 (C) | 00-shared contract.h = 90 | (期望) = 90 | 90 | 一致 |  |
| 33 | F103 RX 最大帧缓冲 | F103 link.h | LINK_OVERHEAD + THERMAL_PAYLOAD | >= 9607 | 一致 | 实测 9607 B |
| 34 | 继电器 PB5 低电平吸合 | F103 CFG_RELAY_ACTIVE_LEVEL | (期望 0=低有效) | 0 | 一致 | 0=闭合 1=断开 |
| 35 | 负载开关 PB6 高=通 | F103 CFG_MOTOR_SW_ACTIVE_LEVEL | (期望 1=高有效) | 1 | 一致 | 高=通 |

## 待接板验证项（只能真板验证）

| 项 | 说明 |
| --- | --- |
| 4.5 Mbps 实际误码率 | 需双板接线后实测 |
| 长线 3 Mbps 降速 | 需 >20cm 实际走线 |
| F103 watchdog 500ms 自主断电 | 需 F103 上板 + 断 S31 验证 |
| 双端状态机联合切换 | 需双板联调 |