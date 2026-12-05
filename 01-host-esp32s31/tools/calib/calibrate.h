/**
 * @file calibrate.h
 * @brief 模块 09 · 标定工具（4 点仿射最小二乘 + 多工位 + 残差报告）—— 头文件
 *
 * 契约来源：《项目总起大纲》§11.3 坐标与匹配规则 / §11.4 NVS 键 / §6；提示词 09。
 *
 * 【标定采集（§11.3 逐字）】
 *   4 点对（热像像素 ↔ OV2640 像素）；**最小二乘解仿射 H**（3×3）；
 *   标定工具经串口叠加十字丝，人工确认两图同一物理点，采满 4 对解算并写 NVS
 *   NVS 键：`map/affine_<工位号>`（9 个 float，3×3 行优先）
 *
 * 【坐标约定（§11.3）】
 *   统一中间坐标系 = 热像 160×120；元件地图 bbox 为 OV2640 VGA 640×480 像素；
 *   仿射 H 把 **VGA 像素 → 热像坐标**（与 03 `judge_affine_t` 一致）
 *
 * 【本模块无 GPIO 引脚】纯算法 + NVS（通过 HAL 注入），可主机/真机单测。
 */
#ifndef CALIBRATE_H
#define CALIBRATE_H

#include <stdint.h>
#include <stdbool.h>

#include "contract.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ===================================================================== */
/* 标定点与仿射（§11.3）                                                  */
/* ===================================================================== */

/** 一个标定采样点对：同一物理点在两幅图中的像素坐标 */
typedef struct {
    float therm_x;   /* 热像坐标（0–159） */
    float therm_y;   /* 热像坐标（0–119） */
    float img_x;     /* OV2640 VGA 像素（0–639） */
    float img_y;     /* OV2640 VGA 像素（0–479） */
} calib_point_t;

/** 仿射矩阵（3×3 行优先）：VGA → 热像 */
typedef struct {
    float m[9];
} calib_affine_t;

/**
 * 标定质量报告
 *
 * 注：4 点解 8 未知量自由度恰为 0，重投影残差恒为 0，**残差不能作为质量判据**。
 * 因此质量评估改用**采样点几何分布**（见 calibrate.c calib_evaluate 注释）：
 *   覆盖率（4 点围成的面积占画面比例）+ 最小点间距 + 映射范围有效性。
 */
typedef struct {
    uint8_t  points;            /* 参与解算的点数 */
    float    coverage_pct;      /* 采样点覆盖画面面积百分比（越大越稳） */
    float    min_dist_px;       /* 任意两点最小间距（VGA 像素） */
    float    rms_error_px;      /* 重投影 RMS（4 点恒为 0，仅供 >4 点参考） */
    uint8_t  ok;                /* 1=通过质量门限 */
    char     msg[96];           /* 诊断信息 */
} calib_report_t;

/* 采样点分布质量门限（NVS 可调） */
#define CALIB_MIN_POINT_DIST_PX   60.0f     /* 两点不得过近（避免重复采同一点） */
#define CALIB_MIN_COVER_RATIO      0.02f    /* 覆盖画面 ≥2%（否则外推不稳） */

/* 点数要求（§11.3：4 点对） */
#define CALIB_REQUIRED_POINTS   4U
#define CALIB_MAX_POINTS        16U



/* NVS 键（§11.4 固定：map/affine_<工位号>） */
#define CALIB_NVS_KEY_PREFIX    NVS_KEY_AFFINE_PREFIX   /* "affine_" */

/** @brief 拼 NVS 键名 "affine_<station>" */
void calib_nvs_key(uint8_t station, char *out, uint32_t cap);

/**
 * @brief 4 点（或更多）最小二乘解 3×3 仿射
 *
 * 模型： [tx ty 1]^T = H * [ix iy 1]^T
 * 未知量 9 个（令 m[8]=1 归一化则 8 个），用 ≥4 个点对最小二乘。
 *
 * @return true 解算成功（点数 ≥4 且点集不退化）
 */
bool calib_solve_affine(const calib_point_t *pts, uint8_t n, calib_affine_t *h);

/** @brief 用仿射把 VGA 点变换到热像坐标 */
void calib_apply(const calib_affine_t *h, float img_x, float img_y,
                 float *therm_x, float *therm_y);

/** @brief 重投影误差评估（写报告） */
void calib_evaluate(const calib_affine_t *h, const calib_point_t *pts, uint8_t n,
                    calib_report_t *rep);

/** @brief 是否为单位/退化矩阵（不可用） */
bool calib_is_degenerate(const calib_affine_t *h);

/* ===================================================================== */
/* NVS 存取（HAL 注入，可单测）                                          */
/* ===================================================================== */
typedef struct {
    /* 写/读 NVS blob（键见 calib_nvs_key） */
    uint8_t (*nvs_set_blob)(const char *key, const void *data, size_t len);
    int32_t (*nvs_get_blob)(const char *key, void *buf, size_t cap);
} calib_store_hal_t;

void calib_set_store_hal(const calib_store_hal_t *hal);

/** @brief 保存某工位的仿射（9 float）到 NVS map/affine_<station> */
bool calib_save(uint8_t station, const calib_affine_t *h);

/** @brief 读取某工位仿射；缺失返回 false */
bool calib_load(uint8_t station, calib_affine_t *h);

/* ===================================================================== */
/* 串口标定会话（提示词 09：叠加十字丝 + 人工确认 + 采 4 对）              */
/* ===================================================================== */
typedef enum {
    CALIB_IDLE = 0,
    CALIB_COLLECTING,   /* 正在采点（串口叠加十字丝提示） */
    CALIB_READY,        /* 已采满 4 点，待解算 */
    CALIB_DONE,         /* 已解算并保存 */
    CALIB_FAILED,
} calib_state_t;

typedef struct {
    calib_state_t state;
    uint8_t station;
    calib_point_t pts[CALIB_MAX_POINTS];
    uint8_t count;
    calib_affine_t h;
    calib_report_t report;
} calib_session_t;

/** @brief 开始某工位标定 */
void calib_session_begin(calib_session_t *s, uint8_t station);

/**
 * @brief 采一个点对（人工确认两图同一物理点后由串口命令触发）
 * @return true 采点成功（坐标在合法范围）
 */
bool calib_session_add_point(calib_session_t *s, float therm_x, float therm_y,
                             float img_x, float img_y);

/** @brief 解算（需 ≥4 点）+ 评估 + 写 NVS */
bool calib_session_finish(calib_session_t *s);

/** @brief 撤销上一个点 */
bool calib_session_undo(calib_session_t *s);

/** @brief 状态描述（串口输出用） */
const char *calib_state_name(calib_state_t st);

/* ===================================================================== */
/* 多工位（§11.3 每工位独立标定）                                         */
/* ===================================================================== */
#define CALIB_MAX_STATIONS  8U

typedef struct {
    calib_affine_t h[CALIB_MAX_STATIONS];
    uint8_t        valid[CALIB_MAX_STATIONS];
    uint8_t        count;   /* 已标定工位数 */
} calib_bank_t;

void calib_bank_init(calib_bank_t *b);
bool calib_bank_set(calib_bank_t *b, uint8_t station, const calib_affine_t *h);
const calib_affine_t *calib_bank_get(const calib_bank_t *b, uint8_t station);
uint8_t calib_bank_valid_count(const calib_bank_t *b);

#ifdef __cplusplus
}
#endif

#endif /* CALIBRATE_H */
