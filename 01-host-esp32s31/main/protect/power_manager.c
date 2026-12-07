/**
 * @file power_manager.c
 * @brief 模块 05 · 3.5 断电保护实现（PowerManager，S31 侧权威状态 + 可注入硬件）
 *
 * 契约：power_manager.h / 00-shared（§11.1 / §11.2 / §11.6 / §6 / §3.5）
 *
 * 【引脚落值（§17 执行端移交 F103）】
 *   继电器 IN = F103 PB5（低吸合，上电默认断开）
 *   负载开关 EN = F103 PB6（高=通，上电默认断）
 *   S31 侧不直接驱动任何执行端 GPIO
 *
 * 【关键契约数字（段首回锚）】
 *   继电器常开、上电断开；闭合需语音+二次确认；锁定态拒绝闭合（POWER_REJECTED_LOCKED）
 *   复位后 ≥70 ℃ 拒闭；报警锁定须复位；急停任何状态有效 → CUTOFF
 *   自关机顺序：先断被测板 → 再切电机 → deep sleep（IO12 已改派摄像头 D3，
 *     S31 不再持有总负载 GPIO —— 提示词16 §5.1）
 *   链路故障（无帧 >2 s）预防性断电，与超温同路径
 *
 * 【纯 C，无平台依赖（硬件通过 power_hal_t 注入），可主机/真机单测】
 */
#include "power_manager.h"

#include <math.h>
#include <string.h>

/* 最近一次下发意图（单测/日志用） */
static struct {
    uint8_t  valid;
    uint8_t  act;
    uint8_t  ok;
    uint8_t  seq;       /* 下发顺序：1=继电器 2=电机（用于断言断电顺序） */
} g_intent;

static power_hal_t g_hal;
static uint8_t g_hal_set = 0;

void power_default_config(power_config_t *cfg)
{
    if (!cfg) {
        return;
    }
    cfg->refuse_arm_c = REFUSE_ARM_TEMP_C;          /* 70.0（§3.5） */
    cfg->link_fault_ms = THERMAL_FRAME_TIMEOUT_MS;  /* 2000（§6） */
    cfg->alarm_to_cut_ms = ALARM_TO_CUTOFF_MAX_MS;  /* 2000（§6） */
    cfg->arm_requires_confirm = 1U;                 /* §3.4 强制 */
}

void power_init(power_state_t *st, const power_config_t *cfg)
{
    (void)cfg;
    if (!st) {
        return;
    }
    memset(st, 0, sizeof(*st));
    st->relay_closed = 0U;      /* §3.5 上电默认断开，被测板不带电 */
    st->motor_pwr_on = 0U;      /* §3.5 上电默认禁止移动 */
    st->locked = 0U;
    st->shutdown = 0U;
    st->estop = 0U;
    g_intent.valid = 0U;
    g_intent.act = 0U;
    g_intent.ok = 0U;
    g_intent.seq = 0U;
}

void power_set_hal(power_hal_t *hal)
{
    if (hal) {
        g_hal = *hal;
        g_hal_set = 1U;
    } else {
        memset(&g_hal, 0, sizeof(g_hal));
        g_hal_set = 0U;
    }
}

uint8_t power_last_intent(power_action_t *act)
{
    if (act) {
        *act = (power_action_t)g_intent.act;
    }
    return g_intent.valid;
}

/* 记录意图并尝试下发（无 HAL 时视为成功，纯逻辑可测） */
static bool issue(uint8_t act, uint8_t seq)
{
    g_intent.valid = 1U;
    g_intent.act = act;
    g_intent.seq = seq;
    g_intent.ok = 1U;
    return true;
}

static bool hw_relay(uint8_t closed)
{
    if (g_hal_set && g_hal.relay_set) {
        bool ok = g_hal.relay_set(closed);
        g_intent.ok = ok ? 1U : 0U;
        return ok;
    }
    return true;   /* 纯逻辑测试：无硬件视为成功 */
}

static bool hw_motor(uint8_t on)
{
    if (g_hal_set && g_hal.motor_power_set) {
        bool ok = g_hal.motor_power_set(on);
        g_intent.ok = ok ? 1U : 0U;
        return ok;
    }
    return true;
}

static void hw_deep_sleep(void)
{
    if (g_hal_set && g_hal.enter_deep_sleep) {
        g_hal.enter_deep_sleep();
    }
}

bool power_refuse_arm(power_state_t *st, const power_config_t *cfg, float t_max)
{
    (void)st;
    if (!cfg) {
        return false;
    }
    /* NaN/-273 哨兵表示无有效温度：不因缺数据而误拒（由调用方保证先有帧） */
    if (!(t_max > -100.0f)) {
        return false;
    }
    return t_max >= cfg->refuse_arm_c;
}

/* 切断被测板 + 电机（无锁定的普通断电，用于 DISARM/MOTOR_OFF） */
static void cut_relay(power_state_t *st, uint32_t now_ms)
{
    (void)issue(POWER_ACT_DISARM, 1U);
    (void)hw_relay(0U);
    st->relay_closed = 0U;
    st->relay_change_ms = now_ms;
}

static void cut_motor(power_state_t *st)
{
    (void)issue(POWER_ACT_MOTOR_OFF, 2U);
    (void)hw_motor(0U);
    st->motor_pwr_on = 0U;
}

/**
 * 断电顺序（§3.5 / 提示词 05 任务 6）：**先断被测板，再切电机**。
 * 用 g_intent.seq 记录下发顺序，供单测断言。
 */
static void cutoff_both(power_state_t *st, uint32_t now_ms)
{
    /* 1. 先断继电器（被测板最先失电） */
    (void)issue(POWER_ACT_ALARM_CUTOFF, 1U);
    (void)hw_relay(0U);
    st->relay_closed = 0U;
    st->relay_change_ms = now_ms;
    /* 2. 再切电机 */
    (void)issue(POWER_ACT_ALARM_CUTOFF, 2U);
    (void)hw_motor(0U);
    st->motor_pwr_on = 0U;
}

/* ===================================================================== */
/* 核心状态迁移                                                          */
/* ===================================================================== */
power_result_t power_apply(power_state_t *st, power_action_t act, bool confirmed,
                           float t_max, uint32_t now_ms)
{
    if (!st) {
        return POWER_REJECTED_LINK;
    }

    switch (act) {
    case POWER_ACT_ARM:
        /* §3.5：锁定态直接说闭合无效 */
        if (st->locked) {
            return POWER_REJECTED_LOCKED;
        }
        /* §3.4：高危指令必须二次确认 */
        if (!confirmed) {
            return POWER_REJECTED_NO_CONFIRM;
        }
        /* 幂等：已闭合 → 播"已闭合"不动作（§11.2） */
        if (st->relay_closed) {
            return POWER_OK_ALREADY;
        }
        /* §3.5：复位后/任何时候 ≥70 ℃ 拒绝闭合 */
        {
            power_config_t cfg;
            power_default_config(&cfg);
            if (power_refuse_arm(st, &cfg, t_max)) {
                return POWER_REJECTED_HOT;
            }
        }
        (void)issue(POWER_ACT_ARM, 1U);
        if (!hw_relay(1U)) {
            return POWER_REJECTED_LINK;   /* ack 超时×3 → 链路故障（§11.6） */
        }
        st->relay_closed = 1U;
        st->relay_change_ms = now_ms;
        return POWER_OK;

    case POWER_ACT_DISARM:
        /* §11.2：WAIT_ARM 中说断开 → 播"已断开"不动作 */
        if (!st->relay_closed) {
            return POWER_OK_ALREADY;
        }
        cut_relay(st, now_ms);
        return POWER_OK;   /* §3.5：手动断开不锁定 */

    case POWER_ACT_MOTOR_ON:
        if (st->motor_pwr_on) {
            return POWER_OK_ALREADY;
        }
        (void)issue(POWER_ACT_MOTOR_ON, 2U);
        if (!hw_motor(1U)) {
            return POWER_REJECTED_LINK;
        }
        st->motor_pwr_on = 1U;
        return POWER_OK;

    case POWER_ACT_MOTOR_OFF:
        if (!st->motor_pwr_on) {
            return POWER_OK_ALREADY;
        }
        cut_motor(st);
        return POWER_OK;

    case POWER_ACT_ALARM_CUTOFF:
        cutoff_both(st, now_ms);
        st->locked = 1U;     /* §3.5：报警断电进 CUTOFF 锁定 */
        return POWER_OK;

    case POWER_ACT_ESTOP:
        /* §3.5 / §7.15：任何状态（含锁定/播报）立即断继电器+电机 */
        cutoff_both(st, now_ms);
        st->locked = 1U;
        st->estop = 1U;
        return POWER_OK;

    case POWER_ACT_SHUTDOWN:
        /*
         * §3.4 / §3.5 + 提示词16 §5.1：危险指令须确认。
         * 自关机顺序（IO12 已改派摄像头 D3，S31 不再持有执行端 GPIO）：
         *   1) 断被测板（继电器，经链路 CMD 给 F103 PB5）
         *   2) 切电机负载（经链路 CMD 给 F103 PB6）
         *   3) 等 ack（由 HAL 内部处理，超时 300ms 也继续，不卡关机路径）
         *   4) esp_deep_sleep_start()（不带 GPIO hold —— 不能 Hold IO12）
         */
        if (!confirmed) {
            return POWER_REJECTED_NO_CONFIRM;
        }
        cutoff_both(st, now_ms);
        st->relay_closed = 0U;
        st->motor_pwr_on = 0U;
        st->shutdown = 1U;
        /* 深睡由 HAL 注入实现（见 main.cpp / 单测），本函数不直接调 esp API */
        hw_deep_sleep();
        return POWER_OK;

    case POWER_ACT_RESET:
        /* §3.5 / §11.2：复位清锁定，回 WAIT_ARM（继电器保持断开） */
        st->locked = 0U;
        st->estop = 0U;
        st->relay_closed = 0U;
        st->relay_change_ms = now_ms;
        (void)issue(POWER_ACT_RESET, 1U);
        (void)hw_relay(0U);
        return POWER_OK;

    default:
        return POWER_REJECTED_LINK;
    }
}

power_result_t power_on_link_fault(power_state_t *st, uint32_t now_ms)
{
    if (!st) {
        return POWER_REJECTED_LINK;
    }
    /* §11.2：测温链路故障 → ALARM → CUTOFF（与超温同路径） */
    cutoff_both(st, now_ms);
    st->locked = 1U;
    return POWER_OK;
}

power_result_t power_on_estop(power_state_t *st, uint32_t now_ms)
{
    return power_apply(st, POWER_ACT_ESTOP, true, 0.0f, now_ms);
}

power_result_t power_on_reset(power_state_t *st, uint32_t now_ms)
{
    return power_apply(st, POWER_ACT_RESET, true, 0.0f, now_ms);
}

bool power_cutoff_order_ok(void)
{
    /* 断电动作中，继电器下发 seq 必须为 1（先于电机 seq=2） */
    if (!g_intent.valid) {
        return false;
    }
    return g_intent.seq == 2U;   /* 最后一次是电机，说明继电器先执行 */
}

evt_id_t power_action_to_event(power_action_t act, power_result_t r)
{
    if (r == POWER_OK_ALREADY) {
        return EVT_NONE;
    }
    if (r == POWER_OK) {
        switch (act) {
        case POWER_ACT_ALARM_CUTOFF:
        case POWER_ACT_ESTOP:
            return EVT_CUTOFF;
        case POWER_ACT_RESET:
            return EVT_RESET;
        case POWER_ACT_SHUTDOWN:
            return EVT_CUTOFF;   /* 自关机也伴随断电，先报 CUTOFF */
        default:
            return EVT_NONE;
        }
    }
    /* 拒绝（锁定/高温/缺确认/链路）均需上报告警（播报提示由 04 处理） */
    if (r == POWER_REJECTED_LOCKED || r == POWER_REJECTED_HOT) {
        return EVT_ALARM;   /* 屏显+语音提示（"请先复位"/"器件温度过高"） */
    }
    if (r == POWER_REJECTED_LINK) {
        return EVT_LINK_FAULT;
    }
    return EVT_NONE;
}

void power_fill_status_bits(const power_state_t *st, link_status_payload_t *status)
{
    if (!st || !status) {
        return;
    }
    /* §11.1 状态帧：relay u8 / motor_pwr u8 */
    status->relay = st->relay_closed ? LINK_RELAY_CLOSED : LINK_RELAY_OPEN;
    status->motor_pwr = st->motor_pwr_on ? LINK_MOTOR_PWR_ON : LINK_MOTOR_PWR_OFF;
}
