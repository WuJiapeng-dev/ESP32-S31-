/**
 * @file test_power_manager.c
 * @brief 模块 05 · 3.5 断电保护单测（状态 × 指令矩阵）
 *
 * 覆盖提示词 05 任务 8 的自测项：
 *   1. 上电默认：继电器断开、电机断电、未锁定（§3.5）
 *   2. 闭合需二次确认（§3.4）；未确认 → REJECTED_NO_CONFIRM
 *   3. 闭合成功后 relay_closed=1
 *   4. 锁定态拒绝闭合（§3.5）→ REJECTED_LOCKED
 *   5. 复位后 ≥70 ℃ 拒闭 → REJECTED_HOT；<70 ℃ 可闭
 *   6. 手动断开不锁定（§3.5）→ 回 WAIT_ARM
 *   7. 报警断电进锁定且先断被测板再切电机（顺序断言）
 *   8. 急停任何状态有效（含锁定态），进 CUTOFF
 *   9. 链路故障预防性断电 → 锁定
 *  10. 自关机顺序：断被测板 → 切电机 → deep sleep；需确认
 *  11. 幂等：重复闭合/断开返回 OK_ALREADY（播"已闭合"/"已断开"）
 *  12. 复位清锁定；状态帧 relay/motor_pwr 位正确
 *  13. 电机电源开关独立于继电器
 *  14. 硬件下发失败（ack 超时）→ REJECTED_LINK
 *
 * 编译运行：09-build/run_host_tests.ps1
 */
#include <stdio.h>
#include <string.h>
#include <math.h>

#include "power_manager.h"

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

/* ---- 假硬件：记录调用顺序与参数 ---- */
static struct {
    int relay_calls;
    int motor_calls;
    int sleep_calls;
    uint8_t relay_val[8];
    uint8_t motor_val[8];
    uint8_t order[16];
    int order_len;
    bool fail_relay;
    bool fail_motor;
} g_fake;

static bool fake_relay_set(uint8_t closed)
{
    if (g_fake.fail_relay) {
        return false;
    }
    if (g_fake.relay_calls < 8) {
        g_fake.relay_val[g_fake.relay_calls] = closed;
    }
    ++g_fake.relay_calls;
    if (g_fake.order_len < 16) {
        g_fake.order[g_fake.order_len++] = 1U;   /* 1=继电器 */
    }
    return true;
}

static bool fake_motor_set(uint8_t on)
{
    if (g_fake.fail_motor) {
        return false;
    }
    if (g_fake.motor_calls < 8) {
        g_fake.motor_val[g_fake.motor_calls] = on;
    }
    ++g_fake.motor_calls;
    if (g_fake.order_len < 16) {
        g_fake.order[g_fake.order_len++] = 2U;   /* 2=电机 */
    }
    return true;
}

static void fake_deep_sleep(void)
{
    ++g_fake.sleep_calls;
    if (g_fake.order_len < 16) {
        g_fake.order[g_fake.order_len++] = 3U;   /* 3=deep sleep */
    }
}

static void reset_fake(void)
{
    memset(&g_fake, 0, sizeof(g_fake));
}

static power_state_t g_st;
static power_config_t g_cfg;

static void fresh(void)
{
    reset_fake();
    power_init(&g_st, &g_cfg);
    {
        power_hal_t hal;
        hal.relay_set = fake_relay_set;
        hal.motor_power_set = fake_motor_set;
        hal.enter_deep_sleep = fake_deep_sleep;
        power_set_hal(&hal);
    }
}

/* ---------------- 1. 上电默认 ---------------- */
static void test_poweron_default(void)
{
    printf("1. 上电默认：继电器断开 / 电机断电 / 未锁定（§3.5 常开）\n");
    fresh();
    CHECK(g_st.relay_closed == 0U, "relay open at power-on (board unpowered)");
    CHECK(g_st.motor_pwr_on == 0U, "motor power off at power-on");
    CHECK(g_st.locked == 0U, "not locked at power-on");
    /* 上电不应主动下发闭合命令 */
    CHECK(g_fake.relay_calls == 0, "no relay command issued at init");
}

/* ---------------- 2/3. 闭合需二次确认 ---------------- */
static void test_arm_confirm(void)
{
    power_result_t r;

    printf("2. 闭合继电器需二次确认（§3.4）；3. 确认后闭合\n");
    fresh();
    r = power_apply(&g_st, POWER_ACT_ARM, false, 25.0f, 1000U);
    printf("   arm without confirm -> %d (expect REJECTED_NO_CONFIRM=%d)\n",
           (int)r, (int)POWER_REJECTED_NO_CONFIRM);
    CHECK(r == POWER_REJECTED_NO_CONFIRM, "arm without confirm rejected");
    CHECK(g_st.relay_closed == 0U, "relay still open after rejected arm");

    r = power_apply(&g_st, POWER_ACT_ARM, true, 25.0f, 1100U);
    printf("   arm with confirm -> %d\n", (int)r);
    CHECK(r == POWER_OK, "arm with confirm accepted");
    CHECK(g_st.relay_closed == 1U, "relay closed after confirm");
    CHECK(g_fake.relay_val[0] == 1U, "hardware got relay=close");
}

/* ---------------- 4. 锁定态拒绝闭合 ---------------- */
static void test_locked_reject(void)
{
    power_result_t r;

    printf("4. 锁定态拒绝闭合（§3.5）\n");
    fresh();
    (void)power_apply(&g_st, POWER_ACT_ALARM_CUTOFF, true, 95.0f, 1000U);
    CHECK(g_st.locked == 1U, "alarm cutoff sets locked");
    r = power_apply(&g_st, POWER_ACT_ARM, true, 25.0f, 2000U);
    printf("   arm while locked -> %d (expect REJECTED_LOCKED=%d)\n", (int)r, (int)POWER_REJECTED_LOCKED);
    CHECK(r == POWER_REJECTED_LOCKED, "arm rejected while locked");
    CHECK(g_st.relay_closed == 0U, "relay stays open while locked");
}

/* ---------------- 5. 高温拒闭 ---------------- */
static void test_hot_refuse(void)
{
    power_result_t r;

    printf("5. 复位后 >=70 ℃ 拒闭（§3.5）\n");
    fresh();
    r = power_apply(&g_st, POWER_ACT_ARM, true, 75.0f, 1000U);
    printf("   arm at 75 C -> %d (expect REJECTED_HOT=%d)\n", (int)r, (int)POWER_REJECTED_HOT);
    CHECK(r == POWER_REJECTED_HOT, "arm at 75 C rejected (too hot)");
    CHECK(g_st.relay_closed == 0U, "relay stays open when too hot");

    r = power_apply(&g_st, POWER_ACT_ARM, true, 69.9f, 2000U);
    CHECK(r == POWER_OK, "arm at 69.9 C accepted (cooled down)");

    /* 无有效温度（NaN 哨兵）不应误拒 */
    fresh();
    r = power_apply(&g_st, POWER_ACT_ARM, true, -273.0f, 3000U);
    CHECK(r == POWER_OK, "arm with invalid temp sentinel not blocked");
}

/* ---------------- 6. 手动断开不锁定 ---------------- */
static void test_disarm_not_locked(void)
{
    power_result_t r;

    printf("6. 手动断开继电器不锁定（§3.5 回 WAIT_ARM）\n");
    fresh();
    (void)power_apply(&g_st, POWER_ACT_ARM, true, 25.0f, 1000U);
    CHECK(g_st.relay_closed == 1U, "relay closed before disarm");
    r = power_apply(&g_st, POWER_ACT_DISARM, true, 25.0f, 2000U);
    CHECK(r == POWER_OK, "disarm ok");
    CHECK(g_st.relay_closed == 0U, "relay open after disarm");
    CHECK(g_st.locked == 0U, "disarm does NOT lock");
    /* 断开后仍可再次闭合 */
    r = power_apply(&g_st, POWER_ACT_ARM, true, 25.0f, 3000U);
    CHECK(r == POWER_OK, "can re-arm after manual disarm");
}

/* ---------------- 7. 报警断电：锁定 + 顺序 ---------------- */
static void test_alarm_cutoff_order(void)
{
    printf("7. 报警断电：锁定 + 先断被测板再切电机（§3.5 顺序）\n");
    fresh();
    (void)power_apply(&g_st, POWER_ACT_ARM, true, 25.0f, 1000U);
    (void)power_apply(&g_st, POWER_ACT_MOTOR_ON, true, 25.0f, 1100U);
    reset_fake();
    (void)power_apply(&g_st, POWER_ACT_ALARM_CUTOFF, true, 95.0f, 2000U);
    printf("   order:");
    {
        int i;
        for (i = 0; i < g_fake.order_len; ++i) {
            printf(" %s", g_fake.order[i] == 1U ? "relay" : (g_fake.order[i] == 2U ? "motor" : "sleep"));
        }
        printf("\n");
    }
    CHECK(g_st.locked == 1U, "alarm cutoff locks");
    CHECK(g_st.relay_closed == 0U, "relay opened by cutoff");
    CHECK(g_st.motor_pwr_on == 0U, "motor power cut by cutoff");
    CHECK(g_fake.order_len >= 2, "both actions issued");
    CHECK(g_fake.order[0] == 1U, "relay (tested board) cut FIRST");
    CHECK(g_fake.order[1] == 2U, "motor cut SECOND");
}

/* ---------------- 8. 急停任何状态有效 ---------------- */
static void test_estop_any_state(void)
{
    printf("8. 急停任何状态有效（含锁定态，§3.5/§7.15）\n");
    /* 8.1 正常态急停 */
    fresh();
    (void)power_apply(&g_st, POWER_ACT_ARM, true, 25.0f, 1000U);
    (void)power_apply(&g_st, POWER_ACT_MOTOR_ON, true, 25.0f, 1100U);
    (void)power_on_estop(&g_st, 2000U);
    CHECK(g_st.relay_closed == 0U, "estop opens relay");
    CHECK(g_st.motor_pwr_on == 0U, "estop cuts motor");
    CHECK(g_st.locked == 1U, "estop locks");
    CHECK(g_st.estop == 1U, "estop flag set");

    /* 8.2 已锁定态再急停仍有效（不因锁定而拒绝） */
    fresh();
    (void)power_apply(&g_st, POWER_ACT_ALARM_CUTOFF, true, 95.0f, 1000U);
    CHECK(g_st.locked == 1U, "already locked");
    {
        power_result_t r = power_on_estop(&g_st, 2000U);
        printf("   estop while locked -> %d\n", (int)r);
        CHECK(r == POWER_OK, "estop accepted even when locked");
    }
}

/* ---------------- 9. 链路故障预防性断电 ---------------- */
static void test_link_fault_cutoff(void)
{
    printf("9. 测温链路故障预防性断电（§11.2 与超温同路径）\n");
    fresh();
    (void)power_apply(&g_st, POWER_ACT_ARM, true, 25.0f, 1000U);
    (void)power_apply(&g_st, POWER_ACT_MOTOR_ON, true, 25.0f, 1100U);
    (void)power_on_link_fault(&g_st, 4000U);
    CHECK(g_st.relay_closed == 0U, "link fault opens relay");
    CHECK(g_st.motor_pwr_on == 0U, "link fault cuts motor");
    CHECK(g_st.locked == 1U, "link fault locks (CUTOFF)");
}

/* ---------------- 10. 自关机顺序 ---------------- */
static void test_shutdown_order(void)
{
    power_result_t r;

    printf("10. 自关机：需确认 + 断被测板→切电机→deep sleep（§3.4/§3.5）\n");
    fresh();
    (void)power_apply(&g_st, POWER_ACT_ARM, true, 25.0f, 1000U);
    (void)power_apply(&g_st, POWER_ACT_MOTOR_ON, true, 25.0f, 1100U);

    reset_fake();
    r = power_apply(&g_st, POWER_ACT_SHUTDOWN, false, 25.0f, 2000U);
    CHECK(r == POWER_REJECTED_NO_CONFIRM, "shutdown without confirm rejected");
    CHECK(g_fake.sleep_calls == 0, "no deep sleep when shutdown unconfirmed");

    reset_fake();
    r = power_apply(&g_st, POWER_ACT_SHUTDOWN, true, 25.0f, 3000U);
    CHECK(r == POWER_OK, "shutdown with confirm ok");
    printf("   shutdown order:");
    {
        int i;
        for (i = 0; i < g_fake.order_len; ++i) {
            printf(" %s", g_fake.order[i] == 1U ? "relay" : (g_fake.order[i] == 2U ? "motor" : "sleep"));
        }
        printf("\n");
    }
    CHECK(g_st.relay_closed == 0U, "relay open on shutdown");
    CHECK(g_st.motor_pwr_on == 0U, "motor off on shutdown");
    CHECK(g_st.shutdown == 1U, "shutdown flag set");
    CHECK(g_fake.sleep_calls == 1, "deep sleep entered once (IO12 total load off)");
    CHECK(g_fake.order[0] == 1U && g_fake.order[1] == 2U, "cutout before sleep");
    CHECK(g_fake.order_len >= 3 && g_fake.order[2] == 3U, "deep sleep LAST");
}

/* ---------------- 11. 幂等 ---------------- */
static void test_idempotent(void)
{
    printf("11. 幂等：重复闭合/断开返回 OK_ALREADY（播\"已闭合\"/\"已断开\"）\n");
    fresh();
    (void)power_apply(&g_st, POWER_ACT_ARM, true, 25.0f, 1000U);
    {
        power_result_t r = power_apply(&g_st, POWER_ACT_ARM, true, 25.0f, 2000U);
        printf("   arm twice -> %d (expect OK_ALREADY=%d)\n", (int)r, (int)POWER_OK_ALREADY);
        CHECK(r == POWER_OK_ALREADY, "second arm returns OK_ALREADY");
    }
    (void)power_apply(&g_st, POWER_ACT_DISARM, true, 25.0f, 3000U);
    {
        power_result_t r = power_apply(&g_st, POWER_ACT_DISARM, true, 25.0f, 4000U);
        CHECK(r == POWER_OK_ALREADY, "second disarm returns OK_ALREADY");
    }
    /* 电机电源幂等 */
    (void)power_apply(&g_st, POWER_ACT_MOTOR_ON, true, 25.0f, 5000U);
    {
        power_result_t r = power_apply(&g_st, POWER_ACT_MOTOR_ON, true, 25.0f, 6000U);
        CHECK(r == POWER_OK_ALREADY, "second motor_on returns OK_ALREADY");
    }
}

/* ---------------- 12. 复位 + 状态帧位 ---------------- */
static void test_reset_and_status_bits(void)
{
    link_status_payload_t st;
    power_result_t r;

    printf("12. 复位清锁定 + 状态帧 relay/motor_pwr 位（§11.1）\n");
    fresh();
    (void)power_apply(&g_st, POWER_ACT_ARM, true, 25.0f, 1000U);
    (void)power_apply(&g_st, POWER_ACT_ALARM_CUTOFF, true, 95.0f, 2000U);
    CHECK(g_st.locked == 1U, "locked before reset");

    r = power_on_reset(&g_st, 3000U);
    CHECK(r == POWER_OK, "reset ok");
    CHECK(g_st.locked == 0U, "reset clears lock");
    CHECK(g_st.estop == 0U, "reset clears estop latch");
    CHECK(g_st.relay_closed == 0U, "relay stays open after reset (§3.5)");

    memset(&st, 0, sizeof(st));
    power_fill_status_bits(&g_st, &st);
    printf("   status bits after reset: relay=%u motor=%u\n",
           (unsigned)st.relay, (unsigned)st.motor_pwr);
    CHECK(st.relay == LINK_RELAY_OPEN, "status.relay = OPEN");
    CHECK(st.motor_pwr == LINK_MOTOR_PWR_OFF, "status.motor_pwr = OFF");

    (void)power_apply(&g_st, POWER_ACT_ARM, true, 25.0f, 4000U);
    (void)power_apply(&g_st, POWER_ACT_MOTOR_ON, true, 25.0f, 4100U);
    power_fill_status_bits(&g_st, &st);
    CHECK(st.relay == LINK_RELAY_CLOSED, "status.relay = CLOSED");
    CHECK(st.motor_pwr == LINK_MOTOR_PWR_ON, "status.motor_pwr = ON");
}

/* ---------------- 13. 电机电源独立 ---------------- */
static void test_motor_independent(void)
{
    printf("13. 电机电源开关独立于继电器（§3.5 关闭移动不触发继电器）\n");
    fresh();
    (void)power_apply(&g_st, POWER_ACT_MOTOR_OFF, true, 25.0f, 1000U);
    CHECK(g_st.relay_closed == 0U, "motor_off does not close relay");
    (void)power_apply(&g_st, POWER_ACT_MOTOR_ON, true, 25.0f, 2000U);
    CHECK(g_st.relay_closed == 0U, "motor_on does not close relay");
    CHECK(g_st.motor_pwr_on == 1U, "motor power on");
    (void)power_apply(&g_st, POWER_ACT_ARM, true, 25.0f, 3000U);
    CHECK(g_st.motor_pwr_on == 1U, "arm does not change motor power");
}

/* ---------------- 14. 硬件失败 ---------------- */
static void test_hw_failure(void)
{
    printf("14. 硬件下发失败（ack 超时×3）-> REJECTED_LINK（§11.6）\n");
    fresh();
    g_fake.fail_relay = true;
    {
        power_result_t r = power_apply(&g_st, POWER_ACT_ARM, true, 25.0f, 1000U);
        printf("   arm with relay hw failure -> %d (expect REJECTED_LINK=%d)\n",
               (int)r, (int)POWER_REJECTED_LINK);
        CHECK(r == POWER_REJECTED_LINK, "relay hw failure -> REJECTED_LINK");
        CHECK(g_st.relay_closed == 0U, "state not updated on hw failure");
    }
    fresh();
    g_fake.fail_motor = true;
    {
        power_result_t r = power_apply(&g_st, POWER_ACT_MOTOR_ON, true, 25.0f, 2000U);
        CHECK(r == POWER_REJECTED_LINK, "motor hw failure -> REJECTED_LINK");
    }
}

/* ---------------- 15. 事件映射 ---------------- */
static void test_event_map(void)
{
    printf("15. 电源动作 -> 事件映射（§11.8）\n");
    CHECK(power_action_to_event(POWER_ACT_ALARM_CUTOFF, POWER_OK) == EVT_CUTOFF,
          "alarm cutoff -> EVT_CUTOFF");
    CHECK(power_action_to_event(POWER_ACT_ESTOP, POWER_OK) == EVT_CUTOFF, "estop -> EVT_CUTOFF");
    CHECK(power_action_to_event(POWER_ACT_RESET, POWER_OK) == EVT_RESET, "reset -> EVT_RESET");
    CHECK(power_action_to_event(POWER_ACT_ARM, POWER_REJECTED_LOCKED) == EVT_ALARM,
          "rejected(locked) -> EVT_ALARM");
    CHECK(power_action_to_event(POWER_ACT_ARM, POWER_REJECTED_HOT) == EVT_ALARM,
          "rejected(hot) -> EVT_ALARM");
    CHECK(power_action_to_event(POWER_ACT_ARM, POWER_REJECTED_LINK) == EVT_LINK_FAULT,
          "rejected(link) -> EVT_LINK_FAULT");
    CHECK(power_action_to_event(POWER_ACT_ARM, POWER_OK_ALREADY) == EVT_NONE,
          "already -> EVT_NONE");
}

#ifndef POWER_SELFTEST_NO_MAIN
int main(void)
{
    printf("=== 模块 05 断电保护单测 ===\n");
    power_default_config(&g_cfg);
#else
int run_power_selftest(void)
{
    power_default_config(&g_cfg);
#endif
    test_poweron_default();
    test_arm_confirm();
    test_locked_reject();
    test_hot_refuse();
    test_disarm_not_locked();
    test_alarm_cutoff_order();
    test_estop_any_state();
    test_link_fault_cutoff();
    test_shutdown_order();
    test_idempotent();
    test_reset_and_status_bits();
    test_motor_independent();
    test_hw_failure();
    test_event_map();
    printf("=== 通过 %d / 失败 %d ===\n", g_pass, g_fail);
#ifndef POWER_SELFTEST_NO_MAIN
    return g_fail == 0 ? 0 : 1;
#else
    return g_fail;
#endif
}
