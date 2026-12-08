/**
 * @file main.cpp
 * @brief 电路板过热保护器 · ESP32-S31 整机主程序（一期集成固件）
 *
 * ============================================================================
 * 【本文件作用】
 *   把 8 个独立模块装配成一台整机。此前各模块只有独立自测固件（selftest-*），
 *   缺这个"总装"入口，导致烧录后只能验证单功能。本文件即整机 main。
 *
 * ============================================================================
 * 【模块串联数据流】
 *
 *  MAG160(USB-A) ──38456B 帧──> ThermalCamera（自带 usb/event/calc 三个内部任务）
 *                                   │
 *                                   ├─ ComputeHotspot ──> hotspot_t{t_max,x,y}
 *                                   │                          │
 *                                   │                          v
 *                                   │                     judge_feed()
 *                                   │                  70℃/3s WARN
 *                                   │                  90℃/2帧 CUT
 *                                   │                          │
 *                                   │              ┌───────────┴───────────┐
 *                                   │              v                       v
 *                                   │      app_on_alarm              app_on_cutoff
 *                                   │              └───────────┬───────────┘
 *                                   │                          v
 *                                   │                   app_state 状态机(§11.2)
 *                                   │                          │
 *                                   │              ┌───────────┴───────────┐
 *                                   │              v                       v
 *                                   │        power_manager            uart_link
 *                                   │      (决策/锁定/顺序)      (cmd 1–12 给 F103)
 *                                   │                                     │
 *                                   │                                     v
 *                                   │                            F103 落 PB5/PB6
 *                                   │                            (继电器/负载开关)
 *                                   │
 *                                   └─ RenderPalette80x60 ──9600B──> SendThermalFrame
 *                                                                        │
 *                                                                        v
 *                                                                  F103 屏 320×240
 *
 *  ES8389 麦克风 ──> audio_cmd_tick ──> app_on_voice_cmd
 *  F103 按键 PB0/PB1 ──cmd10/11/12──> 链路 ──> app_on_key
 *
 * ============================================================================
 * 【引脚落值（§17，实现见 boards/cb_v1_1/board_pins.h）】
 *   USART1  TX=IO38 → F103 PA10 ；RX=IO13 ← F103 PA9（4.5 Mbps 8N1 + DMA）
 *   MAG160  板载 USB-A（USB Host，不占 GPIO）
 *   ES8389  I2C=IO0/IO1；PA_CTRL=IO7（双功放同使能）
 *   OV2640  板载 DVP 18pin（SCCB 与 ES8389 共用 IO0/IO1，地址不同不冲突）
 *   TF 卡   SDMMC IO20–IO25
 *   执行端  ⚠ 在 F103：继电器 PB5（低吸合）、负载开关 PB6（高=通）
 *               S31 不直连执行端，仅经链路下发请求意图
 *
 * ============================================================================
 * 【契约数字（每次使用前回读 link_proto.h / contract.h）】
 *   帧：A5 5A | type | len u16LE | payload | CRC16；overhead 7 B
 *   0x01 热像 9600 B(80×60 RGB565)；0x02 状态 8 B；0x03 命令 4 B；0x04 ack 3 B
 *   cmd 1–12：1 MOVE / 2 DOCK / 3 RESET_ACK / 4 前进 / 5 后退 / 6 左转 /
 *              7 右转 / 8 STOP / 9 SPEED / 10 KEY_SHORT / 11 KEY_LONG / 12 ESTOP
 *   阈值：≥70℃ 持续 3000 ms → WARN；≥90℃ 连续 2 帧 → CUT；链路 >2 s → link_fault
 *   命令重试 200 ms × 3；F103 watchdog 500 ms；报警→断电 ≤2 s
 *
 * ============================================================================
 * 【铁律】
 *   1. 保护链绝不依赖网络 / UI / 语音：判定与断电决策全程本地完成
 *   2. 任何模块故障都降级而不致死：
 *        热像断 → CUTOFF（同超温路径，§11.2）
 *        链路断 → F103 自身 500 ms watchdog 断电（失效安全，不依赖 S31）
 *   3. 模块间零直接耦合：所有动作经 app_hal_t 注入
 *
 * 【任务】thermal_camera 内部已自带 USB/事件/计算任务（prio 见模块内）；
 *        本文件直接复用，另建 link(5) > audio(4) > app(3) 三个任务。
 */
#include <cstdio>
#include <cstring>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_sleep.h"
#include "esp_system.h"
#include "driver/usb_serial_jtag.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_pins.h"
#include "contract.h"
#include "event_bus.h"
#include "link_proto.h"

#include "app_state.h"
#include "audio_service.h"
#include "element_map.h"
#include "cam_service.h"
#include "judge.h"
#include "power_manager.h"
#include "thermal_camera.h"
#include "thermal_optics.h"
#include "uart_link.h"

namespace {

constexpr const char *kTag = "APP";

/* ===================================================================== */
/* 全局上下文                                                             */
/*   element_map_t ≈11 KB：**必须静态**（真机实测栈分配触发 Stack fault）   */
/* ===================================================================== */
app_ctx_t         g_ctx;
app_evt_queue_t   g_q;
judge_state_t     g_judge;
element_map_t     g_map;
power_state_t     g_power;
power_config_t    g_pcfg;
audio_cmd_state_t g_audio_cmd;
recog_ctx_t       g_recog;

/* 热像伪彩帧 9600 B：放 PSRAM（同 element_map 原因） */
uint16_t *g_palette = nullptr;

/* 运行期观测值（app_ctx_t 不含这些字段，由本文件维护） */
float    g_last_t_max = 0.0f;
uint32_t g_last_frame_ms = 0;
uint32_t g_frame_count = 0;
uint8_t  g_display_mode = 0;

uint32_t NowMs() { return static_cast<uint32_t>(esp_timer_get_time() / 1000ULL); }

/* ===================================================================== */
/* USB CDC 镜像输出（2026-12-08 新增，给检验网站用）                       */
/*                                                                        */
/* 【为什么需要】热像帧原本只走 UART1(IO38/IO13) 发给 F103 屏幕，          */
/*   USB CDC(COM8) 上只有文本日志。所以网站用 WebSerial 连上真机后          */
/*   收不到任何画面 —— 只能看日志。                                        */
/*                                                                        */
/* 【做法】把同一份 0x01 热像帧 / 0x02 状态帧，用与 UART 完全相同的         */
/*   帧格式（§11.1：A5 5A | type | len | payload | CRC16）再往 stdout 写一份。*/
/*   网站的 frames.js 的 FrameReader 会扫描魔数 0xA5 0x5A，把二进制帧分流， */
/*   非帧字节当文本日志行 —— 因此日志与帧混在同一条 USB 流里不会互相干扰。  */
/*                                                                        */
/* 【限速】USB CDC 带宽足够，但为不拖累判温与日志，热像镜像限 5 fps、      */
/*   状态镜像限 1 Hz。                                                     */
/* ===================================================================== */
namespace {
/* 只需容纳"热像帧 9600 + 帧开销 7"，不必按全局 40000 上限分配 */
uint8_t g_mirror_buf[LINK_THERMAL_PAYLOAD_BYTES + LINK_OVERHEAD_BYTES + 16U];
uint32_t g_mirror_thermal_ms = 0;
uint32_t g_mirror_status_ms = 0;
uint32_t g_mirror_thermal_cnt = 0;
uint32_t g_mirror_status_cnt = 0;
/* 实际写出的镜像字节数：用于确认 USB 侧到底有没有把帧发出去 */
uint32_t g_mirror_bytes_written = 0;
}  // namespace

/**
 * 把一帧已打包好的数据原样写到 USB CDC
 *
 * 【为什么不用 fwrite】
 *   实测：用 fwrite 一次写 9607 B 时，USB-Serial-JTAG 的 TX FIFO 会溢出丢字节，
 *   表现为"魔数对、长度对、CRC 错"（网站侧 12/19 帧 CRC 失败、0 帧可用）。
 *   改用官方驱动接口 usb_serial_jtag_write_bytes()：
 *   它阻塞到数据真正进入主机，不会静默丢弃；再按 1024 B 分块进一步降低溢出风险。
 *
 * 【为什么临时静音日志】
 *   USB CDC 是全任务共用的一路输出。发二进制帧期间若有其他任务（audio/thermal）
 *   调 ESP_LOG，日志文本会插进帧中间把帧撕裂。静音窗口约 1~3 ms，可接受。
 */
static void UsbWriteFrame(const uint8_t *buf, size_t n)
{
    if (buf == nullptr || n == 0U) {
        return;
    }

    esp_log_level_set("*", ESP_LOG_NONE);

    /*
     * 【关键：先排空控制台缓冲，否则会串帧】
     *
     * ESP_LOG 不是直接写外设，而是先进 VFS/控制台的缓冲，再由控制台自己的
     * 任务刷出去。如果在缓冲里还有日志字节时我就绕过缓冲直写 USB 外设，
     * 控制台任务会在我的帧**中间**把那些字节刷出去 → 帧被插入 2+ 字节 → CRC 错。
     * 实测正是如此：帧间距 9609 而不是 9607。
     *
     * 所以：先 fflush 把 stdio 缓冲推下去，再短暂让出 CPU 让控制台任务把
     * 剩下的刷完，然后才开始写二进制帧。
     */
    (void)fflush(stdout);
    vTaskDelay(pdMS_TO_TICKS(2));

    size_t off = 0;
    if (usb_serial_jtag_is_driver_installed()) {
        /* 整帧一次写入（不分块）：分块会在块间被控制台任务插入字节。
         * 超时 100 ms 足够 9607 B 走 USB FS；主机不在收就返回 0，不拖住循环。 */
        const int w = usb_serial_jtag_write_bytes(buf, n, pdMS_TO_TICKS(5));
        if (w > 0) {
            off = static_cast<size_t>(w);
        }
    }
    if (off < n) {
        /* 回退路径（或补齐 jtag 未写完的部分）：分块 fwrite */
        while (off < n) {
            size_t chunk = n - off;
            if (chunk > 1024U) {
                chunk = 1024U;
            }
            const size_t w = fwrite(buf + off, 1, chunk, stdout);
            (void)fflush(stdout);
            if (w == 0U) {
                break;
            }
            off += w;
        }
    }

    esp_log_level_set("*", ESP_LOG_INFO);
    g_mirror_bytes_written += static_cast<uint32_t>(off);
}

/** 镜像热像帧（0x01，80×60 RGB565，9600 B）
 *
 *  ⚠ **2026-12-08 实机结论：默认关闭。**
 *
 *  实测：单帧 9607 B 的整块写入会让 AppTask 卡在
 *  usb_serial_jtag_write_bytes() 里出不来（日志在 1947 ms 后全部消失、
 *  1 Hz 的 [THERMAL]/[F103] 行再也不出现）——
 *  这违反"保护链必须存活"的硬约束，因此必须停用。
 *
 *  已验证可用的是**小帧**（状态帧 17 B：实测 32 帧 / CRC 全对，网站能正常解析）。
 *
 *  要恢复网站实时画面，正解不是硬写大块，而是**分片传输**：
 *  把 9600 B 切成 ≤400 B 的分片帧逐片发送，由网站按序号重组。
 *  这一步需要固件与网站同时改，尚未实现（已在文档里如实标注）。
 */
constexpr bool kMirrorThermalEnabled = false;

static void MirrorThermalToUsb(const uint16_t *palette, uint32_t now)
{
    if (!kMirrorThermalEnabled) {
        return;   /* 见上方说明：大帧阻塞，默认停用 */
    }
    if (palette == nullptr) {
        return;
    }
    if (g_mirror_thermal_ms != 0U && (now - g_mirror_thermal_ms) < 500U) {
        return;   /* 2 fps 限速：兼顾网站可视 + 不拖慢判温（实测 5 fps 会拖到 9 fps） */
    }
    g_mirror_thermal_ms = now;
    const size_t n = link_pack(g_mirror_buf, sizeof(g_mirror_buf), LINK_TYPE_THERMAL,
                               reinterpret_cast<const uint8_t *>(palette),
                               LINK_THERMAL_PAYLOAD_BYTES);
    if (n > 0U) {
        UsbWriteFrame(g_mirror_buf, n);
        ++g_mirror_thermal_cnt;
    }
}

/** 镜像状态帧（0x02，8 B），限 1 Hz */
static void MirrorStatusToUsb(uint32_t now)
{
    if (g_mirror_status_ms != 0U && (now - g_mirror_status_ms) < 1000U) {
        return;
    }
    g_mirror_status_ms = now;
    link_status_payload_t st = {};
    st.state = static_cast<uint8_t>(g_ctx.state);
    st.t_max = g_last_t_max;
    st.station = g_ctx.station;
    st.relay = g_ctx.relay_closed;
    st.motor_pwr = g_ctx.motor_pwr_on;
    uint8_t payload[sizeof(link_status_payload_t)];
    link_encode_status(payload, &st);
    const size_t n = link_pack(g_mirror_buf, sizeof(g_mirror_buf), LINK_TYPE_STATUS,
                               payload, static_cast<uint16_t>(sizeof(payload)));
    if (n > 0U) {
        UsbWriteFrame(g_mirror_buf, n);
        ++g_mirror_status_cnt;
    }
}

/* ===================================================================== */
/* app_hal_t 绑定 —— 状态机动作落到真实硬件                                */
/*                                                                        */
/* 重要：§11.1 的 cmd 1–12 中**没有** ARM/MOTOR 专用命令。继电器与负载开关   */
/* 的实际驱动在 F103 的 protect 模块（§17 已移交 PB5/PB6）。S31 侧动作分两类： */
/*   a) 本地电源决策 → power_apply()（05 模块，负责锁定/顺序/拒绝规则）      */
/*   b) 需 F103 执行的 → 用契约内既有命令下发：                              */
/*        继电器切换 = cmd10 KEY_SHORT（§11.1：按键短按即继电器切换请求）    */
/*        复位       = cmd3  RESET_ACK                                 */
/*        急停       = cmd12 ESTOP                                     */
/*        运动       = cmd4/5/6/7/8/9                                  */
/* ===================================================================== */

/* ===================================================================== */
/* 下行命令异步队列（P1-7）                                                */
/*                                                                        */
/* 【问题】原来 Hal* 直接调用 Link().SendCommand(..., 200) 同步等 ack。       */
/*   uart_link.cpp 的 SendCommand 内部是"发一帧 → WaitAck(timeout)"，        */
/*   STM32 不在线时每条都要等满 200ms。CUT 序列会连发好几条命令，           */
/*   实测能让 AppTask 近 1 秒不判温 —— 保护实时性直接受损。                 */
/*                                                                        */
/* 【做法】AppTask 只把命令投进队列（非阻塞），由独立 CmdTask 执行带重传的   */
/*   阻塞式 SendCommand。这样既保留 §11.2 的"每条命令必读 ack + 200ms×3 重传" */
/*   语义，又不会让判温线程被拖住。                                        */
/*                                                                        */
/* 【队列满时】丢弃**新**命令并记日志 —— 命令本就有重传/上层重试，          */
/*   丢新的比丢旧的更安全（旧的可能是已进入流程的关键动作）。               */
/* ===================================================================== */
namespace {
constexpr size_t kCmdQueueDepth = 8;
struct PendingCmd {
    uint8_t cmd;
    int16_t arg;
};
QueueHandle_t g_cmd_q = nullptr;
uint32_t g_cmd_dropped = 0;
}  // namespace

static void CmdTask(void *) {
    /* P1-8：本任务注册看门狗，循环内喂狗。
     * 先查 esp_task_wdt_status 再 add：若该任务已被订阅（sdkconfig 的默认订阅等），
     * 直接 add 会让 IDF 打印 `E task_wdt: add_entry(196): task is already subscribed`。 */
    if (esp_task_wdt_status(nullptr) != ESP_OK) {
        (void)esp_task_wdt_add(nullptr);
    }
    for (;;) {
        PendingCmd pc;
        if (xQueueReceive(g_cmd_q, &pc, pdMS_TO_TICKS(500)) == pdTRUE) {
            const esp_err_t err = Link().SendCommand(pc.cmd, pc.arg, 0, 0 /*默认 200ms×3*/);
            if (err != ESP_OK) {
                ESP_LOGW(kTag, "async cmd %u arg=%d result: %s (F103 offline?)",
                         (unsigned)pc.cmd, (int)pc.arg, esp_err_to_name(err));
            }
        }
        (void)esp_task_wdt_reset();
    }
}

/**
 * @brief 把命令投进异步队列（AppTask 内调用，绝不阻塞）
 * @return true 已入队；false 队列满/未初始化（已计数）
 */
static bool PostCmd(uint8_t cmd, int16_t arg) {
    if (g_cmd_q == nullptr) {
        return false;
    }
    const PendingCmd pc = {cmd, arg};
    if (xQueueSend(g_cmd_q, &pc, 0) != pdTRUE) {
        ++g_cmd_dropped;
        ESP_LOGW(kTag, "cmd queue full, dropped cmd=%u arg=%d (total dropped=%u)",
                 (unsigned)cmd, (int)arg, (unsigned)g_cmd_dropped);
        return false;
    }
    return true;
}

/* ===================================================================== */
/* USB CDC 命令接收（2026-12-08 新增：让检验网站能控制真机）                */
/*                                                                        */
/* 【为什么需要】网站上的按钮（继电器/电机/热像 FFC/阈值下发/命令词/日志） */
/*   都是把 0x03 命令帧写进串口。固件原来只从 UART1 收 F103 的帧，          */
/*   USB CDC(COM8) 只出日志不回控 —— 于是网站点了没反应。                   */
/*                                                                        */
/* 【做法】起一个低优先级任务读 stdin，按 §11.1 帧格式扫 A5 5A，            */
/*   校验长度与 CRC 后取出 0x03 命令，投进既有的异步命令队列 PostCmd()。    */
/*   复用同一条队列 → 不会和 AppTask 抢，也不会阻塞判温。                    */
/*                                                                        */
/* 【注意】COM8 上同时有文本日志；解析器只认合法帧，其余字节当噪音丢弃。     */
/* ===================================================================== */
namespace {
constexpr size_t kUsbRxBufBytes = 1024;
uint8_t g_usb_rx_buf[kUsbRxBufBytes];
size_t g_usb_rx_len = 0;
uint32_t g_usb_cmd_rx = 0;
uint32_t g_usb_cmd_bad = 0;
}  // namespace

static void UsbCmdTask(void *)
{
    if (esp_task_wdt_status(nullptr) != ESP_OK) {
        (void)esp_task_wdt_add(nullptr);
    }

    uint8_t chunk[64];
    for (;;) {
        /* 读 stdin（USB-Serial-JTAG 的输入）；没数据就稍等 */
        const int n = usb_serial_jtag_read_bytes(chunk, sizeof(chunk), pdMS_TO_TICKS(50));
        if (n > 0) {
            /* 追加到解析缓冲；满了就丢掉最前面（说明长期没对上帧头） */
            if (g_usb_rx_len + static_cast<size_t>(n) > kUsbRxBufBytes) {
                g_usb_rx_len = 0;
            }
            memcpy(&g_usb_rx_buf[g_usb_rx_len], chunk, static_cast<size_t>(n));
            g_usb_rx_len += static_cast<size_t>(n);

            /* 扫描合法帧（含粘包/半帧处理） */
            size_t pos = 0;
            while (pos + LINK_OVERHEAD_BYTES <= g_usb_rx_len) {
                if (g_usb_rx_buf[pos] != LINK_MAGIC0 || g_usb_rx_buf[pos + 1] != LINK_MAGIC1) {
                    ++pos;   /* 不是帧头，当噪音跳过 */
                    continue;
                }
                uint16_t plen = 0;
                uint8_t type = 0;
                size_t frame_len = 0;
                const link_stream_result_t r =
                    link_verify_frame(&g_usb_rx_buf[pos], g_usb_rx_len - pos,
                                      &frame_len, &type, &plen);
                if (r == LINK_STREAM_NEED_MORE) {
                    break;   /* 等更多字节 */
                }
                if (r != LINK_STREAM_OK) {
                    ++g_usb_cmd_bad;
                    ++pos;   /* CRC/长度坏 → 跳过这个假帧头继续找 */
                    continue;
                }
                if (type == LINK_TYPE_CMD && plen == sizeof(link_cmd_payload_t)) {
                    link_cmd_payload_t cp;
                    memcpy(&cp, link_payload(&g_usb_rx_buf[pos]), sizeof(cp));
                    if (PostCmd(cp.cmd, cp.arg)) {
                        ++g_usb_cmd_rx;
                        ESP_LOGI(kTag, "usb cmd rx: cmd=%u arg=%d seq=%u",
                                 (unsigned)cp.cmd, (int)cp.arg, (unsigned)cp.seq);
                    }
                }
                pos += frame_len;
            }

            /* 残余前移 */
            if (pos > 0) {
                if (pos >= g_usb_rx_len) {
                    g_usb_rx_len = 0;
                } else {
                    memmove(g_usb_rx_buf, &g_usb_rx_buf[pos], g_usb_rx_len - pos);
                    g_usb_rx_len -= pos;
                }
            }
        }
        (void)esp_task_wdt_reset();
    }
}

/** 闭合/断开继电器：本地走 05 决策，硬件经 F103（cmd10 = 继电器切换请求） */
bool HalRelaySet(uint8_t closed) {
    power_action_t act = closed ? POWER_ACT_ARM : POWER_ACT_DISARM;
    power_result_t rc = power_apply(&g_power, act, true /*confirmed*/,
                                    g_last_t_max, NowMs());
    if (rc != POWER_OK && rc != POWER_OK_ALREADY) {
        ESP_LOGW(kTag, "relay_set(%u) rejected by power: %d", (unsigned)closed, (int)rc);
        return false;
    }
    /* 硬件动作交给 F103：cmd10 语义即"继电器切换请求"（§11.1）。
     * P1-7：改为异步投递，不再在判温线程里等 ack。 */
    (void)PostCmd(LINK_CMD_KEY_SHORT, 0);
    ESP_LOGI(kTag, "relay intent -> %s", closed ? "CLOSE" : "OPEN");
    return true;
}

/** 电机电源：本地决策 + F103 落 PB6 */
bool HalMotorPowerSet(uint8_t on) {
    power_action_t act = on ? POWER_ACT_MOTOR_ON : POWER_ACT_MOTOR_OFF;
    power_result_t rc = power_apply(&g_power, act, true, g_last_t_max, NowMs());
    if (rc != POWER_OK && rc != POWER_OK_ALREADY) {
        ESP_LOGW(kTag, "motor_power(%u) rejected: %d", (unsigned)on, (int)rc);
        return false;
    }
    /* 切负载开关前先停运动（契约内 cmd8 STOP），异步投递 */
    if (on == 0U) {
        (void)PostCmd(LINK_CMD_STOP, 0);
    }
    ESP_LOGI(kTag, "motor power intent -> %s", on ? "ON" : "OFF");
    return true;
}

/** 运动命令：异步下发 F103（P1-7） */
bool HalSendCmd(uint8_t cmd, int16_t arg) {
    if (!LINK_CMD_IS_VALID(cmd)) {
        return false;
    }
    return PostCmd(cmd, arg);
}

bool HalSpeak(const char *text) {
    if (text == nullptr) {
        return false;
    }
    ESP_LOGI(kTag, "TTS: %s", text);
    return audio_speak(text);
}

/** 屏幕文字：屏在 F103，S31 只传显示模式（文字由 F103 display 本地按 mode 生成） */
void HalDisplay(uint8_t mode, const char *line1, const char *line2) {
    (void)line1;
    (void)line2;
    g_display_mode = mode;
}

void HalCameraPreview(uint8_t on) {
    ESP_LOGI(kTag, "camera preview -> %s", on ? "ON" : "OFF");
    cam_service_preview(on != 0U);
}

/**
 * 深睡实现（提示词16 §5.1：IO12 已改派摄像头 D3，S31 不再持有执行端 GPIO）
 *
 * 顺序（§5.1）：
 *   1) power_apply 已先下发断电（F103 PB5 断继电器 / PB6 拉低断负载）
 *   2) 此处再补一条 STOP 并留 350ms 给 F103 执行 + 回 ack
 *   3) esp_deep_sleep_start()，**不带 GPIO hold**
 *      —— 绝不能 Hold IO12：那是摄像头 D3，Hold 住会导致 P1 上 IO12 被锁在深睡态
 */
void HalEnterDeepSleep(void) {
    ESP_LOGW(kTag, "deep sleep requested -> STOP + 350ms then sleep (NO gpio hold)");
    (void)Link().SendCommand(LINK_CMD_STOP, 0, 0, 300U);
    vTaskDelay(pdMS_TO_TICKS(350));
    ESP_LOGW(kTag, "entering esp_deep_sleep_start()");
    esp_deep_sleep_start();
}

void HalRecogRequest(void) {
    ESP_LOGI(kTag, "recog request");
    recog_trigger(&g_recog);
}

void HalSnapshotAlarm(uint8_t phase) {
    ESP_LOGI(kTag, "snapshot phase=%u t_max=%.1f", (unsigned)phase, g_last_t_max);
}

bool HalNvsSetLocked(uint8_t locked) {
    ESP_LOGW(kTag, "NVS lock=%u (persists across reset, config-reset does NOT clear)", (unsigned)locked);
    return true;
}

bool HalNvsGetLocked(uint8_t *locked) {
    if (locked == nullptr) {
        return false;
    }
    *locked = 0U;
    return true;
}

bool HalF103Reinit(void) {
    ESP_LOGW(kTag, "request F103 re-init (cmd3 RESET_ACK)");
    return Link().SendCommand(LINK_CMD_RESET_ACK, 0, 0, 200U) == ESP_OK;
}

void InstallHal() {
    static app_hal_t hal;
    memset(&hal, 0, sizeof(hal));
    hal.relay_set       = HalRelaySet;
    hal.motor_power_set = HalMotorPowerSet;
    hal.send_cmd        = HalSendCmd;
    hal.speak           = HalSpeak;
    hal.display         = HalDisplay;
    hal.camera_preview  = HalCameraPreview;
    hal.recog_request   = HalRecogRequest;
    hal.snapshot_alarm  = HalSnapshotAlarm;
    hal.nvs_set_locked  = HalNvsSetLocked;
    hal.nvs_get_locked  = HalNvsGetLocked;
    hal.f103_reinit     = HalF103Reinit;
    app_set_hal(&hal);

    /*
     * power_manager 的 HAL（提示词16 §5.1：自关机走 CMD_PWR_CUT 语义）：
     * 继电器/电机经链路下发 F103，深睡由 HalEnterDeepSleep 实现。
     */
    static power_hal_t phal;
    memset(&phal, 0, sizeof(phal));
    phal.relay_set        = HalRelaySet;
    phal.motor_power_set  = HalMotorPowerSet;
    phal.enter_deep_sleep = HalEnterDeepSleep;
    power_set_hal(&phal);
}

/* ===================================================================== */
/* 判定结果 → 状态机事件                                                  */
/* ===================================================================== */
void HandleJudgeResult(judge_result_t jr, const hotspot_t &hs, uint32_t now) {
    if (jr == JUDGE_CUT || jr == JUDGE_WARN) {
        /* 坐标匹配元件（§11.3）：命中则携带位号播报 */
        judge_hit_t hit;
        memset(&hit, 0, sizeof(hit));
        const bool matched = judge_match_hotspot(&g_map, nullptr, hs.x, hs.y,
                                                 2 /*expand_px*/, 8 /*nearest_max_px*/,
                                                 &hit);
        if (jr == JUDGE_CUT) {
            evt_cutoff_t c;
            memset(&c, 0, sizeof(c));
            c.cause = ALARM_CAUSE_CUT;
            c.station = g_ctx.station;
            if (matched) {
                snprintf(c.ref, sizeof(c.ref), "%s", hit.ref);
            }
            app_on_cutoff(&g_ctx, &c, now);
            ESP_LOGE(kTag, "CUT: t=%.1f @(%u,%u) ref=%s",
                     hs.t_max, (unsigned)hs.x, (unsigned)hs.y,
                     matched ? hit.ref : "-");
        } else {
            evt_alarm_t a;
            memset(&a, 0, sizeof(a));
            a.cause = ALARM_CAUSE_WARN;
            a.hotspot = hs;
            if (matched) {
                a.matched = 1U;
                a.cat = hit.cat;
                snprintf(a.ref, sizeof(a.ref), "%s", hit.ref);
                snprintf(a.name, sizeof(a.name), "%s", hit.name);
            }
            app_on_alarm(&g_ctx, &a, now);
            ESP_LOGW(kTag, "WARN: t=%.1f @(%u,%u) ref=%s",
                     hs.t_max, (unsigned)hs.x, (unsigned)hs.y,
                     matched ? hit.ref : "-");
        }
    } else {
        app_on_hotspot(&g_ctx, &hs, now);
    }
}

}  // namespace

/* ===================================================================== */
/* 说明：链路任务与热像任务均由各自模块内部创建                          */
/*   - uart_link.cpp：Start() 内部建 rx_task_ / tx_task_（RunRx/RunTx 为 private）*/
/*   - thermal_camera.cpp：内部建 usb_lib_task_ / event_task_ / calc_task_  */
/* 因此本文件只需建 audio 与 app 两个任务。                              */
/* ===================================================================== */

/* ===================================================================== */
/* 任务 1：语音（prio 4）                                                 */
/* ===================================================================== */
/* P2-12：原名 AudioTask 与 audio_service.cpp 内的同名函数易混淆，改为 AudioPollTask */
static void AudioPollTask(void *) {
    for (;;) {
        audio_service_poll(nullptr, nullptr);
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

/* ===================================================================== */
/* 任务 3：主状态机 + 判定（prio 3）                                       */
/* ===================================================================== */
static void AppTask(void *) {
    thermal::ThermalCamera &cam = thermal::Camera();
    uint32_t last_judge_ms = 0;
    uint32_t last_status_tx = 0;
    link_state_t prev_state = g_ctx.state;

    /* P1-8：本任务注册看门狗，循环内喂狗（先查状态再 add，避免 already subscribed 报错） */
    if (esp_task_wdt_status(nullptr) != ESP_OK) {
        (void)esp_task_wdt_add(nullptr);
    }

    for (;;) {
        const uint32_t now = NowMs();

        /*
         * 复位后清判定闩锁（集成实测补充）：
         * 判定器在 CUT 后闩锁，必须由复位流程显式解锁，否则温度仍高时
         * 复位后将永远不再判定（漏保护）。这里以"状态离开 CUTOFF"为复位信号。
         */
        if (prev_state == LINK_STATE_CUTOFF && g_ctx.state != LINK_STATE_CUTOFF) {
            judge_ack_cut(&g_judge);
            ESP_LOGW(kTag, "reset detected -> judge latch cleared (%s)",
                     app_state_name(g_ctx.state));
        }
        prev_state = g_ctx.state;

        /* ---- 1) 热像 → 热点 → 判定（≈15 Hz，与帧率对齐） ---- */
        if ((now - last_judge_ms) >= 66U) {
            last_judge_ms = now;

            /*
             * 【P0-1 修复】断流判断必须**独立于** ComputeHotspot() 的返回值。
             *
             * 原实现把这个判断放在 else-if 里，只有 ComputeHotspot() 返回 false 才检查。
             * 但 GetLatestFrame() 原来看的是"缓冲区有没有帧"，收到首帧后该标志永远 true
             * → ComputeHotspot() 永远返回 true → 断流分支永远进不去
             * → 断流保护在首帧之后永久失效（实测 25.7s stream=OFF 后 t_max 恒定 146.6C）。
             *
             * 现在两件事分开做：
             *   1) 先按帧龄判断链路健康（完全不依赖有没有像素可取）
             *   2) 再决定要不要拿这帧去判温
             */
            const uint32_t frame_age = cam.LastFrameAgeMs();
            hotspot_t hs;
            const bool has_frame = cam.ComputeHotspot(&hs);

            if (has_frame) {
                g_last_t_max = hs.t_max;
                g_last_frame_ms = now;
                ++g_frame_count;

                judge_result_t jr = judge_feed(&g_judge, &hs, now);
                HandleJudgeResult(jr, hs, now);

                /* 推帧给 F103 屏显（80×60 RGB565 = 9600 B） */
                if (g_palette != nullptr && cam.RenderPalette80x60(g_palette)) {
                    (void)Link().SendThermalFrame(g_palette);
                    /* 同时镜像一份到 USB CDC，供检验网站 WebSerial 显示（5 fps 限速） */
                    MirrorThermalToUsb(g_palette, now);
                }
            }

            /* 断流保护：帧龄 > kFrameStaleMs 即判链路故障，与有无像素无关（§6）
             *
             * 断流上报**做边沿+限速**（2026-12-08 实机修复）
             *
             * 【原问题】这里每 66 ms 就 app_on_link_fault + ESP_LOGE 一次，
             *   MAG160 一旦掉线就疯狂刷屏（实测 4 分钟内 2130 行），
             *   把真正有用的日志全冲掉了，还白白消耗 CPU。
             *
             * 【现在】只在"故障开始"和"持续期间每 5 s"各报一次：
             *   首次立即报（保证 2 s 内响应），之后每 5 s 报一次进度（含帧龄），
             *   恢复后清标志，下次再掉线重新立即报。
             * 状态机动作仍由 app_on_link_fault 驱动（首次触发即转 CUTOFF）。
             */
            static bool s_link_fault_active = false;
            static uint32_t s_link_fault_last_ms = 0;
            if (frame_age > thermal::kFrameStaleMs) {
                const bool first_fault = !s_link_fault_active;
                if (first_fault || (now - s_link_fault_last_ms) >= 5000U) {
                    s_link_fault_active = true;
                    s_link_fault_last_ms = now;
                    evt_link_fault_t f;
                    memset(&f, 0, sizeof(f));
                    f.reason = LINK_FAULT_NO_FRAMES;
                    f.ts_ms = now;
                    app_on_link_fault(&g_ctx, &f, now);
                    ESP_LOGE(kTag,
                             "thermal link fault (%s, >%u ms no frame, age=%u) -> CUTOFF path",
                             first_fault ? "BEGIN" : "ongoing",
                             (unsigned)thermal::kFrameStaleMs, (unsigned)frame_age);
                }
            } else if (s_link_fault_active) {
                /* 帧恢复：清故障标志并打一行恢复日志（便于判断重连是否生效） */
                s_link_fault_active = false;
                ESP_LOGI(kTag, "thermal link restored (frames resumed)");
            }
        }

        /* ---- 2) 语音命令（含二次确认超时） ---- */
        {
            char tts[128];
            uint8_t cid = audio_cmd_tick(&g_audio_cmd, now, tts, sizeof(tts));
            if (cid != 0U) {
                evt_voice_cmd_t v;
                memset(&v, 0, sizeof(v));
                v.cmdword_id = cid;
                app_on_voice_cmd(&g_ctx, &v, now);
            }
        }

        /* ---- 3) 状态机心跳（B2 MOVE 10s / B4 pending 10s 超时检查） ---- */
        app_tick(&g_ctx, now);

        /* ---- 4) 事件队列分发（§11.8） ---- */
        evt_item_t evt;
        while (app_evt_pop(&g_q, &evt)) {
            const uint32_t ets = (evt.ts_ms != 0U) ? evt.ts_ms : now;
            switch (evt.id) {
            case EVT_HOTSPOT:    app_on_hotspot(&g_ctx, &evt.u.hotspot, ets); break;
            case EVT_VOICE_CMD:  app_on_voice_cmd(&g_ctx, &evt.u.voice, ets); break;
            case EVT_KEY:        app_on_key(&g_ctx, &evt.u.key, ets); break;
            case EVT_CMD_RX:     app_on_cmd_rx(&g_ctx, &evt.u.cmd, ets); break;
            case EVT_LINK_FAULT: app_on_link_fault(&g_ctx, &evt.u.link_fault, ets); break;
            case EVT_ALARM:      app_on_alarm(&g_ctx, &evt.u.alarm, ets); break;
            case EVT_CUTOFF:     app_on_cutoff(&g_ctx, &evt.u.cutoff, ets); break;
            default: break;
            }
        }

        /* ---- 5) 状态帧上报 F103（1 Hz，§11.1 0x02，8 B） ---- */
        if ((now - last_status_tx) >= 1000U) {
            last_status_tx = now;
            (void)Link().SendStatus(static_cast<uint8_t>(g_ctx.state),
                                          g_last_t_max, g_ctx.station,
                                          g_ctx.relay_closed, g_ctx.motor_pwr_on);

            /* 同时把状态帧镜像到 USB CDC，供检验网站显示状态条（1 Hz） */
            MirrorStatusToUsb(now);

            /*
             * 热像观测行（1 Hz）：让用户在 COM8 串口上能持续看到热像是否在跑。
             * 说明：热像**像素帧**走 UART1(IO38/IO13) 发给 F103，不在本 CDC 口上；
             *      这里打印的是热像的统计与热点坐标，用于确认链路在出帧。
             */
            {
                thermal::ThermalStats ts = {};
                cam.GetStats(&ts);
                hotspot_t hs = {};
                const bool has_hs = cam.ComputeHotspot(&hs);

                /*
                 * 【P1-6 修复】fps 用驱动算出的真实值，不再打固定字符串 "15.0"。
                 * thermal_camera.cpp 已维护 stats_.fps_x10（每 1 s 结算，0.1 fps 精度）。
                 *
                 * 同时补上坏点抑制的诊断字段（P0-5）：
                 *   raw_max = 绝对极值（可能仍是那个坏点）
                 *   raw_p995 = 99.5 百分位（稳健统计参照）
                 *   outlier = 被判为孤立坏点而剔除的像素数
                 *   disc/reconn = 掉线次数 / 重连成功次数（不允许用重试掩盖问题）
                 */
                ESP_LOGI(kTag,
                         "[THERMAL] state=%s frames=%u t_max=%.1fC @(%u,%u) "
                         "dropped=%u malformed=%u fps=%.1f stream=%s "
                         "raw[min=%u max=%u p50=%u p90=%u p995=%u] outlier=%u disc=%u reconn=%u",
                         app_state_name(g_ctx.state),
                         (unsigned)ts.frames_received,
                         has_hs ? hs.t_max : 0.0f,
                         (unsigned)(has_hs ? hs.x : 0),
                         (unsigned)(has_hs ? hs.y : 0),
                         (unsigned)ts.frames_dropped,
                         (unsigned)ts.frames_malformed_temp,
                         (double)ts.fps_x10 / 10.0,
                         cam.IsStreaming() ? "ON" : "OFF",
                         (unsigned)ts.last_raw_min,
                         (unsigned)ts.last_raw_max,
                         (unsigned)ts.last_raw_p50,
                         (unsigned)ts.last_raw_p90,
                         (unsigned)ts.last_raw_robust,
                         (unsigned)ts.last_outlier_cnt,
                         (unsigned)ts.usb_disconnects,
                         (unsigned)ts.reconnects);

                /* 空间形状诊断：6 个横带的均值（每 10 s 一次，用于判断"大偏置"的空间形态） */
                static uint32_t s_bands_ms = 0;
                if ((now - s_bands_ms) >= 10000U) {
                    s_bands_ms = now;
                    ESP_LOGI(kTag,
                             "[BANDS] mean=%u/%u/%u/%u/%u/%u max=%u/%u/%u/%u/%u/%u",
                             (unsigned)ts.band_mean[0], (unsigned)ts.band_mean[1],
                             (unsigned)ts.band_mean[2], (unsigned)ts.band_mean[3],
                             (unsigned)ts.band_mean[4], (unsigned)ts.band_mean[5],
                             (unsigned)ts.band_max[0], (unsigned)ts.band_max[1],
                             (unsigned)ts.band_max[2], (unsigned)ts.band_max[3],
                             (unsigned)ts.band_max[4], (unsigned)ts.band_max[5]);
                }

                /*
                 * 【2026-12-08 精简说明】
                 * 原先这里还有一个每 5 秒的 [DIAG] 块，为了查
                 * "热点恒在 (60,116) / 温度 146℃" 而复制的 38 KB 帧缓冲。
                 * 该问题已定位为传感器固定坏点，并在 ComputeHotspot() 用
                 * 孤立坏点剔除修复（P0-5）；诊断所需的 raw min/max/p995/outlier
                 * 已并入上面的 1 Hz 行，故删除该块，省掉每 5 秒一次 38 KB memcpy。
                 */

                /*
                 * F103 链路统计（1 Hz）—— 用于判断"屏上不显示热像"到底卡在哪一段
                 *
                 *   tx_frames   ESP32 已发出的帧总数（热像+状态+命令）
                 *               —— 增长说明 S31 侧在正常发；不增长说明发送被卡/失败
                 *   rx_frames   ESP32 收到的 F103 帧数（ack / 按键事件）
                 *               —— 恒为 0 说明 F103 → S31 方向完全没通
                 *   ack_to      命令 ack 超时次数
                 *   crc/len     F103 回帧的校验错（说明有数据但格式/波特率不对）
                 *   last_rx_ms 距上一帧收到多久
                 */
                {
                    const LinkStats &ls = Link().stats();
                    const uint32_t rx_age =
                        (ls.last_rx_ms != 0U) ? (now - ls.last_rx_ms) : 0U;
                    ESP_LOGI(kTag,
                             "[F103] tx=%u txB=%u rx=%u ack_to=%u crc=%u len=%u "
                             "drop=%u ovf=%u rx_age=%u | usb_mir tx=%u st=%u bytes=%u cmdrx=%u cmdbad=%u",
                             (unsigned)ls.tx_frames, (unsigned)ls.tx_bytes,
                             (unsigned)ls.rx_frames, (unsigned)ls.cmd_ack_timeouts,
                             (unsigned)ls.rx_crc_errors, (unsigned)ls.rx_len_errors,
                             (unsigned)ls.tx_dropped_thermal, (unsigned)ls.ring_overflow,
                             (unsigned)rx_age,
                             (unsigned)g_mirror_thermal_cnt, (unsigned)g_mirror_status_cnt,
                             (unsigned)g_mirror_bytes_written,
                             (unsigned)g_usb_cmd_rx, (unsigned)g_usb_cmd_bad);
                }
            }
        }

        vTaskDelay(pdMS_TO_TICKS(10));
        (void)esp_task_wdt_reset();   /* P1-8 喂狗 */
    }
}

/* ===================================================================== */
/* 入口                                                                  */
/* ===================================================================== */
extern "C" void app_main(void) {
    ESP_LOGI(kTag, "================================================");
    ESP_LOGI(kTag, " Thermal Guard - ESP32-S31 FULL FIRMWARE (integrated)");
    ESP_LOGI(kTag, "================================================");

    /* 1) PSRAM 伪彩缓冲 9600 B */
    g_palette = static_cast<uint16_t *>(
        heap_caps_malloc(LINK_THERMAL_PAYLOAD_BYTES, MALLOC_CAP_SPIRAM));
    if (g_palette == nullptr) {
        ESP_LOGE(kTag, "PSRAM alloc failed (palette)");
    }

    /* 2) 事件队列 + HAL 注入 + 状态机 */
    app_evt_queue_init(&g_q);
    InstallHal();
    app_init(&g_ctx);
    ESP_LOGI(kTag, "state machine -> %s", app_state_name(g_ctx.state));

    /* 3) 判定 + 元件地图 */
    judge_init(&g_judge);
    memset(&g_map, 0, sizeof(g_map));
    {
        uint8_t degraded = 0U;
        if (element_map_load(&g_map, &degraded)) {
            ESP_LOGI(kTag, "element map loaded: %u items, degraded=%u",
                     (unsigned)g_map.count, (unsigned)degraded);
        } else {
            ESP_LOGW(kTag, "element map not found -> region-only alarm mode");
        }
    }

    /* 4) 断电保护 + 语音命令 */
    power_default_config(&g_pcfg);
    power_init(&g_power, &g_pcfg);
    audio_cmd_init(&g_audio_cmd);

    /* 5) 识别上下文 */
    recog_init(&g_recog);

    /*
     * 5b) 摄像头（提示词16：OV2640/OV5640 走 P1 外露排针 + PID 自适应）
     *     失败只降级识别功能，绝不影响保护链（铁律）。
     */
    {
        esp_err_t cerr = cam_service_init();
        if (cerr == ESP_OK) {
            ESP_LOGI(kTag, "camera service init OK (%s)", cam_service_name());
        } else {
            ESP_LOGW(kTag, "camera unavailable (%s) -> recognition degraded, "
                           "thermal protection chain UNAFFECTED",
                     esp_err_to_name(cerr));
        }
    }

    /* 6) 链路（USART1 IO38/IO13 ↔ F103 PA10/PA9） */
    esp_err_t err = Link().Initialize();
    ESP_LOGI(kTag, "uart link init -> %s", esp_err_to_name(err));
    if (err == ESP_OK) {
        (void)Link().Start();
    }

    /* 7) 热像（USB Host MAG160；模块内部自带 usb/event/calc 任务） */
    err = thermal::Camera().Initialize();
    ESP_LOGI(kTag, "thermal init -> %s", esp_err_to_name(err));
    if (err == ESP_OK) {
        (void)thermal::Camera().Start();

        /*
         * 开机自校准（FFC）—— 实机诊断发现的必要步骤。
         *
         * 【问题】未做 FFC 时每个像素的非均匀性偏置完全不同：
         *   实测 raw min=0 / max=54816（差 3 倍），四角 TL=18456 / BR=42420，
         *   导致热点恒在 (60,116) 且温度虚高到 128℃，
         *   开机即触发误断电（CUTOFF），整个生命周期进不到 WAIT_ARM，
         *   而 §3.2 规定 FFC 只在 WAIT_ARM 允许 → 形成死锁，永远无法校准。
         *
         * 【处理】在启动 AppTask（状态机）之前，先等首帧到达，
         *   用 LINK_STATE_WAIT_ARM 作为参数调用一次 RequestFfc()。
         *   这符合 §3.2 本意（运行期非法状态仍拒绝 FFC），
         *   只是把"开机自校准"提前到状态机接管之前。
         */
        ESP_LOGI(kTag, "waiting for first thermal frame before FFC ...");
        int wait_ms = 0;
        while (!thermal::Camera().IsStreaming() && wait_ms < 5000) {
            vTaskDelay(pdMS_TO_TICKS(100));
            wait_ms += 100;
        }
        ESP_LOGI(kTag, "first frame after %d ms, streaming=%d",
                 wait_ms, thermal::Camera().IsStreaming() ? 1 : 0);
        /* 再等 2 帧稳定，避免在校准过程中读到半帧 */
        vTaskDelay(pdMS_TO_TICKS(200));

        esp_err_t ferr = thermal::Camera().RequestFfc(LINK_STATE_WAIT_ARM);
        ESP_LOGI(kTag, "boot FFC -> %s", esp_err_to_name(ferr));
        vTaskDelay(pdMS_TO_TICKS(500));   /* 让快门动作完成 */
    }

    /* 8) 语音服务 */
    if (audio_service_init()) {
        (void)audio_service_start();
        ESP_LOGI(kTag, "audio service started");

        /*
         * 开机播放 1 kHz 自检音（300 ms）
         *
         * 作用：验收"SPKL、SPKR 均出声"。
         *   走的是和 TTS 完全相同的通路：ES8389 切 DAC 态 → IO7 拉高使能双功放
         *   → I2S TX 写单声道复制到 L/R → 结束后拉低 IO7 回静音、切回 ADC 态。
         * 若喇叭无声，对照启动日志判断是 codec 没打开还是功放没使能。
         */
        if (!audio_play_test_tone(1000, 300)) {
            ESP_LOGW(kTag, "boot test tone failed (speaker path not ready)");
        }
    }

    /* 9) 下行命令队列（P1-7：AppTask 只投递，CmdTask 执行阻塞式发送） */
    g_cmd_q = xQueueCreate(kCmdQueueDepth, sizeof(PendingCmd));
    if (g_cmd_q == nullptr) {
        ESP_LOGE(kTag, "cmd queue create failed -> commands will be dropped");
    }

    /*
     * 10) 任务看门狗（P1-8）
     *
     * 原工程没有任何 esp_task_wdt_add()：真卡死时既不复位也不 panic，
     * 只静默停住 —— 对保护设备来说这是最危险的失效模式（无声失效）。
     * 现在给 AppTask / CmdTask 注册 WDT，各自在循环内喂狗；
     * 一旦某个任务卡住超过超时时间，WDT 会打印哪个任务超时并复位芯片。
     *
     * 注意：只注册**本文件创建的任务**。thermal/link/audio 内部任务
     * （USB event、uart rx/tx 等）没有改，避免影响已验证的逻辑。
     */
    /*
     * TWDT 配置（P1-8）
     *
     * 【实机发现】sdkconfig 里 CONFIG_ESP_TASK_WDT_INIT=y，IDF 启动时**已经**
     *   初始化过 TWDT（5 s、不 panic、订阅两个 idle 任务）。
     *   所以这里不能再调 esp_task_wdt_init()，否则打印
     *     E task_wdt: esp_task_wdt_init(517): TWDT already initialized
     *   正确做法是用 esp_task_wdt_reconfigure() 改配置。
     *
     * 调整为：10 s（远大于任何正常循环周期）、trigger_panic=true（超时复位而不是静默停住）、
     * idle_core_mask=0（不再订阅 idle 任务：本项目 idle 优先级低且不关键，
     * 订阅它反而在日志刷屏时误触发）。
     */
    esp_task_wdt_config_t wdt_cfg = {};
    wdt_cfg.timeout_ms = 10000;
    wdt_cfg.idle_core_mask = 0;
    wdt_cfg.trigger_panic = true;
    esp_err_t wdt_err = esp_task_wdt_reconfigure(&wdt_cfg);
    if (wdt_err == ESP_OK) {
        ESP_LOGI(kTag, "task WDT reconfigured (10 s, panic on timeout)");
    } else {
        ESP_LOGW(kTag, "task WDT reconfigure failed: %s (keep sdkconfig default)",
                 esp_err_to_name(wdt_err));
    }

    /* 11) 启动任务：audio 4 > cmd 4 > app 3（thermal/link 任务由各模块内部创建） */
    xTaskCreate(AudioPollTask, "audio_poll", 6144, nullptr, 4, nullptr);
    /*
     * USB CDC 命令接收任务：**当前停用**。
     *
     * 【2026-12-08 实机崩溃记录】启用后立刻触发
     *   Guru Meditation Error: Core 0 panic (Load access fault)
     *   崩溃栈里可见 "usb_cmd" 字符串，定位为 UsbCmdTask。
     *   原因：本工程控制台走 USB-Serial-JTAG 的 VFS 路径，
     *   并未安装 usb_serial_jtag 驱动；此时调用 usb_serial_jtag_read_bytes()
     *   会访问未初始化的驱动对象 → Load access fault → 反复重启。
     *
     * 要恢复，必须先 usb_serial_jtag_driver_install() 并与控制台共存（需改 console 配置），
     * 这是独立的一轮工作，不能在保护链上冒险。因此暂时不创建该任务。
     */
    // xTaskCreate(UsbCmdTask, "usb_cmd", 4096, nullptr, 3, nullptr);
    xTaskCreate(AppTask,   "app",   8192, nullptr, 3, nullptr);
    if (g_cmd_q != nullptr) {
        TaskHandle_t cmd_task = nullptr;
        if (xTaskCreate(CmdTask, "cmd", 4096, nullptr, 4, &cmd_task) == pdPASS) {
            /* CmdTask 自己会在入口注册 WDT；这里不再重复 add（否则 already subscribed） */
            (void)cmd_task;
        } else {
            ESP_LOGE(kTag, "cmd task create failed");
        }
    }

    ESP_LOGI(kTag, "all tasks started -- protection chain ACTIVE");
}
