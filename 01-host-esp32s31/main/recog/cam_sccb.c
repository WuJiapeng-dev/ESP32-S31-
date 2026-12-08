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
#include <stdio.h>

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

#if !BOARD_CAM_SCCB_BITBANG
/* ===================================================================== */
/* 硬件 I2C 实现（板载 DVP 座：SCCB 与 ES8389 共用 IO0/IO1 硬件总线）      */
/* ===================================================================== */
#include "driver/i2c_master.h"

static i2c_master_bus_handle_t s_bus = nullptr;
static i2c_master_dev_handle_t s_dev = nullptr;
static uint8_t s_dev_waddr = 0;

/* 按写地址（0x60/0x78/0x42/0x30）挂一个设备句柄；同一时刻只用一个 */
static esp_err_t ensure_dev(uint8_t waddr)
{
    if (s_dev != nullptr && s_dev_waddr == waddr) {
        return ESP_OK;
    }
    if (s_dev != nullptr) {
        (void)i2c_master_bus_rm_device(s_dev);
        s_dev = nullptr;
    }
    i2c_device_config_t dcfg = {};
    dcfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    dcfg.device_address = (uint16_t)(waddr >> 1);
    dcfg.scl_speed_hz = 100000;   /* SCCB 标准 100 kHz */
    esp_err_t err = i2c_master_bus_add_device(s_bus, &dcfg, &s_dev);
    if (err != ESP_OK) {
        return err;
    }
    s_dev_waddr = waddr;
    return ESP_OK;
}

esp_err_t sccb_init(void)
{
    if (s_inited) {
        return ESP_OK;
    }
    /*
     * 与音频共用 I2C0。
     *
     * 初始化顺序：app_main 里摄像头先于音频，所以**常见路径是这里创建总线**。
     * 先直接创建，失败（ESP_ERR_INVALID_STATE 表示已被别处创建）再尝试复用句柄。
     * 反过来写（先 get_bus_handle 再创建）会让 IDF 在总线尚未创建时
     * 打印一条 `E i2c.master: this port has not been initialized` 的噪音日志。
     */
    i2c_master_bus_config_t cfg = {};
    cfg.i2c_port = I2C_NUM_0;
    cfg.sda_io_num = (gpio_num_t)SCCB_SDA;
    cfg.scl_io_num = (gpio_num_t)SCCB_SCL;
    cfg.clk_source = I2C_CLK_SRC_DEFAULT;
    cfg.glitch_ignore_cnt = 7;
    cfg.flags.enable_internal_pullup = true;

    esp_err_t err = i2c_new_master_bus(&cfg, &s_bus);
    if (err == ESP_OK) {
        ESP_LOGI(kTag, "SCCB: created I2C0 bus (SCL=IO%d SDA=IO%d)", SCCB_SCL, SCCB_SDA);
    } else {
        /* 已被音频先创建 → 复用同一总线（地址不同不冲突） */
        i2c_master_bus_handle_t bus = nullptr;
        if (i2c_master_get_bus_handle(I2C_NUM_0, &bus) == ESP_OK && bus != nullptr) {
            s_bus = bus;
            ESP_LOGI(kTag, "SCCB: reuse existing I2C0 bus (SCL=IO%d SDA=IO%d)",
                     SCCB_SCL, SCCB_SDA);
        } else {
            ESP_LOGE(kTag, "i2c bus init failed: %s", esp_err_to_name(err));
            return err;
        }
    }
    s_inited = true;
    return ESP_OK;
}

void sccb_deinit(void)
{
    /* 总线归音频所有，这里只摘掉本模块挂的设备句柄，不销毁总线 */
    if (s_dev != nullptr) {
        (void)i2c_master_bus_rm_device(s_dev);
        s_dev = nullptr;
    }
    s_inited = false;
}

esp_err_t sccb_write_reg(uint8_t dev, uint8_t reg, uint8_t val)
{
    if (!s_inited) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = ensure_dev(dev);
    if (err != ESP_OK) {
        return err;
    }
    uint8_t buf[2] = {reg, val};
    return i2c_master_transmit(s_dev, buf, 2, 50);
}

esp_err_t sccb_read_reg(uint8_t dev_w, uint8_t dev_r, uint8_t reg, uint8_t *val)
{
    (void)dev_r;
    if (!s_inited || val == nullptr) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = ensure_dev(dev_w);
    if (err != ESP_OK) {
        return err;
    }
    return i2c_master_transmit_receive(s_dev, &reg, 1, val, 1, 50);
}

esp_err_t sccb_write_reg_bytes(uint8_t dev, const uint8_t *buf, size_t len)
{
    if (!s_inited || buf == nullptr) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = ensure_dev(dev);
    if (err != ESP_OK) {
        return err;
    }
    return i2c_master_transmit(s_dev, buf, len, 50);
}

uint8_t sccb_probe(void)
{
    static const uint8_t kAddrs[] = {0x60, 0x78, 0x42, 0x30};
    if (!s_inited || s_bus == nullptr) {
        return 0;
    }
    for (size_t i = 0; i < sizeof(kAddrs) / sizeof(kAddrs[0]); ++i) {
        if (i2c_master_probe(s_bus, (uint16_t)(kAddrs[i] >> 1), 50) == ESP_OK) {
            ESP_LOGI(kTag, "device found at 0x%02X (write addr 0x%02X)",
                     kAddrs[i] >> 1, kAddrs[i]);
            return kAddrs[i];
        }
    }
    return 0;
}

/* 全总线扫描（诊断用）：打印 I2C0 上所有应答的 7 位地址 */
void sccb_scan_bus(void)
{
    if (!s_inited || s_bus == nullptr) {
        ESP_LOGW(kTag, "[SCAN] bus not ready");
        return;
    }
    int found = 0;
    char line[128];
    int pos = 0;
    line[0] = '\0';
    for (uint16_t a = 0x08; a < 0x78; ++a) {
        if (i2c_master_probe(s_bus, a, 20) == ESP_OK) {
            pos += snprintf(&line[pos], sizeof(line) - (size_t)pos, "0x%02X ", a);
            ++found;
            if (pos > 90) {
                ESP_LOGW(kTag, "[SCAN] %s", line);
                pos = 0;
                line[0] = '\0';
            }
        }
    }
    if (pos > 0) {
        ESP_LOGW(kTag, "[SCAN] %s", line);
    }
    ESP_LOGW(kTag, "[SCAN] total devices on I2C0 (SCL=IO%d SDA=IO%d): %d",
             SCCB_SCL, SCCB_SDA, found);
    if (found == 0) {
        ESP_LOGE(kTag, "[SCAN] no device responded -> check: camera module inserted? "
                       "pull-ups present? SCL/SDA not shorted?");
    }
}

#else  /* BOARD_CAM_SCCB_BITBANG —— P1 外接方案的回退实现 */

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
#endif  /* BOARD_CAM_SCCB_BITBANG */

#if !BOARD_CAM_SCCB_BITBANG
/* 板载 DVP 座的 PID 读取（硬件 I2C 版）—— 位 bang 分支里已有一份实现 */
esp_err_t sccb_read_pid(uint16_t *pid_out)
{
    if (pid_out == nullptr) {
        return ESP_ERR_INVALID_ARG;
    }
    *pid_out = 0;
    const uint8_t addr = sccb_probe();
    if (addr == 0) {
        return ESP_ERR_NOT_FOUND;
    }
    uint8_t hi = 0, lo = 0;
    /* OV 系列：寄存器 0x0A = PID 高字节，0x0B = PID 低字节 */
    esp_err_t err = sccb_read_reg(addr, addr | 1, 0x0A, &hi);
    if (err != ESP_OK) {
        return err;
    }
    err = sccb_read_reg(addr, addr | 1, 0x0B, &lo);
    if (err != ESP_OK) {
        return err;
    }
    *pid_out = (uint16_t)((hi << 8) | lo);
    return ESP_OK;
}
#endif
