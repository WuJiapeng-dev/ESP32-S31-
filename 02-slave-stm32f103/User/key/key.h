/**
 * @file key.h
 * @brief 模块 07 · 3.7 F103 按键（备用键 PB0 / 急停键 PB1）—— 头文件
 *
 * 契约来源：《项目总起大纲》§3.7 / §6 / §11.1（cmd10/11/12）/ §17
 *
 * 【引脚落值（§17）】备用键 PB0、急停键 PB1，内部上拉，对地 6×6 轻触 + 100nF 硬件消抖
 *
 * 【语义】
 *   备用键短按 → 继电器切换请求（cmd10）；锁定态拒绝并屏显（由 app 层判断）
 *   备用键长按 ≥2 s → 清除锁定 + 本地自恢复显示/链路（先本地恢复，再发 cmd11）
 *   急停键 → 任何状态（含播报/锁定）立即本地断继电器+切电机电源，并发 cmd12（§6）
 *   急停软件锁存：按下后保持急停态，仅复位清除
 *
 * 【纯 C / Keil AC5】
 */
#ifndef KEY_H
#define KEY_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 按键事件（与 event_bus.h KEY_EVT_* 对齐） */
typedef enum {
    KEY_EV_NONE      = 0,
    KEY_EV_SHORT     = 1,   /* 短按：继电器切换请求（cmd10） */
    KEY_EV_LONG      = 2,   /* 长按 ≥2 s：清锁定 + 自恢复（cmd11） */
    KEY_EV_ESTOP     = 3,   /* 急停（cmd12） */
} key_event_t;

/* 按键回调（在 key_poll 上下文调用，app 层负责发帧/操作执行端） */
typedef void (*key_callback_t)(key_event_t ev);

/** @brief 初始化 PB0/PB1（内部上拉 + EXTI 下降沿中断） */
void key_init(void);

/** @brief 注册回调 */
void key_set_callback(key_callback_t cb);

/**
 * @brief 周期调用（建议 5–10 ms），完成软件消抖与短按/长按判定
 * @param now_ms 当前毫秒
 */
void key_poll(uint32_t now_ms);

/** @brief 急停是否处于软件锁存态 */
bool key_estop_latched(void);

/** @brief 清除急停锁存（仅供复位流程调用） */
void key_clear_estop_latch(void);

/** @brief EXTI0 / EXTI1 中断入口（由 stm32f10x_it.c 调用） */
void key_exti0_irq_handler(void);
void key_exti1_irq_handler(void);

#ifdef __cplusplus
}
#endif

#endif /* KEY_H */
