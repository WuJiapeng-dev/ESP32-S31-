/**
 * @file power_manager.h
 * @brief 模块 05 · 3.5 断电保护（PowerManager）—— 头文件
 *
 * 契约来源：《项目总起大纲》§3.5 / §11.1 / §11.2 / §6 / §7 / §17；提示词 05。
 *
 * 【执行端位置（§17 执行端移交）】
 *   继电器 IN   = F103 **PB5**（低电平吸合），上电默认断开（§3.5 常开）
 *   负载开关 EN = F103 **PB6**（高=通），上电默认断
 *   到站传感器  = F103 PB7（一期预留）
 *   S31 侧不直接驱动任何执行端 GPIO，只保留 **IO12 = 深睡/总负载监督**
 *   → S31 通过 §11.1 cmd 帧发令 + 收 0x04 ack + 超时重发 ×3（§11.6）
 *
 * 【本模块逻辑（S31 侧）】
 *   1. 继电器常开、上电默认断开（被测板不带电）
 *   2. 闭合仅由语音"闭合继电器"+二次确认触发；判定异常 GPIO 断开
 *   3. 语音"断开继电器"随时回 WAIT_ARM 不锁定；报警断电进 CUTOFF 锁定
 *   4. 复位后 ≥70 ℃ 拒闭（§3.5）
 *   5. 电机负载开关：语音"关闭移动/启动移动"仅切电源；报警时自动切断
 *   6. 急停 cmd12：任何状态（含播报/锁定）立即断继电器+电机 → CUTOFF
 *   7. 自关机（一期 USB 供电语义）：先断被测板与电机 → IO12 断总负载 → deep sleep
 *   8. 失效安全：S31 复位/掉电继电器保持断开；link_fault 预防性断电
 *
 * 【可单测】全部状态迁移为纯函数，GPIO/USB 通过命令下发回调注入（不直接碰硬件），
 *   因此主机/真机均可跑状态×指令矩阵单测。
 */
#ifndef POWER_MANAGER_H
#define POWER_MANAGER_H

#include <stdint.h>
#include <stdbool.h>

#include "contract.h"
#include "link_proto.h"
#include "event_bus.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ===================================================================== */
/* 继电器 / 电机电源命令（发给 F103，§11.1 cmd；F103 侧落到 PB5/PB6）      */
/* ===================================================================== */
/*
 * §11.1 的 cmd 1–12 不含"继电器闭合/断开"与"电机电源开关"，它们由：
 *   - 语音/JSON 命令（arm / disarm / motor_on / motor_off）在 S31 侧解释；
 *   - 经 cmd 帧下发到 F103 的实际执行命令复用 cmd10（按键短按=继电器切换请求）
 *     与 cmd2（停靠）语义之外，**这里不发明新 cmd 号**（§11 契约不得发明）。
 * 落地方式：继电器闭合/断开发给 F103 的**执行指令走 JSON cmd 语义 + 状态帧 relay 位**，
 *   并由 F103 的 cmd10/11/12 事件回读状态；S31 侧维护权威状态（见 power_state_t）。
 * 本模块内的"下发"回调仅表达意图，具体链路时序由模块 06 组装。
 */

/** 断电保护层状态（与主状态机的继电器/电机维度） */
typedef struct {
    uint8_t relay_closed;       /* 1=继电器闭合（被测板上电） */
    uint8_t motor_pwr_on;       /* 1=电机电源通（允许移动） */
    uint8_t locked;             /* 1=CUTOFF 锁定（报警断电后，须复位） */
    uint8_t shutdown;           /* 1=已进入自关机流程 */
    uint8_t estop;              /* 1=急停触发（软件锁存） */
    uint32_t relay_change_ms;   /* 最近一次继电器状态变化时刻 */
} power_state_t;

/** 断电保护层配置（NVS 可调项 + 编译期常量汇聚，禁写死） */
typedef struct {
    float    refuse_arm_c;      /* 复位后拒闭温度，默认 70.0（§3.5） */
    uint32_t link_fault_ms;     /* 测温链路超时，默认 2000（§6） */
    uint32_t alarm_to_cut_ms;   /* 播报到断电上限，默认 2000（§6） */
    uint8_t  arm_requires_confirm;  /* 1=闭合需二次确认（§3.4，强制 1） */
} power_config_t;

/** 电源动作结果 */
typedef enum {
    POWER_OK = 0,
    POWER_REJECTED_LOCKED,      /* 锁定态拒绝闭合（§3.5 锁定态直接说闭合无效） */
    POWER_REJECTED_HOT,         /* 复位后高温拒闭（§3.5 ≥70 ℃） */
    POWER_REJECTED_NO_CONFIRM,  /* 高危指令缺少二次确认（§3.4） */
    POWER_REJECTED_LINK,        /* 链路不可用（ack 超时×3） */
    POWER_OK_ALREADY,           /* 幂等：已处于目标状态（播"已闭合"/"已断开"） */
} power_result_t;

/** 电源动作（对外的意图接口） */
typedef enum {
    POWER_ACT_ARM = 0,          /* 闭合继电器（被测板上电） */
    POWER_ACT_DISARM,           /* 断开继电器（回 WAIT_ARM，不锁定） */
    POWER_ACT_MOTOR_ON,         /* 负载开关通（允许移动） */
    POWER_ACT_MOTOR_OFF,        /* 负载开关断（禁止移动） */
    POWER_ACT_ALARM_CUTOFF,     /* 报警断电（锁定） */
    POWER_ACT_ESTOP,            /* 急停（立即断两者，锁定） */
    POWER_ACT_SHUTDOWN,         /* 自关机（先断两者→IO12→deep sleep） */
    POWER_ACT_RESET,            /* 复位（清锁定，用于长按/远程） */
} power_action_t;

/* ===================================================================== */
/* 硬件下发回调（由模块 06 注入：经 §11.1 链路发令给 F103）                */
/* ===================================================================== */
typedef struct {
    /* 请求 F103 切换继电器（1=闭合 0=断开）；返回 true=已收到 ack */
    bool (*relay_set)(uint8_t closed);
    /* 请求 F103 切换负载开关；返回 true=已收到 ack */
    bool (*motor_power_set)(uint8_t on);
    /* 进入 deep sleep（断 IO12 总负载后调用，§17 一期自关机语义） */
    void (*enter_deep_sleep)(void);
} power_hal_t;

/* ===================================================================== */
/* API                                                                   */
/* ===================================================================== */

/** @brief 默认配置（§3.5 / §6） */
void power_default_config(power_config_t *cfg);

/** @brief 初始化（继电器断开、电机断电、未锁定） */
void power_init(power_state_t *st, const power_config_t *cfg);

/** @brief 注入硬件下发实现（可为 NULL：纯逻辑测试时只记录意图） */
void power_set_hal(power_hal_t *hal);

/** @brief 查询最近一次下发意图（便于单测断言；不依赖真实硬件） */
uint8_t power_last_intent(power_action_t *act);

/**
 * @brief 执行电源动作（核心状态迁移，纯逻辑 + 可注入硬件）
 *
 * @param st       电源状态（S31 侧权威状态）
 * @param act      动作
 * @param confirmed 高危动作是否已二次确认（ARM/SHUTDOWN 要求 true，§3.4）
 * @param t_max    当前热像最高温（用于复位后拒闭，§3.5；无数据传 NAN/-273）
 * @param now_ms   当前毫秒
 * @return 结果码
 */
power_result_t power_apply(power_state_t *st, power_action_t act, bool confirmed,
                           float t_max, uint32_t now_ms);

/**
 * @brief 链路故障预防性断电（§3.5 / §11.2：ALARM→CUTOFF 同路径）
 * @note 断继电器（若闭合）+ 切电机 + 锁定
 */
power_result_t power_on_link_fault(power_state_t *st, uint32_t now_ms);

/**
 * @brief 急停（cmd12）：任何状态立即断继电器+电机，进入锁定
 * @note 不受锁定态限制（§3.5）
 */
power_result_t power_on_estop(power_state_t *st, uint32_t now_ms);

/**
 * @brief 复位（F103 长按 cmd11 / 远程 reset）：清锁定，回 WAIT_ARM
 * @note §11.2：CUTOFF 复位后留在当前工位进 WAIT_ARM，不重新 MOVE
 */
power_result_t power_on_reset(power_state_t *st, uint32_t now_ms);

/** @brief 复位后高温拒闭检查（§3.5：≥70 ℃ 拒绝闭合，降温后自动恢复） */
bool power_refuse_arm(power_state_t *st, const power_config_t *cfg, float t_max);

/** @brief 紧急切断顺序断言辅助：返回 true 表示断电顺序正确（先断被测板再切电机） */
bool power_cutoff_order_ok(void);

/** @brief 把电源动作映射为事件（§11.8） */
evt_id_t power_action_to_event(power_action_t act, power_result_t r);

/** @brief 取当前电源状态对应的 §11.1 状态帧 relay/motor_pwr 位 */
void power_fill_status_bits(const power_state_t *st, link_status_payload_t *status);

#ifdef __cplusplus
}
#endif

#endif /* POWER_MANAGER_H */
