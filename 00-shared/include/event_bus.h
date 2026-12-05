/**
 * @file event_bus.h
 * @brief 模块 08 · 3.8 链路 —— 事件总线契约唯一源（双端共用，§11.8）
 *
 * 契约来源：《项目总起大纲》§11.8 事件总线契约 / §10 模块类约定。
 *
 * 【投递规则（§11.8 逐字）】
 *   - 模块回调只 Schedule(evt_id, payload) 入主循环队列，主循环统一分发；
 *   - 模块间不直接互调；
 *   - payload 生命周期 = PSRAM 池引用计数，消费后释放；
 *   - 队列满丢最旧 EVT_FRAME_RX，其余事件不丢。
 *
 * 【事件枚举（§11.8 逐字，不得增删）】
 *   EVT_HOTSPOT(hotspot_t) / EVT_FRAME_RX(热像帧指针+seq) / EVT_LINK_FAULT /
 *   EVT_CMD_RX(cmd+arg+seq) / EVT_KEY(short/long/estop) / EVT_VOICE_CMD(cmdword_id+confidence) /
 *   EVT_PENDING_CONFIRM(type+timeout) / EVT_STATE_CHANGE(old,new) / EVT_RECOG_RESULT(map 指针) /
 *   EVT_MAP_SAVED / EVT_DOCK_OK / EVT_DOCK_FAIL / EVT_ALARM / EVT_CUTOFF / EVT_RESET /
 *   EVT_CALIB_DONE / EVT_THERMAL_CFG(auto-config 结果) / EVT_LOG_REC
 *
 * 【引脚落值（§17，Final-2026-12-05）——本模块涉及】
 *   S31 UART1 TX=IO38 / RX=IO13（10K 上拉）；F103 USART1 PA9=TX / PA10=RX
 *   本事件总线本身不直接操作 GPIO；按键事件源在 F103 PB0(备用)/PB1(急停)。
 *
 * @note 本文件为 00-shared 唯一接口源；本模块（08）只负责定义枚举、载荷结构与分发契约，
 *       分发器实现位于 01-host-esp32s31/main/app/（模块 06 交付），F103 侧不需要事件总线。
 */
#ifndef EVENT_BUS_H
#define EVENT_BUS_H

#include <stdint.h>
#include <stddef.h>

#include "link_proto.h"
#include "contract.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ===================================================================== */
/* 1. 事件 ID（§11.8 逐字）                                               */
/* ===================================================================== */
typedef enum {
    EVT_NONE = 0,
    EVT_HOTSPOT = 1,         /* payload: hotspot_t */
    EVT_FRAME_RX = 2,        /* payload: evt_frame_rx_t（热像帧指针+seq） */
    EVT_LINK_FAULT = 3,      /* payload: evt_link_fault_t */
    EVT_CMD_RX = 4,          /* payload: evt_cmd_rx_t（cmd+arg+seq） */
    EVT_KEY = 5,             /* payload: evt_key_t（short/long/estop） */
    EVT_VOICE_CMD = 6,       /* payload: evt_voice_cmd_t（cmdword_id+confidence） */
    EVT_PENDING_CONFIRM = 7, /* payload: evt_pending_confirm_t（type+timeout） */
    EVT_STATE_CHANGE = 8,    /* payload: evt_state_change_t（old,new） */
    EVT_RECOG_RESULT = 9,    /* payload: evt_recog_result_t（map 指针） */
    EVT_MAP_SAVED = 10,      /* payload: 无 */
    EVT_DOCK_OK = 11,        /* payload: 无 */
    EVT_DOCK_FAIL = 12,      /* payload: evt_dock_fail_t（原因码） */
    EVT_ALARM = 13,          /* payload: evt_alarm_t */
    EVT_CUTOFF = 14,         /* payload: evt_cutoff_t */
    EVT_RESET = 15,          /* payload: evt_reset_t */
    EVT_CALIB_DONE = 16,     /* payload: evt_calib_done_t */
    EVT_THERMAL_CFG = 17,    /* payload: evt_thermal_cfg_t（auto-config 结果） */
    EVT_LOG_REC = 18,        /* payload: log_rec_t */
    EVT_MAX = 18,
} evt_id_t;

/* ===================================================================== */
/* 2. 事件载荷（§11.8 括号内字段）                                        */
/* ===================================================================== */
/* EVT_KEY 的按键类型 */
typedef enum {
    KEY_EVT_SHORT = 0,  /* 短按：继电器切换请求 */
    KEY_EVT_LONG  = 1,  /* 长按 ≥2 s：清锁定+自恢复 */
    KEY_EVT_ESTOP = 2,  /* 急停（PB1，最高优先级） */
} key_evt_t;

/* EVT_FRAME_RX：热像帧指针 + seq（帧缓冲在 PSRAM，引用计数见 §11.8） */
typedef struct {
    const uint16_t *pixels;   /* 80×60 RGB565，共 4800 像素（显示用降采样） */
    uint32_t        seq;      /* 帧序号（发送侧递增） */
    uint32_t        ts_ms;    /* 接收时刻 */
} evt_frame_rx_t;

/* EVT_LINK_FAULT：链路故障原因 */
typedef enum {
    LINK_FAULT_NONE        = 0,
    LINK_FAULT_ACK_TIMEOUT = 1,  /* 命令帧 ack 超时重发×3 仍失败（§11.6） */
    LINK_FAULT_CRC_ERRORS  = 2,  /* CRC 错持续超阈值 */
    LINK_FAULT_NO_FRAMES   = 3,  /* 长时间无有效帧（F103 watchdog / S31 收帧超时） */
    LINK_FAULT_OVERFLOW    = 4,  /* 接收缓冲溢出 */
} link_fault_reason_t;

typedef struct {
    link_fault_reason_t reason;
    uint32_t            counter;  /* 累计计数（调试用） */
    uint32_t            ts_ms;
} evt_link_fault_t;

/* EVT_CMD_RX：收到的命令帧内容（§11.1 cmd+arg+seq） */
typedef struct {
    uint8_t cmd;
    int16_t arg;
    uint8_t seq;
} evt_cmd_rx_t;

/* EVT_KEY */
typedef struct {
    key_evt_t type;
    uint8_t   source;   /* 0=F103 备用键 PB0, 1=F103 急停键 PB1 */
    uint32_t  ts_ms;
} evt_key_t;

/* EVT_VOICE_CMD：cmdword_id 取 voice_cmd_id_t（1–13） */
typedef struct {
    uint8_t  cmdword_id;
    uint16_t confidence;  /* 0–100 */
    uint8_t  source;      /* 0=板载麦, 1=sim 注入 */
    char     text[32];    /* 识别到的文本（调试） */
} evt_voice_cmd_t;

/* EVT_PENDING_CONFIRM：type 取 pending_confirm_t；timeout=1 表示本次是超时清除 */
typedef struct {
    uint8_t type;
    uint8_t timeout;
} evt_pending_confirm_t;

/* EVT_STATE_CHANGE */
typedef struct {
    uint8_t old_state;
    uint8_t new_state;
} evt_state_change_t;

/* EVT_RECOG_RESULT：地图指针（内存生效副本，§3.1） */
typedef struct {
    const element_map_t *map;
    uint32_t             item_count;
    uint8_t              degraded;  /* 1=降级（无缓存且断网），播兜底 */
} evt_recog_result_t;

/* EVT_DOCK_FAIL 原因 */
typedef enum {
    DOCK_FAIL_TIMEOUT        = 1,  /* MOVE 超时（§11.2） */
    DOCK_FAIL_BASEFRAME_MISMATCH = 2, /* 软到站基准帧比对失败（§11.2） */
} dock_fail_reason_t;

typedef struct {
    uint8_t reason;
} evt_dock_fail_t;

/* EVT_ALARM / EVT_CUTOFF 原因 */
typedef enum {
    ALARM_CAUSE_WARN     = 1,  /* ≥70 ℃ 持续 ≥3 s */
    ALARM_CAUSE_CUT      = 2,  /* ≥90 ℃ 连续 2 帧 */
    ALARM_CAUSE_LINK     = 3,  /* 测温链路故障（§11.2：ALARM→CUTOFF） */
    ALARM_CAUSE_ESTOP    = 4,  /* 急停 */
} alarm_cause_t;

typedef struct {
    hotspot_t    hotspot;
    alarm_cause_t cause;
    char         ref[ELEMENT_MAP_REF_MAX];   /* 命中位号，未命中为空串 */
    char         name[ELEMENT_MAP_NAME_MAX]; /* 命中名称 */
    uint8_t      cat;
    uint8_t      matched;                    /* 0=未命中地图，走兜底播报 */
} evt_alarm_t;

typedef struct {
    alarm_cause_t cause;
    char          ref[ELEMENT_MAP_REF_MAX];
    uint8_t       station;
} evt_cutoff_t;

/* EVT_RESET：复位来源 */
typedef enum {
    RESET_SRC_KEY_LONG   = 1,  /* F103 长按 cmd11 */
    RESET_SRC_REMOTE     = 2,  /* 二期远程 reset */
    RESET_SRC_CMD        = 3,  /* 链路 cmd3 复位确认 */
} reset_source_t;

typedef struct {
    uint8_t source;
} evt_reset_t;

/* EVT_CALIB_DONE：测温 (a,b) 标定 / 仿射标定完成 */
typedef struct {
    uint8_t  kind;   /* 0=测温线性项, 1=工位仿射 */
    uint8_t  station;
    float    a;
    float    b;
    uint32_t residual_ppm; /* 残差（ppm 或像素误差×100），超阈值提示重采 */
} evt_calib_done_t;

/* EVT_THERMAL_CFG：thermal_init/calib/get_cfg 自动配置结果（§3.2 可上报） */
typedef struct {
    uint8_t  cmd;        /* json_cmd_t：THERMAL_INIT / THERMAL_CALIB / GET_THERMAL_CFG */
    uint8_t  ok;
    uint8_t  ffc_ok;
    uint16_t fps_x10;
    char     reason[48]; /* 失败原因（可上报给网站） */
} evt_thermal_cfg_t;

/* ===================================================================== */
/* 3. 事件项与队列契约（§11.8）                                           */
/* ===================================================================== */
#define EVT_QUEUE_DEPTH        32U    /* 主循环队列深度 */
#define EVT_PAYLOAD_REFCOUNT_MAX 4U   /* payload 引用计数上限 */

/* 事件项：小载荷内联拷贝，大载荷（EVT_FRAME_RX/EVT_RECOG_RESULT）用指针+引用计数 */
typedef struct {
    evt_id_t id;
    uint32_t ts_ms;
    union {
        hotspot_t             hotspot;
        evt_frame_rx_t        frame;
        evt_link_fault_t      link_fault;
        evt_cmd_rx_t          cmd;
        evt_key_t             key;
        evt_voice_cmd_t       voice;
        evt_pending_confirm_t pending;
        evt_state_change_t    state;
        evt_recog_result_t    recog;
        evt_dock_fail_t       dock_fail;
        evt_alarm_t           alarm;
        evt_cutoff_t          cutoff;
        evt_reset_t           reset;
        evt_calib_done_t      calib;
        evt_thermal_cfg_t     thermal_cfg;
        log_rec_t             log;
        uint8_t               raw[64];
    } u;
} evt_item_t;

/* 队列满时的丢弃策略（§11.8）：只丢最旧 EVT_FRAME_RX，其余事件不丢 */
#define EVT_IS_DROPPABLE_ON_FULL(id) ((id) == EVT_FRAME_RX)

#ifdef __cplusplus
}
#endif

#endif /* EVENT_BUS_H */
