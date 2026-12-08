#include "wifi_sta.h"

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
