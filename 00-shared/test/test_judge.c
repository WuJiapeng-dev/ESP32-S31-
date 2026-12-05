/**
 * @file test_judge.c
 * @brief 模块 03 · 3.3 异常判定主机单测
 *
 * 覆盖提示词 03 任务 5 的自测项：
 *   1. 双阈值：≥70 ℃ 持续 ≥3 s → WARN
 *   2. ≥90 ℃ 连续 2 帧 → CUT（立即，跳过持续窗口）
 *   3. "3 帧中 2 帧" 变体 → CUT
 *   4. 单帧 ≥90 ℃ 尖峰 → 只记日志不脱扣（SPIKE_LOGGED）
 *   5. 降到 70 ℃ 以下清零计时
 *   6. 坐标匹配：命中 / 外扩 2 px / 多命中取面积最小 / 最近 ≤8 px / 兜底
 *   7. 仿射变换 H
 *   8. 链路故障判定（无帧 >2 s）
 *   9. 复位后高温拒闭（≥70 ℃）
 *  10. 阈值 NVS 可调生效
 *
 * 编译运行：09-build/run_host_tests.ps1
 */
#include <stdio.h>
#include <string.h>
#include <math.h>

#include "judge.h"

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

static hotspot_t mk_hs(float t, uint16_t x, uint16_t y, uint32_t ts)
{
    hotspot_t h;
    memset(&h, 0, sizeof(h));
    h.t_max = t;
    h.x = x;
    h.y = y;
    h.ts_ms = ts;
    h.ffc_ok = 1U;
    return h;
}

/* ---------------- 1. ≥70 ℃ 持续 3 s → WARN ---------------- */
static void test_warn_duration(void)
{
    judge_state_t st;
    hotspot_t h;
    judge_result_t r;
    int i;

    printf("1. ≥70 ℃ 持续 ≥3 s -> WARN\n");
    judge_init(&st);

    /* 2.9 s 内不得报警 */
    for (i = 0; i <= 2900; i += 100) {
        h = mk_hs(75.0f, 80, 60, (uint32_t)i);
        r = judge_feed(&st, &h, (uint32_t)i);
        if (i < 2900) {
            CHECK(r == JUDGE_NONE || r == JUDGE_SPIKE_LOGGED,
                  "no alarm before 3 s of >=70 C");
        }
    }
    /* 3.0 s 达成 → WARN */
    h = mk_hs(75.0f, 80, 60, 3000U);
    r = judge_feed(&st, &h, 3000U);
    printf("   t=3000ms t_max=75.0 -> %d (expect WARN=%d)\n", (int)r, (int)JUDGE_WARN);
    CHECK(r == JUDGE_WARN, "WARN after 3 s of >=70 C");
}

/* ---------------- 2. <70 ℃ 不报警并清零 ---------------- */
static void test_below_warn(void)
{
    judge_state_t st;
    hotspot_t h;
    int i;

    printf("2. <70 ℃ 持续不清零 / 不报警\n");
    judge_init(&st);
    for (i = 0; i <= 5000; i += 100) {
        h = mk_hs(69.0f, 80, 60, (uint32_t)i);
        CHECK(judge_feed(&st, &h, (uint32_t)i) == JUDGE_NONE, "69 C never alarms");
    }

    /* 先 70 ℃ 计时 2 s，再降到 60 ℃ 一次 -> 计时清零 */
    judge_init(&st);
    for (i = 0; i <= 2000; i += 100) {
        h = mk_hs(75.0f, 80, 60, (uint32_t)i);
        (void)judge_feed(&st, &h, (uint32_t)i);
    }
    h = mk_hs(60.0f, 80, 60, 2100U);
    (void)judge_feed(&st, &h, 2100U);
    /* 再来 2 s 的 75 ℃：总共才 2 s，不应触发（累计需 ≥3 s 连续） */
    for (i = 2200; i <= 4200; i += 100) {
        h = mk_hs(75.0f, 80, 60, (uint32_t)i);
        CHECK(judge_feed(&st, &h, (uint32_t)i) != JUDGE_WARN,
              "cool-down resets the 70 C timer");
    }
}

/* ---------------- 3. ≥90 ℃ 连续 2 帧 → CUT ---------------- */
static void test_cut_immediate(void)
{
    judge_state_t st;
    hotspot_t h;
    judge_result_t r1, r2;

    printf("3. ≥90 ℃ 连续 2 帧 -> CUT（跳过 3 s 窗口）\n");
    judge_init(&st);
    h = mk_hs(95.0f, 80, 60, 0U);
    r1 = judge_feed(&st, &h, 0U);
    h = mk_hs(95.0f, 80, 60, 66U);
    r2 = judge_feed(&st, &h, 66U);
    printf("   frame1=%d frame2=%d (expect SPIKE then CUT)\n", (int)r1, (int)r2);
    CHECK(r1 == JUDGE_SPIKE_LOGGED, "first >=90 C frame is spike-only");
    CHECK(r2 == JUDGE_CUT, "second consecutive >=90 C frame -> CUT");
}

/* ---------------- 4. 3 帧中 2 帧 ---------------- */
static void test_cut_3of2(void)
{
    judge_state_t st;
    hotspot_t h;
    judge_result_t r[3];

    printf("4. 3 帧中 2 帧 ≥90 ℃ -> CUT\n");
    judge_init(&st);
    h = mk_hs(95.0f, 80, 60, 0U);
    r[0] = judge_feed(&st, &h, 0U);          /* cut */
    h = mk_hs(50.0f, 80, 60, 66U);
    r[1] = judge_feed(&st, &h, 66U);         /* not cut */
    h = mk_hs(95.0f, 80, 60, 132U);
    r[2] = judge_feed(&st, &h, 132U);        /* cut again -> 3 帧内 2 帧 */
    printf("   r= %d %d %d\n", (int)r[0], (int)r[1], (int)r[2]);
    CHECK(r[2] == JUDGE_CUT, "2 of 3 frames >=90 C -> CUT");
}

/* ---------------- 5. 单帧尖峰只记日志 ---------------- */
static void test_single_spike(void)
{
    judge_state_t st;
    hotspot_t h;
    judge_result_t r1, r2;

    printf("5. 单帧 ≥90 ℃ 尖峰只记日志不脱扣\n");
    judge_init(&st);
    h = mk_hs(120.0f, 80, 60, 0U);
    r1 = judge_feed(&st, &h, 0U);
    h = mk_hs(40.0f, 80, 60, 66U);
    r2 = judge_feed(&st, &h, 66U);
    printf("   spike=%d next=%d spike_count=%u\n", (int)r1, (int)r2, (unsigned)st.spike_count);
    CHECK(r1 == JUDGE_SPIKE_LOGGED, "single spike -> SPIKE_LOGGED");
    CHECK(r2 != JUDGE_CUT, "spike followed by cool frame -> no CUT");
    CHECK(st.spike_count == 1U, "spike counted for logging");
}

/* ---------------- 6. 坐标匹配（§11.3） ---------------- */
/* ⚠ element_map_t 含 items[128]，约 11 KB：
 *   **绝不能放在栈上**（ESP32 默认任务栈 3.5–8 KB），也不能按值返回。
 *   实测真机 selftest 在此处触发 Stack protection fault。
 *   统一用静态存储。 */
static element_map_t g_map;

static void make_map_inplace(element_map_t *m)
{
    memset(m, 0, sizeof(*m));
    m->ver = ELEMENT_MAP_VER;
    m->img_w = ELEMENT_MAP_IMG_W;
    m->img_h = ELEMENT_MAP_IMG_H;

    /* U1：大元件（VGA 100..300 x 100..300），面积大 */
    m->items[0].id = 1;
    strcpy(m->items[0].ref, "U1");
    strcpy(m->items[0].name, "MCU");
    m->items[0].cat = ELEMENT_CAT_IC;
    m->items[0].bbox.x = 100; m->items[0].bbox.y = 100;
    m->items[0].bbox.w = 200; m->items[0].bbox.h = 200;

    /* R2：小元件（VGA 120..160 x 120..160），面积小，位于 U1 内部 */
    m->items[1].id = 2;
    strcpy(m->items[1].ref, "R2");
    strcpy(m->items[1].name, "RES");
    m->items[1].cat = ELEMENT_CAT_RESISTOR;
    m->items[1].bbox.x = 120; m->items[1].bbox.y = 120;
    m->items[1].bbox.w = 40; m->items[1].bbox.h = 40;

    /* C3：远处元件（VGA 500..560 x 400..460） */
    m->items[2].id = 3;
    strcpy(m->items[2].ref, "C3");
    strcpy(m->items[2].name, "CAP");
    m->items[2].cat = ELEMENT_CAT_CAPACITOR;
    m->items[2].bbox.x = 500; m->items[2].bbox.y = 400;
    m->items[2].bbox.w = 60; m->items[2].bbox.h = 60;

    m->count = 3U;
}

/* 单位仿射：VGA 640×480 → 热像 160×120（÷4），用于测试匹配逻辑 */
static judge_affine_t make_affine_div4(void)
{
    judge_affine_t h;
    memset(&h, 0, sizeof(h));
    h.m[0] = 0.25f; h.m[1] = 0.0f;  h.m[2] = 0.0f;
    h.m[3] = 0.0f;  h.m[4] = 0.25f; h.m[5] = 0.0f;
    h.m[6] = 0.0f;  h.m[7] = 0.0f;  h.m[8] = 1.0f;
    h.valid = 1U;
    return h;
}

static void test_match(void)
{
    element_map_t *m = &g_map;
    judge_affine_t h = make_affine_div4();
    judge_hit_t hit;
    bool ok;

    printf("6. 坐标匹配（§11.3 判据逐条）\n");
    make_map_inplace(m);

    /* 6.1 仿射：VGA(140,140) → 热像(35,35) */
    {
        float tx = 0.0f, ty = 0.0f;
        judge_affine_apply(&h, 140.0f, 140.0f, &tx, &ty);
        printf("   affine: VGA(140,140) -> thermal(%.2f,%.2f)\n", tx, ty);
        CHECK(fabsf(tx - 35.0f) < 0.01f && fabsf(ty - 35.0f) < 0.01f, "affine div4 maps correctly");
    }

    /* 6.2 落在 R2 内（VGA 140,140 → 热像 35,35）→ 应命中 R2（面积最小） */
    ok = judge_match_hotspot(m, &h, 35, 35, MATCH_BBOX_EXPAND_PX, MATCH_NEAREST_MAX_PX, &hit);
    printf("   6.2 hit at thermal(35,35) -> %s %s\n", ok ? "HIT" : "MISS", hit.ref);
    CHECK(ok, "hotspot inside small item hits");
    CHECK(strcmp(hit.ref, "R2") == 0, "multi-hit picks smallest area (R2 not U1)");

    /* 6.3 外扩 2 px：R2 热像范围 x 30..40,y 30..40；热点 42（+2）应命中 R2 */
    ok = judge_match_hotspot(m, &h, 42, 35, MATCH_BBOX_EXPAND_PX, MATCH_NEAREST_MAX_PX, &hit);
    printf("   6.3 hit at thermal(42,35) expand=2 -> %s %s\n", ok ? "HIT" : "MISS", hit.ref);
    CHECK(ok && strcmp(hit.ref, "R2") == 0, "bbox expand 2 px hits R2");

    /* 6.4 超出外扩：热点 43（+3）在 R2 外扩外，但仍在 U1 内 → 命中 U1 */
    ok = judge_match_hotspot(m, &h, 43, 35, MATCH_BBOX_EXPAND_PX, MATCH_NEAREST_MAX_PX, &hit);
    printf("   6.4 hit at thermal(43,35) -> %s %s\n", ok ? "HIT" : "MISS", hit.ref);
    CHECK(ok && strcmp(hit.ref, "U1") == 0, "outside R2 expand falls back to U1");

    /* 6.5 最近判据：C3 热像范围 x 125..140,y 100..115；热点 142（距中心 ~2）
     *     应命中 C3（无 bbox 落入，靠最近 ≤8 px） */
    ok = judge_match_hotspot(m, &h, 142, 107, MATCH_BBOX_EXPAND_PX, MATCH_NEAREST_MAX_PX, &hit);
    printf("   6.5 hit at thermal(142,107) -> %s %s\n", ok ? "HIT" : "MISS", hit.ref);
    CHECK(ok && strcmp(hit.ref, "C3") == 0, "nearest within 8 px hits C3");

    /* 6.6 兜底：热点远离所有元件（热像 5,5）→ 未命中 */
    ok = judge_match_hotspot(m, &h, 5, 5, MATCH_BBOX_EXPAND_PX, MATCH_NEAREST_MAX_PX, &hit);
    printf("   6.6 hit at thermal(5,5) -> %s (expect MISS)\n", ok ? "HIT" : "MISS");
    CHECK(!ok, "far hotspot -> no match (fallback broadcast)");
    CHECK(hit.matched == 0U, "unmatched hit has matched=0");

    /* 6.7 空地图 → 未命中 */
    {
        /* 空地图：复用静态缓冲并清零（避免栈上 11 KB） */
        element_map_t *empty = &g_map;
        memset(empty, 0, sizeof(*empty));
        empty->ver = ELEMENT_MAP_VER;
        empty->count = 0U;
        CHECK(!judge_match_hotspot(empty, &h, 35, 35, 2, 8, &hit), "empty map -> no match");
    }
}

/* ---------------- 7. 链路故障 ---------------- */
static void test_link_fault(void)
{
    printf("7. 测温链路故障（无帧 >2 s）\n");
    CHECK(!judge_link_fault(1000U, 2999U, THERMAL_FRAME_TIMEOUT_MS), "1999 ms -> healthy");
    CHECK(judge_link_fault(1000U, 3000U, THERMAL_FRAME_TIMEOUT_MS), "2000 ms -> fault");
    CHECK(judge_link_fault(1000U, 5000U, THERMAL_FRAME_TIMEOUT_MS), "4000 ms -> fault");
    CHECK(!judge_link_fault(0U, 1000U, THERMAL_FRAME_TIMEOUT_MS), "never received, <timeout -> not yet");
    CHECK(judge_link_fault(0U, 2500U, THERMAL_FRAME_TIMEOUT_MS), "never received, >=timeout -> fault");
}

/* ---------------- 8. 复位后高温拒闭 ---------------- */
static void test_refuse_arm(void)
{
    printf("8. 复位后高温拒闭（§3.5 ≥70 ℃）\n");
    CHECK(judge_refuse_arm(75.0f, JUDGE_THR_WARN_C), "75 C -> refuse arm");
    CHECK(judge_refuse_arm(70.0f, JUDGE_THR_WARN_C), "70 C (boundary) -> refuse arm");
    CHECK(!judge_refuse_arm(69.9f, JUDGE_THR_WARN_C), "69.9 C -> allow arm");
    CHECK(!judge_refuse_arm(25.0f, JUDGE_THR_WARN_C), "25 C -> allow arm");
}

/* ---------------- 9. 阈值 NVS 可调 ---------------- */
static void test_threshold_config(void)
{
    judge_state_t st;
    judge_config_t cfg;
    hotspot_t h;
    int i;

    printf("9. 阈值 NVS 可调即时生效\n");
    judge_init(&st);
    judge_default_config(&cfg);
    cfg.thr_warn_c = 50.0f;        /* 调低报警阈值 */
    cfg.warn_duration_ms = 1000U;  /* 缩短持续时间 */
    judge_set_config(&st, &cfg);

    for (i = 0; i <= 1000; i += 100) {
        h = mk_hs(55.0f, 80, 60, (uint32_t)i);
        if (i == 1000) {
            CHECK(judge_feed(&st, &h, 1000U) == JUDGE_WARN, "custom 50 C/1 s threshold fires");
        } else {
            (void)judge_feed(&st, &h, (uint32_t)i);
        }
    }

    /* 默认 70 ℃ 阈值下 55 ℃ 不应报警（对照组） */
    {
        judge_state_t st2;
        judge_init(&st2);
        for (i = 0; i <= 5000; i += 100) {
            h = mk_hs(55.0f, 80, 60, (uint32_t)i);
            CHECK(judge_feed(&st2, &h, (uint32_t)i) != JUDGE_WARN,
                  "default 70 C threshold: 55 C never alarms");
        }
    }
}

/* ---------------- 10. 事件映射 ---------------- */
static void test_event_mapping(void)
{
    printf("10. 判定结果 -> 事件总线映射（§11.8）\n");
    CHECK(judge_result_to_event(JUDGE_WARN) == EVT_ALARM, "WARN -> EVT_ALARM");
    CHECK(judge_result_to_event(JUDGE_CUT) == EVT_ALARM, "CUT -> EVT_ALARM");
    CHECK(judge_result_to_event(JUDGE_LINK_FAULT) == EVT_ALARM, "LINK_FAULT -> EVT_ALARM");
    CHECK(judge_result_to_event(JUDGE_SPIKE_LOGGED) == EVT_LOG_REC, "SPIKE -> EVT_LOG_REC");
    CHECK(judge_result_to_event(JUDGE_NONE) == EVT_NONE, "NONE -> EVT_NONE");
}

/* ===================================================================== */
/* 11. 脱扣闩锁（集成实测新增）：CUT 后不再重复判定，复位后恢复            */
/* ===================================================================== */
static void test_cut_latch(void)
{
    judge_state_t st;
    hotspot_t hs;
    judge_result_t r;
    int i;

    printf("11. 脱扣闩锁：CUT 后返回 NONE，直到 judge_ack_cut 复位\n");
    judge_init(&st);
    memset(&hs, 0, sizeof(hs));
    hs.t_max = 95.0f;
    hs.x = 80; hs.y = 60;

    /* 连续 2 帧 ≥90 → CUT */
    r = judge_feed(&st, &hs, 0);
    CHECK(r != JUDGE_CUT, "frame 1 not yet CUT");
    r = judge_feed(&st, &hs, 100);
    CHECK(r == JUDGE_CUT, "frame 2 -> CUT");
    CHECK(st.cut_latched == 1U, "latch set after CUT");

    /* 闩锁后持续高温：必须返回 NONE，不能反复 CUT（报警风暴修复） */
    {
        int cut_count = 0;
        for (i = 0; i < 100; ++i) {
            r = judge_feed(&st, &hs, (uint32_t)(200 + i * 66));
            if (r == JUDGE_CUT) {
                ++cut_count;
            }
        }
        printf("   after latch: 100 frames -> CUT count=%d (expect 0)\n", cut_count);
        CHECK(cut_count == 0, "no repeated CUT while latched");
    }

    /* 复位清闩锁 → 可再次判定 */
    judge_ack_cut(&st);
    CHECK(st.cut_latched == 0U, "latch cleared by judge_ack_cut");
    CHECK(st.cut_streak == 0U, "streak cleared by judge_ack_cut");
    r = judge_feed(&st, &hs, 8000);
    CHECK(r != JUDGE_CUT, "after reset, first frame not immediately CUT");
    r = judge_feed(&st, &hs, 8100);
    CHECK(r == JUDGE_CUT, "after reset, can CUT again (protection not lost)");

    /* 温度降下来后复位，不应立即 CUT */
    judge_init(&st);
    hs.t_max = 30.0f;
    for (i = 0; i < 10; ++i) {
        r = judge_feed(&st, &hs, (uint32_t)(i * 100));
        CHECK(r == JUDGE_NONE, "cool temperature never CUTs");
    }
    CHECK(st.cut_latched == 0U, "no latch at normal temperature");
}
#ifndef JUDGE_SELFTEST_NO_MAIN
int main(void)
{
    printf("=== 模块 03 异常判定单测 ===\n");
    test_warn_duration();
    test_below_warn();
    test_cut_immediate();
    test_cut_3of2();
    test_single_spike();
    test_match();
    test_link_fault();
    test_refuse_arm();
    test_threshold_config();
    test_event_mapping();
    test_cut_latch();
    printf("=== 通过 %d / 失败 %d ===\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
#else
/* 嵌入式自测入口：由 main.cpp 调用，返回失败数（0=全过） */
int run_judge_selftest(void)
{
    test_warn_duration();
    test_below_warn();
    test_cut_immediate();
    test_cut_3of2();
    test_single_spike();
    test_match();
    test_link_fault();
    test_refuse_arm();
    test_threshold_config();
    test_event_mapping();
    test_cut_latch();
    printf("=== 通过 %d / 失败 %d ===\n", g_pass, g_fail);
    return g_fail;
}
#endif
