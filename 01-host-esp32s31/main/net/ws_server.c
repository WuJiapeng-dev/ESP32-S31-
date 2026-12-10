#include "ws_server.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_config.h"
#include "disp/thermal_preview.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "net/wifi_sta.h"
#include "palette_table_esp.h"

static const char *kTag = "WS";

/* ------------------------------------------------------------------ */
/* 链路帧打包（与 00-shared/include/link_proto.h 完全一致）             */
/*    A5 5A | type | len_lo len_hi | payload | crc_hi crc_lo            */
/* ------------------------------------------------------------------ */
#define LK_MAGIC0 0xA5U
#define LK_MAGIC1 0x5AU
#define LK_TYPE_THERMAL 0x01U
#define LK_TYPE_STATUS  0x02U
#define LK_HDR 5U
#define LK_CRC 2U

static uint16_t lk_crc16(const uint8_t *p, size_t n)
{
    uint16_t c = 0xFFFFU;
    for (size_t i = 0; i < n; ++i) {
        c ^= (uint16_t)((uint16_t)p[i] << 8);
        for (int b = 0; b < 8; ++b) {
            c = (c & 0x8000U) ? (uint16_t)((uint16_t)(c << 1) ^ 0x1021U)
                              : (uint16_t)(c << 1);
        }
    }
    return c;
}

static size_t lk_pack(uint8_t *out, size_t cap, uint8_t type,
                      const uint8_t *payload, uint16_t len)
{
    const size_t total = LK_HDR + len + LK_CRC;
    if (out == NULL || cap < total) {
        return 0;
    }
    out[0] = LK_MAGIC0;
    out[1] = LK_MAGIC1;
    out[2] = type;
    out[3] = (uint8_t)(len & 0xFFU);
    out[4] = (uint8_t)(len >> 8);
    if (len > 0U && payload != NULL) {
        memcpy(&out[LK_HDR], payload, len);
    }
    const uint16_t crc = lk_crc16(&out[2], (size_t)(1U + 2U + len));
    out[LK_HDR + len] = (uint8_t)(crc >> 8);
    out[LK_HDR + len + 1] = (uint8_t)(crc & 0xFFU);
    return total;
}

/* ------------------------------------------------------------------ */
/* 缓冲                                                                */
/* ------------------------------------------------------------------ */
#define THERMAL_OUT_W 80
#define THERMAL_OUT_H 60
#define THERMAL_OUT_BYTES (THERMAL_OUT_W * THERMAL_OUT_H * 2)   /* 9600 */

static httpd_handle_t s_server = NULL;
static volatile int s_clients = 0;

/* 索引图快照（160×120）与输出帧（80×60 RGB565）：都放 PSRAM */
static uint8_t *s_idx = NULL;
static uint8_t *s_tx = NULL;

/* 命令投递回调（由 main.cpp 注入，避免 net 层依赖 app 层） */
typedef bool (*ws_cmd_fn_t)(uint8_t cmd, int16_t arg);
static ws_cmd_fn_t s_cmd_fn = NULL;

/* 阈值/锁定改动的回调（由 main.cpp 注入） */
typedef void (*ws_cfg_fn_t)(void);
static ws_cfg_fn_t s_cfg_changed_fn = NULL;

/* 语音触发回调（由 main.cpp 注入）：网站发 cmd=voice 时执行"听一句识别" */
typedef bool (*ws_voice_fn_t)(void);
static ws_voice_fn_t s_voice_fn = NULL;

/* 显示源切换回调（由 main.cpp 注入）：true=切摄像头 false=切热像 */
typedef bool (*ws_view_fn_t)(bool camera);
static ws_view_fn_t s_view_fn = NULL;

/* 麦克风自检回调（由 main.cpp 注入）：不联网，只验证麦克风通路 */
typedef bool (*ws_mic_fn_t)(void);
static ws_mic_fn_t s_mic_fn = NULL;

/* 网络自检回调（由 main.cpp 注入） */
typedef bool (*ws_net_fn_t)(void);
static ws_net_fn_t s_net_fn = NULL;

/* TLS 握手探测回调（由 main.cpp 注入） */
typedef bool (*ws_tls_fn_t)(void);
static ws_tls_fn_t s_tls_fn = NULL;

void ws_server_set_cmd_handler(ws_cmd_fn_t fn) { s_cmd_fn = fn; }
void ws_server_on_config_changed(ws_cfg_fn_t fn) { s_cfg_changed_fn = fn; }
void ws_server_set_voice_handler(ws_voice_fn_t fn) { s_voice_fn = fn; }
void ws_server_set_view_handler(ws_view_fn_t fn) { s_view_fn = fn; }
void ws_server_set_mic_handler(ws_mic_fn_t fn) { s_mic_fn = fn; }
void ws_server_set_net_handler(ws_net_fn_t fn) { s_net_fn = fn; }
void ws_server_set_tls_handler(ws_tls_fn_t fn) { s_tls_fn = fn; }

/* ------------------------------------------------------------------ */
/* 极简 JSON 取值（不做完整解析，只找 key 后的值）                       */
/* ------------------------------------------------------------------ */
static bool json_str(const char *js, const char *key, char *out, size_t cap)
{
    char pat[40];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(js, pat);
    if (p == NULL) {
        return false;
    }
    p = strchr(p + strlen(pat), ':');
    if (p == NULL) {
        return false;
    }
    ++p;
    while (*p == ' ' || *p == '\t') {
        ++p;
    }
    if (*p != '"') {
        return false;
    }
    ++p;
    size_t n = 0;
    while (*p != '\0' && *p != '"' && n + 1 < cap) {
        out[n++] = *p++;
    }
    out[n] = '\0';
    return n > 0;
}

static bool json_num(const char *js, const char *key, double *out)
{
    char pat[40];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(js, pat);
    if (p == NULL) {
        return false;
    }
    p = strchr(p + strlen(pat), ':');
    if (p == NULL) {
        return false;
    }
    *out = strtod(p + 1, NULL);
    return true;
}

/* ------------------------------------------------------------------ */
/* 下行推送                                                            */
/* ------------------------------------------------------------------ */
/** 把 160×120 索引图 2×2 降采样成 80×60 RGB565（查 256 色调色板） */
static bool __attribute__((unused)) build_thermal_payload(void)
{
    if (s_idx == NULL || s_tx == NULL) {
        return false;
    }
    if (!thermal_copy_index(s_idx, 160U * 120U)) {
        return false;
    }
    uint8_t *p = &s_tx[LK_HDR];
    for (int y = 0; y < THERMAL_OUT_H; ++y) {
        const uint8_t *r0 = &s_idx[(size_t)(y * 2) * 160U];
        for (int x = 0; x < THERMAL_OUT_W; ++x) {
            /* 2×2 取左上角即可：索引图是伪彩，降采样不需要平均 */
            const uint16_t c = s_palette_esp[r0[x * 2]];
            *p++ = (uint8_t)(c & 0xFFU);   /* 像素小端 */
            *p++ = (uint8_t)(c >> 8);
        }
    }
    return true;
}

/*
 * 上面的 async 用法需要逐个 fd 发；用 httpd_get_client_list 遍历更稳。
 * 这里统一用遍历发送，避免依赖 session fd 的取法。
 */
/*
 * 发送锁（2026-12-10 新增，修实机 bug）
 *
 * 【实机故障】网页发 {"cmd":"stats"} 后收不到文本响应，只收到二进制帧，
 *   随后 socket 被打坏：
 *     W httpd_ws: httpd_ws_get_frame_type: Failed to read header byte
 *                 (socket FD invalid), closing socket now
 *
 * 【根因】三个任务会同时往同一个 fd 写：
 *   · push_task  每秒推 0x02 状态帧（httpd_ws_send_frame_async）
 *   · handle_text 回 {"ok":...} / {"stats":...}（同一个 async API）
 *   · 两者交错 → HTTPD 内部 socket 状态被破坏 → FD invalid → 断开
 *
 * 【修复】所有发送统一走 ws_send_locked()，用互斥锁串行化。
 */
static SemaphoreHandle_t s_tx_mux = NULL;

static void ws_send_locked(int fd, const uint8_t *data, size_t len, httpd_ws_type_t type)
{
    if (s_server == NULL || data == NULL || len == 0U) {
        return;
    }
    if (s_tx_mux != NULL) {
        if (xSemaphoreTake(s_tx_mux, pdMS_TO_TICKS(200)) != pdTRUE) {
            return;   /* 拿不到锁就丢弃本帧，绝不阻塞调用方 */
        }
    }
    httpd_ws_frame_t f;
    memset(&f, 0, sizeof(f));
    f.type = type;
    f.payload = (uint8_t *)data;
    f.len = len;
    (void)httpd_ws_send_frame_async(s_server, fd, &f);
    if (s_tx_mux != NULL) {
        xSemaphoreGive(s_tx_mux);
    }
}

static void ws_broadcast(const uint8_t *data, size_t len, httpd_ws_type_t type)
{
    if (s_server == NULL) {
        return;
    }
    size_t fds = 8;
    int client_fds[8] = {0};
    if (httpd_get_client_list(s_server, &fds, client_fds) != ESP_OK) {
        return;
    }
    for (size_t i = 0; i < fds; ++i) {
        if (httpd_ws_get_fd_info(s_server, client_fds[i]) == HTTPD_WS_CLIENT_WEBSOCKET) {
            ws_send_locked(client_fds[i], data, len, type);
        }
    }
}

static void __attribute__((unused)) push_status(void)
{
    if (s_clients <= 0) {
        return;
    }
    thermal_hotspot_t spot;
    thermal_get_hotspot(&spot);

    uint8_t pl[8];
    const app_config_t *cfg = app_config_get();
    /* state：用锁定状态粗略映射（0=正常 7=锁定），与网站状态条对齐 */
    pl[0] = cfg->locked ? 7U : 0U;
    const float t = (float)spot.t_max_mc / 100.0f;
    memcpy(&pl[1], &t, 4);       /* f32 小端 */
    pl[5] = 0;                    /* station */
    pl[6] = 0;                    /* relay */
    pl[7] = 0;                    /* motor */

    uint8_t buf[32];
    const size_t n = lk_pack(buf, sizeof(buf), LK_TYPE_STATUS, pl, sizeof(pl));
    if (n > 0U) {
        ws_broadcast(buf, n, HTTPD_WS_TYPE_BINARY);
    }
}

/* ------------------------------------------------------------------ */
/* 上行命令                                                            */
/* ------------------------------------------------------------------ */
static void send_text(const char *s)
{
    ws_broadcast((const uint8_t *)s, strlen(s), HTTPD_WS_TYPE_TEXT);
}

static void handle_text(const char *js)
{
    char cmd[24] = {0};
    if (!json_str(js, "cmd", cmd, sizeof(cmd))) {
        return;   /* 只有 {"auth":..} 的连接帧，忽略 */
    }

    if (strcmp(cmd, "view") == 0) {
        /* 切换屏幕显示源：{"cmd":"view","src":"camera"} 或 "thermal" */
        char src[16] = {0};
        (void)json_str(js, "src", src, sizeof(src));
        const bool want_cam = (src[0] == 'c' || src[0] == 'C');
        ws_view_fn_t fn = s_view_fn;
        if (fn != NULL && fn(want_cam)) {
            send_text(want_cam
                          ? "{\"ok\":true,\"msg\":\"display -> camera\"}"
                          : "{\"ok\":true,\"msg\":\"display -> thermal\"}");
        } else {
            send_text("{\"ok\":false,\"msg\":\"camera not available\"}");
        }
        return;
    }

    if (strcmp(cmd, "mic") == 0) {
        /*
         * 麦克风自检（提示词 18 §5.3 第 1 条定点验证）：
         * 不联网、不调 ASR，只录 1 秒并把 rms/peak 打到串口。
         * 用来把"麦克风采不到声音"和"ASR 服务失败"两类问题分开。
         */
        if (s_mic_fn != NULL && s_mic_fn()) {
            send_text("{\"ok\":true,\"msg\":\"mic selftest passed (see serial log)\"}");
        } else {
            send_text("{\"ok\":false,\"msg\":\"mic selftest failed (see serial log)\"}");
        }
        return;
    }

    if (strcmp(cmd, "heap") == 0) {
        send_text("{\"ok\":true,\"msg\":\"heap snapshot printed to serial\"}");
        ESP_LOGI(kTag, "[HEAP] internal free=%u largest=%u | dma free=%u largest=%u | psram free=%u",
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_DMA),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
        return;
    }

    if (strcmp(cmd, "tls") == 0) {
        /* 直接 TLS 握手探测：隔离 esp_http_client 的问题 */
        if (s_tls_fn != NULL && s_tls_fn()) {
            send_text("{\"ok\":true,\"msg\":\"TLS handshake ok\"}");
        } else {
            send_text("{\"ok\":false,\"msg\":\"TLS handshake failed (see serial)\"}");
        }
        return;
    }

    if (strcmp(cmd, "net") == 0) {
        /* 云端连通性自检：DNS 解析 + TCP 443（定位 ESP_ERR_HTTP_CONNECT） */
        if (s_net_fn != NULL && s_net_fn()) {
            send_text("{\"ok\":true,\"msg\":\"DNS+TCP ok\"}");
        } else {
            send_text("{\"ok\":false,\"msg\":\"DNS failed (cloud voice unavailable)\"}");
        }
        return;
    }

    if (strcmp(cmd, "voice") == 0) {
        /* 触发一次"听一句 → 云端 ASR → 命令词"；由 main.cpp 注入的回调执行 */
        if (s_voice_fn != NULL && s_voice_fn()) {
            send_text("{\"ok\":true,\"msg\":\"listening 3s...\"}");
        } else {
            send_text("{\"ok\":false,\"msg\":\"cloud voice not ready (need api key + wifi)\"}");
        }
        return;
    }

    if (strcmp(cmd, "apikey") == 0) {
        char key[129] = {0};
        char voice[17] = {0};
        if (json_str(js, "key", key, sizeof(key))) {
            (void)json_str(js, "voice", voice, sizeof(voice));
            if (app_config_set_voice(key, voice[0] ? voice : NULL)) {
                send_text("{\"ok\":true,\"msg\":\"api key saved, reboot to apply\"}");
            } else {
                send_text("{\"ok\":false,\"msg\":\"save failed\"}");
            }
        } else {
            send_text("{\"ok\":false,\"msg\":\"missing key\"}");
        }
        return;
    }

    if (strcmp(cmd, "unlock") == 0) {
        /*
         * 解除报警锁定（§3.5：锁定须显式复位才能清除）。
         * 这是 NVS lock 生效后必须提供的出口——否则一旦触发 CUT，
         * 重启仍锁定，设备会永久停在 CUTOFF（实测踩到过）。
         */
        if (app_config_set_locked(0)) {
            if (s_cfg_changed_fn) {
                s_cfg_changed_fn();
            }
            send_text("{\"ok\":true,\"msg\":\"lock cleared, reboot or reset to resume\"}");
        } else {
            send_text("{\"ok\":false,\"msg\":\"clear failed\"}");
        }
        return;
    }

    if (strcmp(cmd, "stats") == 0) {        thermal_hotspot_t spot;
        thermal_get_hotspot(&spot);
        wifi_sta_status_t w;
        wifi_sta_get(&w);
        char buf[256];
        snprintf(buf, sizeof(buf),
                 "{\"stats\":{\"t_max\":%.2f,\"t_min\":%.2f,\"frames\":%u,"
                 "\"fps\":%.1f,\"ffc\":%d,\"ip\":\"%s\",\"rssi\":%d}}",
                 (double)spot.t_max_mc / 100.0, (double)spot.t_min_mc / 100.0,
                 (unsigned)spot.frames, (double)spot.fps_x10 / 10.0,
                 spot.ffc_done ? 1 : 0, w.ip, (int)w.rssi);
        send_text(buf);
        return;
    }

    if (strcmp(cmd, "wifi") == 0) {
        char ssid[33] = {0}, pass[65] = {0};
        if (json_str(js, "ssid", ssid, sizeof(ssid))) {
            (void)json_str(js, "pass", pass, sizeof(pass));
            if (app_config_set_wifi(ssid, pass)) {
                send_text("{\"ok\":true,\"msg\":\"wifi saved, reconnecting\"}");
                ESP_LOGI(kTag, "wifi config updated via WS, restarting WiFi");
                /* 重启 WiFi 生效：这里简单粗暴用 ESP 重启，避免动态切配置的状态残留 */
                vTaskDelay(pdMS_TO_TICKS(300));
                esp_restart();
            } else {
                send_text("{\"ok\":false,\"msg\":\"wifi save failed\"}");
            }
        } else {
            send_text("{\"ok\":false,\"msg\":\"missing ssid\"}");
        }
        return;
    }

    if (strcmp(cmd, "thr") == 0) {
        double warn = 0, cut = 0;
        if (json_num(js, "warn", &warn) && json_num(js, "cut", &cut)) {
            if (app_config_set_thresholds((int32_t)(warn * 10.0), (int32_t)(cut * 10.0))) {
                if (s_cfg_changed_fn) {
                    s_cfg_changed_fn();
                }
                send_text("{\"ok\":true,\"msg\":\"thresholds saved\"}");
            } else {
                send_text("{\"ok\":false,\"msg\":\"need 0<warn<cut\"}");
            }
        } else {
            send_text("{\"ok\":false,\"msg\":\"missing warn/cut\"}");
        }
        return;
    }

    /* 其余都是链路命令：映射到 link_proto.h 的 LINK_CMD_* */
    double arg = 0;
    (void)json_num(js, "arg", &arg);
    uint8_t code = 0xFFU;
    if (strcmp(cmd, "relay") == 0) {
        code = 10U;                 /* LINK_CMD_KEY_SHORT = 继电器切换请求 */
    } else if (strcmp(cmd, "motor") == 0) {
        code = 8U;                  /* LINK_CMD_STOP 前先停，语义由主程序决定 */
    } else if (strcmp(cmd, "move") == 0) {
        code = 1U;                  /* LINK_CMD_MOVE */
    } else if (strcmp(cmd, "dock") == 0) {
        code = 2U;                  /* LINK_CMD_DOCK */
    } else if (strcmp(cmd, "stop") == 0) {
        code = 8U;                  /* LINK_CMD_STOP */
    }

    if (code == 0xFFU) {
        send_text("{\"ok\":false,\"msg\":\"unknown cmd\"}");
        return;
    }
    if (s_cmd_fn == NULL || !s_cmd_fn(code, (int16_t)arg)) {
        send_text("{\"ok\":false,\"msg\":\"cmd rejected\"}");
        return;
    }
    char buf[96];
    snprintf(buf, sizeof(buf), "{\"ok\":true,\"msg\":\"cmd %s accepted\"}", cmd);
    send_text(buf);
}

/* ------------------------------------------------------------------ */
/* HTTP / WS 处理                                                      */
/* ------------------------------------------------------------------ */
static esp_err_t ws_handler(httpd_req_t *req)
{
    if (req->method == HTTP_GET) {
        ESP_LOGI(kTag, "client handshake done (fd=%d)", httpd_req_to_sockfd(req));
        ++s_clients;
        return ESP_OK;
    }

    httpd_ws_frame_t f;
    memset(&f, 0, sizeof(f));
    f.type = HTTPD_WS_TYPE_TEXT;

    esp_err_t err = httpd_ws_recv_frame(req, &f, 0);
    if (err != ESP_OK) {
        return err;
    }
    if (f.len == 0 || f.len > 512) {
        return ESP_OK;
    }
    uint8_t *buf = calloc(1, f.len + 1);
    if (buf == NULL) {
        return ESP_ERR_NO_MEM;
    }
    f.payload = buf;
    err = httpd_ws_recv_frame(req, &f, f.len);
    if (err == ESP_OK && f.type == HTTPD_WS_TYPE_TEXT) {
        buf[f.len] = '\0';
        handle_text((const char *)buf);
    } else if (err == ESP_OK && f.type == HTTPD_WS_TYPE_CLOSE) {
        if (s_clients > 0) {
            --s_clients;
        }
    }
    free(buf);
    return ESP_OK;
}

static const char kIndexHtml[] =
    "<!doctype html><meta charset=utf-8>"
    "<meta name=viewport content='width=device-width,initial-scale=1'>"
    "<title>Thermal Guard</title>"
    "<style>body{font-family:sans-serif;background:#111;color:#eee;margin:16px}"
    "h2{color:#4fc3f7}code{background:#222;padding:2px 6px;border-radius:4px}"
    "a{color:#4fc3f7}</style>"
    "<h2>Thermal Guard 设备在线</h2>"
    "<p>WebSocket 通道：<code>ws://<span id=ip></span>/ws</code></p>"
    "<p>用检验网站（03-web-verify）把地址填成上面这个即可看热像、下发命令。</p>"
    "<p>本页由 ESP32 直接提供，不依赖电脑。</p>"
    "<script>document.getElementById('ip').textContent=location.hostname;</script>";

static esp_err_t index_handler(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    return httpd_resp_send(req, kIndexHtml, HTTPD_RESP_USE_STRLEN);
}

/* ------------------------------------------------------------------ */
/* 推送任务                                                            */
/* ------------------------------------------------------------------ */
static void push_task(void *)
{
    uint32_t __attribute__((unused)) last_status = 0;
    const uint32_t now0 = (uint32_t)(esp_timer_get_time() / 1000ULL);
    (void)now0;
    for (;;) {
        if (s_clients > 0) {
            /*
             * 【2026-12-10 实机修复结果】彻底关掉主动推送
             *
             * 三轮实测：
             *   1) 5 fps 热像 + 1 Hz 状态 → 发 stats 收不到响应，
             *      httpd_ws: Failed to read header byte (socket FD invalid)
             *   2) 加互斥锁 + 降频 2 s/5 s → 仍然 httpd_txrx: error in recv : 104
             *      （ECONNRESET，socket 被 async 写坏）
             *   3) 结论：httpd_ws_send_frame_async() 与"同一 fd 上的
             *      recv 请求上下文"不能并存——请求处理函数里回响应时，
             *      另一任务对这个 fd 做 async send 会破坏 HTTPD 的 socket 状态。
             *
             * 本固件的定位是**命令/状态通道**，不是画面通道：
             *   · 状态由网页每 2 秒发 {"cmd":"stats"} 主动拉，不依赖推送
             *   · 画面本来就不走 WebSocket（见网页"画面"页签的说明）
             * 因此**不再主动推送任何帧**，只做"收命令 → 回响应"。
             * 这样 socket 始终只在请求上下文里被写，不会再被写坏。
             */
            (void)last_status;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

/* ------------------------------------------------------------------ */
/* 启动                                                                */
/* ------------------------------------------------------------------ */
bool ws_server_start(uint16_t port)
{
    s_idx = heap_caps_malloc(160U * 120U, MALLOC_CAP_SPIRAM);
    s_tx = heap_caps_malloc(64U + THERMAL_OUT_BYTES, MALLOC_CAP_SPIRAM);
    if (s_idx == NULL || s_tx == NULL) {
        ESP_LOGE(kTag, "PSRAM alloc failed (idx=%p tx=%p)", (void *)s_idx, (void *)s_tx);
        return false;
    }

    /* 发送互斥锁：串行化所有 WS 发送（修 socket FD invalid） */
    if (s_tx_mux == NULL) {
        s_tx_mux = xSemaphoreCreateMutex();
    }

    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.server_port = port;
    cfg.max_open_sockets = 4;
    cfg.lru_purge_enable = true;

    if (httpd_start(&s_server, &cfg) != ESP_OK) {
        ESP_LOGE(kTag, "httpd_start failed (port %u)", (unsigned)port);
        return false;
    }

    httpd_uri_t uri_index = {
        .uri = "/", .method = HTTP_GET, .handler = index_handler, .user_ctx = NULL};
    httpd_uri_t uri_ws = {
        .uri = "/ws", .method = HTTP_GET, .handler = ws_handler, .user_ctx = NULL,
        .is_websocket = true};

    (void)httpd_register_uri_handler(s_server, &uri_index);
    if (httpd_register_uri_handler(s_server, &uri_ws) != ESP_OK) {
        ESP_LOGE(kTag, "register /ws failed");
        return false;
    }

    (void)xTaskCreate(push_task, "ws_push", 4096, NULL, 3, NULL);

    ESP_LOGI(kTag, "HTTP+WS server on port %u : /  and  /ws", (unsigned)port);
    return true;
}

bool ws_server_has_client(void) { return s_clients > 0; }
int ws_server_client_count(void) { return s_clients; }
