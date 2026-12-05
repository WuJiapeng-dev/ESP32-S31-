/**
 * @file main.cpp
 * @brief 模块 05 自测固件：在 ESP32-S31 真机上运行断电保护状态×指令矩阵单测
 *
 * 本模块 S31 侧无执行端 GPIO（§17 执行端移交 F103），全部通过 power_hal_t 注入假硬件，
 * 因此单测可在真机运行且不触碰任何真实引脚。
 */
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

extern "C" int run_power_selftest(void);

extern "C" void app_main(void) {
    static const char *kTag = "SELFTEST05";
    ESP_LOGI(kTag, "=== 模块 05 断电保护单测开始（真机运行）===");
    vTaskDelay(pdMS_TO_TICKS(100));

    int fails = run_power_selftest();

    if (fails == 0) {
        ESP_LOGI(kTag, "SELFTEST05 RESULT=PASS");
    } else {
        ESP_LOGE(kTag, "SELFTEST05 RESULT=FAIL (%d)", fails);
    }
}
