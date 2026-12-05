/**
 * @file board_pins.h
 * @brief 板级引脚集中配置 —— 慧勤智远 ESP32-S31 CB V1.1（N16R16V）
 *
 * 【唯一落值源】《项目总起大纲》§17 接线落值表 v1 + 工程根 WIRING.md（Final-2026-12-05）
 * 业务代码只引用这些宏，不得直接写 GPIO 号（§10 / §11.7 / §6 可配置性分层）。
 * 改引脚只改本文件（+同步 §17 + WIRING.md），业务代码零改动。
 *
 * 【不可用引脚（§17）】IO16 / IO17 / IO18 芯片 NC；P1 第 6 脚 IO18 为空脚，不可用。
 *
 * 【本模块（08 链路）实际使用】UART1_TX=IO38、UART1_RX=IO13（IO13 装 10K 上拉）
 */
#ifndef BOARD_PINS_H
#define BOARD_PINS_H

#include <cstdint>

/* ESP-IDF 驱动头只在需要时引入：纯计算模块（如 04 的音频逻辑、03 判定、05 电源）
 * include 本头只是想拿引脚宏，不应被迫依赖 uart/gpio 驱动（否则缺 REQUIRES 即编译失败）。
 * 需要驱动类型的模块（08 link）定义 BOARD_PINS_NEED_DRIVERS 后再 include。 */
#ifdef BOARD_PINS_NEED_DRIVERS
#include "driver/gpio.h"
#include "driver/uart.h"
#endif

/* ===================================================================== */
/* 0. 板卡标识                                                            */
/* ===================================================================== */
#define BOARD_NAME                "cb_v1_1"
#define BOARD_CHIP                "ESP32-S31 N16R16V"
#define BOARD_WIRING_REV          "Final-2026-12-05"

/* ===================================================================== */
/* 1. 芯片 NC 引脚（§17，硬约束：任何功能不得占用）                        */
/* ===================================================================== */
#define BOARD_IO16_NC             16
#define BOARD_IO17_NC             17
#define BOARD_IO18_NC             18

/* ===================================================================== */
/* 2. S31 ↔ F103 链路（§17：UART 主路；位 bang 退路默认关）                */
/*    UART1 经 GPIO 矩阵落 IO38(TX) / IO13(RX)                            */
/* ===================================================================== */
/* UART 端口号 1（UART_NUM_1 的数值；不在纯逻辑模块引入 uart.h） */
#define BOARD_LINK_UART_PORT_NUM  1
#ifdef BOARD_PINS_NEED_DRIVERS
#define BOARD_LINK_UART_PORT      UART_NUM_1
#endif
#define BOARD_LINK_TX_GPIO        38   /* → F103 PA10 (USART1_RX)            */
#define BOARD_LINK_RX_GPIO        13   /* ← F103 PA9  (USART1_TX)，10K 上拉  */
#define BOARD_LINK_BAUD           4500000   /* 4.5 Mbps 8N1（§3.8）          */
#define BOARD_LINK_BAUD_LONG_WIRE 3000000   /* >20 cm 走线降 3 Mbps（§17）   */
#ifdef BOARD_PINS_NEED_DRIVERS
#define BOARD_LINK_RX_PULLUP      GPIO_PULLUP_ENABLE  /* IO13 10K 上拉（§17）*/
#endif

/* 上位/下位共用：>20 cm 走线请置 1，自动降 3 Mbps */
#ifndef BOARD_LINK_LONG_WIRE_20CM
#define BOARD_LINK_LONG_WIRE_20CM 0
#endif

/* 位 bang 退路（§3.8 退路，默认关；spike 达标则不启用） */
#ifndef BOARD_LINK_BITBANG
#define BOARD_LINK_BITBANG        0
#endif
#define BOARD_BB_CLK_GPIO         38   /* 退路：CLK/DATA/READY 落到原 UART 脚位 */
#define BOARD_BB_DATA_GPIO        13
#define BOARD_BB_READY_GPIO       12   /* IO12 兼作总负载/深睡监督（§17）      */

/* ===================================================================== */
/* 3. 执行端移交 F103（§17：S31 无额外 GPIO，仅发令+监督）                 */
/*    S31 侧只保留 IO12 = 深睡 / 总负载监督                               */
/* ===================================================================== */
#define BOARD_PWR_LOAD_EN_GPIO    12   /* IO12：深睡/总负载使能（一期自关机语义）*/
#define BOARD_RELAY_GPIO_F103     5    /* F103 PB5：继电器 IN，低电平吸合（参考）*/
#define BOARD_MOTOR_SW_GPIO_F103  6    /* F103 PB6：负载开关 EN，高=通（参考）   */
#define BOARD_DOCK_SENSOR_F103    7    /* F103 PB7：到站传感器，一期预留不装     */

/* ===================================================================== */
/* 4. 板载座（不占 P1，§17 / WIRING.md §1.2）—— 供后续模块引用            */
/* ===================================================================== */
/* 4.1 OV2640 板载 DVP 18pin 座（模块 01） */
#define BOARD_CAM_SDA_GPIO        0
#define BOARD_CAM_SCL_GPIO        1
#define BOARD_CAM_D0_GPIO         46
#define BOARD_CAM_D1_GPIO         47
#define BOARD_CAM_D2_GPIO         48
#define BOARD_CAM_D3_GPIO         49
#define BOARD_CAM_D4_GPIO         50
#define BOARD_CAM_D5_GPIO         51
#define BOARD_CAM_D6_GPIO         52
#define BOARD_CAM_D7_GPIO         53
#define BOARD_CAM_XCLK_GPIO       54   /* 注：§17 写 PCLK=IO54，见 WIRING 偏差记录 */
#define BOARD_CAM_PCLK_GPIO       54
#define BOARD_CAM_VSYNC_GPIO      56
#define BOARD_CAM_HSYNC_GPIO      57
#define BOARD_CAM_PWDN_GPIO       42
#define BOARD_CAM_RESET_GPIO      60   /* 与 LCD_RST 同网络 */

/* 4.2 TF 卡板载 SDMMC 4-bit 槽（模块 02/01 存储） */
#define BOARD_SD_D0_GPIO          22
#define BOARD_SD_D1_GPIO          23
#define BOARD_SD_D2_GPIO          20
#define BOARD_SD_D3_GPIO          21
#define BOARD_SD_CLK_GPIO         24
#define BOARD_SD_CMD_GPIO         25

/* 4.3 音频：ES8389（I2C 与 SCCB 共用 IO0/IO1）+ I2S 板载固定 + PA_CTRL=IO7 */
#define BOARD_AUDIO_I2C_SDA_GPIO  0
#define BOARD_AUDIO_I2C_SCL_GPIO  1
#define BOARD_AUDIO_PA_CTRL_GPIO  7    /* 双功放 U4/U5 共用使能，同发单声道 */
#define BOARD_AUDIO_SAMPLE_RATE   16000
#define BOARD_AUDIO_SPEAKER_L_R_SAME 1  /* L=R=同一路单声道（§3.4） */
/* 麦克风是否已在位（板载双 MEMS）。
 * 0 = 未到货：语音识别走 audio_sim_inject() / 串口 sim <cmdId> 注入；
 * 1 = 已到货：启用 ESP-SR MultiNet 真麦识别。
 * 一期交付时麦克风尚未到货，故默认 0；接板后置 1 并重新编译。 */
#ifndef BOARD_MIC_PRESENT
#define BOARD_MIC_PRESENT         0
#endif

/* ===================================================================== */
/* 5. F103 侧引脚（同样以 §17 落值；写在共享头便于两端对照）              */
/* ===================================================================== */
#define F103_UART_TX_PIN          "PA9"   /* → S31 IO13 */
#define F103_UART_RX_PIN          "PA10"  /* ← S31 IO38 */
#define F103_RELAY_PIN            "PB5"   /* 低电平吸合 */
#define F103_MOTOR_SW_PIN         "PB6"   /* 高=通 */
#define F103_KEY_SPARE_PIN        "PB0"   /* 内部上拉，对地，100nF */
#define F103_KEY_ESTOP_PIN        "PB1"   /* 内部上拉，对地，100nF，软件锁存 */
#define F103_DOCK_SENSOR_PIN      "PB7"   /* 一期预留 */

#endif  // BOARD_PINS_H
