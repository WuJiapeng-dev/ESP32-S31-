/**
 * @file cam_dvp.c
 * @brief OV2640/OV5640 DVP 采集驱动实现 —— 提示词 16 §4.3
 *
 * 契约：cam_dvp.h / cam_sccb.h / boards/cb_v1_1/board_pins.h §4.1
 *
 * 【引脚落值（§4.1）——全部 P1 外露排针】
 *   SCL=IO39 SDA=IO55
 *   D0=46 D1=8 D2=9 D3=12 D4=15 D5=18 D6=19 D7=42
 *   PCLK=54 VSYNC=56 HREF=57；XCLK 悬空；RESET/PWDN 不接
 *
 * 【关键契约数字】
 *   分辨率 640×480，RGB565 每像素 2 B → 一帧 614400 B（PSRAM）
 *   可见光帧（§11.1 0x05）载荷 160×120 RGB565 = 38400 B，由本文件降采样产生
 *
 * 【实现要点】
 *   1. 先 SCCB 读 PID（0x0A/0x0B），按型号选表 —— 提示词 §4.3-5 要求
 *   2. DVP 控制器走 GPIO matrix（§3.2 已实测 esp_cam_new_dvp_ctlr 用 P1 脚返回 ESP_OK）
 *   3. 帧缓冲放 PSRAM（614400 B，内部 RAM 放不下）
 */
#include "cam_dvp.h"

#include <string.h>

#include "driver/gpio.h"
#include "esp_cam_ctlr.h"
#include "esp_cam_ctlr_dvp.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hal/cam_types.h"
#include "soc/gpio_num.h"

#include "board_pins.h"
#include "cam_sccb.h"

static const char *kTag = "CAM";

/* ===================================================================== */
/* 初始化表（精简版：足以出图的最小集合）                                  */
/* 完整表可移植 esp32-camera 的 sensor 表；此处给出可用最小集，           */
/* 由门禁 K（接板）验证后再按需扩充。                                     */
/* ===================================================================== */

typedef struct {
    uint8_t reg;
    uint8_t val;
} cam_reg_t;

/* ---------------- OV2640（PID 0x2640）---------------- */
/* 采用 OV2640 常用序列：软复位 → 时钟 → YUV422 → 640x480 → RGB565 输出 */
static const cam_reg_t kOvr2640Table[] = {
    {0xFF, 0x01}, {0x12, 0x80},               /* 软复位 */
    {0xFF, 0x00}, {0x2C, 0xFF}, {0x2E, 0xDF},
    {0xFF, 0x01}, {0x3C, 0x32},               /* 时钟分频 */
    {0x11, 0x00},                             /* PCLK 使能（0x11 bit7）*/
    {0xFF, 0x00}, {0x2C, 0xFF}, {0x2E, 0xDF},
    /* CLKRC：PCLK = XCLK / (div+1)，0x01 → /2 */
    {0xD3, 0x7F},
    /* COM7：SRST=0, PWDN=0, 分辨率/格式选择 */
    {0x12, 0x00},
    /* 输出格式：YUV422（后续由 DVP 控制器转 RGB565）*/
    {0xDA, 0x08},
    /* COM3：用于 PCLK/HSYNC/PVSYNC 极性 */
    {0x19, 0x02},
    /* 640×480 VGA 相关（0xC0-0xFE 组）*/
    {0xC0, 0xC8}, {0xC1, 0x96}, {0x8C, 0x00},
    {0x86, 0x3D}, {0x50, 0x00}, {0x51, 0x40},
    {0x52, 0x2C}, {0x53, 0x00}, {0x54, 0x00},
    {0x55, 0x00}, {0x57, 0x00},
    {0x5A, 0x50}, {0x5B, 0x3C}, {0x5C, 0x00},
    {0xD3, 0x7F},
    {0xFF, 0x00},
    {0xE0, 0x00},                             /* 关闭内插值 */
    /* 生效 */
    {0x12, 0x00},
};

/* ---------------- OV5640（PID 0x5640）---------------- */
/* OV5640 寄存器地址是 16 位，用下面的 16 位表结构（不使用 8 位 cam_reg_t） */

/* OV5640 寄存器地址是 16 位，单独用 16 位表结构 */
typedef struct {
    uint16_t reg;
    uint8_t  val;
} cam_reg16_t;

static const cam_reg16_t kOv5640Table16[] = {
    {0x3103, 0x11},          /* 系统时钟源 */
    {0x3008, 0x82},          /* 软复位 */
    {0x3008, 0x42},          /* 退出掉电 */
    {0x3103, 0x03},
    {0x3017, 0x00},          /* VSYNC/PCLK 输出使能 */
    {0x3018, 0x00},
    /* 时钟：PCLK = 输入时钟 / 分频 */
    {0x3034, 0x1A}, {0x3035, 0x21}, {0x3036, 0x46}, {0x3037, 0x13},
    {0x3108, 0x01},
    /* 分辨率 640x480 */
    {0x3800, 0x00}, {0x3801, 0x00}, {0x3802, 0x00}, {0x3803, 0x0a},
    {0x3804, 0x0a}, {0x3805, 0x3f}, {0x3806, 0x07}, {0x3807, 0x9f},
    {0x3808, 0x02}, {0x3809, 0x80},   /* 640 */
    {0x380A, 0x01}, {0x380B, 0xe0},   /* 480 */
    {0x380C, 0x07}, {0x380D, 0x68},   /* HTS */
    {0x380E, 0x03}, {0x380F, 0xd8},   /* VTS */
    {0x3810, 0x00}, {0x3811, 0x10}, {0x3812, 0x00}, {0x3813, 0x06},
    {0x3618, 0x00}, {0x3612, 0x29}, {0x3708, 0x64}, {0x3709, 0x52},
    {0x370c, 0x03},
    {0x3a02, 0x03}, {0x3a03, 0xd8}, {0x3a08, 0x01}, {0x3a09, 0x27},
    {0x3a0a, 0x00}, {0x3a0b, 0xf6}, {0x3a0e, 0x03}, {0x3a0d, 0x04},
    {0x3a00, 0x3c},
    {0x3c01, 0x34}, {0x3c04, 0x28}, {0x3c05, 0x98}, {0x3c06, 0x00},
    {0x3c07, 0x08}, {0x3c08, 0x00}, {0x3c09, 0x1c},
    {0x4001, 0x02},
    /* 输出 RGB565 */
    {0x4300, 0x6f},
    /* 使能 */
    {0x3008, 0x02},
};

/* ===================================================================== */
/* 内部状态                                                              */
/* ===================================================================== */
static esp_cam_ctlr_handle_t s_ctlr = NULL;
static uint16_t *s_frame_buf = NULL;     /* PSRAM，614400 B */
static cam_stats_t s_stats = {0};
static bool s_inited = false;

/* ===================================================================== */
/* 传感器配置                                                            */
/* ===================================================================== */

/** OV2640：8 位寄存器地址 */
static esp_err_t ov2640_configure(void)
{
    esp_err_t err;
    /* 软复位 */
    err = sccb_write_reg(SCCB_ADDR_OV2640_W, 0xFF, 0x01);
    if (err != ESP_OK) {
        return err;
    }
    err = sccb_write_reg(SCCB_ADDR_OV2640_W, 0x12, 0x80);
    if (err != ESP_OK) {
        return err;
    }
    vTaskDelay(pdMS_TO_TICKS(10));

    for (size_t i = 0; i < sizeof(kOvr2640Table) / sizeof(kOvr2640Table[0]); ++i) {
        err = sccb_write_reg(SCCB_ADDR_OV2640_W, kOvr2640Table[i].reg, kOvr2640Table[i].val);
        if (err != ESP_OK) {
            ESP_LOGW(kTag, "OV2640 reg 0x%02X write failed: %s",
                     kOvr2640Table[i].reg, esp_err_to_name(err));
            return err;
        }
    }
    return ESP_OK;
}

/** OV5640：16 位寄存器地址（写两个字节地址） */
static esp_err_t sccb_write_reg16(uint16_t reg, uint8_t val)
{
    /* SCCB 对 16 位地址器件：设备地址 + 地址高 + 地址低 + 数据 */
    uint8_t payload[3];
    payload[0] = (uint8_t)(reg >> 8);
    payload[1] = (uint8_t)(reg & 0xFF);
    payload[2] = val;
    return sccb_write_reg_bytes(SCCB_ADDR_OV5640_W, payload, sizeof(payload));
}

static esp_err_t ov5640_configure(void)
{
    esp_err_t err;
    for (size_t i = 0; i < sizeof(kOv5640Table16) / sizeof(kOv5640Table16[0]); ++i) {
        err = sccb_write_reg16(kOv5640Table16[i].reg, kOv5640Table16[i].val);
        if (err != ESP_OK) {
            ESP_LOGW(kTag, "OV5640 reg 0x%04X write failed: %s",
                     kOv5640Table16[i].reg, esp_err_to_name(err));
            return err;
        }
        if (kOv5640Table16[i].reg == 0x3008 || kOv5640Table16[i].reg == 0x3035) {
            vTaskDelay(pdMS_TO_TICKS(5));
        }
    }
    return ESP_OK;
}

/* ===================================================================== */
/* DVP 控制器 + 帧接收                                                    */
/* ===================================================================== */

/** DVP 接收完成回调 */
static bool on_get_new_trans(esp_cam_ctlr_handle_t handle,
                             esp_cam_ctlr_trans_t *trans, void *user_data)
{
    (void)handle;
    (void)user_data;
    /* 交还同一块缓冲继续收下一帧 */
    trans->buffer = s_frame_buf;
    trans->buflen = CAM_DVP_FRAME_BYTES;
    s_stats.frames_ok++;
    return false;   /* 不在 ISR 中保存上下文 */
}

static esp_err_t dvp_create(void)
{
    esp_cam_ctlr_dvp_pin_config_t pin_cfg = {
        .data_width = CAM_CTLR_DATA_WIDTH_8,
        .vsync_io = (gpio_num_t)BOARD_CAM_VSYNC_GPIO,
        .de_io = (gpio_num_t)BOARD_CAM_HSYNC_GPIO,      /* HREF / DE */
        .pclk_io = (gpio_num_t)BOARD_CAM_PCLK_GPIO,
        /* 模组自带 24MHz 晶振 → XCLK 悬空（官方例程 DVP_XCLK_PIN = -1） */
        .xclk_io = GPIO_NUM_NC,
    };
    pin_cfg.data_io[0] = (gpio_num_t)BOARD_CAM_D0_GPIO;
    pin_cfg.data_io[1] = (gpio_num_t)BOARD_CAM_D1_GPIO;
    pin_cfg.data_io[2] = (gpio_num_t)BOARD_CAM_D2_GPIO;
    pin_cfg.data_io[3] = (gpio_num_t)BOARD_CAM_D3_GPIO;
    pin_cfg.data_io[4] = (gpio_num_t)BOARD_CAM_D4_GPIO;
    pin_cfg.data_io[5] = (gpio_num_t)BOARD_CAM_D5_GPIO;
    pin_cfg.data_io[6] = (gpio_num_t)BOARD_CAM_D6_GPIO;
    pin_cfg.data_io[7] = (gpio_num_t)BOARD_CAM_D7_GPIO;

    esp_cam_ctlr_dvp_config_t cfg = {
        .ctlr_id = 0,
        .clk_src = CAM_CLK_SRC_DEFAULT,
        .h_res = CAM_DVP_H_RES,
        .v_res = CAM_DVP_V_RES,
        .input_data_color_type = CAM_CTLR_COLOR_RGB565,
        .output_data_color_type = CAM_CTLR_COLOR_RGB565,
        .cam_data_width = 8,
        .external_xtal = true,          /* 模组自带晶振 */
        .pin = &pin_cfg,
    };

    esp_err_t err = esp_cam_new_dvp_ctlr(&cfg, &s_ctlr);
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "esp_cam_new_dvp_ctlr failed: %s", esp_err_to_name(err));
        s_ctlr = NULL;
        return err;
    }

    esp_cam_ctlr_evt_cbs_t cbs = {0};
    cbs.on_get_new_trans = on_get_new_trans;
    err = esp_cam_ctlr_register_event_callbacks(s_ctlr, &cbs, NULL);
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "register callbacks failed: %s", esp_err_to_name(err));
        (void)esp_cam_ctlr_del(s_ctlr);
        s_ctlr = NULL;
        return err;
    }
    return ESP_OK;
}

/* ===================================================================== */
/* 公共 API                                                              */
/* ===================================================================== */

esp_err_t cam_dvp_init(void)
{
    esp_err_t err;

    if (s_inited) {
        return ESP_OK;
    }
    if (BOARD_CAM_PRESENT == 0) {
        ESP_LOGW(kTag, "BOARD_CAM_PRESENT=0, camera init skipped");
        return ESP_ERR_NOT_SUPPORTED;
    }

    /* 1. 帧缓冲（PSRAM）*/
    s_frame_buf = (uint16_t *)heap_caps_malloc(CAM_DVP_FRAME_BYTES,
                                               MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA);
    if (s_frame_buf == NULL) {
        ESP_LOGE(kTag, "frame buffer alloc failed (%d bytes)", CAM_DVP_FRAME_BYTES);
        return ESP_ERR_NO_MEM;
    }

    /*
     * 2. 传感器 RESET 脉冲（板载 DVP 座：RESET = IO60）
     *
     * 官方例程 app_video.h: DVP_CAM_SENSOR_RESET_PIN = 60
     *   PWDN = -1 表示 PWDN 网络接地、不交驱动（板上已处理）
     *   XCLK = -1 表示模组自带晶振
     * 上电后给一个低脉冲再放开，确保传感器从已知状态启动。
     */
    if (BOARD_CAM_RESET_GPIO >= 0) {
        gpio_config_t rst = {};
        rst.pin_bit_mask = (1ULL << BOARD_CAM_RESET_GPIO);
        rst.mode = GPIO_MODE_OUTPUT;
        rst.pull_up_en = GPIO_PULLUP_DISABLE;
        rst.pull_down_en = GPIO_PULLDOWN_DISABLE;
        rst.intr_type = GPIO_INTR_DISABLE;
        if (gpio_config(&rst) == ESP_OK) {
            gpio_set_level((gpio_num_t)BOARD_CAM_RESET_GPIO, 1);
            vTaskDelay(pdMS_TO_TICKS(10));
            gpio_set_level((gpio_num_t)BOARD_CAM_RESET_GPIO, 0);   /* 拉低复位 */
            vTaskDelay(pdMS_TO_TICKS(20));
            gpio_set_level((gpio_num_t)BOARD_CAM_RESET_GPIO, 1);   /* 释放 */
            vTaskDelay(pdMS_TO_TICKS(20));
            ESP_LOGI(kTag, "sensor RESET pulse on IO%d", BOARD_CAM_RESET_GPIO);
        } else {
            ESP_LOGW(kTag, "RESET(IO%d) config failed, continue anyway",
                     BOARD_CAM_RESET_GPIO);
        }
    }

    /* 3. SCCB */
    err = sccb_init();
    if (err != ESP_OK) {
        goto fail;
    }

    /* 4. 探测 PID（§4.3-5 自适应）*/
    {
        uint16_t pid = 0;
        esp_err_t perr = sccb_read_pid(&pid);
        if (perr != ESP_OK) {
            /* 再尝试直接探测地址 */
            uint8_t addr = sccb_probe();
            ESP_LOGE(kTag, "no camera on SCCB (read_pid=%s, probe addr=0x%02X)",
                     esp_err_to_name(perr), addr);
            /* 扫描整条 I2C 总线，区分"模组没插"与"SCCB 时序不对" */
            sccb_scan_bus();
            err = ESP_ERR_NOT_FOUND;
            goto fail;
        }
        s_stats.pid = pid;
        ESP_LOGI(kTag, "camera PID=0x%04X", pid);

        if (pid == CAM_PID_OV2640) {
            s_stats.sensor = CAM_SENSOR_OV2640;
            err = ov2640_configure();
        } else if (pid == CAM_PID_OV5640) {
            s_stats.sensor = CAM_SENSOR_OV5640;
            err = ov5640_configure();
        } else {
            ESP_LOGE(kTag, "unsupported PID 0x%04X (only 0x2640 / 0x5640)", pid);
            err = ESP_ERR_NOT_SUPPORTED;
            goto fail;
        }
        if (err != ESP_OK) {
            goto fail;
        }
    }

    /* 5. DVP 控制器 */
    err = dvp_create();
    if (err != ESP_OK) {
        goto fail;
    }
    err = esp_cam_ctlr_enable(s_ctlr);
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "enable failed: %s", esp_err_to_name(err));
        goto fail;
    }
    err = esp_cam_ctlr_start(s_ctlr);
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "start failed: %s", esp_err_to_name(err));
        goto fail;
    }

    s_inited = true;
    ESP_LOGI(kTag, "camera ready: %s %dx%d RGB565, frame=%d B, pins on P1",
             s_stats.sensor == CAM_SENSOR_OV2640 ? "OV2640" : "OV5640",
             CAM_DVP_H_RES, CAM_DVP_V_RES, CAM_DVP_FRAME_BYTES);
    return ESP_OK;

fail:
    cam_dvp_deinit();
    return err;
}

void cam_dvp_deinit(void)
{
    if (s_ctlr != NULL) {
        (void)esp_cam_ctlr_stop(s_ctlr);
        (void)esp_cam_ctlr_disable(s_ctlr);
        (void)esp_cam_ctlr_del(s_ctlr);
        s_ctlr = NULL;
    }
    sccb_deinit();
    if (s_frame_buf != NULL) {
        heap_caps_free(s_frame_buf);
        s_frame_buf = NULL;
    }
    s_inited = false;
}

esp_err_t cam_dvp_capture(uint32_t timeout_ms)
{
    if (!s_inited || s_ctlr == NULL || s_frame_buf == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_cam_ctlr_trans_t trans = {
        .buffer = s_frame_buf,
        .buflen = CAM_DVP_FRAME_BYTES,
    };
    esp_err_t err = esp_cam_ctlr_receive(s_ctlr, &trans, timeout_ms);
    if (err != ESP_OK) {
        s_stats.frames_drop++;
        return err;
    }
    s_stats.last_frame_ms = (uint32_t)(esp_timer_get_time() / 1000ULL);
    return ESP_OK;
}

const uint16_t *cam_dvp_frame(void)
{
    return s_inited ? s_frame_buf : NULL;
}

size_t cam_dvp_frame_bytes(void)
{
    return CAM_DVP_FRAME_BYTES;
}

void cam_dvp_stats(cam_stats_t *out)
{
    if (out != NULL) {
        *out = s_stats;
    }
}

cam_sensor_t cam_dvp_sensor(void)
{
    return (cam_sensor_t)s_stats.sensor;
}

esp_err_t cam_dvp_downsample_160x120(uint16_t *out)
{
    if (out == NULL || s_frame_buf == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    /* 640×480 → 160×120：每 4×4 块取中心像素（快，且不引入额外缓冲） */
    for (int y = 0; y < 120; ++y) {
        for (int x = 0; x < 160; ++x) {
            int sx = x * 4 + 2;
            int sy = y * 4 + 2;
            out[y * 160 + x] = s_frame_buf[sy * CAM_DVP_H_RES + sx];
        }
    }
    return ESP_OK;
}
