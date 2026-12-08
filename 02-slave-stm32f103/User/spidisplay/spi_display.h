#ifndef __SPI_DISPLAY_H
#define __SPI_DISPLAY_H

#include <stdint.h>

/* SPI 热像显示（移植自 llc-5/STM-ESP-MAG160 的 STM32 端 main.c）
 *
 * 与参考版差异（仅集成所需）：
 *   - 参考版用 `int main()` + `while(1)` 独占整个 MCU；
 *     本工程 F103 还要跑按键/继电器/电机/看门狗，故拆成
 *     spi_display_init() 一次性初始化 + spi_display_poll() 每轮轮询一步。
 *   - 去掉 IWDG_ReloadCounter（本工程看门狗由 protect 模块统一喂）。
 *   - 去掉阻塞式 while：poll 收不到整包就立即返回，不拖慢主循环。
 */
void spi_display_init(void);

/* 轮询一步：返回 1 表示画了一行，0 表示没收到有效包 */
int spi_display_poll(void);

/* 底部状态条：传一行文本（如 "IDLE R0 T=27.3C"），内容不变则不重画 */
void spi_display_set_status(const char *line);

/* 统计查询（调试用），任一指针可为 NULL */
void spi_display_stats(uint16_t *ok, uint16_t *timeout, uint16_t *magic,
                       uint16_t *xor_err, uint16_t *row_err, uint16_t *frames);

#endif
