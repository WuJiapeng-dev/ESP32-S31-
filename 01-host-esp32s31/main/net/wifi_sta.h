#ifndef __WIFI_STA_H
#define __WIFI_STA_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * WiFi 站点（STA）连接
 *
 * ============================================================================
 * 设计要点（都是实测踩过的坑）
 * ============================================================================
 * 1. 必须自己创建默认 netif + 默认事件循环
 *    —— 本工程没有调用 esp_netif_init()/esp_event_loop_create_default()，
 *       而 esp_wifi_init() 依赖它们；漏了会直接 abort。
 * 2. 断线自动重连
 *    —— 注册 WIFI_EVENT_STA_DISCONNECTED，退避 2 s 重连，不允许"掉一次就躺平"。
 * 3. 连上后打印 IP
 *    —— 网站要填 ws://<IP>/ws，没有 IP 用户没法用。
 * 4. 失败不阻断保护链
 *    —— WiFi 连不上只是网站用不了，热像/保护/屏幕必须照常跑（铁律）。
 * ========================================================================== */

typedef struct {
    bool     connected;
    char     ip[16];        /* "192.168.1.100" */
    int8_t   rssi;
    uint32_t connect_count; /* 成功连上的累计次数（用于看是否反复掉线） */
    uint32_t fail_count;    /* 断开/重连次数 */
} wifi_sta_status_t;

/** 初始化并开始连接（非阻塞）。ssid/pass 为空则不启动 */
bool wifi_sta_start(const char *ssid, const char *pass);

/*
 * AP 兜底模式（2026-12-08 新增）
 *
 * 场景：没有路由器 / 密码错 / 5G 频段连不上 —— 此时 STA 永远连不上，
 *   网站就彻底用不了。为杜绝这种情况，起一个自己的热点：
 *     SSID: ThermalGuard-AP   密码: 见 APP_CFG_AP_PASS（默认 tg12345678）
 *   手机/电脑连这个热点 → 打开 http://192.168.4.1/ 直接用网站。
 *
 * 工作方式：WIFI_MODE_APSTA —— 同时跑 AP 与 STA。
 *   有路由器时仍优先走 STA（IP 由路由器分配）；无路由器时用户连 AP。
 *   AP 与 STA 共用同一套 HTTP/WS 服务端，无需改网站代码。
 */
bool wifi_ap_start(const char *ap_pass);

/** 是否 AP 已启动（供日志与网站提示） */
bool wifi_ap_is_started(void);

/** 查询状态 */
void wifi_sta_get(wifi_sta_status_t *out);

/** 是否已连上且拿到 IP */
bool wifi_sta_is_connected(void);

#ifdef __cplusplus
}
#endif

#endif /* 头文件守卫结束 */
