#ifndef __APP_CONFIG_H
#define __APP_CONFIG_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * 掉电保存配置（NVS）
 *
 * ============================================================================
 * 为什么需要它
 * ============================================================================
 * 1. WiFi 必须能连 → SSID/密码要能配一次后长期记住（不能每次烧录改代码）
 * 2. 报警锁定必须跨重启保持（§3.5 安全要求，此前一直是缺口）
 *
 * ============================================================================
 * 存储布局（NVS namespace "tg_cfg"）
 * ============================================================================
 *   wifi_ssid  : str    ≤32 字节
 *   wifi_pass  : str    ≤64 字节
 *   lock       : u8     0=未锁定 1=已锁定（报警锁定，重启不清）
 *   warn_c     : i32    预警阈值 ×10（如 700 = 70.0℃）
 *   cut_c      : i32    断电阈值 ×10（如 900 = 90.0℃）
 *
 * ============================================================================
 * 默认值（首次上电 / NVS 为空）
 * ============================================================================
 *   见 app_config.h 下方 APP_CFG_DEFAULT_SSID / PASS，可用 Kconfig 覆盖。
 *   默认值只为"开箱能连上自家路由器"，实际请用网站或串口命令改。
 * ========================================================================== */

#define APP_CFG_SSID_MAX   33
#define APP_CFG_PASS_MAX   65
#define APP_CFG_DEFAULT_SSID "ThermalGuard"
#define APP_CFG_DEFAULT_PASS "12345678"

/* AP 兜底热点（无路由器时用；手机连它打开 http://192.168.4.1/） */
#define APP_CFG_AP_SSID   "ThermalGuard-AP"
#define APP_CFG_AP_PASS   "tg12345678"
#define APP_CFG_DEFAULT_WARN_X10 700
#define APP_CFG_DEFAULT_CUT_X10  900

typedef struct {
    char     ssid[APP_CFG_SSID_MAX];
    char     pass[APP_CFG_PASS_MAX];
    uint8_t  locked;        /* 报警锁定（跨重启保持） */
    int32_t  warn_c_x10;    /* 预警阈值 ×10 */
    int32_t  cut_c_x10;     /* 断电阈值 ×10 */
} app_config_t;

/** 初始化 NVS 并载入配置（无则写入默认值）。返回 false 表示 NVS 不可用，配置仅存内存 */
bool app_config_init(void);

/** 取只读配置指针 */
const app_config_t *app_config_get(void);

/** 保存整份配置到 NVS */
bool app_config_save(void);

/** 改 WiFi 并保存 */
bool app_config_set_wifi(const char *ssid, const char *pass);

/** 改阈值并保存（warn 必须 < cut） */
bool app_config_set_thresholds(int32_t warn_c_x10, int32_t cut_c_x10);

/** 设置/读取报警锁定（跨重启保持） */
bool app_config_set_locked(uint8_t locked);
uint8_t app_config_get_locked(void);

#ifdef __cplusplus
}
#endif

#endif /* 头文件守卫结束 */
