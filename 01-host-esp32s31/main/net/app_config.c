#include "app_config.h"

#include <string.h>

#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *kTag = "CFG";
static const char *kNs = "tg_cfg";

static app_config_t s_cfg;
static bool s_nvs_ok = false;

bool app_config_init(void)
{
    memset(&s_cfg, 0, sizeof(s_cfg));
    strncpy(s_cfg.ssid, APP_CFG_DEFAULT_SSID, sizeof(s_cfg.ssid) - 1);
    strncpy(s_cfg.pass, APP_CFG_DEFAULT_PASS, sizeof(s_cfg.pass) - 1);
    s_cfg.locked = 0;
    s_cfg.warn_c_x10 = APP_CFG_DEFAULT_WARN_X10;
    s_cfg.api_key[0] = '\0';                 /* 空 = 云端语音禁用 */
    strncpy(s_cfg.tts_voice, "stella", sizeof(s_cfg.tts_voice) - 1);
    s_cfg.cut_c_x10 = APP_CFG_DEFAULT_CUT_X10;

    /*
     * NVS 初始化。注意 ESP_ERR_NVS_NO_FREE_PAGES / NEW_VERSION_FOUND
     * 表示分区需要擦除重建 —— 与官方例程一致：擦掉重来一次。
     */
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(kTag, "nvs_flash_init: %s -> erase & retry", esp_err_to_name(err));
        (void)nvs_flash_erase();
        err = nvs_flash_init();
    }
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "nvs init failed: %s -> config stays in RAM only",
                 esp_err_to_name(err));
        return false;
    }
    s_nvs_ok = true;

    nvs_handle_t h;
    if (nvs_open(kNs, NVS_READONLY, &h) != ESP_OK) {
        ESP_LOGI(kTag, "no saved config -> writing defaults");
        (void)app_config_save();
        return true;
    }

    size_t len = sizeof(s_cfg.ssid);
    if (nvs_get_str(h, "wifi_ssid", s_cfg.ssid, &len) == ESP_OK) {
        ESP_LOGI(kTag, "loaded ssid=%s", s_cfg.ssid);
    }
    len = sizeof(s_cfg.pass);
    if (nvs_get_str(h, "wifi_pass", s_cfg.pass, &len) == ESP_OK) {
        ESP_LOGI(kTag, "loaded wifi password (%u chars)", (unsigned)strlen(s_cfg.pass));
    }
    len = sizeof(s_cfg.api_key);
    if (nvs_get_str(h, "api_key", s_cfg.api_key, &len) == ESP_OK && s_cfg.api_key[0]) {
        ESP_LOGI(kTag, "loaded api key (%u chars) -> 云端语音可用", (unsigned)strlen(s_cfg.api_key));
    } else {
        ESP_LOGW(kTag, "no api key -> 云端 TTS/ASR 禁用（占位音节播报）");
    }
    len = sizeof(s_cfg.tts_voice);
    (void)nvs_get_str(h, "tts_voice", s_cfg.tts_voice, &len);
    (void)nvs_get_u8(h, "lock", &s_cfg.locked);
    (void)nvs_get_i32(h, "warn_c", &s_cfg.warn_c_x10);
    (void)nvs_get_i32(h, "cut_c", &s_cfg.cut_c_x10);
    nvs_close(h);

    ESP_LOGI(kTag, "lock=%u warn=%.1fC cut=%.1fC",
             (unsigned)s_cfg.locked,
             (double)s_cfg.warn_c_x10 / 10.0,
             (double)s_cfg.cut_c_x10 / 10.0);
    return true;
}

const app_config_t *app_config_get(void) { return &s_cfg; }

bool app_config_save(void)
{
    if (!s_nvs_ok) {
        return false;
    }
    nvs_handle_t h;
    if (nvs_open(kNs, NVS_READWRITE, &h) != ESP_OK) {
        return false;
    }
    bool ok = true;
    ok = ok && (nvs_set_str(h, "wifi_ssid", s_cfg.ssid) == ESP_OK);
    ok = ok && (nvs_set_str(h, "wifi_pass", s_cfg.pass) == ESP_OK);
    ok = ok && (nvs_set_str(h, "api_key", s_cfg.api_key) == ESP_OK);
    ok = ok && (nvs_set_str(h, "tts_voice", s_cfg.tts_voice) == ESP_OK);
    ok = ok && (nvs_set_u8(h, "lock", s_cfg.locked) == ESP_OK);
    ok = ok && (nvs_set_i32(h, "warn_c", s_cfg.warn_c_x10) == ESP_OK);
    ok = ok && (nvs_set_i32(h, "cut_c", s_cfg.cut_c_x10) == ESP_OK);
    ok = ok && (nvs_commit(h) == ESP_OK);
    nvs_close(h);
    if (ok) {
        ESP_LOGI(kTag, "config saved to NVS");
    } else {
        ESP_LOGE(kTag, "config save FAILED");
    }
    return ok;
}

bool app_config_set_wifi(const char *ssid, const char *pass)
{
    if (ssid == NULL || pass == NULL) {
        return false;
    }
    if (strlen(ssid) == 0 || strlen(ssid) >= sizeof(s_cfg.ssid)) {
        return false;
    }
    if (strlen(pass) >= sizeof(s_cfg.pass)) {
        return false;
    }
    memset(s_cfg.ssid, 0, sizeof(s_cfg.ssid));
    memset(s_cfg.pass, 0, sizeof(s_cfg.pass));
    strncpy(s_cfg.ssid, ssid, sizeof(s_cfg.ssid) - 1);
    strncpy(s_cfg.pass, pass, sizeof(s_cfg.pass) - 1);
    ESP_LOGI(kTag, "wifi -> ssid=%s", s_cfg.ssid);
    return app_config_save();
}

bool app_config_set_thresholds(int32_t warn_c_x10, int32_t cut_c_x10)
{
    if (warn_c_x10 <= 0 || cut_c_x10 <= warn_c_x10) {
        ESP_LOGW(kTag, "reject thresholds warn=%d cut=%d (need 0<warn<cut)",
                 (int)warn_c_x10, (int)cut_c_x10);
        return false;
    }
    s_cfg.warn_c_x10 = warn_c_x10;
    s_cfg.cut_c_x10 = cut_c_x10;
    ESP_LOGI(kTag, "thresholds -> warn=%.1fC cut=%.1fC",
             (double)warn_c_x10 / 10.0, (double)cut_c_x10 / 10.0);
    return app_config_save();
}

bool app_config_set_locked(uint8_t locked)
{
    s_cfg.locked = locked ? 1U : 0U;
    return app_config_save();
}

uint8_t app_config_get_locked(void) { return s_cfg.locked; }

bool app_config_set_voice(const char *api_key, const char *voice)
{
    if (api_key == NULL) {
        return false;
    }
    if (strlen(api_key) >= sizeof(s_cfg.api_key)) {
        ESP_LOGE(kTag, "api key too long (%u >= %u)",
                 (unsigned)strlen(api_key), (unsigned)sizeof(s_cfg.api_key));
        return false;
    }
    memset(s_cfg.api_key, 0, sizeof(s_cfg.api_key));
    strncpy(s_cfg.api_key, api_key, sizeof(s_cfg.api_key) - 1);

    if (voice != NULL && voice[0] != '\0' && strlen(voice) < sizeof(s_cfg.tts_voice)) {
        memset(s_cfg.tts_voice, 0, sizeof(s_cfg.tts_voice));
        strncpy(s_cfg.tts_voice, voice, sizeof(s_cfg.tts_voice) - 1);
    }
    ESP_LOGI(kTag, "voice cfg -> api_key=%s, voice=%s",
             s_cfg.api_key[0] ? "(set)" : "(empty, disabled)", s_cfg.tts_voice);
    return app_config_save();
}