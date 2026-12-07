/**
 * @file cam_dvp.h
 * @brief OV2640/OV5640 DVP 采集驱动（esp_cam_ctlr_dvp + PID 自适应）—— 提示词 16 §4.3
 *
 * 契约来源：提示词 16 §4.1 落值表 / §4.3 驱动代码 / §4.2 规格复核
 *
 * 【引脚落值（§4.1，唯一来源 board_pins.h）——全部在 P1 外露排针】
 *   SCL=IO39(12) SDA=IO55(10)
 *   D0=IO46(8)  D1=IO8(2)   D2=IO9(1)    D3=IO12(3)
 *   D4=IO15(4)  D5=IO18(6)  D6=IO19(7)   D7=IO42(11)
 *   PCLK=IO54(9) VSYNC=IO56(16) HREF=IO57(15)
 *   XCLK 悬空（模组自带 24MHz 晶振）；RESET/PWDN 不接 S31
 *
 * 【技术依据（§3.2 已实机验证）】
 *   IDF v6.1 的 esp_cam_ctlr_dvp 对每个数据/同步脚调用
 *   esp_rom_gpio_connect_in_signal()，即走 GPIO matrix，不限定 IO MUX 固定脚。
 *
 * 【数据格式】输入 RGB565 → 输出 RGB565，640×480，一帧 614400 B（放 PSRAM）
 */
#ifndef CAM_DVP_H
#define CAM_DVP_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 采集分辨率（固定，不得为提高清晰度私自改，§8.9） */
#define CAM_DVP_H_RES          640
#define CAM_DVP_V_RES          480
#define CAM_DVP_BYTES_PER_PX   2      /* RGB565 */
#define CAM_DVP_FRAME_BYTES    (CAM_DVP_H_RES * CAM_DVP_V_RES * CAM_DVP_BYTES_PER_PX)

/* PID */
#define CAM_PID_OV2640         0x2640U
#define CAM_PID_OV5640         0x5640U

/** 传感器型号 */
typedef enum {
    CAM_SENSOR_UNKNOWN = 0,
    CAM_SENSOR_OV2640,
    CAM_SENSOR_OV5640,
} cam_sensor_t;

/** 驱动状态统计 */
typedef struct {
    uint32_t frames_ok;      /* 成功收帧数 */
    uint32_t frames_drop;    /* 超时/失败帧数 */
    uint32_t last_frame_ms;  /* 最近一帧时刻 */
    uint16_t pid;            /* 探测到的 PID */
    uint8_t  sensor;         /* cam_sensor_t */
} cam_stats_t;

/**
 * @brief 初始化：SCCB → 探测 PID → 按型号下发初始化表 → 建 DVP 控制器
 *
 * 顺序要点：必须先读 PID 再配传感器寄存器，否则不同型号写错表。
 *
 * @return ESP_OK 成功；ESP_ERR_NOT_FOUND 表示 SCCB 上没有摄像头；
 *         ESP_ERR_NOT_SUPPORTED 表示 PID 不识别（只有 0x2640/0x5640 两套表）
 */
esp_err_t cam_dvp_init(void);

/** @brief 释放 DVP 与 SCCB */
void cam_dvp_deinit(void);

/**
 * @brief 抓一帧到内部 PSRAM 缓冲
 * @param timeout_ms 超时
 * @return ESP_OK 成功；ESP_ERR_TIMEOUT 超时
 */
esp_err_t cam_dvp_capture(uint32_t timeout_ms);

/** @brief 取最近成功帧的像素指针（RGB565，640×480，行优先）；无帧返回 NULL */
const uint16_t *cam_dvp_frame(void);

/** @brief 取帧字节数 */
size_t cam_dvp_frame_bytes(void);

/** @brief 取统计 */
void cam_dvp_stats(cam_stats_t *out);

/** @brief 当前传感器型号 */
cam_sensor_t cam_dvp_sensor(void);

/**
 * @brief 把 640×480 的 RGB565 降采样为 160×120（§11.1 0x05 可见光帧载荷）
 * @param out 需至少 160*120 个 uint16_t
 */
esp_err_t cam_dvp_downsample_160x120(uint16_t *out);

#ifdef __cplusplus
}
#endif

#endif /* CAM_DVP_H */
