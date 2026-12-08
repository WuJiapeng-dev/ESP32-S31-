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
 * 4.1 OV2640/OV5640 摄像头 —— 板载 DVP 18pin 座（2026-12-08 改回）
 *
 * 【重大修正】提示词16 曾把摄像头迁到 P1 外露排针，那是**错误假设**。
 *   实测实物：开发板 ESP32-S31 CB V1.1 **自带 DVP 18pin 摄像头座**，
 *   插上 OV2640 模组即可，不需要也不应该接到 P1。
 *
 * 【依据】慧勤智远官方例程（13_dvp_camera，实测可用）
 *   3. 程序源码\1，基础例程\basic__routines\13_dvp_camera\main\APP\DVP_CAM\app_video.h
 *
 *   DVP_SCCB_I2C_SCL_PIN      = 1
 *   DVP_SCCB_I2C_SDA_PIN      = 0
 *   DVP_PCLK_PIN              = 54
 *   DVP_VSYNC_PIN             = 56
 *   DVP_DE_PIN                = 57
 *   DVP_D0..D7_PIN            = 46,47,48,49,50,51,52,53
 *   DVP_CAM_SENSOR_RESET_PIN  = 60
 *   DVP_CAM_SENSOR_PWDN_PIN   = -1  (接地, 不交驱动)
 *   DVP_XCLK_PIN              = -1  (模组自带晶振)
 *
 * 【为什么提示词16 的 P1 方案是错的】
 *   当时以为板载座"占用太多推荐脚、P1 复用不可行"，于是把摄像头挪到 P1。
 *   但 P1 上那些脚（IO8/9/12/15/18/19/42）正是板载 RGB LCD 的
 *   DATA0/DATA1/DATA4/DATA7/DATA10/DATA11，并非空闲资源。
 *   而板载 DVP 座本来就是给摄像头用的，改动毫无必要且引入风险。
 *
 * 【裁决】以实物+官方例程为准，恢复板载 DVP 原生引脚。
 *   此项推翻了提示词16 的迁移决定，依据是实测硬件，非主观偏好。
 * --------------------------------------------------------------------- */
#ifndef BOARD_CAM_PRESENT
#define BOARD_CAM_PRESENT         1   /* 摄像头走板载 DVP 座 */
#endif
#define BOARD_CAM_ON_P1_EXTERNAL  0   /* 不再经 P1；板载座直插 */
#define BOARD_CAM_SCCB_BITBANG    0   /* 板载 SCCB 走硬件 I2C（与 ES8389 共用 IO0/IO1 总线） */

/* SCCB：IO1 = SCL，IO0 = SDA（与 ES8389 I2C 共用总线，地址不同不冲突） */
#define BOARD_CAM_SCL_GPIO        1
#define BOARD_CAM_SDA_GPIO        0

/* 8 位并口数据（板载 DVP 座原生网络） */
#define BOARD_CAM_D0_GPIO         46
#define BOARD_CAM_D1_GPIO         47
#define BOARD_CAM_D2_GPIO         48
#define BOARD_CAM_D3_GPIO         49
#define BOARD_CAM_D4_GPIO         50
#define BOARD_CAM_D5_GPIO         51
#define BOARD_CAM_D6_GPIO         52
#define BOARD_CAM_D7_GPIO         53

/* 同步与时钟 */
#define BOARD_CAM_PCLK_GPIO       54
#define BOARD_CAM_VSYNC_GPIO      56
#define BOARD_CAM_HSYNC_GPIO      57   /* DE / HREF */

/* 电源控制脚 */
#define BOARD_CAM_XCLK_NONE       1    /* 模组自带晶振，XCLK 不输出 */
#define BOARD_CAM_RESET_NONE      0    /* RESET 由 IO60 驱动 */
#define BOARD_CAM_PWDN_NONE       1    /* PWDN 网络接地，不交驱动管理 */
#define BOARD_CAM_XCLK_GPIO      (-1)
#define BOARD_CAM_RESET_GPIO      60
#define BOARD_CAM_PWDN_GPIO      (-1)

/* 4.2 TF 卡板载 SDMMC 4-bit 槽（模块 02/01 存储）
 *
 * 【2026-12-08 修正】此前 D0-D3 整体错位（写成 22/23/20/21），
 *   导致 4 位数据线全接错，SD 卡必然读不出。
 *   官方例程 15_sdcard/components/BSP/SDMMC/sdmmc.h 实测值：
 *     SDMMC_PIN_CLK = 24, CMD = 25, D0 = 20, D1 = 21, D2 = 22, D3 = 23 */
#define BOARD_SD_D0_GPIO          20
#define BOARD_SD_D1_GPIO          21
#define BOARD_SD_D2_GPIO          22
#define BOARD_SD_D3_GPIO          23
#define BOARD_SD_CLK_GPIO         24
#define BOARD_SD_CMD_GPIO         25

/* 4.3 音频：ES8389 + NS4150B 功放 + 板载双 MEMS 麦克风（全部板载，不占 P1）
 *
 * 【来源】慧勤智远 ESP32-S31 CB V1.1 官方例程
 *   3. 程序源码\1，基础例程\basic__routines\20_recoding\components\BSP\MYI2S\myi2s.h
 *   3. 程序源码\1，基础例程\basic__routines\20_recoding\components\BSP\MYES8389\myes8389.h
 *   官方例程 19_music（放音）与 20_recoding（录音）实测可用，引脚以例程为准。
 *
 * 【I2S 引脚（关键，此前本工程缺失）】
 *   BCLK = IO3  <- ES8389_SCLK
 *   WS   = IO4  <- ES8389_LRCK
 *   DOUT = IO5  -> ES8389_DSDIN   （S31 播放数据输出）
 *   DIN  = IO6  <- ES8389_SDOUT   （S31 录音数据输入）
 *   MCLK = 无    （模组无 MCLK，时钟由 BCLK 派生）
 *
 * 【注意】这 4 个脚是板载固定网络，与 P1 排针无关，不得挪作他用。 */
#define BOARD_AUDIO_I2S_BCLK_GPIO 3
#define BOARD_AUDIO_I2S_WS_GPIO   4
#define BOARD_AUDIO_I2S_DOUT_GPIO 5
#define BOARD_AUDIO_I2S_DIN_GPIO  6
#define BOARD_AUDIO_I2S_MCLK_GPIO (-1)   /* 无 MCLK */

#define BOARD_AUDIO_I2C_SDA_GPIO  0
#define BOARD_AUDIO_I2C_SCL_GPIO  1
#define BOARD_AUDIO_PA_CTRL_GPIO  7    /* 双功放 U4/U5 共用使能，同发单声道 */
#define BOARD_AUDIO_SAMPLE_RATE   16000
#define BOARD_AUDIO_SPEAKER_L_R_SAME 1  /* L=R=同一路单声道（§3.4） */

/* 麦克风是否在位（板载双 MEMS，已随板到货）。
 *
 * 【2026-12-08 修正】此前默认 0（"麦克风未到货"）是错误判断：
 *   板卡 ESP32-S31 CB V1.1 自带板载双 MEMS 麦克风，官方例程 20_recoding
 *   用 ES8389 ADC -> I2S RX 实测可录音。故改为 1，启用真麦识别路径。
 *
 * 0 = 强制走 audio_sim_inject() 注入（调试用，可在 sdkconfig 里覆盖）
 * 1 = 启用 ES8389 ADC -> I2S RX -> ESP-SR MultiNet 真麦识别 */
#ifndef BOARD_MIC_PRESENT
#define BOARD_MIC_PRESENT         1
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
