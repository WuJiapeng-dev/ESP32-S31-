/**
 * @file timebase.c
 * @brief 模块 07 · F103 1 ms 时基实现（SysTick）
 *
 * 引脚落值：不涉及 GPIO。
 */
#include "timebase.h"

#include "stm32f10x.h"
#include "board_pins.h"

static volatile uint32_t s_ms = 0;

void timebase_init(void)
{
    /* SysTick：72 MHz / 1000 = 72000 */
    if (SysTick_Config(SystemCoreClock / TIMEBASE_SYSTICK_HZ)) {
        while (1) { }   /* 配置失败：停在此处（不会发生在正常时钟下） */
    }
    NVIC_SetPriority(SysTick_IRQn, 3);
}

void timebase_tick_isr(void)
{
    ++s_ms;
}

uint32_t timebase_millis(void) { return s_ms; }

bool timebase_expired(uint32_t start, uint32_t timeout_ms)
{
    return (uint32_t)(s_ms - start) >= timeout_ms;
}
