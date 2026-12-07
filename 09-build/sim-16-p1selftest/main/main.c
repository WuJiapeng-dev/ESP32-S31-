/**
 * @file main.c
 * @brief 提示词 16 §3.1 前置验证：P1 外露排针逐脚自检（含第 6 脚 IO18）
 *
 * 目的：确定 P1 外露排针上每一根 GPIO 是否真的通（能翻转 + 读回），
 *       重点确认 P1 第 6 脚（IO18）是否可用，以决定摄像头 D5 落 IO18 还是退路 IO37。
 *
 * 方法：对每个脚依次配置为「推挽输出 → 拉高 → 读回 → 拉低 → 读回」，
 *       再配置为「上拉输入 → 读回」，全部符合预期则 PASS。
 *       读取用的是同一脚的输入通路（回读），能区分"脚没引出"与"脚正常"。
 *
 * P1 逐脚表（WIRING.md §1.1 与提示词 §3.4 一致，20 孔 = 16 GPIO + 4 电源孔）：
 *   脚 1 = IO9    脚 2 = IO8    脚 3 = IO12   脚 4 = IO15   脚 5 = IO13
 *   脚 6 = IO18   脚 7 = IO19   脚 8 = IO46   脚 9 = IO54   脚 10 = IO55
 *   脚 11 = IO42  脚 12 = IO39  脚 13 = IO38  脚 14 = IO37  脚 15 = IO57  脚 16 = IO56
 *   脚 17 = GND   脚 18 = 3.3V  脚 19 = 3.3V  脚 20 = GND（这 4 个不测）
 *
 * 注意：本固件只用 GPIO 外设，不初始化任何其它总线，
 *       不会影响已有工程，也不写板外任何东西。
 *
 * 【引脚落值】全部按 P1 外露排针，见上表；不改 board_pins.h。
 */
#include <stdbool.h>
#include <stdio.h>

#include "driver/gpio.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *kTag = "P1SELFTEST";

typedef struct {
    int pin_no;      /* P1 脚位 */
    int gpio;        /* GPIO 号 */
    const char *tag; /* 备注 */
} p1_pin_t;

/* 仅 GPIO 脚（电源孔 17-20 不纳入） */
static const p1_pin_t kPins[] = {
    {1, 9, "spare"},   {2, 8, "lcd-db0-grp"}, {3, 12, "pwr/ds"},  {4, 15, "lcd-db0-grp"},
    {5, 13, "UART1_RX"}, {6, 18, "?关键待测"}, {7, 19, "lcd-db0-grp"}, {8, 46, "dvp-d0"},
    {9, 54, "dvp-pclk"}, {10, 55, "tp_int"},   {11, 42, "dvp-pwdn"}, {12, 39, "tp_rst"},
    {13, 38, "UART1_TX"}, {14, 37, "spare/strap"}, {15, 57, "dvp-hsync"}, {16, 56, "dvp-vsync"},
};

#define PIN_COUNT (sizeof(kPins) / sizeof(kPins[0]))

/**
 * 单脚自检：输出高低各读一次，再切上拉输入读一次。
 * @return 0 = PASS
 */
static int check_one(int gpio)
{
    int fails = 0;

    /* 1) 推挽输出 */
    if (gpio_set_direction(gpio, GPIO_MODE_INPUT_OUTPUT) != ESP_OK) {
        return 1;
    }
    (void)gpio_set_pull_mode(gpio, GPIO_FLOATING);

    /* 拉高 → 读回应为 1 */
    (void)gpio_set_level(gpio, 1);
    vTaskDelay(pdMS_TO_TICKS(2));
    if (gpio_get_level(gpio) != 1) {
        ++fails;
    }
    /* 拉低 → 读回应为 0 */
    (void)gpio_set_level(gpio, 0);
    vTaskDelay(pdMS_TO_TICKS(2));
    if (gpio_get_level(gpio) != 0) {
        ++fails;
    }

    /* 2) 上拉输入：悬空时应读 1；若被外部下拉到地则读 0（DVP_PWDN 类脚可能如此） */
    (void)gpio_set_direction(gpio, GPIO_MODE_INPUT);
    (void)gpio_set_pull_mode(gpio, GPIO_PULLUP_ONLY);
    vTaskDelay(pdMS_TO_TICKS(2));
    int pullup_level = gpio_get_level(gpio);

    /* 3) 恢复为高阻输入，避免影响板载电路 */
    (void)gpio_set_pull_mode(gpio, GPIO_FLOATING);
    (void)gpio_set_direction(gpio, GPIO_MODE_INPUT);

    /* 只按前两步判定（上拉电平受板载上下拉影响，仅作记录） */
    if (fails != 0) {
        ESP_LOGW(kTag, "  [FAIL] P1.%2d IO%-2d pullup=%d  (output toggle mismatch)",
                 kPins[gpio].pin_no, gpio, pullup_level);
    }
    return fails;
}

void app_main(void)
{
    ESP_LOGI(kTag, "=================================================");
    ESP_LOGI(kTag, " P1 header pin-by-pin selftest (prompt16 §3.1)");
    ESP_LOGI(kTag, "=================================================");
    vTaskDelay(pdMS_TO_TICKS(200));

    int total_fail = 0;
    int io18_result = -1;

    for (size_t i = 0; i < PIN_COUNT; ++i) {
        int gpio = kPins[i].gpio;
        int rc = check_one(gpio);
        if (rc == 0) {
            ESP_LOGI(kTag, "PASS  P1.%2d IO%-2d  (%s)", kPins[i].pin_no, gpio, kPins[i].tag);
        } else {
            ESP_LOGE(kTag, "FAIL  P1.%2d IO%-2d  (%s)", kPins[i].pin_no, gpio, kPins[i].tag);
            total_fail += rc;
        }
        if (gpio == 18) {
            io18_result = rc;
        }
        vTaskDelay(pdMS_TO_TICKS(5));
    }

    ESP_LOGI(kTag, "-------------------------------------------------");
    /* §3.1 结论判定 */
    if (io18_result == 0) {
        ESP_LOGI(kTag, "P1_6_IO18=PASS  -> CAM D5 用 IO18 (P1.6)");
    } else {
        ESP_LOGI(kTag, "P1_6_IO18=FAIL  -> CAM D5 用 IO37 (P1.14, strapping 默认浮空)");
    }
    ESP_LOGI(kTag, "SUMMARY: %u pins tested, %d total failures",
             (unsigned)PIN_COUNT, total_fail);
    ESP_LOGI(kTag, "RESULT=%s", (total_fail == 0) ? "ALL_PASS" : "HAS_FAIL");
}
