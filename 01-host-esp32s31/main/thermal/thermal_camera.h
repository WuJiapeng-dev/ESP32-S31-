/**
 * @file thermal_camera.h
 * @brief 模块 02 · 3.2 MAG160 USB Host 直连测温（ThermalCamera 类）—— 头文件
 *
 * 契约来源：《项目总起大纲》§3.2 / §11.1（hotspot_t）/ §11.4（任务表）/ §17；提示词 02。
 *
 * 【本模块引脚】无 GPIO 引脚：MAG160Core 走**板载 USB-A**（USB Host 直连）。
 *   USB 相关板级资源见 boards/cb_v1_1/board_pins.h；本模块不占用 P1 排针。
 *
 * 【协议要点（MAG160Core，VID 0x833C）】
 *   EPs：0x03 写命令 / 0x82 读 ack / 0x81 收帧 / 0x84 校准
 *   帧 38456 B = 28 头 + 38400(160×120×u16) + 28 尾
 *   7 条命令每条后必须读 ack；**持续抽干 EP 0x81** 防看门狗复位
 *   FFC（快门）= SetShutterState 0x6BB6B672
 *
 * 【强制门控（§3.2）】
 *   FFC 仅 WAIT_ARM 空闲态允许；MOVE/DOCK/RECOG/MONITOR/ALARM/CUTOFF 一律禁止。
 *
 * 【失效安全（§3.2 / §11.2）】
 *   无帧 >2 s 或 USB 掉线 → 投 EVT_LINK_FAULT（→ ALARM → CUTOFF）
 *
 * 【输出】
 *   - hotspot_t（160×120 内部判定坐标）→ EVT_HOTSPOT
 *   - 伪彩 RGB565 80×60 降采样帧 → 经 GpioLink 0x01 帧送 F103（判定仍 160×120）
 */
#ifndef THERMAL_CAMERA_H
#define THERMAL_CAMERA_H

#include <cstdint>
#include <cstddef>

#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "usb/usb_host.h"

#include "contract.h"
#include "event_bus.h"
#include "link_proto.h"
#include "thermal_optics.h"

namespace thermal {

/* ===================================================================== */
/* MAG160 协议常量（集中配置；改这里而不是散落在业务代码）                */
/* ===================================================================== */
constexpr uint16_t kUsbVid = 0x833C;
constexpr uint16_t kUsbPid1 = 0x0001;
constexpr uint16_t kUsbPid2 = 0x0002;

constexpr uint8_t kEpCmdOut = 0x03;
constexpr uint8_t kEpAckIn = 0x82;
constexpr uint8_t kEpImageIn = 0x81;
constexpr uint8_t kEpCalibIn = 0x84;

constexpr uint16_t kWidth = 160;
constexpr uint16_t kHeight = 120;
constexpr uint32_t kPixelCount = kWidth * kHeight;          /* 19200 */
constexpr uint32_t kPixelBytes = kPixelCount * 2U;          /* 38400 */
constexpr uint32_t kHeaderBytes = 28;
constexpr uint32_t kTailBytes = 28;
constexpr uint32_t kFrameBytes = kHeaderBytes + kPixelBytes + kTailBytes; /* 38456 */

constexpr uint32_t kMagicHead = 0x1BB1B11B;
constexpr uint32_t kMagicTail = 0x1BB1B11C;

/* 7 条命令（§3.2） */
constexpr uint32_t kCmdGetParam1     = 0x6BB6B66BU;
constexpr uint32_t kCmdGetParam2     = 0x6BB6B66CU;
constexpr uint32_t kCmdGetCaliInfo   = 0x6BB6B66FU;
constexpr uint32_t kCmdGetCaliFile   = 0x6BB6B670U;
constexpr uint32_t kCmdSetShutter    = 0x6BB6B672U;   /* FFC */
constexpr uint32_t kCmdStartImage    = 0x6BB6B673U;
constexpr uint32_t kCmdStopImage     = 0x6BB6B674U;

/* 帧合法性（§6：像素温度合理范围 -20–150 ℃，NVS 可调） */
constexpr float kPixelTempMinC = THERMAL_PIXEL_MIN_C;
constexpr float kPixelTempMaxC = THERMAL_PIXEL_MAX_C;
/* 单帧内超出合理范围的像素占比超过该比例 → 判为畸形帧丢弃（不参与判定与超时） */
constexpr uint32_t kMalformedPixelPct = 5U;

/* 失效安全：无帧超时（§6：测温链路无帧 >2 s） */
constexpr uint32_t kFrameTimeoutMs = THERMAL_FRAME_TIMEOUT_MS;

/* 任务配置（§11.4：usb_rx prio 6 / thermal_calc prio 5，均在 core0） */
constexpr int kUsbRxPrio = 6;
constexpr int kCalcPrio = 5;
constexpr size_t kUsbRxStack = 6144;
constexpr size_t kCalcStack = 6144;

/* FFC 允许的状态（§3.2：仅 WAIT_ARM） */
inline bool FfcAllowedInState(uint8_t state) {
    return state == LINK_STATE_WAIT_ARM;
}

/** 一帧热像（160×120 raw + 元数据） */
struct ThermalFrame {
    uint16_t pixels[kPixelCount];
    uint32_t frame_id;
    uint32_t fpa_raw;
    uint32_t ts_ms;
    bool ffc_ok;
};

/** 驱动统计（可上报网站 get_thermal_cfg） */
struct ThermalStats {
    uint32_t frames_received;
    uint32_t frames_dropped;      /* 畸形帧（CRC/头尾/温度范围） */
    uint32_t frames_malformed_temp;
    uint32_t usb_disconnects;
    uint32_t reconnects;
    uint32_t ffc_count;
    uint32_t ffc_rejected;        /* 非 WAIT_ARM 状态下的 FFC 请求 */
    uint16_t fps_x10;
    float last_t_max;
};

/**
 * @brief MAG160 热像仪（§10 模块类约定：Initialize/Start/Stop + 事件回调）
 *
 * 自包含、幂等、可上报（§3.2 驱动优化要求）：
 *   Initialize() 可重复调用；失败返回具体原因字符串供网站/日志上报。
 */
class ThermalCamera {
public:
    static ThermalCamera &GetInstance();

    ThermalCamera(const ThermalCamera &) = delete;
    ThermalCamera &operator=(const ThermalCamera &) = delete;

    /** @brief 安装 USB Host + 启动枚举/接收任务（进入后台自动重连） */
    esp_err_t Initialize();

    /** @brief 启动处理任务 */
    esp_err_t Start();

    /** @brief 停止 */
    esp_err_t Stop();

    /**
     * @brief FFC 快门校正（仅 WAIT_ARM 允许，§3.2）
     * @param state 当前主状态机状态（link_state_t）
     * @return ESP_OK / ESP_ERR_INVALID_STATE(状态不允许) / 其他 USB 错误
     */
    esp_err_t RequestFfc(uint8_t state);

    /** @brief 取最近一帧（内部判定用，160×120 raw） */
    bool GetLatestFrame(ThermalFrame *out);

    /**
     * @brief 把最近一帧降采样为 80×60 并转伪彩 RGB565（送 F103 显示，§11.1 0x01）
     * @param rgb_out 输出缓冲，至少 LINK_THERMAL_PIXELS(4800) 个 uint16
     * @return true 成功
     */
    bool RenderPalette80x60(uint16_t *rgb_out);

    /** @brief 计算最新帧的热点（§11.1 hotspot_t，160×120 坐标） */
    bool ComputeHotspot(hotspot_t *out);

    /** @brief 状态检查：链路是否健康（最近 2 s 内有帧） */
    bool IsHealthy() const;

    /** @brief 是否已连接 */
    bool IsConnected() const;

    /** @brief 自动配置结果（thermal_init / get_thermal_cfg，§3.2） */
    bool GetThermalConfig(evt_thermal_cfg_t *out);

    /** @brief 统计 */
    void GetStats(ThermalStats *out) const;

    /** @brief 注入畸形帧计数（单测/调试） */
    void NoteMalformedFrame();

    /** @brief USB 设备掉线通知（由 client 事件回调转发） */
    void NotifyDeviceGone(usb_device_handle_t h);

    /** @brief 图像传输完成处理（由 USB 图像回调转发） */
    void HandleImageTransfer(usb_transfer_t *t);

    /** @brief 是否正在出帧（供图像回调判断是否重提交） */
    bool IsStreaming() const;

private:
    ThermalCamera();
    ~ThermalCamera();

    static void UsbLibTask(void *arg);
    static void EventTask(void *arg);
    static void CalcTask(void *arg);

    esp_err_t OpenDevice();
    void CloseDevice();
    esp_err_t CommandTransaction(uint32_t cmd, uint32_t param, bool send_param,
                                 uint8_t *ack, size_t ack_cap, size_t *ack_len);
    esp_err_t StartImageStream();
    esp_err_t StopImageStream();
    void ParseImageBytes(const uint8_t *data, size_t len);
    void DeliverFrame(const uint8_t *frame);
    bool ValidateFrameTemperatures(const uint8_t *frame) const;

    bool initialized_ = false;
    bool running_ = false;
    bool streaming_ = false;
    bool device_gone_ = false;

    usb_host_client_handle_t client_ = nullptr;
    usb_device_handle_t device_ = nullptr;
    uint8_t interface_num_ = 0;
    usb_transfer_t *cmd_out_xfer_ = nullptr;
    usb_transfer_t *cmd_in_xfer_ = nullptr;
    usb_transfer_t *image_in_xfer_ = nullptr;

    SemaphoreHandle_t cmd_done_sem_ = nullptr;
    SemaphoreHandle_t ack_done_sem_ = nullptr;
    SemaphoreHandle_t cmd_mutex_ = nullptr;
    SemaphoreHandle_t frame_mutex_ = nullptr;
    QueueHandle_t frame_queue_ = nullptr;

    uint8_t *assembly_buf_ = nullptr;     /* 流式拼帧（PSRAM） */
    uint16_t *frame_bufs_[2] = {};        /* 双缓冲交付（PSRAM） */
    /* 计算工作缓冲（PSRAM）：ThermalFrame 含 38400 B 像素，禁止放在任务栈上 */
    ThermalFrame *work_buf_ = nullptr;
    uint32_t frame_ids_[2] = {};
    uint32_t fpa_raws_[2] = {};
    uint32_t frame_ts_[2] = {};
    bool frame_ffc_[2] = {};
    bool frame_ready_[2] = {};
    size_t write_index_ = 0;
    size_t assemble_offset_ = 0;

    thermal_temp_cdeg_t *lut_ = nullptr;  /* 646 项 LUT（PSRAM） */
    thermal_cal_t cal_ = {1.0f, 0.0f, false};

    ThermalStats stats_ = {};
    volatile bool ffc_ok_ = false;
    volatile uint32_t last_frame_ms_ = 0;
    /* 滚动 fps 窗口（每 1 s 结算，0.1 fps 精度） */
    uint32_t fps_window_start_ms_ = 0;
    uint32_t fps_window_count_ = 0;

    TaskHandle_t usb_lib_task_ = nullptr;
    TaskHandle_t event_task_ = nullptr;
    TaskHandle_t calc_task_ = nullptr;
};

inline ThermalCamera &Camera() { return ThermalCamera::GetInstance(); }

}  // namespace thermal

#endif  // THERMAL_CAMERA_H
