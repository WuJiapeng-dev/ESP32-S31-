/**
 * @file thermal_optics.h
 * @brief 模块 02 · 3.2 MAG160 测温光学模型（普朗克曲线 LUT 生成 + 定点插值）—— 头文件
 *
 * 契约来源：《项目总起大纲》§3.2 / §11.1 / §6；提示词 02。
 *
 * 【为什么不能用参考仓库的窄表（§3.2 / §13.2 硬约束）】
 *   参考仓库 STM-ESP-MAG160 的 temp_lut 仅覆盖 raw 24000–36000（约 -7.4~53.3 ℃），
 *   高温目标会饱和夹顶。本项目 70 ℃ 报警 / 90 ℃ 断电判定**必须**用全量程曲线，
 *   故本模块按普朗克辐射模型生成 646 项 LUT（raw 覆盖 -20~150 ℃ 判定区间并留余量）。
 *
 * 【本文件不涉及具体 GPIO 引脚】
 *   MAG160 走板载 USB-A（USB Host 直连），无 GPIO 引脚；USB 引脚见 boards/cb_v1_1。
 *
 * 【纯 C，无平台依赖，可主机单测】
 */
#ifndef THERMAL_OPTICS_H
#define THERMAL_OPTICS_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ===================================================================== */
/* 1. LUT 规格（§3.2：646 项普朗克 LUT + 定点插值）                        */
/* ===================================================================== */
#define THERMAL_LUT_ENTRIES      646U     /* 全量程表项数（§3.2） */
#define THERMAL_LUT_RAW_MIN      14000U   /* 表覆盖的最小 raw（约 -35 ℃，留余量） */
/* raw 为 uint16（0–65535）。按实测模型 raw = 250.3*T + 22822，
 * 65535 对应约 170.6 ℃，已完全覆盖 §6 的 150 ℃ 判定上限。 */
#define THERMAL_LUT_RAW_MAX      65535U   /* 表覆盖的最大 raw = uint16 上界（≈170.6 ℃） */
#define THERMAL_LUT_RAW_STEP \
    (((THERMAL_LUT_RAW_MAX) - (THERMAL_LUT_RAW_MIN)) / ((THERMAL_LUT_ENTRIES) - 1U))

/* 判定区间（§6：像素温度合理范围 -20–150 ℃，NVS 可调） */
#define THERMAL_PIXEL_MIN_C      (-20.0f)
#define THERMAL_PIXEL_MAX_C      150.0f

/* 温度定点表示：0.01 ℃（int16 覆盖 -327.68~327.67 ℃） */
typedef int16_t thermal_temp_cdeg_t;
#define THERMAL_CDEG_PER_C       100

/* 默认发射率/环境温度（NVS 可改；驱动自动配置会上报） */
#define THERMAL_DEFAULT_EMISSIVITY   0.95f
#define THERMAL_DEFAULT_AMBIENT_C    25.0f

/* 每机线性标定 (a,b)：T = a * T_lut + b（§3.2 用 2–3 个已知温度点解） */
typedef struct {
    float a;        /* 默认 1.0 */
    float b;        /* 默认 0.0 */
    bool  valid;    /* 是否已标定（未标定时 valid=false，温度和报警仍可用默认 a/b） */
} thermal_cal_t;

/* ===================================================================== */
/* 2. 普朗克曲线模型                                                      */
/* ===================================================================== */

/**
 * @brief 普朗克辐射 8–14 µm 波段积分辐亮度（归一化到 300 K = 1.0）
 *
 * 传感器 raw 值与入射辐亮度近似成线性，故 raw ≈ k * L(T,ε)。
 * 本函数用简化的波段积分近似（Stefan 型 + 8–14 µm 窗权重），
 * 再由 thermal_fit_model() 用实测点求解 k / 偏移，得到 raw→T 的反查表。
 *
 * @param t_c        目标温度 ℃
 * @param emissivity 发射率 0.1–1.0
 * @param ambient_c  环境温度 ℃（用于反射环境辐射补偿）
 * @return 归一化辐亮度（相对 300 K 黑体）
 */
float thermal_planck_luminance(float t_c, float emissivity, float ambient_c);

/**
 * @brief 用若干已知温度点求解 (k, c) 使 raw = k * L(T) + c
 * @param t_c   已知温度点（℃）数组
 * @param raw   对应 raw 数组
 * @param n     点数（2–3）
 * @param k     输出斜率
 * @param c     输出偏移
 * @return true 求解成功（点数足够且 L 值有区分度）
 */
bool thermal_fit_model(const float *t_c, const uint16_t *raw, uint8_t n,
                       float *k, float *c);

/**
 * @brief 生成 raw→温度_LUT 曲线的反查表（写入调用方缓冲）
 *
 * @param lut        输出：THERMAL_LUT_ENTRIES 项，单位 0.01 ℃
 * @param k          模型斜率（thermal_fit_model 求得）
 * @param c          模型偏移
 * @param emissivity 发射率
 * @param ambient_c  环境温度
 * @return true 成功
 */
bool thermal_build_lut(thermal_temp_cdeg_t *lut, float k, float c,
                       float emissivity, float ambient_c);

/**
 * @brief raw -> 温度（0.01 ℃），LUT 线性插值（定点）
 * @param lut  已生成的 LUT（THERMAL_LUT_ENTRIES 项）
 * @param raw  原始像素值
 * @return 温度（0.01 ℃）；超出表范围时夹到表端
 */
thermal_temp_cdeg_t thermal_raw_to_cdeg(const thermal_temp_cdeg_t *lut, uint16_t raw);

/** @brief 温度 0.01 ℃ -> float ℃ */
static inline float thermal_cdeg_to_c(thermal_temp_cdeg_t v)
{
    return (float)v / (float)THERMAL_CDEG_PER_C;
}

/** @brief float ℃ -> 温度 0.01 ℃（含四舍五入） */
static inline thermal_temp_cdeg_t thermal_c_to_cdeg(float v)
{
    float scaled = v * (float)THERMAL_CDEG_PER_C;
    return (thermal_temp_cdeg_t)(scaled >= 0.0f ? (scaled + 0.5f) : (scaled - 0.5f));
}

/**
 * @brief 应用每机线性标定：T_out = a * T_lut + b
 * @note 未标定（cal->valid=false）时 a=1,b=0，直接用 LUT 结果
 */
thermal_temp_cdeg_t thermal_apply_cal(thermal_temp_cdeg_t t_lut, const thermal_cal_t *cal);

/**
 * @brief 由 2–3 个已知温度点解每机线性项 (a,b)（§3.2 / 提示词 02 任务 2）
 * @param t_ref_c   参考温度（℃）
 * @param t_meas_c  当前测量温度（℃）
 * @param n         点数
 * @param cal       输出标定
 * @return true 点数≥2 且参考值有区分度
 */
bool thermal_solve_cal(const float *t_ref_c, const float *t_meas_c, uint8_t n,
                       thermal_cal_t *cal);

/**
 * @brief 像素温度合理性检查（§6：-20–150 ℃ 过滤畸形帧）
 * @return true 合理
 */
static inline bool thermal_temp_is_valid(float t_c)
{
    return (t_c >= THERMAL_PIXEL_MIN_C) && (t_c <= THERMAL_PIXEL_MAX_C);
}

/**
 * @brief 生成一张全量程默认 LUT（模型参数用内置默认值）
 *
 * 内置默认 k/c 由 2026-12-05 实机两点实测标定得到：
 *   raw 30331 → 30.0 ℃，raw 28042 → 20.9 ℃（现场固件日志，误差 <0.1 ℃）
 * 真实每机差异用 thermal_solve_cal() 现场重标。
 */
bool thermal_build_default_lut(thermal_temp_cdeg_t *lut);

/** @brief 默认模型斜率（供 debug/网站上报） */
float thermal_default_k(void);
/** @brief 默认模型偏移 */
float thermal_default_c(void);

#ifdef __cplusplus
}
#endif

#endif /* THERMAL_OPTICS_H */
