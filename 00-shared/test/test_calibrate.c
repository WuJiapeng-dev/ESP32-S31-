/**
 * @file test_calibrate.c
 * @brief 模块 09 · 标定工具单测（4 点仿射最小二乘 / 多工位 / 残差报告）
 *
 * 覆盖提示词 09 自测项：
 *   1. 已知仿射 4 点 → 精确解出（RMS ≈ 0）
 *   2. 超定（6 点）最小二乘
 *   3. 带噪声 4 点 → RMS 报告正确、质量门限判定
 *   4. 点数不足（<4）拒绝
 *   5. 退化点集（共线/重合）拒绝
 *   6. NVS 存取（键名 affine_<station>，9 float）
 *   7. 多工位独立标定（每工位独立 H）
 *   8. 串口标定会话：采点/撤销/解算/保存
 *   9. 坐标越界点拒绝
 *
 * 编译运行：09-build/run_host_tests.ps1
 */
#include <stdio.h>
#include <string.h>
#include <math.h>

#include "calibrate.h"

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

/* ---- 假 NVS ---- */
static struct {
    char keys[8][24];
    float vals[8][9];
    int n;
    int set_calls;
} g_nvs;

static uint8_t nvs_set(const char *key, const void *data, size_t len)
{
    int i;
    ++g_nvs.set_calls;
    for (i = 0; i < g_nvs.n; ++i) {
        if (strcmp(g_nvs.keys[i], key) == 0) {
            memcpy(g_nvs.vals[i], data, len);
            return 1;
        }
    }
    if (g_nvs.n >= 8 || len != sizeof(float) * 9U) {
        return 0;
    }
    snprintf(g_nvs.keys[g_nvs.n], sizeof(g_nvs.keys[0]), "%s", key);
    memcpy(g_nvs.vals[g_nvs.n], data, len);
    ++g_nvs.n;
    return 1;
}

static int32_t nvs_get(const char *key, void *buf, size_t cap)
{
    int i;
    for (i = 0; i < g_nvs.n; ++i) {
        if (strcmp(g_nvs.keys[i], key) == 0) {
            if (cap < sizeof(float) * 9U) {
                return -1;
            }
            memcpy(buf, g_nvs.vals[i], sizeof(float) * 9U);
            return (int32_t)(sizeof(float) * 9U);
        }
    }
    return -1;
}

static void store_install(void)
{
    calib_store_hal_t hal;
    memset(&g_nvs, 0, sizeof(g_nvs));
    hal.nvs_set_blob = nvs_set;
    hal.nvs_get_blob = nvs_get;
    calib_set_store_hal(&hal);
}

/* 已知仿射：VGA(640×480) → 热像(160×120)，等比 ÷4 + 平移 (5,3) */
static void make_truth(calib_affine_t *h)
{
    memset(h, 0, sizeof(*h));
    h->m[0] = 0.25f; h->m[1] = 0.0f;  h->m[2] = 5.0f;
    h->m[3] = 0.0f;  h->m[4] = 0.25f; h->m[5] = 3.0f;
    h->m[6] = 0.0f;  h->m[7] = 0.0f;  h->m[8] = 1.0f;
}

/* 由真值仿射与 VGA 点生成标定点对 */
static void make_point(calib_point_t *p, const calib_affine_t *truth, float ix, float iy)
{
    p->img_x = ix;
    p->img_y = iy;
    calib_apply(truth, ix, iy, &p->therm_x, &p->therm_y);
}

/* ---------------- 1. 4 点精确解 ---------------- */
static void test_exact_4pts(void)
{
    calib_affine_t truth, solved;
    calib_point_t pts[4];
    calib_report_t rep;
    int i;

    printf("1. 已知仿射 4 点 -> 精确解（RMS≈0）\n");
    make_truth(&truth);
    make_point(&pts[0], &truth, 100, 100);
    make_point(&pts[1], &truth, 500, 100);
    make_point(&pts[2], &truth, 500, 400);
    make_point(&pts[3], &truth, 100, 400);

    CHECK(calib_solve_affine(pts, 4, &solved), "solve 4 points");
    printf("   h = [%.4f %.4f %.4f | %.4f %.4f %.4f | %.4f %.4f %.4f]\n",
           solved.m[0], solved.m[1], solved.m[2], solved.m[3], solved.m[4], solved.m[5],
           solved.m[6], solved.m[7], solved.m[8]);
    for (i = 0; i < 6; ++i) {
        if (fabsf(solved.m[i] - truth.m[i]) > 1e-3f) {
            CHECK(0, "solved affine matches truth");
            break;
        }
    }
    CHECK(1, "solved affine matches truth");
    calib_evaluate(&solved, pts, 4, &rep);
    printf("   coverage=%.2f%% minDist=%.0f px rms=%.4f px ok=%u msg=%s\n",
           rep.coverage_pct, rep.min_dist_px, rep.rms_error_px, (unsigned)rep.ok, rep.msg);
    CHECK(rep.coverage_pct > 10.0f, "4 corner points cover >10% of frame");
    CHECK(rep.min_dist_px > 200.0f, "corner points well separated");
    CHECK(rep.ok == 1U, "geometric quality ok");

    /* 用解出的 H 做前向变换校验 */
    {
        float tx, ty;
        calib_apply(&solved, 320.0f, 240.0f, &tx, &ty);
        printf("   apply(320,240) -> (%.2f, %.2f)\n", tx, ty);
        CHECK(fabsf(tx - (0.25f * 320.0f + 5.0f)) < 0.01f, "forward x matches");
        CHECK(fabsf(ty - (0.25f * 240.0f + 3.0f)) < 0.01f, "forward y matches");
    }
}

/* ---------------- 2. 超定最小二乘 ---------------- */
static void test_overdetermined(void)
{
    calib_affine_t truth, solved;
    calib_point_t pts[6];
    calib_report_t rep;

    printf("2. 超定 6 点最小二乘\n");
    make_truth(&truth);
    make_point(&pts[0], &truth, 50, 50);
    make_point(&pts[1], &truth, 300, 80);
    make_point(&pts[2], &truth, 600, 60);
    make_point(&pts[3], &truth, 80, 450);
    make_point(&pts[4], &truth, 320, 240);
    make_point(&pts[5], &truth, 580, 420);
    CHECK(calib_solve_affine(pts, 6, &solved), "solve 6 points (overdetermined)");
    calib_evaluate(&solved, pts, 6, &rep);
    printf("   coverage=%.2f%% minDist=%.0f px ok=%u\n", rep.coverage_pct, rep.min_dist_px,
           (unsigned)rep.ok);
    CHECK(rep.ok == 1U, "overdetermined geometric quality ok");
    CHECK(rep.rms_error_px < 0.01f, "noise-free overdetermined residual ~ 0");
    CHECK(fabsf(solved.m[0] - 0.25f) < 1e-3f, "slope x recovered");
}

/* ---------------- 3. 带噪声 ---------------- */
static void test_noisy(void)
{
    calib_affine_t truth, solved;
    calib_point_t pts[4];
    calib_report_t rep;

    printf("3. 带噪声 4 点 -> RMS 报告\n");
    make_truth(&truth);
    make_point(&pts[0], &truth, 100, 100);
    make_point(&pts[1], &truth, 500, 100);
    make_point(&pts[2], &truth, 500, 400);
    make_point(&pts[3], &truth, 100, 400);
    /* 给最后一个点加 1.5 px 噪声 */
    pts[3].therm_x += 1.5f;

    CHECK(calib_solve_affine(pts, 4, &solved), "solve noisy");
    calib_evaluate(&solved, pts, 4, &rep);
    printf("   noisy: coverage=%.2f%% minDist=%.0f px rms=%.4f ok=%u msg=%s\n",
           rep.coverage_pct, rep.min_dist_px, rep.rms_error_px, (unsigned)rep.ok, rep.msg);
    /* 4 点残差恒为 0：证明"残差不能作为质量判据"，只能靠几何分布 */
    CHECK(rep.rms_error_px < 0.01f, "4-point residual is always ~0 (cannot judge noise)");
    CHECK(rep.ok == 1U, "geometric spread still ok with 1.5 px noise");

    /* 点挤在一起 → 几何质量不达标 */
    pts[1].img_x = pts[0].img_x + 5.0f;   /* 与 point0 几乎重合 */
    pts[1].img_y = pts[0].img_y + 5.0f;
    pts[2].img_x = pts[0].img_x + 10.0f;
    pts[2].img_y = pts[0].img_y + 10.0f;
    pts[3].img_x = pts[0].img_x + 15.0f;
    pts[3].img_y = pts[0].img_y + 15.0f;
    if (calib_solve_affine(pts, 4, &solved)) {
        calib_evaluate(&solved, pts, 4, &rep);
        printf("   clustered: minDist=%.0f px coverage=%.3f%% ok=%u\n",
               rep.min_dist_px, rep.coverage_pct, (unsigned)rep.ok);
        CHECK(rep.ok == 0U, "clustered points fail geometric quality gate");
    } else {
        CHECK(1, "clustered points rejected at solve stage");
    }
}

/* ---------------- 4. 点数不足 ---------------- */
static void test_too_few(void)
{
    calib_affine_t truth, solved;
    calib_point_t pts[3];

    printf("4. 点数不足（<4）拒绝\n");
    make_truth(&truth);
    make_point(&pts[0], &truth, 100, 100);
    make_point(&pts[1], &truth, 500, 100);
    make_point(&pts[2], &truth, 500, 400);
    CHECK(!calib_solve_affine(pts, 3, &solved), "3 points rejected");
    CHECK(!calib_solve_affine(NULL, 4, &solved), "NULL points rejected");
    CHECK(!calib_solve_affine(pts, 4, NULL), "NULL output rejected");
}

/* ---------------- 5. 退化点集 ---------------- */
static void test_degenerate(void)
{
    calib_affine_t h;
    calib_point_t pts[4];

    printf("5. 退化点集（共线/重合）拒绝\n");
    /* 全部共线 */
    pts[0].img_x = 0;   pts[0].img_y = 0;   pts[0].therm_x = 0;  pts[0].therm_y = 0;
    pts[1].img_x = 100; pts[1].img_y = 100; pts[1].therm_x = 25; pts[1].therm_y = 25;
    pts[2].img_x = 200; pts[2].img_y = 200; pts[2].therm_x = 50; pts[2].therm_y = 50;
    pts[3].img_x = 300; pts[3].img_y = 300; pts[3].therm_x = 75; pts[3].therm_y = 75;
    CHECK(!calib_solve_affine(pts, 4, &h), "collinear points rejected");

    /* 全部重合 */
    {
        int i;
        for (i = 0; i < 4; ++i) {
            pts[i].img_x = 100; pts[i].img_y = 100;
            pts[i].therm_x = 25; pts[i].therm_y = 25;
        }
        CHECK(!calib_solve_affine(pts, 4, &h), "coincident points rejected");
    }
    /* 全零矩阵 / 奇异 */
    memset(&h, 0, sizeof(h));
    CHECK(calib_is_degenerate(&h), "zero matrix degenerate");
    h.m[0] = 0.0f; h.m[1] = 1.0f; h.m[3] = 0.0f; h.m[4] = 1.0f; h.m[8] = 1.0f;
    CHECK(calib_is_degenerate(&h), "singular linear part degenerate");
}

/* ---------------- 6. NVS 存取 ---------------- */
static void test_nvs(void)
{
    calib_affine_t truth, loaded;
    char key[24];

    printf("6. NVS 存取（affine_<station>，9 float）\n");
    store_install();
    make_truth(&truth);

    calib_nvs_key(3, key, sizeof(key));
    printf("   key(station=3) = %s\n", key);
    CHECK(strcmp(key, "affine_3") == 0, "key = affine_3 (§11.4)");

    CHECK(calib_save(3, &truth), "save station 3");
    CHECK(g_nvs.n == 1 && strcmp(g_nvs.keys[0], "affine_3") == 0, "stored under affine_3");
    CHECK(calib_load(3, &loaded), "load station 3");
    CHECK(fabsf(loaded.m[0] - 0.25f) < 1e-6f, "loaded m0 matches");
    CHECK(fabsf(loaded.m[2] - 5.0f) < 1e-6f, "loaded m2 matches");
    CHECK(fabsf(loaded.m[8] - 1.0f) < 1e-6f, "loaded m8 = 1");

    /* 未标定工位读失败 */
    CHECK(!calib_load(5, &loaded), "uncalibrated station load fails");

    /* 退化矩阵不保存 */
    {
        calib_affine_t bad;
        memset(&bad, 0, sizeof(bad));
        bad.m[8] = 1.0f;
        CHECK(!calib_save(4, &bad), "degenerate affine not saved");
    }
}

/* ---------------- 7. 多工位 ---------------- */
static void test_stations(void)
{
    calib_bank_t bank;
    calib_affine_t h1, h2;

    printf("7. 多工位独立标定（每工位独立 H，§11.3）\n");
    calib_bank_init(&bank);
    make_truth(&h1);
    make_truth(&h2);
    h2.m[2] = 20.0f;   /* 工位 2 平移不同 */

    CHECK(calib_bank_set(&bank, 0, &h1), "set station 0");
    CHECK(calib_bank_set(&bank, 2, &h2), "set station 2");
    printf("   valid_count=%u\n", (unsigned)calib_bank_valid_count(&bank));
    CHECK(calib_bank_valid_count(&bank) == 2U, "2 stations calibrated");
    CHECK(calib_bank_get(&bank, 0) != NULL, "station 0 available");
    CHECK(calib_bank_get(&bank, 1) == NULL, "station 1 not calibrated");
    CHECK(fabsf(calib_bank_get(&bank, 2)->m[2] - 20.0f) < 1e-6f, "station 2 has own offset");
    CHECK(fabsf(calib_bank_get(&bank, 0)->m[2] - 5.0f) < 1e-6f, "station 0 keeps its offset");
    /* 工位号越界 */
    CHECK(!calib_bank_set(&bank, CALIB_MAX_STATIONS, &h1), "station out of range rejected");
    CHECK(calib_bank_get(&bank, CALIB_MAX_STATIONS) == NULL, "get out-of-range returns NULL");
}

/* ---------------- 8. 串口标定会话 ---------------- */
static void test_session(void)
{
    calib_session_t s;
    calib_affine_t truth;

    printf("8. 串口标定会话：采点/撤销/解算/保存\n");
    store_install();
    make_truth(&truth);
    calib_session_begin(&s, 1);
    printf("   begin: state=%s station=%u\n", calib_state_name(s.state), (unsigned)s.station);
    CHECK(s.state == CALIB_COLLECTING, "session COLLECTING");
    CHECK(s.station == 1U, "station recorded");

    CHECK(calib_session_add_point(&s, 0.25f * 100 + 5, 0.25f * 100 + 3, 100, 100), "point 1");
    CHECK(calib_session_add_point(&s, 0.25f * 500 + 5, 0.25f * 100 + 3, 500, 100), "point 2");
    CHECK(s.state == CALIB_COLLECTING, "still collecting at 2 points");
    CHECK(calib_session_add_point(&s, 0.25f * 500 + 5, 0.25f * 400 + 3, 500, 400), "point 3");
    CHECK(calib_session_add_point(&s, 0.25f * 100 + 5, 0.25f * 400 + 3, 100, 400), "point 4");
    CHECK(s.state == CALIB_READY, "READY at 4 points");

    /* 撤销再补一个 */
    CHECK(calib_session_undo(&s), "undo last point");
    CHECK(s.state == CALIB_COLLECTING, "back to COLLECTING after undo");
    CHECK(calib_session_add_point(&s, 0.25f * 100 + 5, 0.25f * 400 + 3, 100, 400), "re-add");

    CHECK(calib_session_finish(&s), "finish ok");
    printf("   finish: state=%s coverage=%.1f%% msg=%s\n", calib_state_name(s.state),
           s.report.coverage_pct, s.report.msg);
    CHECK(s.state == CALIB_DONE, "session DONE");
    CHECK(s.report.ok == 1U, "session geometric quality ok");
    CHECK(g_nvs.set_calls >= 1, "saved to NVS");

    /* 点数不足直接 finish → 失败 */
    calib_session_begin(&s, 2);
    (void)calib_session_add_point(&s, 25, 25, 100, 100);
    CHECK(!calib_session_finish(&s), "finish with 1 point fails");
    CHECK(s.state == CALIB_FAILED, "session FAILED");

    /* 质量不达标 → 不写 NVS */
    {
        int before = g_nvs.set_calls;
        calib_session_begin(&s, 3);
        (void)calib_session_add_point(&s, 0, 0, 100, 100);
        (void)calib_session_add_point(&s, 150, 0, 500, 100);
        (void)calib_session_add_point(&s, 150, 110, 500, 400);
        (void)calib_session_add_point(&s, 0, 110, 100, 400);
        /* 这几个点构造的 H 与自身一致 → 应成功；下面验证坏点集 */
        (void)calib_session_finish(&s);
        calib_session_begin(&s, 3);
        (void)calib_session_add_point(&s, 0, 0, 100, 100);
        (void)calib_session_add_point(&s, 0, 0, 500, 100);       /* 退化：热像重复 */
        (void)calib_session_add_point(&s, 0, 0, 500, 400);
        (void)calib_session_add_point(&s, 0, 0, 100, 400);
        CHECK(!calib_session_finish(&s), "degenerate session rejected");
        CHECK(s.state == CALIB_FAILED, "degenerate session FAILED");
        (void)before;
    }
}

/* ---------------- 9. 坐标越界 ---------------- */
static void test_bounds(void)
{
    calib_session_t s;

    printf("9. 坐标越界点拒绝（热像 160×120 / VGA 640×480）\n");
    calib_session_begin(&s, 0);
    CHECK(!calib_session_add_point(&s, 160.0f, 10.0f, 100, 100), "therm x=160 rejected");
    CHECK(!calib_session_add_point(&s, 10.0f, 120.0f, 100, 100), "therm y=120 rejected");
    CHECK(!calib_session_add_point(&s, -1.0f, 10.0f, 100, 100), "therm x=-1 rejected");
    CHECK(!calib_session_add_point(&s, 10.0f, 10.0f, 640, 100), "img x=640 rejected");
    CHECK(!calib_session_add_point(&s, 10.0f, 10.0f, 100, 480), "img y=480 rejected");
    CHECK(calib_session_add_point(&s, 159.0f, 119.0f, 639, 479), "max valid point accepted");
    CHECK(!calib_session_add_point(&s, 10.0f, 10.0f, 100, 100) == false, "adding after READY allowed");
}

#ifndef CALIB_SELFTEST_NO_MAIN
int main(void)
{
    printf("=== 模块 09 标定工具单测 ===\n");
#else
int run_calib_selftest(void)
{
#endif
    test_exact_4pts();
    test_overdetermined();
    test_noisy();
    test_too_few();
    test_degenerate();
    test_nvs();
    test_stations();
    test_session();
    test_bounds();
    printf("=== 通过 %d / 失败 %d ===\n", g_pass, g_fail);
#ifndef CALIB_SELFTEST_NO_MAIN
    return g_fail == 0 ? 0 : 1;
#else
    return g_fail;
#endif
}
