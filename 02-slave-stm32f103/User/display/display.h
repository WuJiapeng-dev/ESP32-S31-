/**
 * @file display.h
 * @brief 模块 07 · 3.7 ILI9341 显示驱动（SPI1，320×240，双画面源）—— 头文件
 *
 * 契约来源：《项目总起大纲》§3.7 / §11.1（0x01 热像 80×60 / 0x05 可见光 160×120）/ §11.3
 *
 * 【引脚落值（§17）】PA5=SCK、PA7=SDI、PA1=CS、PA2=DC、PA0=RES、PA4=LED
 *   SDO 不接（只写）；VCC=3.3V 禁 5V；STBY 与 MCU 无关
 *
 * 【双画面源（§3.7）】
 *   - 热像：80×60 RGB565 ×4 放大到 320×240（≈9.6 fps）
 *   - 摄像头预览：160×120 RGB565 ×2 放大（识别期间）
 *
 * 【屏显文字策略（§3.7）】
 *   待机（IDLE/WAIT_ARM）同步语音文字；MONITOR 热像界面干净（仅最高温+状态）；
 *   ALARM/CUTOFF 叠加命中元件名称与锁定原因；兜底模式常驻降级警告。
 *
 * 【纯 C，Keil AC5 兼容】
 */
#ifndef DISPLAY_H
#define DISPLAY_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 画面来源 */
typedef enum {
    DISP_SRC_THERMAL = 0,   /* 80×60 热像 ×4 放大 */
    DISP_SRC_VISIBLE = 1,   /* 160×120 摄像头 ×2 放大（识别期间） */
} display_source_t;

/* 屏显模式（§3.7 文字策略） */
typedef enum {
    DISP_MODE_IDLE = 0,     /* 待机：同步语音文字 */
    DISP_MODE_MONITOR = 1,  /* 监测：干净的热像界面 */
    DISP_MODE_ALARM = 2,    /* 报警：元件名 + 原因 */
    DISP_MODE_CUTOFF = 3,   /* 锁定：锁定原因 */
    DISP_MODE_DEGRADED = 4, /* 兜底：常驻降级警告 */
    DISP_MODE_RECOG = 5,    /* 识别：摄像头画面 + 元件框 + 名称 */
} display_mode_t;

/* 显示状态（由 app 层填入） */
typedef struct {
    display_mode_t mode;
    display_source_t source;
    uint8_t  link_state;      /* link_state_t */
    uint8_t  station;
    uint8_t  relay;           /* 0=断 1=合 */
    uint8_t  motor_pwr;       /* 0=断 1=通 */
    uint8_t  locked;          /* 锁定态 */
    uint8_t  ffc_ok;
    uint8_t  dock_ok;         /* 软到站确认 */
    float    t_max;           /* 最高温 ℃ */
    uint16_t hot_x;           /* 热点（热像 160×120 坐标） */
    uint16_t hot_y;
    char     line1[40];       /* 待机同步语音文字 / 元件名 */
    char     line2[40];       /* 锁定原因 / 提示 */
} display_status_t;

/** @brief 初始化 ILI9341（SPI1 + 复位序列 + 背光）；失败返回 false */
bool display_init(void);

/** @brief 背光开/关（PA4） */
void display_backlight(bool on);

/** @brief 整屏清屏 */
void display_clear(uint16_t color);

/**
 * @brief 绘制热像帧：80×60 RGB565 输入，×4 放大铺满 320×240
 *
 * @param rgb565 80×60 行优先 RGB565（9600 B，§11.1 0x01 载荷）
 * @param hot_x  热点在热像 160×120 坐标中的 x（报警高亮用，可传 0xFFFF 表示无）
 * @param hot_y  同上 y
 * @param highlight 1=红色高亮热点框（§7.3 报警时热点高亮）
 */
void display_draw_thermal(const uint16_t *rgb565, uint16_t hot_x, uint16_t hot_y,
                          bool highlight);

/**
 * @brief 绘制摄像头预览：160×120 RGB565 输入，×2 放大铺满 320×240
 * @param item_box 可选：识别结果框（VGA 640×480 坐标），num 个
 */
typedef struct {
    int16_t  x, y, w, h;    /* VGA 坐标 */
    char     ref[16];
} display_item_box_t;

void display_draw_visible(const uint16_t *rgb565, const display_item_box_t *boxes,
                          uint8_t num_boxes);

/** @brief 按 display_status_t 绘制叠加层与文字（屏显策略 §3.7） */
void display_draw_status(const display_status_t *st);

/** @brief 5×7 ASCII 文字（scale 倍放大） */
void display_text(uint16_t x, uint16_t y, const char *text, uint16_t fg, uint16_t bg,
                  uint8_t scale);

/** @brief 常用颜色（RGB565） */
#define DISP_BLACK      0x0000U
#define DISP_WHITE      0xFFFFU
#define DISP_RED        0xF800U
#define DISP_GREEN      0x07E0U
#define DISP_YELLOW     0xFFE0U
#define DISP_CYAN       0x07FFU
#define DISP_ORANGE     0xFD20U
#define DISP_BLUE       0x001FU
#define DISP_DARKGREY   0x4208U

#ifdef __cplusplus
}
#endif

#endif /* DISPLAY_H */
