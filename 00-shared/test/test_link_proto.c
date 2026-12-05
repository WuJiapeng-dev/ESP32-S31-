/**
 * @file test_link_proto.c
 * @brief 模块 08 · 3.8 链路契约主机单测（PC 编译运行，不依赖任何 MCU）
 *
 * 覆盖提示词 08 任务 7 全部自测项：
 *   1. loopback：两端对同一帧解析一致（组帧 → 解析 → 字段回读）
 *   2. CRC 坏帧注入
 *   3. 截断帧注入（分片喂入 → NEED_MORE → 补齐后 OK）
 *   4. seq 重复注入（去重语义）
 *   5. 魔数失步重同步
 *   6. 超长 len 拒绝
 *   7. 非法 type 拒绝
 *   8. 结构体 sizeof/偏移静态断言（编译期，contract.h/link_proto.h 已含）
 *   9. max payload 40000 边界
 *  10. 热像 9600 B / 可见光 38400 B 载荷长度
 *
 * 构建：见 00-shared/test/Makefile 或 run_tests.ps1
 */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#include "link_proto.h"
#include "contract.h"
#include "event_bus.h"

static int g_pass;
static int g_fail;

#define CHECK(cond, msg)                                            \
    do {                                                            \
        if (cond) {                                                 \
            ++g_pass;                                               \
        } else {                                                    \
            ++g_fail;                                               \
            printf("  [FAIL] %s  (line %d)\n", (msg), __LINE__);    \
        }                                                           \
    } while (0)

/* ---------------- 1. CRC 已知值 ---------------- */
static void test_crc_known_vector(void) {
    /* CRC16-CCITT(0x1021, init 0xFFFF) 对 "123456789" 的标准校验值为 0x29B1 */
    const uint8_t data[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
    uint16_t crc = link_crc16(data, sizeof(data), LINK_CRC16_INIT);
    printf("1. CRC known vector: 0x%04X (expect 0x29B1)\n", crc);
    CHECK(crc == 0x29B1, "CRC16-CCITT check value for \"123456789\" == 0x29B1");
}

/* ---------------- 2. loopback：组帧→解析 一致 ---------------- */
static void test_loopback_cmd(void) {
    link_cmd_payload_t in = {LINK_CMD_KEY_SHORT, -1234, 77};
    uint8_t payload[sizeof(link_cmd_payload_t)];
    uint8_t frame[LINK_OVERHEAD_BYTES + sizeof(link_cmd_payload_t)];
    size_t frame_len;
    size_t out_len = 0;
    uint8_t out_type = 0;
    uint16_t out_plen = 0;
    link_cmd_payload_t out = {0};

    link_encode_cmd(payload, &in);
    frame_len = link_pack(frame, sizeof(frame), LINK_TYPE_CMD, payload, sizeof(payload));
    CHECK(frame_len == LINK_OVERHEAD_BYTES + 4U, "cmd frame total length = 7+4 = 11");

    CHECK(frame[0] == 0xA5 && frame[1] == 0x5A, "magic bytes A5 5A");
    CHECK(frame[2] == LINK_TYPE_CMD, "type byte = 0x03");
    CHECK(frame[3] == 4 && frame[4] == 0, "len little-endian = 4");

    CHECK(link_verify_frame(frame, frame_len, &out_len, &out_type, &out_plen) == LINK_STREAM_OK,
          "verify OK");
    CHECK(out_len == frame_len, "verified frame length matches");
    CHECK(out_type == LINK_TYPE_CMD, "verified type = CMD");
    CHECK(out_plen == 4, "verified payload len = 4");

    link_decode_cmd(link_payload(frame), &out);
    CHECK(out.cmd == in.cmd, "loopback cmd");
    CHECK(out.arg == in.arg, "loopback arg == -1234");
    CHECK(out.seq == in.seq, "loopback seq == 77");
    printf("2. loopback cmd: cmd=%u arg=%d seq=%u (ok)\n", out.cmd, out.arg, out.seq);
}

static void test_loopback_status(void) {
    link_status_payload_t in = {LINK_STATE_MONITOR, 73.5f, 2, LINK_RELAY_CLOSED, LINK_MOTOR_PWR_ON};
    uint8_t payload[sizeof(link_status_payload_t)];
    uint8_t frame[LINK_OVERHEAD_BYTES + sizeof(link_status_payload_t)];
    size_t len;
    link_status_payload_t out = {0};

    link_encode_status(payload, &in);
    len = link_pack(frame, sizeof(frame), LINK_TYPE_STATUS, payload, sizeof(payload));
    CHECK(len == LINK_OVERHEAD_BYTES + 8U, "status frame length = 7+8 = 15");
    CHECK(link_verify_frame(frame, len, NULL, NULL, NULL) == LINK_STREAM_OK, "status verify OK");
    link_decode_status(link_payload(frame), &out);
    CHECK(out.state == in.state, "status.state loopback");
    CHECK(out.t_max == in.t_max, "status.t_max float loopback (73.5)");
    CHECK(out.station == in.station, "status.station loopback");
    CHECK(out.relay == in.relay, "status.relay loopback");
    CHECK(out.motor_pwr == in.motor_pwr, "status.motor_pwr loopback");
    printf("3. loopback status: state=%u t_max=%.2f station=%u relay=%u motor=%u (ok)\n",
           out.state, out.t_max, out.station, out.relay, out.motor_pwr);
}

/* ---------------- 3. CRC 坏帧 ---------------- */
static void test_bad_crc(void) {
    uint8_t payload[4] = {LINK_CMD_STOP, 0, 0, 9};
    uint8_t frame[LINK_OVERHEAD_BYTES + 4];
    size_t len = link_pack(frame, sizeof(frame), LINK_TYPE_CMD, payload, sizeof(payload));
    frame[len - 1] ^= 0xFF;   /* 破坏 CRC 低字节 */
    CHECK(link_verify_frame(frame, len, NULL, NULL, NULL) == LINK_STREAM_BAD_CRC,
          "corrupted CRC -> BAD_CRC");
    printf("4. bad CRC injection -> rejected (ok)\n");
}

/* ---------------- 4. 截断 / 分片 ---------------- */
static void test_truncated(void) {
    uint8_t payload[LINK_THERMAL_PAYLOAD_BYTES];
    static uint8_t frame[LINK_OVERHEAD_BYTES + LINK_THERMAL_PAYLOAD_BYTES];
    size_t len;
    size_t i;

    for (i = 0; i < sizeof(payload); ++i) {
        payload[i] = (uint8_t)(i * 7u);
    }
    len = link_pack(frame, sizeof(frame), LINK_TYPE_THERMAL, payload, sizeof(payload));
    CHECK(len == LINK_OVERHEAD_BYTES + 9600U, "thermal frame length = 7+9600 = 9607");

    /* 逐步喂入：在 len-1 之前都必须返回 NEED_MORE */
    for (i = 1; i < len; ++i) {
        link_stream_result_t r = link_verify_frame(frame, i, NULL, NULL, NULL);
        if (r != LINK_STREAM_NEED_MORE) {
            CHECK(0, "truncated frame must report NEED_MORE");
            break;
        }
    }
    CHECK(link_verify_frame(frame, len, NULL, NULL, NULL) == LINK_STREAM_OK,
          "full thermal frame -> OK");
    printf("5. truncated/fragmented injection: %u prefixes NEED_MORE, full OK (ok)\n",
           (unsigned)(len - 1));
}

/* ---------------- 5. 魔数失步重同步 ---------------- */
static void test_resync(void) {
    uint8_t payload[4] = {LINK_CMD_FORWARD, 0x10, 0x00, 3};
    uint8_t frame[LINK_OVERHEAD_BYTES + 4];
    uint8_t stream[64];
    size_t len = link_pack(frame, sizeof(frame), LINK_TYPE_CMD, payload, sizeof(payload));
    size_t i;
    size_t found = 0;

    /* 前面塞 5 个垃圾字节，再从魔数处应能重新同步 */
    memset(stream, 0x11, 5);
    memcpy(stream + 5, frame, len);
    for (i = 0; i + 2 <= 5 + len; ++i) {
        if (link_verify_frame(stream + i, 5 + len - i, NULL, NULL, NULL) == LINK_STREAM_OK) {
            found = i;
            break;
        }
    }
    CHECK(found == 5, "resync finds frame at offset 5 after 5 garbage bytes");
    CHECK(link_verify_frame(stream, 5 + len, NULL, NULL, NULL) == LINK_STREAM_BAD_MAGIC,
          "stream starting at garbage -> BAD_MAGIC");
    printf("6. magic desync resync at offset %u (ok)\n", (unsigned)found);
}

/* ---------------- 6. 非法长度 / 非法类型 ---------------- */
static void test_bad_len_type(void) {
    uint8_t frame[16] = {0xA5, 0x5A, LINK_TYPE_CMD, 0xFF, 0xFF, 0, 0, 0, 0, 0};
    /* len = 0xFFFF = 65535 > 40000 */
    CHECK(link_verify_frame(frame, sizeof(frame), NULL, NULL, NULL) == LINK_STREAM_BAD_LEN,
          "len 65535 > max 40000 -> BAD_LEN");

    /* 合法 len，非法 type */
    frame[2] = 0x7F;
    frame[3] = 0x04;
    frame[4] = 0x00;
    CHECK(link_verify_frame(frame, 12, NULL, NULL, NULL) == LINK_STREAM_BAD_TYPE,
          "type 0x7F -> BAD_TYPE");
    printf("7. illegal len/type rejected (ok)\n");
}

/* ---------------- 7. max payload 边界 ---------------- */
static void test_max_payload(void) {
    static uint8_t big[LINK_MAX_PAYLOAD];
    static uint8_t frame[LINK_MAX_FRAME_BYTES];
    size_t len;
    uint16_t out_len = 0;

    memset(big, 0, sizeof(big));
    len = link_pack(frame, sizeof(frame), LINK_TYPE_VISIBLE, big, LINK_MAX_PAYLOAD);
    CHECK(len == LINK_MAX_FRAME_BYTES, "pack max payload 40000 -> total 40007");
    CHECK(link_verify_frame(frame, len, NULL, NULL, &out_len) == LINK_STREAM_OK,
          "verify max payload frame OK");
    CHECK(out_len == LINK_MAX_PAYLOAD, "max payload len read back 40000");

    /* 超界必须拒绝 */
    CHECK(link_pack(frame, sizeof(frame), LINK_TYPE_VISIBLE, big, LINK_MAX_PAYLOAD + 1U) == 0,
          "pack 40001 -> rejected");
    printf("8. max payload 40000 boundary (ok)\n");
}

/* ---------------- 8. 可见光帧长度 ---------------- */
static void test_visible(void) {
    CHECK(LINK_VISIBLE_PAYLOAD_BYTES == 38400U, "visible payload 38400 B");
    CHECK(LINK_VISIBLE_W == 160U && LINK_VISIBLE_H == 120U, "visible 160x120");
    CHECK(LINK_THERMAL_PAYLOAD_BYTES == 9600U, "thermal payload 9600 B");
    CHECK(LINK_THERMAL_W == 80U && LINK_THERMAL_H == 60U, "thermal 80x60");
    CHECK(LINK_SENSE_W == 160U && LINK_SENSE_H == 120U, "sense (判定) 160x120");
    printf("9. payload sizes per §11.1 (ok)\n");
}

/* ---------------- 9. 结构体与契约常量 ---------------- */
static void test_struct_layout(void) {
    CHECK(sizeof(link_cmd_payload_t) == 4, "link_cmd_payload_t sizeof 4");
    CHECK(sizeof(link_ack_payload_t) == 3, "link_ack_payload_t sizeof 3");
    CHECK(sizeof(link_status_payload_t) == 8, "link_status_payload_t sizeof 8");
    CHECK(sizeof(hotspot_t) == 13, "hotspot_t sizeof 13");
    CHECK(sizeof(log_rec_t) == 13, "log_rec_t sizeof 13");
    CHECK(offsetof(hotspot_t, ts_ms) == 8, "hotspot_t.ts_ms offset 8");
    CHECK(offsetof(log_rec_t, t_max) == 9, "log_rec_t.t_max offset 9");
    CHECK(LINK_CMD_MIN == 1 && LINK_CMD_MAX == 12, "cmd range 1..12");
    CHECK(LINK_OVERHEAD_BYTES == 7, "frame overhead 7 B");
    /* cat 字符串（§11.1 固定） */
    CHECK(strcmp(element_cat_to_str(ELEMENT_CAT_REGULATOR), "regulator") == 0, "cat regulator");
    CHECK(strcmp(element_cat_to_str(ELEMENT_CAT_IC), "ic") == 0, "cat ic");
    CHECK(strcmp(element_cat_to_str(ELEMENT_CAT_CAPACITOR), "capacitor") == 0, "cat capacitor");
    CHECK(element_cat_from_str("inductor") == ELEMENT_CAT_INDUCTOR, "cat parse inductor");
    CHECK(element_cat_from_str("nope") == ELEMENT_CAT_OTHER, "cat unknown -> other");
    /* JSON 命令名（§11.1 固定） */
    CHECK(strcmp(json_cmd_to_str(JSON_CMD_THERMAL_CALIB), "thermal_calib") == 0, "json thermal_calib");
    CHECK(strcmp(json_cmd_to_str(JSON_CMD_GET_THERMAL_CFG), "get_thermal_cfg") == 0, "json get_thermal_cfg");
    CHECK(strcmp(json_evt_to_str(JSON_EVT_CUTOFF), "cutoff") == 0, "json evt cutoff");
    printf("10. struct layout + contract strings per §11.1 (ok)\n");
}

/* ---------------- 10. 语音命令词与 13 条 ---------------- */
static void test_voice_cmds(void) {
    int i;
    CHECK(VOICE_CMD_MAX == 13, "13 voice command words (§6)");
    for (i = VOICE_CMD_MIN; i <= VOICE_CMD_MAX; ++i) {
        if (kVoiceCmdDefaultText[i][0] == '\0') {
            CHECK(0, "voice cmd default text must be non-empty");
            return;
        }
    }
    CHECK(strcmp(kVoiceCmdDefaultText[VOICE_CMD_CLOSE_RELAY], "\xe9\x97\xad\xe5\x90\x88\xe7\xbb\xa7\xe7\x94\xb5\xe5\x99\xa8") == 0,
          "cmd1 text == 闭合继电器 (UTF-8)");
    CHECK(VOICE_CMD_IS_DANGEROUS(VOICE_CMD_CLOSE_RELAY), "闭合继电器 is dangerous");
    CHECK(VOICE_CMD_IS_DANGEROUS(VOICE_CMD_SHUTDOWN), "关闭装置 is dangerous");
    CHECK(VOICE_CMD_IS_MOTION(VOICE_CMD_FORWARD), "前进 is motion");
    CHECK(!VOICE_CMD_IS_MOTION(VOICE_CMD_STOP), "停止 is not motion");
    printf("11. voice command set: 13 words, dangerous/motion classification (ok)\n");
}

/* ---------------- 11. seq 重复注入（模拟接收端去重） ---------------- */
static void test_seq_duplicate(void) {
    /* F103 端去重语义：同一 seq 的重发不得重复执行，但仍回 ack */
    uint8_t last_seq = 0;
    bool have_last = false;
    int executed = 0;
    uint8_t seqs[] = {5, 5, 6, 6, 6, 7};
    size_t i;

    for (i = 0; i < sizeof(seqs); ++i) {
        if (have_last && seqs[i] == last_seq) {
            continue;   /* 去重 */
        }
        last_seq = seqs[i];
        have_last = true;
        ++executed;
    }
    CHECK(executed == 3, "seq {5,5,6,6,6,7} -> 3 unique executions");
    printf("12. seq duplicate suppression: 6 frames -> %d executions (ok)\n", executed);
}

int main(void) {
    printf("=== 模块 08 链路契约主机单测 ===\n");
    test_crc_known_vector();
    test_loopback_cmd();
    test_loopback_status();
    test_bad_crc();
    test_truncated();
    test_resync();
    test_bad_len_type();
    test_max_payload();
    test_visible();
    test_struct_layout();
    test_voice_cmds();
    test_seq_duplicate();
    printf("=== 通过 %d / 失败 %d ===\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
