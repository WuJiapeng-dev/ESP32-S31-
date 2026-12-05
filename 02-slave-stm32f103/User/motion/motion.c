/**
 * @file motion.c
 * @brief 模块 07 · 3.7 TB6612 差速底盘运动实现
 *
 * 契约：motion.h / board_pins.h / config.h
 *
 * 【引脚落值（§17）】PA8=PWMA(TIM1_CH1)、PA11=PWMB(TIM1_CH4)、
 *   PB13=AIN1、PB14=AIN2、PB12=BIN1、PB15=BIN2；STBY=3.3V 直连
 *
 * 【关键契约】cmd4 前进/5 后退/6 左转/7 右转/8 停止/9 速度；差速转向；
 *   驱动电源经负载开关（PB6），报警或"关闭移动"时强制禁止（§3.5）
 *
 * 【真值表（TB6612，参考「TB6612 接线图」）】
 *   正转：IN1=1 IN2=0；反转：IN1=0 IN2=1；短路制动：IN1=1 IN2=1；滑行：IN1=0 IN2=0
 *   前进 = 左右正转；后退 = 左右反转；左转 = 左反转/右正转；右转 = 左正转/右反转
 *   ⚠ 不得用"符号 + 反推"实现 brake/coast（参考实现曾因此上电即冲出，见修复清单 #1）
 *
 * 【纯 C / Keil AC5】
 */
#include "motion.h"

#include "stm32f10x.h"
#include "board_pins.h"
#include "config.h"

static volatile motion_dir_t s_dir = MOTION_STOP;
static volatile uint8_t s_speed = 0;
static volatile bool s_power_allowed = true;

/* TIM1 PWM 周期（ARR）与预分频：72 MHz / 20 kHz = 3600 */
#define MOTOR_ARR     (3600U - 1U)

static void set_duty(uint16_t ch1, uint16_t ch2)
{
    TIM_SetCompare1(MOTOR_PWM_TIM, ch1);
    TIM_SetCompare4(MOTOR_PWM_TIM, ch2);
}

static uint16_t speed_to_ccr(uint8_t speed)
{
    uint32_t ccr;
    if (speed > 100U) {
        speed = 100U;
    }
    ccr = ((uint32_t)MOTOR_ARR * speed) / 100U;
    return (uint16_t)ccr;
}

/* 左右轮方向：l_fwd/r_fwd 1=正转 0=反转；0xFFFF 表示短路制动；0xFFFE 表示滑行 */
static void set_wheels(uint16_t left_mode, uint16_t right_mode, uint16_t ccr)
{
    /* 左轮 */
    if (left_mode == 0xFFFEU) {
        GPIO_ResetBits(MOTOR_AIN1_PORT, MOTOR_AIN1_PIN);
        GPIO_ResetBits(MOTOR_AIN2_PORT, MOTOR_AIN2_PIN);
    } else if (left_mode == 0xFFFFU) {
        GPIO_SetBits(MOTOR_AIN1_PORT, MOTOR_AIN1_PIN);
        GPIO_SetBits(MOTOR_AIN2_PORT, MOTOR_AIN2_PIN);
    } else if (left_mode != 0U) {
        GPIO_SetBits(MOTOR_AIN1_PORT, MOTOR_AIN1_PIN);
        GPIO_ResetBits(MOTOR_AIN2_PORT, MOTOR_AIN2_PIN);
    } else {
        GPIO_ResetBits(MOTOR_AIN1_PORT, MOTOR_AIN1_PIN);
        GPIO_SetBits(MOTOR_AIN2_PORT, MOTOR_AIN2_PIN);
    }
    /* 右轮 */
    if (right_mode == 0xFFFEU) {
        GPIO_ResetBits(MOTOR_BIN1_PORT, MOTOR_BIN1_PIN);
        GPIO_ResetBits(MOTOR_BIN2_PORT, MOTOR_BIN2_PIN);
    } else if (right_mode == 0xFFFFU) {
        GPIO_SetBits(MOTOR_BIN1_PORT, MOTOR_BIN1_PIN);
        GPIO_SetBits(MOTOR_BIN2_PORT, MOTOR_BIN2_PIN);
    } else if (right_mode != 0U) {
        GPIO_SetBits(MOTOR_BIN1_PORT, MOTOR_BIN1_PIN);
        GPIO_ResetBits(MOTOR_BIN2_PORT, MOTOR_BIN2_PIN);
    } else {
        GPIO_ResetBits(MOTOR_BIN1_PORT, MOTOR_BIN1_PIN);
        GPIO_SetBits(MOTOR_BIN2_PORT, MOTOR_BIN2_PIN);
    }
    set_duty(ccr, ccr);
}

void motion_init(void)
{
    GPIO_InitTypeDef gpio;
    TIM_TimeBaseInitTypeDef tb;
    TIM_OCInitTypeDef oc;

    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA | RCC_APB2Periph_GPIOB |
                               MOTOR_PWM_CLK,
                           ENABLE);

    /* PA8 / PA11：TIM1 CH1/CH4 复用推挽 */
    gpio.GPIO_Speed = GPIO_Speed_50MHz;
    gpio.GPIO_Mode = GPIO_Mode_AF_PP;
    gpio.GPIO_Pin = MOTOR_PWMA_PIN;
    GPIO_Init(MOTOR_PWMA_PORT, &gpio);
    gpio.GPIO_Pin = MOTOR_PWMB_PIN;
    GPIO_Init(MOTOR_PWMB_PORT, &gpio);

    /* 方向脚 */
    gpio.GPIO_Mode = GPIO_Mode_Out_PP;
    gpio.GPIO_Pin = MOTOR_AIN1_PIN | MOTOR_AIN2_PIN | MOTOR_BIN1_PIN | MOTOR_BIN2_PIN;
    GPIO_Init(GPIOB, &gpio);
    /* 上电即滑行（IN=0,0），占空比 0 */
    GPIO_ResetBits(GPIOB, MOTOR_AIN1_PIN | MOTOR_AIN2_PIN | MOTOR_BIN1_PIN | MOTOR_BIN2_PIN);

    /* TIM1：20 kHz PWM */
    TIM_TimeBaseStructInit(&tb);
    tb.TIM_Prescaler = 0U;
    tb.TIM_CounterMode = TIM_CounterMode_Up;
    tb.TIM_Period = MOTOR_ARR;
    tb.TIM_ClockDivision = TIM_CKD_DIV1;
    tb.TIM_RepetitionCounter = 0U;
    TIM_TimeBaseInit(MOTOR_PWM_TIM, &tb);

    TIM_OCStructInit(&oc);
    oc.TIM_OCMode = TIM_OCMode_PWM1;
    oc.TIM_OutputState = TIM_OutputState_Enable;
    oc.TIM_Pulse = 0U;
    oc.TIM_OCPolarity = TIM_OCPolarity_High;
    TIM_OC1Init(MOTOR_PWM_TIM, &oc);
    TIM_OC4Init(MOTOR_PWM_TIM, &oc);
    TIM_OC1PreloadConfig(MOTOR_PWM_TIM, TIM_OCPreload_Enable);
    TIM_OC4PreloadConfig(MOTOR_PWM_TIM, TIM_OCPreload_Enable);
    TIM_ARRPreloadConfig(MOTOR_PWM_TIM, ENABLE);
    /* 主输出使能（高级定时器 TIM1 必需） */
    TIM_CtrlPWMOutputs(MOTOR_PWM_TIM, ENABLE);
    TIM_Cmd(MOTOR_PWM_TIM, ENABLE);

    s_dir = MOTION_STOP;
    s_speed = 0;
    motion_stop();
}

void motion_set(motion_dir_t dir, uint8_t speed, bool power_allowed)
{
    uint16_t ccr;

    if (!power_allowed || !s_power_allowed) {
        /* 驱动电源被切（关闭移动 / 报警断电）：强制停止，不接受任何运动（§3.5） */
        motion_stop();
        return;
    }
    if (speed > 100U) {
        speed = 100U;
    }
    s_dir = dir;
    s_speed = speed;

    if (dir == MOTION_STOP || speed == 0U) {
        motion_stop();
        return;
    }

    ccr = speed_to_ccr(speed);
    switch (dir) {
    case MOTION_FORWARD:   set_wheels(1U, 1U, ccr); break;
    case MOTION_BACKWARD:  set_wheels(0U, 0U, ccr); break;
    case MOTION_LEFT:      set_wheels(0U, 1U, ccr); break;   /* 左反转/右正转 */
    case MOTION_RIGHT:     set_wheels(1U, 0U, ccr); break;   /* 左正转/右反转 */
    default:               motion_stop(); break;
    }
}

void motion_stop(void)
{
    set_wheels(0xFFFEU, 0xFFFEU, 0U);   /* 滑行 */
    s_dir = MOTION_STOP;
    s_speed = 0;
}

void motion_brake(void)
{
    set_wheels(0xFFFFU, 0xFFFFU, 0U);   /* 短路制动 */
    s_dir = MOTION_STOP;
    s_speed = 0;
}

motion_dir_t motion_current_dir(void) { return s_dir; }
uint8_t motion_current_speed(void) { return s_speed; }
bool motion_is_locked(void) { return !s_power_allowed; }

void motion_set_power_allowed(bool allowed)
{
    s_power_allowed = allowed;
    if (!allowed) {
        motion_stop();
    }
}
