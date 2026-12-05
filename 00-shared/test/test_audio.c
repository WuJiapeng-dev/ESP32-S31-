/**
 * @file test_audio.c
 * @brief 模块 04 · 3.4 语音命令词/二次确认/播报拼接 单测
 *
 * 覆盖提示词 04 任务 7 的自测项：
 *   1. 13 条命令词默认文本完整且与 contract.h id 对齐
 *   2. 高危（闭合继电器/关闭装置）→ 进入二次确认 + 播确认询问
 *   3. "确认" 只作用于当前 pending；无 pending 播"无待确认项"（§7.17）
 *   4. pending 10 s 超时 → 清除 + 播"确认超时"（§7.17）
 *   5. 锁定态拒绝闭合 → 播"请先复位"
 *   6. MONITOR（继电器闭合）中运动命令 → 播"请先断开继电器"
 *   7. MOVE 中仅"停止"有效，其余屏蔽
 *   8. 播报期间不响应识别（§11.5 互斥）
 *   9. 已闭合/已断开 幂等播报（§11.2）
 *  10. 播报语句拼接："U3 稳压芯片异常发热即将断电"（含位号+类别+固定句）
 *  11. sim 注入与真麦走同一状态机（统计分别计数）
 *
 * 编译运行：09-build/run_host_tests.ps1
 */
#include <stdio.h>
#include <string.h>

#include "audio_service.h"
#include "contract.h"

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

static audio_cmd_state_t g_st;
static audio_recog_t g_out;

static void fresh(void)
{
    audio_cmd_init(&g_st);
    memset(&g_out, 0, sizeof(g_out));
}

static audio_gate_ctx_t ctx_idle(void)
{
    audio_gate_ctx_t c;
    memset(&c, 0, sizeof(c));
    return c;
}

static audio_gate_ctx_t ctx_monitor(void)
{
    audio_gate_ctx_t c;
    memset(&c, 0, sizeof(c));
    c.relay_closed = 1U;
    return c;
}

static audio_gate_ctx_t ctx_locked(void)
{
    audio_gate_ctx_t c;
    memset(&c, 0, sizeof(c));
    c.locked = 1U;
    return c;
}

static audio_gate_ctx_t ctx_moving(void)
{
    audio_gate_ctx_t c;
    memset(&c, 0, sizeof(c));
    c.moving = 1U;
    return c;
}

static audio_gate_ctx_t ctx_speaking(void)
{
    audio_gate_ctx_t c;
    memset(&c, 0, sizeof(c));
    c.speech_busy = 1U;
    return c;
}

/* UTF-8 辅助：确认某串等于给定中文（用转义比较，避免源文件编码差异） */
#define U_QUEREN_JI                   "\xe7\xa1\xae\xe8\xae\xa4"                 /* 确认 */
#define U_JI_QUEREN                   "\xe5\x8f\xa8\xe8\xae\xa4"
#define U_QUEREN_CHAOSHI              "\xe7\xa1\xae\xe8\xae\xa4\xe8\xb6\x85\xe6\x97\xb6"
#define U_WU_DAI_QUEREN_XIANG          "\xe6\x97\xa0\xe5\xbe\x85\xe7\xa1\xae\xe8\xae\xa4\xe9\xa1\xb9"
#define U_QING_XIAN_FUWEI              "\xe8\xaf\xb7\xe5\x85\x88\xe5\xa4\x8d\xe4\xbd\x8d"
#define U_QING_XIAN_DUANKAI_JIDIANQI   "\xe8\xaf\xb7\xe5\x85\x88\xe6\x96\xad\xe5\xbc\x80\xe7\xbb\xa7\xe7\x94\xb5\xe5\x99\xa8"
#define U_YIJIBIHE                      "\xe5\xb7\xb2\xe9\x97\xad\xe5\x90\x88"
#define U_YIDUANKAI                     "\xe5\xb7\xb2\xe6\x96\xad\xe5\xbc\x80"

/* ---------------- 1. 13 条命令词 ---------------- */
static void test_cmdwords(void)
{
    int i;
    printf("1. 13 条命令词默认文本与 id 对齐（§3.4/§6）\n");
    CHECK(VOICE_CMD_MAX == 13, "13 command words total");
    for (i = VOICE_CMD_MIN; i <= VOICE_CMD_MAX; ++i) {
        if (audio_cmd_text((uint8_t)i)[0] == '\0') {
            CHECK(0, "command word text must be non-empty");
            return;
        }
    }
    CHECK(1, "all 13 command words have text");
    /* id 1 = 闭合继电器 */
    CHECK(strcmp(audio_cmd_text(VOICE_CMD_CLOSE_RELAY),
                 "\xe9\x97\xad\xe5\x90\x88\xe7\xbb\xa7\xe7\x94\xb5\xe5\x99\xa8") == 0,
          "cmd 1 = close relay");
    /* id 13 = 确认 */
    CHECK(strcmp(audio_cmd_text(VOICE_CMD_CONFIRM), U_QUEREN_JI) == 0, "cmd 13 = confirm");
    /* 危险/运动分类（contract.h 宏） */
    CHECK(VOICE_CMD_IS_DANGEROUS(VOICE_CMD_CLOSE_RELAY), "cmd1 dangerous");
    CHECK(VOICE_CMD_IS_DANGEROUS(VOICE_CMD_SHUTDOWN), "cmd5 dangerous");
    CHECK(!VOICE_CMD_IS_DANGEROUS(VOICE_CMD_STOP), "cmd10 not dangerous");
    CHECK(VOICE_CMD_IS_MOTION(VOICE_CMD_FORWARD) && VOICE_CMD_IS_MOTION(VOICE_CMD_TURN_RIGHT),
          "motion set = forward/backward/left/right");
    CHECK(!VOICE_CMD_IS_MOTION(VOICE_CMD_STOP), "stop is not motion");
}

/* ---------------- 2. 高危二次确认 ---------------- */
static void test_dangerous_confirm(void)
{
    audio_gate_ctx_t c = ctx_idle();
    uint8_t exec;

    printf("2. 高危指令进入二次确认（§3.4/§7.17）\n");
    fresh();
    exec = audio_cmd_handle(&g_st, VOICE_CMD_CLOSE_RELAY, 90, AUDIO_SRC_SIM, &c, 1000U, &g_out);
    printf("   close relay -> exec=%u needs_confirm=%u pending=%u\n",
           (unsigned)exec, (unsigned)g_out.needs_confirm, (unsigned)g_out.pending);
    CHECK(exec == 1U, "close relay returns exec=1 (to trigger confirm flow)");
    CHECK(g_out.needs_confirm == 1U, "needs_confirm set");
    CHECK(g_out.pending == PENDING_ARM, "pending = arm");
    CHECK(strcmp(g_out.tts,
                 "\xe7\xa1\xae\xe8\xae\xa4\xe9\x97\xad\xe5\x90\x88\xe8\xaf\xb7\xe8\xaf\xb4\xe7\xa1\xae\xe8\xae\xa4") == 0,
          "TTS asks for confirm (confirm-close)");

    /* 关闭装置 → pending = shutdown */
    fresh();
    exec = audio_cmd_handle(&g_st, VOICE_CMD_SHUTDOWN, 90, AUDIO_SRC_SIM, &c, 1000U, &g_out);
    CHECK(exec == 1U && g_out.needs_confirm == 1U, "shutdown needs confirm");
    CHECK(g_out.pending == PENDING_SHUTDOWN, "pending = shutdown");
}

/* ---------------- 3. 确认只作用于当前 pending ---------------- */
static void test_confirm_pending(void)
{
    audio_gate_ctx_t c = ctx_idle();
    uint8_t exec;

    printf("3. 确认只作用于当前 pending；无 pending 播\"无待确认项\"（§7.17）\n");
    /* 3.1 无 pending 时说确认 */
    fresh();
    exec = audio_cmd_handle(&g_st, VOICE_CMD_CONFIRM, 95, AUDIO_SRC_SIM, &c, 1000U, &g_out);
    printf("   confirm with no pending -> exec=%u tts_ok=%d\n", (unsigned)exec,
           strcmp(g_out.tts, U_WU_DAI_QUEREN_XIANG) == 0);
    CHECK(exec == 0U, "confirm with no pending does not execute");
    CHECK(strcmp(g_out.tts, U_WU_DAI_QUEREN_XIANG) == 0, "TTS = no pending item");

    /* 3.2 闭合继电器 → pending=arm → 确认 → 执行且带 pending 类型 */
    fresh();
    (void)audio_cmd_handle(&g_st, VOICE_CMD_CLOSE_RELAY, 90, AUDIO_SRC_SIM, &c, 1000U, &g_out);
    CHECK(g_st.pending == PENDING_ARM, "pending arm after close-relay");
    exec = audio_cmd_handle(&g_st, VOICE_CMD_CONFIRM, 95, AUDIO_SRC_SIM, &c, 2000U, &g_out);
    printf("   confirm with arm pending -> exec=%u carried_pending=%u\n",
           (unsigned)exec, (unsigned)g_out.pending);
    CHECK(exec == 1U, "confirm executes");
    CHECK(g_out.pending == PENDING_ARM, "carries arm type to caller");
    CHECK(g_st.pending == PENDING_NONE, "pending cleared after confirm");
}

/* ---------------- 4. pending 超时 ---------------- */
static void test_pending_timeout(void)
{
    audio_gate_ctx_t c = ctx_idle();
    char tts[64];
    uint8_t timed_out;

    printf("4. pending 10 s 超时 -> 清除 + 播\"确认超时\"（§7.17）\n");
    fresh();
    (void)audio_cmd_handle(&g_st, VOICE_CMD_CLOSE_RELAY, 90, AUDIO_SRC_SIM, &c, 1000U, &g_out);
    CHECK(g_st.pending == PENDING_ARM, "pending set");

    tts[0] = '\0';
    timed_out = audio_cmd_tick(&g_st, 1000U + 9999U, tts, sizeof(tts));
    printf("   at +9999ms -> timed_out=%u\n", (unsigned)timed_out);
    CHECK(timed_out == 0U, "not timed out before 10 s");
    CHECK(g_st.pending == PENDING_ARM, "still pending at 9.999 s");

    tts[0] = '\0';
    timed_out = audio_cmd_tick(&g_st, 1000U + 10000U, tts, sizeof(tts));
    printf("   at +10000ms -> timed_out=%u tts_ok=%d\n", (unsigned)timed_out,
           strcmp(tts, U_QUEREN_CHAOSHI) == 0);
    CHECK(timed_out == 1U, "timed out at 10 s");
    CHECK(strcmp(tts, U_QUEREN_CHAOSHI) == 0, "TTS = confirm timeout");
    CHECK(g_st.pending == PENDING_NONE, "pending cleared after timeout (not executed)");
}

/* ---------------- 5. 锁定态拒绝闭合 ---------------- */
static void test_locked_reject(void)
{
    audio_gate_ctx_t c = ctx_locked();
    uint8_t exec;

    printf("5. 锁定态拒绝闭合 -> 播\"请先复位\"（§3.5）\n");
    fresh();
    exec = audio_cmd_handle(&g_st, VOICE_CMD_CLOSE_RELAY, 90, AUDIO_SRC_SIM, &c, 1000U, &g_out);
    printf("   close relay while locked -> exec=%u tts_ok=%d\n", (unsigned)exec,
           strcmp(g_out.tts, U_QING_XIAN_FUWEI) == 0);
    CHECK(exec == 0U, "locked: close-relay does not execute");
    CHECK(strcmp(g_out.tts, U_QING_XIAN_FUWEI) == 0, "TTS = please reset first");
    CHECK(g_st.pending == PENDING_NONE, "no pending created while locked");
}

/* ---------------- 6. MONITOR 中运动命令拒绝 ---------------- */
static void test_monitor_reject_motion(void)
{
    audio_gate_ctx_t c = ctx_monitor();
    uint8_t exec;
    int i;
    static const uint8_t motions[] = {VOICE_CMD_FORWARD, VOICE_CMD_BACKWARD,
                                      VOICE_CMD_TURN_LEFT, VOICE_CMD_TURN_RIGHT};

    printf("6. MONITOR（继电器闭合）中运动命令 -> 播\"请先断开继电器\"（§3.4）\n");
    for (i = 0; i < 4; ++i) {
        fresh();
        exec = audio_cmd_handle(&g_st, motions[i], 90, AUDIO_SRC_SIM, &c, 1000U, &g_out);
        if (i == 0) {
            printf("   forward in MONITOR -> exec=%u tts_ok=%d\n", (unsigned)exec,
                   strcmp(g_out.tts, U_QING_XIAN_DUANKAI_JIDIANQI) == 0);
        }
        CHECK(exec == 0U, "motion rejected in MONITOR");
        CHECK(strcmp(g_out.tts, U_QING_XIAN_DUANKAI_JIDIANQI) == 0,
              "TTS = please open relay first");
    }

    /* 继电器断开（IDLE）时运动命令应执行 */
    {
        audio_gate_ctx_t idle = ctx_idle();
        fresh();
        exec = audio_cmd_handle(&g_st, VOICE_CMD_FORWARD, 90, AUDIO_SRC_SIM, &idle, 1000U, &g_out);
        CHECK(exec == 1U, "motion accepted when relay open (IDLE/WAIT_ARM)");
    }
}

/* ---------------- 7. MOVE 中仅停止有效 ---------------- */
static void test_moving_block(void)
{
    audio_gate_ctx_t c = ctx_moving();
    uint8_t exec;

    printf("7. MOVE 中仅\"停止\"有效，其余屏蔽（§3.4）\n");
    fresh();
    exec = audio_cmd_handle(&g_st, VOICE_CMD_STOP, 95, AUDIO_SRC_SIM, &c, 1000U, &g_out);
    printf("   stop while moving -> exec=%u\n", (unsigned)exec);
    CHECK(exec == 1U, "stop accepted while moving");

    fresh();
    exec = audio_cmd_handle(&g_st, VOICE_CMD_FORWARD, 90, AUDIO_SRC_SIM, &c, 1000U, &g_out);
    CHECK(exec == 0U, "forward blocked while moving");

    fresh();
    exec = audio_cmd_handle(&g_st, VOICE_CMD_MOTOR_OFF, 90, AUDIO_SRC_SIM, &c, 1000U, &g_out);
    CHECK(exec == 0U, "motor_off blocked while moving");
}

/* ---------------- 8. 播报期间不响应识别 ---------------- */
static void test_speech_busy_block(void)
{
    audio_gate_ctx_t c = ctx_speaking();
    uint8_t exec;

    printf("8. 播报期间不响应识别（§11.5 互斥防自激）\n");
    fresh();
    exec = audio_cmd_handle(&g_st, VOICE_CMD_STOP, 95, AUDIO_SRC_MIC, &c, 1000U, &g_out);
    printf("   stop while speaking -> exec=%u\n", (unsigned)exec);
    CHECK(exec == 0U, "no command executed while speaking");
    CHECK(g_st.pending == PENDING_NONE, "no pending while speaking");
}

/* ---------------- 9. 幂等播报 ---------------- */
static void test_idempotent_tts(void)
{
    audio_gate_ctx_t mon = ctx_monitor();
    audio_gate_ctx_t idle = ctx_idle();
    uint8_t exec;

    printf("9. 已闭合/已断开 幂等播报（§11.2）\n");
    /* 已闭合时再说闭合 */
    fresh();
    exec = audio_cmd_handle(&g_st, VOICE_CMD_CLOSE_RELAY, 90, AUDIO_SRC_SIM, &mon, 1000U, &g_out);
    printf("   close when closed -> exec=%u tts_ok=%d\n", (unsigned)exec,
           strcmp(g_out.tts, U_YIJIBIHE) == 0);
    CHECK(exec == 0U, "close when already closed does not execute");
    CHECK(strcmp(g_out.tts, U_YIJIBIHE) == 0, "TTS = already closed");

    /* 已断开时说断开 */
    fresh();
    exec = audio_cmd_handle(&g_st, VOICE_CMD_OPEN_RELAY, 90, AUDIO_SRC_SIM, &idle, 1000U, &g_out);
    CHECK(exec == 0U, "open when already open does not execute");
    CHECK(strcmp(g_out.tts, U_YIDUANKAI) == 0, "TTS = already open");
}

/* ---------------- 10. 播报语句拼接 ---------------- */
static void test_sentence(void)
{
    char buf[96];
    int n;

    printf("10. 播报拼接：位号 + 类别名 + 固定句（§3.4 例\"U3 稳压芯片异常发热即将断电\"）\n");
    n = audio_build_alarm_sentence("U3", ELEMENT_CAT_REGULATOR, buf, sizeof(buf));
    printf("   sentence len=%d bytes\n", n);
    printf("   hex=");
    {
        int i;
        for (i = 0; i < n && i < 80; ++i) {
            printf("%02x", (unsigned char)buf[i]);
        }
        printf("\n");
    }
    /* 期望 UTF-8：U3 + 稳压芯片(0xE7A8B3E58E8BE88AAFE78987) + 异常发热即将断电 */
    CHECK(strncmp(buf, "U3", 2) == 0, "sentence starts with ref U3");
    CHECK(strstr(buf, "\xe7\xa8\xb3\xe5\x8e\x8b\xe8\x8a\xaf\xe7\x89\x87") != 0,
          "contains cat word (稳压芯片)");
    CHECK(strstr(buf, "\xe5\xbc\x82\xe5\xb8\xb8\xe5\x8f\x91\xe7\x83\xad") != 0,
          "contains alarm tail (异常发热...)");

    /* 无位号时不崩、仍含类别与固定句 */
    n = audio_build_alarm_sentence("", ELEMENT_CAT_CAPACITOR, buf, sizeof(buf));
    CHECK(n > 0, "sentence without ref still built");
    CHECK(strstr(buf, "\xe7\x94\xb5\xe5\xae\xb9") != 0, "cat capacitor -> 电容");

    /* 截断保护：cap=4 时不越界 */
    {
        char small[4];
        n = audio_build_alarm_sentence("U12", ELEMENT_CAT_IC, small, sizeof(small));
        CHECK(small[3] == '\0', "truncation keeps NUL terminator");
        (void)n;
    }
    /* 各类别都有对应词 */
    CHECK(audio_cat_word(ELEMENT_CAT_RESISTOR)[0] != '\0', "resistor has word");
    CHECK(audio_cat_word(ELEMENT_CAT_INDUCTOR)[0] != '\0', "inductor has word");
    CHECK(audio_cat_word(ELEMENT_CAT_CONNECTOR)[0] != '\0', "connector has word");
    CHECK(audio_cat_word((uint8_t)99)[0] != '\0', "out-of-range cat falls back");
}

/* ---------------- 11. sim 与麦走同一状态机 ---------------- */
static void test_sim_same_path(void)
{
    audio_gate_ctx_t c = ctx_idle();
    uint32_t sim_before;

    printf("11. sim 注入与真麦走同一状态机（统计分别计数）\n");
    fresh();
    sim_before = g_st.sim_count;
    (void)audio_cmd_handle(&g_st, VOICE_CMD_MOTOR_ON, 100, AUDIO_SRC_SIM, &c, 1000U, &g_out);
    CHECK(g_st.sim_count == sim_before + 1U, "sim count incremented");
    CHECK(g_out.source == AUDIO_SRC_SIM, "result source = sim");

    (void)audio_cmd_handle(&g_st, VOICE_CMD_MOTOR_OFF, 88, AUDIO_SRC_MIC, &c, 1100U, &g_out);
    CHECK(g_st.mic_count == 1U, "mic count incremented");
    CHECK(g_out.source == AUDIO_SRC_MIC, "result source = mic");
    CHECK(g_st.sim_count == 1U, "sim count unchanged by mic event");
}

/* ---------------- 12. pending 状态机全流程 ---------------- */
static void test_full_confirm_flow(void)
{
    audio_gate_ctx_t idle = ctx_idle();
    audio_gate_ctx_t mon = ctx_monitor();
    uint8_t exec;
    char tts[64];

    printf("12. 完整二次确认流程：闭合 -> 确认 -> 执行 -> 待确认清空\n");
    fresh();
    exec = audio_cmd_handle(&g_st, VOICE_CMD_CLOSE_RELAY, 92, AUDIO_SRC_SIM, &idle, 1000U, &g_out);
    CHECK(exec == 1U && g_st.pending == PENDING_ARM, "step1 pending arm");
    exec = audio_cmd_handle(&g_st, VOICE_CMD_CONFIRM, 96, AUDIO_SRC_SIM, &idle, 1500U, &g_out);
    CHECK(exec == 1U && g_out.pending == PENDING_ARM, "step2 confirm carries arm");
    CHECK(g_st.pending == PENDING_NONE, "step2 pending cleared");
    /* 继电器闭合后，再说确认应播无待确认项 */
    exec = audio_cmd_handle(&g_st, VOICE_CMD_CONFIRM, 96, AUDIO_SRC_SIM, &mon, 2000U, &g_out);
    CHECK(exec == 0U, "step3 confirm has nothing to do");
    CHECK(strcmp(g_out.tts, U_WU_DAI_QUEREN_XIANG) == 0, "step3 TTS = no pending item");
    /* 超时清理接口在无 pending 时无动作 */
    CHECK(audio_cmd_tick(&g_st, 99999U, tts, sizeof(tts)) == 0U, "tick no-op when no pending");
}

#ifndef AUDIO_SELFTEST_NO_MAIN
int main(void)
{
    printf("=== 模块 04 语音命令词单测 ===\n");
#else
int run_audio_selftest(void)
{
#endif
    test_cmdwords();
    test_dangerous_confirm();
    test_confirm_pending();
    test_pending_timeout();
    test_locked_reject();
    test_monitor_reject_motion();
    test_moving_block();
    test_speech_busy_block();
    test_idempotent_tts();
    test_sentence();
    test_sim_same_path();
    test_full_confirm_flow();
    printf("=== 通过 %d / 失败 %d ===\n", g_pass, g_fail);
#ifndef AUDIO_SELFTEST_NO_MAIN
    return g_fail == 0 ? 0 : 1;
#else
    return g_fail;
#endif
}
