/**
 * @file main.cpp
 * @brief 模块 04 自测固件：命令词/二次确认/播报拼接单测 + I2S 双座同发实测
 *
 * 引脚（§17）：ES8389 I2C IO0/IO1（与 SCCB 共用）；PA_CTRL=IO7（U4/U5 同使能）；
 *              I2S 板载固定；SPKL/SPKR 双座同发（L=R）。BOARD_MIC_PRESENT=0（麦未到货）。
 */
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "audio_service.h"

extern "C" int run_audio_selftest(void);

extern "C" void app_main(void) {
    static const char *kTag = "SELFTEST04";
    ESP_LOGI(kTag, "=== 模块 04 语音自测开始（真机）===");

    /* 1. 命令词逻辑单测 */
    int fails = run_audio_selftest();
    ESP_LOGI(kTag, "logic selftest fails=%d", fails);

    /* 2. 硬件自检 + 播报（验证 I2S 通、双座同发、帧格式 L=R） */
    char reason[64] = {0};
    bool ok = audio_service_init();
    if (ok) {
        (void)audio_service_start();
        char st[64] = {0};
        bool hw = audio_self_test(st, sizeof(st));
        ESP_LOGI(kTag, "audio_self_test=%d reason=%s", hw ? 1 : 0, st);
        (void)audio_speak_phrase(AUDIO_PH_RELAY_CLOSED);
        vTaskDelay(pdMS_TO_TICKS(2500));
        ESP_LOGI(kTag, "i2s bytes written=%u", (unsigned)audio_take_i2s_bytes());
    } else {
        ESP_LOGE(kTag, "audio_service_init failed");
    }

    ESP_LOGI(kTag, "SELFTEST04 RESULT=%s", (fails == 0 && ok) ? "PASS" : "FAIL");
}
