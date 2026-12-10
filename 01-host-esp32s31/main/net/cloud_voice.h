#ifndef __CLOUD_VOICE_H
#define __CLOUD_VOICE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * 云端语音识别（ASR）—— 2026-12-10 按《提示词 18》重写
 *
 * ============================================================================
 * 本轮范围（重要）
 * ============================================================================
 * **只做麦克风 / 语音识别**。扬声器与 TTS 不做改动：
 *   · cloud_tts_speak() 保留原样（不经本轮验证，且提示词要求只改麦克风）
 *   · 播报链路仍走 audio_speak() 的占位音节 / 原有逻辑
 *
 * ============================================================================
 * 参考实现（照抄对象）
 * ============================================================================
 * C:\Users\yyn\Desktop\laba(deepseeek)\laba(deepseeek)\main\voice.c
 *   · POST https://api.deepseek.com/v1/tools/asr
 *   · multipart/form-data：字段名 file，文件名 a.wav，Content-Type audio/wav
 *   · WAV = 44 字节 RIFF 头 + 16 kHz / 16 bit / 单声道 PCM
 *   · 3 秒 ≈ 96 KB，内存缓冲不落盘
 *   · 响应是 JSON，取 "text" 并把 \uXXXX / \" / \\ / \n 逐个反转义成 UTF-8
 * laba(deepseeek)\main\mic.c
 *   · ES8389 板载麦，16 kHz / 16 bit，双声道采集取左声道
 *   · **+30 dB 数字增益**（不加基本识别不出，是最大嫌疑点）
 *   · 采集前必须先关功放 PA_CTRL=IO7，避免喇叭啸叫/回声灌进麦克风
 *
 * ============================================================================
 * 本轮修的三个真缺陷（对照参考逐条查出来的）
 * ============================================================================
 * 1. 请求体用 esp_http_client_set_post_field() 一次性塞 ~97 KB：
 *    底层要一整块连续缓冲，内部 RAM 紧张时直接失败，且失败不打日志
 *    → 表现为"发了 voice，串口什么都没有"。
 *    改为参考的 esp_http_client_open/write 分块流式写入（4 KB/块）。
 * 2. 响应只做了简化解析，**没有 \uXXXX 反转义**：
 *    中文回来形如 "\u65ad\u5f00" → 命令词永远匹配不上
 *    → 表现为"识别了但不执行"。改为完整 json_unescape()。
 * 3. 全链路日志缺失：录制/HTTP 状态/响应体前 200 字节一处都没打，
 *    出问题完全没法定位。现在每一步都打。
 * ========================================================================== */

#ifdef __cplusplus
extern "C" {
#endif

/** 初始化（读配置里的 API Key）。返回 false = 未配置，云端识别禁用 */
bool cloud_voice_init(void);

/** 云端识别是否可用（有 Key + WiFi 已连） */
bool cloud_voice_ready(void);

/* ---------------------- 麦克风自检（定点验证） ---------------------- */

/**
 * @brief 录 1 秒底噪 + 峰值，打印到串口，用于单独验证麦克风通路。
 *
 * 判据：安静环境 RMS 应有几百（不是 0）；拍手/说话时峰值明显跳高。
 * 不联网、不调用 ASR，纯粹验证"麦克风有没有采到声音"。
 */
bool cloud_voice_mic_selftest(void);

/**
 * @brief 云端连通性自检：DNS 解析 + TCP 443 连接。
 * 用于定位 ESP_ERR_HTTP_CONNECT（DNS 失败 vs 真连不上）。
 */
bool cloud_voice_net_selftest(void);

/** 直接 TLS 握手探测（隔离 esp_http_client 问题） */
bool cloud_voice_tls_selftest(void);

/* ----------------------------- ASR ----------------------------- */

/** ASR 结果 */
typedef struct {
    char     text[256];    /* 识别出的文本（已反转义成 UTF-8） */
    int      http_status;
    uint32_t elapsed_ms;
    uint32_t pcm_bytes;    /* 上传的 PCM 字节数 */
} cloud_asr_result_t;

/**
 * @brief 录 N 秒板载麦 → WAV → 上传 ASR → 文本
 * @param seconds 录音秒数（1..5，默认用 3）
 * @param result  可空
 * @return true = 识别成功且 text 非空
 */
bool cloud_asr_listen(int seconds, cloud_asr_result_t *result);

/**
 * @brief 听一句 → 识别 → 匹配命令词 → 返回 cmd_id
 *
 * 匹配规则：对 13 条命令词做**子串包含**匹配（ASR 输出常带语气词，
 * 例如"请帮我断开继电器吧"应命中"断开继电器"）。命中多条取最长匹配。
 *
 * @param cmd_id   输出：1..13；0 = 未命中
 * @param raw_text 可空；输出原始识别文本（供日志）
 * @return true = 命中命令词
 */
bool cloud_voice_listen_command(int seconds, uint8_t *cmd_id, char *raw_text,
                                size_t raw_cap);

/* ----------------------------- TTS（本轮不改） ----------------------------- */

/** TTS 结果概要 */
typedef struct {
    uint32_t pcm_bytes;
    uint32_t elapsed_ms;
    int      http_status;
} cloud_tts_result_t;

/** 云端 TTS 播报（保持原实现，本轮未验证、未修改） */
bool cloud_tts_speak(const char *text, cloud_tts_result_t *result);

#ifdef __cplusplus
}
#endif

#endif /* __CLOUD_VOICE_H */
