/**
 * @file test_arduino_core.c
 * @brief Arduino 版核心逻辑的主机端验证（提示词 16 §6：Arduino 骨架不许空壳）
 *
 * 目的：Arduino 版用的帧收发逻辑与共享契约完全一致。没有 arduino-cli 时，
 *       至少验证「同一份 link_proto 代码 + 同样的收发算法」在主机上跑通，
 *       证明 Arduino 骨架的业务逻辑不是空的。
 *
 * 覆盖：
 *   1. CRC 标准值 0x29B1
 *   2. link_pack + link_verify_frame 往返（与 Arduino loop 用同一 API）
 *   3. 命令帧解析 + ack 生成（Arkduino handle_command 的等价路径）
 *   4. 状态帧 encode/decode（t_max 是 float）
 *   5. 坏帧（CRC 错）被 link_verify_frame 拒绝
 *   6. 半帧 → LINK_STREAM_NEED_MORE（流式拼接）
 *
 * 编译运行：09-build/run_host_tests.ps1 -Tests test_arduino_core
 */
#include <stdio.h>
#include <string.h>

#include "link_proto.h"

static int g_pass;
static int g_fail;

#define CHECK(cond, msg)                                          \
    do {                                                          \
        if (cond) {                                               \
            ++g_pass;                                             \
        } else {                                                  \
            ++g_fail;                                             \
            printf("  [FAIL] %s  (line %d)\n", (msg), __LINE__);  \
        }                                                         \
    } while (0)

/* ---------------- 1. CRC known vector ---------------- */
static void test_crc(void)
{
    const uint8_t v[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
    uint16_t crc = link_crc16(v, sizeof(v), LINK_CRC16_INIT);
    printf("1. CRC16-CCITT('123456789') = 0x%04X (expect 0x29B1)\n", crc);
    CHECK(crc == 0x29B1, "CRC known vector 0x29B1");
}

/* ---------------- 2. pack + verify 往返 ---------------- */
static void test_roundtrip(void)
{
    uint8_t frame[256];
    link_cmd_payload_t cmd = {0};
    cmd.cmd = LINK_CMD_ESTOP;
    cmd.arg = -1234;
    cmd.seq = 77;

    uint8_t payload[sizeof(link_cmd_payload_t)];
    link_encode_cmd(payload, &cmd);
    size_t n = link_pack(frame, sizeof(frame), LINK_TYPE_CMD, payload, sizeof(payload));

    printf("2. pack cmd: %u bytes (overhead %u + payload %u)\n",
           (unsigned)n, (unsigned)LINK_OVERHEAD_BYTES, (unsigned)sizeof(payload));
    CHECK(n == LINK_OVERHEAD_BYTES + sizeof(payload), "frame length == overhead + payload");
    CHECK(frame[0] == LINK_MAGIC0 && frame[1] == LINK_MAGIC1, "magic A5 5A");

    /* Arduino loop 用的同一 API */
    size_t flen = 0;
    uint8_t type = 0;
    uint16_t plen = 0;
    link_stream_result_t r = link_verify_frame(frame, n, &flen, &type, &plen);
    printf("   verify -> %d, type=0x%02X plen=%u flen=%u\n", (int)r, type,
           (unsigned)plen, (unsigned)flen);
    CHECK(r == LINK_STREAM_OK, "link_verify_frame -> OK");
    CHECK(type == LINK_TYPE_CMD, "type == CMD");
    CHECK(plen == sizeof(link_cmd_payload_t), "payload len == 4");

    link_cmd_payload_t back;
    link_decode_cmd(link_payload(frame), &back);
    printf("   decode cmd=%u arg=%d seq=%u\n", (unsigned)back.cmd, back.arg, (unsigned)back.seq);
    CHECK(back.cmd == cmd.cmd, "cmd roundtrip");
    CHECK(back.arg == cmd.arg, "arg roundtrip (signed)");
    CHECK(back.seq == cmd.seq, "seq roundtrip");
}

/* ---------------- 3. 命令 + ack（Arduino handle_command 等价路径）---------------- */
static void test_cmd_ack(void)
{
    printf("3. 命令帧 -> ack 帧（Arduino 骨架的收发路径）\n");

    /* 收到一条 MOVE 命令 */
    link_cmd_payload_t cmd = {0};
    cmd.cmd = LINK_CMD_MOVE;
    cmd.arg = 3;   /* 工位 3 */
    cmd.seq = 9;

    uint8_t cbuf[sizeof(link_cmd_payload_t)];
    link_encode_cmd(cbuf, &cmd);

    /* 生成 ack（与 .ino 中一致） */
    link_ack_payload_t ack;
    ack.ack_type = LINK_TYPE_CMD;
    ack.seq = cmd.seq;
    ack.ok = 1;
    uint8_t abuf[sizeof(link_ack_payload_t)];
    link_encode_ack(abuf, &ack);

    uint8_t frame[64];
    size_t n = link_pack(frame, sizeof(frame), LINK_TYPE_ACK, abuf, sizeof(abuf));
    CHECK(n == LINK_OVERHEAD_BYTES + 3, "ack frame = 7 + 3 = 10 B");

    size_t flen = 0;
    uint8_t type = 0;
    uint16_t plen = 0;
    CHECK(link_verify_frame(frame, n, &flen, &type, &plen) == LINK_STREAM_OK, "ack verifies");
    link_ack_payload_t back;
    link_decode_ack(link_payload(frame), &back);
    CHECK(back.ack_type == LINK_TYPE_CMD, "ack_type");
    CHECK(back.seq == 9, "ack seq matches");
    CHECK(back.ok == 1, "ack ok=1");
}

/* ---------------- 4. 状态帧（t_max 是 float）---------------- */
static void test_status(void)
{
    printf("4. 状态帧 encode/decode（t_max float，8 B）\n");
    link_status_payload_t st;
    memset(&st, 0, sizeof(st));
    st.state = LINK_STATE_IDLE;
    st.t_max = 42.75f;
    st.station = 2;
    st.relay = 1;
    st.motor_pwr = 0;

    uint8_t buf[8];
    link_encode_status(buf, &st);

    link_status_payload_t back;
    link_decode_status(buf, &back);
    printf("   t_max %.2f -> %.2f\n", st.t_max, back.t_max);
    CHECK(sizeof(link_status_payload_t) == 8, "status struct == 8 B");
    CHECK(back.state == LINK_STATE_IDLE, "state roundtrip");
    CHECK(back.t_max == 42.75f, "t_max float roundtrip");
    CHECK(back.station == 2, "station roundtrip");
    CHECK(back.relay == 1 && back.motor_pwr == 0, "relay/motor roundtrip");
}

/* ---------------- 5. 坏帧被拒 ---------------- */
static void test_bad_crc(void)
{
    printf("5. CRC 损坏的帧被 link_verify_frame 拒绝\n");
    uint8_t frame[64];
    link_ack_payload_t ack = {LINK_TYPE_CMD, 1, 1};
    uint8_t abuf[sizeof(ack)];
    link_encode_ack(abuf, &ack);
    size_t n = link_pack(frame, sizeof(frame), LINK_TYPE_ACK, abuf, sizeof(abuf));

    frame[n - 1] ^= 0xFF;   /* 破坏 CRC 低字节 */

    size_t flen = 0;
    uint8_t type = 0;
    uint16_t plen = 0;
    link_stream_result_t r = link_verify_frame(frame, n, &flen, &type, &plen);
    printf("   corrupted -> result %d (expect BAD_CRC=%d)\n", (int)r, (int)LINK_STREAM_BAD_CRC);
    CHECK(r == LINK_STREAM_BAD_CRC, "corrupted frame rejected as BAD_CRC");
}

/* ---------------- 6. 半帧 -> NEED_MORE（流式拼帧）---------------- */
static void test_half_frame(void)
{
    printf("6. 半帧 -> NEED_MORE（Arduino 逐字节喂入的场景）\n");
    uint8_t frame[64];
    link_cmd_payload_t cmd = {LINK_CMD_STOP, 0, 5};
    uint8_t pbuf[sizeof(cmd)];
    link_encode_cmd(pbuf, &cmd);
    size_t n = link_pack(frame, sizeof(frame), LINK_TYPE_CMD, pbuf, sizeof(pbuf));

    size_t flen = 0;
    uint8_t type = 0;
    uint16_t plen = 0;

    /* 只给前 3 字节（头都没齐） */
    link_stream_result_t r = link_verify_frame(frame, 3, &flen, &type, &plen);
    printf("   avail=3 -> %d (NEED_MORE=%d)\n", (int)r, (int)LINK_STREAM_NEED_MORE);
    CHECK(r == LINK_STREAM_NEED_MORE, "partial header -> NEED_MORE");

    /* 给到 n-1（差 1 字节） */
    r = link_verify_frame(frame, n - 1, &flen, &type, &plen);
    CHECK(r == LINK_STREAM_NEED_MORE, "missing last byte -> NEED_MORE");

    /* 给全部 */
    r = link_verify_frame(frame, n, &flen, &type, &plen);
    CHECK(r == LINK_STREAM_OK, "complete -> OK");
}

int main(void)
{
    printf("=== 提示词16 §6 · Arduino 骨架核心逻辑验证（主机端）===\n");
    test_crc();
    test_roundtrip();
    test_cmd_ack();
    test_status();
    test_bad_crc();
    test_half_frame();
    printf("=== 通过 %d / 失败 %d ===\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
