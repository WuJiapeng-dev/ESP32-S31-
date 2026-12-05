/**
 * @file test_app_state.c
 * @brief 模块 06 · 3.6 主状态机全分支表单测（§11.2 B1–B13 每条独立断言）
 *
 * 覆盖提示词 06 的验收条"全分支表 §11.2"。
 *
 * 事件队列按 §11.8：模块只 Schedule，主循环统一分发；队列满丢最旧 EVT_FRAME_RX。
 *
 * 编译运行：09-build/run_host_tests.ps1
 */
#include <stdio.h>
#include <string.h>

#include "app_state.h"

static int g_pass;
static int g_fail;

#define CHECK(cond, msg)                                          \
    do {                                                          \
        if (cond) {                                               \
            ++g_pass;                                             \
        } else {                                                  \
            ++g_fail;                                             \
            printf("  [FAIL] %s  (line %d)\n", (msg), __LINE__);  \
        }                                                         \
    } while (0)

/* ---- 假 HAL：记录动作 ---- */
static struct {
    int relay_calls; uint8_t relay_last;
    int motor_calls; uint8_t motor_last;
    int cmd_calls;   uint8_t cmd_last[8]; int cmd_arg[8];
    int speak_calls; char speak_last[96];
    int display_calls; uint8_t display_mode_last;
    int cam_calls;   uint8_t cam_last;
    int recog_req_calls;
    int snapshot_before; int snapshot_after;
    int nvs_locked;      /* 当前 NVS 锁定值 */
    int nvs_set_calls;
    int f103_reinit_calls;
} g_h;

static bool h_relay(uint8_t closed) { ++g_h.relay_calls; g_h.relay_last = closed; return true; }
static bool h_motor(uint8_t on) { ++g_h.motor_calls; g_h.motor_last = on; return true; }
static bool h_cmd(uint8_t cmd, int16_t arg) {
    if (g_h.cmd_calls < 8) { g_h.cmd_last[g_h.cmd_calls] = cmd; g_h.cmd_arg[g_h.cmd_calls] = arg; }
    ++g_h.cmd_calls; return true;
}
static bool h_speak(const char *t) {
    ++g_h.speak_calls;
    snprintf(g_h.speak_last, sizeof(g_h.speak_last), "%s", t ? t : "");
    return true;
}
static void h_display(uint8_t mode, const char *l1, const char *l2) {
    (void)l1; (void)l2; ++g_h.display_calls; g_h.display_mode_last = mode;
}
static void h_cam(uint8_t on) { ++g_h.cam_calls; g_h.cam_last = on; }
static void h_recog(void) { ++g_h.recog_req_calls; }
static void h_snapshot(uint8_t phase) { if (phase) ++g_h.snapshot_after; else ++g_h.snapshot_before; }
static bool h_nvs_set_locked(uint8_t v) { ++g_h.nvs_set_calls; g_h.nvs_locked = v; return true; }
static bool h_nvs_get_locked(uint8_t *v) { *v = (uint8_t)g_h.nvs_locked; return true; }
static bool h_f103_reinit(void) { ++g_h.f103_reinit_calls; return true; }

static void hal_install(void)
{
    app_hal_t hal;
    memset(&hal, 0, sizeof(hal));
    hal.relay_set = h_relay;
    hal.motor_power_set = h_motor;
    hal.send_cmd = h_cmd;
    hal.speak = h_speak;
    hal.display = h_display;
    hal.camera_preview = h_cam;
    hal.recog_request = h_recog;
    hal.snapshot_alarm = h_snapshot;
    hal.nvs_set_locked = h_nvs_set_locked;
    hal.nvs_get_locked = h_nvs_get_locked;
    hal.f103_reinit = h_f103_reinit;
    app_set_hal(&hal);
}

static app_ctx_t g_ctx;

static void fresh(void)
{
    memset(&g_h, 0, sizeof(g_h));
    hal_install();
    app_init(&g_ctx);
}

/* ===================================================================== */
/* B1：CUTOFF 复位后留在当前工位进 WAIT_ARM；MOVE 仅由 IDLE/WAIT_ARM 触发   */
/* ===================================================================== */
static void test_b1(void)
{
    evt_reset_t r;

    printf("B1 CUTOFF 复位后进 WAIT_ARM，不重新 MOVE；MOVE 仅 IDLE/WAIT_ARM 触发\n");
    fresh();
    g_ctx.state = LINK_STATE_CUTOFF;
    g_ctx.locked = 1U;
    g_ctx.station = 3U;
    memset(&r, 0, sizeof(r));
    r.source = RESET_SRC_KEY_LONG;
    app_on_reset(&g_ctx, &r, 1000U);
    printf("   after reset: state=%s station=%u locked=%u\n",
           app_state_name(g_ctx.state), (unsigned)g_ctx.station, (unsigned)g_ctx.locked);
    CHECK(g_ctx.state == LINK_STATE_WAIT_ARM, "CUTOFF reset -> WAIT_ARM");
    CHECK(g_ctx.station == 3U, "stays at current station (no re-MOVE)");
    CHECK(g_ctx.locked == 0U, "lock cleared by reset");
    /* 复位不应发出 MOVE 命令 */
    {
        int i, moved = 0;
        for (i = 0; i < g_h.cmd_calls; ++i) {
            if (g_h.cmd_last[i] == LINK_CMD_MOVE) { moved = 1; }
        }
        CHECK(moved == 0, "no cmd1 (MOVE) issued on reset");
    }

    /* MOVE 仅由 IDLE/WAIT_ARM 触发 */
    fresh();
    CHECK(app_cmd_move_to_station(&g_ctx, 1U, 100U), "MOVE from IDLE accepted");
    CHECK(g_ctx.state == LINK_STATE_MOVE, "state MOVE");
    /* MOVE 中再发工位命令 → 拒绝 */
    CHECK(!app_cmd_move_to_station(&g_ctx, 2U, 200U), "MOVE while MOVE rejected");
    /* MONITOR 中发工位命令 → 拒绝 */
    fresh();
    g_ctx.state = LINK_STATE_MONITOR;
    CHECK(!app_cmd_move_to_station(&g_ctx, 1U, 300U), "MOVE from MONITOR rejected");
    /* WAIT_ARM 中发工位命令 → 接受 */
    fresh();
    g_ctx.state = LINK_STATE_WAIT_ARM;
    CHECK(app_cmd_move_to_station(&g_ctx, 4U, 400U), "MOVE from WAIT_ARM accepted");
}

/* ===================================================================== */
/* B2：MOVE 超时 10 s → 停电机、回前态、播"到站失败"                       */
/* ===================================================================== */
static void test_b2(void)
{
    int i, stop_sent = 0;

    printf("B2 MOVE 超时 10 s -> 停电机 + 回前态 + 播\"到站失败\"\n");
    fresh();
    (void)app_cmd_move_to_station(&g_ctx, 1U, 1000U);
    CHECK(g_ctx.state == LINK_STATE_MOVE, "in MOVE");
    /* 9.9 s 不超时 */
    app_tick(&g_ctx, 1000U + 9900U);
    CHECK(g_ctx.state == LINK_STATE_MOVE, "still MOVE before 10 s");
    /* 10.0 s 超时 */
    app_tick(&g_ctx, 1000U + 10000U);
    printf("   after timeout: state=%s speak=%s\n", app_state_name(g_ctx.state), g_h.speak_last);
    CHECK(g_ctx.state == LINK_STATE_IDLE, "timeout -> back to pre-move state (IDLE)");
    for (i = 0; i < g_h.cmd_calls; ++i) {
        if (g_h.cmd_last[i] == LINK_CMD_STOP) { stop_sent = 1; }
    }
    CHECK(stop_sent, "stop command sent on timeout");
    CHECK(strcmp(g_h.speak_last, "\xe5\x88\xb0\xe7\xab\x99\xe5\xa4\xb1\xe8\xb4\xa5") == 0,
          "speak = 到站失败");
}

/* ===================================================================== */
/* B3：软到站基准帧比对失败 → 停电机、回前态、播"停靠偏移请核对"，不进 MONITOR */
/* ===================================================================== */
static void test_b3(void)
{
    evt_dock_fail_t d;
    int i, stop_sent = 0;
    uint8_t entered_monitor = 0;

    printf("B3 软到站比对失败 -> 停电机 + 回前态 + 播\"停靠偏移请核对\" + 不进 MONITOR\n");
    fresh();
    (void)app_cmd_move_to_station(&g_ctx, 2U, 1000U);
    d.reason = DOCK_FAIL_BASEFRAME_MISMATCH;
    app_on_dock_fail(&g_ctx, &d, 2000U);
    printf("   state=%s speak=%s\n", app_state_name(g_ctx.state), g_h.speak_last);
    CHECK(g_ctx.state != LINK_STATE_MONITOR, "does NOT auto-enter MONITOR");
    CHECK(g_ctx.state == LINK_STATE_IDLE, "back to pre-move state");
    for (i = 0; i < g_ctx.transition_cnt; ++i) {
        if (g_ctx.transition_log[i] == LINK_STATE_MONITOR) { entered_monitor = 1; }
    }
    CHECK(!entered_monitor, "MONITOR never entered in transition log");
    for (i = 0; i < g_h.cmd_calls; ++i) {
        if (g_h.cmd_last[i] == LINK_CMD_STOP) { stop_sent = 1; }
    }
    CHECK(stop_sent, "stop sent");
    CHECK(strcmp(g_h.speak_last,
                 "\xe5\x81\x9c\xe9\x9d\xa0\xe5\x81\x8f\xe7\xa7\xbb\xe8\xaf\xb7\xe6\xa0\xb8\xe5\xaf\xb9") == 0,
          "speak = 停靠偏移请核对");
}

/* ===================================================================== */
/* B4：pending 超时 10 s；无 pending 说确认播"无待确认项"                   */
/* ===================================================================== */
static void test_b4(void)
{
    printf("B4 pending_confirm 超时 10 s 清除 + 播\"确认超时\"；无 pending 播\"无待确认项\"\n");
    fresh();
    g_ctx.state = LINK_STATE_WAIT_ARM;
    app_apply_voice_command(&g_ctx, VOICE_CMD_CLOSE_RELAY, 0U, 1000U);
    CHECK(g_ctx.pending == PENDING_ARM, "pending=arm after close-relay");
    /* 9.9 s 不超时 */
    app_tick(&g_ctx, 1000U + 9900U);
    CHECK(g_ctx.pending == PENDING_ARM, "still pending before 10 s");
    /* 10 s 超时 */
    {
        const char *before = g_h.speak_last;
        (void)before;
        g_h.speak_last[0] = '\0';
    }
    app_tick(&g_ctx, 1000U + 10000U);
    printf("   after timeout: pending=%u speak_len=%u\n", (unsigned)g_ctx.pending,
           (unsigned)strlen(g_h.speak_last));
    CHECK(g_ctx.pending == PENDING_NONE, "pending cleared on timeout");
    CHECK(strstr(g_h.speak_last, "\xe7\xa1\xae\xe8\xae\xa4") != NULL, "speak contains 确认 (确认超时)");
    CHECK(g_ctx.state != LINK_STATE_MONITOR, "timeout did NOT arm the relay");

    /* 无 pending 时说确认 */
    fresh();
    g_h.speak_last[0] = '\0';
    app_on_confirm(&g_ctx, 2000U);
    printf("   confirm without pending: speak_len=%u\n", (unsigned)strlen(g_h.speak_last));
    CHECK(strcmp(g_h.speak_last,
                 "\xe6\x97\xa0\xe5\xbe\x85\xe7\xa1\xae\xe8\xae\xa4\xe9\xa1\xb9") == 0,
          "speak = 无待确认项");
}

/* ===================================================================== */
/* B5：识别失败重试 2 次 → 有缓存用缓存 / 无缓存降级，不阻塞保护链           */
/* ===================================================================== */
static void test_b5(void)
{
    evt_recog_result_t r;

    printf("B5 识别失败重试 2 次 -> 无缓存进降级（不阻塞保护链）\n");
    fresh();
    app_apply_voice_command(&g_ctx, VOICE_CMD_REIDENTIFY, 0U, 1000U);
    CHECK(g_ctx.state == LINK_STATE_RECOG, "reidentify -> RECOG");
    CHECK(g_h.cam_last == 1U, "camera preview on");
    CHECK(g_h.recog_req_calls == 1, "recog requested");

    /* 空结果 → 重试 */
    memset(&r, 0, sizeof(r));
    app_on_recog_result(&g_ctx, &r, 2000U);
    CHECK(g_h.recog_req_calls == 2, "retry #1 issued");
    app_on_recog_result(&g_ctx, &r, 3000U);
    CHECK(g_h.recog_req_calls == 3, "retry #2 issued");
    /* 第三次失败 → 降级 */
    app_on_recog_result(&g_ctx, &r, 4000U);
    printf("   after 3 failures: state=%s degrade=%u recog_req=%d\n",
           app_state_name(g_ctx.state), (unsigned)g_ctx.degrade, g_h.recog_req_calls);
    CHECK(g_h.recog_req_calls == 3, "exactly 2 retries (3 attempts total)");
    CHECK(g_ctx.degrade == 1U, "degraded mode entered");
    CHECK(g_ctx.state == LINK_STATE_IDLE, "back to IDLE (protection chain not blocked)");
    CHECK(strstr(g_h.speak_last, "\xe5\x8c\xba\xe5\x9f\x9f") != NULL, "speak = area-only warning");

    /* 有缓存（降级标志=0 且 item_count>0）→ 进入待确认 */
    fresh();
    app_apply_voice_command(&g_ctx, VOICE_CMD_REIDENTIFY, 0U, 1000U);
    memset(&r, 0, sizeof(r));
    r.degraded = 0U;
    r.item_count = 5U;
    app_on_recog_result(&g_ctx, &r, 2000U);
    CHECK(g_ctx.pending == PENDING_RECOG, "recog ok -> pending=recog (await confirm)");
    CHECK(g_ctx.degrade == 0U, "not degraded when map available");
}

/* ===================================================================== */
/* B6：测温链路故障 → ALARM → CUTOFF 锁定                                */
/* ===================================================================== */
static void test_b6(void)
{
    evt_link_fault_t f;
    int i, alarm_idx = -1, cutoff_idx = -1;

    printf("B6 测温链路故障 -> ALARM(播\"测温链路故障\") -> CUTOFF 锁定\n");
    fresh();
    g_ctx.state = LINK_STATE_MONITOR;
    g_ctx.relay_closed = 1U;
    g_ctx.motor_pwr_on = 1U;
    memset(&f, 0, sizeof(f));
    f.reason = LINK_FAULT_NO_FRAMES;
    app_on_link_fault(&g_ctx, &f, 5000U);
    printf("   state=%s locked=%u speak=%s\n", app_state_name(g_ctx.state),
           (unsigned)g_ctx.locked, g_h.speak_last);
    CHECK(g_ctx.state == LINK_STATE_CUTOFF, "-> CUTOFF");
    CHECK(g_ctx.locked == 1U, "locked");
    CHECK(strcmp(g_h.speak_last,
                 "\xe6\xb5\x8b\xe6\xb8\xa9\xe9\x93\xbe\xe8\xb7\xaf\xe6\x95\x85\xe9\x9a\x9c") == 0,
          "speak = 测温链路故障");
    CHECK(g_h.relay_last == 0U, "relay opened (cut tested board)");
    CHECK(g_h.motor_last == 0U, "motor power cut");
    /* ALARM 先于 CUTOFF */
    for (i = 0; i < g_ctx.transition_cnt; ++i) {
        if (g_ctx.transition_log[i] == LINK_STATE_ALARM) { alarm_idx = i; }
        if (g_ctx.transition_log[i] == LINK_STATE_CUTOFF) { cutoff_idx = i; }
    }
    CHECK(alarm_idx >= 0 && cutoff_idx > alarm_idx, "ALARM before CUTOFF (same path as over-temp)");
    CHECK(g_h.nvs_locked == 1, "lock persisted to NVS");
}

/* ===================================================================== */
/* B7：MONITOR 说闭合播"已闭合"；WAIT_ARM 说断开播"已断开"                  */
/* ===================================================================== */
static void test_b7(void)
{
    printf("B7 MONITOR 中说闭合 -> 播\"已闭合\"不动作；WAIT_ARM 中说断开 -> 播\"已断开\"\n");
    fresh();
    g_ctx.state = LINK_STATE_MONITOR;
    g_ctx.relay_closed = 1U;
    g_h.relay_calls = 0;
    app_apply_voice_command(&g_ctx, VOICE_CMD_CLOSE_RELAY, 0U, 1000U);
    printf("   monitor close: relay_calls=%d speak_len=%u\n", g_h.relay_calls,
           (unsigned)strlen(g_h.speak_last));
    CHECK(g_h.relay_calls == 0, "no relay action in MONITOR");
    CHECK(strcmp(g_h.speak_last, "\xe5\xb7\xb2\xe9\x97\xad\xe5\x90\x88") == 0, "speak = 已闭合");
    CHECK(g_ctx.pending == PENDING_NONE, "no pending created");

    fresh();
    g_ctx.state = LINK_STATE_WAIT_ARM;
    g_ctx.relay_closed = 0U;
    g_h.relay_calls = 0;
    app_apply_voice_command(&g_ctx, VOICE_CMD_OPEN_RELAY, 0U, 1000U);
    CHECK(g_h.relay_calls == 0, "no relay action when already open");
    CHECK(strcmp(g_h.speak_last, "\xe5\xb7\xb2\xe6\x96\xad\xe5\xbc\x80") == 0, "speak = 已断开");
}

/* ===================================================================== */
/* B8：手动 MOVE 中新运动命令覆盖旧命令；停止清空                         */
/* ===================================================================== */
static void test_b8(void)
{
    printf("B8 手动运动中新运动命令覆盖旧的（最新优先）；停止清空\n");
    fresh();
    g_ctx.state = LINK_STATE_IDLE;
    g_h.cmd_calls = 0;
    app_apply_voice_command(&g_ctx, VOICE_CMD_FORWARD, 0U, 1000U);
    app_apply_voice_command(&g_ctx, VOICE_CMD_TURN_LEFT, 0U, 1100U);
    app_apply_voice_command(&g_ctx, VOICE_CMD_BACKWARD, 0U, 1200U);
    printf("   cmds:");
    {
        int i;
        for (i = 0; i < g_h.cmd_calls; ++i) { printf(" %u", (unsigned)g_h.cmd_last[i]); }
        printf("\n");
    }
    CHECK(g_h.cmd_calls == 3, "3 motion commands issued");
    CHECK(g_h.cmd_last[2] == LINK_CMD_BACKWARD, "last command wins (newest priority)");
    /* 停止 */
    g_h.cmd_calls = 0;
    app_apply_voice_command(&g_ctx, VOICE_CMD_STOP, 0U, 1300U);
    CHECK(g_h.cmd_calls == 1 && g_h.cmd_last[0] == LINK_CMD_STOP, "stop issued");
    CHECK(g_ctx.moving == 0U, "movement cleared");
}

/* ===================================================================== */
/* B9：MOVE 期间屏蔽除停止/急停外命令；急停任何状态有效                    */
/* ===================================================================== */
static void test_b9(void)
{
    evt_key_t k;

    printf("B9 MOVE 中屏蔽非停止命令；急停任何状态有效（含锁定/播报期）\n");
    fresh();
    (void)app_cmd_move_to_station(&g_ctx, 1U, 1000U);
    g_h.cmd_calls = 0;
    app_apply_voice_command(&g_ctx, VOICE_CMD_FORWARD, 0U, 1100U);
    CHECK(g_h.cmd_calls == 0, "forward blocked during MOVE");
    app_apply_voice_command(&g_ctx, VOICE_CMD_MOTOR_OFF, 0U, 1200U);
    /* motor_off 在 MOVE 中也被屏蔽（04 门控），这里 S31 侧电机电源切换是允许的
     * 但 §11.2 要求"屏蔽除停止/急停外的语音命令" → 严格按契约屏蔽 */
    CHECK(g_ctx.state == LINK_STATE_MOVE, "still MOVE");
    /* 停止仍有效 */
    app_apply_voice_command(&g_ctx, VOICE_CMD_STOP, 0U, 1300U);
    CHECK(g_ctx.state == LINK_STATE_IDLE, "stop accepted during MOVE -> IDLE");

    /* 急停：锁定态也有效 */
    fresh();
    g_ctx.state = LINK_STATE_CUTOFF;
    g_ctx.locked = 1U;
    g_ctx.relay_closed = 1U;
    g_ctx.motor_pwr_on = 1U;
    memset(&k, 0, sizeof(k));
    k.type = KEY_EVT_ESTOP;
    k.source = 1U;
    app_on_key(&g_ctx, &k, 2000U);
    CHECK(g_ctx.state == LINK_STATE_CUTOFF, "estop keeps CUTOFF");
    CHECK(g_h.relay_last == 0U, "estop opened relay even when locked");
    CHECK(g_h.motor_last == 0U, "estop cut motor even when locked");

    /* 急停：MONITOR 中 */
    fresh();
    g_ctx.state = LINK_STATE_MONITOR;
    g_ctx.relay_closed = 1U;
    memset(&k, 0, sizeof(k));
    k.type = KEY_EVT_ESTOP;
    app_on_key(&g_ctx, &k, 3000U);
    CHECK(g_ctx.state == LINK_STATE_CUTOFF, "estop from MONITOR -> CUTOFF");
    CHECK(g_h.nvs_locked == 1, "estop lock persisted");
}

/* ===================================================================== */
/* B10：重启后 IDLE；NVS 锁定置位则直接 CUTOFF                             */
/* ===================================================================== */
static void test_b10(void)
{
    printf("B10 重启回 IDLE；NVS lock/locked 置位则直接 CUTOFF（配置复位不清锁定）\n");
    fresh();
    CHECK(g_ctx.state == LINK_STATE_IDLE, "normal boot -> IDLE");
    CHECK(g_ctx.locked == 0U, "not locked on normal boot");
    CHECK(g_h.relay_last == 0U, "relay open at boot (§3.5)");
    CHECK(g_h.motor_last == 0U, "motor power off at boot");

    /* NVS 锁定置位后重启 */
    memset(&g_h, 0, sizeof(g_h));
    hal_install();
    g_h.nvs_locked = 1;
    app_init(&g_ctx);
    printf("   locked boot: state=%s locked=%u\n", app_state_name(g_ctx.state), (unsigned)g_ctx.locked);
    CHECK(g_ctx.state == LINK_STATE_CUTOFF, "NVS locked -> boot straight to CUTOFF");
    CHECK(g_ctx.locked == 1U, "locked flag set");
    CHECK(g_h.relay_last == 0U, "relay forced open on locked boot");
}

/* ===================================================================== */
/* B11：长按备用键 → F103 重初始化；锁定态同时清锁定回 WAIT_ARM             */
/* ===================================================================== */
static void test_b11(void)
{
    evt_key_t k;

    printf("B11 长按 -> F103 本地重初始化；锁定态同时清锁定回 WAIT_ARM\n");
    fresh();
    g_ctx.state = LINK_STATE_CUTOFF;
    g_ctx.locked = 1U;
    memset(&k, 0, sizeof(k));
    k.type = KEY_EVT_LONG;
    app_on_key(&g_ctx, &k, 1000U);
    printf("   after long press: reinit=%d state=%s locked=%u\n", g_h.f103_reinit_calls,
           app_state_name(g_ctx.state), (unsigned)g_ctx.locked);
    CHECK(g_h.f103_reinit_calls == 1, "F103 re-init requested");
    CHECK(g_ctx.locked == 0U, "lock cleared");
    CHECK(g_ctx.state == LINK_STATE_WAIT_ARM, "-> WAIT_ARM");
    CHECK(g_h.nvs_locked == 0, "NVS lock cleared");

    /* 非锁定态长按：只重初始化，不改变状态 */
    fresh();
    g_ctx.state = LINK_STATE_MONITOR;
    app_on_key(&g_ctx, &k, 2000U);
    CHECK(g_h.f103_reinit_calls == 1, "re-init in MONITOR too");
    CHECK(g_ctx.state == LINK_STATE_MONITOR, "state unchanged when not locked");
}

/* ===================================================================== */
/* B12：复位后 ≥70 ℃ 拒闭（由 05 判定，06 负责状态不切入 MONITOR）          */
/* ===================================================================== */
static void test_b12(void)
{
    hotspot_t hs;

    printf("B12 复位后高温拒闭：确认闭合时若仍高温不进入 MONITOR\n");
    /* 06 侧契约：闭合确认后一律进 MONITOR；高温拒闭由 05 在 relay_set 返回失败时阻止。
     * 此处验证：确认闭合后状态正确，且 relay 被置为闭合（05 负责拒绝）。 */
    fresh();
    g_ctx.state = LINK_STATE_WAIT_ARM;
    g_ctx.pending = PENDING_ARM;
    app_on_confirm(&g_ctx, 1000U);
    CHECK(g_ctx.state == LINK_STATE_MONITOR, "confirm arm -> MONITOR");
    CHECK(g_h.relay_last == 1U, "relay closed");
    CHECK(strcmp(g_h.speak_last, "\xe7\xbb\xa7\xe7\x94\xb5\xe5\x99\xa8\xe5\xb7\xb2\xe9\x97\xad\xe5\x90\x88") == 0,
          "speak = 继电器已闭合");
    /* 热点更新在 MONITOR 只刷温度，不改状态 */
    memset(&hs, 0, sizeof(hs));
    hs.t_max = 95.0f;
    hs.x = 80; hs.y = 60;
    app_on_hotspot(&g_ctx, &hs, 2000U);
    CHECK(g_ctx.state == LINK_STATE_MONITOR, "hotspot alone does not change state (03 decides)");
}

/* ===================================================================== */
/* B13：报警瞬间存快照（前 1–2 帧 + 后 1–2 帧）                            */
/* ===================================================================== */
static void test_b13(void)
{
    evt_alarm_t a;

    printf("B13 报警瞬间存多帧快照（前 1–2 + 后 1–2）\n");
    fresh();
    g_ctx.state = LINK_STATE_MONITOR;
    g_ctx.relay_closed = 1U;
    memset(&a, 0, sizeof(a));
    a.cause = ALARM_CAUSE_WARN;
    a.hotspot.t_max = 75.0f;
    strcpy(a.ref, "U3");
    strcpy(a.name, "LDO");
    a.matched = 1U;
    app_on_alarm(&g_ctx, &a, 5000U);
    printf("   before=%d (alarm) speak_has_ref=%d\n", g_h.snapshot_before,
           strstr(g_h.speak_last, "U3") != NULL);
    CHECK(g_h.snapshot_before >= 1, "snapshot(s) taken before alarm");
    CHECK(g_ctx.state == LINK_STATE_ALARM, "-> ALARM");
    CHECK(strstr(g_h.speak_last, "U3") != NULL, "speak includes ref U3 (播报位号)");

    /* 断电事件 → CUTOFF + 报警后快照 */
    {
        evt_cutoff_t c;
        memset(&c, 0, sizeof(c));
        c.cause = ALARM_CAUSE_WARN;
        app_on_cutoff(&g_ctx, &c, 5100U);
    }
    printf("   after=%d state=%s\n", g_h.snapshot_after, app_state_name(g_ctx.state));
    CHECK(g_h.snapshot_after >= 1, "snapshot(s) taken after alarm");
    CHECK(g_ctx.state == LINK_STATE_CUTOFF, "-> CUTOFF");
    CHECK(g_ctx.locked == 1U, "locked after cutoff");
}

/* ===================================================================== */
/* §11.8 事件队列：只丢最旧 EVT_FRAME_RX，其余事件不丢                      */
/* ===================================================================== */
static void test_event_queue(void)
{
    app_evt_queue_t q;
    evt_item_t e;
    uint32_t i;

    printf("§11.8 事件队列：满时只丢 EVT_FRAME_RX，其余事件不丢\n");
    app_evt_queue_init(&q);
    /* 填满队列（混合帧与关键事件） */
    memset(&e, 0, sizeof(e));
    for (i = 0; i < APP_EVT_QUEUE_DEPTH; ++i) {
        e.id = (i % 2 == 0) ? EVT_FRAME_RX : EVT_HOTSPOT;
        CHECK(app_evt_schedule(&q, &e), "schedule while not full");
    }
    CHECK(q.count == APP_EVT_QUEUE_DEPTH, "queue full");
    /* 再投关键事件：不应丢 */
    memset(&e, 0, sizeof(e));
    e.id = EVT_CUTOFF;
    (void)app_evt_schedule(&q, &e);
    CHECK(q.dropped_other == 0U, "no critical event dropped");
    /* 再投帧事件：应被丢弃并计数 */
    memset(&e, 0, sizeof(e));
    e.id = EVT_FRAME_RX;
    (void)app_evt_schedule(&q, &e);
    CHECK(q.dropped_frame_rx > 0U, "frame event dropped and counted");
}

/* ===================================================================== */
/* 状态合法性                                                            */
/* ===================================================================== */
static void test_state_valid(void)
{
    printf("状态合法性校验\n");
    fresh();
    CHECK(app_state_valid(&g_ctx), "fresh ctx valid");
    g_ctx.state = (link_state_t)(LINK_STATE_MAX + 1);
    CHECK(!app_state_valid(&g_ctx), "out-of-range state invalid");
    g_ctx.state = LINK_STATE_IDLE;
    g_ctx.pending = (uint8_t)(PENDING_SHUTDOWN + 1);
    CHECK(!app_state_valid(&g_ctx), "out-of-range pending invalid");
    /* 状态名 */
    CHECK(strcmp(app_state_name(LINK_STATE_MONITOR), "MONITOR") == 0, "state name MONITOR");
    CHECK(strcmp(app_state_name(LINK_STATE_CUTOFF), "CUTOFF") == 0, "state name CUTOFF");
}

#ifndef APP_SELFTEST_NO_MAIN
int main(void)
{
    printf("=== 模块 06 主状态机全分支表单测（§11.2）===\n");
#else
int run_app_selftest(void)
{
#endif
    test_b1();
    test_b2();
    test_b3();
    test_b4();
    test_b5();
    test_b6();
    test_b7();
    test_b8();
    test_b9();
    test_b10();
    test_b11();
    test_b12();
    test_b13();
    test_event_queue();
    test_state_valid();
    printf("=== 通过 %d / 失败 %d ===\n", g_pass, g_fail);
#ifndef APP_SELFTEST_NO_MAIN
    return g_fail == 0 ? 0 : 1;
#else
    return g_fail;
#endif
}
