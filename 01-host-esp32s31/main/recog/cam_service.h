/**
 * @file cam_service.h
 * @brief 相机服务：把 cam_dvp 采集包装成主程序可用的接口 —— 提示词 16 §4.3-4
 *
 * 契约来源：提示词 16 §4.3（填实 vision_hal_t，替换 main.cpp 的占位）+ §8.2（0x05 可见光帧）
 *
 * 【职责】
 *   1. 统一初始化/反初始化（含 BOARD_CAM_PRESENT 开关）
 *   2. 提供"抓一帧 → 降采样为 160×120 RGB565（38400 B，§11.1 0x05 载荷）"
 *   3. 提供预览开关（识别/拍照期间才开，§8.2）
 *   4. 并发红线（§8.7）：可见光与热像同开时，可见光降到 ≤5 fps
 *
 * 【引脚】全部沿用 board_pins.h §4.1（P1 外露排针），本文件不新增引脚。
 */
#ifndef CAM_SERVICE_H
#define CAM_SERVICE_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/** §11.1 0x05 可见光帧尺寸：160×120 RGB565 */
#define CAM_VISIBLE_W        160
#define CAM_VISIBLE_H        120
#define CAM_VISIBLE_BYTES    (CAM_VISIBLE_W * CAM_VISIBLE_H * 2)   /* 38400 */

/** §8.7 并发红线：可见光与热像同开时的可见光帧率上限 */
#define CAM_VISIBLE_FPS_MAX  5U

/**
 * @brief 初始化相机（失败不阻塞保护链，仅降级：识别功能不可用）
 * @return ESP_OK；BOARD_CAM_PRESENT=0 时返回 ESP_ERR_NOT_SUPPORTED（属正常降级）
 */
esp_err_t cam_service_init(void);

/** @brief 反初始化 */
void cam_service_deinit(void);

/** @brief 相机是否就绪（初始化成功且未反初始化） */
bool cam_service_ready(void);

/** @brief 打开/关闭预览（§8.2：仅识别/拍照期间打开） */
void cam_service_preview(bool on);

/** @brief 预览是否打开 */
bool cam_service_previewing(void);

/**
 * @brief 抓一帧并降采样为 160×120 RGB565
 *
 * @param out      输出缓冲，至少 CAM_VISIBLE_BYTES 字节
 * @param timeout_ms 超时
 * @return ESP_OK 成功
 */
esp_err_t cam_service_grab_visible(uint16_t *out, uint32_t timeout_ms);

/**
 * @brief 限帧辅助：判断此刻是否允许再抓一帧（§8.7 并发红线）
 * @param now_ms 当前时刻
 */
bool cam_service_may_capture(uint32_t now_ms);

/** @brief 取诊断信息字符串（型号/PID），无相机返回 "none" */
const char *cam_service_name(void);

#ifdef __cplusplus
}
#endif

#endif /* CAM_SERVICE_H */
