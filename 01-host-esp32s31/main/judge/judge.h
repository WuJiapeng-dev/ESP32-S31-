/**
 * @file judge.h
 * @brief 模块 03 · 3.3 异常判定（双阈值 + 坐标匹配 + 链路故障）—— 头文件
 *
 * 契约来源：《项目总起大纲》§3.3 / §11.1 / §11.2 / §11.3 / §6；提示词 03。
 *
 * 【双阈值（§3.3 / §6）】
 *   ≥70 ℃ 持续 ≥3 s                → 正常报警路径（先播报，后断电）
 *   ≥90 ℃ 连续 2 帧（或 3 帧中 2 帧） → 立即报警 + 断电（跳过持续窗口）
 *   单帧 ≥90 ℃ 尖峰                 → 只记日志不脱扣（防单像素噪声误保护）
 *   阈值 NVS 可调：cfg/thr_warn、cfg/thr_cut
 *
 * 【坐标匹配（§11.3）】
 *   统一中间坐标系 = 热像 160×120；元件 bbox 经工位仿射 H（NVS map/affine_<工位>）换算；
 *   命中判据：bbox 外扩 2 px 内即命中；多命中取面积最小；无落入取中心距最近且 ≤8 px；
 *   否则兜底播报。
 *
 * 【链路故障（§11.2）】
 *   link_fault → 与超温同路径 ALARM → CUTOFF。
 *
 * 【本文件为纯算法 + 状态，无 GPIO/无 RTOS 依赖，可主机/真机单测】
 */
#ifndef JUDGE_H
#define JUDGE_H

#include <stdint.h>
#include <stdbool.h>

#include "contract.h"
#include "link_proto.h"
#include "event_bus.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ===================================================================== */
/* 判定参数（NVS 可调，这里为默认值；集中在结构体内，禁写死魔法数）        */
/* ===================================================================== */
typedef struct {
    float    thr_warn_c;          /* 默认 70.0（cfg/thr_warn） */
    float    thr_cut_c;           /* 默认 90.0（cfg/thr_cut） */
    uint32_t warn_duration_ms;    /* 默认 3000 */
    uint8_t  cut_consecutive;     /* 默认 2（≥90 ℃ 连续帧数） */
    int16_t  bbox_expand_px;      /* 默认 2（§11.3 外扩） */
    int16_t  nearest_max_px;      /* 默认 8（§11.3 最近距离） */
    uint8_t  station;             /* 当前工位号（NVS map/affine_<n>） */
} judge_config_t;

/** 填充默认参数（§3.3 / §11.3 / §6） */
void judge_default_config(judge_config_t *cfg);

/* ===================================================================== */
/* 判定结果                                                              */
/* ===================================================================== */
typedef enum {
    JUDGE_NONE = 0,        /* 无异常 */
    JUDGE_SPIKE_LOGGED,    /* 单帧 ≥90 ℃ 尖峰：仅记日志，不脱扣 */
    JUDGE_WARN,            /* ≥70 ℃ 持续 ≥3 s：正常报警 */
    JUDGE_CUT,             /* ≥90 ℃ 连续 2 帧：立即报警+断电 */
    JUDGE_LINK_FAULT,      /* 测温链路故障（§11.2 与超温同路径） */
} judge_result_t;

/** 命中元件（未命中时 matched=0，走兜底播报） */
typedef struct {
    uint8_t  matched;
    int32_t  item_id;
    char     ref[ELEMENT_MAP_REF_MAX];
    char     name[ELEMENT_MAP_NAME_MAX];
    uint8_t  cat;
} judge_hit_t;

/** 判定状态（每个工位独立计时） */
typedef struct {
    judge_config_t cfg;
    uint8_t  warn_active;       /* 1=≥thr_warn 计时中（比 time==0 更可靠：now_ms 可为 0） */
    uint32_t warn_start_ms;     /* ≥thr_warn 起始时刻 */
    uint8_t  cut_streak;        /* ≥thr_cut 连续帧计数 */
    uint8_t  cut_hist[3];       /* 最近 3 帧是否 ≥thr_cut（用于"3 帧中 2 帧"） */
    uint8_t  cut_hist_idx;
    uint8_t  spike_count;       /* 单帧尖峰日志计数（调试/日志用） */
    /*
     * 脱扣闩锁（集成实测新增，真机复现后添加）：
     * 触发 CUT 后置 1，此后 judge_feed 一律返回 JUDGE_NONE，直到 judge_init()
     * 或 judge_ack_cut()（复位流程）清除。
     * 理由：热像持续 ≥90 ℃ 时判定条件每帧都成立；若无闩锁，会每 ~66 ms
     * 重复触发"断电+NVS 写+快照+播报"，真机表现为报警风暴。
     */
    uint8_t  cut_latched;       /* 1=已脱扣闩锁，等待复位 */
    uint32_t frames;            /* 累计处理帧数 */
} judge_state_t;

/* ===================================================================== */
/* 热点 → 元件匹配（§11.3）                                              */
/* ===================================================================== */

/**
 * @brief 仿射矩阵 H（3×3，行优先）：OV2640 VGA 像素 → 热像 160×120 坐标
 *
 * 由 NVS map/affine_<工位号> 加载（§11.4）。未标定时为单位缩放（无效坐标）。
 */
typedef struct {
    float m[9];
    uint8_t valid;      /* 1=已加载有效仿射 */
} judge_affine_t;

/** @brief 用仿射矩阵把 VGA 点变换到热像坐标 */
void judge_affine_apply(const judge_affine_t *h, float x_img, float y_img,
                        float *x_therm, float *y_therm);

/**
 * @brief 热点命中元件（§11.3 命中判据，逐条实现）
 *
 * 判据顺序：
 *   1. 热点落入 bbox 外扩 expand_px 内 → 命中；多个命中取**面积最小**者
 *   2. 无落入 → 取 bbox 中心距最近且 **≤ nearest_max_px** 者
 *   3. 否则 → 未命中（兜底播报）
 *
 * @param map      元件地图（bbox 为 VGA 坐标）
 * @param affine   工位仿射（可为 NULL：表示 bbox 已是热像坐标，直接使用）
 * @param hx,hy    热点热像坐标（0–159 / 0–119）
 * @param expand_px 外扩像素
 * @param nearest_max_px 最近距离上限
 * @param hit      输出命中
 * @return true 命中
 */
bool judge_match_hotspot(const element_map_t *map, const judge_affine_t *affine,
                         uint16_t hx, uint16_t hy, int16_t expand_px, int16_t nearest_max_px,
                         judge_hit_t *hit);

/* ===================================================================== */
/* 判定主流程                                                            */
/* ===================================================================== */

/** @brief 初始化判定状态（清零 + 载入默认参数） */
void judge_init(judge_state_t *st);
/** @brief 设置阈值（NVS 载入后调用） */
void judge_set_config(judge_state_t *st, const judge_config_t *cfg);

/**
 * @brief 喂入一帧热点做判定（§3.3 双阈值 + 单帧尖峰）
 *
 * @param st        判定状态
 * @param hotspot   本帧热点（t_max 为最高温 ℃）
 * @param now_ms    当前毫秒（开机计时）
 * @return 判定结果
 *
 * 规则（逐条）：
 *   - t_max ≥ thr_cut：计入连续计数；连续 ≥cut_consecutive（或 3 帧中 2 帧）→ JUDGE_CUT
 *     否则若仅单帧 → JUDGE_SPIKE_LOGGED（只记日志不脱扣）
 *   - thr_warn ≤ t_max < thr_cut：开始/继续计时；持续 ≥warn_duration_ms → JUDGE_WARN
 *   - t_max < thr_warn：清零计时与连续计数
 */
judge_result_t judge_feed(judge_state_t *st, const hotspot_t *hotspot, uint32_t now_ms);

/**
 * @brief 清除脱扣闩锁（复位流程调用）
 *
 * 触发 CUT 后 judge_feed 会闩锁并持续返回 JUDGE_NONE；只有复位（长按键 /
 * 远程 reset / cmd3）才应调用本函数清除闩锁，恢复正常判定。
 * 清闩锁同时清零连续计数与计时，避免复位后立即再次脱扣。
 */
void judge_ack_cut(judge_state_t *st);

/**
 * @brief 测温链路故障判定（§11.2：无帧 >2 s / USB 掉线 → 与超温同路径）
 * @param last_frame_ms 最近有效帧时刻（0=从未收到）
 * @param now_ms        当前时刻
 * @return true 故障
 */
bool judge_link_fault(uint32_t last_frame_ms, uint32_t now_ms, uint32_t timeout_ms);

/**
 * @brief 复位后高温拒闭判定（§3.5：复位时读热像最高温，仍 ≥70 ℃ 则拒绝闭合）
 * @param t_max 当前最高温
 * @param thr_c 阈值（默认 70）
 */
static inline bool judge_refuse_arm(float t_max, float thr_c)
{
    return t_max >= thr_c;
}

/** @brief 把判定结果映射为事件总线事件 ID（§11.8） */
evt_id_t judge_result_to_event(judge_result_t r);

#ifdef __cplusplus
}
#endif

#endif /* JUDGE_H */
