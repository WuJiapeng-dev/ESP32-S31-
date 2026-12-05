/**
 * @file link.h
 * @brief 模块 08 · 3.8 F103 端 UART 链路（USART1 + DMA 收帧 + 解析/应答）—— 头文件
 *
 * 契约：00-shared/include/link_proto.h（帧）+ contract.h（数据）+ event_bus.h（事件）
 *
 * 【本模块引脚落值（§17 Final-2026-12-05）】
 *   USART1_TX : PA9  → S31 IO13 (UART1_RX)   （S31 侧 IO13 装 10K 上拉）
 *   USART1_RX : PA10 ← S31 IO38 (UART1_TX)
 *   波特率    : 4.5 Mbps 8N1（>20 cm 降 3 Mbps）；USART1 + DMA（RX 用 DMA1_Channel5）
 *
 * 【职责（提示词 08 任务 4）】
 *   - USART1+DMA 收帧，状态机解析（魔数同步 / len 校验 / CRC 校验 / seq 去重）
 *   - 对命令帧回 0x04 应答，回显 ack_type 与 seq
 *   - 解析失败丢帧计数，并放入状态帧上报
 *   - 链路 watchdog：500 ms 无有效帧 → 本地自主断继电器 + 切电机（§17 失效安全）
 *
 * 【本文件为纯 C（AC5 不支持 C++17，§11.6）】
 */
#ifndef F103_LINK_H
#define F103_LINK_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#include "link_proto.h"
#include "contract.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ===================================================================== */
/* 链路运行参数（集中配置在 config.h；此处仅给编译期兜底默认）              */
/* ===================================================================== */
#ifndef F103_LINK_BAUD
#define F103_LINK_BAUD            4500000U   /* 4.5 Mbps（§3.8）              */
#endif
#ifndef F103_LINK_LONG_WIRE
#define F103_LINK_LONG_WIRE       0U         /* >20 cm 置 1 → 3 Mbps          */
#endif
#ifndef F103_LINK_WATCHDOG_MS
#define F103_LINK_WATCHDOG_MS     500U       /* 500 ms 无有效帧→失效安全（§17）*/
#endif
#ifndef F103_LINK_ACK_TXQ_DEPTH
#define F103_LINK_ACK_TXQ_DEPTH   8U
#endif
#ifndef F103_LINK_RX_DMA_SIZE
#define F103_LINK_RX_DMA_SIZE     2048U      /* DMA 环形接收缓冲（F103 RAM 20 KB） */
#endif
/* ⚠ F103 只有 20 KB SRAM（§3.7）。最大可接收帧 = 热像帧 7+9600 = 9607 B；
 * 可见光帧 38407 B **超出 F103 物理能力**，按 §3.7「可见光仅识别期间」由 S31 侧
 * 降采样/裁剪后发送（见 README_07 §6 已知限制 L-01），F103 端不缓存整帧。
 * 组装缓冲必须按"可接收最大帧长"而非 §11.1 全局 max payload 40000 分配，
 * 否则 40007 B 的静态缓冲直接撑爆 20 KB RAM（armlink L6406E 实测）。 */
#ifndef F103_LINK_MAX_RX_FRAME
#define F103_LINK_MAX_RX_FRAME    (LINK_OVERHEAD_BYTES + LINK_THERMAL_PAYLOAD_BYTES)  /* 9607 */
#endif
#ifndef F103_LINK_CMD_REPEAT_GUARD
#define F103_LINK_CMD_REPEAT_GUARD 1U        /* 相同 seq 去重（§11.6）        */
#endif

/* 链路统计（可放入 0x02 状态帧的 detail 上报） */
typedef struct {
    uint32_t rx_frames;        /* 成功解析帧数 */
    uint32_t rx_bytes;
    uint32_t crc_errors;       /* CRC 错 */
    uint32_t len_errors;       /* 长度非法 */
    uint32_t type_errors;      /* 类型非法 */
    uint32_t magic_errors;     /* 魔数失步 */
    uint32_t dma_overflows;    /* DMA 缓冲环绕丢字节 */
    uint32_t seq_duplicates;   /* 重复 seq 丢弃 */
    uint32_t ack_sent;         /* 发出的 0x04 应答数 */
    uint32_t ack_dropped;      /* 应答队列满丢弃 */
    uint32_t watchdog_resets;  /* watchdog 触发次数 */
} link_stats_t;

/* 收到的命令帧（去重后） */
typedef struct {
    uint8_t cmd;
    int16_t arg;
    uint8_t seq;
    uint32_t rx_ms;            /* 收帧时刻（F103 ms 时基） */
} link_cmd_rx_t;

/* 最近一次收到热像帧的信息（行指针在 link 模块内，供显示模块取用） */
typedef struct {
    const uint16_t *pixels;    /* 80×60 RGB565，行优先 */
    uint16_t width;
    uint16_t height;
    uint32_t seq;              /* 帧计数（F103 侧累计有效热像帧数） */
    uint32_t rx_ms;
} link_thermal_view_t;

/* 最近一次状态帧（0x02） */
typedef struct {
    link_status_payload_t payload;
    uint32_t rx_ms;
} link_status_view_t;

/* 回调：收到一条有效命令（已 CRC 校验 + seq 去重；调用方负责执行） */
typedef void (*link_cmd_callback_t)(const link_cmd_rx_t *cmd);
/* 回调：watchdog 触发（500 ms 无有效帧）——调用方应本地断继电器+切电机 */
typedef void (*link_watchdog_callback_t)(void);

/* ===================================================================== */
/* API                                                                   */
/* ===================================================================== */

/** @brief 初始化 USART1（PA9/PA10, DMA RX）+ 解析状态机（不启动中断？此处一并启动） */
void link_init(void);

/** @brief 主循环轮询：抽干 DMA 环形缓冲、解析、去重、生成应答（应在 10 ms 内调用一次） */
void link_poll(uint32_t now_ms);

/**
 * @brief 发送热像帧（9600 B payload，§11.1 0x01）
 * @return true 已入队
 */
bool link_send_thermal(const uint16_t *pixels_80x60);

/** @brief 发送状态帧（8 B payload，1 Hz，§11.1 0x02） */
bool link_send_status(const link_status_payload_t *status);

/** @brief 发送可见光帧（38400 B payload，识别期间，§11.1 0x05） */
bool link_send_visible(const uint16_t *pixels_160x120);

/**
 * @brief 发送命令帧（F103 侧一般为回 ack 或上报按键事件，§11.1 0x03）
 * @note F103 上报按键事件时用 cmd 10/11/12（§6 / §17）
 */
bool link_send_cmd(uint8_t cmd, int16_t arg, uint8_t seq);

/** @brief 发送 0x04 应答帧 */
bool link_send_ack(uint8_t ack_type, uint8_t seq, uint8_t ok);

/** @brief 注册命令回调（收到有效命令时调用，默认在 link_poll 上下文） */
void link_set_cmd_callback(link_cmd_callback_t cb);

/** @brief 注册 watchdog 回调（500 ms 无有效帧时调用一次） */
void link_set_watchdog_callback(link_watchdog_callback_t cb);

/** @brief 取最近热像帧视图（未收到过返回 false） */
bool link_get_thermal_view(link_thermal_view_t *out);

/** @brief 取最近状态帧视图 */
bool link_get_status_view(link_status_view_t *out);

/** @brief 取统计 */
void link_get_stats(link_stats_t *out);

/** @brief 最近一次有效帧时刻（ms）；0 表示从未收到 */
uint32_t link_last_rx_ms(void);

/** @brief 链路是否存活（最近 WATCHDOG 窗口内有有效帧） */
bool link_alive(uint32_t now_ms);

/** @brief USART1 IRQ 入口（由 stm32f10x_it.c 的 USART1_IRQHandler 调用） */
void link_usart1_irq_handler(void);

/** @brief DMA1_Channel5 IRQ 入口（RX DMA 半满/全满） */
void link_dma1_ch5_irq_handler(void);

#ifdef __cplusplus
}
#endif

#endif /* F103_LINK_H */
