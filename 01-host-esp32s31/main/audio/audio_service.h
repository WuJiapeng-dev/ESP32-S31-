/**
 * @file audio_service.h
 * @brief 模块 04 · 3.4 语音播报与语音指令（AudioService）—— 头文件
 *
 * 契约来源：《项目总起大纲》§3.4 / §11.4 / §11.5 / §6 / §7.17；提示词 04。
 *
 * 【引脚落值（§17 / 板载座，本模块不占 P1）】
 *   ES8389 codec：I2C 与 SCCB 共用 **IO0(SDA)/IO1(SCL)**（地址不同不冲突）
 *   I2S：板载固定（BSP 引脚），16 kHz / 16 bit / 单声道
 *   功放使能：**PA_CTRL = IO7**（U4/U5 双功放同使能）
 *   喇叭：**SPKL / SPKR 双座**，单喇叭插任一座均响
 *
 * 【强制契约】
 *   - 13 条命令词（§3.4 / §6）：闭合继电器/断开继电器/关闭移动/启动移动/关闭装置/
 *     前进/后退/左转/右转/停止/重新识别电路板/保存元件地图/确认；无唤醒词常开识别
 *   - 高危二次确认：闭合继电器/关闭装置 → 播"确认…请说'确认'"；
 *     pending_confirm ∈ {none,recog,arm,shutdown}；10 s 超时清除并播"确认超时"
 *   - 播报/识别互斥：audio 任务持互斥锁，播报期间丢弃麦帧防自激
 *   - 单喇叭双座同发：I2S TX **立体声帧 L=R=同一路单声道 PCM**，双座同时输出
 *   - 播报拼接：位号（字母片段 U/R/C/L/D/Q/J + 数字 0–99）+ cat 名 + 固定句
 *   - 播报启动即置断电标志，≤2 s 内断电（不等播完）
 *   - BOARD_MIC_PRESENT 默认 0（麦未到货）；串口 `sim <cmdId>` 注入走完全相同队列
 *
 * 【本模块分层（可测性）】
 *   1. `audio_cmdword.c`  —— 命令词表/13 条映射/二次确认状态机/门控（**纯逻辑，可单测**）
 *   2. `audio_phrase.c`   —— 播报语句拼接（位号+类别+固定句）（**纯逻辑，可单测**）
 *   3. `audio_service.cpp`—— ES8389/I2S/ESP-SR 硬件与任务（依赖硬件，编译验证）
 */
#ifndef AUDIO_SERVICE_H
#define AUDIO_SERVICE_H

#include <stdint.h>
#include <stdbool.h>

#include "contract.h"
#include "event_bus.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ===================================================================== */
/* 1. 命令词与二次确认（纯逻辑，可单测）                                  */
/* ===================================================================== */

/* 命令词 id 取 contract.h 的 voice_cmd_id_t（1–13，§3.4/§6） */

/* 识别来源（日志标签 [RECOG] 用） */
#define AUDIO_SRC_MIC  0U   /* 板载麦 */
#define AUDIO_SRC_SIM  1U   /* 串口 sim 注入 */

/* 识别一次命令词后的处理结果（供主状态机消费） */
typedef struct {
    uint8_t  cmd_id;        /* voice_cmd_id_t */
    uint8_t  source;        /* AUDIO_SRC_* */
    uint16_t confidence;    /* 0–100 */
    uint8_t  needs_confirm; /* 1=已进入 pending_confirm，等待"确认" */
    uint8_t  pending;       /* 当前 pending_confirm_t（0=none） */
    char     tts[64];       /* 立即应播报的文本（确认询问/提示） */
} audio_recog_t;

/* 命令词门控上下文（由主状态机提供，§3.4 状态门控） */
typedef struct {
    uint8_t relay_closed;   /* 1=继电器闭合（MONITOR 类状态） */
    uint8_t locked;         /* 1=锁定态 */
    uint8_t moving;         /* 1=MOVE 行进中 */
    uint8_t speech_busy;    /* 1=播报中（识别暂停） */
} audio_gate_ctx_t;

/** 命令词状态机（含 pending_confirm 与超时） */
typedef struct {
    uint8_t  pending;           /* pending_confirm_t（0=fluke none） */
    uint32_t pending_start_ms;
    uint32_t pending_timeout_ms;/* 默认 10000（§3.4） */
    uint32_t sim_count;
    uint32_t mic_count;
} audio_cmd_state_t;

/** 初始化命令词状态（pending=none，超时 10 s） */
void audio_cmd_init(audio_cmd_state_t *st);

/** 设置 pending 超时（NVS 可调） */
void audio_cmd_set_timeout(audio_cmd_state_t *st, uint32_t ms);

/**
 * @brief 处理一次命令词识别结果（§3.4 全部状态门控 + 二次确认）
 *
 * @param st     命令词状态
 * @param cmd_id voice_cmd_id_t（1–13）
 * @param conf   置信度 0–100
 * @param src    AUDIO_SRC_*（日志/统计）
 * @param ctx    门控上下文（继电器/锁定/MOVE/播报中）
 * @param now_ms 当前毫秒
 * @param out    输出（可为 NULL）
 * @return 1=命令应被执行（同时 out->needs_confirm=1 表示先等确认）；
 *         0=被拒绝/仅作为确认响应（out->tts 有播报文本）
 */
uint8_t audio_cmd_handle(audio_cmd_state_t *st, uint8_t cmd_id, uint16_t conf,
                         uint8_t src, const audio_gate_ctx_t *ctx, uint32_t now_ms,
                         audio_recog_t *out);

/**
 * @brief pending 超时检查（§3.4：10 s 自动清除并播"确认超时"）
 * @param tts_out 超时时填入播报文本
 * @return 1=发生了超时清除
 */
uint8_t audio_cmd_tick(audio_cmd_state_t *st, uint32_t now_ms, char *tts_out, uint32_t cap);

/** @brief 取命令词默认文本（13 条，NVS cfg/cmdwords 可覆盖） */
const char *audio_cmd_text(uint8_t cmd_id);

/* ===================================================================== */
/* 2. 播报语句拼接（纯逻辑，可单测）                                       */
/* ===================================================================== */

/** 元件类别 → 中文类别词（§3.4 "元件类别名"） */
const char *audio_cat_word(uint8_t cat);

/**
 * @brief 拼接异常播报：「位号 + 类别名 + 异常发热即将断电」
 *
 * 例：ref="U3", cat=regulator → "U3稳压芯片异常发热即将断电"
 *
 * @param ref  位号（可空）
 * @param cat  element_cat_t
 * @param out  输出缓冲
 * @param cap  容量
 * @return 写入长度（不含结尾 0）；缓冲不足返回所需长度
 */
int audio_build_alarm_sentence(const char *ref, uint8_t cat, char *out, uint32_t cap);

/** 固定句文本（§11.4 片段清单），id 见 audio_fixed_phrase_t */
typedef enum {
    AUDIO_PH_ALARM_TAIL = 0,     /* 异常发热即将断电 */
    AUDIO_PH_RECEIVED,           /* 收到，执行 */
    AUDIO_PH_PLEASE_RESET,       /* 请先复位 */
    AUDIO_PH_RELAY_CLOSED,       /* 继电器已闭合 */
    AUDIO_PH_RELAY_OPEN,         /* 已断开 */
    AUDIO_PH_DOCK_FAIL,          /* 到站失败 */
    AUDIO_PH_LINK_FAULT,         /* 测温链路故障 */
    AUDIO_PH_PLEASE_OPEN_RELAY,  /* 请先断开继电器 */
    AUDIO_PH_ALREADY_CLOSED,     /* 已闭合 */
    AUDIO_PH_ALREADY_OPEN,       /* 已断开 */
    AUDIO_PH_RECOG_OK,           /* 识别成功 */
    AUDIO_PH_TOO_HOT,            /* 器件温度过高请等待冷却 */
    AUDIO_PH_MAP_SAVED,          /* 元件地图已保存 */
    AUDIO_PH_AREA_ONLY,          /* 仅区域告警无法定位元器件 */
    AUDIO_PH_DOCK_OFFSET,        /* 停靠偏移请核对 */
    AUDIO_PH_CONFIRM_ARM,        /* 确认闭合请说确认 */
    AUDIO_PH_CONFIRM_SHUTDOWN,   /* 确认关机请说确认 */
    AUDIO_PH_CONFIRM_TIMEOUT,    /* 确认超时 */
    AUDIO_PH_NO_PENDING,         /* 无待确认项 */
    AUDIO_PH_COUNT,
} audio_fixed_phrase_t;

const char *audio_fixed_phrase(audio_fixed_phrase_t id);

/* ===================================================================== */
/* 3. 音频硬件服务（ES8389 + I2S + ESP-SR）                              */
/* ===================================================================== */

/* 日志标签契约（04 强制，log-voice.bat 依赖，格式不得改）：
 *   [RECOG] src=mic|sim id=n conf=nn
 *   [CMD] id=n
 *   [CONFIRM] pending=none|recog|arm|shutdown
 *   [TTS] <user text>          —— 原生 UTF-8 文本直出
 *   [TTS] hex=<utf8 bytes>     —— 同时给出 UTF-8 字节（串口编码安全）
 *   [I2S-TX] n=<bytes>
 *   [LINK-TX] hex=<frame bytes>
 *   [TURN-END] cmd=n confirm=... i2s=<bytes> link=<frames> t=<ms> text=<...>
 */

/** 初始化音频（codec/I2S/功放），并启动播报任务 */
bool audio_service_init(void);

/** 启动 MultiNet 识别任务（BOARD_MIC_PRESENT=0 时不启动真麦） */
bool audio_service_start(void);

/**
 * @brief 播报一段文本（TTS）
 *
 * 优先级：播报启动即置断电标志（主状态机读取），≤2 s 内断电不等播完（§3.4）。
 * 播报期间置 speech_busy=1，识别暂停喂麦（§11.5 互斥）。
 */
bool audio_speak(const char *text);

/** @brief 播报固定句 */
bool audio_speak_phrase(audio_fixed_phrase_t id);

/** @brief 是否正在播报（互斥用） */
bool audio_is_speaking(void);

/**
 * @brief sim 注入命令词（无麦全链路，§04 仿真约定）
 * @param cmd_id 1–13
 * @return true 已入队（与真麦命中走完全相同的队列/状态机）
 */
bool audio_sim_inject(uint8_t cmd_id);

/** @brief 主循环轮询：从播报/识别队列取出事件并回调（由 Application 驱动） */
typedef void (*audio_recognized_cb_t)(const audio_recog_t *r);
typedef void (*audio_turn_end_cb_t)(uint8_t cmd_id, uint32_t i2s_bytes,
                                    uint32_t link_frames, uint32_t elapsed_ms);
void audio_service_poll(audio_recognized_cb_t on_recog, audio_turn_end_cb_t on_turn_end);

/** @brief 读取并清零累计 I2S 出站字节（[I2S-TX] 统计） */
uint32_t audio_take_i2s_bytes(void);

/** @brief 读取并清零累计发往 F103 的链路帧数（[LINK-TX] 统计） */
uint32_t audio_take_link_frames(void);

/** @brief 音频自检：codec 是否存在、I2S 是否可写、PA_CTRL 是否可控 */
bool audio_self_test(char *reason, uint32_t cap);

/**
 * @brief 播放一段单频测试音（验收用：确认 SPKL/SPKR 都出声）
 *
 * 走完整播放通路：切 DAC 态(PLL×4) → 拉高 IO7 使能双功放 → I2S TX 写 PCM
 * → 拉低 IO7 回静音 → 切回 ADC 态。
 *
 * @param freq_hz 频率（默认 1000 = 1 kHz）
 * @param ms      时长毫秒（建议 200–500，别太长吵到人）
 * @return true 已播放完成
 */
bool audio_play_test_tone(uint32_t freq_hz, uint32_t ms);

/* ---- 云端语音支持（2026-12-08 新增，供 net/cloud_voice.c 使用）---- */
bool audio_play_pcm_begin(void);
bool audio_play_pcm_write(const int16_t *mono, size_t samples);
void audio_play_pcm_end(void);
bool audio_record_pcm(int16_t *mono, size_t samples, uint32_t timeout_ms);

#ifdef __cplusplus
}
#endif

#endif /* AUDIO_SERVICE_H */
