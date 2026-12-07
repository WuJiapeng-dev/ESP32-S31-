/**
 * @file project.h
 * @brief STM32F103 从机工程 —— 统一公共头（提示词：头文件整合）
 *
 * ============================================================================
 * 【为什么有这个文件】
 *   整合前每个 .c 都要重复写 3–6 行相同的 include：
 *       #include "stm32f10x.h"
 *       #include "board_pins.h"
 *       #include "config.h"
 *   12 个源文件 = 40+ 行样板代码。本文件把**所有 .c 都需要**的公共头收拢为
 *   一行，业务头（display.h / link.h 等）仍由各文件按需自己 include。
 *
 * 【用法】
 *        #include "project.h"        ← 公共基础设施
 *        #include "display.h"        ← 本模块的功能头
 *
 * 【本文件包含什么 / 不包含什么】
 *  ✅ 包含（每个 .c 都需要）：
 *       stm32f10x.h    标准外设库总头（含 GPIO/RCC/USART/DMA/TIM/EXTI 类型）
 *       board_pins.h   引脚落值（§17 唯一来源）
 *       config.h       参数集中配置（波特率/超时/速度…）
 *       <stdint.h>     uint8_t/uint16_t/uint32_t/int16_t
 *       <stdbool.h>    bool/true/false
 *       <stddef.h>     NULL/size_t
 *  ❌ 不包含（按需自己 include，避免把所有模块耦在一起）：
 *       display.h / link.h / motion.h / key.h / protect.h / timebase.h
 *       —— 谁用到谁 include，保持模块边界清晰
 *
 * 【引脚落值（§17 摘要，完整见 board_pins.h）】
 *   USART1: PA9=TX → S31 IO13 ；PA10=RX ← S31 IO38（10K 上拉在 S31 侧）
 *   ILI9341: PA5=SCK PA7=SDI PA1=CS PA2=DC PA0=RES PA4=LED（SDO 不接，VCC=3.3V）
 *   TB6612 : PA8=PWMA PA11=PWMB PB13=AIN1 PB14=AIN2 PB12=BIN1 PB15=BIN2 STBY=3.3V
 *   备用键 : PB0（内部上拉，对地，100nF 消抖）
 *   急停键 : PB1（同上，软件锁存急停态）
 *   继电器 : PB5（IN，低电平吸合）
 *   负载开关: PB6（EN，高=通）
 *   到站   : PB7（一期预留不装）
 *   SWD    : PA13=SWDIO PA14=SWCLK
 *
 * 【关键契约数字（§11.1）】
 *   帧开销 7 B；cmd 1–12；状态帧 8 B；热像帧 9600 B
 *   阈值 70℃/3000ms、90℃/2帧；ack 200ms×3；F103 watchdog 500ms
 */
#ifndef PROJECT_F103_H
#define PROJECT_F103_H

/* ---------- 标准 C 头（每个 .c 都需要）---------- */
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/* ---------- 标准外设库 ---------- */
#include "stm32f10x.h"

/* ---------- 本工程公共配置 ---------- */
#include "board_pins.h"   /* §17 引脚落值（唯一来源）   */
#include "config.h"       /* 参数集中配置（禁写死常量） */

#endif /* PROJECT_F103_H */
