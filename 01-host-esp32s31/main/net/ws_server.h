#ifndef __WS_SERVER_H
#define __WS_SERVER_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * WiFi 检验网站服务端（HTTP + WebSocket）
 *
 * ============================================================================
 * 为什么做这个（解决"网站用不了"的根因）
 * ============================================================================
 * 之前网站只有两条路：
 *   · WebSerial 连 COM8 —— 只能看文本日志，收不到画面，也控制不了设备
 *   · WebSocket 连真机 —— 设备侧**根本没实现**，连上去必然失败
 *
 * 现在在 ESP32 上跑一个 HTTP + WebSocket 服务：
 *   GET  /            设备信息页（给手机上直接看，不用开电脑）
 *   WS   /ws          网站通道
 *
 * ============================================================================
 * 与网站的协议（与 03-web-verify/src/frames.js 完全对齐）
 * ============================================================================
 * 二进制下行（网站按 A5 5A 扫描解帧）：
 *   0x01 热像帧   9600 B = 80×60 RGB565（行优先、像素小端）
 *                 由 160×120 索引图 2×2 降采样 + 查调色板得到
 *   0x02 状态帧   8 B = state(u8) t_max(f32) station(u8) relay(u8) motor(u8)
 *
 * 文本上行（网站发 JSON）：
 *   {"auth":"..."}                        连接鉴权（网站连上必发，这里只记录）
 *   {"cmd":"relay","arg":1}               继电器 1=合 0=断
 *   {"cmd":"motor","arg":1}               电机供电
 *   {"cmd":"move","arg":<st>}             运动到工位
 *   {"cmd":"dock"}                        回桩
 *   {"cmd":"stop"}                        停止
 *   {"cmd":"wifi","ssid":"..","pass":".."} 改 WiFi（会写 NVS 并重启连接）
 *   {"cmd":"thr","warn":70.0,"cut":90.0}  改阈值（写 NVS）
 *   {"cmd":"stats"}                       请求一次状态文本
 * 文本下行：{"ok":true,"msg":"..."} / {"ok":false,"msg":"..."} / {"stats":{...}}
 *
 * 帧率：热像 5 fps（可调）、状态 1 Hz。80×60 5fps ≈ 48 kB/s，WiFi 完全够。
 * ========================================================================== */

/** 启动 HTTP + WebSocket 服务（需先连上 WiFi；未连上时调用也能成功，连上后自动可用） */
bool ws_server_start(uint16_t port);

/** 注入命令处理（main.cpp 提供，避免 net 层依赖 app 层） */
void ws_server_set_cmd_handler(bool (*fn)(uint8_t cmd, int16_t arg));

/** 配置被改动后的回调（阈值/锁定变化时通知主程序） */
void ws_server_on_config_changed(void (*fn)(void));

/** 注入语音触发回调（网站发 cmd=voice 时执行"听一句识别"） */
void ws_server_set_voice_handler(bool (*fn)(void));

/** 注入显示源切换回调（true=摄像头 false=热像）；返回 false 表示摄像头不可用 */
void ws_server_set_view_handler(bool (*fn)(bool camera));

/** 注入麦克风自检回调（录 1 秒打印 rms/peak，不联网） */
void ws_server_set_mic_handler(bool (*fn)(void));

/** 注入云端连通性自检回调（DNS + TCP 443） */
void ws_server_set_net_handler(bool (*fn)(void));

/** 注入 TLS 握手探测回调 */
void ws_server_set_tls_handler(bool (*fn)(void));

/** 是否至少有一个网站连着 */
bool ws_server_has_client(void);

/** 当前连接数 */
int ws_server_client_count(void);

#ifdef __cplusplus
}
#endif

#endif /* 头文件守卫结束 */
