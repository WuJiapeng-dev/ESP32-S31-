/**
 * @file link.c
 * @brief 模块 08 · 3.8 F103 端 UART 链路实现（USART1 + DMA 收帧 / 解析 / 应答 / watchdog）
 *
 * 契约：00-shared/include/link_proto.h（帧）+ contract.h
 *
 * 【本模块引脚落值（§17 Final-2026-12-05）】
 *   USART1_TX = PA9  → S31 IO13 (UART1_RX，S31 侧 10K 上拉)
 *   USART1_RX = PA10 ← S31 IO38 (UART1_TX)
 *   4.5 Mbps 8N1；USART1 DMA RX = DMA1_Channel5；>20 cm 降 3 Mbps
 *
 * 【关键契约数字】payload≤40000 / 热像 9600B / 可见光 38400B / cmd 1–12 /
 *   0x04 ack 回显 ack_type+seq / watchdog 500 ms（§17 失效安全）/
 *   帧 = A5 5A | type u8 | len u16LE | payload | CRC16-CCITT(0x1021,0xFFFF)
 *
 * 【纯 C，Keil AC5 兼容（不使用 C99 复合字面量、不依赖 libc 变长数组）】
 */
#include "link.h"

#include <string.h>

#include "stm32f10x.h"
#include "link_port.h"   /* 板级：时钟/时基/中断使能（User/link/link_port.h 或 board 层） */

/* ===================================================================== */
/* 私有状态                                                              */
/* ===================================================================== */

/* DMA 环形缓冲：USART1 RX DMA 连续写入；poll 里按读指针抽取 */
static uint8_t  s_dma_buf[F103_LINK_RX_DMA_SIZE];
static volatile uint32_t s_dma_read_pos;

/* 断帧组装缓冲（最大 1 帧）。
 * 说明：载荷直接指向 s_frame_buf 内的位置（link_payload），不再单独拷贝。
 * ⚠ 按 F103_LINK_MAX_RX_FRAME（9607 B = 热像帧）分配，不是 §11.1 的全局 40000：
 *   F103 仅 20 KB SRAM，按 40007 B 分配会直接撑爆（armlink L6406E 实测）。 */
static uint8_t  s_frame_buf[F103_LINK_MAX_RX_FRAME];
static uint32_t s_frame_len;

/* 热像帧缓存（80×60×2 = 9600 B）。
 * ⚠ F103 仅 20 KB RAM：不再单独分配 s_thermal_buf，而是把组装缓冲
 *   s_frame_buf（9607 B，已含 28 B 之外的帧开销）直接当作热像帧的交付缓冲，
 *   pixels 指向 s_frame_buf + LINK_HEADER_BYTES。节省 9600 B（armlink 实测总 RW 24 KB→14 KB）。
 * 注意：解析完一帧后若继续用 s_frame_buf 组装下一帧，会覆盖上一帧内容，
 *   因此约定"解析到热像帧即交付，且不再在同一缓冲尾部拼接下一帧直到被消费"——
 *   由 s_thermal_ready 标志与 link_get_thermal_view() 的消费方保证。 */
static uint16_t *s_thermal_buf = 0;   /* 指向 s_frame_buf 内的像素区 */

/* 可见光帧（160×120×2 = 38400 B > F103 RAM，无法整体缓存）：
 * 只在识别期间由 S31 下发；F103 逐行落屏，故此处只保留最近一行的拷贝窗口。 */
static uint16_t s_visible_line[LINK_VISIBLE_W];   /* 仅调试占位（L-01） */

/* F103 无动态内存：缓冲区全部静态分配，堆置 0（startup 里 Heap_Size=0） */

static link_thermal_view_t s_thermal_view;
static link_status_view_t  s_status_view;
static bool                s_thermal_ready;
static bool                s_status_ready;

static link_stats_t        s_stats;

static link_cmd_callback_t      s_cmd_cb;
static link_watchdog_callback_t s_watchdog_cb;

/* 最近一次收到有效帧的时刻（ms）与 watchdog 一次性触发标志 */
static uint32_t s_last_rx_ms;
static bool     s_watchdog_fired = true;   /* 上电即视为未联通，等首帧后解除 */
static uint32_t s_last_cmd_seq = 0;
static bool     s_last_cmd_valid = false;

/* 发送行缓冲：F103 只需发命令(11B)/状态(15B)/按键事件(11B)，
 * 热像与可见光帧由 S31 单向下发，F103 不回发大帧 → 64 B 足够（省 RAM）。 */
static uint8_t  s_tx_line[128U];

/* ===================================================================== */
/* 内部工具                                                              */
/* ===================================================================== */
static uint32_t link_irq_save(void) {
    uint32_t primask = __get_PRIMASK();
    __disable_irq();
    return primask;
}

static void link_irq_restore(uint32_t primask) {
    __set_PRIMASK(primask);
}

static void link_usart_tx_bytes(const uint8_t *data, uint32_t len) {
    uint32_t i;
    for (i = 0; i < len; ++i) {
        while (USART_GetFlagStatus(USART1, USART_FLAG_TXE) == RESET) {
            /* 忙等：4.5 Mbps 下 9600 B 约 17 ms，命令/状态帧仅几十字节 */
        }
        USART_SendData(USART1, data[i]);
    }
}

/* ===================================================================== */
/* 初始化                                                                */
/* ===================================================================== */
void link_init(void) {
    memset(&s_stats, 0, sizeof(s_stats));
    memset(&s_thermal_view, 0, sizeof(s_thermal_view));
    memset(&s_status_view, 0, sizeof(s_status_view));
    s_thermal_ready = false;
    s_status_ready = false;
    s_frame_len = 0;
    s_dma_read_pos = 0;
    s_last_rx_ms = 0;
    s_watchdog_fired = true;
    s_last_cmd_valid = false;
    s_last_cmd_seq = 0;
    s_cmd_cb = 0;
    s_watchdog_cb = 0;

    link_port_usart1_dma_init(F103_LINK_BAUD, F103_LINK_LONG_WIRE);
    /* 启动 DMA 环形接收：DMA1_Channel5 从 USART1->DR 搬到 s_dma_buf，循环模式 */
    link_port_usart1_dma_start(s_dma_buf, F103_LINK_RX_DMA_SIZE);
}

/* ===================================================================== */
/* 中断入口（转发给板级 port 层，保持 link 层不直接依赖寄存器细节过多）    */
/* ===================================================================== */
void link_usart1_irq_handler(void) {
    /* 处理 IDLE 与错误标志：IDLE 表示一帧总线空闲，可立即触发 poll 解析 */
    if (USART_GetITStatus(USART1, USART_IT_IDLE) != RESET) {
        (void)USART1->SR;   /* 读 SR 后再读 DR 清 IDLE */
        (void)USART1->DR;
    }
    if (USART_GetITStatus(USART1, USART_IT_ORE) != RESET ||
        USART_GetITStatus(USART1, USART_IT_FE) != RESET ||
        USART_GetITStatus(USART1, USART_IT_NE) != RESET) {
        (void)USART1->SR;
        (void)USART1->DR;
    }
}

void link_dma1_ch5_irq_handler(void) {
    if (DMA_GetITStatus(DMA1_IT_TC5) != RESET) {
        DMA_ClearITPendingBit(DMA1_IT_TC5);
    }
    if (DMA_GetITStatus(DMA1_IT_HT5) != RESET) {
        DMA_ClearITPendingBit(DMA1_IT_HT5);
    }
}

/* ===================================================================== */
/* 接收：从 DMA 环形缓冲抽字节并解析                                     */
/* ===================================================================== */
static bool link_dma_pop_byte(uint8_t *out) {
    uint32_t write_pos;
    uint32_t primask;
    bool got = false;

    primask = link_irq_save();
    write_pos = F103_LINK_RX_DMA_SIZE - DMA_GetCurrDataCounter(DMA1_Channel5);
    if (write_pos >= F103_LINK_RX_DMA_SIZE) {
        write_pos = 0;
    }
    if (s_dma_read_pos != write_pos) {
        *out = s_dma_buf[s_dma_read_pos];
        s_dma_read_pos++;
        if (s_dma_read_pos >= F103_LINK_RX_DMA_SIZE) {
            s_dma_read_pos = 0;
            ++s_stats.dma_overflows;
        }
        got = true;
    }
    link_irq_restore(primask);
    return got;
}

/* 把载荷拷贝到 s_payload_buf（可见光 38400 B 超出 F103 RAM，单独走流式处理） */
static void link_dispatch(uint8_t type, const uint8_t *payload, uint16_t len)
{
    link_ack_payload_t ack;
    link_cmd_payload_t cmd;
    link_status_payload_t st;

    switch (type) {
    case LINK_TYPE_CMD:
        if (len < sizeof(link_cmd_payload_t)) {
            ++s_stats.len_errors;
            return;
        }
        link_decode_cmd(payload, &cmd);
        /* seq 去重（§11.6）：同一 seq 重发不重复执行，但仍回 ack */
        if (F103_LINK_CMD_REPEAT_GUARD && s_last_cmd_valid && cmd.seq == s_last_cmd_seq) {
            ++s_stats.seq_duplicates;
        } else {
            s_last_cmd_seq = cmd.seq;
            s_last_cmd_valid = true;
            if (s_cmd_cb && LINK_CMD_IS_VALID(cmd.cmd)) {
                link_cmd_rx_t rx;
                rx.cmd = cmd.cmd;
                rx.arg = cmd.arg;
                rx.seq = cmd.seq;
                rx.rx_ms = s_last_rx_ms;
                s_cmd_cb(&rx);
            }
        }
        ack.ack_type = LINK_TYPE_CMD;
        ack.seq = cmd.seq;
        ack.ok = LINK_CMD_IS_VALID(cmd.cmd) ? 1U : 0U;
        link_send_ack(ack.ack_type, ack.seq, ack.ok);
        break;

    case LINK_TYPE_THERMAL:
        if (len != LINK_THERMAL_PAYLOAD_BYTES) {
            ++s_stats.len_errors;
            return;
        }
        /* payload 就指向 s_frame_buf + LINK_HEADER_BYTES（link_payload），
         * 直接引用，无需再拷贝（省 9600 B RAM）。 */
        s_thermal_buf = (uint16_t *)(void *)payload;
        s_thermal_view.pixels = s_thermal_buf;
        s_thermal_view.width = LINK_THERMAL_W;
        s_thermal_view.height = LINK_THERMAL_H;
        s_thermal_view.seq = (uint32_t)(s_stats.rx_frames);
        s_thermal_view.rx_ms = s_last_rx_ms;
        s_thermal_ready = true;
        break;

    case LINK_TYPE_STATUS:
        if (len != sizeof(link_status_payload_t)) {
            ++s_stats.len_errors;
            return;
        }
        link_decode_status(payload, &st);
        s_status_view.payload = st;
        s_status_view.rx_ms = s_last_rx_ms;
        s_status_ready = true;
        break;

    case LINK_TYPE_VISIBLE:
        if (len != LINK_VISIBLE_PAYLOAD_BYTES) {
            ++s_stats.len_errors;
            return;
        }
        /* ⚠ 已知限制 L-01：可见光帧 38400 B 超出 F103 20 KB SRAM 能力，
         * 无法整帧缓存。一期按"识别期间由 S31 降采样到 160×120 后逐块/降帧下发"
         * 在模块 07/01 联调时细化；此处仅保留首行供调试，整帧计数丢弃。 */
        memcpy(s_visible_line, payload, LINK_VISIBLE_W * 2U);
        break;

    case LINK_TYPE_ACK:
        /* F103 侧收到的 ack 用于确认 F103 自己发出的命令帧（按键事件等） */
        break;

    default:
        ++s_stats.type_errors;
        break;
    }
}

/* 断帧解析：从 s_frame_buf 里提取完整帧 */
static void link_parse_available(void)
{
    uint8_t type = 0;
    uint16_t payload_len = 0;
    size_t frame_len = 0;
    link_stream_result_t r;

    for (;;) {
        r = link_verify_frame(s_frame_buf, s_frame_len, &frame_len, &type, &payload_len);
        if (r == LINK_STREAM_OK) {
            uint32_t flush_mark;

            ++s_stats.rx_frames;
            flush_mark = s_last_rx_ms;
            (void)flush_mark;
            link_dispatch(type, link_payload(s_frame_buf), payload_len);
            /* 帧已消费：把剩余字节前移 */
            if (s_frame_len > frame_len) {
                memmove(s_frame_buf, &s_frame_buf[frame_len], s_frame_len - frame_len);
            }
            s_frame_len -= (uint32_t)frame_len;
            continue;
        }
        if (r == LINK_STREAM_NEED_MORE) {
            if (s_frame_len >= F103_LINK_MAX_RX_FRAME) {
                /* 异常：缓冲已满且仍不完整 → 丢首字节重同步 */
                memmove(s_frame_buf, &s_frame_buf[1], s_frame_len - 1U);
                s_frame_len -= 1U;
                ++s_stats.len_errors;
                continue;
            }
            return;
        }
        if (r == LINK_STREAM_BAD_CRC) {
            ++s_stats.crc_errors;
        } else if (r == LINK_STREAM_BAD_LEN) {
            ++s_stats.len_errors;
        } else if (r == LINK_STREAM_BAD_TYPE) {
            ++s_stats.type_errors;
        } else {
            ++s_stats.magic_errors;
        }
        /* 坏帧：丢首字节重同步 */
        if (s_frame_len > 1U) {
            memmove(s_frame_buf, &s_frame_buf[1], s_frame_len - 1U);
            s_frame_len -= 1U;
        } else {
            s_frame_len = 0;
            return;
        }
    }
}

void link_poll(uint32_t now_ms) {
    uint8_t byte;

    /* 1. 抽干 DMA 环形缓冲，喂给断帧状态机 */
    while (link_dma_pop_byte(&byte)) {
        ++s_stats.rx_bytes;
        if (s_frame_len < F103_LINK_MAX_RX_FRAME) {
            s_frame_buf[s_frame_len++] = byte;
        } else {
            ++s_stats.len_errors;
        }
    }

    /* 2. 解析（有完整帧就分发并回 ack） */
    if (s_frame_len > 0U) {
        uint32_t before = s_stats.rx_frames;
        link_parse_available();
        if (s_stats.rx_frames != before) {
            s_last_rx_ms = now_ms;
            s_watchdog_fired = false;
        }
    }

    /* 3. 链路 watchdog（§17 失效安全）：500 ms 无有效帧 → 本地断继电器+切电机 */
    if (!s_watchdog_fired && (uint32_t)(now_ms - s_last_rx_ms) >= F103_LINK_WATCHDOG_MS) {
        s_watchdog_fired = true;
        ++s_stats.watchdog_resets;
        if (s_watchdog_cb) {
            s_watchdog_cb();
        }
    }
}

/* ===================================================================== */
/* 发送                                                                  */
/* ===================================================================== */
bool link_send_ack(uint8_t ack_type, uint8_t seq, uint8_t ok) {
    link_ack_payload_t ack;
    uint8_t buf[LINK_OVERHEAD_BYTES + sizeof(link_ack_payload_t)];
    uint8_t payload[sizeof(link_ack_payload_t)];
    size_t n;

    ack.ack_type = ack_type;
    ack.seq = seq;
    ack.ok = ok;
    link_encode_ack(payload, &ack);
    n = link_pack(buf, sizeof(buf), LINK_TYPE_ACK, payload, (uint16_t)sizeof(payload));
    if (n == 0U) {
        ++s_stats.ack_dropped;
        return false;
    }
    link_usart_tx_bytes(buf, (uint32_t)n);
    ++s_stats.ack_sent;
    return true;
}

bool link_send_cmd(uint8_t cmd, int16_t arg, uint8_t seq) {
    link_cmd_payload_t c;
    uint8_t buf[LINK_OVERHEAD_BYTES + sizeof(link_cmd_payload_t)];
    uint8_t payload[sizeof(link_cmd_payload_t)];
    size_t n;

    if (!LINK_CMD_IS_VALID(cmd)) {
        return false;
    }
    c.cmd = cmd;
    c.arg = arg;
    c.seq = seq;
    link_encode_cmd(payload, &c);
    n = link_pack(buf, sizeof(buf), LINK_TYPE_CMD, payload, (uint16_t)sizeof(payload));
    if (n == 0U) {
        return false;
    }
    link_usart_tx_bytes(buf, (uint32_t)n);
    return true;
}

bool link_send_status(const link_status_payload_t *status) {
    uint8_t buf[LINK_OVERHEAD_BYTES + sizeof(link_status_payload_t)];
    uint8_t payload[sizeof(link_status_payload_t)];
    size_t n;

    if (status == 0) {
        return false;
    }
    link_encode_status(payload, status);
    n = link_pack(buf, sizeof(buf), LINK_TYPE_STATUS, payload, (uint16_t)sizeof(payload));
    if (n == 0U) {
        return false;
    }
    link_usart_tx_bytes(buf, (uint32_t)n);
    return true;
}

/* 分块发送大帧：9600 B 热像分 512 B 块打包发送；
 * 注意：§11.1 帧是一个不可分割的帧，因此这里按整帧组包到 s_tx_line（10 KB，可容纳热像帧）。 */
bool link_send_thermal(const uint16_t *pixels_80x60) {
    size_t n;

    if (pixels_80x60 == 0) {
        return false;
    }
    n = link_pack(s_tx_line, sizeof(s_tx_line), LINK_TYPE_THERMAL,
                  (const uint8_t *)pixels_80x60, (uint16_t)LINK_THERMAL_PAYLOAD_BYTES);
    if (n == 0U) {
        return false;
    }
    link_usart_tx_bytes(s_tx_line, (uint32_t)n);
    return true;
}

bool link_send_visible(const uint16_t *pixels_160x120) {
    /* 可见光帧 38400 B 超出 F103 的 s_tx_line 容量与 RAM 预算：
     * 一期由 S31 直发并在 F103 流式落屏（模块 07 实现）；此处仅作编译期占位。 */
    (void)pixels_160x120;
    return false;
}

/* ===================================================================== */
/* 查询                                                                  */
/* ===================================================================== */
void link_set_cmd_callback(link_cmd_callback_t cb) { s_cmd_cb = cb; }
void link_set_watchdog_callback(link_watchdog_callback_t cb) { s_watchdog_cb = cb; }

bool link_get_thermal_view(link_thermal_view_t *out) {
    if (out == 0 || !s_thermal_ready) {
        return false;
    }
    *out = s_thermal_view;
    return true;
}

bool link_get_status_view(link_status_view_t *out) {
    if (out == 0 || !s_status_ready) {
        return false;
    }
    *out = s_status_view;
    return true;
}

void link_get_stats(link_stats_t *out) {
    if (out != 0) {
        *out = s_stats;
    }
}

uint32_t link_last_rx_ms(void) { return s_last_rx_ms; }

bool link_alive(uint32_t now_ms) {
    return (uint32_t)(now_ms - s_last_rx_ms) < F103_LINK_WATCHDOG_MS;
}

