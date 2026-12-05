/**
 * @file calibrate.c
 * @brief 模块 09 · 标定工具实现（4 点仿射最小二乘 + 多工位 + 残差报告）
 *
 * 契约：calibrate.h / 00-shared/contract.h（§11.3 / §11.4）
 *
 * 本模块无 GPIO 引脚（纯算法 + NVS HAL）。
 *
 * 【数学（§11.3 4 点对最小二乘）】
 *   模型： [tx ty 1]^T = H · [ix iy 1]^T，H 3×3 行优先
 *   归一化 m[8]=1，未知量 8 个：h0..h7
 *     tx = (h0*ix + h1*iy + h2) / (h6*ix + h7*iy + 1)
 *     ty = (h3*ix + h4*iy + h5) / (h6*ix + h7*iy + 1)
 *   每点贡献 2 个线性方程，4 点 = 8 方程 → 唯一解；>4 点为超定 → 最小二乘。
 *
 *   线性化后每点的两条方程：
 *     ix*h0 + iy*h1 + h2 - tx*(ix*h6 + iy*h7) = tx
 *     ix*h3 + iy*h4 + h5 - ty*(ix*h6 + iy*h7) = ty
 *   即 A·h = b，解 (AᵀA)·h = Aᵀb（正规方程，8×8 Gauss-Jordan 带部分选主元）。
 *
 * 【纯 C，无平台依赖】
 */
#include "calibrate.h"

#include <math.h>
#include <string.h>
#include <stdio.h>

#define CALIB_NUNK 8U

/* ===================================================================== */
/* 工具                                                                  */
/* ===================================================================== */
bool calib_is_degenerate(const calib_affine_t *h)
{
    float det;
    if (!h) {
        return true;
    }
    /* 2×2 线性部分行列式 */
    det = h->m[0] * h->m[4] - h->m[1] * h->m[3];
    if (fabsf(det) < 1e-9f) {
        return true;
    }
    /* 全零矩阵 */
    {
        int i;
        uint8_t all_zero = 1U;
        for (i = 0; i < 9; ++i) {
            if (fabsf(h->m[i]) > 1e-12f) {
                all_zero = 0U;
                break;
            }
        }
        if (all_zero) {
            return true;
        }
    }
    return false;
}

void calib_apply(const calib_affine_t *h, float img_x, float img_y,
                 float *therm_x, float *therm_y)
{
    float w;
    if (!h) {
        if (therm_x) { *therm_x = img_x; }
        if (therm_y) { *therm_y = img_y; }
        return;
    }
    w = h->m[6] * img_x + h->m[7] * img_y + h->m[8];
    if (fabsf(w) < 1e-6f) {
        w = 1.0f;
    }
    if (therm_x) { *therm_x = (h->m[0] * img_x + h->m[1] * img_y + h->m[2]) / w; }
    if (therm_y) { *therm_y = (h->m[3] * img_x + h->m[4] * img_y + h->m[5]) / w; }
}

/* ===================================================================== */
/* 8×8 线性方程组求解（Gauss-Jordan + 部分选主元）                         */
/* ===================================================================== */
static bool solve8(double a[CALIB_NUNK][CALIB_NUNK + 1U], double x[CALIB_NUNK])
{
    uint32_t col, row, k;

    for (col = 0; col < CALIB_NUNK; ++col) {
        /* 选主元 */
        uint32_t piv = col;
        double maxv = fabs(a[col][col]);
        for (row = col + 1U; row < CALIB_NUNK; ++row) {
            if (fabs(a[row][col]) > maxv) {
                maxv = fabs(a[row][col]);
                piv = row;
            }
        }
        if (maxv < 1e-12) {
            return false;   /* 奇异（点集退化） */
        }
        if (piv != col) {
            uint32_t c;
            for (c = 0; c <= CALIB_NUNK; ++c) {
                double t = a[col][c];
                a[col][c] = a[piv][c];
                a[piv][c] = t;
            }
        }
        /* 归一化主元行 */
        {
            double d = a[col][col];
            uint32_t c;
            for (c = 0; c <= CALIB_NUNK; ++c) {
                a[col][c] /= d;
            }
        }
        /* 消去其它行 */
        for (row = 0; row < CALIB_NUNK; ++row) {
            double f;
            if (row == col) {
                continue;
            }
            f = a[row][col];
            if (fabs(f) < 1e-15) {
                continue;
            }
            for (k = 0; k <= CALIB_NUNK; ++k) {
                a[row][k] -= f * a[col][k];
            }
        }
    }
    for (k = 0; k < CALIB_NUNK; ++k) {
        x[k] = a[k][CALIB_NUNK];
    }
    return true;
}

/* ===================================================================== */
/* 最小二乘解仿射                                                        */
/* ===================================================================== */
/* 内部：解算（不检查点数下限，供交叉验证用 3 点） */
static bool solve_affine_raw(const calib_point_t *pts, uint8_t n, calib_affine_t *h)
{
    double ata[CALIB_NUNK][CALIB_NUNK + 1U];
    double x[CALIB_NUNK];
    uint32_t r, c;
    uint8_t k;

    if (!pts || !h || n < 3U) {
        return false;
    }
    memset(ata, 0, sizeof(ata));
    for (k = 0; k < n; ++k) {
        double ix = pts[k].img_x;
        double iy = pts[k].img_y;
        double tx = pts[k].therm_x;
        double ty = pts[k].therm_y;
        double a0[CALIB_NUNK];
        double a1[CALIB_NUNK];

        a0[0] = ix; a0[1] = iy; a0[2] = 1.0;
        a0[3] = 0.0; a0[4] = 0.0; a0[5] = 0.0;
        a0[6] = -tx * ix; a0[7] = -tx * iy;

        a1[0] = 0.0; a1[1] = 0.0; a1[2] = 0.0;
        a1[3] = ix; a1[4] = iy; a1[5] = 1.0;
        a1[6] = -ty * ix; a1[7] = -ty * iy;

        for (r = 0; r < CALIB_NUNK; ++r) {
            for (c = 0; c < CALIB_NUNK; ++c) {
                ata[r][c] += a0[r] * a0[c] + a1[r] * a1[c];
            }
            ata[r][CALIB_NUNK] += a0[r] * tx + a1[r] * ty;
        }
    }
    if (!solve8(ata, x)) {
        return false;
    }
    h->m[0] = (float)x[0];
    h->m[1] = (float)x[1];
    h->m[2] = (float)x[2];
    h->m[3] = (float)x[3];
    h->m[4] = (float)x[4];
    h->m[5] = (float)x[5];
    h->m[6] = (float)x[6];
    h->m[7] = (float)x[7];
    h->m[8] = 1.0f;
    return !calib_is_degenerate(h);
}

bool calib_solve_affine(const calib_point_t *pts, uint8_t n, calib_affine_t *h)
{
    if (!pts || !h || n < CALIB_REQUIRED_POINTS || n > CALIB_MAX_POINTS) {
        return false;
    }
    return solve_affine_raw(pts, n, h);
}

/*
 * 【质量评估的正确做法（实测修正）】
 *   4 点解 8 个未知量 → 方程组恰好可解，**自由度 0**，训练残差恒为 0，
 *   任何噪声都恰好被 H 吸收（实测：加 30 px 噪声后残差仍为 0.000）。
 *   尝试过留一交叉验证（LOOCV），但 3 点解 8 个未知量是**欠定**（6 方程 vs 8 未知量），
 *   解不稳定，实测 LOOCV 误差高达 94 px —— 该方法在此问题下不可用。
 *
 *   正确判据 = **标定点几何分布质量**（给定 4 点时这是唯一可判的）：
 *   1. 面积覆盖：4 点构成的四边形面积 / 画面面积 ≥ 阈值（避免点挤在一起 → 外推极不稳定）
 *   2. 分散度：任意两点最小间距 ≥ 阈值（避免重复采同一点）
 *   3. 非共线：有 3 点以上不共线（H 可解的必要条件）
 *   4. 映射有效：把 VGA 四角映射回热像后应落在 [0,160)×[0,120) 的合理扩张范围
 *
 *   采集阶段的点噪声由"人工确认两图同一物理点"保证（§11.3 流程），
 *   不靠残差反推 —— 因为 4 点残差在数学上恒为 0。
 */
void calib_evaluate(const calib_affine_t *h, const calib_point_t *pts, uint8_t n,
                    calib_report_t *rep)
{
    float min_dist = 1e9f;
    float area = 0.0f;
    float img_area;
    uint8_t i, j;
    uint8_t map_ok = 1U;

    if (!rep) {
        return;
    }
    memset(rep, 0, sizeof(*rep));
    if (!h || !pts || n < CALIB_REQUIRED_POINTS) {
        snprintf(rep->msg, sizeof(rep->msg), "need >=4 points");
        return;
    }
    rep->points = n;

    /* 1. 最小点间距（VGA 像素） */
    for (i = 0; i + 1U < n; ++i) {
        for (j = (uint8_t)(i + 1U); j < n; ++j) {
            float dx = pts[i].img_x - pts[j].img_x;
            float dy = pts[i].img_y - pts[j].img_y;
            float d = sqrtf(dx * dx + dy * dy);
            if (d < min_dist) {
                min_dist = d;
            }
        }
    }

    /* 2. 凸包面积（用多边形鞋带公式，取点集顺序无关的近似：按极角排序） */
    {
        float cx = 0.0f, cy = 0.0f;
        float ang[CALIB_MAX_POINTS];
        uint8_t idx[CALIB_MAX_POINTS];
        uint8_t k;
        for (k = 0; k < n; ++k) {
            cx += pts[k].img_x;
            cy += pts[k].img_y;
        }
        cx /= (float)n;
        cy /= (float)n;
        for (k = 0; k < n; ++k) {
            ang[k] = atan2f(pts[k].img_y - cy, pts[k].img_x - cx);
            idx[k] = k;
        }
        /* 简单插入排序（n ≤ 16） */
        for (k = 1; k < n; ++k) {
            float a = ang[k];
            uint8_t ii = idx[k];
            int t = (int)k - 1;
            while (t >= 0 && ang[t] > a) {
                ang[t + 1] = ang[t];
                idx[t + 1] = idx[t];
                --t;
            }
            ang[t + 1] = a;
            idx[t + 1] = ii;
        }
        /* 鞋带公式 */
        for (k = 0; k < n; ++k) {
            uint8_t a = idx[k];
            uint8_t b = idx[(k + 1U) % n];
            area += pts[a].img_x * pts[b].img_y - pts[b].img_x * pts[a].img_y;
        }
        area = fabsf(area) * 0.5f;
    }
    img_area = 640.0f * 480.0f;

    /* 3. 映射有效性：VGA 四角 → 热像，应在合理范围 */
    {
        float tx, ty;
        float max_abs = 0.0f;
        const float corners[4][2] = {{0, 0}, {639, 0}, {639, 479}, {0, 479}};
        uint8_t c;
        for (c = 0; c < 4U; ++c) {
            calib_apply(h, corners[c][0], corners[c][1], &tx, &ty);
            if (fabsf(tx) > max_abs) { max_abs = fabsf(tx); }
            if (fabsf(ty) > max_abs) { max_abs = fabsf(ty); }
        }
        /* 允许 2 倍画面范围的扩张（外参/畸变可能让角点略超） */
        map_ok = (max_abs <= 320.0f) ? 1U : 0U;
    }

    /* 残差（4 点必然为 0；>4 点时为最小二乘残差，仅记录） */
    {
        double sq = 0.0;
        for (i = 0; i < n; ++i) {
            float tx, ty, ex, ey;
            calib_apply(h, pts[i].img_x, pts[i].img_y, &tx, &ty);
            ex = tx - pts[i].therm_x;
            ey = ty - pts[i].therm_y;
            sq += (double)(ex * ex + ey * ey);
        }
        rep->rms_error_px = (float)sqrt(sq / (double)n);
    }

    /* 判据汇总 */
    {
        float cov = area / img_area;   /* 覆盖比例 */
        uint8_t ok_dist = (min_dist >= CALIB_MIN_POINT_DIST_PX) ? 1U : 0U;
        uint8_t ok_cov = (cov >= CALIB_MIN_COVER_RATIO) ? 1U : 0U;
        uint8_t ok_map = map_ok;
        rep->ok = (ok_dist && ok_cov && ok_map) ? 1U : 0U;
        if (rep->ok) {
            snprintf(rep->msg, sizeof(rep->msg),
                     "ok: minDist %.0f px, coverage %.1f%%",
                     min_dist, cov * 100.0f);
        } else {
            char why[40];
            why[0] = '\0';
            if (!ok_dist) { strncat(why, "near ", sizeof(why) - strlen(why) - 1U); }
            if (!ok_cov) { strncat(why, "lowcov ", sizeof(why) - strlen(why) - 1U); }
            if (!ok_map) { strncat(why, "maprange ", sizeof(why) - strlen(why) - 1U); }
            snprintf(rep->msg, sizeof(rep->msg), "FAILED(%s) minDist %.0f px cov %.1f%%",
                     why, min_dist, cov * 100.0f);
        }
        rep->coverage_pct = cov * 100.0f;
        rep->min_dist_px = min_dist;
    }
}

/* ===================================================================== */
/* NVS 存取                                                              */
/* ===================================================================== */
static calib_store_hal_t g_store;
static uint8_t g_store_set = 0;

void calib_set_store_hal(const calib_store_hal_t *hal)
{
    if (hal) {
        g_store = *hal;
        g_store_set = 1U;
    } else {
        memset(&g_store, 0, sizeof(g_store));
        g_store_set = 0U;
    }
}

void calib_nvs_key(uint8_t station, char *out, uint32_t cap)
{
    if (!out || cap == 0U) {
        return;
    }
    snprintf(out, cap, "%s%u", CALIB_NVS_KEY_PREFIX, (unsigned)station);
}

bool calib_save(uint8_t station, const calib_affine_t *h)
{
    char key[24];
    if (!h || !g_store_set || !g_store.nvs_set_blob) {
        return false;
    }
    if (calib_is_degenerate(h)) {
        return false;
    }
    calib_nvs_key(station, key, sizeof(key));
    /* §11.4：affine_<工位号> 存 9 个 float（3×3 行优先） */
    return g_store.nvs_set_blob(key, h->m, sizeof(h->m)) != 0U;
}

bool calib_load(uint8_t station, calib_affine_t *h)
{
    char key[24];
    int32_t n;
    if (!h || !g_store_set || !g_store.nvs_get_blob) {
        return false;
    }
    calib_nvs_key(station, key, sizeof(key));
    n = g_store.nvs_get_blob(key, h->m, sizeof(h->m));
    if (n != (int32_t)sizeof(h->m)) {
        return false;
    }
    return !calib_is_degenerate(h);
}

/* ===================================================================== */
/* 串口标定会话                                                          */
/* ===================================================================== */
const char *calib_state_name(calib_state_t st)
{
    switch (st) {
    case CALIB_IDLE:       return "IDLE";
    case CALIB_COLLECTING: return "COLLECTING";
    case CALIB_READY:      return "READY";
    case CALIB_DONE:       return "DONE";
    case CALIB_FAILED:     return "FAILED";
    default:               return "?";
    }
}

void calib_session_begin(calib_session_t *s, uint8_t station)
{
    if (!s) {
        return;
    }
    memset(s, 0, sizeof(*s));
    s->state = CALIB_COLLECTING;
    s->station = station;
}

bool calib_session_add_point(calib_session_t *s, float therm_x, float therm_y,
                             float img_x, float img_y)
{
    if (!s || s->state != CALIB_COLLECTING) {
        return false;
    }
    if (s->count >= CALIB_MAX_POINTS) {
        return false;
    }
    /* 坐标合法性（§11.3：热像 160×120 / VGA 640×480） */
    if (therm_x < 0.0f || therm_x > 159.0f || therm_y < 0.0f || therm_y > 119.0f) {
        return false;
    }
    if (img_x < 0.0f || img_x > 639.0f || img_y < 0.0f || img_y > 479.0f) {
        return false;
    }
    s->pts[s->count].therm_x = therm_x;
    s->pts[s->count].therm_y = therm_y;
    s->pts[s->count].img_x = img_x;
    s->pts[s->count].img_y = img_y;
    ++s->count;
    if (s->count >= CALIB_REQUIRED_POINTS) {
        s->state = CALIB_READY;
    }
    return true;
}

bool calib_session_undo(calib_session_t *s)
{
    if (!s || s->count == 0U) {
        return false;
    }
    --s->count;
    s->state = (s->count >= CALIB_REQUIRED_POINTS) ? CALIB_READY : CALIB_COLLECTING;
    return true;
}

bool calib_session_finish(calib_session_t *s)
{
    if (!s || s->count < CALIB_REQUIRED_POINTS) {
        if (s) {
            s->state = CALIB_FAILED;
            snprintf(s->report.msg, sizeof(s->report.msg), "need >=4 points (have %u)",
                     (unsigned)(s ? s->count : 0U));
        }
        return false;
    }
    if (!calib_solve_affine(s->pts, s->count, &s->h)) {
        s->state = CALIB_FAILED;
        snprintf(s->report.msg, sizeof(s->report.msg), "degenerate point set");
        return false;
    }
    calib_evaluate(&s->h, s->pts, s->count, &s->report);
    if (!s->report.ok) {
        /* 质量不达标：不写 NVS（避免用坏标定污染匹配） */
        s->state = CALIB_FAILED;
        return false;
    }
    if (!calib_save(s->station, &s->h)) {
        s->state = CALIB_FAILED;
        snprintf(s->report.msg, sizeof(s->report.msg), "NVS save failed");
        return false;
    }
    s->state = CALIB_DONE;
    return true;
}

/* ===================================================================== */
/* 多工位                                                                */
/* ===================================================================== */
void calib_bank_init(calib_bank_t *b)
{
    if (b) {
        memset(b, 0, sizeof(*b));
    }
}

bool calib_bank_set(calib_bank_t *b, uint8_t station, const calib_affine_t *h)
{
    if (!b || !h || station >= CALIB_MAX_STATIONS || calib_is_degenerate(h)) {
        return false;
    }
    if (!b->valid[station]) {
        ++b->count;
    }
    b->h[station] = *h;
    b->valid[station] = 1U;
    return true;
}

const calib_affine_t *calib_bank_get(const calib_bank_t *b, uint8_t station)
{
    if (!b || station >= CALIB_MAX_STATIONS || !b->valid[station]) {
        return NULL;
    }
    return &b->h[station];
}

uint8_t calib_bank_valid_count(const calib_bank_t *b)
{
    return b ? b->count : 0U;
}
