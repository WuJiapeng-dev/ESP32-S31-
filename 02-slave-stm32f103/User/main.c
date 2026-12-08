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
#include "spi_display.h"   /* SPI 热像显示（参考实现移植） */

/* ===================================================================== */
/* 静态上下文                                                            */
/* ===================================================================== */
static display_status_t s_status;
static uint32_t s_last_status_tx_ms = 0;
static uint32_t s_last_key_ms = 0;
static uint32_t s_last_display_ms = 0;   /* 底部状态条刷新计时（1 Hz） */

/* 热像帧 / 可见光帧行缓冲（F103 20 KB RAM：热像帧 9600 B 由 link 模块缓存，
 * 显示时直接读 link_get_thermal_view()，无需二次拷贝） */

/* 软到站（§3.7）：运动定时 + 基准帧比对 */
static uint32_t s_move_start_ms = 0;
static uint32_t s_move_timeout_ms = CONFIG_MOVE_TIMEOUT_MS;
static bool     s_moving = false;

/* 屏上诊断（2026-12-08 联调）：实际画出热像的次数与最近一次绘制的时刻 */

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
    /*
     * 【2026-12-08 架构切换】屏幕改由 spidisplay/spi_display.c 驱动
     *（移植自 llc-5/STM-ESP-MAG160 的 STM32 端），
     * 按 160×120 原生 1:1 显示 ILI9341，替掉原来 80×60 ×4 放大方案。
     * 原 display.c（UART 热像 + 状态条）不再初始化：
     * 两套驱动都通过 PA0/PA1/PA2/PA5/PA7 操作同一块 ILI9341，
     * 同时初始化会互相踩屏，因此只保留 SPI 这一套。
     */
    spi_display_init();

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

    /* 5. 热像显示（SPI 从机轮询，移植自参考实现）
     *
     * 与旧实现的区别：
     *   旧：ESP32 经 UART1 发 80×60 RGB565(9600B) → 本端 display.c 放大 ×4 写屏。
     *   新：ESP32 经 SPI 发 160×120 8bit 调色板索引（每行 166B 一包）
     *       → 本端 spi_display.c 收包 + 查调色板 + 原生 1:1 写屏。
     *
     * 为什么每轮都调用而不是限帧率：
     *   spi_display_poll() 只在"收到完整一包"时才画一行，没包立即返回；
     *   ESP32 侧有 READY 握手节流，不会把本端压死。
     *   若这里再加限帧，反而会因为错过 READY 时序而丢行。
     */
    (void)spi_display_poll();

    /*
     * 5b. 底部状态条（1 Hz）
     *
     * 参考实现屏上只有「铁红」+ 图像，看不到模式/继电器/温度。
     * 本工程 F103 一直从 UART 收 S31 的状态帧（0x02），这里把状态画到
     * 图像下方黑区，一行文本即可，不遮挡热像。
     *
     * 内容：模式 + 继电器 + 电机 + 温度（S31 状态帧给的 t_max）
     * 例：  "IDLE R0 M0 T=27.3C"
     */
    if (timebase_expired(s_last_display_ms, 1000U)) {
        s_last_display_ms = now_ms;
        char line[40];
        const int t10 = (int)(s_status.t_max * 10.0f);
        const char *mode = "IDLE";
        switch (s_status.mode) {
        case DISP_MODE_MONITOR:  mode = "MONITOR"; break;
        case DISP_MODE_ALARM:    mode = "ALARM";   break;
        case DISP_MODE_CUTOFF:   mode = "CUTOFF";  break;
        case DISP_MODE_DEGRADED: mode = "DEGRAD";  break;
        case DISP_MODE_RECOG:    mode = "RECOG";   break;
        default:                 mode = "IDLE";    break;
        }
        snprintf(line, sizeof(line), "%s R%u M%u T=%d.%dC",
                 mode,
                 (unsigned)s_status.relay, (unsigned)s_status.motor_pwr,
                 t10 / 10, (t10 % 10) < 0 ? -(t10 % 10) : (t10 % 10));
        spi_display_set_status(line);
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
