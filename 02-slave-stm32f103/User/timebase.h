/**
 * @file timebase.h
 * @brief 模块 07 · F103 1 ms 时基（SysTick）
 *
 * 引脚落值：不涉及 GPIO（SysTick 内核定时器）。
 */
#ifndef TIMEBASE_H
#define TIMEBASE_H

#include <stdint.h>
#include <stdbool.h>

/** @brief 初始化 SysTick 为 1 ms */
void timebase_init(void);

/** @brief 当前毫秒计数（开机起） */
uint32_t timebase_millis(void);

/** @brief 判断自 start 起是否已过 timeout_ms */
bool timebase_expired(uint32_t start, uint32_t timeout_ms);

/** @brief SysTick 中断服务（由 stm32f10x_it.c 的 SysTick_Handler 调用） */
void timebase_tick_isr(void);

#endif /* TIMEBASE_H */
