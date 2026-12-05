/**
 * @file link_proto.h
 * @brief 模块 08 · 3.8 S31↔F103 硬件 UART 链路 —— 帧契约唯一源（双端共用）
 *
 * 契约来源：《项目总起大纲》§11.1 / §3.8 / §17，提示词 08。字段一律按 §11，不得自行发明。
 *
 * 【帧格式（§11.1 逐字）】
 *   魔数 0xA5 0x5A | type(u8) | len(u16 小端) | payload | CRC16-CCITT
 *   CRC: poly 0x1021, init 0xFFFF, 覆盖 type+len+payload（不含魔数），大端写入线上（CRC 高字节先发）
 *   max payload = 40000
 *
 * 【帧类型（§11.1）】
 *   0x01 热像帧 RGB565 行优先 80×60=9600B（像素小端；S31 内部判定保留 160×120）
 *   0x05 可见光帧 RGB565 160×120 = 38400B（仅识别期间）
 *   0x02 状态帧 {state u8, t_max float, station u8, relay u8, motor_pwr u8}，1 Hz
 *   0x03 命令帧 {cmd u8, arg i16, seq u8}
 *   0x04 应答帧 {ack_type u8, seq u8, ok u8}
 * cmd: 1 移到工位(arg=工位号) / 2 停靠 / 3 复位确认 / 4 前进 / 5 后退 / 6 左转 / 7 右转
 *      / 8 停止 / 9 速度(arg) / 10 按键短按(继电器切换请求) / 11 按键长按(复位请求) / 12 急停
 *
 * 【通信可靠性（§11.6）】
 *   命令帧带 seq，收方回 0x04；发方 200 ms 超时重发，最多 3 次后报链路故障；
 *   热像帧不重传（丢帧由下一帧覆盖），CRC 错丢弃并计数；
 *   流控 link_tx 队列满时丢最旧热像帧、保最新；状态帧与命令帧不丢。
 *
 * 【引脚落值（§17，Final-2026-12-05）】
 *   S31 UART1: TX=IO38 → F103 PA10(USART1_RX)；RX=IO13 ← F103 PA9(USART1_TX)；IO13 装 10K 上拉
 *   4.5 Mbps 8N1 + TX/RX 均 DMA；>20 cm 降 3 Mbps
 *   位 bang 退路（BOARD_LINK_BITBANG，默认关）：CLK/DATA/READY 三线，本头不涉及引脚
 *
 * 【跨编译器对齐（§11.1）】
 *   跨 MCU struct 一律 pack(1)、小端；S31 C++ 与 F103 Keil AC5 纯 C 各自静态断言 sizeof 与偏移一致。
 *   本文件用 LINK_ASSERT_SIZE / LINK_ASSERT_OFFSET 在编译期断言，两端任一漂移立即编译失败。
 *
 * @note 本文件为 00-shared 唯一接口源，S31 与 F103 都要 include 同一份，禁止各自私改。
 */
#ifndef LINK_PROTO_H
#define LINK_PROTO_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ===================================================================== */
/* 1. 编译期断言（两端共用；F103 AC5 亦支持 typedef 数组负长度技巧）       */
/* ===================================================================== */
/* 极简静态断言：armcc/gcc/clang 对 "typedef char x[cond?1:-1]" 均一致报错。
 * 名称由调用者通过行号不同的独立 typedef 名提供（不使用 ## 拼接，避免 AC5 的
 * 参数粘贴展开差异）。 */
#define LINK_STATIC_ASSERT(cond, msg) \
    typedef char link_static_assert_##msg[(cond) ? 1 : -1]
#define LINK_ASSERT_SIZE(type, size) \
    LINK_STATIC_ASSERT(sizeof(type) == (size), size)
#define LINK_ASSERT_OFFSET(type, field, off) \
    LINK_STATIC_ASSERT(offsetof(type, field) == (off), off)

/* ===================================================================== */
/* 2. 协议常量（§11.1）                                                   */
/* ===================================================================== */
#define LINK_MAGIC0                 0xA5U
#define LINK_MAGIC1                 0x5AU
/* 头 = magic(2) + type(1) + len(2) = 5 B（payload 之前的部分） */
#define LINK_HEADER_BYTES           5U
#define LINK_MAX_PAYLOAD            40000U
#define LINK_CRC_BYTES              2U
/* 线上总长 = 魔数2 + type1 + len2 + payload + crc2 */
#define LINK_OVERHEAD_BYTES         (2U + 1U + 2U + LINK_CRC_BYTES)  /* = 7 */
#define LINK_MAX_FRAME_BYTES        (LINK_OVERHEAD_BYTES + LINK_MAX_PAYLOAD)

/* CRC16-CCITT：poly 0x1021，init 0xFFFF（§11.1） */
#define LINK_CRC16_POLY             0x1021U
#define LINK_CRC16_INIT             0xFFFFU

/* ===================================================================== */
/* 3. 帧类型（§11.1）                                                     */
/* ===================================================================== */
#define LINK_TYPE_THERMAL           0x01U  /* 热像帧 9600 B */
#define LINK_TYPE_STATUS            0x02U  /* 状态帧  8 B   */
#define LINK_TYPE_CMD               0x03U  /* 命令帧  4 B   */
#define LINK_TYPE_ACK               0x04U  /* 应答帧  3 B   */
#define LINK_TYPE_VISIBLE           0x05U  /* 可见光帧 38400 B */

/* 有效帧类型集合（解析器用） */
#define LINK_TYPE_IS_VALID(t) \
    ((t) == LINK_TYPE_THERMAL || (t) == LINK_TYPE_STATUS || \
     (t) == LINK_TYPE_CMD || (t) == LINK_TYPE_ACK || (t) == LINK_TYPE_VISIBLE)

/* 载荷长度（§11.1） */
#define LINK_THERMAL_W              80U
#define LINK_THERMAL_H              60U
#define LINK_THERMAL_PIXELS         (LINK_THERMAL_W * LINK_THERMAL_H)          /* 4800 */
#define LINK_THERMAL_PAYLOAD_BYTES  (LINK_THERMAL_PIXELS * 2U)                 /* 9600 */

#define LINK_VISIBLE_W              160U
#define LINK_VISIBLE_H              120U
#define LINK_VISIBLE_PIXELS         (LINK_VISIBLE_W * LINK_VISIBLE_H)          /* 19200 */
#define LINK_VISIBLE_PAYLOAD_BYTES  (LINK_VISIBLE_PIXELS * 2U)                 /* 38400 */

/* S31 内部判定坐标（§11.1/§11.3：判定仍用 160×120 全分辨率） */
#define LINK_SENSE_W                160U
#define LINK_SENSE_H                120U

/* ===================================================================== */
/* 4. 命令号（§11.1 cmd 1–12，不得增删）                                   */
/* ===================================================================== */
#define LINK_CMD_MOVE               1U   /* arg=工位号 */
#define LINK_CMD_DOCK               2U   /* 停靠 */
#define LINK_CMD_RESET_ACK          3U   /* 复位确认 */
#define LINK_CMD_FORWARD            4U   /* 前进 */
#define LINK_CMD_BACKWARD           5U   /* 后退 */
#define LINK_CMD_TURN_LEFT          6U   /* 左转 */
#define LINK_CMD_TURN_RIGHT         7U   /* 右转 */
#define LINK_CMD_STOP               8U   /* 停止 */
#define LINK_CMD_SPEED              9U   /* arg=速度 */
#define LINK_CMD_KEY_SHORT          10U  /* 按键短按：继电器切换请求 */
#define LINK_CMD_KEY_LONG           11U  /* 按键长按：复位请求 */
#define LINK_CMD_ESTOP              12U  /* 急停 */

#define LINK_CMD_MIN                1U
#define LINK_CMD_MAX                12U
#define LINK_CMD_IS_VALID(c)        ((c) >= LINK_CMD_MIN && (c) <= LINK_CMD_MAX)

/* ===================================================================== */
/* 5. 状态机枚举（§11.1 status.state / §3.6）                              */
/* ===================================================================== */
typedef enum {
    LINK_STATE_IDLE     = 0,
    LINK_STATE_MOVE     = 1,
    LINK_STATE_DOCK     = 2,
    LINK_STATE_RECOG    = 3,
    LINK_STATE_WAIT_ARM = 4,
    LINK_STATE_MONITOR  = 5,
    LINK_STATE_ALARM    = 6,
    LINK_STATE_CUTOFF   = 7,
    LINK_STATE_SHUTDOWN = 8,
    LINK_STATE_MAX      = 8,
} link_state_t;

/* relay: 0=断开(常开默认) 1=闭合（§17 PB5 低吸合，但线上语义为逻辑“已闭合”） */
#define LINK_RELAY_OPEN             0U
#define LINK_RELAY_CLOSED           1U

/* motor_pwr: 0=断 1=通（§17 PB6 高=通） */
#define LINK_MOTOR_PWR_OFF          0U
#define LINK_MOTOR_PWR_ON           1U

/* ===================================================================== */
/* 6. 跨 MCU 结构体（§11.1，pack(1) 小端）                                 */
/* ===================================================================== */
#pragma pack(push, 1)

/* 0x03 命令帧 {cmd u8, arg i16, seq u8} = 4 B */
typedef struct {
    uint8_t  cmd;   /* offset 0 */
    int16_t  arg;   /* offset 1，小端 */
    uint8_t  seq;   /* offset 3 */
} link_cmd_payload_t;   /* sizeof = 4 */

/* 0x04 应答帧 {ack_type u8, seq u8, ok u8} = 3 B */
typedef struct {
    uint8_t  ack_type; /* offset 0，被应答帧的 type */
    uint8_t  seq;      /* offset 1 */
    uint8_t  ok;       /* offset 2，0=失败 1=成功 */
} link_ack_payload_t;   /* sizeof = 3 */

/* 0x02 状态帧 {state u8, t_max float, station u8, relay u8, motor_pwr u8} = 8 B */
typedef struct {
    uint8_t  state;      /* offset 0，link_state_t */
    float    t_max;      /* offset 1，小端 IEEE754 */
    uint8_t  station;    /* offset 5 */
    uint8_t  relay;      /* offset 6 */
    uint8_t  motor_pwr;  /* offset 7 */
} link_status_payload_t;   /* sizeof = 8 */

#pragma pack(pop)

/* 静态断言：字段布局跨端一致（F103 用同一份头，armcc 同样执行）
 * 每个断言用独立名称（避免 typedef 重名；AC5 对 ## 参数粘贴的展开有差异，故显式命名） */
LINK_STATIC_ASSERT(sizeof(link_cmd_payload_t) == 4, link_cmd_size_4);
LINK_STATIC_ASSERT(offsetof(link_cmd_payload_t, cmd) == 0, link_cmd_off_cmd_0);
LINK_STATIC_ASSERT(offsetof(link_cmd_payload_t, arg) == 1, link_cmd_off_arg_1);
LINK_STATIC_ASSERT(offsetof(link_cmd_payload_t, seq) == 3, link_cmd_off_seq_3);

LINK_STATIC_ASSERT(sizeof(link_ack_payload_t) == 3, link_ack_size_3);
LINK_STATIC_ASSERT(offsetof(link_ack_payload_t, ack_type) == 0, link_ack_off_type_0);
LINK_STATIC_ASSERT(offsetof(link_ack_payload_t, seq) == 1, link_ack_off_seq_1);
LINK_STATIC_ASSERT(offsetof(link_ack_payload_t, ok) == 2, link_ack_off_ok_2);

LINK_STATIC_ASSERT(sizeof(link_status_payload_t) == 8, link_status_size_8);
LINK_STATIC_ASSERT(offsetof(link_status_payload_t, state) == 0, link_status_off_state_0);
LINK_STATIC_ASSERT(offsetof(link_status_payload_t, t_max) == 1, link_status_off_tmax_1);
LINK_STATIC_ASSERT(offsetof(link_status_payload_t, station) == 5, link_status_off_station_5);
LINK_STATIC_ASSERT(offsetof(link_status_payload_t, relay) == 6, link_status_off_relay_6);
LINK_STATIC_ASSERT(offsetof(link_status_payload_t, motor_pwr) == 7, link_status_off_motor_7);

/* 载荷长度断言（§11.1） */
LINK_STATIC_ASSERT(LINK_THERMAL_PAYLOAD_BYTES == 9600U, payload_thermal_9600);
LINK_STATIC_ASSERT(LINK_VISIBLE_PAYLOAD_BYTES == 38400U, payload_visible_38400);
LINK_STATIC_ASSERT(LINK_MAX_PAYLOAD == 40000U, payload_max_40000);
LINK_STATIC_ASSERT(LINK_OVERHEAD_BYTES == 7U, frame_overhead_7);
LINK_STATIC_ASSERT(LINK_HEADER_BYTES == 5U, frame_header_5);
LINK_STATIC_ASSERT(LINK_CMD_MAX == 12U, cmd_max_12);

/* ===================================================================== */
/* 7. 编解码 API（纯函数，双端共用；无 RTOS/无 GPIO 依赖，便于主机单测）  */
/* ===================================================================== */

/**
 * @brief 计算 CRC16-CCITT（poly 0x1021, init 0xFFFF）
 * @param data 数据
 * @param len  长度
 * @param crc  初值（首调用传 LINK_CRC16_INIT）
 */
uint16_t link_crc16(const uint8_t *data, size_t len, uint16_t crc);

/**
 * @brief 组帧：写 魔数+type+len+payload+crc 到 out
 * @param out       输出缓冲，容量 >= LINK_OVERHEAD_BYTES+payload_len
 * @param out_cap   输出缓冲容量
 * @param type      帧类型
 * @param payload   载荷（可为 NULL 仅当 payload_len==0）
 * @param payload_len 载荷长度，必须 <= LINK_MAX_PAYLOAD
 * @return 实际帧长（字节）；失败返回 0
 */
size_t link_pack(uint8_t *out, size_t out_cap, uint8_t type,
                 const uint8_t *payload, uint16_t payload_len);

/**
 * @brief 校验一帧是否完整且 CRC 正确（从流中定位到的候选帧起始处）
 * @param frame     候选帧起始（指向魔数 0xA5）
 * @param frame_cap 可用长度
 * @param out_type  输出 type（可 NULL）
 * @param out_len   输出 payload 长度（可 NULL）
 * @return 完整帧总字节数；若尚不完整返回 0；若非法（魔数/长度/CRC 错）返回 0 且 *status 区分
 *
 * 为便于解析器区分“需要更多数据”与“确定坏帧”，另提供 link_verify_frame()。
 */
typedef enum {
    LINK_STREAM_OK = 0,        /* 一完整合法帧已就绪 */
    LINK_STREAM_NEED_MORE,     /* 数据不足，等待更多字节 */
    LINK_STREAM_BAD_MAGIC,     /* 当前位置魔数不对 */
    LINK_STREAM_BAD_LEN,       /* 长度字段非法（> max payload） */
    LINK_STREAM_BAD_CRC,       /* CRC 校验失败 */
    LINK_STREAM_BAD_TYPE,      /* 类型非法 */
} link_stream_result_t;

/**
 * @brief 检查从 frame 起的字节流能否构成一帧
 * @param frame     候选帧起始
 * @param avail     可用字节
 * @param out_frame_len 帧总长（OK 时填）
 * @param out_type  帧类型（OK 时填）
 * @param out_payload_len 载荷长度（OK 时填）
 */
link_stream_result_t link_verify_frame(const uint8_t *frame, size_t avail,
                                       size_t *out_frame_len, uint8_t *out_type,
                                       uint16_t *out_payload_len);

/** @brief 取帧内载荷指针（frame 已验证） */
const uint8_t *link_payload(const uint8_t *frame);

/** @brief link_cmd_payload_t 编解码（小端） */
void link_encode_cmd(uint8_t *payload, const link_cmd_payload_t *cmd);
void link_decode_cmd(const uint8_t *payload, link_cmd_payload_t *cmd);

/** @brief link_ack_payload_t 编解码 */
void link_encode_ack(uint8_t *payload, const link_ack_payload_t *ack);
void link_decode_ack(const uint8_t *payload, link_ack_payload_t *ack);

/** @brief link_status_payload_t 编解码（float 按 IEEE754 小端传输） */
void link_encode_status(uint8_t *payload, const link_status_payload_t *st);
void link_decode_status(const uint8_t *payload, link_status_payload_t *st);

/** @brief float <-> 小端 uint32（避免调用端依赖 memcpy 语义） */
uint32_t link_float_to_le32(float v);
float    link_le32_to_float(uint32_t le);

#ifdef __cplusplus
}
#endif

#endif /* LINK_PROTO_H */
