/**
 * @file contract.h
 * @brief 模块 08 · 3.8 S31↔F103 链路 —— 数据契约唯一源（双端共用）
 *
 * 契约来源：《项目总起大纲》§11.1 数据契约 / §11.2 状态机分支 / §11.3 坐标与匹配
 *           / §11.4 存储与资源 / §11.6 通信可靠性。字段一律按 §11，不得自行发明。
 *
 * 本文件覆盖：
 *   1. hotspot_t（§11.1）—— 热像 160×120 坐标，键值：t_max/x/y/ts_ms/ffc_ok
 *   2. element_map（§11.1）—— TF FAT32 JSON 主存，NVS 仅存 map_ptr/map_crc/小地图缓存
 *   3. cat 枚举（§11.1）—— regulator/ic/resistor/capacitor/inductor/connector/other
 *   4. log_rec_t 与 type 枚举（§11.1）
 *   5. 匹配规则常量（§11.3）—— 外扩 2 px / 多命中取面积最小 / 最近且 ≤8 px
 *   6. 判定阈值与防护常量（§6）—— 70 ℃/3 s、90 ℃ 连续 2 帧、像素 -20–150 ℃、链路超时 2 s
 *   7. NVS 命名空间与键（§11.4，键名固定不得另起）
 *   8. JSON 命令/事件枚举（§11.1 物联网 JSON，BLE 与 WiFi 同一套）
 *
 * 【引脚落值（§17，Final-2026-12-05）——本模块涉及】
 *   链路 S31 UART1 TX=IO38(RX of F103 PA10) / RX=IO13(TX of F103 PA9)，IO13 10K 上拉
 *   执行端在 F103：继电器 IN=PB5（低吸合）、负载开关 EN=PB6（高=通）、到站传感器=PB7
 *   S31 总负载/深睡监督 = IO12
 *
 * 【跨编译器对齐（§11.1）】
 *   跨 MCU struct 一律 pack(1)、小端；S31 C++ 与 F103 纯 C 各自静态断言 sizeof 与偏移。
 *
 * @note 本文件为 00-shared 唯一接口源，禁止两端各自私改；改契约须同步主机+从机+大纲§11。
 */
#ifndef CONTRACT_H
#define CONTRACT_H

#include <stdint.h>
#include <stddef.h>

#include "link_proto.h" /* 复用 LINK_STATIC_ASSERT / LINK_ASSERT_* 宏 */

#ifdef __cplusplus
extern "C" {
#endif

/* ===================================================================== */
/* 1. hotspot_t（§11.1 逐字）                                             */
/*    {float t_max; uint16 x; uint16 y; uint32 ts_ms; uint8 ffc_ok;}     */
/*    坐标为热像 0–159 / 0–119；ts_ms 为开机毫秒计时（无 RTC 不依赖网络） */
/* ===================================================================== */
#pragma pack(push, 1)
typedef struct {
    float    t_max;   /* offset 0  最高温 ℃ */
    uint16_t x;       /* offset 4  热像列 0–159 */
    uint16_t y;       /* offset 6  热像行 0–119 */
    uint32_t ts_ms;   /* offset 8  开机毫秒 */
    uint8_t  ffc_ok;  /* offset 12 本帧是否已做过 FFC（1=有效） */
} hotspot_t;          /* sizeof = 13 */
#pragma pack(pop)

/* 静态断言：字段布局跨端一致（显式命名，避免 AC5 的 ## 展开差异） */
LINK_STATIC_ASSERT(sizeof(hotspot_t) == 13, hotspot_size_13);
LINK_STATIC_ASSERT(offsetof(hotspot_t, t_max) == 0, hotspot_off_tmax_0);
LINK_STATIC_ASSERT(offsetof(hotspot_t, x) == 4, hotspot_off_x_4);
LINK_STATIC_ASSERT(offsetof(hotspot_t, y) == 6, hotspot_off_y_6);
LINK_STATIC_ASSERT(offsetof(hotspot_t, ts_ms) == 8, hotspot_off_ts_8);
LINK_STATIC_ASSERT(offsetof(hotspot_t, ffc_ok) == 12, hotspot_off_ffc_12);
/* 热像坐标范围（§11.1：0–159 / 0–119） */
#define HOTSPOT_X_MAX    (LINK_SENSE_W - 1U)   /* 159 */
#define HOTSPOT_Y_MAX   (LINK_SENSE_H - 1U)    /* 119 */

/* ===================================================================== */
/* 2. element_map（§11.1 逐字）                                           */
/*    {"ver":1,"img_w":640,"img_h":480,"items":[{"id","ref","name",      */
/*      "cat","bbox":[x,y,w,h]}]}  坐标为 OV2640 VGA 像素                */
/* ===================================================================== */
#define ELEMENT_MAP_VER          1U
#define ELEMENT_MAP_IMG_W        640U
#define ELEMENT_MAP_IMG_H        480U
#define ELEMENT_MAP_MAX_ITEMS    128U   /* 单板元件上限（PSRAM 驻留，远超典型板） */
#define ELEMENT_MAP_REF_MAX      16U    /* 位号字符串最大长度（含结尾 0），如 "U12" */
#define ELEMENT_MAP_NAME_MAX     48U    /* 名称字符串最大长度（含结尾 0） */
#define ELEMENT_MAP_CAT_MAX      16U    /* 类别字符串最大长度（含结尾 0） */

/* cat 枚举（§11.1，字符串名固定不得改） */
typedef enum {
    ELEMENT_CAT_REGULATOR = 0,  /* "regulator" 稳压器 */
    ELEMENT_CAT_IC        = 1,  /* "ic"        集成电路 */
    ELEMENT_CAT_RESISTOR  = 2,  /* "resistor"  电阻 */
    ELEMENT_CAT_CAPACITOR = 3,  /* "capacitor" 电容 */
    ELEMENT_CAT_INDUCTOR  = 4,  /* "inductor"  电感 */
    ELEMENT_CAT_CONNECTOR = 5,  /* "connector" 连接器 */
    ELEMENT_CAT_OTHER     = 6,  /* "other"     其他 */
    ELEMENT_CAT_MAX       = 6,
} element_cat_t;

/* bbox：[x, y, w, h]，OV2640 VGA 像素（§11.1） */
typedef struct {
    int32_t x;
    int32_t y;
    int32_t w;
    int32_t h;
} element_bbox_t;

/* 单个元件（内存表示；JSON 字段名固定见 element_map_json 注释） */
typedef struct {
    int32_t       id;
    char          ref[ELEMENT_MAP_REF_MAX];    /* 位号，如 "U3" */
    char          name[ELEMENT_MAP_NAME_MAX];  /* 名称，如 "稳压芯片" */
    element_cat_t cat;
    element_bbox_t bbox;                        /* VGA 像素 */
} element_item_t;

/* 元件地图（§11.1；主存 TF，NVS 仅存指针/CRC/小缓存） */
typedef struct {
    uint32_t       ver;        /* 固定 ELEMENT_MAP_VER=1 */
    uint32_t       img_w;      /* 固定 640 */
    uint32_t       img_h;      /* 固定 480 */
    uint32_t       count;      /* items 有效数 */
    element_item_t items[ELEMENT_MAP_MAX_ITEMS];
} element_map_t;

/* cat -> 字符串（§11.1 固定名） */
const char *element_cat_to_str(element_cat_t cat);
element_cat_t element_cat_from_str(const char *s);

/* ===================================================================== */
/* 3. log_rec_t（§11.1 逐字）                                             */
/*    {uint32 seq; uint32 ts_ms; uint8 type; int16 t_max; uint8 station; */
/*     uint8 detail;}  seq 跨重启单调递增（NVS 计数器），复盘按 seq 排序 */
/* ===================================================================== */
#pragma pack(push, 1)
typedef struct {
    uint32_t seq;      /* offset 0  */
    uint32_t ts_ms;    /* offset 4  */
    uint8_t  type;     /* offset 8  */
    int16_t  t_max;    /* offset 9  单位 0.1 ℃（如 703 = 70.3 ℃） */
    uint8_t  station;  /* offset 11 */
    uint8_t  detail;   /* offset 12 */
} log_rec_t;           /* sizeof = 13 */
#pragma pack(pop)

/* 静态断言：字段布局跨端一致（显式命名） */
LINK_STATIC_ASSERT(sizeof(log_rec_t) == 13, logrec_size_13);
LINK_STATIC_ASSERT(offsetof(log_rec_t, seq) == 0, logrec_off_seq_0);
LINK_STATIC_ASSERT(offsetof(log_rec_t, ts_ms) == 4, logrec_off_ts_4);
LINK_STATIC_ASSERT(offsetof(log_rec_t, type) == 8, logrec_off_type_8);
LINK_STATIC_ASSERT(offsetof(log_rec_t, t_max) == 9, logrec_off_tmax_9);
LINK_STATIC_ASSERT(offsetof(log_rec_t, station) == 11, logrec_off_station_11);
LINK_STATIC_ASSERT(offsetof(log_rec_t, detail) == 12, logrec_off_detail_12);
/* log type 枚举（§11.1：alarm/cutoff/dock/reset/calib/link_fault/cmd/estop） */
typedef enum {
    LOG_TYPE_ALARM      = 0,
    LOG_TYPE_CUTOFF     = 1,
    LOG_TYPE_DOCK       = 2,
    LOG_TYPE_RESET      = 3,
    LOG_TYPE_CALIB      = 4,
    LOG_TYPE_LINK_FAULT = 5,
    LOG_TYPE_CMD        = 6,
    LOG_TYPE_ESTOP      = 7,
    LOG_TYPE_MAX        = 7,
} log_type_t;

/* ===================================================================== */
/* 4. 匹配规则常量（§11.3）                                               */
/* ===================================================================== */
#define MATCH_BBOX_EXPAND_PX      2      /* bbox 外扩 2 px 内即命中（NVS 可调） */
#define MATCH_NEAREST_MAX_PX      8      /* 无落入时取中心距最近且 ≤8 px（NVS 可调） */
#define MATCH_DEFAULT_STATION     0      /* 默认工位号 */

/* ===================================================================== */
/* 5. 判定阈值与防护常量（§3.3 / §6）                                     */
/*    运行期可改项存 NVS，这里只是默认值                                  */
/* ===================================================================== */
#define JUDGE_THR_WARN_C          70.0f   /* ≥70 ℃ 持续 ≥3 s → 报警 */
#define JUDGE_THR_WARN_MS         3000U
#define JUDGE_THR_CUT_C           90.0f   /* ≥90 ℃ 连续 2 帧 → 立即报警+断电 */
#define JUDGE_THR_CUT_FRAMES      2U      /* 连续帧数（或 3 帧中 2 帧） */
#define JUDGE_SINGLE_SPIKE_LOG_ONLY 1U    /* 单帧尖峰只记日志不脱扣（§3.3） */

#define PIXEL_TEMP_MIN_C          (-20.0f) /* 像素温度合理范围下限（NVS 可调） */
#define PIXEL_TEMP_MAX_C          150.0f   /* 像素温度合理范围上限（NVS 可调） */

#define THERMAL_FRAME_TIMEOUT_MS  2000U    /* 测温链路无帧 >2 s → link_fault（§6） */
#define LINK_CMD_RESEND_MS          200U   /* 命令帧 200 ms 超时重发（§11.6） */
#define LINK_CMD_RETRY               3U    /* 最多 3 次后报链路故障（§11.6） */
#define LINK_CMD_ACK_MAX_WAIT_MS   (LINK_CMD_RESEND_MS * (LINK_CMD_RETRY + 1U)) /* 800 ms */
#define LINK_READY_WATERMARK_PCT     75U   /* 接收缓冲水位（§3.8 流控） */
#define PENDING_CONFIRM_TIMEOUT_MS 10000U  /* pending_confirm 10 s 超时（§11.2） */
#define MOVE_TIMEOUT_MS            10000U  /* MOVE 超时 10 s（§11.2） */
#define F103_LINK_WATCHDOG_MS        500U  /* F103 链路 watchdog（§17 失效安全） */
#define ESTOP_MAX_LATENCY_MS         200U  /* 急停 ≤200 ms（§7.15） */
#define ALARM_TO_CUTOFF_MAX_MS      2000U  /* 播报到断电 ≤2 s（§6） */
#define REFUSE_ARM_TEMP_C         70.0f    /* 复位后 ≥70 ℃ 拒闭（§3.5） */

/* pending_confirm 取值（§3.4：none/recog/arm/shutdown） */
typedef enum {
    PENDING_NONE     = 0,
    PENDING_RECOG    = 1,
    PENDING_ARM      = 2,
    PENDING_SHUTDOWN = 3,
} pending_confirm_t;

/* ===================================================================== */
/* 6. 语音命令词表（§3.4 / §6：13 条，id 1–13 固定，NVS 存文本可改）       */
/*    业务代码只引用 id，改说法不动逻辑                                   */
/* ===================================================================== */
typedef enum {
    VOICE_CMD_CLOSE_RELAY      = 1,   /* 闭合继电器（高危，需二次确认） */
    VOICE_CMD_OPEN_RELAY       = 2,   /* 断开继电器 */
    VOICE_CMD_MOTOR_OFF        = 3,   /* 关闭移动 */
    VOICE_CMD_MOTOR_ON         = 4,   /* 启动移动 */
    VOICE_CMD_SHUTDOWN         = 5,   /* 关闭装置（高危，需二次确认） */
    VOICE_CMD_FORWARD          = 6,   /* 前进 */
    VOICE_CMD_BACKWARD         = 7,   /* 后退 */
    VOICE_CMD_TURN_LEFT        = 8,   /* 左转 */
    VOICE_CMD_TURN_RIGHT       = 9,   /* 右转 */
    VOICE_CMD_STOP             = 10,  /* 停止（急停语义，优先级最高） */
    VOICE_CMD_REIDENTIFY       = 11,  /* 重新识别电路板 */
    VOICE_CMD_SAVE_MAP         = 12,  /* 保存元件地图 */
    VOICE_CMD_CONFIRM          = 13,  /* 确认 */
    VOICE_CMD_MIN              = 1,
    VOICE_CMD_MAX              = 13,
} voice_cmd_id_t;

/* 运动类命令集合（§3.4：仅继电器断开时有效） */
#define VOICE_CMD_IS_MOTION(id) \
    ((id) == VOICE_CMD_FORWARD || (id) == VOICE_CMD_BACKWARD || \
     (id) == VOICE_CMD_TURN_LEFT || (id) == VOICE_CMD_TURN_RIGHT)

/* 高危命令集合（§3.4：需二次确认） */
#define VOICE_CMD_IS_DANGEROUS(id) \
    ((id) == VOICE_CMD_CLOSE_RELAY || (id) == VOICE_CMD_SHUTDOWN)

/* 命令词默认文本（NVS cfg/cmdwords 为空时使用；Fixed-2026-12-05） */
extern const char *const kVoiceCmdDefaultText[VOICE_CMD_MAX + 1];

/* ===================================================================== */
/* 7. NVS 命名空间与键（§11.4，键名固定，下游不得另起）                    */
/* ===================================================================== */
#define NVS_NS_CFG        "cfg"
#define NVS_NS_MAP        "map"
#define NVS_NS_CAL        "cal"
#define NVS_NS_LOCK       "lock"
#define NVS_NS_LOGSEQ     "logseq"

#define NVS_KEY_THR_WARN  "thr_warn"     /* f32  报警阈值 ℃ */
#define NVS_KEY_THR_CUT   "thr_cut"      /* f32  断电阈值 ℃ */
#define NVS_KEY_WIFI_SSID "wifi_ssid"    /* str  禁止写死（§6） */
#define NVS_KEY_WIFI_PASS "wifi_pass"    /* str  禁止写死（§6） */
#define NVS_KEY_API_URL   "api_url"      /* str  禁止写死（§6） */
#define NVS_KEY_API_KEY   "api_key"      /* str  禁止写死（§6） */
#define NVS_KEY_CMDWORDS  "cmdwords"     /* blob 13 条命令词文本 */
#define NVS_KEY_MAP_PTR   "map_ptr"      /* str  TF 内地图文件路径 */
#define NVS_KEY_MAP_CRC   "map_crc"      /* u32  地图 CRC */
#define NVS_KEY_AFFINE_PREFIX "affine_"  /* map/affine_<工位号> 3×3 仿射 */
#define NVS_KEY_CAL_A     "a"            /* cal  测温线性项 a */
#define NVS_KEY_CAL_B     "b"            /* cal  测温线性项 b */
#define NVS_KEY_CAL_LUT   "lut_idx"      /* cal  LUT 版本索引 */
#define NVS_KEY_LOCKED    "locked"       /* lock 报警锁定标志（u8） */
#define NVS_KEY_LOG_SEQ   "seq"          /* logseq 跨重启单调计数器（u32） */

/* 仿射：map/affine_<station> 存 9 个 float（3×3 行优先，§11.3） */
#define AFFINE_DIM        3
#define AFFINE_FLOATS     (AFFINE_DIM * AFFINE_DIM)   /* 9 */
#define AFFINE_KEY_MAX    16U                          /* "affine_<u8>" 最大长度 */

/* ===================================================================== */
/* 8. 存储资源规划（§11.4）——16 MB flash 分区                            */
/* ===================================================================== */
#define PART_NVS_KB       64U
#define PART_OTADATA_KB   8U
#define PART_PHY_INIT_KB  4U
#define PART_FACTORY_MB   4U
#define PART_OTA_0_MB     4U
#define PART_OTA_1_MB     4U
#define PART_AUDIO_FS_MB  2U
#define PART_LOG_KB       1024U
#define LOG_RING_MAX_RECORDS 200U   /* 环形轮转上限（默认最近 200 条，NVS 可调） */

/* ===================================================================== */
/* 9. JSON 命令/事件枚举（§11.1：BLE 与 WiFi 同一套协议）                  */
/* ===================================================================== */
typedef enum {
    JSON_CMD_MOVE            = 0,
    JSON_CMD_STOP            = 1,
    JSON_CMD_RESET           = 2,
    JSON_CMD_ARM             = 3,
    JSON_CMD_DISARM          = 4,
    JSON_CMD_MOTOR_ON        = 5,
    JSON_CMD_MOTOR_OFF       = 6,
    JSON_CMD_SHUTDOWN        = 7,
    JSON_CMD_SET_THRESHOLD   = 8,
    JSON_CMD_SET_CMDWORD     = 9,
    JSON_CMD_GET_LOG         = 10,
    JSON_CMD_CONFIG_WIFI     = 11,
    JSON_CMD_EXPORT_CFG      = 12,
    JSON_CMD_IMPORT_CFG      = 13,
    JSON_CMD_REIDENTIFY      = 14,
    JSON_CMD_SAVE_MAP        = 15,
    JSON_CMD_THERMAL_INIT    = 16,
    JSON_CMD_THERMAL_CALIB   = 17,
    JSON_CMD_GET_THERMAL_CFG = 18,
    JSON_CMD_COUNT           = 19,
} json_cmd_t;

typedef enum {
    JSON_EVT_ALARM  = 0,
    JSON_EVT_CUTOFF = 1,
    JSON_EVT_DOCK   = 2,
    JSON_EVT_RESET  = 3,
    JSON_EVT_CALIB  = 4,
    JSON_EVT_COUNT  = 5,
} json_evt_t;

const char *json_cmd_to_str(json_cmd_t c);
const char *json_evt_to_str(json_evt_t e);

/* ===================================================================== */
/* 10. 固件版本标识（日志/网站展示用）                                    */
/* ===================================================================== */
#define CONTRACT_VER "Final-2026-12-05"

#ifdef __cplusplus
}
#endif

#endif /* CONTRACT_H */
