/**
 * @file main.cpp
 * @brief 模块 02 自测固件：在 ESP32-S31 真机上运行测温算法单测（结果打印到串口）
 *
 * 本模块无 GPIO 使用：MAG160 走板载 USB-A（USB Host），光学算法为纯计算。
 * 阈值/量程来自 00-shared/include/contract.h（§11.1 / §6）。
 */
#include <cstdio>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

extern "C" int run_thermal_selftest(void);

extern "C" void app_main(void) {
    static const char *kTag = "SELFTEST02";
    ESP_LOGI(kTag, "=== 模块 02 测温算法单测开始（真机运行）===");
    vTaskDelay(pdMS_TO_TICKS(100));

    int fails = run_thermal_selftest();

    ESP_LOGI(kTag, "=== 结果：%s（失败数 %d）===", fails == 0 ? "PASS" : "FAIL", fails);
    if (fails == 0) {
        ESP_LOGI(kTag, "SELFTEST02 RESULT=PASS");
    } else {
        ESP_LOGE(kTag, "SELFTEST02 RESULT=FAIL");
    }
}
