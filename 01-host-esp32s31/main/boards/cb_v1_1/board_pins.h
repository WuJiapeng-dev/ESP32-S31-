/**
 * @file board_pins.h
 * @brief 板级引脚集中配置 —— 慧勤智远 ESP32-S31 CB V1.1（N16R16V）
 *
 * 【唯一落值源】《项目总起大纲》§17 接线落值表 v1 + 工程根 WIRING.md（Final-2026-12-05）
 * 业务代码只引用这些宏，不得直接写 GPIO 号（§10 / §11.7 / §6 可配置性分层）。
 * 改引脚只改本文件（+同步 §17 + WIRING.md），业务代码零改动。
 *
 * 【不可用引脚（§17）】IO16 / IO17 / IO18 芯片 NC；P1 第 6 脚 IO18 为空脚，不可用。
 *
 * 【本模块（08 链路）实际使用】UART1_TX=IO38、UART1_RX=IO13（IO13 装 10K 上拉）
 */
#ifndef BOARD_PINS_H
#define BOARD_PINS_H

/* C/C++ 双兼容：本头被 .c（cam_sccb.c / cam_dvp.c）与 .cpp 同时包含，
 * 故只能用 <stdint.h>，不能用 C++ 专属的 <cstdint>。 */
#include <stdint.h>

/* ESP-IDF 驱动头只在需要时引入：纯计算模块（如 04 的音频逻辑、03 判定、05 电源）
 * include 本头只是想拿引脚宏，不应被迫依赖 uart/gpio 驱动（否则缺 REQUIRES 即编译失败）。
 * 需要驱动类型的模块（08 link）定义 BOARD_PINS_NEED_DRIVERS 后再 include。 */
#ifdef BOARD_PINS_NEED_DRIVERS
#include "driver/gpio.h"
#include "driver/uart.h"
#endif

/* ===================================================================== */
/* 0. 板卡标识                                                            */
/* ===================================================================== */
#define BOARD_NAME                "cb_v1_1"
#define BOARD_CHIP                "ESP32-S31 N16R16V"
#define BOARD_WIRING_REV          "Final-2026-12-05"

/* ===================================================================== */
/* 1. 芯片 NC 引脚（§17，硬约束：任何功能不得占用）                        */
/* ===================================================================== */
#define BOARD_IO16_NC             16
#define BOARD_IO17_NC             17
/* IO18：芯片本身存在（TOUCH12）。提示词16 §3.1 已实机实测 P1 第 6 脚可翻转，
 * 故本板 IO18 可用，已分配为摄像头 D5。此宏仅作历史标注，不得再据此禁用 IO18。 */
#define BOARD_IO18_NC             18
#define BOARD_IO18_BOARD_EXPOSED  1   /* P1 第 6 脚实测可用（§3.1 证据） */

/* ===================================================================== */
/* 2. S31 ↔ F103 链路（§17：UART 主路；位 bang 退路默认关）                */
/*    UART1 经 GPIO 矩阵落 IO38(TX) / IO13(RX)                            */
/* ===================================================================== */
/* UART 端口号 1（UART_NUM_1 的数值；不在纯逻辑模块引入 uart.h） */
#define BOARD_LINK_UART_PORT_NUM  1
#ifdef BOARD_PINS_NEED_DRIVERS
#define BOARD_LINK_UART_PORT      UART_NUM_1
#endif
#define BOARD_LINK_TX_GPIO        38   /* → F103 PA10 (USART1_RX)            */
#define BOARD_LINK_RX_GPIO        13   /* ← F103 PA9  (USART1_TX)，10K 上拉  */
#define BOARD_LINK_BAUD           4500000   /* 4.5 Mbps 8N1（§3.8）          */
#define BOARD_LINK_BAUD_LONG_WIRE 3000000   /* >20 cm 走线降 3 Mbps（§17）   */
#ifdef BOARD_PINS_NEED_DRIVERS
#define BOARD_LINK_RX_PULLUP      GPIO_PULLUP_ENABLE  /* IO13 10K 上拉（§17）*/
#endif

/* 上位/下位共用：>20 cm 走线请置 1，自动降 3 Mbps */
#ifndef BOARD_LINK_LONG_WIRE_20CM
#define BOARD_LINK_LONG_WIRE_20CM 0
#endif

/* 位 bang 退路（§3.8 退路，默认关；spike 达标则不启用） */
#ifndef BOARD_LINK_BITBANG
#define BOARD_LINK_BITBANG        0
#endif
#define BOARD_BB_CLK_GPIO         38   /* 退路：CLK/DATA/READY 落到原 UART 脚位 */
#define BOARD_BB_DATA_GPIO        13
/* 退路 READY 原用 IO12；提示词16 起 IO12 已改派摄像头 D3，退路改用 IO37（P1.14）。
 * 注意：IO37 是 strapping（JTAG 源选择，上电默认浮空），仅在本退路启用时占用。 */
#define BOARD_BB_READY_GPIO       37

/* ===================================================================== */
/* 3. 执行端移交 F103（§17：S31 无额外 GPIO，仅发令+监督）                 */
/*    ！提示词16 起 S31 侧不再持有任何执行端 GPIO：                          */
/*      IO12 已改派摄像头 D3，原「深睡/总负载使能」语义移交 F103 经 CMD_PWR_CUT */
/*      自关机路径：S31 发 CMD_PWR_CUT → F103 PB6 拉低断负载 → esp_deep_sleep  */
/* ===================================================================== */
/* 已废弃（保留宏名避免遗留引用编译失败，值为 -1 表示"不在 S31 上"） */
#define BOARD_PWR_LOAD_EN_GPIO    (-1) /* 已移交 F103 PB6（见 §5.1 深睡语义） */
#define BOARD_RELAY_GPIO_F103     5    /* F103 PB5：继电器 IN，低电平吸合（参考）*/
#define BOARD_MOTOR_SW_GPIO_F103  6    /* F103 PB6：负载开关 EN，高=通（参考）   */
#define BOARD_DOCK_SENSOR_F103    7    /* F103 PB7：到站传感器，一期预留不装     */

/* ===================================================================== */
/* 4. 座与外设（§17 / WIRING.md）                                          */
/* ===================================================================== */
/* ---------------------------------------------------------------------
 * 4.1 OV2640/OV5640 摄像头 —— 提示词16 起改为「P1 外露排针外接」
 *
 * 【变更原因】原板载 DVP 18pin 座占用了几乎全部摄像头推荐脚，
 *   与 P1 复用不可行；现改为模块经杜邦线接 P1 外露排针。
 *
 * 【前置验证结论（提示词16 §3，实机实测）】
 *   §3.1 P1 第 6 脚（IO18）可翻转 → D5 用 IO18，不需退路 IO37
 *   §3.2 DVP 走 GPIO matrix 可行 → esp_cam_new_dvp_ctlr 用 P1 脚位返回 ESP_OK
 *   §3.3 XCLK：模组自带 24MHz 晶振 → XCLK 悬空（BOARD_CAM_XCLK_NONE=1）
 *
 * 【接线前提】
 *   · 触摸 FPC 必须物理拔掉（IO39=TP_RST、IO55=TP_INT 被 SCCB 占用）
 *   · RESET 不接 S31：模块 RST 经外部 10K 上拉到 3.3V
 *   · PWDN 直接接 GND
 *
 * 【与板载座的关系】本块启用后，板载 DVP 座整座空置，不得再用。
 * --------------------------------------------------------------------- */
#ifndef BOARD_CAM_PRESENT
#define BOARD_CAM_PRESENT         1   /* 提示词16 §6.1：默认摄像头已装 */
#endif
#define BOARD_CAM_ON_P1_EXTERNAL  1   /* 摄像头经 P1 外露排针 */
#define BOARD_CAM_SCCB_BITBANG    1   /* SCCB 走 GPIO 位 bang（非 I2C 外设） */

/* SCCB：IO39 / IO55（原触摸 TP_RST / TP_INT 网络，板上已有 10K 上拉） */
#define BOARD_CAM_SCL_GPIO        39   /* P1 第 12 脚；触摸 FPC 必须拔 */
#define BOARD_CAM_SDA_GPIO        55   /* P1 第 10 脚；触摸 FPC 必须拔 */

/* 8 位并口数据（GPIO matrix 映射，§3.2 已实测可行） */
#define BOARD_CAM_D0_GPIO         46   /* P1 第 8 脚  ADC1_CH2_N，普通 IO 非 strapping */
#define BOARD_CAM_D1_GPIO         8    /* P1 第 2 脚  RGB LCD DB0 组，走 matrix */
#define BOARD_CAM_D2_GPIO         9    /* P1 第 1 脚  同上 */
#define BOARD_CAM_D3_GPIO         12   /* P1 第 3 脚  原深睡控制，本轮释放 */
#define BOARD_CAM_D4_GPIO         15   /* P1 第 4 脚  同上组 */
#define BOARD_CAM_D5_GPIO         18   /* P1 第 6 脚  §3.1 实测 PASS（首选，非退路 IO37） */
#define BOARD_CAM_D6_GPIO         19   /* P1 第 7 脚  同上组 */
#define BOARD_CAM_D7_GPIO         42   /* P1 第 11 脚 原 DVP_PWDN；板上 10K 下拉可被推挽覆盖 */

/* 同步与时钟（芯片 DVP 推荐脚，IO MUX 直连，无风险） */
#define BOARD_CAM_PCLK_GPIO       54   /* P1 第 9 脚  芯片推荐 PCLK */
#define BOARD_CAM_VSYNC_GPIO      56   /* P1 第 16 脚 芯片推荐 VSYNC */
#define BOARD_CAM_HSYNC_GPIO      57   /* P1 第 15 脚 芯片推荐 HREF（DE） */

/* 电源控制脚：本方案不使用 */
#define BOARD_CAM_XCLK_NONE       1    /* 模组自带 24MHz 晶振，XCLK 悬空 */
#define BOARD_CAM_RESET_NONE      1    /* RESET 由外部 10K 上拉，S31 不接 */
#define BOARD_CAM_PWDN_NONE       1    /* PWDN 直接接 GND */
/* 保留宏名（旧代码/文档引用），值为 -1 表示"不在 S31 上" */
#define BOARD_CAM_XCLK_GPIO      (-1)
#define BOARD_CAM_RESET_GPIO     (-1)
#define BOARD_CAM_PWDN_GPIO      (-1)

/* 4.2 TF 卡板载 SDMMC 4-bit 槽（模块 02/01 存储） */
#define BOARD_SD_D0_GPIO          22
#define BOARD_SD_D1_GPIO          23
#define BOARD_SD_D2_GPIO          20
#define BOARD_SD_D3_GPIO          21
#define BOARD_SD_CLK_GPIO         24
#define BOARD_SD_CMD_GPIO         25

/* 4.3 音频：ES8389（I2C 与 SCCB 共用 IO0/IO1）+ I2S 板载固定 + PA_CTRL=IO7 */
#define BOARD_AUDIO_I2C_SDA_GPIO  0
#define BOARD_AUDIO_I2C_SCL_GPIO  1
#define BOARD_AUDIO_PA_CTRL_GPIO  7    /* 双功放 U4/U5 共用使能，同发单声道 */
#define BOARD_AUDIO_SAMPLE_RATE   16000
#define BOARD_AUDIO_SPEAKER_L_R_SAME 1  /* L=R=同一路单声道（§3.4） */
/* 麦克风是否已在位（板载双 MEMS）。
 * 0 = 未到货：语音识别走 audio_sim_inject() / 串口 sim <cmdId> 注入；
 * 1 = 已到货：启用 ESP-SR MultiNet 真麦识别。
 * 一期交付时麦克风尚未到货，故默认 0；接板后置 1 并重新编译。 */
#ifndef BOARD_MIC_PRESENT
#define BOARD_MIC_PRESENT         0
#endif

/* ===================================================================== */
/* 5. F103 侧引脚（同样以 §17 落值；写在共享头便于两端对照）              */
/* ===================================================================== */
#define F103_UART_TX_PIN          "PA9"   /* → S31 IO13 */
#define F103_UART_RX_PIN          "PA10"  /* ← S31 IO38 */
#define F103_RELAY_PIN            "PB5"   /* 低电平吸合 */
#define F103_MOTOR_SW_PIN         "PB6"   /* 高=通 */
#define F103_KEY_SPARE_PIN        "PB0"   /* 内部上拉，对地，100nF */
#define F103_KEY_ESTOP_PIN        "PB1"   /* 内部上拉，对地，100nF，软件锁存 */
#define F103_DOCK_SENSOR_PIN      "PB7"   /* 一期预留 */

#endif  // BOARD_PINS_H
