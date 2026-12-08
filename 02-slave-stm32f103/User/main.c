/**
 * @file main.c
 * @brief 模块 07 · 3.7 F103 从机主程序（显示 + 运动 + 按键 + 软到站 + 链路回 ack）
 *
 * 契约来源：§3.7 / §11.1（0x01/0x05/0x02/0x03/0x04 帧、cmd 1–12）/ §17
 *
 * 【引脚落值（§17 摘要，完整见 board_pins.h）】
 *   USART1 PA9/PA10 ↔ S31 IO13/IO38
 *   ILI9341 PA5=SCK PA7=SDI PA1=CS PA2=DC PA0=RES PA4=LED
 *   TB6612 PA8=PWMA PA11=PWMB PB13=AIN1 PB14=AIN2 PB12=BIN1 PB15=BIN2 STBY=3.3V
 *   备用键 PB0、急停键 PB1；继电器 PB5（低吸合）、负载开关 PB6（高=通）、到站 PB7
 *
 * 【主流程】每 5 ms：link_poll → 收帧解析/回 ack → key_poll → 显示刷新（限帧率）
 *
 * 【纯 C / Keil AC5】
 */
#include "project.h"

#include <stdio.h>   /* snprintf：屏上诊断行用（缺它会触发 Keil 警告 #223-D） */

#include "timebase.h"
#include "link.h"
#include "display.h"
#include "motion.h"
#include "key.h"
#include "protect.h"
#include "app.h"

/* ===================================================================== */
/* 静态上下文                                                            */
/* ===================================================================== */
static display_status_t s_status;
static uint32_t s_last_display_ms = 0;
static uint32_t s_last_status_tx_ms = 0;
static uint32_t s_last_key_ms = 0;

/* 热像帧 / 可见光帧行缓冲（F103 20 KB RAM：热像帧 9600 B 由 link 模块缓存，
 * 显示时直接读 link_get_thermal_view()，无需二次拷贝） */
static uint16_t s_visible_line[160];

/* 软到站（§3.7）：运动定时 + 基准帧比对 */
static uint32_t s_move_start_ms = 0;
static uint32_t s_move_timeout_ms = CONFIG_MOVE_TIMEOUT_MS;
static bool     s_moving = false;

/* 屏上诊断（2026-12-08 联调）：实际画出热像的次数与最近一次绘制的时刻 */
static uint32_t s_thermal_draw_cnt = 0;
static uint32_t s_last_thermal_draw_ms = 0;

/* ===================================================================== */
/* 链路命令回调                                                          */
/* ===================================================================== */
static void on_link_cmd(const link_cmd_rx_t *cmd)
{
    switch (cmd->cmd) {
    case LINK_CMD_MOVE:
        app_on_move_cmd((uint8_t)cmd->arg);
        break;
    case LINK_CMD_DOCK:
        app_on_dock_cmd();
        break;
    case LINK_CMD_RESET_ACK:
        /* §11.2：复位后清急停锁存 + 显示/链路自恢复 */
        protect_clear_estop();
        key_clear_estop_latch();
        s_status.locked = 0U;
        s_status.mode = DISP_MODE_IDLE;
        display_clear(DISP_BLACK);
        break;
    case LINK_CMD_FORWARD:
    case LINK_CMD_BACKWARD:
    case LINK_CMD_TURN_LEFT:
    case LINK_CMD_TURN_RIGHT:
    case LINK_CMD_STOP:
    case LINK_CMD_SPEED:
        app_on_motion_cmd(cmd->cmd, cmd->arg);
        break;
    default:
        break;
    }
}

/* 链路 watchdog（§17 失效安全：500 ms 无有效帧 → 断继电器+切电机） */
static void on_link_watchdog(void)
{
    protect_link_failsafe();
    s_status.mode = DISP_MODE_DEGRADED;
    {
        const char *msg = "LINK LOST: RELAY OFF MOTOR OFF";
        uint8_t i = 0;
        while (msg[i] != '\0' && i < (sizeof(s_status.line1) - 1U)) {
            s_status.line1[i] = msg[i];
            ++i;
        }
        s_status.line1[i] = '\0';
    }
}

/* 按键回调：短按 → cmd10；长按 → 本地自恢复 + cmd11；急停 → cmd12 */
static uint8_t s_tx_seq = 1;
static void on_key_event(key_event_t ev)
{
    switch (ev) {
    case KEY_EV_SHORT:
        /* 继电器切换请求交给 S31 判定（锁定态由 S31 拒绝并回 ack） */
        (void)link_send_cmd(LINK_CMD_KEY_SHORT, 0, s_tx_seq++);
        break;
    case KEY_EV_LONG:
        /* §3.7/§11.2：长按先本地自恢复显示与链路，再发 cmd11 */
        display_clear(DISP_BLACK);
        s_status.mode = DISP_MODE_IDLE;
        s_status.locked = 0U;
        (void)link_send_cmd(LINK_CMD_KEY_LONG, 0, s_tx_seq++);
        break;
    case KEY_EV_ESTOP:
        (void)link_send_cmd(LINK_CMD_ESTOP, 0, s_tx_seq++);
        s_status.mode = DISP_MODE_CUTOFF;
        s_status.locked = 1U;
        s_status.relay = 0U;
        s_status.motor_pwr = 0U;
        break;
    default:
        break;
    }
}

/* ===================================================================== */
/* app 接口实现                                                          */
/* ===================================================================== */
void app_on_motion_cmd(uint8_t cmd, int16_t arg)
{
    uint8_t speed = CONFIG_MOTOR_SPEED_DEFAULT;
    if (cmd == LINK_CMD_SPEED) {
        if (arg > 0 && arg <= 100) {
            speed = (uint8_t)arg;
        }
        motion_set(motion_current_dir(), speed, protect_motor_power_is_on());
        return;
    }
    if (cmd == LINK_CMD_STOP) {
        motion_stop();
        s_moving = false;
        return;
    }
    /* 驱动电源必须通（§3.5：关闭移动后运动命令无效） */
    if (!protect_motor_power_is_on()) {
        motion_stop();
        return;
    }
    switch (cmd) {
    case LINK_CMD_FORWARD:    motion_set(MOTION_FORWARD, speed, true); break;
    case LINK_CMD_BACKWARD:   motion_set(MOTION_BACKWARD, speed, true); break;
    case LINK_CMD_TURN_LEFT:  motion_set(MOTION_LEFT, speed, true); break;
    case LINK_CMD_TURN_RIGHT: motion_set(MOTION_RIGHT, speed, true); break;
    default: break;
    }
}

void app_on_move_cmd(uint8_t station)
{
    if (!protect_motor_power_is_on()) {
        return;
    }
    s_move_start_ms = timebase_millis();
    s_move_timeout_ms = CONFIG_MOVE_TIMEOUT_MS;
    s_moving = true;
    s_status.station = station;
    s_status.dock_ok = 0U;
    s_status.mode = DISP_MODE_MONITOR;
    motion_set(MOTION_FORWARD, CONFIG_MOTOR_SPEED_DEFAULT, true);
}

void app_on_dock_cmd(void)
{
    motion_stop();
    s_moving = false;
    /* 软到站确认：运动定时到位 + 基准帧比对（§3.7）。
     * 基准帧比对需摄像头帧，一期由 S31 侧完成比对并回状态；此处仅标记请求。 */
    s_status.dock_ok = 1U;
    s_status.mode = DISP_MODE_IDLE;
}

void app_set_display_status(const display_status_t *st)
{
    if (st) {
        s_status = *st;
    }
}

void app_init(void)
{
    /* 1. 时钟（HSE 8 MHz → PLL ×9 = 72 MHz）——SystemInit() 已在启动文件中完成，
     *    这里只确保 SystemCoreClock 正确 */
    SystemCoreClockUpdate();

    /* 2. 时基（第一个用，后续依赖 ms） */
    timebase_init();

    /* 3. 执行端优先初始化并置安全态（§3.5：上电继电器断开） */
    protect_init();
    motion_init();

    /* 4. 按键（急停中断优先级最高） */
    key_init();
    key_set_callback(on_key_event);

    /* 5. 显示 */
    (void)display_init();
    display_clear(DISP_BLACK);

    /* 6. 链路（USART1 + DMA） */
    link_init();
    link_set_cmd_callback(on_link_cmd);
    link_set_watchdog_callback(on_link_watchdog);

    /* 7. 初始屏显 */
    s_status.mode = DISP_MODE_IDLE;
    s_status.source = DISP_SRC_THERMAL;
    s_status.station = 0U;
    s_status.relay = 0U;
    s_status.motor_pwr = 0U;
    s_status.locked = 0U;
    s_status.dock_ok = 0U;
    s_status.t_max = 0.0f;
    s_status.line1[0] = '\0';
    s_status.line2[0] = '\0';
    display_text(40, 100, "THERMAL GUARD", DISP_YELLOW, DISP_BLACK, 2U);
    display_text(40, 130, "F103 READY", DISP_GREEN, DISP_BLACK, 2U);
}

void app_loop(uint32_t now_ms)
{
    /* 1. 链路：收帧解析 + 回 ack + watchdog */
    link_poll(now_ms);

    /*
     * 1b. 消费 S31 的状态帧（0x02）—— 2026-12-08 实机修复
     *
     * 【原缺陷】`link_get_status_view()` **从未被调用**：
     *   状态帧收到后只是存进 s_status_view 并置 s_status_ready=true，
     *   没有任何地方把它写进 s_status。
     *   结果屏上 Temp 恒为 0.0℃、模式恒为 IDLE，S31 的 t_max/relay/工位全丢。
     *   配合下面第 5 步里 `s_status.t_max = 0.0f;` 的强制清零，
     *   屏幕永远显示 0.0℃。
     *
     * 【现在】每帧把 S31 上报的状态同步到本地显示结构：
     *   t_max / station / relay / motor_pwr / link_state
     *   并把 link_state 映射成显示模式（CUTOFF→CUTOFF 等）。
     */
    {
        link_status_view_t sv;
        if (link_get_status_view(&sv)) {
            s_status.t_max = sv.payload.t_max;
            s_status.station = sv.payload.station;
            s_status.relay = sv.payload.relay;
            s_status.motor_pwr = sv.payload.motor_pwr;
            s_status.link_state = sv.payload.state;

            /* S31 状态机 → 本地显示模式（仅在非本地动作主导时跟随） */
            switch (sv.payload.state) {
            case LINK_STATE_CUTOFF:
                s_status.mode = DISP_MODE_CUTOFF;
                s_status.locked = 1U;
                break;
            case LINK_STATE_ALARM:
                s_status.mode = DISP_MODE_ALARM;
                break;
            case LINK_STATE_MONITOR:
                s_status.mode = DISP_MODE_MONITOR;
                break;
            default:
                /* IDLE / MOVE / DOCK / RECOG / WAIT_ARM：保持本地模式，
                 * 避免把正在进行的本地动作（如 MOVE 超时回 IDLE）覆盖掉 */
                break;
            }
        }
    }

    /* 2. 按键：消抖与短按/长按判定 */
    if (timebase_expired(s_last_key_ms, 5U)) {
        s_last_key_ms = now_ms;
        key_poll(now_ms);
    }

    /* 3. 状态帧上报（1 Hz，§11.1 0x02） */
    if (timebase_expired(s_last_status_tx_ms, CONFIG_STATUS_TX_MS)) {
        link_status_payload_t st;
        s_last_status_tx_ms = now_ms;
        st.state = s_status.link_state;
        st.t_max = s_status.t_max;
        st.station = s_status.station;
        st.relay = protect_relay_is_closed() ? 1U : 0U;
        st.motor_pwr = protect_motor_power_is_on() ? 1U : 0U;
        (void)link_send_status(&st);
    }

    /* 4. 软到站超时（§11.2：MOVE 超时 10 s → 停电机、回前态、播"到站失败"） */
    if (s_moving && timebase_expired(s_move_start_ms, s_move_timeout_ms)) {
        motion_stop();
        s_moving = false;
        s_status.dock_ok = 0U;
        s_status.mode = DISP_MODE_IDLE;
    }

    /* 5. 显示刷新（限帧率） */
    if (timebase_expired(s_last_display_ms, 1000U / CONFIG_DISPLAY_FPS_TARGET)) {
        s_last_display_ms = now_ms;
        if (s_status.source == DISP_SRC_THERMAL) {
            link_thermal_view_t tv;
            if (link_get_thermal_view(&tv)) {
                /*
                 * 【2026-12-08 修复】原来这里有一行 `s_status.t_max = 0.0f;`
                 * （注释写"最高温由 S31 状态帧给出"），但它把刚同步进来的
                 * t_max 又清成 0，导致屏上永远是 0.0℃。已删除。
                 */
                display_draw_thermal(tv.pixels,
                                     (uint16_t)0xFFFF, (uint16_t)0xFFFF,
                                     s_status.mode == DISP_MODE_ALARM);
                ++s_thermal_draw_cnt;
                /* 记录最近一次真正画出热像的时刻，用于屏上诊断判定"图像是否在流" */
                s_last_thermal_draw_ms = now_ms;
            }
        } else {
            /* 可见光预览：逐行流式（§3.7，38400 B 无法整帧缓存） */
            (void)s_visible_line;
        }
        display_draw_status(&s_status);

        /*
         * 屏上诊断行（2026-12-08 联调用）：
         * 直接把"收到多少帧 / 画出多少次 / 距今多久"打在屏底，
         * 现场不用接串口就能判断链路是否在出帧。
         *   RX = 链路收到的有效帧总数（含热像/状态/ack）
         *   IMG = 实际画出的热像帧数（应≈RX 的热像部分）
         *   age = 距上一帧的毫秒数（>2000 说明断流）
         */
        {
            link_stats_t ls;
            char dib[48];
            link_get_stats(&ls);
            /* age 用"距上次真正画出热像"的毫秒数：比"距上一条任何帧"更能反映
             * 图像是否在流（状态帧 1 Hz 也会刷新 last_rx，会掩盖热像断流）。 */
            const uint32_t img_age =
                (s_thermal_draw_cnt > 0U) ? (now_ms - s_last_thermal_draw_ms) : 9999U;
            snprintf(dib, sizeof(dib), "RX=%lu IMG=%lu age=%lu",
                     (unsigned long)ls.rx_frames,
                     (unsigned long)s_thermal_draw_cnt,
                     (unsigned long)img_age);
            display_text(2, 232, dib, DISP_CYAN, DISP_BLACK, 1U);
        }
    }
}

/* ===================================================================== */
/* 入口                                                                  */
/* ===================================================================== */
int main(void)
{
    app_init();
    for (;;) {
        app_loop(timebase_millis());
    }
}
