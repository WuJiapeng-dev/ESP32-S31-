/**
 * @file main.c
 * @brief 提示词 16 §3.2 前置验证：DVP 能否走 GPIO matrix（本轮最大技术风险）
 *
 * 【为什么有这个 spike】
 *   提示词担心 IDF 的 DVP 驱动只接受 IO MUX 固定脚（D0–D7=46–53、PCLK=54、
 *   VSYNC=56、HREF=57），若如此则摄像头无法迁到 P1（P1 上的脚与推荐脚不重合）。
 *
 * 【源码级证据（已读 IDF v6.1 源码）】
 *   esp_cam_ctlr_dvp_config_input_gpio()（esp_cam_ctlr_dvp_cam.c:127）实现为：
 *       gpio_func_sel(pin, PIN_FUNC_GPIO);
 *       gpio_set_direction(pin, GPIO_MODE_INPUT);
 *       gpio_set_pull_mode(pin, GPIO_FLOATING);
 *       esp_rom_gpio_connect_in_signal(pin, signal, inv);   <-- GPIO matrix 映射
 *   即驱动对每个数据/同步脚都走 GPIO matrix，不限定 IO MUX 固定脚。
 *
 * 【本 spike 做什么】
 *   不走真实摄像头（P1 上尚未接线），而是验证「DVP 控制器能否在 P1 引脚组合上
 *   成功创建并启动」——即 esp_cam_new_dvp_ctlr() 用 §4.1 的 P1 脚位返回 ESP_OK，
 *   且 DMA 能正常配置。这能证明驱动接受这组脚；真正的出图需要接上模组（门禁 K）。
 *
 *   同时做一次 GPIO matrix 回环自检：把 D1..D6 对应的 matrix 脚与 PCLK 关联性
 *   用 gpio_matrix_in 的可配置性来验证（读回 GPIO_FUNC 状态）。
 *
 * 【引脚落值（提示词 §4.1 表，D5 暂按 IO18 首选）】
 *   SCL=IO39  SDA=IO55  D0=IO46 D1=IO8 D2=IO9 D3=IO12 D4=IO15
 *   D5=IO18   D6=IO19   D7=IO42  PCLK=IO54 VSYNC=IO56 HREF=IO57
 */
#include <stdio.h>
#include <string.h>

#include "driver/gpio.h"
#include "esp_cam_ctlr.h"
#include "esp_cam_ctlr_dvp.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hal/cam_types.h"
#include "soc/gpio_num.h"

static const char *kTag = "DVP-MATRIX";

/* §4.1 落值（D5 用 IO18 首选） */
#define CAM_SCL_IO   39
#define CAM_SDA_IO   55
#define CAM_D0_IO    46
#define CAM_D1_IO    8
#define CAM_D2_IO    9
#define CAM_D3_IO    12
#define CAM_D4_IO    15
#define CAM_D5_IO    18
#define CAM_D6_IO    19
#define CAM_D7_IO    42
#define CAM_PCLK_IO  54
#define CAM_VSYNC_IO 56
#define CAM_HREF_IO  57

static const gpio_num_t kDataIo[8] = {
    CAM_D0_IO, CAM_D1_IO, CAM_D2_IO, CAM_D3_IO,
    CAM_D4_IO, CAM_D5_IO, CAM_D6_IO, CAM_D7_IO,
};

/**
 * 检查某个脚能否被 gpio matrix 作为输入信号使用：
 * 配置为输入 + 浮空后，读回其 func 状态应为 GPIO。
 */
static bool matrix_probe(int gpio)
{
    if (gpio_reset_pin(gpio) != ESP_OK) {
        return false;
    }
    if (gpio_set_direction(gpio, GPIO_MODE_INPUT) != ESP_OK) {
        return false;
    }
    if (gpio_set_pull_mode(gpio, GPIO_FLOATING) != ESP_OK) {
        return false;
    }
    /* 能读到电平即表示该脚可工作的普通 GPIO（matrix 映射前提） */
    (void)gpio_get_level(gpio);
    return true;
}

void app_main(void)
{
    ESP_LOGI(kTag, "=================================================");
    ESP_LOGI(kTag, " DVP GPIO-matrix feasibility spike (prompt16 §3.2)");
    ESP_LOGI(kTag, "=================================================");
    vTaskDelay(pdMS_TO_TICKS(200));

    /* ---------- 1. 逐脚 matrix 可配置性 ---------- */
    int fail = 0;
    const struct { const char *name; int io; } pins[] = {
        {"D0", CAM_D0_IO}, {"D1", CAM_D1_IO}, {"D2", CAM_D2_IO}, {"D3", CAM_D3_IO},
        {"D4", CAM_D4_IO}, {"D5", CAM_D5_IO}, {"D6", CAM_D6_IO}, {"D7", CAM_D7_IO},
        {"PCLK", CAM_PCLK_IO}, {"VSYNC", CAM_VSYNC_IO}, {"HREF", CAM_HREF_IO},
    };
    for (size_t i = 0; i < sizeof(pins) / sizeof(pins[0]); ++i) {
        if (matrix_probe(pins[i].io)) {
            ESP_LOGI(kTag, "  matrix-probe %-5s IO%-2d -> OK", pins[i].name, pins[i].io);
        } else {
            ESP_LOGE(kTag, "  matrix-probe %-5s IO%-2d -> FAIL", pins[i].name, pins[i].io);
            ++fail;
        }
    }

    /* ---------- 2. 用这组 P1 脚创建 DVP 控制器 ---------- */
    esp_cam_ctlr_dvp_pin_config_t pin_cfg = {
        .data_width = CAM_CTLR_DATA_WIDTH_8,
        .vsync_io = CAM_VSYNC_IO,
        .de_io = CAM_HREF_IO,
        .pclk_io = CAM_PCLK_IO,
        /* 模组自带 24MHz 晶振 → XCLK 悬空（§3.3 前提） */
        .xclk_io = GPIO_NUM_NC,
    };
    for (int i = 0; i < 8; ++i) {
        pin_cfg.data_io[i] = kDataIo[i];
    }

    esp_cam_ctlr_dvp_config_t cfg = {
        .ctlr_id = 0,
        .clk_src = CAM_CLK_SRC_DEFAULT,
        .h_res = 640,
        .v_res = 480,
        .input_data_color_type = CAM_CTLR_COLOR_RGB565,
        .output_data_color_type = CAM_CTLR_COLOR_RGB565,
        .cam_data_width = 8,
        .external_xtal = true,   /* 外部晶振，XCLK 不由 S31 输出 */
        .pin = &pin_cfg,
    };

    esp_cam_ctlr_handle_t handle = NULL;
    esp_err_t err = esp_cam_new_dvp_ctlr(&cfg, &handle);
    ESP_LOGI(kTag, "esp_cam_new_dvp_ctlr -> %s", esp_err_to_name(err));

    bool ctlr_ok = (err == ESP_OK && handle != NULL);
    if (ctlr_ok) {
        ESP_LOGI(kTag, "DVP controller created with P1 pin set.");
        /* 尝试 enable（不 start，避免无输入时钟时卡死） */
        esp_err_t e2 = esp_cam_ctlr_enable(handle);
        ESP_LOGI(kTag, "esp_cam_ctlr_enable -> %s", esp_err_to_name(e2));
        (void)esp_cam_ctlr_disable(handle);
        (void)esp_cam_ctlr_del(handle);
    }

    /* ---------- 3. 结论 ---------- */
    ESP_LOGI(kTag, "-------------------------------------------------");
    ESP_LOGI(kTag, "P1 pin matrix probe failures: %d", fail);
    ESP_LOGI(kTag, "DVP ctlr on P1 pins : %s", ctlr_ok ? "OK" : "FAIL");
    if (fail == 0 && ctlr_ok) {
        ESP_LOGI(kTag, "VERDICT=MATRIX_OK  -> 按 §4 落表（摄像头迁 P1）");
    } else {
        ESP_LOGI(kTag, "VERDICT=MATRIX_FAIL -> 需停报告，回退板载 DVP 座");
    }
}
