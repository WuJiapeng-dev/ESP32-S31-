/**
 * @file stm32f10x_it.h
 * @brief 模块 07 · F103 中断向量声明
 */
#ifndef STM32F10X_IT_H
#define STM32F10X_IT_H

void NMI_Handler(void);
void HardFault_Handler(void);
void MemManage_Handler(void);
void BusFault_Handler(void);
void UsageFault_Handler(void);
void SVC_Handler(void);
void DebugMon_Handler(void);
void PendSV_Handler(void);
void SysTick_Handler(void);

void USART1_IRQHandler(void);
void DMA1_Channel5_IRQHandler(void);
void EXTI0_IRQHandler(void);
void EXTI1_IRQHandler(void);

#endif /* STM32F10X_IT_H */
