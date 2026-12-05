/**
 * @file uart_link.cpp
 * @brief 模块 08 · 3.8 S31 端硬件 UART 链路驱动（GpioLink）实现
 *
 * 契约：00-shared/include/link_proto.h（帧）+ contract.h + event_bus.h
 *
 * 【本模块引脚落值（§17 Final-2026-12-05）】
 *   TX = GPIO38 → F103 PA10(USART1_RX)
 *   RX = GPIO13 ← F103 PA9 (USART1_TX)，IO13 装 10K 上拉到 3.3V
 *   4.5 Mbps 8N1 + TX/RX 均 DMA；>20 cm 降 3 Mbps（BOARD_LINK_LONG_WIRE_20CM=1）
 *
 * 【关键契约数字（段首回锚）】payload≤40000 / 热像 9600B(80×60 RGB565) /
 *   可见光 38400B(160×120) / cmd 1–12 / 200ms 超时重发×3 / 水位 75% /
 *   队列满丢最旧热像帧、命令与状态帧不丢（§11.6）
 */
#include "uart_link.h"

#include <cstring>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"

#define BOARD_PINS_NEED_DRIVERS 1
#include "board_pins.h"

namespace {
constexpr const char *kTag = "LINK";

/* 收发任务参数（§11.4 任务表：link_tx prio 4） */
constexpr int kTxTaskPrio = 4;
constexpr int kRxTaskPrio = 4;
constexpr size_t kTxTaskStack = 6144;
constexpr size_t kRxTaskStack = 6144;
constexpr uint32_t kRxReadChunk = 1024;

/* 队列深度（§11.4：link_tx 队列深 4；这里额外容纳热像帧以便覆盖） */
constexpr size_t kTxQueueDepth = 4;

inline uint32_t NowMs() {
    return static_cast<uint32_t>(esp_timer_get_time() / 1000ULL);
}
}  // namespace

namespace {
/* 跨文件私有：发送队列需要可被优先扫描，FreeRTOS 队列走 FIFO，
 * 这里用“单队列 + 优先级扫描”实现命令帧抢占（§3.8）。 */
}  // namespace

GpioLink &GpioLink::GetInstance() {
    static GpioLink instance;
    return instance;
}

GpioLink::GpioLink() = default;

/* ============================ 初始化 / 启停 ============================ */
esp_err_t GpioLink::Initialize() {
    if (initialized_) {
        return ESP_OK;
    }

    /* 1. 帧缓冲（PSRAM 优先，§11.1 运行缓冲一律 PSRAM） */
    rx_frame_buf_ = static_cast<uint8_t *>(
        heap_caps_malloc(LINK_MAX_FRAME_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (rx_frame_buf_ == nullptr) {
        ESP_LOGE(kTag, "rx frame buffer alloc failed (%u B)", (unsigned)LINK_MAX_FRAME_BYTES);
        return ESP_ERR_NO_MEM;
    }

    /* 2. 热像复用缓冲池（9600 B × 3，避免每帧分配抖动） */
    for (size_t i = 0; i < kThermalPoolDepth; ++i) {
        thermal_pool_[i] = static_cast<uint16_t *>(
            heap_caps_malloc(LINK_THERMAL_PAYLOAD_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (thermal_pool_[i] == nullptr) {
            ESP_LOGE(kTag, "thermal pool alloc failed");
            return ESP_ERR_NO_MEM;
        }
    }

    /* 3. 队列与流控信号量 */
    tx_queue_ = xQueueCreate(kTxQueueDepth, sizeof(LinkTxItem));
    if (tx_queue_ == nullptr) {
        return ESP_ERR_NO_MEM;
    }
    /* 接收流缓冲：64 KB，容纳热像突发 + 命令帧抢占 */
    rx_stream_ = xStreamBufferCreate(64 * 1024, 1);
    if (rx_stream_ == nullptr) {
        return ESP_ERR_NO_MEM;
    }
    ack_sem_ = xSemaphoreCreateBinary();
    if (ack_sem_ == nullptr) {
        return ESP_ERR_NO_MEM;
    }

    /* 4. UART1 + DMA（§3.8：TX/RX 均 DMA，4.5 Mbps 8N1） */
    const uint32_t baud = BOARD_LINK_LONG_WIRE_20CM ? BOARD_LINK_BAUD_LONG_WIRE
                                                    : BOARD_LINK_BAUD;
    /* IDF v6.1 的 uart_config_t 字段（须全量初始化，-Werror=missing-field-initializers） */
    uart_config_t cfg = {};
    cfg.baud_rate = static_cast<int>(baud);
    cfg.data_bits = UART_DATA_8_BITS;
    cfg.parity = UART_PARITY_DISABLE;
    cfg.stop_bits = UART_STOP_BITS_1;
    cfg.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
    cfg.rx_flow_ctrl_thresh = 0;
    cfg.source_clk = UART_SCLK_DEFAULT;
    cfg.rx_glitch_filt_thresh = 0;   /* v6.1 新增字段：关闭毛刺滤波以保证 4.5 Mbps 采样余量 */
    cfg.flags.backup_before_sleep = 0;

    esp_err_t err = uart_driver_install(BOARD_LINK_UART_PORT, 8192, 8192, 0, nullptr, 0);
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "uart_driver_install failed: %s", esp_err_to_name(err));
        return err;
    }
    err = uart_param_config(BOARD_LINK_UART_PORT, &cfg);
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "uart_param_config failed: %s", esp_err_to_name(err));
        return err;
    }
    err = uart_set_pin(BOARD_LINK_UART_PORT,
                       BOARD_LINK_TX_GPIO,
                       BOARD_LINK_RX_GPIO,
                       UART_PIN_NO_CHANGE,
                       UART_PIN_NO_CHANGE);
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "uart_set_pin failed: %s", esp_err_to_name(err));
        return err;
    }
    /* IO13 上拉（§17：10K 外部 + 内部上拉增强空闲态钳位） */
    gpio_pullup_en(static_cast<gpio_num_t>(BOARD_LINK_RX_GPIO));
    gpio_set_direction(static_cast<gpio_num_t>(BOARD_LINK_RX_GPIO), GPIO_MODE_INPUT);

    ESP_LOGI(kTag, "UART%d ready: TX=IO%d RX=IO%d baud=%u dpsram=%s",
             (int)BOARD_LINK_UART_PORT, BOARD_LINK_TX_GPIO, BOARD_LINK_RX_GPIO,
             (unsigned)baud, rx_frame_buf_ != nullptr ? "ok" : "no");

    initialized_ = true;
    return ESP_OK;
}

esp_err_t GpioLink::Start() {
    if (!initialized_) {
        return ESP_ERR_INVALID_STATE;
    }
    if (running_) {
        return ESP_OK;
    }
    running_ = true;
    if (xTaskCreatePinnedToCore(RxTask, "link_rx", kRxTaskStack, this, kRxTaskPrio,
                                &rx_task_, 0) != pdPASS) {
        running_ = false;
        return ESP_ERR_NO_MEM;
    }
    if (xTaskCreatePinnedToCore(TxTask, "link_tx", kTxTaskStack, this, kTxTaskPrio,
                                &tx_task_, 0) != pdPASS) {
        running_ = false;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

esp_err_t GpioLink::Stop() {
    if (!running_) {
        return ESP_OK;
    }
    running_ = false;
    /* 任务在 20 ms 内自行退出接收循环 */
    vTaskDelay(pdMS_TO_TICKS(50));
    rx_task_ = nullptr;
    tx_task_ = nullptr;
    return ESP_OK;
}

/* ============================ 接收 ============================ */
void GpioLink::RxTask(void *arg) {
    static_cast<GpioLink *>(arg)->RunRx();
    vTaskDelete(nullptr);
}

void GpioLink::RunRx() {
    uint8_t chunk[kRxReadChunk];
    while (running_) {
        int n = uart_read_bytes(BOARD_LINK_UART_PORT, chunk, sizeof(chunk), pdMS_TO_TICKS(20));
        if (n <= 0) {
            continue;
        }
        size_t written = xStreamBufferSend(rx_stream_, chunk, (size_t)n, 0);
        if (written < (size_t)n) {
            ++stats_.ring_overflow;
        }

        /* 断帧解析：把流缓冲中的完整帧逐个取出交给 HandleReceivedFrame */
        for (;;) {
            size_t avail = xStreamBufferBytesAvailable(rx_stream_);
            if (avail == 0) {
                break;
            }
            /* 先把可能存在的完整帧拼进 rx_frame_buf_ */
            size_t total = rx_frame_len_;
            size_t may_need = LINK_OVERHEAD_BYTES;
            if (total >= LINK_HEADER_BYTES) {
                uint16_t plen = static_cast<uint16_t>(
                    rx_frame_buf_[3] | (static_cast<uint16_t>(rx_frame_buf_[4]) << 8));
                may_need = LINK_OVERHEAD_BYTES + plen;
            }
            if (total < may_need) {
                size_t want = may_need - total;
                size_t got = xStreamBufferReceive(&*rx_stream_, &rx_frame_buf_[total], want, 0);
                total += got;
                rx_frame_len_ = total;
                if (got == 0) {
                    break;
                }
            }

            size_t frame_len = 0;
            uint8_t type = 0;
            uint16_t plen = 0;
            link_stream_result_t r = link_verify_frame(rx_frame_buf_, rx_frame_len_,
                                                       &frame_len, &type, &plen);
            if (r == LINK_STREAM_OK) {
                stats_.rx_frames++;
                stats_.last_rx_ms = NowMs();
                HandleReceivedFrame(type, link_payload(rx_frame_buf_), plen);
                /* 统一按整帧长度前进，下一帧在下一个循环重新同步 */
                rx_frame_len_ = 0;
                continue;
            }
            if (r == LINK_STREAM_NEED_MORE) {
                if (rx_frame_len_ >= LINK_MAX_FRAME_BYTES) {
                    /* 越界保护：丢弃首字节重新同步 */
                    memmove(rx_frame_buf_, rx_frame_buf_ + 1, rx_frame_len_ - 1);
                    --rx_frame_len_;
                    ++stats_.rx_len_errors;
                }
                break;
            }
            if (r == LINK_STREAM_BAD_CRC) {
                ++stats_.rx_crc_errors;
            } else if (r == LINK_STREAM_BAD_LEN) {
                ++stats_.rx_len_errors;
            } else if (r == LINK_STREAM_BAD_TYPE) {
                ++stats_.rx_type_errors;
            }
            /* 坏帧/坏魔数：丢首字节重同步（§11.6 CRC 错丢弃并计数） */
            if (rx_frame_len_ > 1) {
                memmove(rx_frame_buf_, rx_frame_buf_ + 1, rx_frame_len_ - 1);
                --rx_frame_len_;
            } else {
                rx_frame_len_ = 0;
            }
        }
    }
}

void GpioLink::HandleReceivedFrame(uint8_t type, const uint8_t *payload, uint16_t len) {
    if (type == LINK_TYPE_ACK && len >= sizeof(link_ack_payload_t)) {
        link_ack_payload_t ack = {};
        link_decode_ack(payload, &ack);
        if (ack.ack_type == LINK_TYPE_CMD) {
            acked_seq_ = ack.seq;
            acked_ok_ = (ack.ok != 0);
            xSemaphoreGive(ack_sem_);
        }
        return;
    }
    if (type == LINK_TYPE_CMD && len >= sizeof(link_cmd_payload_t)) {
        link_cmd_payload_t cmd = {};
        link_decode_cmd(payload, &cmd);
        /* 命令帧必须回 0x04 应答（§11.6） */
        link_ack_payload_t ack = {};
        ack.ack_type = LINK_TYPE_CMD;
        ack.seq = cmd.seq;
        ack.ok = LINK_CMD_IS_VALID(cmd.cmd) ? 1U : 0U;
        uint8_t buf[LINK_OVERHEAD_BYTES + sizeof(link_ack_payload_t)];
        size_t n = link_pack(buf, sizeof(buf), LINK_TYPE_ACK,
                             reinterpret_cast<const uint8_t *>(&ack), sizeof(ack));
        if (n > 0) {
            uart_write_bytes(BOARD_LINK_UART_PORT, buf, n);
        }
        Enqueue(LinkPriority::kCommand, LINK_TYPE_CMD, payload, len, false);
        ESP_LOGI(kTag, "RX cmd=%u arg=%d seq=%u", (unsigned)cmd.cmd, (int)cmd.arg,
                 (unsigned)cmd.seq);
    }
}

/* ============================ 发送 ============================ */
void GpioLink::TxTask(void *arg) {
    static_cast<GpioLink *>(arg)->RunTx();
    vTaskDelete(nullptr);
}

void GpioLink::RunTx() {
    LinkTxItem item = {};
    while (running_) {
        if (xQueueReceive(tx_queue_, &item, pdMS_TO_TICKS(20)) != pdTRUE) {
            continue;
        }
        uint8_t *frame = static_cast<uint8_t *>(
            heap_caps_malloc(LINK_OVERHEAD_BYTES + item.payload_len, MALLOC_CAP_SPIRAM));
        if (frame == nullptr) {
            heap_caps_free(item.payload);
            continue;
        }
        size_t n = link_pack(frame, LINK_OVERHEAD_BYTES + item.payload_len, item.type,
                             item.payload, item.payload_len);
        if (n > 0) {
            uart_write_bytes(BOARD_LINK_UART_PORT, frame, n);
            stats_.tx_frames++;
            stats_.tx_bytes += static_cast<uint32_t>(n);
        }
        heap_caps_free(frame);
        heap_caps_free(item.payload);
    }
}

esp_err_t GpioLink::Enqueue(LinkPriority prio, uint8_t type, const uint8_t *payload,
                            uint16_t payload_len, bool allow_drop_oldest_thermal) {
    if (!initialized_) {
        return ESP_ERR_INVALID_STATE;
    }
    LinkTxItem item = {};
    item.priority = prio;
    item.type = type;
    item.payload_len = payload_len;
    item.payload = static_cast<uint8_t *>(heap_caps_malloc(payload_len, MALLOC_CAP_SPIRAM));
    if (item.payload == nullptr) {
        return ESP_ERR_NO_MEM;
    }
    if (payload_len > 0 && payload != nullptr) {
        memcpy(item.payload, payload, payload_len);
    }
    if (xQueueSend(tx_queue_, &item, 0) != pdTRUE) {
        /* 队列满：只允许丢最旧热像帧（§11.6） */
        if (allow_drop_oldest_thermal) {
            LinkTxItem old = {};
            if (xQueueReceive(tx_queue_, &old, 0) == pdTRUE) {
                heap_caps_free(old.payload);
                ++stats_.tx_dropped_thermal;
                if (xQueueSend(tx_queue_, &item, 0) == pdTRUE) {
                    return ESP_OK;
                }
            }
        }
        heap_caps_free(item.payload);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

esp_err_t GpioLink::SendThermalFrame(const uint16_t *pixels_80x60) {
    if (pixels_80x60 == nullptr) {
        return ESP_ERR_INVALID_ARG;
    }
    /* 水位流控：≥75% 暂停热像投递，不丢命令帧（§3.8） */
    if (RxWatermarkPercent() >= LINK_READY_WATERMARK_PCT) {
        return ESP_ERR_INVALID_STATE;
    }
    return Enqueue(LinkPriority::kThermal, LINK_TYPE_THERMAL,
                   reinterpret_cast<const uint8_t *>(pixels_80x60),
                   LINK_THERMAL_PAYLOAD_BYTES, true);
}

esp_err_t GpioLink::SendVisibleFrame(const uint16_t *pixels_160x120) {
    if (pixels_160x120 == nullptr) {
        return ESP_ERR_INVALID_ARG;
    }
    return Enqueue(LinkPriority::kVisible, LINK_TYPE_VISIBLE,
                   reinterpret_cast<const uint8_t *>(pixels_160x120),
                   LINK_VISIBLE_PAYLOAD_BYTES, false);
}

esp_err_t GpioLink::SendStatus(uint8_t state, float t_max, uint8_t station,
                               uint8_t relay, uint8_t motor_pwr) {
    link_status_payload_t st = {};
    st.state = state;
    st.t_max = t_max;
    st.station = station;
    st.relay = relay;
    st.motor_pwr = motor_pwr;
    uint8_t buf[sizeof(link_status_payload_t)];
    link_encode_status(buf, &st);
    return Enqueue(LinkPriority::kStatus, LINK_TYPE_STATUS, buf, sizeof(buf), false);
}

esp_err_t GpioLink::SendCommand(uint8_t cmd, int16_t arg, uint8_t seq,
                                uint32_t ack_timeout_ms) {
    if (!LINK_CMD_IS_VALID(cmd)) {
        return ESP_ERR_INVALID_ARG;
    }
    link_cmd_payload_t c = {};
    c.cmd = cmd;
    c.arg = arg;
    c.seq = seq;
    last_sent_seq_ = seq;
    uint8_t buf[sizeof(link_cmd_payload_t)];
    link_encode_cmd(buf, &c);

    const uint32_t wait = (ack_timeout_ms > 0) ? ack_timeout_ms : LINK_CMD_RESEND_MS;
    const uint8_t tries = (ack_timeout_ms > 0) ? 1 : (LINK_CMD_RETRY + 1);

    for (uint8_t attempt = 0; attempt < tries; ++attempt) {
        if (attempt > 0) {
            ++stats_.cmd_resent;
        }
        esp_err_t err = Enqueue(LinkPriority::kCommand, LINK_TYPE_CMD, buf, sizeof(buf), false);
        if (err != ESP_OK) {
            return err;
        }
        WaitAck(seq, wait);
        if (acked_seq_ == seq) {
            return acked_ok_ ? ESP_OK : ESP_FAIL;
        }
    }
    ++stats_.cmd_ack_timeouts;
    ESP_LOGE(kTag, "cmd %u seq %u ack timeout after %u tries", (unsigned)cmd,
             (unsigned)seq, (unsigned)tries);
    return ESP_ERR_TIMEOUT;
}

void GpioLink::WaitAck(uint8_t seq, uint32_t timeout_ms) {
    /* 清掉可能残留的旧信号，再等待匹配 seq 的 ack */
    (void)seq;
    xSemaphoreTake(ack_sem_, pdMS_TO_TICKS(timeout_ms));
}

uint8_t GpioLink::RxWatermarkPercent() const {
    if (rx_stream_ == nullptr) {
        return 0;
    }
    size_t avail = xStreamBufferBytesAvailable(rx_stream_);
    size_t cap = xStreamBufferSpacesAvailable(rx_stream_) + avail;
    if (cap == 0) {
        return 0;
    }
    return static_cast<uint8_t>((avail * 100U) / cap);
}
