/**
 * @file link_proto.c
 * @brief 模块 08 · 3.8 链路帧契约实现（双端共用：S31 C++ / F103 AC5 纯 C 都可编译）
 *
 * 契约：link_proto.h（唯一源）。本文件不得引入 RTOS/GPIO/日志等平台依赖，
 *       以保证同一份源码在 S31(ESP-IDF)、F103(Keil AC5)、PC(主机单测) 三处编译行为一致。
 *
 * 【帧格式】魔数 0xA5 0x5A + type(u8) + len(u16LE) + payload + CRC16-CCITT
 *          CRC: poly 0x1021, init 0xFFFF, 覆盖 type+len+payload，线上高字节先发
 * 【引脚落值（§17）】S31 UART1 TX=IO38 / RX=IO13(10K 上拉)；F103 USART1 PA9=TX / PA10=RX
 *                    4.5 Mbps 8N1 + TX/RX DMA（本文件为纯协议层，不碰引脚）
 */
#include "link_proto.h"

#include <string.h>

/* ---------------- CRC16-CCITT（poly 0x1021, init 0xFFFF） ---------------- */
/* 查表法：512 B 常量表换取 4.5 Mbps 下可接受的 CPU 开销（F103 72 MHz 亦可） */
static uint16_t s_crc_table[256];
static int s_crc_table_ready;

static void link_crc_build_table(void)
{
    uint16_t i;
    for (i = 0; i < 256U; ++i) {
        uint16_t crc = (uint16_t)(i << 8);
        uint8_t bit;
        for (bit = 0; bit < 8U; ++bit) {
            if (crc & 0x8000U) {
                crc = (uint16_t)((crc << 1) ^ LINK_CRC16_POLY);
            } else {
                crc = (uint16_t)(crc << 1);
            }
        }
        s_crc_table[i] = crc;
    }
    s_crc_table_ready = 1;
}

uint16_t link_crc16(const uint8_t *data, size_t len, uint16_t crc)
{
    size_t i;
    if (!s_crc_table_ready) {
        link_crc_build_table();
    }
    for (i = 0; i < len; ++i) {
        crc = (uint16_t)((crc << 8) ^ s_crc_table[(uint8_t)((crc >> 8) ^ data[i])]);
    }
    return crc;
}

/* ---------------- 组帧 ---------------- */
size_t link_pack(uint8_t *out, size_t out_cap, uint8_t type,
                 const uint8_t *payload, uint16_t payload_len)
{
    size_t total;
    uint16_t crc;
    size_t i;

    if (!out) {
        return 0;
    }
    if (payload_len > LINK_MAX_PAYLOAD) {
        return 0;
    }
    if (payload_len > 0U && !payload) {
        return 0;
    }
    total = LINK_OVERHEAD_BYTES + (size_t)payload_len;
    if (out_cap < total) {
        return 0;
    }

    out[0] = LINK_MAGIC0;
    out[1] = LINK_MAGIC1;
    out[2] = type;
    out[3] = (uint8_t)(payload_len & 0xFFU);         /* len 小端 */
    out[4] = (uint8_t)((payload_len >> 8) & 0xFFU);

    if (payload_len > 0U) {
        memcpy(&out[LINK_HEADER_BYTES], payload, payload_len);
    }

    /* CRC 覆盖 type + len + payload（不含魔数） */
    crc = link_crc16(&out[2], (size_t)payload_len + 3U, LINK_CRC16_INIT);
    /* CRC 大端写入（高字节先发） */
    out[LINK_HEADER_BYTES + payload_len] = (uint8_t)((crc >> 8) & 0xFFU);
    out[LINK_HEADER_BYTES + payload_len + 1U] = (uint8_t)(crc & 0xFFU);

    (void)i;
    return total;
}

/* ---------------- 校验 ---------------- */
const uint8_t *link_payload(const uint8_t *frame)
{
    return frame ? &frame[LINK_HEADER_BYTES] : NULL;
}

link_stream_result_t link_verify_frame(const uint8_t *frame, size_t avail,
                                       size_t *out_frame_len, uint8_t *out_type,
                                       uint16_t *out_payload_len)
{
    uint16_t payload_len;
    uint16_t crc_calc;
    uint16_t crc_wire;
    size_t total;
    uint8_t type;

    if (!frame) {
        return LINK_STREAM_NEED_MORE;
    }
    if (avail < 2U) {
        return LINK_STREAM_NEED_MORE;
    }
    if (frame[0] != LINK_MAGIC0 || frame[1] != LINK_MAGIC1) {
        return LINK_STREAM_BAD_MAGIC;
    }
    if (avail < LINK_HEADER_BYTES) {
        return LINK_STREAM_NEED_MORE;
    }

    type = frame[2];
    payload_len = (uint16_t)((uint16_t)frame[3] | ((uint16_t)frame[4] << 8));

    if (payload_len > LINK_MAX_PAYLOAD) {
        return LINK_STREAM_BAD_LEN;
    }
    if (!LINK_TYPE_IS_VALID(type)) {
        return LINK_STREAM_BAD_TYPE;
    }

    total = LINK_OVERHEAD_BYTES + (size_t)payload_len;
    if (avail < total) {
        return LINK_STREAM_NEED_MORE;
    }

    crc_calc = link_crc16(&frame[2], (size_t)payload_len + 3U, LINK_CRC16_INIT);
    crc_wire = (uint16_t)(((uint16_t)frame[LINK_HEADER_BYTES + payload_len] << 8) |
                          (uint16_t)frame[LINK_HEADER_BYTES + payload_len + 1U]);
    if (crc_calc != crc_wire) {
        return LINK_STREAM_BAD_CRC;
    }

    if (out_frame_len) {
        *out_frame_len = total;
    }
    if (out_type) {
        *out_type = type;
    }
    if (out_payload_len) {
        *out_payload_len = payload_len;
    }
    return LINK_STREAM_OK;
}

/* ---------------- 命令帧编解码 ---------------- */
void link_encode_cmd(uint8_t *payload, const link_cmd_payload_t *cmd)
{
    if (!payload || !cmd) {
        return;
    }
    payload[0] = cmd->cmd;
    payload[1] = (uint8_t)((uint16_t)cmd->arg & 0xFFU);
    payload[2] = (uint8_t)(((uint16_t)cmd->arg >> 8) & 0xFFU);
    payload[3] = cmd->seq;
}

void link_decode_cmd(const uint8_t *payload, link_cmd_payload_t *cmd)
{
    if (!payload || !cmd) {
        return;
    }
    cmd->cmd = payload[0];
    cmd->arg = (int16_t)((uint16_t)payload[1] | ((uint16_t)payload[2] << 8));
    cmd->seq = payload[3];
}

/* ---------------- 应答帧编解码 ---------------- */
void link_encode_ack(uint8_t *payload, const link_ack_payload_t *ack)
{
    if (!payload || !ack) {
        return;
    }
    payload[0] = ack->ack_type;
    payload[1] = ack->seq;
    payload[2] = ack->ok;
}

void link_decode_ack(const uint8_t *payload, link_ack_payload_t *ack)
{
    if (!payload || !ack) {
        return;
    }
    ack->ack_type = payload[0];
    ack->seq = payload[1];
    ack->ok = payload[2];
}

/* ---------------- float <-> 小端 ---------------- */
uint32_t link_float_to_le32(float v)
{
    uint32_t bits;
    memcpy(&bits, &v, sizeof(bits));
    /* 小端机上原样；ARM/ESP32/RV32 均为小端，此处显式保证字节序 */
    return bits;
}

float link_le32_to_float(uint32_t le)
{
    float v;
    memcpy(&v, &le, sizeof(v));
    return v;
}

/* ---------------- 状态帧编解码 ---------------- */
void link_encode_status(uint8_t *payload, const link_status_payload_t *st)
{
    uint32_t tbits;
    if (!payload || !st) {
        return;
    }
    payload[0] = st->state;
    tbits = link_float_to_le32(st->t_max);
    payload[1] = (uint8_t)(tbits & 0xFFU);
    payload[2] = (uint8_t)((tbits >> 8) & 0xFFU);
    payload[3] = (uint8_t)((tbits >> 16) & 0xFFU);
    payload[4] = (uint8_t)((tbits >> 24) & 0xFFU);
    payload[5] = st->station;
    payload[6] = st->relay;
    payload[7] = st->motor_pwr;
}

void link_decode_status(const uint8_t *payload, link_status_payload_t *st)
{
    uint32_t tbits;
    if (!payload || !st) {
        return;
    }
    st->state = payload[0];
    tbits = (uint32_t)payload[1] | ((uint32_t)payload[2] << 8) |
            ((uint32_t)payload[3] << 16) | ((uint32_t)payload[4] << 24);
    st->t_max = link_le32_to_float(tbits);
    st->station = payload[5];
    st->relay = payload[6];
    st->motor_pwr = payload[7];
}
