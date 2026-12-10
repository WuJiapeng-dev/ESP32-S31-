#include "wifi_sta.h"

#include "app_config.h"

#include <string.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *kTag = "WIFI";

static wifi_sta_status_t s_st;
static bool s_started = false;
static volatile bool s_should_retry = false;
static esp_netif_t *s_netif = NULL;

static void fill_ip(void)
{
    if (s_netif == NULL) {
        return;
    }
    esp_netif_ip_info_t ip;
    if (esp_netif_get_ip_info(s_netif, &ip) == ESP_OK && ip.ip.addr != 0) {
        snprintf(s_st.ip, sizeof(s_st.ip), IPSTR, IP2STR(&ip.ip));
    }
}

static void wifi_event_handler(void *arg, esp_event_base_t base,
                               int32_t id, void *data)
{
    (void)arg;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        (void)esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        s_st.connected = false;
        s_st.ip[0] = '\0';
        ++s_st.fail_count;
        if (s_should_retry) {
            /* 退避重连：不躺平，但也不能死循环刷日志 */
            vTaskDelay(pdMS_TO_TICKS(2000));
            (void)esp_wifi_connect();
        }
        ESP_LOGW(kTag, "disconnected (total %u), retrying...",
                 (unsigned)s_st.fail_count);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *ev = (const ip_event_got_ip_t *)data;
        snprintf(s_st.ip, sizeof(s_st.ip), IPSTR, IP2STR(&ev->ip_info.ip));
        s_st.connected = true;
        ++s_st.connect_count;

        /*
         * 【2026-12-10 修复 ESP_ERR_HTTP_CONNECT】
         *
         * 实机故障：WiFi 已连上（IP=192.168.1.116，RSSI=-48 dBm 良好），
         * 但云端 ASR 报 ESP_ERR_HTTP_CONNECT：
         *   E CLOUD: [ASR] 连接失败：ESP_ERR_HTTP_CONNECT（耗时 58 ms）
         * 58 ms 就失败 = 根本没发出去，典型是 **DNS 解析失败**
         * （若 TCP 连不上会等几秒超时）。
         *
         * 原因：本模块原来完全依赖路由器 DHCP 下发的 DNS，
         * 某些路由器下发的 DNS 对 IoT 设备不生效或被拦截。
         *
         * 修复：拿到 IP 后显式配置公共 DNS（阿里 + 谷歌），
         * 不再依赖路由器。这不会影响局域网内访问（IP 直连）。
         */
        esp_netif_t *netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
        if (netif != NULL) {
            esp_netif_dns_info_t dns = {0};
            /* 主 DNS：阿里公共 DNS 223.5.5.5 */
            dns.ip.u_addr.ip4.addr = ESP_IP4TOADDR(223, 5, 5, 5);
            dns.ip.type = ESP_IPADDR_TYPE_V4;
            (void)esp_netif_set_dns_info(netif, ESP_NETIF_DNS_MAIN, &dns);
            /* 备 DNS：谷歌 8.8.8.8 */
            dns.ip.u_addr.ip4.addr = ESP_IP4TOADDR(8, 8, 8, 8);
            (void)esp_netif_set_dns_info(netif, ESP_NETIF_DNS_BACKUP, &dns);
            ESP_LOGI(kTag, " DNS set: main=223.5.5.5 backup=8.8.8.8 (不依赖路由器 DHCP)");
        }

        ESP_LOGI(kTag, "========================================");
        ESP_LOGI(kTag, " WiFi CONNECTED  IP = %s", s_st.ip);
        ESP_LOGI(kTag, " 网站地址: http://%s/  (WebSocket: ws://%s/ws)", s_st.ip, s_st.ip);
        ESP_LOGI(kTag, "========================================");
    }
}

bool wifi_sta_start(const char *ssid, const char *pass)
{
    if (ssid == NULL || ssid[0] == '\0') {
        ESP_LOGW(kTag, "no SSID configured -> WiFi skipped (protection chain unaffected)");
        return false;
    }
    if (s_started) {
        return true;
    }

    memset(&s_st, 0, sizeof(s_st));

    /* 1) 网络栈底座（本工程未初始化过，必须自己来） */
    ESP_ERROR_CHECK(esp_netif_init());
    esp_err_t err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(kTag, "event loop: %s", esp_err_to_name(err));
        return false;
    }
    s_netif = esp_netif_create_default_wifi_sta();
    if (s_netif == NULL) {
        ESP_LOGE(kTag, "create default wifi sta netif failed");
        return false;
    }

    /* 2) WiFi 初始化 */
    wifi_init_config_t init_cfg = WIFI_INIT_CONFIG_DEFAULT();
    err = esp_wifi_init(&init_cfg);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(kTag, "esp_wifi_init: %s", esp_err_to_name(err));
        return false;
    }

    esp_event_handler_instance_t h1, h2;
    esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                        &wifi_event_handler, NULL, &h1);
    esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                        &wifi_event_handler, NULL, &h2);

    /* 3) STA 配置 */
    wifi_config_t wc;
    memset(&wc, 0, sizeof(wc));
    strncpy((char *)wc.sta.ssid, ssid, sizeof(wc.sta.ssid) - 1);
    strncpy((char *)wc.sta.password, pass ? pass : "", sizeof(wc.sta.password) - 1);
    wc.sta.threshold.authmode = (pass && pass[0]) ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    wc.sta.pmf_cfg.capable = true;

    err = esp_wifi_set_mode(WIFI_MODE_STA);
    if (err == ESP_OK) {
        err = esp_wifi_set_config(WIFI_IF_STA, &wc);
    }
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "wifi config: %s", esp_err_to_name(err));
        return false;
    }

    /* 4) 启动 */
    s_should_retry = true;
    s_started = true;
    err = esp_wifi_start();
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "esp_wifi_start: %s", esp_err_to_name(err));
        s_started = false;
        return false;
    }

    ESP_LOGI(kTag, "STA started, connecting to \"%s\" ...", ssid);
    return true;
}

void wifi_sta_get(wifi_sta_status_t *out)
{
    if (out == NULL) {
        return;
    }
    if (s_st.connected) {
        fill_ip();
        wifi_ap_record_t ap;
        if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
            s_st.rssi = ap.rssi;
        }
    }
    *out = s_st;
}

bool wifi_sta_is_connected(void)
{
    return s_st.connected;
}
/* ===================================================================== */
/* AP 兜底热点（2026-12-08 新增）                                        */
/*                                                                        */
/* 为什么要它：STA 连不上路由器（密码错 / 只有 5G / 没路由器）时，        */
/*   网站就彻底用不了。AP 兜底让用户总能连上板子把它配置好。               */
/*                                                                        */
/* 实现：WIFI_MODE_APSTA 同时开 AP+STA。                                  */
/*   已 init 过的环境（wifi_sta_start 先跑过）只改模式与 AP 配置；          */
/*   没 init 过（要求只开 AP）则完整初始化一遍。                          */
/* ===================================================================== */
static bool s_ap_started = false;

bool wifi_ap_start(const char *ap_pass)
{
    if (s_ap_started) {
        return true;
    }

    /*
     * 【2026-12-10 修复 ESP_ERR_NO_MEM】
     *
     * 原实现：若 STA 启动失败（s_started=false），这里会**再次**调用
     * esp_wifi_init() —— 实机日志：
     *   E wifi_init: Failed to deinit Wi-Fi (0x3001)
     *   E WIFI: esp_wifi_init: ESP_ERR_NO_MEM
     *   W wifi:malloc buffer fail / Expected to init 10 rx buffer, actual is 0
     * 二次初始化把内部 RAM 耗尽，WiFi 彻底起不来。
     *
     * 现在：WiFi 驱动只允许由 wifi_sta_start()（或首次调用者）初始化一次，
     *       这里仅复用已初始化的驱动去配 AP。
     */
    if (!s_started) {
        ESP_LOGW(kTag, "AP 启动失败：WiFi 驱动未初始化（应由 wifi_sta_start 先初始化）");
        return false;
    }

    if (esp_netif_create_default_wifi_ap() == NULL) {
        ESP_LOGW(kTag, "create default wifi ap netif failed (可能已创建过)");
    }

    wifi_config_t ap;
    memset(&ap, 0, sizeof(ap));
    strncpy((char *)ap.ap.ssid, APP_CFG_AP_SSID, sizeof(ap.ap.ssid) - 1);
    ap.ap.ssid_len = (uint8_t)strlen(APP_CFG_AP_SSID);
    strncpy((char *)ap.ap.password, ap_pass ? ap_pass : APP_CFG_AP_PASS,
            sizeof(ap.ap.password) - 1);
    ap.ap.channel = 6;                       /* 避开最拥挤的 1/11 */
    ap.ap.max_connection = 4;
    ap.ap.authmode = WIFI_AUTH_WPA2_PSK;
    ap.ap.pmf_cfg.required = false;

    /* APSTA：有路由器时 STA 照常工作，没有也能靠 AP 连上 */
    esp_err_t err = esp_wifi_set_mode(WIFI_MODE_APSTA);
    if (err == ESP_OK) {
        err = esp_wifi_set_config(WIFI_IF_AP, &ap);
    }
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "AP config failed: %s", esp_err_to_name(err));
        return false;
    }

    if (!s_started) {
        s_should_retry = true;
        s_started = true;
        err = esp_wifi_start();
        if (err != ESP_OK) {
            ESP_LOGE(kTag, "esp_wifi_start(AP) failed: %s", esp_err_to_name(err));
            s_started = false;
            return false;
        }
    }

    s_ap_started = true;
    ESP_LOGI(kTag, "========================================");
    ESP_LOGI(kTag, " WiFi AP ready: SSID=\"%s\"  pass=\"%s\"",
             APP_CFG_AP_SSID, ap_pass ? ap_pass : APP_CFG_AP_PASS);
    ESP_LOGI(kTag, " 手机连该热点后打开: http://192.168.4.1/");
    ESP_LOGI(kTag, " WebSocket: ws://192.168.4.1/ws");
    ESP_LOGI(kTag, "========================================");
    return true;
}

bool wifi_ap_is_started(void) { return s_ap_started; }