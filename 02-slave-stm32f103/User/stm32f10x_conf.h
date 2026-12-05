/**
 * @file stm32f10x_conf.h
 * @brief 模块 08/07 · STM32F10x 标准外设库配置文件
 *
 * USE_STDPERIPH_DRIVER 定义时 stm32f10x.h 会 include 本文件。
 * 只启用本项目实际用到的外设；未用到的驱动函数不会被链接（AC5 库函数按需抽取）。
 *
 * 引脚落值见 User/config.h（§17）。
 */
#ifndef STM32F10X_CONF_H
#define STM32F10X_CONF_H

/* --------- 断言（调试期打开，Release 可置 0 省空间） --------- */
#ifdef USE_FULL_ASSERT
#define assert_param(expr) ((expr) ? (void)0 : assert_failed((uint8_t *)__FILE__, __LINE__))
void assert_failed(uint8_t *file, uint32_t line);
#else
#define assert_param(expr) ((void)0)
#endif /* USE_FULL_ASSERT */

/* --------- 本工程使用的外设 --------- */
#include "stm32f10x_gpio.h"      /* 全部 GPIO：PA0..PA13, PB0..PB15 */
#include "stm32f10x_rcc.h"       /* 时钟使能 */
#include "stm32f10x_usart.h"     /* USART1 = S31 链路（PA9/PA10） */
#include "stm32f10x_dma.h"       /* DMA1_Channel5 = USART1_RX */
#include "stm32f10x_spi.h"       /* SPI1 = ILI9341 显示 */
#include "stm32f10x_tim.h"       /* TIM1 = TB6612 PWM；TIM2 = 1 ms 时基 */
#include "stm32f10x_exti.h"      /* PB0/PB1 按键中断 */
#include "misc.h"                /* NVIC_Init */

#if !defined  USE_STDPERIPH_DRIVER
#error "USE_STDPERIPH_DRIVER must be defined"
#endif

#endif /* STM32F10X_CONF_H */
