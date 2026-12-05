/**
 * @file motion.h
 * @brief 模块 07 · 3.7 TB6612 双 H 桥差速底盘运动 —— 头文件
 *
 * 契约来源：《项目总起大纲》§3.7 / §11.1（cmd 4–9 运动命令）/ §17
 *
 * 【引脚落值（§17）】
 *   PA8=PWMA(TIM1_CH1)、PA11=PWMB(TIM1_CH4)
 *   PB13=AIN1、PB14=AIN2、PB12=BIN1、PB15=BIN2
 *   STBY=3.3V（§17，直连，不受 MCU 控制）
 *   VM = SYS_5V 经负载开关（F103 PB6，模块 05 管理）
 *
 * 【运动语义（§3.7 / §11.1 cmd）】
 *   cmd4 前进 / cmd5 后退 / cmd6 左转 / cmd7 右转 / cmd8 停止 / cmd9 速度(arg)
 *   差速：左右轮同向=前进/后退；反向=原地转向
 *   驱动电源经负载开关；关闭移动或报警断电即禁止（由 protect 层置位）
 *
 * 【纯 C / Keil AC5】
 */
#ifndef MOTION_H
#define MOTION_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 运动方向（与 §11.1 cmd 号对齐） */
typedef enum {
    MOTION_STOP     = 0,
    MOTION_FORWARD  = 4,   /* cmd4 */
    MOTION_BACKWARD = 5,   /* cmd5 */
    MOTION_LEFT     = 6,   /* cmd6 原地左转 */
    MOTION_RIGHT    = 7,   /* cmd7 原地右转 */
} motion_dir_t;

/** @brief 初始化 TB6612（TIM1 PWM 20 kHz + 方向脚） */
void motion_init(void);

/**
 * @brief 设定运动方向与速度
 * @param dir   运动方向
 * @param speed 0–100（%）
 * @param power_allowed 驱动电源是否允许（负载开关通/关闭移动=假）；假则强制停止
 */
void motion_set(motion_dir_t dir, uint8_t speed, bool power_allowed);

/** @brief 立即停止（滑行，占空比归零 + 方向脚全 0） */
void motion_stop(void);

/** @brief 短路制动（方向脚全 1 + 占空比 0），用于急停/到位 */
void motion_brake(void);

/** @brief 当前方向 / 速度（0–100）/ 是否被禁止 */
motion_dir_t motion_current_dir(void);
uint8_t motion_current_speed(void);
bool motion_is_locked(void);

/** @brief 设置驱动电源允许标志（由 protect 层在「关闭移动」「报警断电」时清 0） */
void motion_set_power_allowed(bool allowed);

#ifdef __cplusplus
}
#endif

#endif /* MOTION_H */
