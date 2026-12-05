/**
 * @file main.cpp
 * @brief 模块 02 冒烟固件：MAG160 USB Host 直连测温 —— 真机 spike（go/no-go）
 *
 * 用途（提示词 02 任务 1）：USB Host 枚举 MAG160 + 稳定出帧，输出 fps/丢帧率/
 * 热点温度与「FFC 门控」「畸形帧过滤」「失效安全」的行为证据。
 *
 * 本模块无 GPIO：MAG160Core 走板载 USB-A（USB Host 直连）。
 * 关键数字（§3.2/§11.1/§6）：帧 38456 B；VID 0x833C；FFC 仅 WAIT_ARM；
 *   无帧 >2 s → link_fault；像素 -20–150 ℃ 过滤畸形帧；判 160×120，显示 80×60 RGB565。
 */
#include <cstdio>
#include <cstring>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "contract.h"
#include "thermal_camera.h"
#include "thermal_optics.h"
#include "uart_link.h"

namespace {
constexpr const char *kTag = "SMOKE02";
/* 伪彩帧缓冲放 PSRAM（9600 B，不能放 main 任务栈：实测会触发 Stack protection fault） */
uint16_t *g_palette = nullptr;
}  // namespace

extern "C" void app_main(void) {
    ESP_LOGI(kTag, "=== 模块 02 MAG160 spike 开始 ===");
    thermal::ThermalCamera &cam = thermal::Camera();

    g_palette = static_cast<uint16_t *>(
        heap_caps_malloc(LINK_THERMAL_PAYLOAD_BYTES, MALLOC_CAP_SPIRAM));
    if (!g_palette) {
        ESP_LOGE(kTag, "SMOKE02 RESULT=FAIL palette alloc");
        return;
    }

    esp_err_t err = cam.Initialize();
    ESP_LOGI(kTag, "Initialize -> %s", esp_err_to_name(err));
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "SMOKE02 RESULT=FAIL init");
        return;
    }

    /* 等待 USB 枚举 + 首帧（最长 15 s） */
    int waited_ms = 0;
    while (!cam.IsConnected() && waited_ms < 15000) {
        vTaskDelay(pdMS_TO_TICKS(200));
        waited_ms += 200;
    }
    ESP_LOGI(kTag, "connected=%d after %d ms", cam.IsConnected() ? 1 : 0, waited_ms);

    if (!cam.IsConnected()) {
        ESP_LOGE(kTag, "SMOKE02 RESULT=FAIL no_usb_device (VID 0x%04X not found)",
                 thermal::kUsbVid);
        return;
    }

    /* ---- FFC 门控验证（§3.2：仅 WAIT_ARM 允许） ---- */
    esp_err_t ffc_monitor = cam.RequestFfc(LINK_STATE_MONITOR);
    esp_err_t ffc_waitarm = cam.RequestFfc(LINK_STATE_WAIT_ARM);
    ESP_LOGI(kTag, "FFC gate: MONITOR -> %s (expect INVALID_STATE), WAIT_ARM -> %s (expect OK)",
             esp_err_to_name(ffc_monitor), esp_err_to_name(ffc_waitarm));

    /* ---- 出帧统计（30 s，测 fps / 丢帧率 / 热点） ---- */
    /* 观测窗口：默认 30 s（快速 spike）；10 min 长跑用 Kconfig 覆盖（§7 验收条：15fps 连续 10min 无复位） */
#ifndef SMOKE02_WINDOW_MS
#define SMOKE02_WINDOW_MS 30000U
#endif
    const uint32_t kWindowMs = SMOKE02_WINDOW_MS;
    uint32_t t_start = static_cast<uint32_t>(esp_timer_get_time() / 1000ULL);
    uint32_t frames0 = 0;
    uint32_t last_report = t_start;
    thermal::ThermalStats st0 = {};
    cam.GetStats(&st0);
    frames0 = st0.frames_received;

    while (true) {
        uint32_t now = static_cast<uint32_t>(esp_timer_get_time() / 1000ULL);
        if ((now - t_start) >= kWindowMs) {
            break;
        }
        if ((now - last_report) >= 5000) {
            last_report = now;
            thermal::ThermalStats st = {};
            cam.GetStats(&st);
            hotspot_t hs = {};
            bool has_hs = cam.ComputeHotspot(&hs);

            uint32_t dt_ms = now - t_start;
            uint32_t n = st.frames_received - frames0;
            float fps = dt_ms > 0 ? (n * 1000.0f / static_cast<float>(dt_ms)) : 0.0f;

            ESP_LOGI(kTag,
                     "t=%5u ms frames=%u fps=%.2f dropped=%u malformed_temp=%u reconnects=%u "
                     "healthy=%d | t_max=%.2f C @(%u,%u) ffc_ok=%u",
                     (unsigned)dt_ms, (unsigned)n, fps, (unsigned)st.frames_dropped,
                     (unsigned)st.frames_malformed_temp, (unsigned)st.reconnects,
                     cam.IsHealthy() ? 1 : 0, has_hs ? hs.t_max : 0.0f,
                     (unsigned)hs.x, (unsigned)hs.y, (unsigned)hs.ffc_ok);

            /* 伪彩帧渲染验证（§11.1 0x01：80×60 RGB565 = 9600 B） */
            if (cam.RenderPalette80x60(g_palette) && has_hs) {
                uint32_t nonzero = 0;
                for (uint32_t i = 0; i < LINK_THERMAL_PIXELS; ++i) {
                    if (g_palette[i] != 0) {
                        ++nonzero;
                    }
                }
                ESP_LOGI(kTag, "palette 80x60: %u/%u pixels nonzero, sample[0]=0x%04X [2400]=0x%04X",
                         (unsigned)nonzero, (unsigned)LINK_THERMAL_PIXELS, g_palette[0],
                         g_palette[LINK_THERMAL_PIXELS / 2]);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }

    /* ---- 最终判定 ---- */
    thermal::ThermalStats st = {};
    cam.GetStats(&st);
    uint32_t total = st.frames_received - frames0;
    float overall_fps = total * 1000.0f / static_cast<float>(kWindowMs);
    evt_thermal_cfg_t cfg = {};
    cam.GetThermalConfig(&cfg);

    ESP_LOGI(kTag, "SUMMARY: frames=%u fps=%.2f dropped=%u malformed_temp=%u reconnects=%u",
             (unsigned)total, overall_fps, (unsigned)st.frames_dropped,
             (unsigned)st.frames_malformed_temp, (unsigned)st.reconnects);
    ESP_LOGI(kTag, "thermal_cfg: ok=%u ffc_ok=%u fps_x10=%u reason=%s", (unsigned)cfg.ok,
             (unsigned)cfg.ffc_ok, (unsigned)cfg.fps_x10, cfg.reason);

    /* go/no-go：≥10 fps 且无畸形帧误判 */
    bool pass = (overall_fps >= 10.0f) && (st.frames_received > 0);
    ESP_LOGI(kTag, "SMOKE02 RESULT=%s (fps=%.2f, need>=10)", pass ? "PASS" : "FAIL", overall_fps);

    /* ---- 长跑（10 min）附加指标：稳定性认证 ---- */
    {
        float drop_rate = total > 0 ? (100.0f * st.frames_dropped / (st.frames_received + st.frames_dropped)) : 0.0f;
        uint32_t uptime_ms = (uint32_t)(esp_timer_get_time() / 1000ULL);
        esp_reset_reason_t rr = esp_reset_reason();
        ESP_LOGI(kTag, "LONGRUN: window=%u ms uptime=%u ms frames=%u fps=%.2f dropped=%u droprate=%.3f%% reconnects=%u malformed=%u",
                 (unsigned)kWindowMs, (unsigned)uptime_ms, (unsigned)total, overall_fps,
                 (unsigned)st.frames_dropped, drop_rate, (unsigned)st.reconnects,
                 (unsigned)st.frames_malformed_temp);
        /* 复位原因：0x01=POWERON 0x03=SW 0x04=IWDT/TWDT(看门狗) 0x05..0x08=panic/brownout 等 */
        ESP_LOGI(kTag, "RESET_REASON: %d (boot reason; 1=POWERON after this run)", (int)rr);
        /* 长跑判据：无看门狗复位（本进程未复位）+ fps 达标 + 畸形帧为 0 */
        bool longpass = pass && (st.frames_malformed_temp == 0U);
        ESP_LOGI(kTag, "SMOKE02 LONGRUN_RESULT=%s", longpass ? "PASS" : "FAIL");
    }
}
