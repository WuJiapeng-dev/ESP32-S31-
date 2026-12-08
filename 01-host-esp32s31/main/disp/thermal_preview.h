#ifndef __THERMAL_PREVIEW_H
#define __THERMAL_PREVIEW_H

#include "esp_err.h"
#include <stdbool.h>
#include <stdint.h>

/* ============================================================================
 * MAG160Core 热成像 → ESP32-S31 → STM32F103（SPI 逐行送 8bit 伪彩索引）
 *
 * 来源：开源参考实现 llc-5/STM-ESP-MAG160 的 thermal_preview.c（原样移植）
 *   - 数据源：MAG160Core USB Bulk 取流（160×120 / 16bit raw）
 *   - 测温  ：temp_lut.h 双线性查表 T(raw, fpa)，单位 0.01℃
 *   - 校正  ：上电 FFC（参考帧均值 s_ffc_ref_mean）→ s_corr
 *   - 输出  ：160×120 的 256 色伪彩索引，SPI 逐行发给 STM32
 *   - 坏点  ：th_find_extremes() 用 9 邻域均值 + DIFF_LIMIT 剔除孤立坏点，并裁边 14 px
 *
 * 与参考版的差异（仅本工程集成所需）：
 *   1. 增加 th_get_hotspot() / th_get_stats() 对外只读 API，
 *      供本工程的判温模块（judge）与保护链读取热点温度，不改变原算法。
 *   2. thermal_run() 保持原语义（无限循环），由 app_main 放进独立任务运行。
 * ========================================================================== */

/** 热像热点快照（本工程集成新增，只读） */
typedef struct {
    bool     valid;      /* 是否已有有效帧 */
    int32_t  t_max_mc;   /* 最高温，0.01℃（毫摄氏度） */
    int32_t  t_min_mc;   /* 最低温，0.01℃ */
    uint16_t x;          /* 最高温坐标（160×120 源坐标系） */
    uint16_t y;
    uint32_t frames;     /* 累计有效帧数 */
    uint32_t fps_x10;    /* 帧率 ×10 */
    bool     ffc_done;   /* FFC 是否完成 */
} thermal_hotspot_t;

/*
 * thermal_preview.c 是 C 文件，而调用方 main.cpp 是 C++。
 * 不加 extern "C" 会导致链接期找不到符号
 * （undefined reference to `thermal_run()` / `thermal_get_hotspot(...)`）。
 */
#ifdef __cplusplus
extern "C" {
#endif

/** 无限循环：取流 → 生成索引 → 逐行发给 STM32。出错才返回 */
esp_err_t thermal_run(void);

/** 读取最近一次热点快照（任意任务可调，内部加锁，不阻塞取流） */
void thermal_get_hotspot(thermal_hotspot_t *out);

/** 拷贝最新一帧 160×120 伪彩索引图（加锁快照）；返回 false 表示暂无帧 */
bool thermal_copy_index(uint8_t *out, uint32_t out_cap);

/** 索引图尺寸（固定 160×120） */
uint16_t thermal_image_w(void);
uint16_t thermal_image_h(void);

#ifdef __cplusplus
}
#endif

#endif
