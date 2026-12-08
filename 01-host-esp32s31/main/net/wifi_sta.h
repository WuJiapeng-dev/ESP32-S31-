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

/** 查询状态 */
void wifi_sta_get(wifi_sta_status_t *out);

/** 是否已连上且拿到 IP */
bool wifi_sta_is_connected(void);

#ifdef __cplusplus
}
#endif

#endif /* 头文件守卫结束 */
