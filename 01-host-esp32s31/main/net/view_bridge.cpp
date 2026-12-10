#include "view_bridge.h"

#include <string.h>

#include "disp/thermal_preview.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "link/uart_link.h"
#include "palette_table_esp.h"
#include "recog/cam_service.h"

static const char *kTag = "VIEW";

#define SRC_W 160
#define SRC_H 120
#define DST_W LINK_THERMAL_W   /* 80 */
#define DST_H LINK_THERMAL_H   /* 60 */

#define FPS_LIMIT_MS 200U      /* 5 fps：4.5 Mbps 下 9600B/帧 无压力 */
#define CAM_TIMEOUT_MS 300U

static volatile uint8_t s_src = VIEW_SRC_THERMAL;
static volatile bool s_cam_ok = false;
static volatile bool s_running = false;
static uint32_t s_thermal_frames = 0;
static uint32_t s_camera_frames = 0;

/* 缓冲：全部放 PSRAM，避免占内部堆 */
static uint8_t *s_idx = nullptr;        /* 160×120 伪彩索引 */
static uint16_t *s_cam = nullptr;       /* 160×120 RGB565（摄像头原帧） */
static uint16_t *s_out = nullptr;       /* 80×60 RGB565（发给 STM32） */

bool view_bridge_camera_ok(void) { return s_cam_ok; }
uint8_t view_bridge_source(void) { return s_src; }

void view_bridge_set_source(uint8_t src)
{
    if (src == VIEW_SRC_CAMERA && !s_cam_ok) {
        ESP_LOGW(kTag, "camera not available -> keep thermal");
        s_src = VIEW_SRC_THERMAL;
        return;
    }
    s_src = (src == VIEW_SRC_CAMERA) ? VIEW_SRC_CAMERA : VIEW_SRC_THERMAL;
    ESP_LOGI(kTag, "display source -> %s",
             (s_src == VIEW_SRC_CAMERA) ? "CAMERA" : "THERMAL");
}

void view_bridge_stats(uint32_t *thermal_frames, uint32_t *camera_frames)
{
    if (thermal_frames) {
        *thermal_frames = s_thermal_frames;
    }
    if (camera_frames) {
        *camera_frames = s_camera_frames;
    }
}

/* 2×2 降采样：160×120 → 80×60（取左上角，够快且不引入额外计算） */
static void downsample_2x(const uint16_t *src, uint16_t *dst)
{
    for (int y = 0; y < DST_H; ++y) {
        const uint16_t *r0 = &src[(size_t)(y * 2) * SRC_W];
        uint16_t *d = &dst[(size_t)y * DST_W];
        for (int x = 0; x < DST_W; ++x) {
            d[x] = r0[x * 2];
        }
    }
}

/* 热像：索引图 → 调色板 RGB565 全尺寸 → 降采样 */
static bool build_thermal_frame(void)
{
    if (s_idx == nullptr || s_out == nullptr) {
        return false;
    }
    if (!thermal_copy_index(s_idx, (uint32_t)SRC_W * SRC_H)) {
        return false;
    }
    /* 先按原尺寸查表再降采样：保证色阶正确（先降采样再查表会丢索引精度） */
    static uint16_t full[SRC_W * SRC_H];
    for (int i = 0; i < SRC_W * SRC_H; ++i) {
        full[i] = s_palette_esp[s_idx[i]];
    }
    downsample_2x(full, s_out);
    return true;
}

static void view_task(void *)
{
    uint32_t last_ms = 0;
    for (;;) {
        const uint32_t now = (uint32_t)(esp_timer_get_time() / 1000ULL);
        if ((now - last_ms) < FPS_LIMIT_MS) {
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        last_ms = now;

        if (s_src == VIEW_SRC_CAMERA) {
            /* 摄像头：抓一帧可见光 160×120 RGB565 */
            if (s_cam != nullptr &&
                cam_service_grab_visible(s_cam, CAM_TIMEOUT_MS) == ESP_OK) {
                downsample_2x(s_cam, s_out);
                if (Link().SendThermalFrame(s_out) == ESP_OK) {
                    ++s_camera_frames;
                    /* 同时按契约发 0x05 可见光帧（新版 STM32 可直接用它） */
                    (void)Link().SendVisibleFrame(s_cam);
                }
                continue;
            }
            /* 抓帧失败：本轮回落到热像，避免屏幕黑屏 */
            static uint32_t s_cam_fail_log;
            if (s_cam_fail_log < 3U) {
                ++s_cam_fail_log;
                ESP_LOGW(kTag, "camera grab failed -> fallback to thermal this frame");
            }
        }

        if (build_thermal_frame()) {
            if (Link().SendThermalFrame(s_out) == ESP_OK) {
                ++s_thermal_frames;
            }
        } else {
            vTaskDelay(pdMS_TO_TICKS(50));
        }
    }
}

bool view_bridge_start(void)
{
    if (s_running) {
        return true;
    }
    s_idx = (uint8_t *)heap_caps_malloc((size_t)SRC_W * SRC_H, MALLOC_CAP_SPIRAM);
    s_cam = (uint16_t *)heap_caps_malloc((size_t)SRC_W * SRC_H * 2U, MALLOC_CAP_SPIRAM);
    s_out = (uint16_t *)heap_caps_malloc((size_t)DST_W * DST_H * 2U, MALLOC_CAP_SPIRAM);
    if (s_idx == nullptr || s_cam == nullptr || s_out == nullptr) {
        ESP_LOGE(kTag, "PSRAM alloc failed (idx=%p cam=%p out=%p)",
                 (void *)s_idx, (void *)s_cam, (void *)s_out);
        return false;
    }

    /* 摄像头是否可用：cam_service_ready() 由 cam_service_init() 结果决定 */
    s_cam_ok = cam_service_ready();
    if (s_cam_ok) {
        cam_service_preview(true);
        ESP_LOGI(kTag, "camera ready (%s) -> 可在热像/摄像头之间切换", cam_service_name());
    } else {
        ESP_LOGW(kTag, "camera NOT ready -> 只显示热像（摄像头画面不可用）");
    }

    if (xTaskCreate(view_task, "view", 4096, nullptr, 3, nullptr) != pdPASS) {
        ESP_LOGE(kTag, "view task create failed");
        return false;
    }
    s_running = true;
    ESP_LOGI(kTag, "display bridge started: 160x120 -> 80x60 -> 0x01 @5fps (src=%s)",
             (s_src == VIEW_SRC_CAMERA) ? "CAMERA" : "THERMAL");
    return true;
}
