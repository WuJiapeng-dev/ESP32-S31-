/**
 * @file app_state.c
 * @brief 模块 06 · 3.6 主状态机实现（§11.2 全分支表 + §11.8 事件分发）
 *
 * 契约：app_state.h / 00-shared（§11.1 状态码 / §11.2 分支表 / §11.8 事件总线）
 *
 * 【引脚落值（§17）】本模块为纯逻辑，不直接操作任何 GPIO；
 *   执行端动作（继电器 PB5 / 负载开关 PB6 / TB6612）全部经 §11.1 链路下发 F103。
 *
 * 【关键契约（段首回锚）】
 *   9 个状态：IDLE/MOVE/DOCK/RECOG/WAIT_ARM/MONITOR/ALARM/CUTOFF/SHUTDOWN
 *   MOVE 超时 10 s；pending_confirm 超时 10 s；识别重试 2 次
 *   测温链路故障 → ALARM → CUTOFF（与超温同路径）
 *   急停任何状态有效（含播报期、锁定态）→ CUTOFF
 *   报警：先播报（含位号），断电由 05 负责；报警瞬间存快照（前 1–2 帧 + 后 1–2 帧）
 *
 * 【纯 C，无平台依赖（动作经 app_hal_t 注入），可完整单测 §11.2 全分支表】
 */
#include "app_state.h"

#include <string.h>
#include <stdio.h>

/* 屏显模式（与 F103 侧 display_mode_t 数值一致，§3.7 屏显文字策略）。
 * S31 通过链路把模式+文字下发给 F103；此处只定义编号，不依赖 F103 头文件。 */
#ifndef DISP_MODE_IDLE
#define DISP_MODE_IDLE      0
#define DISP_MODE_MONITOR   1
#define DISP_MODE_ALARM     2
#define DISP_MODE_CUTOFF    3
#define DISP_MODE_DEGRADED  4
#define DISP_MODE_RECOG     5
#endif

/* ===================================================================== */
/* 静态状态                                                              */
/* ===================================================================== */
static app_hal_t g_hal;
static uint8_t g_hal_set = 0;
static char g_speak_buf[96];

void app_set_hal(const app_hal_t *hal)
{
    if (hal) {
        g_hal = *hal;
        g_hal_set = 1U;
    } else {
        memset(&g_hal, 0, sizeof(g_hal));
        g_hal_set = 0U;
    }
}

/* 动作封装（无 HAL 时视为成功，纯逻辑测试） */
static bool do_relay(uint8_t closed)
{
    if (g_hal_set && g_hal.relay_set) {
        return g_hal.relay_set(closed);
    }
    return true;
}

static bool do_motor_power(uint8_t on)
{
    if (g_hal_set && g_hal.motor_power_set) {
        return g_hal.motor_power_set(on);
    }
    return true;
}

static bool do_send_cmd(uint8_t cmd, int16_t arg)
{
    if (g_hal_set && g_hal.send_cmd) {
        return g_hal.send_cmd(cmd, arg);
    }
    return true;
}

static void do_speak(const char *text)
{
    if (g_hal_set && g_hal.speak && text) {
        (void)g_hal.speak(text);
    }
}

static void do_display(uint8_t mode, const char *l1, const char *l2)
{
    if (g_hal_set && g_hal.display) {
        g_hal.display(mode, l1, l2);
    }
}

static void do_camera_preview(uint8_t on)
{
    if (g_hal_set && g_hal.camera_preview) {
        g_hal.camera_preview(on);
    }
}

static void do_recog_request(void)
{
    if (g_hal_set && g_hal.recog_request) {
        g_hal.recog_request();
    }
}

static void do_snapshot(uint8_t phase)
{
    if (g_hal_set && g_hal.snapshot_alarm) {
        g_hal.snapshot_alarm(phase);   /* B13：TF 挂载失败不阻塞保护链（HAL 内部吞异常） */
    }
}

static void do_set_locked_nvs(uint8_t locked)
{
    if (g_hal_set && g_hal.nvs_set_locked) {
        (void)g_hal.nvs_set_locked(locked);
    }
}

static uint8_t do_get_locked_nvs(void)
{
    uint8_t v = 0;
    if (g_hal_set && g_hal.nvs_get_locked && g_hal.nvs_get_locked(&v)) {
        return v;
    }
    return 0;
}

static void do_f103_reinit(void)
{
    if (g_hal_set && g_hal.f103_reinit) {
        (void)g_hal.f103_reinit();
    }
}

/* 固定句（与 04 的 audio_fixed_phrase 一致，此处按契约文本直出） */
#define TXT_DOCK_FAIL        "\xe5\x88\xb0\xe7\xab\x99\xe5\xa4\xb1\xe8\xb4\xa5"                     /* 到站失败 */
#define TXT_DOCK_OFFSET      "\xe5\x81\x9c\xe9\x9d\xa0\xe5\x81\x8f\xe7\xa7\xbb\xe8\xaf\xb7\xe6\xa0\xb8\xe5\xaf\xb9" /* 停靠偏移请核对 */
#define TXT_RELAY_CLOSED     "\xe7\xbb\xa7\xe7\x94\xb5\xe5\x99\xa8\xe5\xb7\xb2\xe9\x97\xad\xe5\x90\x88"           /* 继电器已闭合 */
#define TXT_ALREADY_CLOSED   "\xe5\xb7\xb2\xe9\x97\xad\xe5\x90\x88"                                  /* 已闭合 */
#define TXT_ALREADY_OPEN     "\xe5\xb7\xb2\xe6\x96\xad\xe5\xbc\x80"                                  /* 已断开 */
#define TXT_PLEASE_RESET     "\xe8\xaf\xb7\xe5\x85\x88\xe5\xa4\x8d\xe4\xbd\x8d"                      /* 请先复位 */
#define TXT_LINK_FAULT       "\xe6\xb5\x8b\xe6\xb8\xa9\xe9\x93\xbe\xe8\xb7\xaf\xe6\x95\x85\xe9\x9a\x9c"           /* 测温链路故障 */
#define TXT_TOO_HOT          "\xe5\x99\xa8\xe4\xbb\xb6\xe6\xb8\xa9\xe5\xba\xa6\xe8\xbf\x87\xe9\xab\x98\xe8\xaf\xb7\xe7\xad\x89\xe5\xbe\x85\xe5\x86\xb7\xe5\x8d\xb4" /* 器件温度过高请等待冷却 */
#define TXT_RECOG_OK         "\xe8\xaf\x86\xe5\x88\xab\xe6\x88\x90\xe5\x8a\x9f"                      /* 识别成功 */
#define TXT_MAP_SAVED        "\xe5\x85\x83\xe4\xbb\xb6\xe5\x9c\xb0\xe5\x9b\xbe\xe5\xb7\xb2\xe4\xbf\x9d\xe5\xad\x98" /* 元件地图已保存 */
#define TXT_AREA_ONLY        "\xe4\xbb\x85\xe5\x8c\xba\xe5\x9f\x9f\xe5\x91\x8a\xe8\xad\xa6\xe6\x97\xa0\xe6\xb3\x95\xe5\xae\x9a\xe4\xbd\x8d\xe5\x85\x83\xe5\x99\xa8\xe4\xbb\xb6" /* 仅区域告警无法定位元器件 */
#define TXT_RECEIVED         "\xe6\x94\xb6\xe5\x88\xb0\xef\xbc\x8c\xe6\x89\xa7\xe8\xa1\x8c"        /* 收到，执行 */

/* ===================================================================== */
/* 事件队列（§11.8）                                                      */
/* ===================================================================== */
void app_evt_queue_init(app_evt_queue_t *q)
{
    if (!q) {
        return;
    }
    memset(q, 0, sizeof(*q));
}

bool app_evt_schedule(app_evt_queue_t *q, const evt_item_t *evt)
{
    if (!q || !evt) {
        return false;
    }
    if (q->count >= APP_EVT_QUEUE_DEPTH) {
        /*
         * ============================================================
         * §11.8 队列满时的丢弃语义（P0-4 修复 2026-12-08）
         * ============================================================
         * 【原实现的问题】注释写"丢最旧 EVT_FRAME_RX，其余事件不丢"，
         *   但代码里找到 EVT_FRAME_RX 后只做了 `(void)idx;`（什么都不做），
         *   随后走通用的环形覆盖 —— 真正被覆盖的是**队头最旧事件**，
         *   它可能是 EVT_KEY / EVT_CUTOFF / EVT_LINK_FAULT。
         *   而且计数还错记到 dropped_frame_rx 里。
         *
         *   在保护系统里丢 EVT_CUTOFF/EVT_LINK_FAULT 是不可接受的：
         *   那等于把一次真实断电请求吞掉。
         *
         * 【现在的语义】严格做到注释所述：
         *   1) 新事件本身是 EVT_FRAME_RX  → 直接丢新帧（队列里保留更早的帧）
         *   2) 队列里有 EVT_FRAME_RX      → 移除**最旧的**那个帧事件，腾位给新事件
         *   3) 队列里全是关键事件          → 丢新事件，计入 dropped_other
         *   计数如实反映：帧事件丢多少记 dropped_frame_rx，关键事件丢多少记 dropped_other。
         * ============================================================
         */
        if (evt->id == EVT_FRAME_RX) {
            ++q->dropped_frame_rx;
            return false;   /* 新帧直接丢，让队列里更早的帧还能被消费 */
        }

        /* 从队头（最旧）开始找第一个 EVT_FRAME_RX */
        uint32_t oldest_frame = APP_EVT_QUEUE_DEPTH;
        for (uint32_t i = 0; i < q->count; ++i) {
            const uint32_t idx = (q->head + i) % APP_EVT_QUEUE_DEPTH;
            if (q->items[idx].id == EVT_FRAME_RX) {
                oldest_frame = i;
                break;
            }
        }
        if (oldest_frame == APP_EVT_QUEUE_DEPTH) {
            /* 队列里没有帧事件：全是关键事件，宁可丢新事件也不丢关键事件 */
            ++q->dropped_other;
            return false;
        }

        /* 移除该帧事件：把其后的元素逐个前移一位（深度仅 32，代价可忽略） */
        for (uint32_t i = oldest_frame; i + 1U < q->count; ++i) {
            const uint32_t dst = (q->head + i) % APP_EVT_QUEUE_DEPTH;
            const uint32_t src = (q->head + i + 1U) % APP_EVT_QUEUE_DEPTH;
            q->items[dst] = q->items[src];
        }
        q->tail = (q->tail + APP_EVT_QUEUE_DEPTH - 1U) % APP_EVT_QUEUE_DEPTH;
        --q->count;
        ++q->dropped_frame_rx;
        /* 落到下面正常入队 */
    }

    q->items[q->tail] = *evt;
    q->tail = (q->tail + 1U) % APP_EVT_QUEUE_DEPTH;
    if (q->count < APP_EVT_QUEUE_DEPTH) {
        ++q->count;
    } else {
        /* 理论上到不了这里（上面已腾位）；保底仍按丢最旧处理并如实计数 */
        q->head = (q->head + 1U) % APP_EVT_QUEUE_DEPTH;
        ++q->dropped_other;
    }
    return true;
}

bool app_evt_pop(app_evt_queue_t *q, evt_item_t *out)
{
    if (!q || !out || q->count == 0U) {
        return false;
    }
    *out = q->items[q->head];
    q->head = (q->head + 1U) % APP_EVT_QUEUE_DEPTH;
    --q->count;
    return true;
}

/* ===================================================================== */
/* 状态名与迁移                                                          */
/* ===================================================================== */
const char *app_state_name(link_state_t s)
{
    switch (s) {
    case LINK_STATE_IDLE:     return "IDLE";
    case LINK_STATE_MOVE:     return "MOVE";
    case LINK_STATE_DOCK:     return "DOCK";
    case LINK_STATE_RECOG:    return "RECOG";
    case LINK_STATE_WAIT_ARM: return "WAIT_ARM";
    case LINK_STATE_MONITOR:  return "MONITOR";
    case LINK_STATE_ALARM:    return "ALARM";
    case LINK_STATE_CUTOFF:   return "CUTOFF";
    case LINK_STATE_SHUTDOWN: return "SHUTDOWN";
    default:                  return "?";
    }
}

void app_transition(app_ctx_t *ctx, link_state_t next, uint32_t now_ms)
{
    if (!ctx) {
        return;
    }
    if (ctx->state == next) {
        return;
    }
    ctx->prev_state = ctx->state;
    ctx->state = next;
    ctx->state_enter_cnt++;
    ctx->now_ms = now_ms;
    if (ctx->transition_cnt < 32U) {
        ctx->transition_log[ctx->transition_cnt++] = next;
    }
    if (next == LINK_STATE_MOVE) {
        ctx->moving = 1U;
        ctx->move_start_ms = now_ms;
    } else {
        ctx->moving = 0U;
    }
}

void app_init(app_ctx_t *ctx)
{
    if (!ctx) {
        return;
    }
    memset(ctx, 0, sizeof(*ctx));
    ctx->state = LINK_STATE_IDLE;
    ctx->prev_state = LINK_STATE_IDLE;
    ctx->station = 0U;
    ctx->move_timeout_ms = MOVE_TIMEOUT_MS;                    /* 10000（B2） */
    ctx->pending_timeout_ms = PENDING_CONFIRM_TIMEOUT_MS;      /* 10000（B4） */
    ctx->pending = PENDING_NONE;

    /* B10：重启后回 IDLE；若 NVS 锁定标志置位则直接进 CUTOFF（配置复位不清锁定） */
    if (do_get_locked_nvs() != 0U) {
        ctx->locked = 1U;
        ctx->state = LINK_STATE_CUTOFF;
        ctx->relay_closed = 0U;
        ctx->motor_pwr_on = 0U;
        (void)do_relay(0U);
        (void)do_motor_power(0U);
        do_display(DISP_MODE_CUTOFF, "LOCKED AFTER REBOOT", TXT_PLEASE_RESET);
    } else {
        /* 上电默认：继电器断开、电机断电（§3.5 常开） */
        (void)do_relay(0U);
        (void)do_motor_power(0U);
        do_display(DISP_MODE_IDLE, "IDLE", "");
    }
}

bool app_state_valid(const app_ctx_t *ctx)
{
    if (!ctx) {
        return false;
    }
    if ((unsigned)ctx->state > LINK_STATE_MAX) {
        return false;
    }
    if ((unsigned)ctx->pending > PENDING_SHUTDOWN) {
        return false;
    }
    return true;
}

/* ===================================================================== */
/* B1：工位命令（MOVE 仅由 IDLE/WAIT_ARM 触发）                           */
/* ===================================================================== */
bool app_cmd_move_to_station(app_ctx_t *ctx, uint8_t station, uint32_t now_ms)
{
    if (!ctx) {
        return false;
    }
    /* B1：MOVE 仅由 IDLE/WAIT_ARM 的工位命令触发 */
    if (ctx->state != LINK_STATE_IDLE && ctx->state != LINK_STATE_WAIT_ARM) {
        return false;
    }
    /* 锁定态不可移动（须先复位） */
    if (ctx->locked) {
        return false;
    }
    ctx->station = station;
    ctx->prev_state = ctx->state;
    app_transition(ctx, LINK_STATE_MOVE, now_ms);
    do_display(DISP_MODE_IDLE, "MOVE", "");
    (void)do_send_cmd(LINK_CMD_MOVE, (int16_t)station);
    return true;
}

/* ===================================================================== */
/* §11.2 B2/B3：到站成功 / 失败                                          */
/* ===================================================================== */
void app_on_dock_ok(app_ctx_t *ctx, uint32_t now_ms)
{
    if (!ctx) {
        return;
    }
    /* 只有 MOVE/DOCK 中才接受到站 */
    if (ctx->state != LINK_STATE_MOVE && ctx->state != LINK_STATE_DOCK) {
        return;
    }
    app_transition(ctx, LINK_STATE_DOCK, now_ms);
    (void)do_send_cmd(LINK_CMD_DOCK, 0);
    /* 到站成功 → WAIT_ARM（不自动 MONITOR，须语音闭合继电器） */
    app_transition(ctx, LINK_STATE_WAIT_ARM, now_ms);
    do_display(DISP_MODE_IDLE, "DOCKED", "");
}

void app_on_dock_fail(app_ctx_t *ctx, const evt_dock_fail_t *d, uint32_t now_ms)
{
    link_state_t back;

    if (!ctx) {
        return;
    }
    if (ctx->state != LINK_STATE_MOVE && ctx->state != LINK_STATE_DOCK) {
        return;
    }
    /* B2/B3：停电机、回运动前状态 */
    (void)do_send_cmd(LINK_CMD_STOP, 0);
    back = ctx->prev_state;
    if (back == LINK_STATE_MOVE || back == LINK_STATE_DOCK) {
        back = LINK_STATE_IDLE;
    }
    app_transition(ctx, back, now_ms);

    if (d && d->reason == DOCK_FAIL_BASEFRAME_MISMATCH) {
        /* B3：软到站基准帧比对失败 → 屏显+语音"停靠偏移请核对"，不自动进 MONITOR */
        do_speak(TXT_DOCK_OFFSET);
        do_display(DISP_MODE_IDLE, "DOCK OFFSET", TXT_DOCK_OFFSET);
    } else {
        /* B2：MOVE 超时 → 播"到站失败" */
        do_speak(TXT_DOCK_FAIL);
        do_display(DISP_MODE_IDLE, "DOCK FAILED", TXT_DOCK_FAIL);
    }
}

/* ===================================================================== */
/* §11.2 B6：测温链路故障 → ALARM → CUTOFF                               */
/* ===================================================================== */
void app_on_link_fault(app_ctx_t *ctx, const evt_link_fault_t *f, uint32_t now_ms)
{
    (void)f;
    if (!ctx) {
        return;
    }
    /* 已锁定/已关机：不重复报警 */
    if (ctx->state == LINK_STATE_CUTOFF || ctx->state == LINK_STATE_SHUTDOWN) {
        return;
    }
    /* B13：报警瞬间存快照（前 1–2 帧） */
    do_snapshot(0U);
    do_snapshot(0U);

    /* B6：先 ALARM 并播报，再 CUTOFF（与超温同路径） */
    app_transition(ctx, LINK_STATE_ALARM, now_ms);
    do_speak(TXT_LINK_FAULT);
    do_display(DISP_MODE_ALARM, TXT_LINK_FAULT, "");

    /* → CUTOFF 锁定 */
    ctx->locked = 1U;
    do_set_locked_nvs(1U);
    ctx->relay_closed = 0U;
    ctx->motor_pwr_on = 0U;
    (void)do_relay(0U);      /* 先断被测板 */
    (void)do_motor_power(0U);/* 再切电机（顺序同 05） */
    app_transition(ctx, LINK_STATE_CUTOFF, now_ms);
    do_snapshot(1U);
    do_snapshot(1U);
    do_display(DISP_MODE_CUTOFF, TXT_LINK_FAULT, TXT_PLEASE_RESET);
}

/* ===================================================================== */
/* 超温报警（03 的判定结果经 EVT_ALARM 进入）                              */
/* ===================================================================== */
void app_on_alarm(app_ctx_t *ctx, const evt_alarm_t *a, uint32_t now_ms)
{
    if (!ctx || !a) {
        return;
    }
    if (ctx->state == LINK_STATE_CUTOFF || ctx->state == LINK_STATE_SHUTDOWN) {
        return;
    }
    /* B13：报警瞬间快照（报警前 1–2 帧） */
    do_snapshot(0U);
    do_snapshot(0U);

    app_transition(ctx, LINK_STATE_ALARM, now_ms);

    /* 先播报异常位置（含位号），随后断电（05 负责状态迁移） */
    if (a->matched) {
        snprintf(g_speak_buf, sizeof(g_speak_buf), "%s%s%s",
                 a->ref, a->name[0] ? a->name : "",
                 "\xe5\xbc\x82\xe5\xb8\xb8\xe5\x8f\x91\xe7\x83\xad\xe5\x8d\xb3\xe5\xb0\x86\xe6\x96\xad\xe7\x94\xb5");
    } else {
        snprintf(g_speak_buf, sizeof(g_speak_buf), "%s", TXT_AREA_ONLY);
    }
    do_speak(g_speak_buf);
    do_display(DISP_MODE_ALARM, a->ref[0] ? a->ref : TXT_AREA_ONLY, "");
}

void app_on_cutoff(app_ctx_t *ctx, const evt_cutoff_t *c, uint32_t now_ms)
{
    (void)c;
    if (!ctx) {
        return;
    }
    /*
     * 幂等保护（集成实测发现）：热像持续 ≥90 ℃ 时判定每帧返回 CUT，
     * 若不加此判断，会每 ~66 ms 重复"断电+写 NVS+存快照"，形成报警风暴。
     * 已在 CUTOFF 且已锁定 → 只保证执行端处于安全态，不重复动作。
     * 注意：仍要重申 relay/motor 断电，防止外部误置（防御性），但不做 NVS 写与快照。
     */
    if (ctx->state == LINK_STATE_CUTOFF && ctx->locked != 0U) {
        if (ctx->relay_closed != 0U) {
            ctx->relay_closed = 0U;
            (void)do_relay(0U);
        }
        if (ctx->motor_pwr_on != 0U) {
            ctx->motor_pwr_on = 0U;
            (void)do_motor_power(0U);
        }
        return;
    }
    ctx->locked = 1U;
    do_set_locked_nvs(1U);
    ctx->relay_closed = 0U;
    ctx->motor_pwr_on = 0U;
    (void)do_relay(0U);
    (void)do_motor_power(0U);
    app_transition(ctx, LINK_STATE_CUTOFF, now_ms);
    do_snapshot(1U);   /* B13：报警后 1–2 帧 */
    do_snapshot(1U);
    do_display(DISP_MODE_CUTOFF, TXT_PLEASE_RESET, "");
}

/* ===================================================================== */
/* §11.2 B1/B12：复位                                                   */
/* ===================================================================== */
void app_on_reset(app_ctx_t *ctx, const evt_reset_t *r, uint32_t now_ms)
{
    (void)r;
    if (!ctx) {
        return;
    }
    /* B1：CUTOFF 复位后留在当前工位进 WAIT_ARM，不重新 MOVE */
    ctx->locked = 0U;
    do_set_locked_nvs(0U);
    ctx->relay_closed = 0U;
    ctx->motor_pwr_on = 0U;
    (void)do_relay(0U);
    (void)do_motor_power(0U);
    app_transition(ctx, LINK_STATE_WAIT_ARM, now_ms);
    do_display(DISP_MODE_IDLE, "RESET -> WAIT_ARM", "");
}

/* ===================================================================== */
/* §11.2 B4/B7：语音命令                                                */
/* ===================================================================== */
void app_on_confirm(app_ctx_t *ctx, uint32_t now_ms)
{
    if (!ctx) {
        return;
    }
    /* B4：无 pending 时说"确认"播"无待确认项" */
    if (ctx->pending == PENDING_NONE) {
        do_speak("\xe6\x97\xa0\xe5\xbe\x85\xe7\xa1\xae\xe8\xae\xa4\xe9\xa1\xb9");
        return;
    }
    /* 按 pending 类型执行 */
    {
        uint8_t p = ctx->pending;
        ctx->pending = PENDING_NONE;
        ctx->pending_start_ms = 0U;

        if (p == PENDING_ARM) {
            /* B12：≥70 ℃ 拒闭（由 app_on_hotspot 更新的 degrade 之外的实时判定走 05）
             * 这里只做"确认后执行闭合"；高温拒绝由 power_apply 返回 REJECTED_HOT 时
             * 由调用方播报 TXT_TOO_HOT（见 app_apply_voice_command） */
            if (ctx->state == LINK_STATE_WAIT_ARM) {
                (void)do_relay(1U);
                ctx->relay_closed = 1U;
                app_transition(ctx, LINK_STATE_MONITOR, now_ms);
                do_speak(TXT_RELAY_CLOSED);
                do_display(DISP_MODE_MONITOR, "MONITOR", "");
            } else {
                do_speak(TXT_PLEASE_RESET);
            }
        } else if (p == PENDING_SHUTDOWN) {
            ctx->relay_closed = 0U;
            ctx->motor_pwr_on = 0U;
            (void)do_relay(0U);
            (void)do_motor_power(0U);
            app_transition(ctx, LINK_STATE_SHUTDOWN, now_ms);
            do_display(DISP_MODE_IDLE, "SHUTDOWN", "");
        } else if (p == PENDING_RECOG) {
            app_transition(ctx, LINK_STATE_RECOG, now_ms);
            do_recog_request();
        }
    }
}

void app_apply_voice_command(app_ctx_t *ctx, uint8_t cmd_id, uint8_t confirmed,
                             uint32_t now_ms)
{
    if (!ctx) {
        return;
    }
    switch (cmd_id) {
    case VOICE_CMD_CONFIRM:
        /* 只有 confirmed=1 时才是"用户说了确认"（04 已校验 pending） */
        if (confirmed) {
            app_on_confirm(ctx, now_ms);
        }
        break;

    case VOICE_CMD_CLOSE_RELAY:
        /* B7：MONITOR 中再说闭合 → 播"已闭合"不动作 */
        if (ctx->state == LINK_STATE_MONITOR && ctx->relay_closed) {
            do_speak(TXT_ALREADY_CLOSED);
            return;
        }
        /* B9：锁定态拒绝（04 已播"请先复位"） */
        if (ctx->locked) {
            do_speak(TXT_PLEASE_RESET);
            return;
        }
        /* B4：进入二次确认 */
        ctx->pending = PENDING_ARM;
        ctx->pending_start_ms = now_ms ? now_ms : 1U;
        break;

    case VOICE_CMD_OPEN_RELAY:
        /* B7：WAIT_ARM 中说断开 → 播"已断开"不动作 */
        if (!ctx->relay_closed) {
            do_speak(TXT_ALREADY_OPEN);
            return;
        }
        (void)do_relay(0U);
        ctx->relay_closed = 0U;
        if (ctx->state == LINK_STATE_MONITOR) {
            app_transition(ctx, LINK_STATE_WAIT_ARM, now_ms);
            do_display(DISP_MODE_IDLE, "WAIT_ARM", "");
        }
        break;

    case VOICE_CMD_MOTOR_OFF:
        (void)do_motor_power(0U);
        ctx->motor_pwr_on = 0U;
        break;

    case VOICE_CMD_MOTOR_ON:
        (void)do_motor_power(1U);
        ctx->motor_pwr_on = 1U;
        break;

    case VOICE_CMD_SHUTDOWN:
        /* B4：高危 → 二次确认 */
        ctx->pending = PENDING_SHUTDOWN;
        ctx->pending_start_ms = now_ms ? now_ms : 1U;
        break;

    case VOICE_CMD_STOP:
        /* B9：停止最高优先级，任何状态有效 */
        (void)do_send_cmd(LINK_CMD_STOP, 0);
        ctx->moving = 0U;
        if (ctx->state == LINK_STATE_MOVE) {
            app_transition(ctx, LINK_STATE_IDLE, now_ms);
        }
        break;

    case VOICE_CMD_FORWARD:
    case VOICE_CMD_BACKWARD:
    case VOICE_CMD_TURN_LEFT:
    case VOICE_CMD_TURN_RIGHT:
        /* B9：MOVE 期间屏蔽除"停止"/急停外的语音命令（由 04 门控 + 此处双保险） */
        if (ctx->state == LINK_STATE_MOVE) {
            return;
        }
        /* §3.4：运动命令仅继电器断开时有效 */
        if (ctx->relay_closed) {
            return;
        }
        /* B8：手动 MOVE 中新的运动命令覆盖旧命令（最新优先） */
        switch (cmd_id) {
        case VOICE_CMD_FORWARD:    (void)do_send_cmd(LINK_CMD_FORWARD, 0); break;
        case VOICE_CMD_BACKWARD:   (void)do_send_cmd(LINK_CMD_BACKWARD, 0); break;
        case VOICE_CMD_TURN_LEFT:  (void)do_send_cmd(LINK_CMD_TURN_LEFT, 0); break;
        case VOICE_CMD_TURN_RIGHT: (void)do_send_cmd(LINK_CMD_TURN_RIGHT, 0); break;
        default: break;
        }
        /* 手动运动不改变主状态（仍是 IDLE/WAIT_ARM），由 F103 执行 */
        break;

    case VOICE_CMD_REIDENTIFY:
        /* B5：触发识别（重试计数在结果处理时清零） */
        ctx->recog_retry = 0U;
        app_transition(ctx, LINK_STATE_RECOG, now_ms);
        do_camera_preview(1U);
        do_recog_request();
        break;

    case VOICE_CMD_SAVE_MAP:
        /* 保存地图由 01 完成，成功后投 EVT_MAP_SAVED */
        break;

    default:
        break;
    }
}

void app_on_voice_cmd(app_ctx_t *ctx, const evt_voice_cmd_t *v, uint32_t now_ms)
{
    if (!ctx || !v) {
        return;
    }
    app_apply_voice_command(ctx, v->cmdword_id, 0U, now_ms);
}

/* ===================================================================== */
/* §11.2 B9/B11：按键（含急停、长按自恢复）                               */
/* ===================================================================== */
void app_on_key(app_ctx_t *ctx, const evt_key_t *k, uint32_t now_ms)
{
    if (!ctx || !k) {
        return;
    }
    switch (k->type) {
    case KEY_EVT_ESTOP:
        /* B9：急停按键任何状态有效（含播报期间、锁定态）→ CUTOFF */
        ctx->locked = 1U;
        do_set_locked_nvs(1U);
        ctx->relay_closed = 0U;
        ctx->motor_pwr_on = 0U;
        (void)do_relay(0U);
        (void)do_motor_power(0U);
        (void)do_send_cmd(LINK_CMD_ESTOP, 0);
        app_transition(ctx, LINK_STATE_CUTOFF, now_ms);
        do_display(DISP_MODE_CUTOFF, "ESTOP", TXT_PLEASE_RESET);
        break;

    case KEY_EVT_LONG:
        /* B11：长按 → F103 本地重初始化；若锁定态同时清锁定回 WAIT_ARM */
        do_f103_reinit();
        if (ctx->locked) {
            ctx->locked = 0U;
            do_set_locked_nvs(0U);
            app_transition(ctx, LINK_STATE_WAIT_ARM, now_ms);
            do_display(DISP_MODE_IDLE, "RESET -> WAIT_ARM", "");
        }
        break;

    case KEY_EVT_SHORT:
        /* 短按 = 继电器切换请求（锁定态拒绝） */
        if (ctx->locked) {
            do_speak(TXT_PLEASE_RESET);
            break;
        }
        if (ctx->relay_closed) {
            (void)do_relay(0U);
            ctx->relay_closed = 0U;
            if (ctx->state == LINK_STATE_MONITOR) {
                app_transition(ctx, LINK_STATE_WAIT_ARM, now_ms);
            }
        } else if (ctx->state == LINK_STATE_WAIT_ARM) {
            /* 按键短按也可闭合（§3.7 备用键切换继电器），但仍走二次确认更安全：
             * 一期按 §11.2 走待确认流程 */
            ctx->pending = PENDING_ARM;
            ctx->pending_start_ms = now_ms ? now_ms : 1U;
        }
        break;

    default:
        break;
    }
}

void app_on_cmd_rx(app_ctx_t *ctx, const evt_cmd_rx_t *c, uint32_t now_ms)
{
    if (!ctx || !c) {
        return;
    }
    switch (c->cmd) {
    case LINK_CMD_MOVE:
        (void)app_cmd_move_to_station(ctx, (uint8_t)c->arg, now_ms);
        break;
    case LINK_CMD_DOCK:
        app_on_dock_ok(ctx, now_ms);
        break;
    case LINK_CMD_KEY_SHORT:
        {
            evt_key_t k;
            memset(&k, 0, sizeof(k));
            k.type = KEY_EVT_SHORT;
            k.source = 0U;
            k.ts_ms = now_ms;
            app_on_key(ctx, &k, now_ms);
        }
        break;
    case LINK_CMD_KEY_LONG:
        {
            evt_key_t k;
            memset(&k, 0, sizeof(k));
            k.type = KEY_EVT_LONG;
            k.source = 0U;
            k.ts_ms = now_ms;
            app_on_key(ctx, &k, now_ms);
        }
        break;
    case LINK_CMD_ESTOP:
        {
            evt_key_t k;
            memset(&k, 0, sizeof(k));
            k.type = KEY_EVT_ESTOP;
            k.source = 1U;
            k.ts_ms = now_ms;
            app_on_key(ctx, &k, now_ms);
        }
        break;
    default:
        /* 其余运动命令由 F103 直接执行，S31 不需要状态迁移 */
        break;
    }
}

/* ===================================================================== */
/* §11.2 B5：识别结果                                                    */
/* ===================================================================== */
void app_on_recog_result(app_ctx_t *ctx, const evt_recog_result_t *r, uint32_t now_ms)
{
    if (!ctx) {
        return;
    }
    if (ctx->state != LINK_STATE_RECOG) {
        return;
    }
    if (r && r->degraded) {
        /* B5：无缓存且断网 → 降级模式，不阻塞保护链 */
        ctx->degrade = 1U;
        do_speak(TXT_AREA_ONLY);
        do_display(DISP_MODE_DEGRADED, "DEGRADED", TXT_AREA_ONLY);
        app_transition(ctx, LINK_STATE_IDLE, now_ms);
    } else if (r && r->item_count > 0U) {
        /* 识别结果叠加供核对，等待"确认"（B4 pending=recog） */
        ctx->pending = PENDING_RECOG;
        ctx->pending_start_ms = now_ms ? now_ms : 1U;
        ctx->degrade = 0U;
        do_display(DISP_MODE_RECOG, "RECOG OK, SAY CONFIRM", "");
        /* 仍在 RECOG 状态等待确认（不立刻切回热像） */
    } else {
        /* B5：失败 → 重试 2 次 */
        if (ctx->recog_retry < 2U) {
            ctx->recog_retry++;
            do_recog_request();
        } else {
            ctx->degrade = 1U;
            do_speak(TXT_AREA_ONLY);
            do_display(DISP_MODE_DEGRADED, "DEGRADED", TXT_AREA_ONLY);
            app_transition(ctx, LINK_STATE_IDLE, now_ms);
        }
    }
}

void app_on_map_saved(app_ctx_t *ctx, uint32_t now_ms)
{
    (void)now_ms;
    if (!ctx) {
        return;
    }
    do_speak(TXT_MAP_SAVED);
}

/* ===================================================================== */
/* §11.2 B4：pending 超时                                                */
/* ===================================================================== */
void app_on_voice_confirm_timeout(app_ctx_t *ctx, uint32_t now_ms)
{
    char tts[48];
    (void)ctx;
    (void)now_ms;
    snprintf(tts, sizeof(tts), "%s", "\xe7\xa1\xae\xe8\xae\xa4\xe8\xb6\x85\xe6\x97\xb6"); /* 确认超时 */
    do_speak(tts);
}

/* ===================================================================== */
/* 热点事件（保持 MONITOR 内温度/最高温更新；判定由 03 完成）              */
/* ===================================================================== */
void app_on_hotspot(app_ctx_t *ctx, const hotspot_t *hs, uint32_t now_ms)
{
    (void)now_ms;
    if (!ctx || !hs) {
        return;
    }
    /* 只在 MONITOR 中刷新屏显温度（§3.7 MONITOR 界面干净：仅最高温+状态） */
    if (ctx->state == LINK_STATE_MONITOR) {
        char buf[32];
        int t10 = (int)(hs->t_max * 10.0f);
        if (t10 < 0) {
            t10 = 0;
        }
        snprintf(buf, sizeof(buf), "T=%d.%dC", t10 / 10, t10 % 10);
        do_display(DISP_MODE_MONITOR, buf, "");
    }
    /* B12：降温后自动恢复接受闭合 —— 由 05 的 power_apply 在闭合时重新判定 t_max，
     * 无需在此清除状态（避免状态耦合）。 */
}

/* ===================================================================== */
/* 主循环单步（超时检查 B2/B4）                                          */
/* ===================================================================== */
void app_tick(app_ctx_t *ctx, uint32_t now_ms)
{
    if (!ctx) {
        return;
    }
    ctx->now_ms = now_ms;

    /* B2：MOVE 超时（默认 10 s 无到站信号）→ 停电机、回运动前状态、播"到站失败" */
    if (ctx->state == LINK_STATE_MOVE && ctx->moving &&
        (uint32_t)(now_ms - ctx->move_start_ms) >= ctx->move_timeout_ms) {
        evt_dock_fail_t d;
        d.reason = DOCK_FAIL_TIMEOUT;
        app_on_dock_fail(ctx, &d, now_ms);
        return;
    }

    /* B4：pending_confirm 超时 10 s → 清除 + 播"确认超时" */
    if (ctx->pending != PENDING_NONE) {
        if ((uint32_t)(now_ms - ctx->pending_start_ms) >= ctx->pending_timeout_ms) {
            ctx->pending = PENDING_NONE;
            ctx->pending_start_ms = 0U;
            app_on_voice_confirm_timeout(ctx, now_ms);
        }
    }
}
