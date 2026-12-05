/**
 * @file protect.h
 * @brief 模块 05/07 · F103 执行端保护层（继电器 PB5 / 负载开关 PB6）—— 头文件
 *
 * 契约来源：《项目总起大纲》§3.5 / §11.1（relay/motor_pwr 状态字段）/ §17 执行端移交
 *
 * 【引脚落值（§17，执行端移交 F103）】
 *   继电器 IN = PB5：**低电平吸合**；上电默认高=断开（§3.5 常开，被测板不带电）
 *   负载开关 EN = PB6：**高=通**；上电默认低=断（禁止移动）
 *   到站传感器 PB7：一期预留不装
 *
 * 【失效安全（§17）】
 *   F103 链路 watchdog 500 ms 无有效帧 → 自主断继电器 + 切电机（不依赖 S31）
 *   急停 PB1 → 本地直接断（最高优先级）
 *
 * 【纯 C / Keil AC5】
 */
#ifndef PROTECT_F103_H
#define PROTECT_F103_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief 初始化 PB5/PB6，立即置为安全默认（继电器断开、电机断电） */
void protect_init(void);

/** @brief 继电器闭合（PB5=低） */
void protect_relay_close(void);

/** @brief 继电器断开（PB5=高） */
void protect_relay_open(void);

/** @brief 继电器是否闭合 */
bool protect_relay_is_closed(void);

/** @brief 负载开关通（PB6=高，允许移动） */
void protect_motor_power_on(void);

/** @brief 负载开关断（PB6=低，禁止移动） */
void protect_motor_power_off(void);

/** @brief 电机电源是否通 */
bool protect_motor_power_is_on(void);

/**
 * @brief 急停本地动作：立即断继电器 + 切电机（不依赖 S31，§6 / §7.15 ≤200 ms）
 * @note 由 key 模块在 EXTI/消抖后调用；可重入安全
 */
void protect_estop_local(void);

/**
 * @brief 链路 watchdog 失效安全动作：断继电器 + 切电机（§17）
 * @note 由 link 模块在 500 ms 无有效帧时调用
 */
void protect_link_failsafe(void);

/** @brief 急停是否已触发（软件锁存，复位清除） */
bool protect_estop_triggered(void);

/** @brief 清除急停锁存（复位流程用） */
void protect_clear_estop(void);

#ifdef __cplusplus
}
#endif

#endif /* PROTECT_F103_H */
