/**
 * @file main.cpp
 * @brief 模块 06 自测固件：主状态机 §11.2 全分支表（真机运行）
 *
 * 纯逻辑状态机：全部硬件动作经 app_hal_t 注入假实现，不触碰任何真实引脚。
 */
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

extern "C" int run_app_selftest(void);

extern "C" void app_main(void) {
    static const char *kTag = "SELFTEST06";
    ESP_LOGI(kTag, "=== 模块 06 主状态机全分支表（真机）===");
    vTaskDelay(pdMS_TO_TICKS(100));
    int fails = run_app_selftest();
    if (fails == 0) {
        ESP_LOGI(kTag, "SELFTEST06 RESULT=PASS");
    } else {
        ESP_LOGE(kTag, "SELFTEST06 RESULT=FAIL (%d)", fails);
    }
}
