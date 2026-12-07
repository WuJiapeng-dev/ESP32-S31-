/**
 * @file cam_sccb.c
 * @brief OV2640/OV5640 SCCB 位 bang 驱动实现 —— 提示词 16 §4.3
 *
 * 契约：cam_sccb.h / boards/cb_v1_1/board_pins.h §4.1
 *
 * 【引脚落值（§4.1，唯一来源 board_pins.h）】
 *   SCL = IO39（P1 第 12 脚，原 TP_RST，板上 10K 上拉；触摸 FPC 必须拔）
 *   SDA = IO55（P1 第 10 脚，原 TP_INT，板上 10K 上拉；同上）
 *   开漏输出 + 上拉，100 kHz
 *
 * 【SCCB 时序要点】
 *   · 与 I2C 最大的不同：SCCB 的"don't care"位（第 9 个时钟）不强制应答，
 *     但 OV 传感器实际会拉低 ACK，因此仍按 ACK 检测，超时即判无器件。
 *   · 读操作是两段式：写寄存器地址 → STOP → START → 读数据 + NACK → STOP。
 *   · START：SCL 高期间 SDA 由高变低；STOP：SCL 高期间 SDA 由低变高。
 *
 * 【纯 C，无 C++】
 */
#include "cam_sccb.h"

#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"

#include "board_pins.h"

static const char *kTag = "SCCB";

#define SCCB_SCL  BOARD_CAM_SCL_GPIO
#define SCCB_SDA  BOARD_CAM_SDA_GPIO

/* 100 kHz → 半周期 5 us。留裕量按 ~50 kHz 实际跑（稳定优先）。 */
#define SCCB_HALF_DELAY_US  5

static bool s_inited = false;

static inline void sccb_delay(void)
{
    esp_rom_delay_us(SCCB_HALF_DELAY_US);
}

static inline void scl_high(void) { (void)gpio_set_level(SCCB_SCL, 1); }
static inline void scl_low(void)  { (void)gpio_set_level(SCCB_SCL, 0); }
static inline void sda_high(void) { (void)gpio_set_level(SCCB_SDA, 1); }
static inline void sda_low(void)  { (void)gpio_set_level(SCCB_SDA, 0); }
static inline int  sda_read(void) { return gpio_get_level(SCCB_SDA); }

esp_err_t sccb_init(void)
{
    gpio_config_t io = {0};
    io.pin_bit_mask = (1ULL << SCCB_SCL) | (1ULL << SCCB_SDA);
    /* 开漏：既能驱动低，也能被外部上拉拉高（SCCB 需要读 ACK） */
    io.mode = GPIO_MODE_INPUT_OUTPUT_OD;
    io.pull_up_en = GPIO_PULLUP_ENABLE;    /* 板上已有 10K，内部上拉作冗余 */
    io.pull_down_en = GPIO_PULLDOWN_DISABLE;
    io.intr_type = GPIO_INTR_DISABLE;
    esp_err_t err = gpio_config(&io);
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "gpio_config failed: %s", esp_err_to_name(err));
        return err;
    }
    /* 总线空闲：双高 */
    sda_high();
    scl_high();
    sccb_delay();
    s_inited = true;
    ESP_LOGI(kTag, "SCCB bit-bang ready: SCL=IO%d SDA=IO%d (touch FPC must be UNPLUGGED)",
             SCCB_SCL, SCCB_SDA);
    return ESP_OK;
}

void sccb_deinit(void)
{
    if (!s_inited) {
        return;
    }
    (void)gpio_set_direction(SCCB_SCL, GPIO_MODE_INPUT);
    (void)gpio_set_direction(SCCB_SDA, GPIO_MODE_INPUT);
    (void)gpio_set_pull_mode(SCCB_SCL, GPIO_FLOATING);
    (void)gpio_set_pull_mode(SCCB_SDA, GPIO_FLOATING);
    s_inited = false;
    ESP_LOGI(kTag, "SCCB released (pins back to high-Z)");
}

/* ---------------- 基本时序 ---------------- */

static void sccb_start(void)
{
    sda_high();
    sccb_delay();
    scl_high();
    sccb_delay();
    sda_low();          /* SCL 高期间 SDA 下降 = START */
    sccb_delay();
    scl_low();
    sccb_delay();
}

static void sccb_stop(void)
{
    sda_low();
    sccb_delay();
    scl_high();
    sccb_delay();
    sda_high();         /* SCL 高期间 SDA 上升 = STOP */
    sccb_delay();
    scl_low();
    sccb_delay();
}

/** @return true = 收到 ACK */
static bool sccb_write_byte(uint8_t b)
{
    for (int i = 7; i >= 0; --i) {
        if (b & (1U << i)) {
            sda_high();
        } else {
            sda_low();
        }
        sccb_delay();
        scl_high();
        sccb_delay();
        scl_low();
        sccb_delay();
    }
    /* 第 9 个时钟：释放 SDA 读 ACK（OV 会拉低） */
    (void)gpio_set_level(SCCB_SDA, 1);   /* OD 模式写 1 = 释放 */
    sccb_delay();
    scl_high();
    sccb_delay();
    bool ack = (sda_read() == 0);
    scl_low();
    sccb_delay();
    return ack;
}

/** @return 读到的字节 */
static uint8_t sccb_read_byte(bool send_ack)
{
    uint8_t b = 0;
    (void)gpio_set_level(SCCB_SDA, 1);   /* 释放 SDA 供对方驱动 */
    sccb_delay();
    for (int i = 7; i >= 0; --i) {
        scl_high();
        sccb_delay();
        if (sda_read()) {
            b |= (uint8_t)(1U << i);
        }
        scl_low();
        sccb_delay();
    }
    /* 主方应答位 */
    if (send_ack) {
        sda_low();
    } else {
        sda_high();
    }
    sccb_delay();
    scl_high();
    sccb_delay();
    scl_low();
    sccb_delay();
    (void)gpio_set_level(SCCB_SDA, 1);   /* 释放 */
    return b;
}

/* ---------------- 公共 API ---------------- */

esp_err_t sccb_write_reg(uint8_t dev_addr, uint8_t reg, uint8_t val)
{
    if (!s_inited) {
        return ESP_ERR_INVALID_STATE;
    }
    sccb_start();
    if (!sccb_write_byte(dev_addr)) {
        sccb_stop();
        return ESP_ERR_NOT_FOUND;
    }
    if (!sccb_write_byte(reg)) {
        sccb_stop();
        return ESP_ERR_NOT_FOUND;
    }
    if (!sccb_write_byte(val)) {
        sccb_stop();
        return ESP_ERR_NOT_FOUND;
    }
    sccb_stop();
    return ESP_OK;
}

esp_err_t sccb_write_reg_bytes(uint8_t dev_addr, const uint8_t *buf, size_t len)
{
    if (!s_inited || buf == NULL || len == 0U) {
        return ESP_ERR_INVALID_ARG;
    }
    sccb_start();
    if (!sccb_write_byte(dev_addr)) {
        sccb_stop();
        return ESP_ERR_NOT_FOUND;
    }
    for (size_t i = 0; i < len; ++i) {
        if (!sccb_write_byte(buf[i])) {
            sccb_stop();
            return ESP_ERR_NOT_FOUND;
        }
    }
    sccb_stop();
    return ESP_OK;
}

esp_err_t sccb_read_reg(uint8_t dev_addr_w, uint8_t dev_addr_r,
                        uint8_t reg, uint8_t *out)
{
    if (!s_inited || out == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    /* 第一段：写寄存器地址 */
    sccb_start();
    if (!sccb_write_byte(dev_addr_w)) {
        sccb_stop();
        return ESP_ERR_NOT_FOUND;
    }
    if (!sccb_write_byte(reg)) {
        sccb_stop();
        return ESP_ERR_NOT_FOUND;
    }
    sccb_stop();

    /* 第二段：读 1 字节 */
    sccb_start();
    if (!sccb_write_byte(dev_addr_r)) {
        sccb_stop();
        return ESP_ERR_NOT_FOUND;
    }
    *out = sccb_read_byte(false);   /* 最后一字节回 NACK */
    sccb_stop();
    return ESP_OK;
}

esp_err_t sccb_read_pid(uint16_t *pid_out)
{
    uint8_t hi = 0, lo = 0;
    esp_err_t err;

    if (pid_out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    *pid_out = 0;

    err = sccb_read_reg(SCCB_ADDR_OV2640_W, SCCB_ADDR_OV2640_R, 0x0A, &hi);
    if (err != ESP_OK) {
        return err;
    }
    err = sccb_read_reg(SCCB_ADDR_OV2640_W, SCCB_ADDR_OV2640_R, 0x0B, &lo);
    if (err != ESP_OK) {
        return err;
    }
    *pid_out = (uint16_t)((hi << 8) | lo);
    if (*pid_out == 0x0000U || *pid_out == 0xFFFFU) {
        return ESP_ERR_NOT_FOUND;
    }
    return ESP_OK;
}

uint8_t sccb_probe(void)
{
    /* 常见 OV 写地址：0x60(OV2640/5640 常见) / 0x78(OV5640 备选) / 0x42(OV7670) */
    static const uint8_t kAddrs[] = {0x60, 0x78, 0x42, 0x30};
    if (!s_inited) {
        return 0;
    }
    for (size_t i = 0; i < sizeof(kAddrs) / sizeof(kAddrs[0]); ++i) {
        sccb_start();
        bool ack = sccb_write_byte(kAddrs[i]);
        sccb_stop();
        if (ack) {
            return kAddrs[i];
        }
    }
    return 0;
}
