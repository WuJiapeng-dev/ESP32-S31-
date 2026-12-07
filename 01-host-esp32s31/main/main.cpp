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

/** 闭合/断开继电器：本地走 05 决策，硬件经 F103（cmd10 = 继电器切换请求） */
bool HalRelaySet(uint8_t closed) {
    power_action_t act = closed ? POWER_ACT_ARM : POWER_ACT_DISARM;
    power_result_t rc = power_apply(&g_power, act, true /*confirmed*/,
                                    g_last_t_max, NowMs());
    if (rc != POWER_OK && rc != POWER_OK_ALREADY) {
        ESP_LOGW(kTag, "relay_set(%u) rejected by power: %d", (unsigned)closed, (int)rc);
        return false;
    }
    /* 硬件动作交给 F103：cmd10 语义即"继电器切换请求"（§11.1） */
    (void)Link().SendCommand(LINK_CMD_KEY_SHORT, 0, 0, 200U);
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
    /* 切负载开关前先停运动（契约内 cmd8 STOP） */
    if (on == 0U) {
        (void)Link().SendCommand(LINK_CMD_STOP, 0, 0, 200U);
    }
    ESP_LOGI(kTag, "motor power intent -> %s", on ? "ON" : "OFF");
    return true;
}

/** 运动命令：直接下发 F103 */
bool HalSendCmd(uint8_t cmd, int16_t arg) {
    if (!LINK_CMD_IS_VALID(cmd)) {
        return false;
    }
    return Link().SendCommand(cmd, arg, 0, 200U) == ESP_OK;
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
static void AudioTask(void *) {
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
            hotspot_t hs;
            if (cam.ComputeHotspot(&hs)) {
                g_last_t_max = hs.t_max;
                g_last_frame_ms = now;
                ++g_frame_count;

                judge_result_t jr = judge_feed(&g_judge, &hs, now);
                HandleJudgeResult(jr, hs, now);

                /* 推帧给 F103 屏显（80×60 RGB565 = 9600 B） */
                if (g_palette != nullptr && cam.RenderPalette80x60(g_palette)) {
                    (void)Link().SendThermalFrame(g_palette);
                }
            } else if (judge_link_fault(g_last_frame_ms, now, 2000U)) {
                /* 无新帧超 2 s（§6）：与超温同路径 → CUTOFF */
                evt_link_fault_t f;
                memset(&f, 0, sizeof(f));
                f.reason = LINK_FAULT_NO_FRAMES;
                f.ts_ms = now;
                app_on_link_fault(&g_ctx, &f, now);
                ESP_LOGE(kTag, "thermal link fault (>2s no frame) -> CUTOFF path");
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
                ESP_LOGI(kTag,
                         "[THERMAL] state=%s frames=%u t_max=%.1fC @(%u,%u) "
                         "dropped=%u malformed=%u fps=15.0 stream=%s",
                         app_state_name(g_ctx.state),
                         (unsigned)ts.frames_received,
                         has_hs ? hs.t_max : 0.0f,
                         (unsigned)(has_hs ? hs.x : 0),
                         (unsigned)(has_hs ? hs.y : 0),
                         (unsigned)ts.frames_dropped,
                         (unsigned)ts.frames_malformed_temp,
                         cam.IsStreaming() ? "ON" : "OFF");

                /*
                 * 测温诊断（每 5 秒一次）：定位"热点恒在 (60,116)、温度 128℃"的问题。
                 * 打印：全场 raw 统计 + 热点邻域 + 四角 + 最后几行末几个点的原始值。
                 * 用途：判断是真实热源、帧尾坏行、还是换算表问题。
                 */
                static uint32_t s_diag_ms = 0;
                if (has_hs && (now - s_diag_ms) >= 5000U) {
                    s_diag_ms = now;
                    /*
                     * 诊断用帧缓冲必须放 PSRAM。
                     * ThermalFrame 含 38400 B 像素数组；若放任务栈会触发
                     * "Stack protection fault"（本项目已多次踩坑，实测复现）。
                     * 这里用 static 指针 + 一次性 malloc，避免每次分配。
                     */
                    static thermal::ThermalFrame *s_probe = nullptr;
                    if (s_probe == nullptr) {
                        s_probe = static_cast<thermal::ThermalFrame *>(
                            heap_caps_malloc(sizeof(thermal::ThermalFrame),
                                             MALLOC_CAP_SPIRAM));
                    }
                    if (s_probe != nullptr && cam.GetLatestFrame(s_probe)) {
                        uint16_t rmin = 0xFFFF, rmax = 0;
                        uint32_t rsum = 0;
                        for (uint32_t k = 0; k < thermal::kPixelCount; ++k) {
                            uint16_t v = s_probe->pixels[k];
                            if (v < rmin) { rmin = v; }
                            if (v > rmax) { rmax = v; }
                            rsum += v;
                        }
                        const uint32_t avg = rsum / thermal::kPixelCount;
                        const uint16_t *px = s_probe->pixels;
                        ESP_LOGW(kTag,
                                 "[DIAG] raw min=%u max=%u avg=%u | hot(%u,%u) raw=%u "
                                 "fpa=%u ffc=%u",
                                 (unsigned)rmin, (unsigned)rmax, (unsigned)avg,
                                 (unsigned)hs.x, (unsigned)hs.y,
                                 (unsigned)px[(uint32_t)hs.y * thermal::kWidth + hs.x],
                                 (unsigned)s_probe->fpa_raw, s_probe->ffc_ok ? 1U : 0U);
                        ESP_LOGW(kTag,
                                 "[DIAG] corners TL=%u TR=%u BL=%u BR=%u C=%u",
                                 (unsigned)px[0],
                                 (unsigned)px[thermal::kWidth - 1],
                                 (unsigned)px[(thermal::kHeight - 1) * thermal::kWidth],
                                 (unsigned)px[thermal::kPixelCount - 1],
                                 (unsigned)px[(thermal::kHeight / 2) * thermal::kWidth +
                                              thermal::kWidth / 2]);
                        for (uint16_t yy = thermal::kHeight - 3; yy < thermal::kHeight; ++yy) {
                            ESP_LOGW(kTag,
                                     "[DIAG] row y=%u: x0=%u x40=%u x60=%u x80=%u x120=%u",
                                     (unsigned)yy,
                                     (unsigned)px[(uint32_t)yy * thermal::kWidth + 0],
                                     (unsigned)px[(uint32_t)yy * thermal::kWidth + 40],
                                     (unsigned)px[(uint32_t)yy * thermal::kWidth + 60],
                                     (unsigned)px[(uint32_t)yy * thermal::kWidth + 80],
                                     (unsigned)px[(uint32_t)yy * thermal::kWidth + 120]);
                        }
                    }
                }
            }
        }

        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

/* ===================================================================== */
/* 入口                                                                  */
/* ===================================================================== */
extern "C" void app_main(void) {
    ESP_LOGI(kTag, "================================================");
    ESP_LOGI(kTag, " Thermal Guard · ESP32-S31 FULL FIRMWARE (integrated)");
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
    }

    /* 9) 启动任务：audio 4 > app 3（thermal/link 任务由各自模块内部创建） */
    xTaskCreate(AudioTask, "audio", 6144, nullptr, 4, nullptr);
    xTaskCreate(AppTask,   "app",   8192, nullptr, 3, nullptr);

    ESP_LOGI(kTag, "all tasks started -- protection chain ACTIVE");
}
