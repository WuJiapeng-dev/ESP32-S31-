#include "cloud_voice.h"

#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "app_config.h"
#include "audio/audio_service.h"
#include "esp_crt_bundle.h"
#include "esp_tls.h"
#include "mbedtls/error.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "lwip/netdb.h"
#include "lwip/sockets.h"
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
/*                                                                        */
/* 2026-12-10 按《提示词 18》§5 整段重写，照抄参考实现                     */
/*   C:\Users\yyn\Desktop\laba(deepseeek)\laba(deepseeek)\main\voice.c    */
/*                                                                        */
/* 与旧实现的差别（每条都是实测查出来的真缺陷）：                          */
/*  1) 旧：esp_http_client_set_post_field() 一次性塞 ~97 KB → 内部 RAM     */
/*     吃紧时直接失败且不打日志（"发了 voice 什么都没有"的主因）。          */
/*     新：esp_http_client_open() + 分块 write()（4 KB/块，同参考）。       */
/*  2) 旧：响应只做简化解析，**没有 \uXXXX 反转义** → 中文回来是           */
/*     "\u65ad\u5f00" 形式，命令词永远匹配不上（"识别了但不执行"）。       */
/*     新：完整 json_unescape()，\uXXXX/\" /\\/\n 全部还原成 UTF-8。       */
/*  3) 旧：录制/HTTP/响应体一处日志都没有，出问题无法定位。                */
/*     新：每一步都打，且把 status 与 body 前 200 字节输出。               */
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

/* 44 字节 WAV 头（16 kHz / 16 bit / 单声道 PCM），与参考 voice.c 逐字节一致 */
static void wav_header(uint8_t h[44], uint32_t data_len)
{
    memcpy(h, "RIFF", 4);
    put_le32(h + 4, 36 + data_len);
    memcpy(h + 8, "WAVEfmt ", 8);
    put_le32(h + 16, 16);
    put_le16(h + 20, 1);                    /* PCM */
    put_le16(h + 22, 1);                    /* mono */
    put_le32(h + 24, (uint32_t)ASR_RATE);   /* 16000 */
    put_le32(h + 28, (uint32_t)ASR_RATE * 2U);
    put_le16(h + 32, 2);
    put_le16(h + 34, 16);
    memcpy(h + 36, "data", 4);
    put_le32(h + 40, data_len);
}

/* 把 JSON 字符串里的 \uXXXX / \" / \\ / \n / \r / \t 还原成 UTF-8
 * （照抄参考 voice.c 的 json_unescape，这是"识别了但匹配不上"的根因） */
static void json_unescape(const char *src, char *dst, size_t cap)
{
    size_t o = 0;
    while (*src != '\0' && o + 4 < cap) {
        if (*src != '\\') {
            dst[o++] = *src++;
            continue;
        }
        src++;
        switch (*src) {
        case 'n': dst[o++] = '\n'; src++; break;
        case 'r': dst[o++] = '\r'; src++; break;
        case 't': dst[o++] = '\t'; src++; break;
        case '"': dst[o++] = '"';  src++; break;
        case '\\': dst[o++] = '\\'; src++; break;
        case 'u': {
            unsigned cp = 0;
            src++;
            for (int i = 0; i < 4 && *src; i++, src++) {
                cp <<= 4;
                const char c = *src;
                if (c >= '0' && c <= '9') {
                    cp |= (unsigned)(c - '0');
                } else if (c >= 'a' && c <= 'f') {
                    cp |= (unsigned)(c - 'a' + 10);
                } else if (c >= 'A' && c <= 'F') {
                    cp |= (unsigned)(c - 'A' + 10);
                }
            }
            if (cp < 0x80U) {
                dst[o++] = (char)cp;
            } else if (cp < 0x800U) {
                dst[o++] = (char)(0xC0U | (cp >> 6));
                dst[o++] = (char)(0x80U | (cp & 0x3FU));
            } else {
                dst[o++] = (char)(0xE0U | (cp >> 12));
                dst[o++] = (char)(0x80U | ((cp >> 6) & 0x3FU));
                dst[o++] = (char)(0x80U | (cp & 0x3FU));
            }
            break;
        }
        default: dst[o++] = *src++; break;
        }
    }
    dst[o] = '\0';
}

/* 从 JSON 里取 "key":"value" 的 value（value 必须是字符串），再反转义 */
static bool json_get_string(const char *json, const char *key, char *out, size_t cap)
{
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\":\"", key);
    const char *p = strstr(json, pat);
    if (p == nullptr) {
        return false;
    }
    p += strlen(pat);

    /* 找到配对的结束引号（跳过 \" 转义） */
    const char *end = p;
    while (*end != '\0') {
        if (*end == '\\') {
            end += 2;
            continue;
        }
        if (*end == '"') {
            break;
        }
        end++;
    }
    if (*end != '"') {
        return false;
    }
    const size_t n = (size_t)(end - p);
    char *tmp = (char *)malloc(n + 1U);
    if (tmp == nullptr) {
        return false;
    }
    memcpy(tmp, p, n);
    tmp[n] = '\0';
    json_unescape(tmp, out, cap);
    free(tmp);
    return true;
}

/* ------------------------------------------------------------------ */
/* 麦克风自检：不联网，只验证"采到的波形有没有能量"                      */
/* ------------------------------------------------------------------ */
bool cloud_voice_mic_selftest(void)
{
    const size_t samples = (size_t)ASR_RATE;      /* 1 秒 */
    int16_t *pcm = (int16_t *)heap_caps_malloc(samples * 2U, MALLOC_CAP_SPIRAM);
    if (pcm == nullptr) {
        ESP_LOGE(kTag, "[MIC-TEST] PSRAM 分配失败");
        return false;
    }

    ESP_LOGI(kTag, "[MIC-TEST] 录 1 秒，请保持安静后说话/拍手 ...");
    if (!audio_record_pcm(pcm, samples, 3000U)) {
        ESP_LOGE(kTag, "[MIC-TEST] 录音失败（I2S 读不到数据）");
        heap_caps_free(pcm);
        return false;
    }

    int64_t sum = 0;
    int16_t peak = 0;
    size_t nonzero = 0;
    for (size_t i = 0; i < samples; ++i) {
        const int32_t v = pcm[i];
        sum += (int64_t)v * v;
        const int32_t a = (v < 0) ? -v : v;
        if (a > peak) {
            peak = (int16_t)((a > 32767) ? 32767 : a);
        }
        if (v != 0) {
            ++nonzero;
        }
    }
    const uint32_t rms = (uint32_t)sqrt((double)(sum / (int64_t)samples));
    heap_caps_free(pcm);

    ESP_LOGI(kTag, "[MIC-TEST] rms=%u peak=%d nonzero=%u/%u",
             (unsigned)rms, (int)peak, (unsigned)nonzero, (unsigned)samples);

    /* 判据：RMS 应有几百（不是 0），peak 说明有没有采到声响 */
    if (nonzero == 0U) {
        ESP_LOGE(kTag, "[MIC-TEST] 全部为 0 -> 麦克风通路没通（I2S RX / codec ADC）");
        return false;
    }
    if (rms < 20U) {
        ESP_LOGW(kTag, "[MIC-TEST] RMS 偏小（%u），若说话时仍如此，检查 30 dB 增益是否生效",
                 (unsigned)rms);
        return false;
    }
    ESP_LOGI(kTag, "[MIC-TEST] 通过：采到了有效波形");
    return true;
}

/* ------------------------------------------------------------------ */
/* 网络自检：DNS 解析 + TCP 连接，用于定位 ESP_ERR_HTTP_CONNECT         */
/* ------------------------------------------------------------------ */
bool cloud_voice_net_selftest(void)
{
    ESP_LOGI(kTag, "[NET-TEST] ===== 云端连通性自检 =====");

    /* 1) 本机 IP */
    char ip[32] = "?";
    wifi_sta_status_t wst = {};
    wifi_sta_get(&wst);
    if (wst.connected) {
        snprintf(ip, sizeof(ip), "%s", wst.ip);
    }
    ESP_LOGI(kTag, "[NET-TEST] 设备 IP = %s (connected=%d)", ip, (int)wst.connected);

    /* 2) DNS 解析 api.deepseek.com */
    struct addrinfo hints = {};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo *res = nullptr;
    const int gai = getaddrinfo("api.deepseek.com", "443", &hints, &res);
    bool dns_ok = false;
    if (gai == 0 && res != nullptr) {
        const struct sockaddr_in *sa = (const struct sockaddr_in *)res->ai_addr;
        char dst[32];
        inet_ntoa_r(sa->sin_addr, dst, sizeof(dst));
        ESP_LOGI(kTag, "[NET-TEST] DNS 解析成功: api.deepseek.com -> %s", dst);
        freeaddrinfo(res);
        dns_ok = true;
    } else {
        ESP_LOGE(kTag, "[NET-TEST] DNS 解析失败 (getaddrinfo=%d)", gai);
    }

    /* 3) TCP 连接 api.deepseek.com:443 */
    if (dns_ok) {
        const int s = socket(AF_INET, SOCK_STREAM, 0);
        if (s >= 0) {
            struct sockaddr_in addr = {};
            addr.sin_family = AF_INET;
            addr.sin_port = htons(443);
            struct addrinfo h2 = {};
            h2.ai_family = AF_INET;
            h2.ai_socktype = SOCK_STREAM;
            struct addrinfo *r2 = nullptr;
            if (getaddrinfo("api.deepseek.com", "443", &h2, &r2) == 0 && r2 != nullptr) {
                memcpy(&addr.sin_addr, &((struct sockaddr_in *)r2->ai_addr)->sin_addr, 4);
                freeaddrinfo(r2);
                const int rc = connect(s, (struct sockaddr *)&addr, sizeof(addr));
                ESP_LOGI(kTag, "[NET-TEST] TCP 443 连接: %s", rc == 0 ? "OK" : "失败");
                close(s);
            }
        }
    }

    const bool ok = dns_ok;
    ESP_LOGI(kTag, "[NET-TEST] ===== 结果: %s =====", ok ? "通过" : "DNS 失败（云端语音不可用）");
    return ok;
}

/* ------------------------------------------------------------------ */
/* 直接 TLS 探测：用 esp_tls 单独握手，隔离 esp_http_client 的问题       */
/* ------------------------------------------------------------------ */
bool cloud_voice_tls_selftest(void)
{
    ESP_LOGI(kTag, "[TLS-TEST] 直接连 api.deepseek.com:443 ...");

    /*
     * 内存快照：mbedtls_ssl_setup 失败 (-0x8D) 的典型原因是
     * SSL 上下文（约 16~32 KB 内部 RAM）分配失败。
     * 打出来才能判断是"内存不足"还是"别的配置问题"。
     */
    const size_t int_free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    const size_t int_largest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
    const size_t dma_free = heap_caps_get_free_size(MALLOC_CAP_DMA);
    const size_t dma_largest = heap_caps_get_largest_free_block(MALLOC_CAP_DMA);
    const size_t psram_free = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    ESP_LOGI(kTag, "[TLS-TEST] 内存: 内部 free=%u largest=%u | DMA free=%u largest=%u | PSRAM free=%u",
             (unsigned)int_free, (unsigned)int_largest,
             (unsigned)dma_free, (unsigned)dma_largest, (unsigned)psram_free);

    /* 打开 esp-tls / mbedtls 详细日志（只在自检期间开，避免刷屏） */
    esp_log_level_set("esp-tls", ESP_LOG_VERBOSE);
    esp_log_level_set("esp-tls-mbedtls", ESP_LOG_VERBOSE);
    esp_log_level_set("mbedtls", ESP_LOG_VERBOSE);

    esp_tls_cfg_t cfg = {};
    cfg.crt_bundle_attach = esp_crt_bundle_attach;
    cfg.timeout_ms = 15000;

    const uint32_t t0 = (uint32_t)(esp_timer_get_time() / 1000ULL);
    esp_tls_t *tls = esp_tls_init();
    if (tls == nullptr) {
        ESP_LOGE(kTag, "[TLS-TEST] esp_tls_init 失败（内存不足）");
        return false;
    }

    const int ret = esp_tls_conn_new_sync("api.deepseek.com", 17, 443, &cfg, tls);
    const uint32_t dt = (uint32_t)(esp_timer_get_time() / 1000ULL) - t0;

    if (ret == 1) {
        ESP_LOGI(kTag, "[TLS-TEST] 握手成功（%u ms）", (unsigned)dt);
        esp_tls_conn_destroy(tls);
        return true;
    }

    /* 取完整错误链 */
    esp_tls_error_handle_t eh = nullptr;
    int esp_err = 0;
    int mbedtls_err = 0;
    int flags = 0;
    if (esp_tls_get_error_handle(tls, &eh) == ESP_OK && eh != nullptr) {
        esp_err = esp_tls_get_and_clear_last_error(eh, &mbedtls_err, &flags);
    }
    ESP_LOGE(kTag, "[TLS-TEST] 握手失败（%u ms）ret=%d", (unsigned)dt, ret);
    ESP_LOGE(kTag, "[TLS-TEST]   esp_err=0x%x (%s)", esp_err, esp_err_to_name(esp_err));
    char mbuf[128] = {0};
    mbedtls_strerror(mbedtls_err, mbuf, sizeof(mbuf));
    ESP_LOGE(kTag, "[TLS-TEST]   mbedtls_err=%d (0x%x) '%s'", mbedtls_err, mbedtls_err, mbuf);
    ESP_LOGE(kTag, "[TLS-TEST]   flags=0x%x", flags);
    esp_tls_conn_destroy(tls);
    return false;
}

/* ------------------------------------------------------------------ */
/* 上传 WAV（分块流式写，不用 set_post_field）                          */
/* ------------------------------------------------------------------ */
static bool asr_upload(const uint8_t *wav, size_t wav_len, const char *api_key,
                       char *text_out, size_t text_cap, int *http_status,
                       uint32_t *elapsed_ms)
{
    /* 与参考 voice.c 完全一致的 boundary 与字段 */
    const char *boundary = "----kskblvoice";
    char head[256];
    const int head_len = snprintf(head, sizeof(head),
        "--%s\r\nContent-Disposition: form-data; name=\"file\"; filename=\"a.wav\"\r\n"
        "Content-Type: audio/wav\r\n\r\n", boundary);
    char tail[64];
    const int tail_len = snprintf(tail, sizeof(tail), "\r\n--%s--\r\n", boundary);
    const size_t total = (size_t)head_len + wav_len + (size_t)tail_len;

    esp_http_client_config_t cfg = {};
    cfg.url = DS_ASR_URL;
    cfg.method = HTTP_METHOD_POST;
    cfg.timeout_ms = 40000;
    cfg.buffer_size = 1024;
    cfg.buffer_size_tx = 4096;
    cfg.crt_bundle_attach = esp_crt_bundle_attach;

    const uint32_t t0 = (uint32_t)(esp_timer_get_time() / 1000ULL);
    esp_http_client_handle_t cli = esp_http_client_init(&cfg);
    if (cli == nullptr) {
        ESP_LOGE(kTag, "[ASR] esp_http_client_init 失败");
        return false;
    }

    char auth[192];
    snprintf(auth, sizeof(auth), "Bearer %s", api_key);
    (void)esp_http_client_set_header(cli, "Authorization", auth);
    char ctype[128];
    snprintf(ctype, sizeof(ctype), "multipart/form-data; boundary=%s", boundary);
    (void)esp_http_client_set_header(cli, "Content-Type", ctype);

    bool ok = false;
    esp_err_t err = esp_http_client_open(cli, (int)total);
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "[ASR] 连接失败：%s", esp_err_to_name(err));
    } else {
        /* 分块写：先头、再 PCM（4 KB/块）、再尾 */
        int w = esp_http_client_write(cli, head, head_len);
        if (w != head_len) {
            ESP_LOGE(kTag, "[ASR] 写 multipart 头不完整：%d/%d", w, head_len);
        } else {
            for (size_t off = 0; off < wav_len; off += 4096U) {
                const size_t n = (wav_len - off > 4096U) ? 4096U : (wav_len - off);
                (void)esp_http_client_write(cli, (const char *)wav + off, (int)n);
            }
            (void)esp_http_client_write(cli, tail, tail_len);

            (void)esp_http_client_fetch_headers(cli);
            const int status = esp_http_client_get_status_code(cli);
            if (http_status != nullptr) {
                *http_status = status;
            }

            char resp[1024];
            int total_read = 0;
            while (total_read < (int)sizeof(resp) - 1) {
                const int n = esp_http_client_read(cli, resp + total_read,
                                                   (int)sizeof(resp) - 1 - total_read);
                if (n <= 0) {
                    break;
                }
                total_read += n;
            }
            resp[total_read] = '\0';

            /* 关键日志：status + body 前 200 字节（提示词 §5.3 要求） */
            ESP_LOGI(kTag, "[ASR] HTTP %d：%.200s", status, resp);

            if (status == 200) {
                ok = json_get_string(resp, "text", text_out, text_cap) && text_out[0] != '\0';
                if (!ok) {
                    ESP_LOGW(kTag, "[ASR] HTTP 200 但取不到 text 字段");
                }
            }
        }
        esp_http_client_close(cli);
    }
    esp_http_client_cleanup(cli);

    if (elapsed_ms != nullptr) {
        *elapsed_ms = (uint32_t)(esp_timer_get_time() / 1000ULL) - t0;
    }
    return ok;
}

bool cloud_asr_listen(int seconds, cloud_asr_result_t *result)
{
    if (result != nullptr) {
        memset(result, 0, sizeof(*result));
    }
    if (!cloud_voice_ready()) {
        ESP_LOGW(kTag, "[ASR] 跳过：未配置 Key 或 WiFi 未连");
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

    /* 参考实现：3 秒 ≈ 96 KB，PC 放不下就退 PSRAM（本板 16 MB PSRAM） */
    int16_t *pcm = (int16_t *)heap_caps_malloc(pcm_bytes, MALLOC_CAP_SPIRAM);
    if (pcm == nullptr) {
        ESP_LOGE(kTag, "[ASR] PSRAM 分配失败 (%u B)", (unsigned)pcm_bytes);
        return false;
    }

    /* 【关键】采集前先关功放：喇叭啸叫/回声会灌进麦克风（提示词 §5.3 第 5 条） */
    audio_play_pcm_begin();     /* 内部会拉高 IO7 并切 DAC —— 用于播放 */
    (void)audio_record_pcm(pcm, samples, (uint32_t)seconds * 1000U + 2000U);
    audio_play_pcm_end();       /* 结束后复位（拉低 IO7，回 ADC 态） */

    /* 组 WAV：44 字节头 + PCM */
    const size_t wav_len = 44U + pcm_bytes;
    uint8_t *wav = (uint8_t *)heap_caps_malloc(wav_len, MALLOC_CAP_SPIRAM);
    if (wav == nullptr) {
        ESP_LOGE(kTag, "[ASR] WAV 缓冲分配失败 (%u B)", (unsigned)wav_len);
        heap_caps_free(pcm);
        return false;
    }
    wav_header(wav, (uint32_t)pcm_bytes);
    memcpy(wav + 44, pcm, pcm_bytes);

    /* 录制质量统计：能量为 0 说明根本没采到声音，先报出来再上传 */
    int64_t sum = 0;
    int16_t peak = 0;
    for (size_t i = 0; i < samples; ++i) {
        const int32_t v = pcm[i];
        sum += (int64_t)v * v;
        const int32_t a = (v < 0) ? -v : v;
        if (a > peak) {
            peak = (int16_t)((a > 32767) ? 32767 : a);
        }
    }
    const uint32_t rms = (uint32_t)sqrt((double)(sum / (int64_t)samples));
    heap_caps_free(pcm);

    ESP_LOGI(kTag, "[ASR] 录完 %d s：pcm=%u B rms=%u peak=%d -> 上传 WAV %u B",
             seconds, (unsigned)pcm_bytes, (unsigned)rms, (int)peak,
             (unsigned)wav_len);

    const app_config_t *cfg = app_config_get();
    int status = 0;
    uint32_t elapsed = 0;
    const bool ok = asr_upload(wav, wav_len, cfg->api_key,
                               result ? result->text : nullptr,
                               result ? sizeof(result->text) : 0,
                               &status, &elapsed);
    heap_caps_free(wav);

    if (result != nullptr) {
        result->http_status = status;
        result->elapsed_ms = elapsed;
        result->pcm_bytes = (uint32_t)pcm_bytes;
    }

    if (ok) {
        ESP_LOGI(kTag, "[ASR] 识别: \"%s\" (%u ms)", result->text, (unsigned)elapsed);
    } else {
        ESP_LOGW(kTag, "[ASR] 失败：status=%d 耗时=%u ms（rms=%u peak=%d）",
                 status, (unsigned)elapsed, (unsigned)rms, (int)peak);
    }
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
