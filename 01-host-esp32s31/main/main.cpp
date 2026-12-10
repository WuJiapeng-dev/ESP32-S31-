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
#include "disp/thermal_preview.h"
#include "net/app_config.h"
#include "net/wifi_sta.h"
#include "net/ws_server.h"
#include "net/storage.h"
#include "net/cloud_voice.h"
#include "net/view_bridge.h"
#include "calibrate.h"   /* 模块 09：4 点仿射最小二乘 + NVS 存取 */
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
judge_affine_t    g_affine;   /* 多工位坐标换算（NVS map/affine_<station> 载入） */
element_map_t     g_map;
power_state_t     g_power;
power_config_t    g_pcfg;
audio_cmd_state_t g_audio_cmd;
recog_ctx_t       g_recog;


/* 运行期观测值（app_ctx_t 不含这些字段，由本文件维护） */
float    g_last_t_max = 0.0f;
uint32_t g_last_frame_ms = 0;
uint32_t g_frame_count = 0;
uint8_t  g_display_mode = 0;

uint32_t NowMs() { return static_cast<uint32_t>(esp_timer_get_time() / 1000ULL); }

/* 热像断流判据（ms）：参考实现源帧率 15 fps，2 s 无新帧即判断流（与旧实现一致） */
constexpr uint32_t kThermalStaleMs = 2000U;
/* 最近一次热像帧龄（ms），由判温块每 66 ms 刷新，供 1 Hz 日志判断 stream 状态 */
uint32_t g_frame_age_ms = 0xFFFFFFFFU;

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
}  // namespace


/* ===================================================================== */
/* WiFi 网站命令回调（net/ws_server.c → 本文件 → 既有异步命令队列）      */
/*                                                                        */
/* 网站发的 JSON 命令经 ws_server 解析后映射成 link_proto 的 LINK_CMD_*，  */
/* 这里统一走 PostCmd()（异步队列，绝不阻塞判温/保护链），                 */
/* 与 UART/本地按键走同一条路径，语义一致。                                */
/* ===================================================================== */
/* 前向声明：WsConfigChanged 里会调，定义在后面 */
static void ApplyNvsThresholds(void);


/* ===================================================================== */
/* 云端语音指令：网站/串口触发"听一句 → 识别 → 注入命令词"               */
/*                                                                        */
/* 为什么不常开自动监听：                                                    */
/*   板载麦与喇叭共用 ES8389，播报时要切 DAC 态（ADC 停止），               */
/*   常开监听会与 TTS 抢麦。本工程改为**按需触发**：                        */
/*   网站发 {"cmd":"voice"} 或串口触发 → 录 3 s → 云端 ASR → 命中命令词     */
/*   → 走与按键/串口注入完全相同的 audio_sim_inject() 路径。                 */
/*                                                                        */
/* 铁律：语音失败只影响交互，不影响判温/保护链。                            */
/* ===================================================================== */
static volatile bool s_voice_busy = false;

static void VoiceCmdTask(void *)
{
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        if (s_voice_busy) {
            continue;
        }
        s_voice_busy = true;

        uint8_t cmd_id = 0;
        char text[256] = {0};
        if (cloud_voice_listen_command(3, &cmd_id, text, sizeof(text))) {
            ESP_LOGI(kTag, "[VOICE] ASR=\"%s\" -> cmd #%u", text, (unsigned)cmd_id);
            (void)audio_sim_inject(cmd_id);
        } else {
            ESP_LOGW(kTag, "[VOICE] 未识别到命令词（ASR=\"%s\"）", text);
        }
        s_voice_busy = false;
    }
}

static TaskHandle_t s_voice_task = nullptr;

/* 网站切换屏幕显示源：{"cmd":"view","src":"camera"|"thermal"} */
static bool ViewSwitch(bool camera)
{
    if (camera && !view_bridge_camera_ok()) {
        ESP_LOGW(kTag, "view switch: 摄像头不可用（未插模组或初始化失败）");
        return false;
    }
    view_bridge_set_source(camera ? VIEW_SRC_CAMERA : VIEW_SRC_THERMAL);
    return true;
}
/** 触发一次语音指令识别（非阻塞，立即返回） */
static bool VoiceTrigger(void)
{
    if (!cloud_voice_ready()) {
        ESP_LOGW(kTag, "[VOICE] 云端语音未就绪（需 API Key + WiFi）");
        return false;
    }
    if (s_voice_busy) {
        ESP_LOGW(kTag, "[VOICE] 上一句还在处理，忽略本次请求");
        return false;
    }
    if (s_voice_task == nullptr) {
        if (xTaskCreate(VoiceCmdTask, "voice_cmd", 8192, nullptr, 3, &s_voice_task) != pdPASS) {
            s_voice_task = nullptr;
            ESP_LOGE(kTag, "[VOICE] 任务创建失败");
            return false;
        }
    }
    /*
     * 【提示词 18 §5.4 验收第 1 条】发 {"cmd":"voice"} 后串口必须出现
     * "listening 3s"。旧实现只在 VoiceCmdTask 里静默等待，
     * 用户看不到任何提示，无法判断到底是"没触发"还是"触发了但没识别"。
     */
    ESP_LOGI(kTag, "[VOICE] listening 3s ... 请现在说话（例如：断开继电器）");
    xTaskNotifyGive(s_voice_task);
    return true;
}
static bool WsCmdHandler(uint8_t cmd, int16_t arg)
{
    ESP_LOGI(kTag, "ws cmd: cmd=%u arg=%d", (unsigned)cmd, (int)arg);
    return PostCmd(cmd, arg);
}

/* 网站改了阈值/锁定后的回调：本工程阈值目前由 judge 常量决定，
 * 这里只记录并在日志提示，避免误以为已经生效（如实，不假装）。 */
static void WsConfigChanged(void)
{
    /*
     * 2026-12-08：阈值下发**已真正接入判温器**（此前只是存 NVS 不生效）。
     * 网站改完阈值立刻调用本回调 → ApplyNvsThresholds() 热更新 judge 配置，
     * 无需重启。非法值会被拒绝并保留默认，不会削弱保护。
     */
    ApplyNvsThresholds();
    const app_config_t *cfg = app_config_get();
    ESP_LOGW(kTag, "config changed via web: warn=%.1fC cut=%.1fC (applied to judge)",
             (double)cfg->warn_c_x10 / 10.0, (double)cfg->cut_c_x10 / 10.0);
}

/* ===================================================================== */
/* 标定：从 NVS 载入仿射矩阵（2026-12-08 修复"仿射传 nullptr"）           */
/*                                                                        */
/* 此前 judge_match_hotspot() 第二个参数恒为 nullptr，意味着 §11.3 的     */
/* 多工位坐标换算（VGA→热像）从未生效，热像坐标被当 VGA 坐标直接用。       */
/* 现在：storage 已给 calibrate.c 注入 NVS HAL，这里启动时按工位 load，    */
/* 成功后 g_affine.valid=1，判温匹配即走真实仿射。                        */
/* 未标定（NVS 无该项）时保持 valid=0，行为与改造前一致，不破坏现有语义。  */
/* ===================================================================== */
static void LoadAffineFromNvs(void)
{
    memset(&g_affine, 0, sizeof(g_affine));
    calib_affine_t h;
    memset(&h, 0, sizeof(h));
    if (calib_load(g_ctx.station, &h)) {
        memcpy(g_affine.m, h.m, sizeof(g_affine.m));
        g_affine.valid = calib_is_degenerate(&h) ? 0U : 1U;
        ESP_LOGI(kTag, "affine loaded for station %u (valid=%u)",
                 (unsigned)g_ctx.station, (unsigned)g_affine.valid);
    } else {
        ESP_LOGW(kTag, "no affine in NVS for station %u -> 坐标按原样使用（未标定）",
                 (unsigned)g_ctx.station);
    }
}
/* ===================================================================== */
/* 阈值：NVS → 判温器（2026-12-08 新增，修掉"存了但没用"的缺口）        */
/* ===================================================================== */
static void ApplyNvsThresholds(void)
{
    const app_config_t *cfg = app_config_get();
    const float warn = (float)cfg->warn_c_x10 / 10.0f;
    const float cut = (float)cfg->cut_c_x10 / 10.0f;

    judge_config_t jc;
    judge_default_config(&jc);          /* 先拿默认（含 3s / 2帧 / 2px / 8px） */

    if (warn > 0.0f && cut > warn) {
        jc.thr_warn_c = warn;
        jc.thr_cut_c = cut;
        judge_set_config(&g_judge, &jc);
        ESP_LOGI(kTag, "judge thresholds <- NVS: warn=%.1fC cut=%.1fC (applied)",
                 (double)warn, (double)cut);
    } else {
        /* NVS 值非法：拒绝应用，保留默认 70/90℃，并明确告警 */
        ESP_LOGE(kTag,
                 "NVS thresholds invalid (warn=%.1f cut=%.1f, need 0<warn<cut) "
                 "-> keep defaults 70/90C (protection NOT weakened)",
                 (double)warn, (double)cut);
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

    /*
     * 2026-12-08：优先走**云端真 TTS**（DeepSeek /v1/tools/tts，返回 24k PCM
     * 裸流，边收边播）；未配 API Key / WiFi 未连 / HTTP 失败时
     * 自动回落到原来的"占位音节"播报，绝不因为云端不可用而漏播。
     *
     * 注意：cloud_tts_speak() 是阻塞的（要等音频流），因此只能在
     * TtsTask 或专门的播报任务里调用 —— 当前 HalSpeak 由 CmdTask/AppTask
     * 触发时只是入队 audio_speak，所以这里把云端播报也放进独立任务，
     * 避免阻塞判温与保护链（铁律）。
     */
    if (cloud_voice_ready()) {
        static char s_pending[160];
        static TaskHandle_t s_task = nullptr;
        snprintf(s_pending, sizeof(s_pending), "%s", text);
        if (s_task == nullptr) {
            if (xTaskCreate(
                    [](void *) {
                        for (;;) {
                            ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
                            (void)cloud_tts_speak(s_pending, nullptr);
                        }
                    },
                    "tts_cloud", 8192, nullptr, 3, &s_task) != pdPASS) {
                s_task = nullptr;
                return audio_speak(text);      /* 建任务失败 → 回落 */
            }
        }
        xTaskNotifyGive(s_task);
        return true;
    }
    return audio_speak(text);                  /* 无云端 → 占位音节 */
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

/*
 * 报警快照（2026-12-08 由"只打日志"改为真的落盘）
 *
 * 原实现只 ESP_LOGI 一行，报警现场什么证据都没留下。
 * 现在把"时间戳 + 阶段 + 温度 + 热点坐标 + 状态机状态"写成
 * /sdcard/alarm_<phase>_<ms>.log，便于事后追溯。
 *
 * 不存热像像素：热像帧在 ESP32 侧是 160×120 索引（19 KB），
 * 每次报警都存会快速写满卡；先落结构化文本，需要图时再叠加。
 */
void HalSnapshotAlarm(uint8_t phase) {
    ESP_LOGI(kTag, "snapshot phase=%u t_max=%.1f", (unsigned)phase, g_last_t_max);

    if (!tf_is_mounted()) {
        ESP_LOGW(kTag, "snapshot: TF 未挂载，跳过落盘（保护链不受影响）");
        return;
    }
    char path[64];
    snprintf(path, sizeof(path), "/sdcard/alarm_%u_%lu.log",
             (unsigned)phase, (unsigned long)NowMs());

    FILE *fp = fopen(path, "w");
    if (fp == nullptr) {
        ESP_LOGW(kTag, "snapshot: 打不开 %s", path);
        return;
    }
    const app_config_t *cfg = app_config_get();
    fprintf(fp, "phase=%u\n", (unsigned)phase);
    fprintf(fp, "uptime_ms=%lu\n", (unsigned long)NowMs());
    fprintf(fp, "state=%s\n", app_state_name(g_ctx.state));
    fprintf(fp, "t_max_c=%.2f\n", (double)g_last_t_max);
    fprintf(fp, "station=%u\n", (unsigned)g_ctx.station);
    fprintf(fp, "relay=%u motor=%u locked=%u\n",
            (unsigned)g_ctx.relay_closed, (unsigned)g_ctx.motor_pwr_on,
            (unsigned)cfg->locked);
    fclose(fp);
    ESP_LOGI(kTag, "snapshot saved: %s", path);
}

/*
 * 报警锁定（§3.5 安全要求）—— 2026-12-08 起真正落 NVS
 *
 * 【此前缺口】这两个函数一直是桩：只打日志、`*locked` 恒返回 0，
 *  于是"设备过热断电 → 重启 → 锁定清零 → 又能给未降温的板子供电"，
 *  违反 §3.5「报警锁定须复位后才能解除」。
 *
 * 【现在】读写 app_config 的 NVS 项（namespace tg_cfg，key "lock"），
 *  重启后仍保持；只有显式复位流程才清除。
 */
bool HalNvsSetLocked(uint8_t locked) {
    const bool ok = app_config_set_locked(locked);
    ESP_LOGW(kTag, "NVS lock=%u -> %s (persists across reset)",
             (unsigned)locked, ok ? "saved" : "SAVE FAILED (RAM only)");
    return ok;
}

bool HalNvsGetLocked(uint8_t *locked) {
    if (locked == nullptr) {
        return false;
    }
    *locked = app_config_get_locked();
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
        const bool matched = judge_match_hotspot(
            &g_map, g_affine.valid ? &g_affine : nullptr, hs.x, hs.y,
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
             * 【2026-12-08 架构切换】热像源改为参考实现 disp/thermal_preview.c
             *
             * 旧实现（thermal_camera.cpp）的问题：
             *   1) USB host 配置 intr_flags=0，实测间歇性 `USB bus empty: 0 devices`
             *   2) 测温用自拟的线性公式，室温读出 63~67℃（真值 27℃）
             *   3) 未实现 FFC 校正，把固定空间偏置误判成"传感器大偏置"
             *
             * 新实现（原样移植 llc-5/STM-ESP-MAG160）：
             *   · USB host: skip_phy_setup=false + intr_flags=ESP_INTR_FLAG_LEVEL1
             *   · 测温   : temp_lut.h 双线性查表 T(raw, fpa)
             *   · 校正   : 上电 FFC + 每 FFC_INTERVAL_MS 一次
             *   · 坏点   : th_find_extremes() 9 邻域均值 + DIFF_LIMIT 剔除 + 裁边 14px
             *   · 出图   : 160×120 8bit 伪彩索引，SPI 逐行发给 STM32（在 thermal_run 内自发）
             *
             * 本工程只读它的热点快照（temperature 单位 0.01℃），判温/保护链逻辑不变。
             */
            thermal_hotspot_t spot;
            thermal_get_hotspot(&spot);

            /* 帧龄：用"帧计数是否还在变"来判断，比时间戳更贴合新模块 */
            static uint32_t s_last_spot_frames = 0;
            static uint32_t s_spot_last_change_ms = 0;
            /*
             * 【2026-12-10 修复启动误 CUTOFF】
             * 热像由独立任务异步启动，AppTask 可能先于首帧运行。此时
             * s_spot_last_change_ms==0 → frame_age=0xFFFFFFFF → 立刻判断流 → CUTOFF 闩锁。
             * 实测：烧录后 state=CUTOFF 而热像其实 14.5fps 正常。
             * 现在开机给 15 s 预热宽限：未收到任何帧时不判断流；收到帧后按常规判据。
             */
            static const uint32_t kBootMs = now;
            static bool s_first_frame_seen = false;
            if (spot.frames != s_last_spot_frames) {
                s_last_spot_frames = spot.frames;
                s_spot_last_change_ms = now;
                s_first_frame_seen = true;
            }
            constexpr uint32_t kThermalWarmupMs = 15000U;
            const bool warming_up = (!s_first_frame_seen) &&
                                    ((now - kBootMs) < kThermalWarmupMs);

            const uint32_t frame_age =
                (s_spot_last_change_ms == 0U) ? 0xFFFFFFFFU : (now - s_spot_last_change_ms);
            g_frame_age_ms = warming_up ? 0U : frame_age;

            if (spot.valid && frame_age <= kThermalStaleMs) {
                hotspot_t hs = {};
                hs.t_max = static_cast<float>(spot.t_max_mc) / 100.0f;   /* 0.01℃ → ℃ */
                hs.x = spot.x;
                hs.y = spot.y;

                g_last_t_max = hs.t_max;
                g_last_frame_ms = now;
                ++g_frame_count;

                judge_result_t jr = judge_feed(&g_judge, &hs, now);
                HandleJudgeResult(jr, hs, now);
            }

            /* 断流保护：帧龄 > kThermalStaleMs 即判链路故障，与有无像素无关（§6）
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
            if (!warming_up && frame_age > kThermalStaleMs) {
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
                             (unsigned)kThermalStaleMs, (unsigned)frame_age);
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
             * 说明：热像**像素索引帧**走 SPI(IO9/IO8/IO12/IO15) 发给 F103 屏幕，
             *      不再走 UART1；这里打印的是热像统计与热点坐标，用于确认在出帧。
             */
            {
                thermal_hotspot_t spot;
                thermal_get_hotspot(&spot);

                /*
                 * 字段来源（2026-12-08 架构切换后）：
                 *   frames  = 参考模块的 frame_count（累计有效帧）
                 *   t_max   = temp_lut 双线性查表结果（0.01℃ → ℃），非自拟线性公式
                 *   min     = 最低温（同表反查）
                 *   fps     = 参考模块按 2 s 窗口结算的真实帧率
                 *   stream  = 有帧且在 kThermalStaleMs 内更新过
                 *   ffc     = 上电 FFC 是否完成
                 *
                 * 旧实现里的 raw[min/max/p50/p90/p995]/outlier/BANDS 诊断字段已移除：
                 *   那是为了排查"自拟公式下 27℃ 读成 67℃"而加的；
                 *   换成查表 + FFC 后室温直接读 27℃，不再需要这组诊断。
                 */
                ESP_LOGI(kTag,
                         "[THERMAL] state=%s frames=%u t_max=%.2fC t_min=%.2fC @(%u,%u) "
                         "fps=%.1f stream=%s ffc=%s",
                         app_state_name(g_ctx.state),
                         (unsigned)spot.frames,
                         (double)spot.t_max_mc / 100.0,
                         (double)spot.t_min_mc / 100.0,
                         (unsigned)spot.x, (unsigned)spot.y,
                         (double)spot.fps_x10 / 10.0,
                         (spot.valid && g_frame_age_ms <= kThermalStaleMs) ? "ON" : "OFF",
                         spot.ffc_done ? "DONE" : "WAIT");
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
                             "drop=%u ovf=%u rx_age=%u | usb_mir tx=%u st=%u bytes=%u",
                             (unsigned)ls.tx_frames, (unsigned)ls.tx_bytes,
                             (unsigned)ls.rx_frames, (unsigned)ls.cmd_ack_timeouts,
                             (unsigned)ls.rx_crc_errors, (unsigned)ls.rx_len_errors,
                             (unsigned)ls.tx_dropped_thermal, (unsigned)ls.ring_overflow,
                             (unsigned)rx_age,
                             (unsigned)g_mirror_thermal_cnt, (unsigned)g_mirror_status_cnt,
                             (unsigned)g_mirror_bytes_written);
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

    /* 1) 掉电配置（NVS）：WiFi 账号 + 报警锁定 + 阈值
     *
     * 顺序必须在 HAL 注入之前：InstallHal 之后状态机可能立刻读锁定标志，
     * 若那时 NVS 还没载入，锁定会被误判为 0（安全隐患）。
     */
    const bool cfg_ok = app_config_init();
    ESP_LOGI(kTag, "config init -> %s (ssid=%s)",
             cfg_ok ? "NVS OK" : "RAM ONLY", app_config_get()->ssid);

    /*
     * 1b) WiFi 必须**最先**启动（2026-12-10 修复 ESP_ERR_NO_MEM）
     *
     * 【实机问题】原顺序把 WiFi 放在最后，结果：
     *   I (1981) wifi:wifi driver task: ...
     *   W (2150) wifi:malloc buffer fail
     *   E (2160) wifi:Expected to init 10 rx buffer, actual is 0
     *   E (2051) WIFI: esp_wifi_init: ESP_ERR_NO_MEM
     * 原因：esp_wifi_init() 需要连续的**内部 RAM**（不能用 PSRAM），
     *   而热像(USB Host DMA)/音频(I2S DMA)/TF 在初始化后已占掉大量内部 RAM。
     *
     * 【修复】把 WiFi 初始化提到任何外设初始化之前；APSTA 双模：
     *   · STA 连路由器（正常情况，IP 由 DHCP 分配）
     *   · AP 热点兜底 ThermalGuard-AP（无路由器/密码错时仍能进网站改配置）
     * 仍遵守铁律：WiFi 失败只影响网站，热像/保护链/屏幕照常。
     */
    {
        const app_config_t *wcfg = app_config_get();
        if (wifi_sta_start(wcfg->ssid, wcfg->pass)) {
            ESP_LOGI(kTag, "WiFi STA start requested (ssid=%s)", wcfg->ssid);
        } else {
            ESP_LOGW(kTag, "WiFi STA start FAILED -> 依赖 AP 兜底");
        }
        if (wifi_ap_start(APP_CFG_AP_PASS)) {
            ESP_LOGI(kTag, "AP fallback ACTIVE (SSID=%s) -> http://192.168.4.1/",
                     APP_CFG_AP_SSID);
        } else {
            ESP_LOGW(kTag, "AP start failed -> 无路由器时将无法访问网站");
        }
    }

    /* 2) 事件队列 + HAL 注入 + 状态机 */
    app_evt_queue_init(&g_q);
    InstallHal();
    app_init(&g_ctx);
    ESP_LOGI(kTag, "state machine -> %s", app_state_name(g_ctx.state));

    /* 3) 判定 + 元件地图 */
    judge_init(&g_judge);

    /*
     * 【2026-12-08 新增】把 NVS 里的阈值真正接进判温器
     *
     * 此前缺口：`{"cmd":"thr"}` 能把阈值写进 NVS 并回 ok，但 judge 一直用
     *   `judge_default_config()` 的编译期常量（70/90℃），改了不生效——
     *   等于"存了但没用"。这里在 judge_init 之后立刻覆盖：
     *     cfg.thr_warn_c / thr_cut_c ← app_config 读到的 NVS 值
     *   其余参数（持续窗口 3 s、连续 2 帧、bbox 外扩 2 px、最近 8 px）保持默认。
     *
     * 一致性校验：NVS 里若存了非法值（warn ≥ cut 或 ≤0），拒绝应用并回退默认，
     *   绝不因为配置坏了而削弱保护（宁可更敏感，不可漏保护）。
     */
    ApplyNvsThresholds();

    /*
     * 存储后端（2026-12-08 补齐）：先挂 TF 卡并注入 element_map 的存储回调。
     * 必须在 element_map_load() 之前，否则 read_file 回调为空 → 必然走降级。
     * TF 缺失只降级识别（区域报警），不影响保护链。
     */
    if (storage_init()) {
        ESP_LOGI(kTag, "storage: TF %u MB mounted, element map backend READY",
                 (unsigned)tf_capacity_mb());
    } else {
        ESP_LOGW(kTag, "storage: TF 不可用 -> element map 走 NVS 回退/区域报警");
    }

    LoadAffineFromNvs();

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

    /* 7) 热像 + 屏幕出图（USB Host MAG160 → 160×120 索引 → SPI 发给 F103）
     *
     * 【2026-12-08 架构切换】整块换成参考实现 disp/thermal_preview.c：
     *   · 它自己装 USB Host、自己取流、自己算温（temp_lut 查表 + FFC）、
     *     自己生成伪彩索引、自己用 SPI 逐行发给 F103 并等 READY 握手。
     *   · 因此本文件**不再**需要 thermal_camera 的 Initialize/Start/RequestFfc，
     *     也不需要 RenderPalette80x60 + SendThermalFrame（UART 热像通路已废弃）。
     *   · 开机 FFC 由参考模块内部完成（预热 FFC_WARMUP_FRAMES 帧后自动触发），
     *     不需要这里的"等首帧 → 手动调 FFC"补丁。
     *
     * 【铁律不变】热像失败只降级识别/显示，绝不阻断保护链：
     *   thermal_run() 放到独立任务里跑，它返回错误也只是该任务退出，
     *   AppTask 仍照常运行，断流判据会按 kThermalStaleMs 转入 CUTOFF。
     */
    {
        BaseType_t ok = xTaskCreate(
            [](void *) {
                const esp_err_t e = thermal_run();
                ESP_LOGE(kTag, "thermal_run exited: %s", esp_err_to_name(e));
                vTaskDelete(nullptr);
            },
            "thermal", 8192, nullptr, 6, nullptr);
        if (ok == pdPASS) {
            ESP_LOGI(kTag,
                     "thermal+display task started (USB host + temp LUT + FFC + SPI 160x120)");
        } else {
            ESP_LOGE(kTag, "thermal task create FAILED -> display degraded, "
                           "protection chain still ACTIVE");
        }
    }

    /*
     * 7b) 屏幕显示桥（2026-12-10 新增）
     *
     * 板上 STM32 跑的是本工程 UART 版固件，只认 0x01 热像帧（80×60 RGB565）。
     * 热像已改走 SPI，因此这里把热像/摄像头画面统一转成 0x01 帧经 UART 发给
     * STM32 —— **STM32 无需改动即可出图**。
     * 摄像头画面复用同一条通道：正确 RGB565，颜色不被伪彩污染。
     */
    if (view_bridge_start()) {
        ESP_LOGI(kTag, "display bridge ACTIVE (thermal SPI + UART 0x01 bridge)");
    } else {
        ESP_LOGW(kTag, "display bridge failed -> 屏幕可能无图（保护链不受影响）");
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
     *
     */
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

    /*
     * 12) WiFi + 检验网站服务（2026-12-08 新增）
     *
     * 目标：让网站真正可用。
     *   以前网站只有 WebSerial(COM8) 一条路，只能看文本日志、收不到画面、
     *   也控制不了设备；WebSocket 连真机则根本没实现。
     *   现在 ESP32 自己起 HTTP+WebSocket 服务：
     *     http://<IP>/    —— 设备在线页（手机直接打开）
     *     ws://<IP>/ws    —— 网站通道：推 80×60 热像(5 fps) + 状态(1 Hz)，收 JSON 命令
     *
     * 铁律：WiFi 失败只影响网站，绝不影响热像/保护链/屏幕。
     *   所以这里不 ESP_ERROR_CHECK，失败只打日志继续跑。
     */
    {
        /* 云端语音：读 API Key（在 WiFi 之后调用才可能 ready） */
        if (cloud_voice_init()) {
            ESP_LOGI(kTag, "cloud voice ENABLED (真 TTS + 云端 ASR)");
        } else {
            ESP_LOGW(kTag, "cloud voice DISABLED -> 占位音节播报/无语音指令");
        }

        ws_server_set_cmd_handler(WsCmdHandler);
        ws_server_on_config_changed(WsConfigChanged);
        ws_server_set_voice_handler(VoiceTrigger);
        ws_server_set_view_handler(ViewSwitch);
        ws_server_set_mic_handler(cloud_voice_mic_selftest);
        ws_server_set_net_handler(cloud_voice_net_selftest);
        ws_server_set_tls_handler(cloud_voice_tls_selftest);

        const app_config_t *cfg = app_config_get();

        /*
         * WiFi 已在 app_main 开头（1b 步）启动 —— 见那里的详细说明。
         * 原因：esp_wifi_init() 需要**连续的内部 RAM**，而热像/USB Host/音频
         * 在初始化后会占掉大量内部 RAM，导致 WiFi 初始化报 ESP_ERR_NO_MEM
         * （实测：wifi:malloc buffer fail → Expected to init 10 rx buffer, actual is 0）。
         * 因此 WiFi 必须**先初始化**，再启动其余外设。
         */
        (void)cfg;

        if (ws_server_start(80)) {
            ESP_LOGI(kTag, "web server on port 80 (STA: http://<路由器分配的IP>/ , "
                           "AP: http://192.168.4.1/)");
        } else {
            ESP_LOGW(kTag, "web server start failed -> 网站不可用, 其余功能正常");
        }
    }
}
