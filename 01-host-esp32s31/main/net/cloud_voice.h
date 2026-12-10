#ifndef __CLOUD_VOICE_H
#define __CLOUD_VOICE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * 云端语音：真 TTS 播报 + 云端 ASR 识别
 *
 * ============================================================================
 * 参考实现
 * ============================================================================
 * 移植自 C:\Users\yyn\Desktop\laba(deepseeek)\laba(deepseeek)\main\ds_tts.c / voice.c
 * （同一块板 ESP32-S31 CB V1.1、同一颗 ES8389 板载麦/喇叭）。
 *
 * ============================================================================
 * 接口（DeepSeek 官方）
 * ============================================================================
 * TTS:  POST https://api.deepseek.com/v1/tools/tts
 *       Header: Authorization: Bearer <API_KEY>
 *       Body:   {"text":"...","voice_id":"stella","format":"pcm"}
 *       响应体 = 音频裸流：24 kHz / 16 bit / 单声道 / 有符号小端 PCM，边合成边返回
 *       → 本端做 3:2 线性插值降到 16 kHz 推 I2S，无需解码器、不改 codec 时钟
 *
 * ASR:  POST https://api.deepseek.com/v1/tools/asr
 *       Header: Authorization: Bearer <API_KEY>
 *       Body:   multipart/form-data，字段 file = 16k/16bit/mono WAV
 *       响应 = JSON，取 "text"
 *
 * ============================================================================
 * 降级策略（铁律）
 * ============================================================================
 * 未填 API Key / WiFi 未连 / HTTP 失败 → 返回 false，调用方退回原来的
 * "占位音节"播报。**绝不让云端不可用影响判温与保护链**。
 * ========================================================================== */

#ifdef __cplusplus
extern "C" {
#endif

/** 初始化（读配置里的 API Key）。返回 false = 未配置，云端语音禁用 */
bool cloud_voice_init(void);

/** 云端语音是否可用（有 Key + WiFi 已连） */
bool cloud_voice_ready(void);

/* ------------------------------- TTS ----------------------------------- */

/** TTS 结果概要 */
typedef struct {
    uint32_t pcm_bytes;    /* 收到的 PCM 总字节 */
    uint32_t elapsed_ms;   /* 耗时 */
    int      http_status;  /* HTTP 状态码，200 正常 */
} cloud_tts_result_t;

/**
 * @brief 合成一段文本并边收边播（24k 降采样到 16k）
 * @param text   UTF-8，≤1024 字节（约 340 汉字）
 * @param result 可空；返回统计
 * @return true = 播报成功
 */
bool cloud_tts_speak(const char *text, cloud_tts_result_t *result);

/* ------------------------------- ASR ----------------------------------- */

/** ASR 结果 */
typedef struct {
    char     text[256];    /* 识别出的文本（UTF-8） */
    int      http_status;
    uint32_t elapsed_ms;
} cloud_asr_result_t;

/**
 * @brief 录 N 秒板载麦 → WAV → 上传 ASR → 文本
 * @param seconds 录音秒数（1..5）
 * @param result  可空
 * @return true = 识别成功且 text 非空
 */
bool cloud_asr_listen(int seconds, cloud_asr_result_t *result);

/**
 * @brief 一次完整"听一句 → 识别 → 匹配命令词 → 返回 cmd_id"
 *
 * 匹配规则：对 13 条命令词做子串包含匹配（ASR 输出常带语气词），
 * 命中多条取最长匹配。
 *
 * @param cmd_id   输出：1..13；0 = 未命中
 * @param raw_text 可空；输出原始识别文本（供日志）
 * @return true = 命中命令词
 */
bool cloud_voice_listen_command(int seconds, uint8_t *cmd_id, char *raw_text,
                                size_t raw_cap);

#ifdef __cplusplus
}
#endif

#endif /* __CLOUD_VOICE_H */
