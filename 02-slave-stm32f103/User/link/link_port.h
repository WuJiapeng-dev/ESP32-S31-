/**
 * @file link_port.h
 * @brief 模块 08 · F103 链路板级端口层（USART1/DMA/时钟封装）
 *
 * 把 STM32 寄存器操作集中到这一层，使 link.c 的协议逻辑保持可移植、可单测。
 *
 * 【引脚落值（§17 Final-2026-12-05）】
 *   USART1_TX = PA9  → S31 IO13(UART1_RX)   （S31 侧 10K 上拉）
 *   USART1_RX = PA10 ← S31 IO38(UART1_TX)
 *   DMA RX    = DMA1_Channel5（USART1_RX 通道）
 */
#ifndef LINK_PORT_H
#define LINK_PORT_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 初始化 USART1（PA9/PA10）+ DMA1_Ch5 循环接收 + IDLE 中断
 * @param baud    波特率（4500000 或 3000000）
 * @param long_wire 1 = >20 cm 走线（降 3 Mbps 并放宽采样）
 */
void link_port_usart1_dma_init(uint32_t baud, uint32_t long_wire);

/** @brief 启动 DMA 循环接收，把 USART1->DR 搬到 buf */
void link_port_usart1_dma_start(uint8_t *buf, uint32_t size);

/** @brief 停止 DMA */
void link_port_usart1_dma_stop(void);

/** @brief 毫秒时基（SysTick 提供，模块 07 交付 timebase；此处弱引用兜底） */
uint32_t link_port_millis(void);

#ifdef __cplusplus
}
#endif

#endif /* LINK_PORT_H */
