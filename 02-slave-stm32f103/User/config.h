/**
 * @file config.h
 * @brief 模块 08 · F103 从机集中配置（编译期项唯一落点，业务代码不得写死）
 *
 * 依据：§6 可配置性分层 —— 编译期项（GPIO 映射、波特率、退路时序）集中于单一 config.h；
 *       运行期可改项（阈值/命令词/标定）存 NVS。
 *
 * 【F103 引脚落值（§17 Final-2026-12-05，与工程根 WIRING.md 同源）】
 *   USART1 : TX=PA9 → S31 IO13(UART1_RX)；RX=PA10 ← S31 IO38(UART1_TX)
 *   继电器 : PB5（低电平吸合，默认高=断开）
 *   负载开关: PB6（高=通，默认低=断）
 *   备用键 : PB0（内部上拉，对地，100nF）
 *   急停键 : PB1（内部上拉，对地，100nF，软件锁存）
 *   到站   : PB7（一期预留不装）
 *   ILI9341: PA5=SCK PA7=SDI PA1=CS PA2=DC PA0=RES PA4=LED
 *   TB6612 : PA8=PWMA PA11=PWMB PB13=AIN1 PB14=AIN2 PB12=BIN1 PB15=BIN2 STBY=3.3V
 *   SWD    : PA13=SWDIO PA14=SWCLK
 */
#ifndef F103_CONFIG_H
#define F103_CONFIG_H

#include <stdint.h>

/* ===================================================================== */
/* 1. 时钟                                                                */
/* ===================================================================== */
#define CFG_HSE_MHZ                8U
#define CFG_SYSCLK_MHZ             72U
#define CFG_TICK_HZ                1000U   /* SysTick 1 ms 时基 */

/* ===================================================================== */
/* 2. 链路（§3.8 / §17）                                                  */
/* ===================================================================== */
#define CFG_LINK_BAUD              4500000U   /* 4.5 Mbps 8N1 */
#define CFG_LINK_BAUD_LONG_WIRE    3000000U   /* >20 cm 降 3 Mbps */
#define CFG_LINK_LONG_WIRE         0U         /* 走线 >20 cm 时置 1 */
#define CFG_LINK_WATCHDOG_MS       500U       /* 无有效帧 → 本地断继电器+切电机（§17）*/
#define CFG_LINK_RX_DMA_SIZE       4096U
#define CFG_LINK_CMD_REPEAT_GUARD  1U

/* 命令帧 seq 重发/ack 参数（F103 上报按键事件时使用） */
#define CFG_LINK_CMD_RESEND_MS     200U
#define CFG_LINK_CMD_RETRY         3U

/* ===================================================================== */
/* 3. 执行端 GPIO（§17，执行端移交 F103）                                  */
/* ===================================================================== */
#define CFG_RELAY_PORT             GPIOB          /* 端口，配 CFG_RELAY_PIN_NUM 使用 */
#define CFG_RELAY_PIN              "PB5"           /* 低电平吸合：0=闭合 1=断开 */
#define CFG_RELAY_PIN_NUM          GPIO_Pin_5
#define CFG_RELAY_ACTIVE_LEVEL     0U              /* 低有效 */

#define CFG_MOTOR_SW_PIN           "PB6"           /* 高=通 */
#define CFG_MOTOR_SW_PIN_NUM       GPIO_Pin_6
#define CFG_MOTOR_SW_ACTIVE_LEVEL  1U              /* 高有效 */

#define CFG_KEY_SPARE_PIN          "PB0"           /* 备用键：短按切换继电器 / 长按≥2 s 复位 */
#define CFG_KEY_SPARE_PIN_NUM      GPIO_Pin_0
#define CFG_KEY_ESTOP_PIN          "PB1"           /* 急停键：任何状态立即断继电器+电机 */
#define CFG_KEY_ESTOP_PIN_NUM      GPIO_Pin_1
#define CFG_DOCK_SENSOR_PIN        "PB7"           /* 一期预留不装驱动 */
#define CFG_KEY_LONG_PRESS_MS      2000U   /* 长按判据 ≥2 s（§3.7）*/
#define CFG_KEY_DEBOUNCE_MS        20U     /* + 硬件 100nF */

/* 上电默认电平（§3.5 常开：断电安全） */
#define CFG_RELAY_POWERON_LEVEL    1U      /* 高=断开（被测板不带电） */
#define CFG_MOTOR_SW_POWERON_LEVEL 0U      /* 低=断（禁止移动） */

/* ===================================================================== */
/* 4. 显示 ILI9341（§17 SPI1）与 TB6612                                     */
/* ===================================================================== */
#define CFG_LCD_SPI_BAUD           18000000U
#define CFG_LCD_W                  320U
#define CFG_LCD_H                  240U
#define CFG_THERMAL_VIEW_W         80U     /* 热像 80×60 ×4 放大到 320×240 */
#define CFG_THERMAL_VIEW_H         60U
#define CFG_THERMAL_SCALE          4U

/* TB6612 PWM：TIM1 CH1(PA8)/CH4(PA11)，20 kHz */
#define CFG_MOTOR_PWM_HZ           20000U
#define CFG_MOTOR_SPEED_DEFAULT    60U     /* 0–100 % */

/* ===================================================================== */
/* 5. 任务/循环节拍                                                       */
/* ===================================================================== */
#define CFG_LINK_POLL_MS           5U      /* link_poll 调用间隔（必须 << DMA 环绕时间）*/
#define CFG_STATUS_TX_MS           1000U   /* 状态帧 1 Hz（§11.1）*/
#define CFG_DISPLAY_FPS_TARGET     10U

/* ===================================================================== */
/* 6. 软到站（§3.7 / §11.2）                                              */
/* ===================================================================== */
#define CONFIG_MOVE_TIMEOUT_MS     10000U   /* MOVE 超时 10 s（§11.2） */
#define CONFIG_DOCK_DIFF_THRESHOLD 24U      /* 基准帧比对差值阈值（NVS 可调，默认） */

/* ===================================================================== */
/* 7. 显示/运动常量的短别名（模块 07 源码使用 CONFIG_* 前缀，§6 集中配置）  */
/* ===================================================================== */
#define CONFIG_THERMAL_VIEW_W      CFG_THERMAL_VIEW_W
#define CONFIG_THERMAL_VIEW_H      CFG_THERMAL_VIEW_H
#define CONFIG_MOTOR_SPEED_DEFAULT CFG_MOTOR_SPEED_DEFAULT
#define CONFIG_KEY_DEBOUNCE_MS     CFG_KEY_DEBOUNCE_MS
#define CONFIG_KEY_LONG_PRESS_MS   CFG_KEY_LONG_PRESS_MS
#define CONFIG_STATUS_TX_MS        CFG_STATUS_TX_MS
#define CONFIG_DISPLAY_FPS_TARGET  CFG_DISPLAY_FPS_TARGET
#define CONFIG_MOTOR_SW_POWERON_LEVEL CFG_MOTOR_SW_POWERON_LEVEL
#define CONFIG_RELAY_POWERON_LEVEL CFG_RELAY_POWERON_LEVEL
#define CONFIG_LINK_WATCHDOG_MS    CFG_LINK_WATCHDOG_MS
#define CONFIG_LINK_RX_DMA_SIZE    CFG_LINK_RX_DMA_SIZE
#define CONFIG_LINK_CMD_REPEAT_GUARD CFG_LINK_CMD_REPEAT_GUARD
#define CONFIG_LINK_CMD_RESEND_MS  CFG_LINK_CMD_RESEND_MS
#define CONFIG_LINK_CMD_RETRY      CFG_LINK_CMD_RETRY

#endif /* F103_CONFIG_H */
