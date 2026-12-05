/**
 * @file main.cpp
 * @brief 模块 01 自测固件：元件地图 JSON / 原子落盘 / 识别状态机 单测（真机）
 *
 * 引脚（§17 板载 DVP 座）：SDA=IO0 SCL=IO1 D0-D7=IO46-IO53 PCLK=IO54 VSYNC=IO56 HSYNC=IO57
 *                         PWDN=IO42 RESET=IO60。本自测为纯逻辑，不驱动相机引脚。
 */
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

extern "C" int run_element_selftest(void);

extern "C" void app_main(void) {
    static const char *kTag = "SELFTEST01";
    ESP_LOGI(kTag, "=== 模块 01 元件地图单测开始（真机）===");
    vTaskDelay(pdMS_TO_TICKS(100));
    int fails = run_element_selftest();
    if (fails == 0) {
        ESP_LOGI(kTag, "SELFTEST01 RESULT=PASS");
    } else {
        ESP_LOGE(kTag, "SELFTEST01 RESULT=FAIL (%d)", fails);
    }
}
