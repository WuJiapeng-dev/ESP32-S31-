/**
 * @file main.cpp
 * @brief 模块 03 自测固件：在 ESP32-S31 真机上运行异常判定单测（结果打印到串口）
 *
 * 本模块为纯算法（无双阈值判定 GPIO），阈值/坐标匹配参数来自 00-shared/contract.h。
 */
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

extern "C" int run_judge_selftest(void);

extern "C" void app_main(void) {
    static const char *kTag = "SELFTEST03";
    ESP_LOGI(kTag, "=== 模块 03 异常判定单测开始（真机运行）===");
    vTaskDelay(pdMS_TO_TICKS(100));

    int fails = run_judge_selftest();

    if (fails == 0) {
        ESP_LOGI(kTag, "SELFTEST03 RESULT=PASS");
    } else {
        ESP_LOGE(kTag, "SELFTEST03 RESULT=FAIL (%d)", fails);
    }
}
