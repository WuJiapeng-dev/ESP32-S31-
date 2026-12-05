/**
 * @file uart_link.h
 * @brief 模块 08 · 3.8 S31 端硬件 UART 链路驱动（GpioLink）—— 头文件
 *
 * 契约：00-shared/include/link_proto.h（帧）+ contract.h（数据）+ event_bus.h（事件）
 *
 * 【本模块引脚落值（§17 Final-2026-12-05）】
 *   UART 外设 : UART1（经 GPIO 矩阵落到 P1 排针）
 *   TX        : GPIO38  → F103 PA10 (USART1_RX)
 *   RX        : GPIO13  ← F103 PA9  (USART1_TX)，IO13 装 10K 上拉到 3.3V
 *   波特率    : 4.5 Mbps 8N1（>20 cm 走线降 3 Mbps）
 *   DMA       : TX/RX 均 DMA（ESP-IDF uart_driver_install + ring buffer）
 *   位 bang 退路（默认关，BOARD_LINK_BITBANG=0）：CLK/DATA/READY 三线，另行编排
 *
 * 【职责】
 *   - 发送：按优先级发送 命令帧/状态帧/热像帧/可见光帧；命令帧 seq+ack 200ms 超时重发×3；
 *   - 接收：环形缓冲 + 断帧状态机（魔数同步/len/type/CRC 校验），坏帧丢弃并计数；
 *   - 流控：seq+ack+接收缓冲水位（无 READY 线，§3.8）；水位超限暂停热像投递，不丢命令帧；
 *   - 队列满时丢最旧热像帧、保最新（§11.6）。
 *
 * @note 类名遵循 §10「每模块一个类」：GpioLink。
 */
#ifndef UART_LINK_H
#define UART_LINK_H

#include <cstdint>
#include <cstddef>

#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "freertos/stream_buffer.h"
#include "driver/uart.h"
#include "driver/gpio.h"
#include "hal/uart_types.h"

#include "contract.h"
#include "link_proto.h"
#include "event_bus.h"

/** 链路发送帧的优先级（§3.8：命令/状态帧优先抢占热像流） */
enum class LinkPriority : uint8_t {
    kThermal = 0,   // 热像帧（可丢）
    kVisible = 1,   // 可见光帧（识别期间）
    kStatus = 2,    // 状态帧 1 Hz（不丢）
    kCommand = 3,   // 命令帧（不丢，带 seq+ack）
};

/** 发送队列条目 */
struct LinkTxItem {
    LinkPriority priority;
    uint8_t type;
    uint16_t payload_len;
    uint8_t *payload;      // PSRAM 分配；消费后释放（命令/状态为小缓冲，热像为池化帧）
};

/** 链路统计（状态帧/日志上报用） */
struct LinkStats {
    uint32_t tx_frames;
    uint32_t tx_bytes;
    uint32_t rx_frames;
    uint32_t rx_crc_errors;
    uint32_t rx_len_errors;
    uint32_t rx_type_errors;
    uint32_t tx_dropped_thermal;   // 队列满丢最旧热像帧计数
    uint32_t cmd_ack_timeouts;     // 命令帧重传耗尽次数
    uint32_t cmd_resent;           // 命令帧重发次数
    uint32_t ring_overflow;        // 接收流缓冲溢出
    uint32_t last_rx_ms;
};

/**
 * @brief S31 端 UART 链路对象（单例）
 *
 * 生命周期：Initialize() → Start() → ... → Stop() → Deinitialize()
 * 事件：收到 F103 命令帧 → Schedule(EVT_CMD_RX)；ack 超时耗尽 → Schedule(EVT_LINK_FAULT)
 */
class GpioLink {
public:
    static GpioLink &GetInstance();

    GpioLink(const GpioLink &) = delete;
    GpioLink &operator=(const GpioLink &) = delete;

    /** @brief 初始化 UART1 + DMA + 队列（不启动任务） */
    esp_err_t Initialize();

    /** @brief 启动 rx/tx 两个任务 */
    esp_err_t Start();

    /** @brief 停止任务并释放 UART */
    esp_err_t Stop();

    /** @brief 发送热像帧（9600 B RGB565 80×60）；队列满时丢最旧热像帧 */
    esp_err_t SendThermalFrame(const uint16_t *pixels_80x60);

    /** @brief 发送可见光帧（38400 B RGB565 160×120，仅识别期间） */
    esp_err_t SendVisibleFrame(const uint16_t *pixels_160x120);

    /** @brief 发送状态帧（§11.1 8 B，1 Hz） */
    esp_err_t SendStatus(uint8_t state, float t_max, uint8_t station,
                         uint8_t relay, uint8_t motor_pwr);

    /**
     * @brief 发送命令帧并等待 ack
     * @param cmd  cmd 1–12（§11.1）
     * @param arg  参数
     * @param seq  序号（1–255 循环）
     * @param ack_timeout_ms 0 = 使用默认 200ms×3 重传策略；>0 = 单次等待
     */
    esp_err_t SendCommand(uint8_t cmd, int16_t arg, uint8_t seq,
                          uint32_t ack_timeout_ms = 0);

    /** @brief 接收缓冲水位百分比（§3.8 流控；≥75% 应暂停热像投递） */
    uint8_t RxWatermarkPercent() const;

    /** @brief 取得只读统计 */
    const LinkStats &stats() const { return stats_; }

    /** @brief 最近一次有效帧接收时刻（ms），供 >2 s 无帧判故障 */
    uint32_t LastRxMs() const { return stats_.last_rx_ms; }

    /** @brief 已发送命令的 seq 历史（调试/单测） */
    uint8_t LastSentSeq() const { return last_sent_seq_; }

private:
    GpioLink();
    ~GpioLink() = default;

    static void RxTask(void *arg);
    static void TxTask(void *arg);
    void RunRx();
    void RunTx();

    esp_err_t Enqueue(LinkPriority prio, uint8_t type,
                      const uint8_t *payload, uint16_t payload_len,
                      bool allow_drop_oldest_thermal);
    void HandleReceivedFrame(uint8_t type, const uint8_t *payload, uint16_t len);
    void WaitAck(uint8_t seq, uint32_t timeout_ms);

    bool initialized_ = false;
    bool running_ = false;
    TaskHandle_t rx_task_ = nullptr;
    TaskHandle_t tx_task_ = nullptr;
    QueueHandle_t tx_queue_ = nullptr;
    StreamBufferHandle_t rx_stream_ = nullptr;
    SemaphoreHandle_t ack_sem_ = nullptr;

    volatile uint8_t acked_seq_ = 0;
    volatile bool acked_ok_ = false;
    volatile uint8_t last_sent_seq_ = 0;

    LinkStats stats_ = {};

    /* 断帧缓冲（PSRAM）：魔数同步 + 半帧残留 */
    uint8_t *rx_frame_buf_ = nullptr;
    size_t rx_frame_len_ = 0;

    /* 热像帧复用缓冲池（避免每帧 malloc） */
    static constexpr size_t kThermalPoolDepth = 3;
    uint16_t *thermal_pool_[kThermalPoolDepth] = {};
    size_t thermal_pool_in_use_ = 0;
};

/* 便捷访问 */
inline GpioLink &Link() { return GpioLink::GetInstance(); }

#endif  // UART_LINK_H
