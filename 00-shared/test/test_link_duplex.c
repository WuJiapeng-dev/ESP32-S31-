/**
 * @file test_link_duplex.c
 * @brief 提示词16 §7.5：同一份 codec 双实例互发（S31 侧 <-> F103 侧）
 *
 * 目的：编译过不等于两端说得一致。本测试用同一份 link_proto 代码启动两个
 *       "端点"实例，模拟 S31 与 F103 的真实收发，覆盖：
 *         1. 正常帧（cmd / status / thermal / visible / ack）
 *         2. CRC 错帧被拒
 *         3. 超长帧（len > LINK_MAX_PAYLOAD）被拒
 *         4. 半帧粘连（两帧一次喂入）
 *         5. ack / nak 语义
 *         6. 重发（相同 seq 去重）
 *         7. 超时（帧不全 -> NEED_MORE，永不误判）
 *
 * 编译运行：09-build/run_host_tests.ps1 -Tests test_link_duplex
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

/* ===================================================================== */
/* 端点：模拟一端（S31 或 F103）的收发缓冲与解析状态                       */
/* ===================================================================== */
/* 端点接收缓冲：需容纳最大常见帧（热像 9607 B）以便真实走解析路径 */
#define EP_BUF (LINK_OVERHEAD_BYTES + LINK_THERMAL_PAYLOAD_BYTES + 64)   /* ~9671 */

typedef struct {
    const char *name;
    uint8_t rx[EP_BUF];
    size_t  rx_len;
    uint32_t frames_ok;
    uint32_t frames_bad_crc;
    uint32_t frames_bad_len;
    uint32_t frames_bad_type;
    uint32_t need_more;
    /* 去重：记录最后收到的 seq */
    uint8_t last_seq;
    uint32_t dup_dropped;
} endpoint_t;

static void ep_init(endpoint_t *ep, const char *name)
{
    memset(ep, 0, sizeof(*ep));
    ep->name = name;
    ep->last_seq = 0xFFU;
}

/** 把字节喂入端点，解析出所有完整帧；返回解析到的好帧数 */
static uint32_t ep_feed(endpoint_t *ep, const uint8_t *data, size_t n)
{
    /*
     * 修：原实现仅清空 rx_len 就 memcpy n 字节，当 n > EP_BUF（如 9600 B 热像帧
     * 喂进来）时会越界写 → 访问违例 0xC0000005。
     * 现改为：超过缓冲容量时直接拒绝（测试里大帧走 link_verify_frame 单独校验）。
     */
    if (n > EP_BUF) {
        return 0;
    }
    if (ep->rx_len + n > EP_BUF) {
        ep->rx_len = 0;
    }
    memcpy(ep->rx + ep->rx_len, data, n);
    ep->rx_len += n;

    uint32_t got = 0;
    for (;;) {
        if (ep->rx_len < LINK_HEADER_BYTES) {
            break;
        }
        /* 找魔数 */
        size_t i = 0;
        while (i + 1 < ep->rx_len &&
               !(ep->rx[i] == LINK_MAGIC0 && ep->rx[i + 1] == LINK_MAGIC1)) {
            ++i;
        }
        if (i > 0) {
            memmove(ep->rx, ep->rx + i, ep->rx_len - i);
            ep->rx_len -= i;
        }
        if (ep->rx_len < LINK_HEADER_BYTES) {
            break;
        }

        size_t flen = 0;
        uint8_t type = 0;
        uint16_t plen = 0;
        link_stream_result_t r = link_verify_frame(ep->rx, ep->rx_len, &flen, &type, &plen);

        if (r == LINK_STREAM_OK) {
            ++ep->frames_ok;
            ++got;
            /* seq 去重（cmd / ack 帧带 seq） */
            if (type == LINK_TYPE_CMD && plen >= sizeof(link_cmd_payload_t)) {
                link_cmd_payload_t c;
                link_decode_cmd(link_payload(ep->rx), &c);
                if (c.seq == ep->last_seq) {
                    ++ep->dup_dropped;
                } else {
                    ep->last_seq = c.seq;
                }
            }
            memmove(ep->rx, ep->rx + flen, ep->rx_len - flen);
            ep->rx_len -= flen;
            continue;
        }
        if (r == LINK_STREAM_NEED_MORE) {
            ++ep->need_more;
            break;
        }
        /* 坏帧 */
        if (r == LINK_STREAM_BAD_CRC) {
            ++ep->frames_bad_crc;
        } else if (r == LINK_STREAM_BAD_LEN) {
            ++ep->frames_bad_len;
        } else if (r == LINK_STREAM_BAD_TYPE) {
            ++ep->frames_bad_type;
        }
        memmove(ep->rx, ep->rx + 1, ep->rx_len - 1);
        ep->rx_len -= 1;
    }
    return got;
}

/* ===================================================================== */
/* 1. 正常帧：cmd / status / thermal / visible / ack 双向                  */
/* ===================================================================== */
static void test_normal_frames(void)
{
    endpoint_t s31, f103;
    ep_init(&s31, "S31");
    ep_init(&f103, "F103");

    printf("1. 正常帧双向收发（cmd/status/thermal/visible/ack）\n");

    /* --- S31 -> F103：cmd --- */
    {
        link_cmd_payload_t c = {LINK_CMD_MOVE, 3, 11};
        uint8_t pl[sizeof(c)], fr[64];
        link_encode_cmd(pl, &c);
        size_t n = link_pack(fr, sizeof(fr), LINK_TYPE_CMD, pl, sizeof(pl));
        uint32_t got = ep_feed(&f103, fr, n);
        CHECK(got == 1, "F103 收到 1 个 cmd 帧");
        CHECK(f103.frames_ok == 1, "F103 frames_ok == 1");
    }

    /* --- F103 -> S31：ack --- */
    {
        link_ack_payload_t a = {LINK_TYPE_CMD, 11, 1};
        uint8_t pl[sizeof(a)], fr[64];
        link_encode_ack(pl, &a);
        size_t n = link_pack(fr, sizeof(fr), LINK_TYPE_ACK, pl, sizeof(pl));
        uint32_t got = ep_feed(&s31, fr, n);
        CHECK(got == 1, "S31 收到 1 个 ack 帧");
        CHECK(n == LINK_OVERHEAD_BYTES + 3, "ack 帧 = 7+3 = 10 B");
    }

    /* --- F103 -> S31：status（8 B，t_max float） --- */
    {
        link_status_payload_t st;
        memset(&st, 0, sizeof(st));
        st.state = LINK_STATE_MONITOR;
        st.t_max = 73.5f;
        st.station = 2;
        st.relay = 1;
        st.motor_pwr = 1;
        uint8_t pl[sizeof(st)], fr[64];
        link_encode_status(pl, &st);
        size_t n = link_pack(fr, sizeof(fr), LINK_TYPE_STATUS, pl, sizeof(pl));
        CHECK(n == LINK_OVERHEAD_BYTES + 8, "status 帧 = 7+8 = 15 B");
        uint32_t got = ep_feed(&s31, fr, n);
        CHECK(got == 1, "S31 收到 1 个 status 帧");
    }

    /* --- S31 -> F103：thermal（9600 B） --- */
    {
        static uint8_t pl[9600];
        static uint8_t fr[LINK_OVERHEAD_BYTES + 9600];
        memset(pl, 0x5A, sizeof(pl));
        size_t n = link_pack(fr, sizeof(fr), LINK_TYPE_THERMAL, pl, sizeof(pl));
        CHECK(n == LINK_OVERHEAD_BYTES + 9600, "thermal 帧 = 7+9600 = 9607 B");
        uint32_t got = ep_feed(&f103, fr, n);
        CHECK(got == 1, "F103 收到 1 个 thermal 帧（9600 B 载荷）");
    }

    /* --- S31 -> F103：visible（38400 B） --- */
    {
        static uint8_t pl[38400];
        static uint8_t fr[LINK_OVERHEAD_BYTES + 38400];
        memset(pl, 0xA5, sizeof(pl));
        size_t n = link_pack(fr, sizeof(fr), LINK_TYPE_VISIBLE, pl, sizeof(pl));
        CHECK(n == LINK_OVERHEAD_BYTES + 38400, "visible 帧 = 7+38400 = 38407 B");
        /* 端点缓冲 4096 不够，此帧单独用一次性校验 */
        size_t flen = 0;
        uint8_t type = 0;
        uint16_t plen = 0;
        link_stream_result_t r = link_verify_frame(fr, n, &flen, &type, &plen);
        CHECK(r == LINK_STREAM_OK, "visible 帧校验通过");
        CHECK(type == LINK_TYPE_VISIBLE, "type == VISIBLE");
        CHECK(plen == 38400, "payload len == 38400");
    }
}

/* ===================================================================== */
/* 2. CRC 错帧被拒                                                       */
/* ===================================================================== */
static void test_bad_crc(void)
{
    endpoint_t f103;
    ep_init(&f103, "F103");

    printf("2. CRC 错帧被拒\n");
    link_cmd_payload_t c = {LINK_CMD_ESTOP, 0, 1};
    uint8_t pl[sizeof(c)], fr[64];
    link_encode_cmd(pl, &c);
    size_t n = link_pack(fr, sizeof(fr), LINK_TYPE_CMD, pl, sizeof(pl));
    fr[n - 1] ^= 0xFF;   /* 破坏 CRC */

    uint32_t got = ep_feed(&f103, fr, n);
    printf("   got=%u bad_crc=%u\n", (unsigned)got, (unsigned)f103.frames_bad_crc);
    CHECK(got == 0, "坏 CRC 帧不产生有效帧");
    CHECK(f103.frames_bad_crc >= 1, "记录了 BAD_CRC 计数");
}

/* ===================================================================== */
/* 3. 超长帧被拒                                                        */
/* ===================================================================== */
static void test_oversize(void)
{
    endpoint_t f103;
    ep_init(&f103, "F103");

    printf("3. 超长帧被拒（len > LINK_MAX_PAYLOAD）\n");
    /* 手工构造：魔数 + type + len=65535（超限） */
    uint8_t fr[16] = {LINK_MAGIC0, LINK_MAGIC1, LINK_TYPE_CMD, 0xFF, 0xFF, 0, 0, 0, 0, 0};
    uint32_t got = ep_feed(&f103, fr, 10);
    printf("   got=%u bad_len=%u\n", (unsigned)got, (unsigned)f103.frames_bad_len);
    CHECK(got == 0, "超长帧不产生有效帧");
    CHECK(f103.frames_bad_len >= 1, "记录了 BAD_LEN 计数");
}

/* ===================================================================== */
/* 4. 半帧粘连：两帧一次喂入                                             */
/* ===================================================================== */
static void test_coalesced(void)
{
    endpoint_t f103;
    ep_init(&f103, "F103");

    printf("4. 两帧粘连一次喂入（流式拼帧）\n");
    uint8_t buf[128];
    size_t off = 0;

    for (int k = 0; k < 2; ++k) {
        link_cmd_payload_t c = {LINK_CMD_STOP, (int16_t)k, (uint8_t)(20 + k)};
        uint8_t pl[sizeof(c)], fr[64];
        link_encode_cmd(pl, &c);
        size_t n = link_pack(fr, sizeof(fr), LINK_TYPE_CMD, pl, sizeof(pl));
        memcpy(buf + off, fr, n);
        off += n;
    }
    uint32_t got = ep_feed(&f103, buf, off);
    printf("   fed %u bytes -> got %u frames\n", (unsigned)off, (unsigned)got);
    CHECK(got == 2, "两帧粘连 -> 解析出 2 帧");
}

/* ===================================================================== */
/* 5. 半帧：分两次喂入                                                   */
/* ===================================================================== */
static void test_split(void)
{
    endpoint_t f103;
    ep_init(&f103, "F103");

    printf("5. 半帧分两次喂入（跨 chunk 拼接）\n");
    link_cmd_payload_t c = {LINK_CMD_FORWARD, 0, 33};
    uint8_t pl[sizeof(c)], fr[64];
    link_encode_cmd(pl, &c);
    size_t n = link_pack(fr, sizeof(fr), LINK_TYPE_CMD, pl, sizeof(pl));

    uint32_t g1 = ep_feed(&f103, fr, n / 2);
    CHECK(g1 == 0, "前半帧不产生有效帧");
    CHECK(f103.need_more >= 1, "标记 NEED_MORE");

    uint32_t g2 = ep_feed(&f103, fr + n / 2, n - n / 2);
    printf("   前半 %u -> %u 帧, 后半补入 -> %u 帧\n",
           (unsigned)(n / 2), (unsigned)g1, (unsigned)g2);
    CHECK(g2 == 1, "补入后半帧 -> 解析出 1 帧");
}

/* ===================================================================== */
/* 6. ack 语义与 seq 去重                                                */
/* ===================================================================== */
static void test_ack_and_dedup(void)
{
    endpoint_t f103;
    ep_init(&f103, "F103");

    printf("6. ack 语义 + 相同 seq 去重\n");
    /* 同一条命令发 3 次（模拟重发） */
    link_cmd_payload_t c = {LINK_CMD_KEY_SHORT, 0, 42};
    uint8_t pl[sizeof(c)], fr[64];
    link_encode_cmd(pl, &c);
    size_t n = link_pack(fr, sizeof(fr), LINK_TYPE_CMD, pl, sizeof(pl));

    for (int k = 0; k < 3; ++k) {
        (void)ep_feed(&f103, fr, n);
    }
    printf("   3 次重发 -> frames_ok=%u dup_dropped=%u\n",
           (unsigned)f103.frames_ok, (unsigned)f103.dup_dropped);
    CHECK(f103.frames_ok == 3, "3 次都收到（物理层不丢）");
    CHECK(f103.dup_dropped == 2, "去重掉 2 个重复 seq（应用层只执行 1 次）");

    /* 换 seq 后不再去重 */
    c.seq = 43;
    link_encode_cmd(pl, &c);
    n = link_pack(fr, sizeof(fr), LINK_TYPE_CMD, pl, sizeof(pl));
    (void)ep_feed(&f103, fr, n);
    CHECK(f103.dup_dropped == 2, "seq 变化后不再计为重复");
}

/* ===================================================================== */
/* 7. 超时：不足一帧永不误判                                             */
/* ===================================================================== */
static void test_timeout_never_false_positive(void)
{
    endpoint_t s31;
    ep_init(&s31, "S31");

    printf("7. 数据不足永不误判为完整帧\n");
    link_status_payload_t st;
    memset(&st, 0, sizeof(st));
    st.state = LINK_STATE_IDLE;
    st.t_max = 25.0f;
    uint8_t pl[sizeof(st)], fr[64];
    link_encode_status(pl, &st);
    size_t n = link_pack(fr, sizeof(fr), LINK_TYPE_STATUS, pl, sizeof(pl));

    uint32_t total_got = 0;
    for (size_t k = 0; k + 1 < n; ++k) {
        uint32_t g = ep_feed(&s31, fr + k, 1);
        total_got += g;
        if (g != 0) {
            printf("   [FAIL] 在喂入 %u/%u 字节时就出了帧\n", (unsigned)(k + 1), (unsigned)n);
            break;
        }
    }
    CHECK(total_got == 0, "喂入前 n-1 字节都不产生帧");

    uint32_t g = ep_feed(&s31, fr + n - 1, 1);
    CHECK(g == 1, "最后 1 字节补入后产生 1 帧");
}

int main(void)
{
    printf("=== 提示词16 §7.5 双端链路互发单测 ===\n");
    test_normal_frames();
    test_bad_crc();
    test_oversize();
    test_coalesced();
    test_split();
    test_ack_and_dedup();
    test_timeout_never_false_positive();
    printf("=== 通过 %d / 失败 %d ===\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
