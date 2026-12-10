#include "storage.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "boards/cb_v1_1/board_pins.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "nvs.h"
#include "driver/sdmmc_host.h"           /* IDF v6.1：SDMMC_HOST_DEFAULT / sdmmc_slot_config_t */
#include "driver/sdmmc_default_configs.h" /* SDMMC_SLOT_CONFIG_DEFAULT */
#include "sdmmc_cmd.h"
#include "recog/element_map.h"
#include "calibrate.h"

static const char *kTag = "STORAGE";
static const char *kMountPoint = "/sdcard";
static const char *kNvsNs = "tg_cfg";

static bool s_mounted = false;
static uint32_t s_cap_mb = 0;
static sdmmc_card_t *s_card = NULL;

/* ===================================================================== */
/* map_store_hal_t 实现（注入给 element_map）                             */
/* ===================================================================== */

static uint8_t map_write_tmp(const char *path, const void *data, size_t len)
{
    if (path == NULL || data == NULL || len == 0U) {
        return 0U;
    }
    FILE *f = fopen(path, "wb");
    if (f == NULL) {
        ESP_LOGE(kTag, "write_tmp: fopen(%s) failed", path);
        return 0U;
    }
    const size_t w = fwrite(data, 1, len, f);
    (void)fflush(f);
    fclose(f);
    if (w != len) {
        ESP_LOGE(kTag, "write_tmp: short write %u/%u", (unsigned)w, (unsigned)len);
        return 0U;
    }
    return 1U;
}

static uint8_t map_rename_tmp(const char *tmp_path, const char *final_path)
{
    if (tmp_path == NULL || final_path == NULL) {
        return 0U;
    }
    /* POSIX rename 在同一文件系统内是原子的；先删目标以兼容部分实现 */
    (void)remove(final_path);
    if (rename(tmp_path, final_path) != 0) {
        ESP_LOGE(kTag, "rename_tmp: %s -> %s failed", tmp_path, final_path);
        return 0U;
    }
    return 1U;
}

static int32_t map_read_file(const char *path, void *buf, size_t cap)
{
    if (path == NULL || buf == NULL || cap == 0U) {
        return -1;
    }
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        return -1;   /* 文件不存在是正常情况（首次上电），上层会走回退 */
    }
    const size_t n = fread(buf, 1, cap, f);
    fclose(f);
    return (int32_t)n;
}

static uint8_t map_nvs_set_blob(const char *key, const void *data, size_t len)
{
    if (key == NULL || data == NULL) {
        return 0U;
    }
    nvs_handle_t h;
    if (nvs_open(kNvsNs, NVS_READWRITE, &h) != ESP_OK) {
        return 0U;
    }
    esp_err_t e = nvs_set_blob(h, key, data, len);
    if (e == ESP_OK) {
        e = nvs_commit(h);
    }
    nvs_close(h);
    return (e == ESP_OK) ? 1U : 0U;
}

static int32_t map_nvs_get_blob(const char *key, void *buf, size_t cap)
{
    if (key == NULL || buf == NULL) {
        return -1;
    }
    nvs_handle_t h;
    if (nvs_open(kNvsNs, NVS_READONLY, &h) != ESP_OK) {
        return -1;
    }
    size_t len = cap;
    const esp_err_t e = nvs_get_blob(h, key, buf, &len);
    nvs_close(h);
    if (e != ESP_OK) {
        return -1;
    }
    return (int32_t)len;
}

static const map_store_hal_t kMapHal = {
    .write_tmp = map_write_tmp,
    .rename_tmp = map_rename_tmp,
    .read_file = map_read_file,
    .nvs_set_blob = map_nvs_set_blob,
    .nvs_get_blob = map_nvs_get_blob,
};

/*
 * 标定工具（模块 09）的 NVS 存取 HAL —— 直接复用上面的 blob 读写。
 * 此前 calibrate.c 虽已写好但**从未编入固件、也从未注入存储**，
 * 导致 judge_match_hotspot() 的仿射参数一直是 nullptr（多工位换算实际没启用）。
 */
static const calib_store_hal_t kCalibHal = {
    .nvs_set_blob = map_nvs_set_blob,
    .nvs_get_blob = map_nvs_get_blob,
};

/* ===================================================================== */
/* 挂载                                                                 */
/* ===================================================================== */

bool storage_init(void)
{
    /*
     * 无论 TF 是否可用，都先把存储后端注入 —— NVS 部分始终可用，
     * 这样 element_map 至少能走 NVS 小缓存回退（§11.4）。
     */
    element_map_set_store_hal(&kMapHal);
    calib_set_store_hal(&kCalibHal);

    esp_vfs_fat_sdmmc_mount_config_t mcfg = {
        .format_if_mount_failed = false,   /* 不自动格式化用户卡，避免误删数据 */
        .max_files = 4,
        .allocation_unit_size = 16 * 1024,
    };

    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.max_freq_khz = SDMMC_FREQ_DEFAULT;

    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.width = 4;                        /* 板载 4-bit 槽 */
    slot.clk = (gpio_num_t)BOARD_SD_CLK_GPIO;
    slot.cmd = (gpio_num_t)BOARD_SD_CMD_GPIO;
    slot.d0 = (gpio_num_t)BOARD_SD_D0_GPIO;
    slot.d1 = (gpio_num_t)BOARD_SD_D1_GPIO;
    slot.d2 = (gpio_num_t)BOARD_SD_D2_GPIO;
    slot.d3 = (gpio_num_t)BOARD_SD_D3_GPIO;
    slot.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;

    esp_err_t err = esp_vfs_fat_sdmmc_mount(kMountPoint, &host, &slot, &mcfg, &s_card);
    if (err != ESP_OK) {
        /*
         * 常见原因：没插卡 / 卡座接触 / 卡不是 FAT32。
         * 这是**可接受降级**：识别走"区域报警"，保护链不受影响。
         */
        ESP_LOGW(kTag,
                 "TF mount failed: %s -> 元件地图走 NVS 回退/区域报警（保护链不受影响）",
                 esp_err_to_name(err));
        s_mounted = false;
        s_cap_mb = 0;
        return false;
    }

    s_mounted = true;
    const uint64_t bytes = (uint64_t)s_card->csd.capacity * (uint64_t)s_card->csd.sector_size;
    s_cap_mb = (uint32_t)(bytes / (1024ULL * 1024ULL));

    ESP_LOGI(kTag, "TF mounted at %s: %s %u MB, 4-bit @ %u kHz",
             kMountPoint, s_card->cid.name, (unsigned)s_cap_mb,
             (unsigned)(host.max_freq_khz / 1000));

    /* 确认地图文件是否存在，便于排错 */
    struct stat st;
    if (stat("/sdcard/map.json", &st) == 0) {
        ESP_LOGI(kTag, "found /sdcard/map.json (%ld bytes)", (long)st.st_size);
    } else {
        ESP_LOGW(kTag, "/sdcard/map.json 不存在 -> 将尝试 NVS 缓存回退");
    }
    return true;
}

bool tf_is_mounted(void) { return s_mounted; }
uint32_t tf_capacity_mb(void) { return s_cap_mb; }
