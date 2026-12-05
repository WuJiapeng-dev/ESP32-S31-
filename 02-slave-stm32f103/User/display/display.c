/**
 * @file display.c
 * @brief 模块 07 · 3.7 ILI9341 显示驱动实现（SPI1 + 5×7 字库 + 双画面源）
 *
 * 契约：display.h / board_pins.h
 *
 * 【引脚落值（§17）】PA5=SCK、PA7=SDI、PA1=CS、PA2=DC、PA0=RES、PA4=LED
 *
 * 【关键契约数字（段首回锚）】
 *   屏幕 320×240；热像 80×60 ×4 放大；可见光 160×120 ×2 放大
 *   热像帧载荷 9600 B（§11.1 0x01）；可见光 38400 B（0x05）
 *   F103 RAM 仅 20 KB → 严禁整屏缓冲，逐行/逐块推送
 *
 * 【纯 C / Keil AC5】
 */
#include "display.h"

#include <stdio.h>   /* snprintf：此前缺失导致隐式声明（Keil 警告 #223-D） */
#include <string.h>

#include "stm32f10x.h"
#include "board_pins.h"
#include "config.h"

/* ===================================================================== */
/* 5×7 ASCII 点阵（列存储，bit0 在顶；单元格 6×8）                        */
/* ===================================================================== */
static const uint8_t g_ascii5x7[96][5] = {
    {0x00,0x00,0x00,0x00,0x00},{0x00,0x00,0x5F,0x00,0x00},
    {0x00,0x07,0x00,0x07,0x00},{0x14,0x7F,0x14,0x7F,0x14},
    {0x24,0x2A,0x7F,0x2A,0x12},{0x23,0x13,0x08,0x64,0x62},
    {0x36,0x49,0x55,0x22,0x50},{0x00,0x05,0x03,0x00,0x00},
    {0x00,0x1C,0x22,0x41,0x00},{0x00,0x41,0x22,0x1C,0x00},
    {0x14,0x08,0x3E,0x08,0x14},{0x08,0x08,0x3E,0x08,0x08},
    {0x00,0x50,0x30,0x00,0x00},{0x08,0x08,0x08,0x08,0x08},
    {0x00,0x60,0x60,0x00,0x00},{0x20,0x10,0x08,0x04,0x02},
    {0x3E,0x51,0x49,0x45,0x3E},{0x00,0x42,0x7F,0x40,0x00},
    {0x42,0x61,0x51,0x49,0x46},{0x21,0x41,0x45,0x4B,0x31},
    {0x18,0x14,0x12,0x7F,0x10},{0x27,0x45,0x45,0x45,0x39},
    {0x3C,0x4A,0x49,0x49,0x30},{0x01,0x71,0x09,0x05,0x03},
    {0x36,0x49,0x49,0x49,0x36},{0x06,0x49,0x49,0x29,0x1E},
    {0x00,0x36,0x36,0x00,0x00},{0x00,0x56,0x36,0x00,0x00},
    {0x08,0x14,0x22,0x41,0x00},{0x14,0x14,0x14,0x14,0x14},
    {0x00,0x41,0x22,0x14,0x08},{0x02,0x01,0x51,0x09,0x06},
    {0x32,0x49,0x79,0x41,0x3E},{0x7E,0x11,0x11,0x11,0x7E},
    {0x7F,0x49,0x49,0x49,0x36},{0x3E,0x41,0x41,0x41,0x22},
    {0x7F,0x41,0x41,0x22,0x1C},{0x7F,0x49,0x49,0x49,0x41},
    {0x7F,0x09,0x09,0x09,0x01},{0x3E,0x41,0x49,0x49,0x7A},
    {0x7F,0x08,0x08,0x08,0x7F},{0x00,0x41,0x7F,0x41,0x00},
    {0x20,0x40,0x41,0x3F,0x01},{0x7F,0x08,0x14,0x22,0x41},
    {0x7F,0x40,0x40,0x40,0x40},{0x7F,0x02,0x0C,0x02,0x7F},
    {0x7F,0x04,0x08,0x10,0x7F},{0x3E,0x41,0x41,0x41,0x3E},
    {0x7F,0x09,0x09,0x09,0x06},{0x3E,0x41,0x51,0x21,0x5E},
    {0x7F,0x09,0x19,0x29,0x46},{0x46,0x49,0x49,0x49,0x31},
    {0x01,0x01,0x7F,0x01,0x01},{0x3F,0x40,0x40,0x40,0x3F},
    {0x1F,0x20,0x40,0x20,0x1F},{0x3F,0x40,0x38,0x40,0x3F},
    {0x63,0x14,0x08,0x14,0x63},{0x07,0x08,0x70,0x08,0x07},
    {0x61,0x51,0x49,0x45,0x43},{0x00,0x7F,0x41,0x41,0x00},
    {0x02,0x04,0x08,0x10,0x20},{0x00,0x41,0x41,0x7F,0x00},
    {0x04,0x02,0x01,0x02,0x04},{0x40,0x40,0x40,0x40,0x40},
    {0x00,0x01,0x02,0x04,0x00},{0x20,0x54,0x54,0x54,0x78},
    {0x7F,0x48,0x44,0x44,0x38},{0x38,0x44,0x44,0x44,0x20},
    {0x38,0x44,0x44,0x48,0x7F},{0x38,0x54,0x54,0x54,0x18},
    {0x08,0x7E,0x09,0x01,0x02},{0x0C,0x52,0x52,0x52,0x3E},
    {0x7F,0x08,0x04,0x04,0x78},{0x00,0x44,0x7D,0x40,0x00},
    {0x20,0x40,0x44,0x3D,0x00},{0x7F,0x10,0x28,0x44,0x00},
    {0x00,0x41,0x7F,0x40,0x00},{0x7C,0x04,0x18,0x04,0x78},
    {0x7C,0x08,0x04,0x04,0x78},{0x38,0x44,0x44,0x44,0x38},
    {0x7C,0x14,0x14,0x14,0x08},{0x08,0x14,0x14,0x18,0x7C},
    {0x7C,0x08,0x04,0x04,0x08},{0x48,0x54,0x54,0x54,0x20},
    {0x04,0x3F,0x44,0x40,0x20},{0x3C,0x40,0x40,0x20,0x7C},
    {0x1C,0x20,0x40,0x20,0x1C},{0x3C,0x40,0x30,0x40,0x3C},
    {0x44,0x28,0x10,0x28,0x44},{0x0C,0x50,0x50,0x50,0x3C},
    {0x44,0x64,0x54,0x4C,0x44},{0x00,0x08,0x36,0x41,0x00},
    {0x00,0x00,0x7F,0x00,0x00},{0x00,0x41,0x36,0x08,0x00},
    {0x10,0x08,0x08,0x10,0x08},{0x00,0x00,0x00,0x00,0x00}
};

/* ===================================================================== */
/* 行缓冲（640 B）：文件级静态，避免 640 B 局部数组压在只有 1–2 KB 的 F103 栈上 */
/* ===================================================================== */
static uint16_t g_row[LCD_W];

/* ===================================================================== */
/* 底层 SPI / GPIO                                                       */
/* ===================================================================== */
static void lcd_spi_byte(uint8_t v)
{
    uint32_t guard = 100000U;
    while (SPI_I2S_GetFlagStatus(LCD_SPI, SPI_I2S_FLAG_TXE) == RESET) {
        if (--guard == 0U) { return; }
    }
    SPI_I2S_SendData(LCD_SPI, v);
    guard = 100000U;
    while (SPI_I2S_GetFlagStatus(LCD_SPI, SPI_I2S_FLAG_BSY) == SET) {
        if (--guard == 0U) { return; }
    }
}

static void lcd_cs(uint8_t on) { GPIO_WriteBit(LCD_CS_PORT, LCD_CS_PIN, on ? Bit_RESET : Bit_SET); }

static void lcd_cmd(uint8_t c)
{
    lcd_cs(1U);
    GPIO_ResetBits(LCD_DC_PORT, LCD_DC_PIN);
    lcd_spi_byte(c);
    lcd_cs(0U);
}

static void lcd_data8(uint8_t d)
{
    lcd_cs(1U);
    GPIO_SetBits(LCD_DC_PORT, LCD_DC_PIN);
    lcd_spi_byte(d);
    lcd_cs(0U);
}

static void lcd_data16(uint16_t d)
{
    lcd_cs(1U);
    GPIO_SetBits(LCD_DC_PORT, LCD_DC_PIN);
    lcd_spi_byte((uint8_t)(d >> 8));
    lcd_spi_byte((uint8_t)d);
    lcd_cs(0U);
}

static void lcd_window(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1)
{
    lcd_cmd(0x2AU);
    lcd_data8((uint8_t)(x0 >> 8)); lcd_data8((uint8_t)x0);
    lcd_data8((uint8_t)(x1 >> 8)); lcd_data8((uint8_t)x1);
    lcd_cmd(0x2BU);
    lcd_data8((uint8_t)(y0 >> 8)); lcd_data8((uint8_t)y0);
    lcd_data8((uint8_t)(y1 >> 8)); lcd_data8((uint8_t)y1);
    lcd_cmd(0x2CU);
}

/* 连续写像素：整行一次性拉 CS，减少切换开销 */
static void lcd_push_row(const uint16_t *px, uint16_t count)
{
    uint16_t i;
    lcd_cs(1U);
    GPIO_SetBits(LCD_DC_PORT, LCD_DC_PIN);
    for (i = 0; i < count; ++i) {
        lcd_spi_byte((uint8_t)(px[i] >> 8));
        lcd_spi_byte((uint8_t)px[i]);
    }
    lcd_cs(0U);
}

/* ===================================================================== */
/* 初始化                                                                */
/* ===================================================================== */
bool display_init(void)
{
    GPIO_InitTypeDef gpio;
    SPI_InitTypeDef spi;

    RCC_APB2PeriphClockCmd(LCD_SPI_CLK | RCC_APB2Periph_GPIOA, ENABLE);

    /* PA5=SCK(复用推挽)、PA7=SDI(复用推挽) */
    gpio.GPIO_Speed = GPIO_Speed_50MHz;
    gpio.GPIO_Mode = GPIO_Mode_AF_PP;
    gpio.GPIO_Pin = LCD_SCK_PIN;
    GPIO_Init(LCD_SCK_PORT, &gpio);
    gpio.GPIO_Pin = LCD_SDI_PIN;
    GPIO_Init(LCD_SDI_PORT, &gpio);

    /* PA1=CS、PA2=DC、PA0=RES、PA4=LED（普通推挽输出） */
    gpio.GPIO_Mode = GPIO_Mode_Out_PP;
    gpio.GPIO_Pin = LCD_CS_PIN | LCD_DC_PIN | LCD_RES_PIN | LCD_LED_PIN;
    GPIO_Init(GPIOA, &gpio);
    lcd_cs(0U);
    GPIO_ResetBits(LCD_LED_PORT, LCD_LED_PIN);   /* 背光先关，避免初始化花屏 */

    SPI_I2S_DeInit(LCD_SPI);
    SPI_StructInit(&spi);
    spi.SPI_Direction = SPI_Direction_2Lines_FullDuplex;
    spi.SPI_Mode = SPI_Mode_Master;
    spi.SPI_DataSize = SPI_DataSize_8b;
    spi.SPI_CPOL = SPI_CPOL_Low;
    spi.SPI_CPHA = SPI_CPHA_1Edge;
    spi.SPI_NSS = SPI_NSS_Soft;
    spi.SPI_BaudRatePrescaler = LCD_SPI_BAUD_DIV;
    spi.SPI_FirstBit = SPI_FirstBit_MSB;
    spi.SPI_CRCPolynomial = 7U;
    SPI_Init(LCD_SPI, &spi);
    SPI_Cmd(LCD_SPI, ENABLE);

    /* 硬复位（PA0） */
    GPIO_SetBits(LCD_RES_PORT, LCD_RES_PIN);
    {
        volatile uint32_t d;
        for (d = 0; d < 80000U; ++d) { }
    }
    GPIO_ResetBits(LCD_RES_PORT, LCD_RES_PIN);
    {
        volatile uint32_t d;
        for (d = 0; d < 80000U; ++d) { }
    }
    GPIO_SetBits(LCD_RES_PORT, LCD_RES_PIN);
    {
        volatile uint32_t d;
        for (d = 0; d < 200000U; ++d) { }
    }

    /* ILI9341 初始化序列（标准） */
    lcd_cmd(0x01U);                       /* software reset */
    {
        volatile uint32_t d;
        for (d = 0; d < 200000U; ++d) { }
    }
    lcd_cmd(0xCFU);
    lcd_data8(0x00U); lcd_data8(0xC1U); lcd_data8(0x30U);
    lcd_cmd(0xEDU);
    lcd_data8(0x64U); lcd_data8(0x03U); lcd_data8(0x12U); lcd_data8(0x81U);
    lcd_cmd(0xE8U);
    lcd_data8(0x85U); lcd_data8(0x00U); lcd_data8(0x78U);
    lcd_cmd(0xCBU);
    lcd_data8(0x39U); lcd_data8(0x2CU); lcd_data8(0x00U); lcd_data8(0x34U); lcd_data8(0x02U);
    lcd_cmd(0xF7U);
    lcd_data8(0x20U);
    lcd_cmd(0xEAU);
    lcd_data8(0x00U); lcd_data8(0x00U);
    lcd_cmd(0xC0U);
    lcd_data8(0x23U);
    lcd_cmd(0xC1U);
    lcd_data8(0x10U);
    lcd_cmd(0xC5U);
    lcd_data8(0x3EU); lcd_data8(0x28U);
    lcd_cmd(0xC7U);
    lcd_data8(0x86U);
    lcd_cmd(0x36U);
    lcd_data8(0x48U);                     /* MADCTL：竖屏 + BGR */
    lcd_cmd(0x3AU);
    lcd_data8(0x55U);
    lcd_cmd(0xB1U);
    lcd_data8(0x00U); lcd_data8(0x18U);
    lcd_cmd(0xB6U);
    lcd_data8(0x08U); lcd_data8(0x82U); lcd_data8(0x27U);
    lcd_cmd(0xF2U);
    lcd_data8(0x00U);
    lcd_cmd(0x26U);
    lcd_data8(0x01U);
    lcd_cmd(0xE0U);                       /* positive gamma */
    lcd_data8(0x0FU); lcd_data8(0x31U); lcd_data8(0x2BU); lcd_data8(0x0CU);
    lcd_data8(0x0EU); lcd_data8(0x08U); lcd_data8(0x4EU); lcd_data8(0xF1U);
    lcd_data8(0x37U); lcd_data8(0x07U); lcd_data8(0x10U); lcd_data8(0x03U);
    lcd_data8(0x0EU); lcd_data8(0x09U); lcd_data8(0x00U);
    lcd_cmd(0xE1U);                       /* negative gamma */
    lcd_data8(0x00U); lcd_data8(0x0EU); lcd_data8(0x14U); lcd_data8(0x03U);
    lcd_data8(0x11U); lcd_data8(0x07U); lcd_data8(0x31U); lcd_data8(0xC1U);
    lcd_data8(0x48U); lcd_data8(0x08U); lcd_data8(0x0FU); lcd_data8(0x0CU);
    lcd_data8(0x31U); lcd_data8(0x36U); lcd_data8(0x0FU);
    lcd_cmd(0x11U);                       /* sleep out */
    {
        volatile uint32_t d;
        for (d = 0; d < 300000U; ++d) { }
    }
    lcd_cmd(0x29U);                       /* display on */
    lcd_cmd(0x2CU);                       /* memory write */

    display_backlight(true);
    display_clear(DISP_BLACK);
    return true;
}

void display_backlight(bool on)
{
    if (on) {
        GPIO_SetBits(LCD_LED_PORT, LCD_LED_PIN);
    } else {
        GPIO_ResetBits(LCD_LED_PORT, LCD_LED_PIN);
    }
}

void display_clear(uint16_t color)
{
    /* 行缓冲改为文件级静态：F103 栈仅 1–2 KB，640 B 局部数组风险过高 */
    uint16_t *row = g_row;
    uint16_t y;
    uint16_t x;
    for (x = 0; x < LCD_W; ++x) {
        row[x] = color;
    }
    lcd_window(0, 0, LCD_W - 1U, LCD_H - 1U);
    for (y = 0; y < LCD_H; ++y) {
        lcd_push_row(row, LCD_W);
    }
}

/* ===================================================================== */
/* 热像 80×60 ×4 放大                                                    */
/* ===================================================================== */
void display_draw_thermal(const uint16_t *rgb565, uint16_t hot_x, uint16_t hot_y,
                          bool highlight)
{
    uint16_t *row = g_row;
    uint16_t oy;
    uint16_t ox;
    uint16_t y;
    uint16_t x;

    if (rgb565 == 0) {
        return;
    }
    lcd_window(0, 0, LCD_W - 1U, LCD_H - 1U);

    /* 逐源行推送：每源行复制成 4 条屏行（×4 放大） */
    for (oy = 0; oy < CONFIG_THERMAL_VIEW_H; ++oy) {
        const uint16_t *src = &rgb565[oy * CONFIG_THERMAL_VIEW_W];
        for (ox = 0; ox < CONFIG_THERMAL_VIEW_W; ++ox) {
            uint16_t c = src[ox];
            row[ox * 4U + 0U] = c;
            row[ox * 4U + 1U] = c;
            row[ox * 4U + 2U] = c;
            row[ox * 4U + 3U] = c;
        }
        for (y = 0; y < 4U; ++y) {
            lcd_push_row(row, LCD_W);
        }
    }

    /* 报警热点高亮（§7.3）：红框，热像 160×120 → 显示 80×60 的一半坐标 ×4 */
    if (highlight && hot_x != 0xFFFFU && hot_y != 0xFFFFU) {
        uint16_t hx = (uint16_t)(hot_x / 2U) * 4U;
        uint16_t hy = (uint16_t)(hot_y / 2U) * 4U;
        uint16_t bx;
        uint16_t by;
        for (bx = 0; bx < 12U && (hx + bx) < LCD_W; ++bx) {
            for (by = 0; by < 2U; ++by) {
                if ((hy + by) < LCD_H) {
                    lcd_window((uint16_t)(hx + bx), (uint16_t)(hy + by),
                               (uint16_t)(hx + bx), (uint16_t)(hy + by));
                    lcd_cs(1U);
                    GPIO_SetBits(LCD_DC_PORT, LCD_DC_PIN);
                    lcd_spi_byte((uint8_t)(DISP_RED >> 8));
                    lcd_spi_byte((uint8_t)DISP_RED);
                    lcd_cs(0U);
                }
                if ((hy + 10U + by) < LCD_H) {
                    lcd_window((uint16_t)(hx + bx), (uint16_t)(hy + 10U + by),
                               (uint16_t)(hx + bx), (uint16_t)(hy + 10U + by));
                    lcd_cs(1U);
                    GPIO_SetBits(LCD_DC_PORT, LCD_DC_PIN);
                    lcd_spi_byte((uint8_t)(DISP_RED >> 8));
                    lcd_spi_byte((uint8_t)DISP_RED);
                    lcd_cs(0U);
                }
            }
        }
        for (by = 0; by < 12U && (hy + by) < LCD_H; ++by) {
            for (bx = 0; bx < 2U; ++bx) {
                lcd_window((uint16_t)(hx + bx), (uint16_t)(hy + by),
                           (uint16_t)(hx + bx), (uint16_t)(hy + by));
                lcd_cs(1U);
                GPIO_SetBits(LCD_DC_PORT, LCD_DC_PIN);
                lcd_spi_byte((uint8_t)(DISP_RED >> 8));
                lcd_spi_byte((uint8_t)DISP_RED);
                lcd_cs(0U);
                lcd_window((uint16_t)(hx + 10U + bx), (uint16_t)(hy + by),
                           (uint16_t)(hx + 10U + bx), (uint16_t)(hy + by));
                lcd_cs(1U);
                GPIO_SetBits(LCD_DC_PORT, LCD_DC_PIN);
                lcd_spi_byte((uint8_t)(DISP_RED >> 8));
                lcd_spi_byte((uint8_t)DISP_RED);
                lcd_cs(0U);
            }
        }
    }
    (void)x;
}

/* ===================================================================== */
/* 可见光 160×120 ×2 放大                                                */
/* ===================================================================== */
void display_draw_visible(const uint16_t *rgb565, const display_item_box_t *boxes,
                          uint8_t num_boxes)
{
    uint16_t *row = g_row;
    uint16_t oy;
    uint16_t ox;
    uint16_t y;
    uint8_t b;

    if (rgb565 == 0) {
        return;
    }
    lcd_window(0, 0, LCD_W - 1U, LCD_H - 1U);
    for (oy = 0; oy < 120U; ++oy) {
        const uint16_t *src = &rgb565[oy * 160U];
        for (ox = 0; ox < 160U; ++ox) {
            uint16_t c = src[ox];
            row[ox * 2U + 0U] = c;
            row[ox * 2U + 1U] = c;
        }
        for (y = 0; y < 2U; ++y) {
            lcd_push_row(row, LCD_W);
        }
    }

    /* 识别结果框（VGA 640×480 → 屏 320×240，÷2） */
    for (b = 0; b < num_boxes && b < 16U; ++b) {
        int16_t x0 = (int16_t)(boxes[b].x / 2);
        int16_t y0 = (int16_t)(boxes[b].y / 2);
        int16_t x1 = (int16_t)((boxes[b].x + boxes[b].w) / 2);
        int16_t y1 = (int16_t)((boxes[b].y + boxes[b].h) / 2);
        int16_t i;
        if (x0 < 0) { x0 = 0; }
        if (y0 < 0) { y0 = 0; }
        if (x1 >= (int16_t)LCD_W) { x1 = (int16_t)LCD_W - 1; }
        if (y1 >= (int16_t)LCD_H) { y1 = (int16_t)LCD_H - 1; }
        for (i = x0; i <= x1; ++i) {
            lcd_window((uint16_t)i, (uint16_t)y0, (uint16_t)i, (uint16_t)y0);
            lcd_cs(1U); GPIO_SetBits(LCD_DC_PORT, LCD_DC_PIN);
            lcd_spi_byte((uint8_t)(DISP_GREEN >> 8)); lcd_spi_byte((uint8_t)DISP_GREEN);
            lcd_cs(0U);
            lcd_window((uint16_t)i, (uint16_t)y1, (uint16_t)i, (uint16_t)y1);
            lcd_cs(1U); GPIO_SetBits(LCD_DC_PORT, LCD_DC_PIN);
            lcd_spi_byte((uint8_t)(DISP_GREEN >> 8)); lcd_spi_byte((uint8_t)DISP_GREEN);
            lcd_cs(0U);
        }
        for (i = y0; i <= y1; ++i) {
            lcd_window((uint16_t)x0, (uint16_t)i, (uint16_t)x0, (uint16_t)i);
            lcd_cs(1U); GPIO_SetBits(LCD_DC_PORT, LCD_DC_PIN);
            lcd_spi_byte((uint8_t)(DISP_GREEN >> 8)); lcd_spi_byte((uint8_t)DISP_GREEN);
            lcd_cs(0U);
            lcd_window((uint16_t)x1, (uint16_t)i, (uint16_t)x1, (uint16_t)i);
            lcd_cs(1U); GPIO_SetBits(LCD_DC_PORT, LCD_DC_PIN);
            lcd_spi_byte((uint8_t)(DISP_GREEN >> 8)); lcd_spi_byte((uint8_t)DISP_GREEN);
            lcd_cs(0U);
        }
        /* 位号文字（框左上角下方） */
        display_text((uint16_t)x0, (uint16_t)(y0 + 2), boxes[b].ref, DISP_WHITE, DISP_BLACK, 1U);
    }
}

/* ===================================================================== */
/* 5×7 文字                                                              */
/* ===================================================================== */
void display_text(uint16_t x, uint16_t y, const char *text, uint16_t fg, uint16_t bg,
                  uint8_t scale)
{
    if (scale == 0U) {
        scale = 1U;
    }
    while (*text != '\0' && x < LCD_W) {
        uint8_t ch = (uint8_t)*text++;
        uint8_t col;
        if (ch < 32U || ch > 127U) {
            ch = (uint8_t)'?';
        }
        {
            const uint8_t *glyph = g_ascii5x7[ch - 32U];
            for (col = 0; col < 6U; ++col) {
                uint8_t bits = (col < 5U) ? glyph[col] : 0x00U;
                uint8_t r;
                for (r = 0; r < 8U; ++r) {
                    uint16_t px = (uint16_t)(x + col * scale);
                    uint16_t py = (uint16_t)(y + r * scale);
                    uint16_t c = (bits & (1U << r)) ? fg : bg;
                    uint16_t dx, dy;
                    if (px >= LCD_W || py >= LCD_H) {
                        continue;
                    }
                    for (dy = 0; dy < scale; ++dy) {
                        for (dx = 0; dx < scale; ++dx) {
                            if ((px + dx) < LCD_W && (py + dy) < LCD_H) {
                                lcd_window((uint16_t)(px + dx), (uint16_t)(py + dy),
                                           (uint16_t)(px + dx), (uint16_t)(py + dy));
                                lcd_cs(1U);
                                GPIO_SetBits(LCD_DC_PORT, LCD_DC_PIN);
                                lcd_spi_byte((uint8_t)(c >> 8));
                                lcd_spi_byte((uint8_t)c);
                                lcd_cs(0U);
                            }
                        }
                    }
                }
            }
        }
        x = (uint16_t)(x + 6U * scale);
    }
}

/* ===================================================================== */
/* 状态叠加（§3.7 屏显文字策略）                                          */
/* ===================================================================== */
static const char *mode_text(display_mode_t m)
{
    switch (m) {
    case DISP_MODE_IDLE:     return "IDLE";
    case DISP_MODE_MONITOR:  return "MONITOR";
    case DISP_MODE_ALARM:    return "ALARM";
    case DISP_MODE_CUTOFF:   return "CUTOFF";
    case DISP_MODE_DEGRADED: return "DEGRADED";
    case DISP_MODE_RECOG:    return "RECOG";
    default:                 return "?";
    }
}

void display_draw_status(const display_status_t *st)
{
    char buf[48];
    uint16_t bg;
    uint16_t fg = DISP_WHITE;

    if (st == 0) {
        return;
    }

    /* 顶部状态条：模式 + 工位 + 继电器 + 电机 + 停靠 */
    switch (st->mode) {
    case DISP_MODE_MONITOR:  bg = 0x0010U; break;
    case DISP_MODE_ALARM:    bg = 0x8000U; break;
    case DISP_MODE_CUTOFF:   bg = 0x6000U; break;
    case DISP_MODE_DEGRADED: bg = 0x8000U; break;
    default:                 bg = DISP_BLACK; break;
    }

    display_text(2, 2, mode_text(st->mode), DISP_YELLOW, bg, 1U);

    /* MONITOR 界面保持干净：仅最高温 + 状态（§3.7） */
    {
        int t10 = (int)(st->t_max * 10.0f);
        if (t10 < 0) { t10 = 0; }
        snprintf(buf, sizeof(buf), "T=%d.%dC", t10 / 10, (t10 % 10) < 0 ? -(t10 % 10) : (t10 % 10));
        display_text(96, 2, buf, DISP_WHITE, bg, 1U);
    }
    snprintf(buf, sizeof(buf), "ST%d R%d M%d %s",
             (int)st->station, (int)st->relay, (int)st->motor_pwr,
             st->dock_ok ? "DOCK" : "----");
    display_text(180, 2, buf, DISP_GREEN, bg, 1U);

    /* 待机：同步语音文字（§3.7） */
    if (st->mode == DISP_MODE_IDLE || st->mode == DISP_MODE_CUTOFF) {
        if (st->line1[0] != '\0') {
            display_text(2, 224, st->line1, DISP_YELLOW, DISP_BLACK, 1U);
        }
    }

    /* ALARM / CUTOFF：元件名 + 锁定原因（§3.7） */
    if (st->mode == DISP_MODE_ALARM || st->mode == DISP_MODE_CUTOFF) {
        if (st->line1[0] != '\0') {
            display_text(2, 16, st->line1, DISP_RED, DISP_BLACK, 2U);
        }
        if (st->line2[0] != '\0') {
            display_text(2, 224, st->line2, DISP_YELLOW, DISP_RED, 1U);
        }
    }

    /* 兜底模式：常驻醒目降级警告（§7.14） */
    if (st->mode == DISP_MODE_DEGRADED) {
        display_text(2, 224, "WARNING: AREA ONLY, NO COMPONENT", DISP_WHITE, DISP_RED, 1U);
    }
    (void)fg;
}
