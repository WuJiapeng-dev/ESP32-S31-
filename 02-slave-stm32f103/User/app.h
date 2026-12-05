/**
 * @file app.h
 * @brief 模块 07 · F103 应用层（显示刷新 / 运动指令 / 软到站 / 按键事件上报）
 *
 * 引脚落值：见 board_pins.h（§17）。
 */
#ifndef APP_F103_H
#define APP_F103_H

#include <stdint.h>
#include <stdbool.h>

#include "display.h"

/** @brief 应用初始化（显示 + 运动 + 按键 + 执行端 + 链路） */
void app_init(void);

/** @brief 主循环单步（建议每 5 ms 调用一次） */
void app_loop(uint32_t now_ms);

/** @brief 运动命令入口（来自链路 cmd 4–9，§11.1） */
void app_on_motion_cmd(uint8_t cmd, int16_t arg);

/** @brief 工位移动入口（cmd1 arg=工位号）/ 停靠（cmd2） */
void app_on_move_cmd(uint8_t station);
void app_on_dock_cmd(void);

/** @brief 设置当前屏显模式/文字（由 app 层内部与链路状态帧驱动） */
void app_set_display_status(const display_status_t *st);

#endif /* APP_F103_H */
