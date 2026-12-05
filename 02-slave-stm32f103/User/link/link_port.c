/**
 * @file link_port.c
 * @brief 模块 08 · F103 链路板级端口层实现（USART1 PA9/PA10 + DMA1_Channel5 循环接收）
 *
 * 【引脚落值（§17 Final-2026-12-05）】
 *   PA9  = USART1_TX → S31 IO13（S31 侧 10K 上拉到 3.3V）
 *   PA10 = USART1_RX ← S31 IO38
 *   4.5 Mbps 8N1；>20 cm 降 3 Mbps（参数 long_wire=1）
 *   DMA1_Channel5 = USART1_RX 通道，循环模式（CIRC）
 *
 * 【纯 C / Keil AC5 / 标准外设库 v3.5】
 */
#include "link_port.h"

#include "stm32f10x.h"

/* 板级 config.h（模块 07 交付）提供毫秒时基；此处在无 timebase 时用 SysTick 兜底 */
#include "config.h"

/* ===================================================================== */
/* 内部                                                                  */
/* ===================================================================== */
static volatile uint32_t s_systick_ms = 0;

/* SysTick 1 ms 中断计数（若 main 已有 SysTick 处理，请把本函数命名为 link_port_systick_isr
 * 并在 stm32f10x_it.c 的 SysTick_Handler 里调用；这里提供独立弱实现用于自测） */
void link_port_systick_tick(void) {
    ++s_systick_ms;
}

uint32_t link_port_millis(void) {
    return s_systick_ms;
}

/* ===================================================================== */
/* USART1 + DMA1_Ch5 初始化                                              */
/* ===================================================================== */
void link_port_usart1_dma_init(uint32_t baud, uint32_t long_wire) {
    GPIO_InitTypeDef gpio;
    USART_InitTypeDef usart;
    DMA_InitTypeDef dma;
    NVIC_InitTypeDef nvic;

    /* 1. 时钟：GPIOA / USART1 / DMA1 / AFIO */
    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA | RCC_APB2Periph_USART1 |
                               RCC_APB2Periph_AFIO,
                           ENABLE);
    RCC_AHBPeriphClockCmd(RCC_AHBPeriph_DMA1, ENABLE);

    /* 2. PA9 = TX 复用推挽；PA10 = RX 浮空输入（S31 侧已有 10K 上拉，F103 不重复上拉） */
    gpio.GPIO_Pin = GPIO_Pin_9;
    gpio.GPIO_Mode = GPIO_Mode_AF_PP;
    gpio.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(GPIOA, &gpio);

    gpio.GPIO_Pin = GPIO_Pin_10;
    gpio.GPIO_Mode = GPIO_Mode_IN_FLOATING;
    GPIO_Init(GPIOA, &gpio);

    /* 3. USART1 参数：8N1，无硬件流控（§3.8 无 READY 线） */
    usart.USART_BaudRate = baud;
    usart.USART_WordLength = USART_WordLength_8b;
    usart.USART_StopBits = USART_StopBits_1;
    usart.USART_Parity = USART_Parity_No;
    usart.USART_HardwareFlowControl = USART_HardwareFlowControl_None;
    usart.USART_Mode = USART_Mode_Rx | USART_Mode_Tx;
    USART_Init(USART1, &usart);

    /* 4. DMA1_Channel5 = USART1_RX，循环模式，8 位，外设→内存 */
    DMA_DeInit(DMA1_Channel5);
    dma.DMA_PeripheralBaseAddr = (uint32_t)&USART1->DR;
    dma.DMA_MemoryBaseAddr = 0; /* 由 link_port_usart1_dma_start 设置 */
    dma.DMA_DIR = DMA_DIR_PeripheralSRC;
    dma.DMA_BufferSize = 0;
    dma.DMA_PeripheralInc = DMA_PeripheralInc_Disable;
    dma.DMA_MemoryInc = DMA_MemoryInc_Enable;
    dma.DMA_PeripheralDataSize = DMA_PeripheralDataSize_Byte;
    dma.DMA_MemoryDataSize = DMA_MemoryDataSize_Byte;
    dma.DMA_Mode = DMA_Mode_Circular;
    dma.DMA_Priority = DMA_Priority_VeryHigh;
    dma.DMA_M2M = DMA_M2M_Disable;
    DMA_Init(DMA1_Channel5, &dma);

    /* 5. NVIC：USART1（IDLE 帧间隔）+ DMA1_Ch5（TC/HT 用于水位统计） */
    nvic.NVIC_IRQChannel = USART1_IRQn;
    nvic.NVIC_IRQChannelPreemptionPriority = 1;
    nvic.NVIC_IRQChannelSubPriority = 1;
    nvic.NVIC_IRQChannelCmd = ENABLE;
    NVIC_Init(&nvic);

    nvic.NVIC_IRQChannel = DMA1_Channel5_IRQn;
    nvic.NVIC_IRQChannelPreemptionPriority = 2;
    nvic.NVIC_IRQChannelSubPriority = 1;
    nvic.NVIC_IRQChannelCmd = ENABLE;
    NVIC_Init(&nvic);

    /* 6. 使能 IDLE 中断（用于尽快触发解析） */
    USART_ITConfig(USART1, USART_IT_IDLE, ENABLE);

    /* 7. 使能 USART */
    USART_Cmd(USART1, ENABLE);

    (void)long_wire; /* 采样时机由波特率决定；>20 cm 时调用方传 3 Mbps 即可 */
}

void link_port_usart1_dma_start(uint8_t *buf, uint32_t size) {
    DMA_Channel_TypeDef *ch = DMA1_Channel5;

    DMA_Cmd(ch, DISABLE);
    ch->CMAR = (uint32_t)buf;   /* 内存地址：环形缓冲起始（CIRC 模式自动回卷） */
    ch->CNDTR = size;           /* 环形缓冲大小 */
    DMA_ClearFlag(DMA1_FLAG_TC5 | DMA1_FLAG_HT5 | DMA1_FLAG_TE5);
    DMA_ITConfig(ch, DMA_IT_TC | DMA_IT_HT | DMA_IT_TE, ENABLE);
    DMA_Cmd(ch, ENABLE);
    USART_DMACmd(USART1, USART_DMAReq_Rx, ENABLE);
}

void link_port_usart1_dma_stop(void) {
    USART_DMACmd(USART1, USART_DMAReq_Rx, DISABLE);
    DMA_Cmd(DMA1_Channel5, DISABLE);
    DMA_ITConfig(DMA1_Channel5, DMA_IT_TC | DMA_IT_HT | DMA_IT_TE, DISABLE);
}

/* ===================================================================== */
/* 中断入口                                                              */
/* ===================================================================== */
void USART1_IRQHandler(void) {
    if (USART_GetITStatus(USART1, USART_IT_IDLE) != RESET) {
        (void)USART1->SR;
        (void)USART1->DR;
    }
    /* 溢出/帧错/噪声错：清标志（DMA 模式下 RXNE 由 DMA 消费） */
    if (USART_GetFlagStatus(USART1, USART_FLAG_ORE) != RESET ||
        USART_GetFlagStatus(USART1, USART_FLAG_FE) != RESET ||
        USART_GetFlagStatus(USART1, USART_FLAG_NE) != RESET) {
        (void)USART1->SR;
        (void)USART1->DR;
    }
}

void DMA1_Channel5_IRQHandler(void) {
    if (DMA_GetITStatus(DMA1_IT_TC5) != RESET) {
        DMA_ClearITPendingBit(DMA1_IT_TC5);
    }
    if (DMA_GetITStatus(DMA1_IT_HT5) != RESET) {
        DMA_ClearITPendingBit(DMA1_IT_HT5);
    }
    if (DMA_GetITStatus(DMA1_IT_TE5) != RESET) {
        DMA_ClearITPendingBit(DMA1_IT_TE5);
    }
}
