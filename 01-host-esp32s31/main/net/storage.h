#ifndef __STORAGE_H
#define __STORAGE_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * TF 卡（SDMMC 4-bit）+ NVS 存储后端
 *
 * ============================================================================
 * 为什么需要它（2026-12-08 补的缺口）
 * ============================================================================
 * element_map（元件地图）需要从 /sdcard/map.json 读，并在 TF 缺失时回退到
 * NVS 小缓存。但此前**从来没有挂载过 TF、也没注入存储后端**，
 * 于是 element_map_load() 第一行就 `!g_store.read_file` 直接失败，
 * 永远走 "element map not found -> region-only alarm mode" 降级模式。
 *
 * 本模块补齐三件事：
 *   1. SDMMC 4-bit 挂载 TF 卡到 /sdcard（pin 定义见 board_pins.h）
 *   2. 向 element_map 注入 map_store_hal_t（读写文件 + NVS blob）
 *   3. 暴露 tf_is_mounted() 供日志/网站判断
 *
 * 铁律：TF 挂载失败只降级识别（区域报警），不影响保护链。
 * ========================================================================== */

/** 挂载 TF 卡并注入 element_map 的存储后端。返回 true = TF 可用 */
bool storage_init(void);

/** TF 卡是否已挂载 */
bool tf_is_mounted(void);

/** 已挂载时返回卡容量（MB），未挂载返回 0 */
uint32_t tf_capacity_mb(void);

#ifdef __cplusplus
}
#endif

#endif
