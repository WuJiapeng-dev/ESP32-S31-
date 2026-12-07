/**
 * @file cam_service.c
 * @brief 相机服务实现 —— 提示词 16 §4.3-4 / §8.7
 *
 * 契约：cam_service.h / cam_dvp.h / boards/cb_v1_1/board_pins.h §4.1
 *
 * 【引脚落值（§4.1，唯一来源 board_pins.h）；本文件不新增引脚】
 *   SCCB SCL=IO39(P1.12) SDA=IO55(P1.10)
 *   D0=IO46(P1.8)  D1=IO8(P1.2)  D2=IO9(P1.1)   D3=IO12(P1.3)
 *   D4=IO15(P1.4)  D5=IO18(P1.6) D6=IO19(P1.7)  D7=IO42(P1.11)
 *   PCLK=IO54(P1.9) VSYNC=IO56(P1.16) HREF=IO57(P1.15)
 *   XCLK 悬空（模组自带 24MHz 晶振）；RESET/PWDN 不接 S31
 *
 * 【铁律】相机故障只降级识别功能，不得影响保护链（热像+判定+断电）。
 */
#include "cam_service.h"

#include "esp_log.h"
#include "esp_timer.h"

#include "board_pins.h"
#include "cam_dvp.h"

static const char *kTag = "CAMSVC";

static bool s_ready = false;
static bool s_preview = false;
static uint32_t s_last_capture_ms = 0;
static cam_sensor_t s_sensor = CAM_SENSOR_UNKNOWN;

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000ULL);
}

esp_err_t cam_service_init(void)
{
    if (s_ready) {
        return ESP_OK;
    }
    if (BOARD_CAM_PRESENT == 0) {
        ESP_LOGW(kTag, "BOARD_CAM_PRESENT=0 -> camera disabled, recognition degraded");
        return ESP_ERR_NOT_SUPPORTED;
    }

    esp_err_t err = cam_dvp_init();
    if (err != ESP_OK) {
        /* 相机不可用不影响保护链（§铁律） */
        ESP_LOGW(kTag, "camera init failed (%s) -> recognition degraded, protection chain unaffected",
                 esp_err_to_name(err));
        return err;
    }

    s_sensor = cam_dvp_sensor();
    s_ready = true;
    ESP_LOGI(kTag, "camera service ready: %s (visible frame=%d B @%dx%d)",
             cam_service_name(), CAM_VISIBLE_BYTES, CAM_VISIBLE_W, CAM_VISIBLE_H);
    return ESP_OK;
}

void cam_service_deinit(void)
{
    if (s_ready) {
        cam_dvp_deinit();
        s_ready = false;
        s_preview = false;
        s_sensor = CAM_SENSOR_UNKNOWN;
    }
}

bool cam_service_ready(void)
{
    return s_ready;
}

void cam_service_preview(bool on)
{
    s_preview = on;
    ESP_LOGI(kTag, "preview -> %s", on ? "ON" : "OFF");
}

bool cam_service_previewing(void)
{
    return s_preview;
}

bool cam_service_may_capture(uint32_t now_ms_val)
{
    if (!s_ready) {
        return false;
    }
    /* §8.7：可见光与热像同开时可见光限 ≤5 fps */
    return (now_ms_val - s_last_capture_ms) >= (1000U / CAM_VISIBLE_FPS_MAX);
}

esp_err_t cam_service_grab_visible(uint16_t *out, uint32_t timeout_ms)
{
    if (!s_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    if (out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    esp_err_t err = cam_dvp_capture(timeout_ms);
    if (err != ESP_OK) {
        ESP_LOGW(kTag, "capture failed: %s", esp_err_to_name(err));
        return err;
    }
    s_last_capture_ms = now_ms();

    err = cam_dvp_downsample_160x120(out);
    if (err != ESP_OK) {
        return err;
    }

    {
        cam_stats_t st;
        cam_dvp_stats(&st);
        ESP_LOGI(kTag, "visible frame %ux%u ready (ok=%u drop=%u)",
                 (unsigned)CAM_VISIBLE_W, (unsigned)CAM_VISIBLE_H,
                 (unsigned)st.frames_ok, (unsigned)st.frames_drop);
    }
    return ESP_OK;
}

const char *cam_service_name(void)
{
    switch (s_sensor) {
    case CAM_SENSOR_OV2640: return "OV2640";
    case CAM_SENSOR_OV5640: return "OV5640";
    default:                return "none";
    }
}
