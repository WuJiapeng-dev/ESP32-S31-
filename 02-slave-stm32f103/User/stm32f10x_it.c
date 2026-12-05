/**
 * @file stm32f10x_it.c
 * @brief 模块 07 · F103 中断向量（SysTick / USART1 / DMA1_Ch5 / EXTI0 / EXTI1）
 *
 * 引脚落值（§17）：USART1 PA9/PA10；按键 PB0/PB1（EXTI）；其余见 board_pins.h。
 */
#include "stm32f10x.h"
#include "stm32f10x_it.h"

#include "timebase.h"
#include "link.h"
#include "key.h"

void NMI_Handler(void) { }
void HardFault_Handler(void) { while (1) { } }
void MemManage_Handler(void) { while (1) { } }
void BusFault_Handler(void) { while (1) { } }
void UsageFault_Handler(void) { while (1) { } }
void SVC_Handler(void) { }
void DebugMon_Handler(void) { }
void PendSV_Handler(void) { }

void SysTick_Handler(void)
{
    timebase_tick_isr();
}

void USART1_IRQHandler(void)
{
    link_usart1_irq_handler();
}

void DMA1_Channel5_IRQHandler(void)
{
    link_dma1_ch5_irq_handler();
}

/* PB0 备用键 */
void EXTI0_IRQHandler(void)
{
    key_exti0_irq_handler();
}

/* PB1 急停键（最高优先级） */
void EXTI1_IRQHandler(void)
{
    key_exti1_irq_handler();
}
