/**
 * @file protect.c
 * @brief 模块 05/07 · F103 执行端保护层实现（继电器 PB5 / 负载开关 PB6 / 失效安全）
 *
 * 契约：protect.h / board_pins.h
 *
 * 【引脚落值（§17）】
 *   继电器 IN = PB5：低=吸合；上电默认高=断开（§3.5 常开）
 *   负载开关 EN = PB6：高=通；上电默认低=断
 *
 * 【关键契约】
 *   失效安全：链路 watchdog 500 ms 无有效帧 → 断继电器+切电机（§17）
 *   急停：本地直接断，任何状态有效，≤200 ms（§6 / §7.15）
 *   继电器只断被测板，装置自身持续供电（§3.5）
 *
 * 【纯 C / Keil AC5】
 */
#include "protect.h"

#include "stm32f10x.h"
#include "board_pins.h"
#include "config.h"
#include "motion.h"

static volatile bool s_relay_closed = false;
static volatile bool s_motor_on = false;
static volatile bool s_estop = false;

static void gpio_write_relay(uint8_t level)
{
    /* §17：低电平吸合 → level 0=闭合 */
    GPIO_WriteBit(RELAY_PORT, RELAY_PIN, (level != 0U) ? Bit_SET : Bit_RESET);
}

static void gpio_write_motor_sw(uint8_t level)
{
    /* §17：高=通 */
    GPIO_WriteBit(MOTOR_SW_PORT, MOTOR_SW_PIN, (level != 0U) ? Bit_SET : Bit_RESET);
}

void protect_init(void)
{
    GPIO_InitTypeDef gpio;

    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOB, ENABLE);

    gpio.GPIO_Speed = GPIO_Speed_2MHz;
    gpio.GPIO_Mode = GPIO_Mode_Out_PP;
    gpio.GPIO_Pin = RELAY_PIN | MOTOR_SW_PIN;
    GPIO_Init(GPIOB, &gpio);

    /* 上电默认安全态（§3.5）：继电器断开（高）、电机断电（低） */
    gpio_write_relay(1U);
    gpio_write_motor_sw(CONFIG_MOTOR_SW_POWERON_LEVEL);
    s_relay_closed = false;
    s_motor_on = false;
    s_estop = false;

    /* 到站传感器 PB7：一期预留不装，不初始化（保持复位默认输入浮空） */
}

void protect_relay_close(void)
{
    gpio_write_relay(0U);   /* 低=吸合 */
    s_relay_closed = true;
}

void protect_relay_open(void)
{
    gpio_write_relay(1U);   /* 高=断开 */
    s_relay_closed = false;
}

bool protect_relay_is_closed(void) { return s_relay_closed; }

void protect_motor_power_on(void)
{
    gpio_write_motor_sw(1U);
    s_motor_on = true;
    motion_set_power_allowed(true);
}

void protect_motor_power_off(void)
{
    gpio_write_motor_sw(0U);
    s_motor_on = false;
    motion_set_power_allowed(false);
}

bool protect_motor_power_is_on(void) { return s_motor_on; }

void protect_estop_local(void)
{
    /* 立即硬动作：先断被测板，再切电机，最后制动（顺序保证被测板最先失电） */
    gpio_write_relay(1U);
    s_relay_closed = false;
    gpio_write_motor_sw(0U);
    s_motor_on = false;
    motion_set_power_allowed(false);
    motion_brake();
    s_estop = true;
}

void protect_link_failsafe(void)
{
    /* §17：F103 链路 watchdog 500 ms 无有效帧 → 自主断继电器+切电机（不依赖 S31） */
    gpio_write_relay(1U);
    s_relay_closed = false;
    gpio_write_motor_sw(0U);
    s_motor_on = false;
    motion_set_power_allowed(false);
    motion_stop();
}

bool protect_estop_triggered(void) { return s_estop; }

void protect_clear_estop(void) { s_estop = false; }
