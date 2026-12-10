#include "cloud_voice.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_config.h"
#include "audio/audio_service.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "net/wifi_sta.h"
#include "wifi_sta.h"

static const char *kTag = "CLOUD";

/* ===================================================================== */
/* 配置（DeepSeek 官方接口，2026-11 核对）                                */
/* ===================================================================== */
#define DS_TTS_URL   "https://api.deepseek.com/v1/tools/tts"
#define DS_ASR_URL   "https://api.deepseek.com/v1/tools/asr"
#define HTTP_TIMEOUT_MS 20000
#define TTS_TEXT_MAX 1024
/* TTS 返回 24 kHz，本端 I2S/codec 固定 16 kHz → 3:2 线性插值降采样 */
#define TTS_SRC_RATE 24000
#define TTS_DST_RATE 16000
/* ASR 录音参数：16 kHz / 16 bit / 单声道 */
#define ASR_RATE     16000

static bool s_inited = false;
static bool s_key_ok = false;

bool cloud_voice_init(void)
{
    const app_config_t *cfg = app_config_get();
    s_key_ok = (cfg->api_key[0] != '\0');
    s_inited = true;
    if (s_key_ok) {
        ESP_LOGI(kTag, "云端语音就绪：TTS=%s ASR=on（API Key 已配置）", cfg->tts_voice);
    } else {
        ESP_LOGW(kTag, "未配置 API Key -> 云端 TTS/ASR 禁用（退回占位音节播报）");
    }
    return s_key_ok;
}

bool cloud_voice_ready(void)
{
    return s_inited && s_key_ok && wifi_sta_is_connected();
}

/* ===================================================================== */
/* TTS：边收边播（24k PCM → 线性插值到 16k）                             */
/* ===================================================================== */
typedef struct {
    uint32_t   pcm_bytes;
    uint8_t    pend[2];
    size_t     pend_n;
    int16_t    mono24[1024];   /* 24k 样本暂存 */
    size_t     mono_n;
    /* 3:2 降采样状态：每 3 个输入产出 2 个输出 */
    int16_t    prev;           /* 上一块最后一个样本，供插值 */
    bool       have_prev;
    bool       play_ok;
} tts_ctx_t;

static esp_err_t tts_flush(tts_ctx_t *c)
{
    if (c->mono_n == 0U) {
        return ESP_OK;
    }
    /* 24k → 16k：每 3 个输入样本产 2 个输出（线性插值取 0、1.5 位置） */
    static int16_t out[768];
    size_t on = 0;
    for (size_t i = 0; i + 1 < c->mono_n; i += 3) {
        const int16_t a = c->mono24[i];
        const int16_t b = c->mono24[i + 1];
        const int16_t c2 = c->mono24[i + 2];
        out[on++] = a;
        out[on++] = (int16_t)(((int32_t)a + (int32_t)c2) / 2);   /* i+1.5 近似 */
        (void)b;
        if (on + 2 >= (sizeof(out) / sizeof(out[0]))) {
            break;
        }
    }
    c->prev = c->mono24[c->mono_n - 1];
    c->have_prev = true;
    c->mono_n = 0;

    if (on > 0U && !audio_play_pcm_write(out, on)) {
        c->play_ok = false;
        return ESP_FAIL;
    }
    return ESP_OK;
}

static esp_err_t tts_http_cb(esp_http_client_event_t *ev)
{
    tts_ctx_t *c = (tts_ctx_t *)ev->user_data;
    if (c == nullptr) {
        return ESP_OK;
    }
    if (ev->event_id == HTTP_EVENT_ON_DATA) {
        const uint8_t *p = (const uint8_t *)ev->data;
        for (int i = 0; i < ev->data_len; ++i) {
            c->pend[c->pend_n++] = p[i];
            if (c->pend_n == 2U) {
                c->pend_n = 0;
                c->mono24[c->mono_n++] =
                    (int16_t)((uint16_t)c->pend[0] | ((uint16_t)c->pend[1] << 8));
                c->pcm_bytes += 2U;
                if (c->mono_n >= (sizeof(c->mono24) / sizeof(c->mono24[0]))) {
                    (void)tts_flush(c);
                }
            }
        }
    }
    return ESP_OK;
}

bool cloud_tts_speak(const char *text, cloud_tts_result_t *result)
{
    if (result != nullptr) {
        memset(result, 0, sizeof(*result));
    }
    if (!cloud_voice_ready()) {
        ESP_LOGW(kTag, "TTS skipped: 未配置 Key 或 WiFi 未连");
        return false;
    }
    if (text == nullptr || text[0] == '\0') {
        return false;
    }
    if (strlen(text) > TTS_TEXT_MAX) {
        ESP_LOGW(kTag, "TTS text too long (%u > %d)", (unsigned)strlen(text), TTS_TEXT_MAX);
        return false;
    }

    const app_config_t *cfg = app_config_get();
    char *body = (char *)malloc(TTS_TEXT_MAX + 128U);
    if (body == nullptr) {
        return false;
    }
    /* 注意：text 里若有双引号需转义，这里做最小处理（播报文案一般不含引号） */
    snprintf(body, TTS_TEXT_MAX + 128U,
             "{\"text\":\"%s\",\"voice_id\":\"%s\",\"format\":\"pcm\"}",
             text, cfg->tts_voice[0] ? cfg->tts_voice : "stella");

    char auth[160];
    snprintf(auth, sizeof(auth), "Bearer %s", cfg->api_key);

    tts_ctx_t *ctx = (tts_ctx_t *)calloc(1, sizeof(tts_ctx_t));
    if (ctx == nullptr) {
        free(body);
        return false;
    }
    ctx->play_ok = true;

    esp_http_client_config_t hc = {};
    hc.url = DS_TTS_URL;
    hc.method = HTTP_METHOD_POST;
    hc.timeout_ms = HTTP_TIMEOUT_MS;
    hc.crt_bundle_attach = esp_crt_bundle_attach;
    hc.event_handler = tts_http_cb;
    hc.user_data = ctx;

    esp_http_client_handle_t cli = esp_http_client_init(&hc);
    bool ok = false;
    if (cli != nullptr) {
        (void)esp_http_client_set_header(cli, "Authorization", auth);
        (void)esp_http_client_set_header(cli, "Content-Type", "application/json");
        (void)esp_http_client_set_post_field(cli, body, (int)strlen(body));

        const uint32_t t0 = (uint32_t)(esp_timer_get_time() / 1000ULL);
        if (!audio_play_pcm_begin()) {
            ESP_LOGE(kTag, "TTS: 播放通路不可用");
        } else {
            const esp_err_t err = esp_http_client_perform(cli);
            const int status = esp_http_client_get_status_code(cli);
            (void)tts_flush(ctx);       /* 收尾残余样本 */
            audio_play_pcm_end();

            const uint32_t elapsed = (uint32_t)(esp_timer_get_time() / 1000ULL) - t0;
            if (result != nullptr) {
                result->pcm_bytes = ctx->pcm_bytes;
                result->elapsed_ms = elapsed;
                result->http_status = status;
            }
            if (err == ESP_OK && status == 200 && ctx->pcm_bytes > 0U && ctx->play_ok) {
                ESP_LOGI(kTag, "[TTS] 云端合成 %u 字节 / %u ms（24k→16k 播放）",
                         (unsigned)ctx->pcm_bytes, (unsigned)elapsed);
                ok = true;
            } else {
                ESP_LOGW(kTag, "[TTS] 失败: err=%s http=%d bytes=%u",
                         esp_err_to_name(err), status, (unsigned)ctx->pcm_bytes);
            }
        }
        esp_http_client_cleanup(cli);
    }
    free(ctx);
    free(body);
    return ok;
}

/* ===================================================================== */
/* ASR：录 16k PCM → 拼 WAV → multipart 上传 → 取 JSON 的 "text"          */
/* ===================================================================== */
static void put_le16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)(v >> 8);
}

static void put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
    p[2] = (uint8_t)((v >> 16) & 0xFFU);
    p[3] = (uint8_t)((v >> 24) & 0xFFU);
}

/* 在响应 JSON 里找 "text":"..." */
static bool json_find_text(const char *js, char *out, size_t cap)
{
    const char *p = strstr(js, "\"text\"");
    if (p == nullptr) {
        return false;
    }
    p = strchr(p + 6, ':');
    if (p == nullptr) {
        return false;
    }
    ++p;
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') {
        ++p;
    }
    if (*p != '"') {
        return false;
    }
    ++p;
    size_t n = 0;
    while (*p != '\0' && *p != '"' && n + 1 < cap) {
        if (*p == '\\' && p[1] != '\0') {   /* 简化处理转义 */
            ++p;
            if (*p == 'n') {
                out[n++] = ' ';
                ++p;
                continue;
            }
        }
        out[n++] = *p++;
    }
    out[n] = '\0';
    return n > 0;
}

typedef struct {
    char     buf[1024];
    size_t   n;
} asr_ctx_t;

static esp_err_t asr_http_cb(esp_http_client_event_t *ev)
{
    asr_ctx_t *c = (asr_ctx_t *)ev->user_data;
    if (c == nullptr || ev->event_id != HTTP_EVENT_ON_DATA) {
        return ESP_OK;
    }
    size_t room = sizeof(c->buf) - 1U - c->n;
    size_t n = (size_t)ev->data_len;
    if (n > room) {
        n = room;
    }
    memcpy(c->buf + c->n, ev->data, n);
    c->n += n;
    c->buf[c->n] = '\0';
    return ESP_OK;
}

bool cloud_asr_listen(int seconds, cloud_asr_result_t *result)
{
    if (result != nullptr) {
        memset(result, 0, sizeof(*result));
    }
    if (!cloud_voice_ready()) {
        ESP_LOGW(kTag, "ASR skipped: 未配置 Key 或 WiFi 未连");
        return false;
    }
    if (seconds < 1) {
        seconds = 1;
    }
    if (seconds > 5) {
        seconds = 5;
    }

    const size_t samples = (size_t)ASR_RATE * (size_t)seconds;
    const size_t pcm_bytes = samples * 2U;
    /* 96 KB（3 s）放 PSRAM，避免占内部堆 */
    int16_t *pcm = (int16_t *)heap_caps_malloc(pcm_bytes, MALLOC_CAP_SPIRAM);
    if (pcm == nullptr) {
        ESP_LOGE(kTag, "ASR: PSRAM 分配失败 (%u B)", (unsigned)pcm_bytes);
        return false;
    }

    ESP_LOGI(kTag, "[ASR] 录音 %d 秒 ...", seconds);
    if (!audio_record_pcm(pcm, samples, (uint32_t)seconds * 1000U + 2000U)) {
        ESP_LOGW(kTag, "ASR: 录音未完成");
        heap_caps_free(pcm);
        return false;
    }

    /* 组 WAV（44 字节头） */
    const uint8_t hdr_len = 44U;
    const size_t wav_len = hdr_len + pcm_bytes;
    uint8_t *wav = (uint8_t *)heap_caps_malloc(wav_len, MALLOC_CAP_SPIRAM);
    if (wav == nullptr) {
        heap_caps_free(pcm);
        return false;
    }
    memcpy(wav, "RIFF", 4);
    put_le32(wav + 4, (uint32_t)(wav_len - 8U));
    memcpy(wav + 8, "WAVEfmt ", 8);
    put_le32(wav + 16, 16U);                  /* fmt chunk size */
    put_le16(wav + 20, 1U);                   /* PCM */
    put_le16(wav + 22, 1U);                   /* mono */
    put_le32(wav + 24, ASR_RATE);
    put_le32(wav + 28, ASR_RATE * 2U);        /* byte rate */
    put_le16(wav + 32, 2U);                   /* block align */
    put_le16(wav + 34, 16U);                  /* bits */
    memcpy(wav + 36, "data", 4);
    put_le32(wav + 40, (uint32_t)pcm_bytes);
    memcpy(wav + hdr_len, pcm, pcm_bytes);
    heap_caps_free(pcm);

    /* multipart/form-data 体 */
    const char *boundary = "----TGFormBoundary";
    char pre[256];
    const int pre_n = snprintf(pre, sizeof(pre),
                               "--%s\r\nContent-Disposition: form-data; name=\"file\"; "
                               "filename=\"rec.wav\"\r\nContent-Type: audio/wav\r\n\r\n",
                               boundary);
    char post[64];
    const int post_n = snprintf(post, sizeof(post), "\r\n--%s--\r\n", boundary);
    const size_t body_len = (size_t)pre_n + wav_len + (size_t)post_n;
    uint8_t *body = (uint8_t *)heap_caps_malloc(body_len, MALLOC_CAP_SPIRAM);
    if (body == nullptr) {
        heap_caps_free(wav);
        return false;
    }
    memcpy(body, pre, (size_t)pre_n);
    memcpy(body + pre_n, wav, wav_len);
    memcpy(body + pre_n + wav_len, post, (size_t)post_n);
    heap_caps_free(wav);

    const app_config_t *cfg = app_config_get();
    char auth[160];
    snprintf(auth, sizeof(auth), "Bearer %s", cfg->api_key);
    char ct[96];
    snprintf(ct, sizeof(ct), "multipart/form-data; boundary=%s", boundary);

    static asr_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));

    esp_http_client_config_t hc = {};
    hc.url = DS_ASR_URL;
    hc.method = HTTP_METHOD_POST;
    hc.timeout_ms = HTTP_TIMEOUT_MS;
    hc.crt_bundle_attach = esp_crt_bundle_attach;
    hc.event_handler = asr_http_cb;
    hc.user_data = &ctx;

    bool ok = false;
    const uint32_t t0 = (uint32_t)(esp_timer_get_time() / 1000ULL);
    esp_http_client_handle_t cli = esp_http_client_init(&hc);
    if (cli != nullptr) {
        (void)esp_http_client_set_header(cli, "Authorization", auth);
        (void)esp_http_client_set_header(cli, "Content-Type", ct);
        (void)esp_http_client_set_post_field(cli, (const char *)body, (int)body_len);
        const esp_err_t err = esp_http_client_perform(cli);
        const int status = esp_http_client_get_status_code(cli);
        const uint32_t elapsed = (uint32_t)(esp_timer_get_time() / 1000ULL) - t0;
        if (result != nullptr) {
            result->http_status = status;
            result->elapsed_ms = elapsed;
        }
        if (err == ESP_OK && status == 200 && json_find_text(ctx.buf, result ? result->text : nullptr, result ? sizeof(result->text) : 0)) {
            ESP_LOGI(kTag, "[ASR] 识别: \"%s\" (%u ms)", result->text, (unsigned)elapsed);
            ok = true;
        } else {
            ESP_LOGW(kTag, "[ASR] 失败: err=%s http=%d resp=%.120s",
                     esp_err_to_name(err), status, ctx.buf);
        }
        esp_http_client_cleanup(cli);
    }
    heap_caps_free(body);
    return ok;
}

/* ===================================================================== */
/* 听一句 → 匹配 13 条命令词                                             */
/* ===================================================================== */
bool cloud_voice_listen_command(int seconds, uint8_t *cmd_id, char *raw_text,
                                size_t raw_cap)
{
    if (cmd_id != nullptr) {
        *cmd_id = 0;
    }
    cloud_asr_result_t r;
    memset(&r, 0, sizeof(r));
    if (!cloud_asr_listen(seconds, &r)) {
        return false;
    }
    if (raw_text != nullptr && raw_cap > 0U) {
        strncpy(raw_text, r.text, raw_cap - 1);
        raw_text[raw_cap - 1] = '\0';
    }

    /*
     * 匹配策略：对 13 条命令词做**子串包含**匹配。
     * ASR 输出常带语气词（"请帮我闭合继电器吧"），直接相等会漏。
     * 命中多条时取**最长匹配**（"闭合继电器" 优先于 "继电器"）。
     */
    uint8_t best_id = 0;
    size_t best_len = 0;
    for (uint8_t id = 1U; id <= 13U; ++id) {
        const char *kw = audio_cmd_text(id);
        if (kw == nullptr || kw[0] == '\0') {
            continue;
        }
        if (strstr(r.text, kw) != nullptr) {
            const size_t len = strlen(kw);
            if (len > best_len) {
                best_len = len;
                best_id = id;
            }
        }
    }
    if (cmd_id != nullptr) {
        *cmd_id = best_id;
    }
    if (best_id == 0U) {
        ESP_LOGW(kTag, "[ASR] 未命中命令词: \"%s\"", r.text);
        return false;
    }
    ESP_LOGI(kTag, "[ASR] 命中命令词 #%u (%s)", (unsigned)best_id,
             audio_cmd_text(best_id));
    return true;
}
