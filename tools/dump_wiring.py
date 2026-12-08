# -*- coding: utf-8 -*-
"""
从源码提取最终接线表（唯一来源 board_pins.h），输出 Markdown。
避免手工抄写导致的不一致。
"""
import os
import re

ROOT = r"C:\Users\yyn\Desktop\电路板过热保护器"
S31_PINS = os.path.join(ROOT, "01-host-esp32s31", "main", "boards", "cb_v1_1", "board_pins.h")
F103_PINS = os.path.join(ROOT, "02-slave-stm32f103", "User", "board_pins.h")
F103_CFG = os.path.join(ROOT, "02-slave-stm32f103", "User", "config.h")
LINK_PROTO = os.path.join(ROOT, "00-shared", "include", "link_proto.h")


def read(p):
    with open(p, encoding="utf-8", errors="ignore") as f:
        return f.read()


def defines(text):
    """提取所有 #define NAME VALUE，去掉行尾注释"""
    d = {}
    for m in re.finditer(r"^#define\s+(\w+)\s+([^\r\n/]*)", text, re.M):
        name = m.group(1)
        val = m.group(2).strip()
        d[name] = val
    return d


s31 = defines(read(S31_PINS))
f103 = defines(read(F103_PINS))
f103c = defines(read(F103_CFG))
proto = defines(read(LINK_PROTO))


def g(d, k, default="(未定义)"):
    return d.get(k, default)


def num(v):
    v = str(v).strip().strip("()").rstrip("uUlL")
    try:
        return int(v, 0)
    except Exception:
        return v


print("=" * 78)
print("最终接线表（从源码提取，唯一来源 board_pins.h）")
print("=" * 78)
print()

# ---------- 1. ESP32 P1 摄像头 ----------
print("## ESP32-S31 —— 摄像头（板载 DVP 18pin 座）")
print()
print("| 信号 | 宏 | GPIO |")
print("| --- | --- | --- |")

# P1 脚位映射（提示词16 §3.4 表）
P1_MAP = {
    39: 12, 55: 10, 46: 8, 8: 2, 9: 1, 12: 3, 15: 4,
    18: 6, 19: 7, 42: 11, 54: 9, 56: 16, 57: 15,
}

cam_items = [
    ("SCL", "BOARD_CAM_SCL_GPIO"),
    ("SDA", "BOARD_CAM_SDA_GPIO"),
    ("D0", "BOARD_CAM_D0_GPIO"),
    ("D1", "BOARD_CAM_D1_GPIO"),
    ("D2", "BOARD_CAM_D2_GPIO"),
    ("D3", "BOARD_CAM_D3_GPIO"),
    ("D4", "BOARD_CAM_D4_GPIO"),
    ("D5", "BOARD_CAM_D5_GPIO"),
    ("D6", "BOARD_CAM_D6_GPIO"),
    ("D7", "BOARD_CAM_D7_GPIO"),
    ("PCLK", "BOARD_CAM_PCLK_GPIO"),
    ("VSYNC", "BOARD_CAM_VSYNC_GPIO"),
    ("HREF", "BOARD_CAM_HSYNC_GPIO"),
]
for name, macro in cam_items:
    v = s31.get(macro)
    if v is None:
        print("| %s | %s | **未定义** | - |" % (name, macro))
        continue
    gv = num(v)
    print("| %s | `%s` | **IO%s** |" % (name, macro, gv))

print()
print("## ESP32-S31 —— UART 链路")
print()
print("| 信号 | 宏 | 值 |")
print("| --- | --- | --- |")
for macro, label in [
    ("BOARD_LINK_TX_GPIO", "TX"),
    ("BOARD_LINK_RX_GPIO", "RX"),
    ("BOARD_LINK_BAUD", "波特率"),
    ("BOARD_LINK_BAUD_LONG_WIRE", "长线波特率"),
]:
    print("| %s | `%s` | **%s** |" % (label, macro, num(g(s31, macro))))

print()
print("## ESP32-S31 —— 音频")
print()
print("| 信号 | 宏 | 值 |")
print("| --- | --- | --- |")
for macro in ["BOARD_AUDIO_I2S_BCLK_GPIO", "BOARD_AUDIO_I2S_WS_GPIO",
              "BOARD_AUDIO_I2S_DOUT_GPIO", "BOARD_AUDIO_I2S_DIN_GPIO",
              "BOARD_AUDIO_I2S_MCLK_GPIO",
              "BOARD_AUDIO_I2C_SDA_GPIO", "BOARD_AUDIO_I2C_SCL_GPIO",
              "BOARD_AUDIO_PA_CTRL_GPIO", "BOARD_AUDIO_SAMPLE_RATE"]:
    print("| %s | `%s` | %s |" % (macro, macro, num(g(s31, macro))))

print()
print("## ESP32-S31 —— TF 卡")
print()
print("| 信号 | 宏 | 值 |")
print("| --- | --- | --- |")
for macro in ["BOARD_SD_D0_GPIO", "BOARD_SD_D1_GPIO", "BOARD_SD_D2_GPIO",
              "BOARD_SD_D3_GPIO", "BOARD_SD_CLK_GPIO", "BOARD_SD_CMD_GPIO"]:
    print("| %s | `%s` | %s |" % (macro, macro, num(g(s31, macro))))

print()
print("## STM32F103")
print()
print("| 信号 | 宏 | 值 |")
print("| --- | --- | --- |")
for macro in ["LINK_TX_PIN", "LINK_RX_PIN", "LCD_SCK_PIN", "LCD_SDI_PIN",
              "LCD_CS_PIN", "LCD_DC_PIN", "LCD_RES_PIN", "LCD_LED_PIN",
              "MOTOR_PWMA_PIN", "MOTOR_PWMB_PIN",
              "MOTOR_AIN1_PIN", "MOTOR_AIN2_PIN",
              "MOTOR_BIN1_PIN", "MOTOR_BIN2_PIN",
              "KEY_SPARE_PIN", "KEY_ESTOP_PIN",
              "RELAY_PIN", "MOTOR_SW_PIN", "DOCK_PIN"]:
    v = f103.get(macro)
    if v is None:
        print("| %s | `%s` | **未定义** |" % (macro, macro))
    else:
        print("| %s | `%s` | %s |" % (macro, macro, v.strip('"')))

print()
print("## STM32F103 —— 关键常量（config.h）")
print()
print("| 项 | 宏 | 值 |")
print("| --- | --- | --- |")
for macro, label in [
    ("CFG_LINK_BAUD", "链路波特率"),
    ("CFG_LINK_BAUD_LONG_WIRE", "长线波特率"),
    ("CFG_LINK_WATCHDOG_MS", "链路 watchdog"),
    ("CFG_LINK_CMD_RESEND_MS", "命令重发间隔"),
    ("CFG_LINK_CMD_RETRY", "重发次数"),
    ("CFG_RELAY_ACTIVE_LEVEL", "继电器有效电平"),
    ("CFG_MOTOR_SW_ACTIVE_LEVEL", "负载开关有效电平"),
    ("CFG_KEY_LONG_PRESS_MS", "长按判定"),
]:
    print("| %s | `%s` | %s |" % (label, macro, num(g(f103c, macro))))

print()
print("## 帧契约（00-shared/link_proto.h）")
print()
print("| 项 | 宏 | 值 |")
print("| --- | --- | --- |")
for macro, label in [
    ("LINK_MAGIC0", "魔数 byte0"),
    ("LINK_MAGIC1", "魔数 byte1"),
    ("LINK_HEADER_BYTES", "帧头长度"),
    ("LINK_OVERHEAD_BYTES", "帧开销"),
    ("LINK_CRC16_POLY", "CRC 多项式"),
    ("LINK_CRC16_INIT", "CRC 初值"),
    ("LINK_MAX_PAYLOAD", "最大载荷"),
    ("LINK_THERMAL_PAYLOAD_BYTES", "热像帧载荷"),
    ("LINK_VISIBLE_PAYLOAD_BYTES", "可见光帧载荷"),
]:
    print("| %s | `%s` | %s |" % (label, macro, num(g(proto, macro))))

print()
print("=" * 78)
