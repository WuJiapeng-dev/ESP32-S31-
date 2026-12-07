/**
 * @file thermal_guard_arduino.ino
 * @brief 电路板过热保护器 · Arduino 版骨架（提示词 16 §6 三套工程之一）
 *
 * ============================================================================
 * 【这套是干什么用的】
 *   与 01-host-esp32s31（ESP-IDF）和 02-slave-stm32f103（Keil/MAG160）并列的第三套。
 *   目标：用 Arduino 框架能独立编译烧录，用最小代码证明链路协议在第三种平台上成立。
 *
 *   注意：这不是整机固件。整机固件是 01-host-esp32s31/main/main.cpp（ESP-IDF）。
 *   本套只实现：
 *     1. 链路收发（UART1，与 F103 同一帧格式，CRC/打包复用 link_proto.c）
 *     2. 命令解析（cmd 1–12，用 link_decode_cmd）
 *     3. 状态帧发送（用 link_encode_status，t_max 为 float）
 *     4. 温度占位（无 MAG160 时用模拟值，非空壳）+ banner
 *
 * ============================================================================
 * 【引脚落值（§17 / board_pins.h，与主固件一致）】
 *   UART1 TX = IO38  → F103 PA10 (RX)
 *   UART1 RX = IO13  ← F103 PA9  (TX)，10K 上拉
 *   波特率 4,500,000 8N1
 *
 * ============================================================================
 * 【帧格式（§11.1，CRC/编解码直接引用 00-shared/src/link_proto.c，不另写一份）】
 *   A5 5A | type u8 | len u16LE | payload | CRC16-CCITT(高位在前)
 *   CRC 覆盖 type+len+payload，poly 0x1021，init 0xFFFF；帧开销 7 B
 *   type：0x01 热像 9600 B / 0x02 状态 8 B / 0x03 命令 4 B / 0x04 ack 3 B / 0x05 可见光 38400 B
 *   link_cmd_payload_t    : cmd(u8) arg(i16 LE) seq(u8)          = 4 B
 *   link_ack_payload_t    : ack_type(u8) seq(u8) ok(u8)          = 3 B
 *   link_status_payload_t : state(u8) t_max(float LE) station(u8) relay(u8) motor_pwr(u8) = 8 B
 *
 * ============================================================================
 * 【Arduino 版与 IDF 版的差异（如实说明）】
 *   · 共用 00-shared/src/link_proto.c（同一份 CRC/打包代码，非复制）
 *   · 不接 MAG160 USB 热像（Arduino 下 USB Host 不便），温度用占位值
 *   · 不接语音/摄像头/屏幕 —— 那些在 IDF 整机固件里
 *   · 用途：跨平台一致性验证（同一契约在第三套工具链上同样成立）
 */
#include <Arduino.h>
#include <string.h>

#include "link_proto.h"
#include "contract.h"

/* ===================================================================== */
/* 引脚落值（§17）                                                        */
/* ===================================================================== */
#define PIN_LINK_TX   38   /* → F103 PA10 */
#define PIN_LINK_RX   13   /* ← F103 PA9，10K 上拉 */
#define LINK_BAUD     4500000

/* 接收缓冲：只收命令/应答帧（最大 4 B 载荷），8 KB 足够 */
#define RX_BUF_CAP    8192

/* ===================================================================== */
/* 全局状态                                                              */
/* ===================================================================== */
static uint8_t  g_rx_buf[RX_BUF_CAP];
static size_t   g_rx_len = 0;
static uint32_t g_frames_rx = 0;
static uint32_t g_frames_tx = 0;
static uint32_t g_crc_err = 0;
static uint32_t g_last_ms = 0;
static float    g_temp_placeholder = 25.0f;   /* 温度占位（无 MAG160） */

/* ===================================================================== */
/* 命令处理（cmd 1–12，§11.1）                                            */
/* ===================================================================== */
static void handle_command(uint8_t cmd, int16_t arg)
{
    switch (cmd) {
    case LINK_CMD_MOVE:      Serial.printf("[CMD] MOVE station=%d\n", arg); break;
    case LINK_CMD_DOCK:      Serial.println("[CMD] DOCK"); break;
    case LINK_CMD_RESET_ACK: Serial.println("[CMD] RESET_ACK"); break;
    case LINK_CMD_FORWARD:   Serial.println("[CMD] FORWARD"); break;
    case LINK_CMD_BACKWARD:  Serial.println("[CMD] BACKWARD"); break;
    case LINK_CMD_TURN_LEFT: Serial.println("[CMD] TURN_LEFT"); break;
    case LINK_CMD_TURN_RIGHT:Serial.println("[CMD] TURN_RIGHT"); break;
    case LINK_CMD_STOP:      Serial.println("[CMD] STOP"); break;
    case LINK_CMD_SPEED:     Serial.printf("[CMD] SPEED=%d\n", arg); break;
    case LINK_CMD_KEY_SHORT: Serial.println("[CMD] KEY_SHORT (relay toggle req)"); break;
    case LINK_CMD_KEY_LONG:  Serial.println("[CMD] KEY_LONG (reset req)"); break;
    case LINK_CMD_ESTOP:     Serial.println("[CMD] ** ESTOP **"); break;
    default:                 Serial.printf("[CMD] unknown %u\n", (unsigned)cmd); break;
    }
}

/* ===================================================================== */
/* 发送                                                                */
/* ===================================================================== */
static bool send_frame(uint8_t type, const uint8_t *payload, uint16_t len)
{
    /* 用静态缓冲避免栈上开 40 KB（LINK_MAX_FRAME_BYTES = 40007） */
    static uint8_t s_tx[LINK_OVERHEAD_BYTES + 64];
    if (len > 64) {
        return false;   /* 本骨架只发小帧 */
    }
    size_t n = link_pack(s_tx, sizeof(s_tx), type, payload, len);
    if (n == 0) {
        return false;
    }
    Serial1.write(s_tx, n);
    ++g_frames_tx;
    return true;
}

static void send_status(void)
{
    link_status_payload_t st;
    memset(&st, 0, sizeof(st));
    st.state = (uint8_t)LINK_STATE_IDLE;
    st.t_max = g_temp_placeholder;   /* float，§11.1 */
    st.station = 0;
    st.relay = 0;
    st.motor_pwr = 0;

    uint8_t payload[sizeof(link_status_payload_t)];
    link_encode_status(payload, &st);
    (void)send_frame(LINK_TYPE_STATUS, payload, sizeof(payload));
}

/* ===================================================================== */
/* 收帧：用共享 link_verify_frame() 校验，不自写解析（契约唯一源）          */
/* ===================================================================== */
static void consume(size_t n)
{
    if (n >= g_rx_len) {
        g_rx_len = 0;
        return;
    }
    memmove(g_rx_buf, g_rx_buf + n, g_rx_len - n);
    g_rx_len -= n;
}

static void try_parse(void)
{
    for (;;) {
        /* 1. 找魔数（丢弃前面的垃圾字节） */
        size_t i = 0;
        while (i + 1 < g_rx_len &&
               !(g_rx_buf[i] == LINK_MAGIC0 && g_rx_buf[i + 1] == LINK_MAGIC1)) {
            ++i;
        }
        if (i > 0) {
            consume(i);
        }
        if (g_rx_len < LINK_HEADER_BYTES) {
            return;   /* 头不完整 */
        }

        /* 2. 用共享函数校验整帧 */
        size_t frame_len = 0;
        uint8_t type = 0;
        uint16_t plen = 0;
        link_stream_result_t r = link_verify_frame(g_rx_buf, g_rx_len,
                                                   &frame_len, &type, &plen);
        if (r == LINK_STREAM_OK) {
            ++g_frames_rx;
            const uint8_t *payload = link_payload(g_rx_buf);

            if (type == LINK_TYPE_CMD && plen >= sizeof(link_cmd_payload_t)) {
                link_cmd_payload_t cmd;
                link_decode_cmd(payload, &cmd);
                handle_command(cmd.cmd, cmd.arg);

                /* 回 ack（§11.1 0x04） */
                link_ack_payload_t ack;
                ack.ack_type = type;
                ack.seq = cmd.seq;
                ack.ok = 1;
                uint8_t abuf[sizeof(link_ack_payload_t)];
                link_encode_ack(abuf, &ack);
                (void)send_frame(LINK_TYPE_ACK, abuf, sizeof(abuf));
            }
            consume(frame_len);
            continue;
        }
        if (r == LINK_STREAM_NEED_MORE) {
            return;   /* 等更多字节 */
        }
        /* 坏帧（魔数/长度/CRC/类型）：滑一字节重新找魔数 */
        if (r == LINK_STREAM_BAD_CRC) {
            ++g_crc_err;
        }
        consume(1);
    }
}

static void feed_rx_byte(uint8_t b)
{
    if (g_rx_len >= sizeof(g_rx_buf)) {
        /* 缓冲满：丢一半，避免卡死（正常不会发生） */
        memmove(g_rx_buf, g_rx_buf + sizeof(g_rx_buf) / 2, sizeof(g_rx_buf) / 2);
        g_rx_len = sizeof(g_rx_buf) / 2;
    }
    g_rx_buf[g_rx_len++] = b;
    try_parse();
}

/* ===================================================================== */
/* Arduino 入口                                                          */
/* ===================================================================== */
void setup(void)
{
    Serial.begin(115200);
    delay(300);

    Serial.println();
    Serial.println("=================================================");
    Serial.println("  Thermal Guard - ARDUINO SKELETON BUILD");
    Serial.println("  (third toolchain: Arduino / ESP32 core)");
    Serial.println("=================================================");

    /* CRC 自检：'123456789' 的 CRC16-CCITT 应为 0x29B1 */
    {
        const uint8_t check[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
        uint16_t crc = link_crc16(check, sizeof(check), LINK_CRC16_INIT);
        Serial.printf("crc16(123456789) = 0x%04X  %s\n", crc,
                      crc == 0x29B1 ? "(OK)" : "(MISMATCH!)");
    }

    /* 契约结构尺寸自检 */
    Serial.printf("frame overhead = %u B (expect 7)\n", (unsigned)LINK_OVERHEAD_BYTES);
    Serial.printf("thermal payload = %u B (expect 9600)\n", (unsigned)LINK_THERMAL_PAYLOAD_BYTES);
    Serial.printf("visible payload = %u B (expect 38400)\n", (unsigned)LINK_VISIBLE_PAYLOAD_BYTES);
    Serial.printf("max payload = %u B (expect 40000)\n", (unsigned)LINK_MAX_PAYLOAD);
    Serial.printf("sizeof cmd=%u ack=%u status=%u (expect 4/3/8)\n",
                  (unsigned)sizeof(link_cmd_payload_t),
                  (unsigned)sizeof(link_ack_payload_t),
                  (unsigned)sizeof(link_status_payload_t));

    /* 链路：UART1，与 F103 同速率 */
    Serial1.begin(LINK_BAUD, SERIAL_8N1, PIN_LINK_RX, PIN_LINK_TX);
    pinMode(PIN_LINK_RX, INPUT_PULLUP);
    Serial.printf("UART1 ready: TX=IO%d RX=IO%d baud=%d\n", PIN_LINK_TX, PIN_LINK_RX, LINK_BAUD);
    Serial.println("arduino skeleton READY");
}

void loop(void)
{
    /* 收帧 */
    while (Serial1.available() > 0) {
        feed_rx_byte((uint8_t)Serial1.read());
    }

    /* 1 Hz 发状态帧 + banner（温度占位缓慢变化，便于确认"链路在跑"） */
    uint32_t now = millis();
    if (now - g_last_ms >= 1000) {
        g_last_ms = now;
        g_temp_placeholder = 25.0f + (float)((now / 1000) % 20);
        send_status();
        Serial.printf("[banner] t=%u rx=%u tx=%u crcerr=%u temp=%.1f C\n",
                      (unsigned)now, (unsigned)g_frames_rx, (unsigned)g_frames_tx,
                      (unsigned)g_crc_err, g_temp_placeholder);
    }
}
