/**
 * @file app_state.h
 * @brief 模块 06 · 3.6 主状态机（Application）—— 头文件
 *
 * 契约来源：《项目总起大纲》§11.2 状态机分支表 / §11.8 事件总线 / §6 / §10；提示词 06。
 *
 * 【状态（§11.1 status.state）】
 *   IDLE(0) MOVE(1) DOCK(2) RECOG(3) WAIT_ARM(4) MONITOR(5) ALARM(6) CUTOFF(7) SHUTDOWN(8)
 *
 * 【§11.2 分支表（逐条实现，共 13 条，编号 B1–B13）】
 *   B1  CUTOFF 复位后留在当前工位进 WAIT_ARM，不重新 MOVE；MOVE 仅由 IDLE/WAIT_ARM 的工位命令触发
 *   B2  MOVE 超时（默认 10 s 无到站信号）→ 停电机、回运动前状态、播"到站失败"
 *   B3  软到站基准帧比对失败 → 停电机、回运动前状态、屏显+语音"停靠偏移请核对"，不自动进 MONITOR
 *   B4  pending_confirm（recog/arm/shutdown）超时 10 s 自动清除并播"确认超时"；
 *       无 pending 时说"确认"播"无待确认项"
 *   B5  识别失败（API 超时/错误，重试 2 次）→ 有缓存用缓存；无缓存进降级模式，不阻塞保护链
 *   B6  测温链路故障 → ALARM（播"测温链路故障"）→ CUTOFF 锁定，与超温同路径
 *   B7  MONITOR 中再说"闭合继电器"→ 播"已闭合"不动作；WAIT_ARM 中说"断开继电器"→ 播"已断开"不动作
 *   B8  手动 MOVE 中新的运动命令覆盖旧命令（最新优先），"停止"清空运动
 *   B9  MOVE 期间屏蔽除"停止"/急停外的语音命令；急停按键任何状态有效（含播报期间、锁定态），
 *       执行后进 CUTOFF
 *   B10 配置软复位重启后回 IDLE；若 NVS 锁定标志置位则直接进 CUTOFF（配置复位不清锁定）
 *   B11 F103 显示卡死/链路异常时长按备用按键：F103 本地重初始化；S31 保护链不受影响；
 *       若处于锁定态同时清锁定回 WAIT_ARM
 *   B12 复位后最高温仍 ≥70 ℃：拒绝闭合，语音+屏显"器件温度过高，请等待冷却"，降温后自动恢复
 *   B13 报警瞬间存多帧伪彩热像快照（报警前 1–2 帧来自 PSRAM 环形预缓冲 + 报警后 1–2 帧）；
 *       TF 挂载失败不阻塞保护链
 *
 * 【架构（§10 / §11.8）】
 *   模块只经 event_bus 投递事件，Application 主循环统一分发；禁止模块互调。
 *   本文件为**纯逻辑状态机**：所有硬件动作通过 HAL 回调注入，因此可完整单测全分支表。
 */
#ifndef APP_STATE_H
#define APP_STATE_H

#include <stdint.h>
#include <stdbool.h>

#include "contract.h"
#include "link_proto.h"
#include "event_bus.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ===================================================================== */
/* 事件队列（§11.8：主循环统一分发；队列满只丢最旧 EVT_FRAME_RX）           */
/* ===================================================================== */
#define APP_EVT_QUEUE_DEPTH 32U

typedef struct {
    evt_item_t items[APP_EVT_QUEUE_DEPTH];
    uint32_t head;
    uint32_t tail;
    uint32_t count;
    uint32_t dropped_frame_rx;   /* 队列满时丢弃的 EVT_FRAME_RX 计数 */
    uint32_t dropped_other;      /* 理论上应为 0（其余事件不丢） */
} app_evt_queue_t;

void app_evt_queue_init(app_evt_queue_t *q);
/** @brief Schedule：入队（§11.8 规则） */
bool app_evt_schedule(app_evt_queue_t *q, const evt_item_t *evt);
/** @brief 取一个事件（主循环分发用） */
bool app_evt_pop(app_evt_queue_t *q, evt_item_t *out);

/* ===================================================================== */
/* 应用上下文                                                            */
/* ===================================================================== */
typedef struct {
    link_state_t state;
    link_state_t prev_state;     /* 运动前状态（B2/B3 回退用） */
    uint8_t      station;
    uint8_t      locked;         /* CUTOFF 锁定（NVS lock/locked） */
    uint8_t      degrade;        /* 降级模式（B5，仅区域告警） */
    uint8_t      relay_closed;
    uint8_t      motor_pwr_on;
    uint8_t      moving;
    uint32_t     move_start_ms;
    uint32_t     move_timeout_ms;      /* 默认 10000（B2） */
    uint8_t      pending;              /* pending_confirm_t（B4） */
    uint32_t     pending_start_ms;
    uint32_t     pending_timeout_ms;   /* 默认 10000（B4） */
    uint8_t      recog_retry;          /* B5：重试计数（上限 2） */
    uint8_t      state_enter_cnt;      /* 状态迁移计数器（单测断言用） */
    uint32_t     now_ms;
    link_state_t transition_log[32];   /* 最近迁移序列（调试/复盘） */
    uint8_t      transition_cnt;
} app_ctx_t;

/* ===================================================================== */
/* 硬件/业务动作 HAL（全部注入，便于全分支单测）                           */
/* ===================================================================== */
typedef struct {
    /* 继电器 / 负载开关（经 §11.1 链路发令到 F103） */
    bool (*relay_set)(uint8_t closed);
    bool (*motor_power_set)(uint8_t on);
    /* 运动命令（cmd 1–12 语义，F103 执行） */
    bool (*send_cmd)(uint8_t cmd, int16_t arg);
    /* 播报（04） */
    bool (*speak)(const char *text);
    /* 屏显（07，经链路状态帧/字符下发） */
    void (*display)(uint8_t mode, const char *line1, const char *line2);
    /* 热像预览/摄像头切换（01） */
    void (*camera_preview)(uint8_t on);
    /* 识别请求（01 上云） */
    void (*recog_request)(void);
    /* 报警快照（B13：报警前 1–2 帧 + 报警后 1–2 帧） */
    void (*snapshot_alarm)(uint8_t phase);   /* phase 0=before 1=after */
    /* NVS 锁定标志（B10 / B11） */
    bool (*nvs_set_locked)(uint8_t locked);
    bool (*nvs_get_locked)(uint8_t *locked);
    /* F103 本地重初始化（B11） */
    bool (*f103_reinit)(void);
} app_hal_t;

void app_set_hal(const app_hal_t *hal);

/** @brief 初始化（B10：重启后 IDLE；NVS 锁定置位则直接 CUTOFF） */
void app_init(app_ctx_t *ctx);

/** @brief 主循环单步：分发事件队列 + 超时检查（B2/B4） */
void app_tick(app_ctx_t *ctx, uint32_t now_ms);

/** @brief 状态迁移（统一入口，写 EVT_STATE_CHANGE） */
void app_transition(app_ctx_t *ctx, link_state_t next, uint32_t now_ms);

/* ===================================================================== */
/* 事件处理（主循环分发的具体实现，§11.8 每类事件）                         */
/* ===================================================================== */
void app_on_hotspot(app_ctx_t *ctx, const hotspot_t *hs, uint32_t now_ms);
void app_on_voice_cmd(app_ctx_t *ctx, const evt_voice_cmd_t *v, uint32_t now_ms);
void app_on_key(app_ctx_t *ctx, const evt_key_t *k, uint32_t now_ms);
void app_on_cmd_rx(app_ctx_t *ctx, const evt_cmd_rx_t *c, uint32_t now_ms);
void app_on_link_fault(app_ctx_t *ctx, const evt_link_fault_t *f, uint32_t now_ms);
void app_on_alarm(app_ctx_t *ctx, const evt_alarm_t *a, uint32_t now_ms);
void app_on_cutoff(app_ctx_t *ctx, const evt_cutoff_t *c, uint32_t now_ms);
void app_on_reset(app_ctx_t *ctx, const evt_reset_t *r, uint32_t now_ms);
void app_on_recog_result(app_ctx_t *ctx, const evt_recog_result_t *r, uint32_t now_ms);
void app_on_dock_ok(app_ctx_t *ctx, uint32_t now_ms);
void app_on_dock_fail(app_ctx_t *ctx, const evt_dock_fail_t *d, uint32_t now_ms);
void app_on_map_saved(app_ctx_t *ctx, uint32_t now_ms);
void app_on_voice_confirm_timeout(app_ctx_t *ctx, uint32_t now_ms);

/** @brief 语音"确认"（B4：只作用于当前 pending） */
void app_on_confirm(app_ctx_t *ctx, uint32_t now_ms);

/** @brief 工位命令（B1：仅 IDLE/WAIT_ARM 触发 MOVE） */
bool app_cmd_move_to_station(app_ctx_t *ctx, uint8_t station, uint32_t now_ms);

/** @brief 语音命令入口（04 的决策结果，含已确认标记） */
void app_apply_voice_command(app_ctx_t *ctx, uint8_t cmd_id, uint8_t confirmed,
                             uint32_t now_ms);

/** @brief 状态名（日志/屏显用，§11.1） */
const char *app_state_name(link_state_t s);

/** @brief 状态机自检：当前状态是否合法 */
bool app_state_valid(const app_ctx_t *ctx);

#ifdef __cplusplus
}
#endif

#endif /* APP_STATE_H */
