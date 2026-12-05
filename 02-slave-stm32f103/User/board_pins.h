/**
 * @file board_pins.h
 * @brief 模块 07 · STM32F103CBT6 板级引脚集中配置（唯一落值源）
 *
 * 【唯一落值源】《项目总起大纲》§17 接线落值表 v1 + 工程根 WIRING.md（Final-2026-12-05）
 * 业务代码只引用本文件宏，禁止在驱动 .c 里写死引脚号。
 *
 * 【本模块引脚落值（§17，逐条）】
 *   USART1  : PA9=TX → S31 IO13(UART1_RX)；PA10=RX ← S31 IO38(UART1_TX)
 *   ILI9341 : PA5=SCK、PA7=SDI、PA1=CS、PA2=DC、PA0=RES、PA4=LED（SDO 不接；VCC=3.3V 禁 5V）
 *   TB6612  : PA8=PWMA、PA11=PWMB、PB13=AIN1、PB14=AIN2、PB12=BIN1、PB15=BIN2、STBY=3.3V
 *   备用键  : PB0（内部上拉，对地 6×6 轻触 + 100nF）
 *   急停键  : PB1（内部上拉，对地 6×6 轻触 + 100nF，软件锁存）
 *   继电器  : PB5（IN，低电平吸合）
 *   负载开关: PB6（EN，高=通）
 *   到站传感: PB7（一期预留不装）
 *   SWD     : PA13=SWDIO、PA14=SWCLK
 *
 * 对比：参考工程 S31-main1 的 STM32 侧把 CS/DC/RST/BL 放在 PB12–PB15、且 PB12–PB15 用于 TB6612，
 * 与本项目 §17 冲突 —— **本实现一律以 §17 为准**，参考实现仅借鉴代码思路。
 */
#ifndef BOARD_PINS_F103_H
#define BOARD_PINS_F103_H

#include "stm32f10x.h"

/* ===================================================================== */
/* 0. 板卡与时钟                                                         */
/* ===================================================================== */
#define BOARD_NAME            "F103 CB V1.1"
#define BOARD_HSE_MHZ         8U
#define BOARD_SYSCLK_MHZ      72U

/* ===================================================================== */
/* 1. USART1 ↔ S31（§17：PA9=TX / PA10=RX）                              */
/* ===================================================================== */
#define LINK_USART            USART1
#define LINK_USART_CLK        RCC_APB2Periph_USART1
#define LINK_TX_PORT          GPIOA
#define LINK_TX_PIN           GPIO_Pin_9         /* PA9  = USART1_TX */
#define LINK_RX_PORT          GPIOA
#define LINK_RX_PIN           GPIO_Pin_10        /* PA10 = USART1_RX */
#define LINK_DMA_CHANNEL      DMA1_Channel5      /* USART1_RX */
#define LINK_DMA_IRQn         DMA1_Channel5_IRQn
#define LINK_USART_IRQn       USART1_IRQn

/* ===================================================================== */
/* 2. ILI9341 SPI1（§17）                                                */
/* ===================================================================== */
#define LCD_SPI               SPI1
#define LCD_SPI_CLK           RCC_APB2Periph_SPI1
#define LCD_SCK_PORT          GPIOA
#define LCD_SCK_PIN           GPIO_Pin_5         /* PA5 */
#define LCD_SDI_PORT          GPIOA
#define LCD_SDI_PIN           GPIO_Pin_7         /* PA7 */
#define LCD_CS_PORT           GPIOA
#define LCD_CS_PIN            GPIO_Pin_1         /* PA1 */
#define LCD_DC_PORT           GPIOA
#define LCD_DC_PIN            GPIO_Pin_2         /* PA2 */
#define LCD_RES_PORT          GPIOA
#define LCD_RES_PIN           GPIO_Pin_0         /* PA0 */
#define LCD_LED_PORT          GPIOA
#define LCD_LED_PIN           GPIO_Pin_4         /* PA4 */
#define LCD_SPI_BAUD_DIV      SPI_BaudRatePrescaler_2   /* 72/2 = 36 MHz */
#define LCD_W                 320U
#define LCD_H                 240U

/* ===================================================================== */
/* 3. TB6612 双 H 桥（§17）                                              */
/* ===================================================================== */
#define MOTOR_PWM_TIM         TIM1
#define MOTOR_PWM_CLK         RCC_APB2Periph_TIM1
#define MOTOR_PWMA_PORT       GPIOA
#define MOTOR_PWMA_PIN        GPIO_Pin_8         /* PA8  TIM1_CH1 */
#define MOTOR_PWMB_PORT       GPIOA
#define MOTOR_PWMB_PIN        GPIO_Pin_11        /* PA11 TIM1_CH4 */
#define MOTOR_AIN1_PORT       GPIOB
#define MOTOR_AIN1_PIN        GPIO_Pin_13        /* PB13 */
#define MOTOR_AIN2_PORT       GPIOB
#define MOTOR_AIN2_PIN        GPIO_Pin_14        /* PB14 */
#define MOTOR_BIN1_PORT       GPIOB
#define MOTOR_BIN1_PIN        GPIO_Pin_12        /* PB12 */
#define MOTOR_BIN2_PORT       GPIOB
#define MOTOR_BIN2_PIN        GPIO_Pin_15        /* PB15 */
/* STBY 直接接 3.3V（§17），不受 MCU 控制 */

/* ===================================================================== */
/* 4. 按键（§17：PB0 备用键、PB1 急停键，内部上拉，对地，100nF）           */
/* ===================================================================== */
#define KEY_SPARE_PORT        GPIOB
#define KEY_SPARE_PIN         GPIO_Pin_0         /* PB0 */
#define KEY_ESTOP_PORT        GPIOB
#define KEY_ESTOP_PIN         GPIO_Pin_1         /* PB1 */
#define KEY_SPARE_EXTI_PORT   GPIO_PortSourceGPIOB
#define KEY_SPARE_EXTI_PIN    GPIO_PinSource0
#define KEY_ESTOP_EXTI_PORT   GPIO_PortSourceGPIOB
#define KEY_ESTOP_EXTI_PIN    GPIO_PinSource1
#define KEY_SPARE_EXTI_LINE   EXTI_Line0
#define KEY_ESTOP_EXTI_LINE   EXTI_Line1
#define KEY_SPARE_EXTI_IRQn   EXTI0_IRQn
#define KEY_ESTOP_EXTI_IRQn   EXTI1_IRQn

/* ===================================================================== */
/* 5. 执行端（§17 移交 F103）——本模块的按键/急停会直接操作这两个                     */
/* ===================================================================== */
#define RELAY_PORT            GPIOB
#define RELAY_PIN             GPIO_Pin_5         /* PB5；低=吸合 */
#define RELAY_ACTIVE_LEVEL    0U
#define RELAY_POWERON_LEVEL   1U                 /* 上电默认高=断开（§3.5 常开） */

#define MOTOR_SW_PORT         GPIOB
#define MOTOR_SW_PIN          GPIO_Pin_6         /* PB6；高=通 */
#define MOTOR_SW_ACTIVE_LEVEL 1U
#define MOTOR_SW_POWERON_LEVEL 0U                /* 上电默认低=断 */

#define DOCK_SENSOR_PORT      GPIOB
#define DOCK_SENSOR_PIN       GPIO_Pin_7         /* PB7；一期预留不装 */

/* ===================================================================== */
/* 6. 时基                                                               */
/* ===================================================================== */
#define TIMEBASE_SYSTICK_HZ   1000U              /* 1 ms */

#endif /* BOARD_PINS_F103_H */
