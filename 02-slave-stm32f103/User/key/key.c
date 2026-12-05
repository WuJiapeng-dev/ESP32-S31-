/**
 * @file key.c
 * @brief 模块 07 · 3.7 F103 按键实现（PB0 备用键 / PB1 急停键）
 *
 * 契约：key.h / board_pins.h / config.h
 *
 * 【引脚落值（§17）】PB0=备用键、PB1=急停键；内部上拉，对地 + 100nF 硬件消抖
 *
 * 【关键契约】
 *   短按 → cmd10（继电器切换请求）；长按 ≥2 s → cmd11（清锁定+自恢复）
 *   急停 → 任何状态立即本地断继电器+切电机并 cmd12，软件锁存（§6 / §7.15 ≤200 ms）
 *   消抖：20 ms 软件 + 100nF 硬件
 *
 * 【纯 C / Keil AC5】
 */
#include "key.h"

#include "stm32f10x.h"
#include "board_pins.h"
#include "config.h"
#include "protect.h"

/* 消抖与判定参数（config.h 集中定义） */
#define KEY_STABLE_MS        CONFIG_KEY_DEBOUNCE_MS   /* 20 ms */
#define KEY_LONG_MS          CONFIG_KEY_LONG_PRESS_MS /* 2000 ms */

typedef struct {
    uint8_t  raw_pressed;
    uint8_t  stable_pressed;
    uint8_t  long_reported;
    uint32_t raw_change_ms;
    uint32_t press_start_ms;
} key_state_t;

static key_state_t s_spare;
static key_state_t s_estop;
static key_callback_t s_cb = 0;
static volatile bool s_estop_latched = false;

static bool pin_pressed(GPIO_TypeDef *port, uint16_t pin)
{
    /* 按下=PIN 被拉到地=低电平（内部上拉） */
    return GPIO_ReadInputDataBit(port, pin) == Bit_RESET;
}

void key_set_callback(key_callback_t cb) { s_cb = cb; }

void key_init(void)
{
    GPIO_InitTypeDef gpio;
    EXTI_InitTypeDef exti;
    NVIC_InitTypeDef nvic;

    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOB | RCC_APB2Periph_AFIO, ENABLE);

    /* PB0 / PB1：输入上拉（对地按键，松开=高） */
    gpio.GPIO_Speed = GPIO_Speed_2MHz;
    gpio.GPIO_Mode = GPIO_Mode_IPU;
    gpio.GPIO_Pin = KEY_SPARE_PIN | KEY_ESTOP_PIN;
    GPIO_Init(GPIOB, &gpio);

    /* EXTI0（PB0）下降沿：禁用，避免中断里做判定；用轮询消抖，
     * 中断仅用于唤醒/降低延迟（参考实现曾用中断内直接判定，易抖动误触发） */
    GPIO_EXTILineConfig(KEY_SPARE_EXTI_PORT, KEY_SPARE_EXTI_PIN);
    GPIO_EXTILineConfig(KEY_ESTOP_EXTI_PORT, KEY_ESTOP_EXTI_PIN);

    exti.EXTI_Line = KEY_SPARE_EXTI_LINE;
    exti.EXTI_Mode = EXTI_Mode_Interrupt;
    exti.EXTI_Trigger = EXTI_Trigger_Falling;
    exti.EXTI_LineCmd = ENABLE;
    EXTI_Init(&exti);

    exti.EXTI_Line = KEY_ESTOP_EXTI_LINE;
    EXTI_Init(&exti);

    nvic.NVIC_IRQChannel = KEY_SPARE_EXTI_IRQn;
    nvic.NVIC_IRQChannelPreemptionPriority = 2;
    nvic.NVIC_IRQChannelSubPriority = 2;
    nvic.NVIC_IRQChannelCmd = ENABLE;
    NVIC_Init(&nvic);

    nvic.NVIC_IRQChannel = KEY_ESTOP_EXTI_IRQn;
    nvic.NVIC_IRQChannelPreemptionPriority = 0;   /* 急停最高优先级（§3.7） */
    nvic.NVIC_IRQChannelSubPriority = 0;
    NVIC_Init(&nvic);

    s_spare.raw_pressed = pin_pressed(KEY_SPARE_PORT, KEY_SPARE_PIN) ? 1U : 0U;
    s_spare.stable_pressed = s_spare.raw_pressed;
    s_spare.long_reported = 0U;
    s_spare.raw_change_ms = 0U;
    s_spare.press_start_ms = 0U;

    s_estop.raw_pressed = pin_pressed(KEY_ESTOP_PORT, KEY_ESTOP_PIN) ? 1U : 0U;
    s_estop.stable_pressed = s_estop.raw_pressed;
    s_estop.long_reported = 0U;
    s_estop.raw_change_ms = 0U;
    s_estop.press_start_ms = 0U;
    s_estop_latched = false;
}

bool key_estop_latched(void) { return s_estop_latched; }
void key_clear_estop_latch(void) { s_estop_latched = false; }

/* 急停处理：本地立即断继电器+切电机（不依赖 S31，§6 / §7.15） */
static void handle_estop(void)
{
    s_estop_latched = true;
    /* 本地硬动作（≤200 ms 满足：此处为毫秒级） */
    protect_estop_local();
    if (s_cb) {
        s_cb(KEY_EV_ESTOP);   /* app 层负责发 cmd12 给 S31 */
    }
}

void key_poll(uint32_t now_ms)
{
    /* ---------- 急停键：最高优先级，任何状态立即生效 ---------- */
    {
        uint8_t raw = pin_pressed(KEY_ESTOP_PORT, KEY_ESTOP_PIN) ? 1U : 0U;
        if (raw != s_estop.raw_pressed) {
            s_estop.raw_pressed = raw;
            s_estop.raw_change_ms = now_ms;
        } else if (raw != s_estop.stable_pressed &&
                   (now_ms - s_estop.raw_change_ms) >= KEY_STABLE_MS) {
            s_estop.stable_pressed = raw;
            if (raw) {
                handle_estop();
            }
        }
    }

    /* ---------- 备用键：短按/长按 ---------- */
    {
        uint8_t raw = pin_pressed(KEY_SPARE_PORT, KEY_SPARE_PIN) ? 1U : 0U;
        if (raw != s_spare.raw_pressed) {
            s_spare.raw_pressed = raw;
            s_spare.raw_change_ms = now_ms;
        } else if (raw != s_spare.stable_pressed &&
                   (now_ms - s_spare.raw_change_ms) >= KEY_STABLE_MS) {
            s_spare.stable_pressed = raw;
            if (raw) {
                s_spare.press_start_ms = now_ms;
                s_spare.long_reported = 0U;
            } else {
                /* 松开：若未上报长按 → 短按 */
                if (!s_spare.long_reported && s_cb) {
                    s_cb(KEY_EV_SHORT);
                }
                s_spare.long_reported = 0U;
            }
        }
        /* 按住超过 2 s：上报长按（只上报一次，不等松开） */
        if (s_spare.stable_pressed && !s_spare.long_reported &&
            (now_ms - s_spare.press_start_ms) >= KEY_LONG_MS) {
            s_spare.long_reported = 1U;
            if (s_cb) {
                s_cb(KEY_EV_LONG);
            }
        }
    }
}

void key_exti0_irq_handler(void)
{
    if (EXTI_GetITStatus(KEY_SPARE_EXTI_LINE) != RESET) {
        EXTI_ClearITPendingBit(KEY_SPARE_EXTI_LINE);
        /* 仅清中断，判定交给 key_poll（消抖） */
    }
}

void key_exti1_irq_handler(void)
{
    if (EXTI_GetITStatus(KEY_ESTOP_EXTI_LINE) != RESET) {
        EXTI_ClearITPendingBit(KEY_ESTOP_EXTI_LINE);
        /* 急停要求最高实时性：中断内立即硬断电，再等 poll 上报 cmd12 */
        if (pin_pressed(KEY_ESTOP_PORT, KEY_ESTOP_PIN) && !s_estop_latched) {
            s_estop_latched = true;
            protect_estop_local();
        }
    }
}
