/**
 * @file test_thermal_optics.c
 * @brief 模块 02 · 3.2 测温光学模型主机单测
 *
 * 覆盖提示词 02 任务 7 的自测项：
 *   1. LUT 全量程覆盖 70 ℃ / 90 ℃ / 150 ℃ 判定点（**不得像参考仓库窄表那样饱和夹顶**）
 *   2. 实测点回归精度（现场 8 组 raw↔℃，误差 <0.5 ℃）
 *   3. LUT 单调递增（无局部倒序）
 *   4. 定点插值精度（相邻点间线性）
 *   5. 每机线性标定解算 (a,b) 正确
 *   6. 标定合理性护栏（斜率越界拒绝）
 *   7. 温度合理性范围（-20–150 ℃）
 *   8. 发射率影响方向正确
 *
 * 编译运行：09-build/run_host_tests.ps1
 */
#include <stdio.h>
#include <string.h>
#include <math.h>

#include "thermal_optics.h"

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

static thermal_temp_cdeg_t g_lut[THERMAL_LUT_ENTRIES];

static void test_lut_coverage(void) {
    uint16_t raw70, raw90, raw150, rawm20;
    float t70, t90, t150, tm20;
    float k = thermal_default_k();
    float c = thermal_default_c();

    printf("1. LUT 全量程覆盖（关键：70/90 ℃ 判定点不得饱和，正如参考仓库窄表那样夹顶）\n");
    /* 反推 raw（线性基准 k*T+c），再用 LUT 查回温度 */
    raw70 = (uint16_t)(k * 70.0f + c);
    raw90 = (uint16_t)(k * 90.0f + c);
    raw150 = (uint16_t)(k * 150.0f + c);
    rawm20 = (uint16_t)(k * (-20.0f) + c);

    t70 = thermal_cdeg_to_c(thermal_raw_to_cdeg(g_lut, raw70));
    t90 = thermal_cdeg_to_c(thermal_raw_to_cdeg(g_lut, raw90));
    t150 = thermal_cdeg_to_c(thermal_raw_to_cdeg(g_lut, raw150));
    tm20 = thermal_cdeg_to_c(thermal_raw_to_cdeg(g_lut, rawm20));

    printf("   raw70=%u -> %.2f C | raw90=%u -> %.2f C | raw150=%u -> %.2f C | raw-20=%u -> %.2f C\n",
           raw70, t70, raw90, t90, raw150, t150, rawm20, tm20);

    /* 关键判据：LUT 必须能区分 70/90 ℃（不饱和），且往返误差 ≤1 ℃ */
    CHECK(fabsf(t70 - 70.0f) <= 1.0f, "70 C round-trip within 1 C (not saturated)");
    CHECK(fabsf(t90 - 90.0f) <= 1.0f, "90 C round-trip within 1 C (not saturated)");
    CHECK(fabsf(t150 - 150.0f) <= 1.0f, "150 C round-trip within 1 C");
    CHECK(fabsf(tm20 - (-20.0f)) <= 1.0f, "-20 C round-trip within 1 C");
    /* 70 与 90 必须可区分（差值 >15 ℃，否则判定阈值无意义） */
    CHECK((t90 - t70) > 15.0f, "70 C and 90 C are clearly distinguishable (>15 C apart)");

    /* 与参考仓库窄表对照：其 raw 上限 36000 远低于 90 ℃ 所需 raw */
    {
        float t36k = thermal_cdeg_to_c(thermal_raw_to_cdeg(g_lut, 36000));
        printf("   [对照] raw=36000（窄表上限）-> %.1f C\n", t36k);
        CHECK(t36k < 70.0f, "raw 36000 (narrow LUT ceiling) is below 70 C");
        CHECK(raw90 > 36000, "90 C needs raw > 36000 -> narrow table cannot cover it");
    }
}

static void test_field_regression(void) {
    /* 现场实测 8 组（2026-12-05 S31 + MAG160Core 日志） */
    static const uint16_t raw[] = {30331, 28042, 30328, 28038, 30320, 28026, 30331, 28042};
    static const float truth[] = {30.0f, 20.9f, 30.0f, 20.8f, 29.9f, 20.7f, 30.0f, 20.9f};
    size_t i;
    float max_err = 0.0f;

    printf("2. 现场实测点回归（8 组 raw↔℃，误差应 <0.5 ℃）\n");
    for (i = 0; i < sizeof(raw) / sizeof(raw[0]); ++i) {
        float t = thermal_cdeg_to_c(thermal_raw_to_cdeg(g_lut, raw[i]));
        float err = fabsf(t - truth[i]);
        if (err > max_err) {
            max_err = err;
        }
    }
    printf("   max |err| = %.3f C\n", max_err);
    CHECK(max_err < 0.5f, "field points regress within 0.5 C");
}

static void test_monotonic(void) {
    uint32_t i;
    int violations = 0;
    printf("3. LUT 单调递增（%u 项）\n", (unsigned)THERMAL_LUT_ENTRIES);
    for (i = 1; i < THERMAL_LUT_ENTRIES; ++i) {
        if (g_lut[i] <= g_lut[i - 1]) {
            ++violations;
        }
    }
    CHECK(violations == 0, "LUT strictly increasing (no local inversion)");
    printf("   violations = %d\n", violations);
}

static void test_interpolation(void) {
    /* 相邻两点间必须线性：取 raw 步长中间值，应落在两端之间 */
    uint32_t idx = 300;
    uint16_t r0 = (uint16_t)(THERMAL_LUT_RAW_MIN + idx * THERMAL_LUT_RAW_STEP);
    uint16_t rm = (uint16_t)(r0 + THERMAL_LUT_RAW_STEP / 2U);
    thermal_temp_cdeg_t t0 = thermal_raw_to_cdeg(g_lut, r0);
    thermal_temp_cdeg_t tm = thermal_raw_to_cdeg(g_lut, rm);
    thermal_temp_cdeg_t t1 = thermal_raw_to_cdeg(g_lut, (uint16_t)(r0 + THERMAL_LUT_RAW_STEP));

    printf("4. 定点插值：raw %u->%d, %u->%d, %u->%d (0.01C)\n", r0, t0, rm, tm, r0 + THERMAL_LUT_RAW_STEP, t1);
    CHECK(tm > t0 && tm <= t1, "midpoint interpolated between neighbors");
}

static void test_solve_cal(void) {
    /* 假设某机实测比参考低 2 ℃，参考 25 ℃ / 80 ℃ 两点 */
    float t_ref[2] = {25.0f, 80.0f};
    float t_meas[2] = {23.0f, 78.0f};   /* 测量值整体偏低 2 */
    thermal_cal_t cal = {1.0f, 0.0f, false};
    const int k = 1;
    (void)k;

    printf("5. 每机线性标定 (a,b)\n");
    CHECK(thermal_solve_cal(t_ref, t_meas, 2, &cal), "solve cal with 2 points");
    printf("   a=%.4f b=%.4f\n", cal.a, cal.b);
    /* T_ref = a*T_meas + b → 25 = a*23+b，80 = a*78+b → a=1, b=2 */
    CHECK(fabsf(cal.a - 1.0f) < 0.01f, "slope a == 1.0");
    CHECK(fabsf(cal.b - 2.0f) < 0.1f, "offset b == +2.0 C");
    /* 应用标定后，测量 23 ℃ 应修正为 25 ℃ */
    CHECK(fabsf(thermal_cdeg_to_c(thermal_apply_cal(thermal_c_to_cdeg(23.0f), &cal)) - 25.0f) < 0.1f,
          "apply cal: measured 23 C -> 25 C");
}

static void test_cal_guard(void) {
    float t_ref[2] = {25.0f, 80.0f};
    float t_bad[2] = {25.0f, 800.0f};   /* 斜率离谱 */
    float t_flat[2] = {25.0f, 25.0f};   /* 无区分度 */
    thermal_cal_t cal = {1.0f, 0.0f, false};

    printf("6. 标定护栏\n");
    CHECK(!thermal_solve_cal(t_ref, t_bad, 2, &cal), "reject absurd slope");
    CHECK(!thermal_solve_cal(t_ref, t_flat, 2, &cal), "reject no temperature spread");
    CHECK(!thermal_solve_cal(t_ref, t_flat, 1, &cal), "reject single point");
}

static void test_valid_range(void) {
    printf("7. 温度合理性范围 -20..150 ℃（§6）\n");
    CHECK(thermal_temp_is_valid(25.0f), "25 C valid");
    CHECK(thermal_temp_is_valid(-20.0f), "-20 C valid (boundary)");
    CHECK(thermal_temp_is_valid(150.0f), "150 C valid (boundary)");
    CHECK(!thermal_temp_is_valid(-20.1f), "-20.1 C invalid");
    CHECK(!thermal_temp_is_valid(150.1f), "150.1 C invalid");
    CHECK(!thermal_temp_is_valid(-273.0f), "NAN sentinel -273 C invalid");
}

static void test_emissivity(void) {
    float l_hi, l_lo;
    printf("8. 发射率影响方向\n");
    l_hi = thermal_planck_luminance(100.0f, 0.95f, 25.0f);
    l_lo = thermal_planck_luminance(100.0f, 0.50f, 25.0f);
    printf("   L(100C, eps=0.95)=%.6f  L(100C, eps=0.50)=%.6f\n", l_hi, l_lo);
    CHECK(l_lo < l_hi, "lower emissivity -> lower luminance at same temperature");
    /* 高温时辐亮度必须随温度单调上升 */
    CHECK(thermal_planck_luminance(120.0f, 0.95f, 25.0f) >
          thermal_planck_luminance(80.0f, 0.95f, 25.0f),
          "luminance increases with temperature");
}

static void test_fit_model(void) {
    /* 用已知 k/c 生成 3 个点，再反解 */
    float t_c[3] = {20.0f, 60.0f, 100.0f};
    uint16_t raw[3];
    float k, c;
    uint8_t i;

    printf("9. 模型反解（raw = k*L(T)+c）\n");
    for (i = 0; i < 3; ++i) {
        raw[i] = (uint16_t)(thermal_default_k() * t_c[i] + thermal_default_c());
    }
    CHECK(thermal_fit_model(t_c, raw, 3, &k, &c), "fit model from 3 points");
    printf("   fitted k=%.4f c=%.2f\n", k, c);
    CHECK(isfinite(k) && isfinite(c), "fitted parameters finite");
}

#ifndef THERMAL_SELFTEST_NO_MAIN
int main(void) {
    printf("=== 模块 02 测温光学模型单测 ===\n");
    {
        int fails;
        if (!thermal_build_default_lut(g_lut)) {
            printf("  [FAIL] build default LUT\n");
            printf("=== 通过 0 / 失败 1 ===\n");
            return 1;
        }
        test_lut_coverage();
        test_field_regression();
        test_monotonic();
        test_interpolation();
        test_solve_cal();
        test_cal_guard();
        test_valid_range();
        test_emissivity();
        test_fit_model();
        printf("=== 通过 %d / 失败 %d ===\n", g_pass, g_fail);
        fails = g_fail;
        return fails == 0 ? 0 : 1;
    }
}
#else
/* 嵌入式自测入口：由 main.cpp 调用，返回失败数（0=全过） */
int run_thermal_selftest(void) {
    if (!thermal_build_default_lut(g_lut)) {
        printf("  [FAIL] build default LUT\n");
        return 1;
    }
    test_lut_coverage();
    test_field_regression();
    test_monotonic();
    test_interpolation();
    test_solve_cal();
    test_cal_guard();
    test_valid_range();
    test_emissivity();
    test_fit_model();
    printf("=== 通过 %d / 失败 %d ===\n", g_pass, g_fail);
    return g_fail;
}
#endif
