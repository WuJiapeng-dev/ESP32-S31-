/**
 * @file main.cpp
 * @brief 模块 09 自测固件：标定工具（4 点仿射最小二乘/多工位/质量报告）真机运行
 *
 * 本模块无 GPIO 引脚（纯算法 + NVS HAL 注入）。
 */
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

extern "C" int run_calib_selftest(void);

extern "C" void app_main(void) {
    static const char *kTag = "SELFTEST09";
    ESP_LOGI(kTag, "=== 模块 09 标定工具单测（真机）===");
    vTaskDelay(pdMS_TO_TICKS(100));
    int fails = run_calib_selftest();
    if (fails == 0) {
        ESP_LOGI(kTag, "SELFTEST09 RESULT=PASS");
    } else {
        ESP_LOGE(kTag, "SELFTEST09 RESULT=FAIL (%d)", fails);
    }
}
