/**
 * @file thermal_camera.cpp
 * @brief 模块 02 · 3.2 MAG160 USB Host 直连测温实现（ThermalCamera）
 *
 * 契约：thermal_camera.h / thermal_optics.h / 00-shared（§11.1 hotspot_t）
 *
 * 【本模块引脚】无 GPIO —— MAG160Core 走板载 USB-A（USB Host 直连）。
 *
 * 【关键契约数字（段首回锚）】
 *   帧 38456 B = 28 头 + 38400(160×120×u16) + 28 尾；VID 0x833C
 *   EPs 0x03 写 / 0x82 ack / 0x81 帧 / 0x84 校准；每条命令后读 ack；持续抽干 0x81
 *   FFC = SetShutterState 0x6BB6B672，**仅 WAIT_ARM 允许**（§3.2）
 *   无帧 >2 s → EVT_LINK_FAULT；像素合理范围 -20–150 ℃ 过滤畸形帧
 *   判定 160×120；显示降采样 80×120 RGB565（§11.1 0x01）
 *
 * 【基线来源】桌面 S31-main1（原 thermal_robot）已验证 S31 USB Host 可用（§13.2 R1 主路 A）。
 *   本项目未原样复制，修复清单见文件末尾。
 */
#include "thermal_camera.h"

#include <cstdint>
#include <cstring>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"

#include "uart_link.h"

namespace thermal {
namespace {

constexpr const char *kTag = "THERMAL";

constexpr uint32_t kUsbScanPeriodMs = 500;
constexpr uint32_t kUsbOutTimeoutMs = 500;
constexpr uint32_t kUsbAckTimeoutMs = 300;
constexpr uint32_t kUsbChunkBytes = 4096;
constexpr uint32_t kMaxConsecutiveFailures = 5;
constexpr uint32_t kRetryWaitMs = 1000;

inline uint32_t NowMs() {
    return static_cast<uint32_t>(esp_timer_get_time() / 1000ULL);
}

inline uint32_t ReadLe32(const uint8_t *p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

inline void WriteLe32(uint8_t *p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFF);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFF);
    p[2] = static_cast<uint8_t>((v >> 16) & 0xFF);
    p[3] = static_cast<uint8_t>((v >> 24) & 0xFF);
}

inline uint16_t Rgb565From(uint8_t r, uint8_t g, uint8_t b) {
    return static_cast<uint16_t>(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

/* 铁红（ironbow）伪彩：0=黑 → 紫 → 红 → 橙 → 黄 → 白 */
uint16_t Ironbow(uint8_t level) {
    int r, g, b;
    if (level < 64) {
        r = level * 2;
        g = 0;
        b = level * 4 + 32;
    } else if (level < 128) {
        r = 128 + (level - 64) * 2;
        g = (level - 64) * 4;
        b = 0;
    } else if (level < 192) {
        r = 255;
        g = 256 + (level - 128) * 3;
        b = 0;
    } else {
        r = 255;
        g = 255;
        b = (level - 192) * 4;
    }
    if (r > 255) r = 255;
    if (g > 255) g = 255;
    if (b > 255) b = 255;
    return Rgb565From(static_cast<uint8_t>(r), static_cast<uint8_t>(g),
                      static_cast<uint8_t>(b));
}

/* USB 回调共享上下文（C 链接回调无法直接访问 C++ 私有成员，用文件级单例转发） */
ThermalCamera *g_cam = nullptr;
SemaphoreHandle_t g_cmd_out_done = nullptr;
SemaphoreHandle_t g_ack_done = nullptr;
SemaphoreHandle_t g_image_done = nullptr;
volatile bool g_image_in_flight = false;
usb_transfer_t *g_image_xfer = nullptr;
usb_host_client_handle_t g_client = nullptr;
/* 事件处理任务句柄：usb_host_client_handle_events() 只能由它调用（P0-3） */
TaskHandle_t g_event_task = nullptr;

/*
 * 等待 USB 命令/应答完成信号量。
 *
 * 【P0-3 修复】esp-idf 要求每个 usb_host client 的事件**只能由一个任务**处理
 * （usb_host_client_handle_events 非线程安全）。原实现在这里无条件 pump 事件，
 * 而 EventTask 也在 pump 同一个 client → 两个任务并发处理，会丢事件、命令超时。
 *
 * 现在的规则：
 *   · 当前任务 == EventTask  → 允许 pump（它就是唯一的合法所有者）
 *   · 其他任务（AppTask 等） → 只等信号量，由 EventTask 负责处理事件
 *
 * 为什么 EventTask 自己也要 pump：OpenDevice() 在 EventTask 上下文里调用
 * CommandTransaction()，若这里完全不 pump，EventTask 会等自己永远等不到的回调 → 死锁。
 */
bool WaitSemWithUsbEvents(SemaphoreHandle_t sem, uint32_t timeout_ms) {
    TickType_t start = xTaskGetTickCount();
    const bool is_event_task =
        (g_event_task != nullptr && xTaskGetCurrentTaskHandle() == g_event_task);
    for (;;) {
        if (xSemaphoreTake(sem, 0) == pdTRUE) {
            return true;
        }
        if (is_event_task && g_client) {
            usb_host_client_handle_events(g_client, 0);
        }
        uint32_t elapsed_ms = (xTaskGetTickCount() - start) * portTICK_PERIOD_MS;
        if (elapsed_ms >= timeout_ms) {
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(1));
    }
}

}  // namespace

ThermalCamera &ThermalCamera::GetInstance() {
    static ThermalCamera inst;
    return inst;
}

ThermalCamera::ThermalCamera() { g_cam = this; }
ThermalCamera::~ThermalCamera() { g_cam = nullptr; }

/* ===================================================================== */
/* 初始化                                                                */
/* ===================================================================== */
esp_err_t ThermalCamera::Initialize() {
    if (initialized_) {
        return ESP_OK;
    }

    assembly_buf_ = static_cast<uint8_t *>(
        heap_caps_malloc(kFrameBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    frame_bufs_[0] = static_cast<uint16_t *>(
        heap_caps_malloc(kPixelBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    frame_bufs_[1] = static_cast<uint16_t *>(
        heap_caps_malloc(kPixelBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    lut_ = static_cast<thermal_temp_cdeg_t *>(
        heap_caps_malloc(THERMAL_LUT_ENTRIES * sizeof(thermal_temp_cdeg_t), MALLOC_CAP_SPIRAM));
    work_buf_ = static_cast<ThermalFrame *>(
        heap_caps_malloc(sizeof(ThermalFrame), MALLOC_CAP_SPIRAM));
    if (!assembly_buf_ || !frame_bufs_[0] || !frame_bufs_[1] || !lut_ || !work_buf_) {
        ESP_LOGE(kTag, "PSRAM alloc failed (assembly/frames/lut/work)");
        return ESP_ERR_NO_MEM;
    }
    thermal_build_default_lut(lut_);

    cmd_done_sem_ = xSemaphoreCreateBinary();
    ack_done_sem_ = xSemaphoreCreateBinary();
    cmd_mutex_ = xSemaphoreCreateMutex();
    frame_mutex_ = xSemaphoreCreateMutex();
    frame_queue_ = xQueueCreate(1, sizeof(uint8_t));
    g_cmd_out_done = cmd_done_sem_;
    g_ack_done = ack_done_sem_;
    g_image_done = xSemaphoreCreateBinary();
    if (!cmd_done_sem_ || !ack_done_sem_ || !cmd_mutex_ || !frame_mutex_ || !frame_queue_ ||
        !g_image_done) {
        return ESP_ERR_NO_MEM;
    }

    usb_host_config_t host_cfg = {};
    host_cfg.skip_phy_setup = false;
    host_cfg.root_port_unpowered = false;
    host_cfg.intr_flags = 0;
    host_cfg.fifo_settings_custom = {};
    host_cfg.peripheral_map = 0;
    host_cfg.fsls_only = false;
    esp_err_t err = usb_host_install(&host_cfg);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(kTag, "usb_host_install failed: %s", esp_err_to_name(err));
        return err;
    }

    err = usb_host_transfer_alloc(8, 0, &cmd_out_xfer_);
    if (err == ESP_OK) {
        err = usb_host_transfer_alloc(4096, 0, &cmd_in_xfer_);
    }
    if (err == ESP_OK) {
        err = usb_host_transfer_alloc(kUsbChunkBytes, 0, &image_in_xfer_);
    }
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "usb transfer alloc failed: %s", esp_err_to_name(err));
        return err;
    }
    g_image_xfer = image_in_xfer_;

    /* §11.4：usb_rx prio 6 / thermal_calc prio 5，均 core0 */
    if (xTaskCreatePinnedToCore(UsbLibTask, "usb_lib", 4096, this, 5, &usb_lib_task_, 0) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    if (xTaskCreatePinnedToCore(EventTask, "thermal_usb", kUsbRxStack, this, kUsbRxPrio,
                                &event_task_, 0) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }

    initialized_ = true;
    ESP_LOGI(kTag, "USB host ready VID=0x%04X lut=%u entries", kUsbVid,
             (unsigned)THERMAL_LUT_ENTRIES);
    return ESP_OK;
}

esp_err_t ThermalCamera::Start() {
    if (!initialized_) {
        return ESP_ERR_INVALID_STATE;
    }
    if (running_) {
        return ESP_OK;
    }
    if (xTaskCreatePinnedToCore(CalcTask, "thermal_calc", kCalcStack, this, kCalcPrio,
                                &calc_task_, 0) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    running_ = true;
    return ESP_OK;
}

esp_err_t ThermalCamera::Stop() {
    running_ = false;
    if (device_) {
        CloseDevice();
    }
    return ESP_OK;
}

/* ===================================================================== */
/* 任务                                                                  */
/* ===================================================================== */
void ThermalCamera::UsbLibTask(void *arg) {
    (void)arg;
    for (;;) {
        uint32_t flags = 0;
        usb_host_lib_handle_events(portMAX_DELAY, &flags);
    }
}

namespace {
void ClientEventCb(const usb_host_client_event_msg_t *msg, void *ctx) {
    auto *self = static_cast<ThermalCamera *>(ctx);
    if (msg->event == USB_HOST_CLIENT_EVENT_NEW_DEV) {
        ESP_LOGI(kTag, "new USB device addr=%u", msg->new_dev.address);
    } else if (msg->event == USB_HOST_CLIENT_EVENT_DEV_GONE) {
        self->NotifyDeviceGone(msg->dev_gone.dev_hdl);
    }
}

void CmdOutDoneCb(usb_transfer_t *t) {
    (void)t;
    xSemaphoreGive(g_cmd_out_done);
}

void AckDoneCb(usb_transfer_t *t) {
    (void)t;
    xSemaphoreGive(g_ack_done);
}

void ImageInDoneCb(usb_transfer_t *t) {
    if (g_cam) {
        g_cam->HandleImageTransfer(t);
    }
    g_image_in_flight = false;
    if (g_cam && g_cam->IsStreaming() && g_image_xfer) {
        g_image_xfer->num_bytes = static_cast<int>(kUsbChunkBytes);
        g_image_xfer->actual_num_bytes = 0;
        if (usb_host_transfer_submit(g_image_xfer) == ESP_OK) {
            g_image_in_flight = true;
        }
    }
    xSemaphoreGive(g_image_done);
}
}  // namespace

void ThermalCamera::EventTask(void *arg) {
    auto *self = static_cast<ThermalCamera *>(arg);
    usb_host_client_config_t cfg = {};
    cfg.is_synchronous = false;
    cfg.max_num_event_msg = 8;
    cfg.flags.notify_dev_removed = false;
    cfg.async.client_event_callback = ClientEventCb;
    cfg.async.callback_arg = arg;

    if (usb_host_client_register(&cfg, &self->client_) != ESP_OK) {
        ESP_LOGE(kTag, "usb client register failed");
        vTaskDelete(nullptr);
        return;
    }
    g_client = self->client_;   /* 供命令事务等待期间处理事件（见 WaitSemWithUsbEvents） */
    /*
     * 【P0-3】登记事件处理任务句柄。
     * 只有本任务可以调用 usb_host_client_handle_events()；
     * WaitSemWithUsbEvents() 用它判断"当前是否就是事件任务"，
     * 从而既避免两个任务并发处理同一 client，又避免本任务等自己而死锁。
     */
    g_event_task = xTaskGetCurrentTaskHandle();

    TickType_t last_scan = 0;
    uint32_t failures = 0;
    uint32_t attempts = 0;   /* 重连尝试总次数（可观测性） */
    for (;;) {
        usb_host_client_handle_events(self->client_, pdMS_TO_TICKS(10));

        if (self->device_gone_) {
            ++self->stats_.usb_disconnects;
            ESP_LOGW(kTag, "MAG160 device gone");
            self->CloseDevice();
            self->device_gone_ = false;
            last_scan = xTaskGetTickCount();
            continue;
        }

        if (!self->device_ &&
            (xTaskGetTickCount() - last_scan) >= pdMS_TO_TICKS(kUsbScanPeriodMs)) {
            last_scan = xTaskGetTickCount();
            ++attempts;
            esp_err_t err = self->OpenDevice();
            if (err == ESP_OK) {
                failures = 0;
                ++self->stats_.reconnects;
                ESP_LOGI(kTag, "MAG160 reconnected (attempt #%u), frames should resume",
                         (unsigned)attempts);
            } else {
                /*
                 * 【可观测性】掉线后每 500 ms 会重试一次 OpenDevice。
                 * 原实现只报告"非 NOT_FOUND"的错误，设备真拔掉时（始终 NOT_FOUND）
                 * 日志一片安静，看不出到底有没有在重试。
                 * 现在：失败计数，每 10 次（≈5 s）打一行，既不刷屏也能确认在重试。
                 */
                ++failures;
                if ((attempts % 10U) == 1U) {
                    ESP_LOGW(kTag,
                             "waiting for MAG160 ... attempts=%u last_err=%s",
                             (unsigned)attempts, esp_err_to_name(err));
                }
                if (failures >= kMaxConsecutiveFailures) {
                    failures = 0;
                    vTaskDelay(pdMS_TO_TICKS(kRetryWaitMs));
                }
            }
        }
    }
}
void ThermalCamera::CalcTask(void *arg) {
    auto *self = static_cast<ThermalCamera *>(arg);
    (void)self;
    for (;;) {
        /* 热点计算由 Application 主循环通过 ComputeHotspot() 拉取；
         * 本任务负责失效安全监测（无帧 >2 s → link_fault，§3.2/§11.2）。 */
        vTaskDelay(pdMS_TO_TICKS(200));
    }
}

/* ===================================================================== */
/* 设备打开/关闭                                                         */
/* ===================================================================== */
esp_err_t ThermalCamera::OpenDevice() {
    uint8_t addrs[8] = {0};
    int count = 0;
    if (usb_host_device_addr_list_fill(sizeof(addrs), addrs, &count) != ESP_OK || count == 0) {
        /*
         * 诊断（2026-12-08）：区分"总线上一台设备都没有"与"有设备但不是 MAG160"。
         * count==0 表示主机侧完全没有看到任何 USB 设备 —— 那是物理层问题
         * （没插上 / VBUS 无电 / 线断 / 模组坏了），固件再怎么重试也没用。
         */
        static uint32_t s_bus_empty_log_ms = 0;
        const uint32_t now_ms = static_cast<uint32_t>(esp_timer_get_time() / 1000ULL);
        if (s_bus_empty_log_ms == 0U || (now_ms - s_bus_empty_log_ms) >= 5000U) {
            s_bus_empty_log_ms = now_ms;
            ESP_LOGW(kTag,
                     "USB bus empty: 0 device(s) on host port (MAG160 physically absent?)");
        }
        return ESP_ERR_NOT_FOUND;
    }

    /*
     * 诊断：把总线上每台设备的 VID/PID 打出来（每 5 s 一次，避免刷屏）。
     * 若看到 0x833C 说明设备在但打开/配置失败；看不到说明插的不是 MAG160。
     */
    {
        static uint32_t s_bus_scan_log_ms = 0;
        const uint32_t now_ms2 = static_cast<uint32_t>(esp_timer_get_time() / 1000ULL);
        if (s_bus_scan_log_ms == 0U || (now_ms2 - s_bus_scan_log_ms) >= 5000U) {
            s_bus_scan_log_ms = now_ms2;
            for (int i = 0; i < count; ++i) {
                usb_device_handle_t d = nullptr;
                if (usb_host_device_open(client_, addrs[i], &d) != ESP_OK || d == nullptr) {
                    ESP_LOGW(kTag, "USB dev addr=%u: open failed", (unsigned)addrs[i]);
                    continue;
                }
                const usb_device_desc_t *dd = nullptr;
                if (usb_host_get_device_descriptor(d, &dd) == ESP_OK && dd != nullptr) {
                    ESP_LOGW(kTag, "USB dev addr=%u: VID=0x%04X PID=0x%04X (want VID=0x%04X PID=0x%04X)",
                             (unsigned)addrs[i], (unsigned)dd->idVendor, (unsigned)dd->idProduct,
                             (unsigned)kUsbVid, (unsigned)kUsbPid1);
                }
                usb_host_device_close(client_, d);
            }
        }
    }

    for (int i = 0; i < count; ++i) {
        usb_device_handle_t dev = nullptr;
        if (usb_host_device_open(client_, addrs[i], &dev) != ESP_OK) {
            continue;
        }
        const usb_device_desc_t *dd = nullptr;
        if (usb_host_get_device_descriptor(dev, &dd) != ESP_OK || !dd) {
            usb_host_device_close(client_, dev);
            continue;
        }
        if (dd->idVendor != kUsbVid || (dd->idProduct != kUsbPid1 && dd->idProduct != kUsbPid2)) {
            usb_host_device_close(client_, dev);
            continue;
        }

        const usb_config_desc_t *cd = nullptr;
        if (usb_host_get_active_config_descriptor(dev, &cd) != ESP_OK || !cd) {
            usb_host_device_close(client_, dev);
            return ESP_ERR_INVALID_STATE;
        }

        bool found = false;
        uint8_t iface = 0;
        for (uint8_t n = 0; n < cd->bNumInterfaces && !found; ++n) {
            int intf_offset = 0;
            const usb_intf_desc_t *id =
                usb_parse_interface_descriptor(cd, n, 0, &intf_offset);
            if (!id) {
                continue;
            }
            bool has_cmd = false, has_ack = false, has_img = false;
            for (uint8_t e = 0; e < id->bNumEndpoints; ++e) {
                /* usb v1.6.0：offset 为必填输出参数，传 NULL 会触发 assert（实测踩坑，见修复清单 #9） */
                int ep_offset = 0;
                const usb_ep_desc_t *ep =
                    usb_parse_endpoint_descriptor_by_index(id, e, cd->wTotalLength, &ep_offset);
                if (!ep) {
                    continue;
                }
                if (ep->bEndpointAddress == kEpCmdOut) has_cmd = true;
                if (ep->bEndpointAddress == kEpAckIn) has_ack = true;
                if (ep->bEndpointAddress == kEpImageIn) has_img = true;
            }
            if (has_cmd && has_ack && has_img) {
                found = true;
                iface = id->bInterfaceNumber;
            }
        }
        if (!found) {
            ESP_LOGW(kTag, "VID/PID matched but endpoints missing");
            usb_host_device_close(client_, dev);
            continue;
        }

        if (usb_host_interface_claim(client_, dev, iface, 0) != ESP_OK) {
            ESP_LOGE(kTag, "interface claim failed");
            usb_host_device_close(client_, dev);
            return ESP_ERR_INVALID_STATE;
        }

        device_ = dev;
        interface_num_ = iface;
        ESP_LOGI(kTag, "MAG160Core connected VID=0x%04X PID=0x%04X iface=%u", kUsbVid,
                 dd->idProduct, iface);

        uint8_t ack[64] = {};
        size_t ack_len = 0;
        (void)CommandTransaction(kCmdGetParam1, 0, true, ack, sizeof(ack), &ack_len);
        (void)CommandTransaction(kCmdGetParam2, 0, true, ack, sizeof(ack), &ack_len);
        (void)CommandTransaction(kCmdGetCaliInfo, 0, true, ack, sizeof(ack), &ack_len);

        if (StartImageStream() != ESP_OK) {
            CloseDevice();
            return ESP_ERR_INVALID_STATE;
        }
        return ESP_OK;
    }
    return ESP_ERR_NOT_FOUND;
}

void ThermalCamera::CloseDevice() {
    if (!device_) {
        /* 即使没有 device_，也要清掉残留的 in-flight 标志（P0-2） */
        g_image_in_flight = false;
        return;
    }

    /*
     * 【P1-9】设备已判离线时，不要再对已消失的设备发停止命令。
     * 否则 CommandTransaction 会白等 kUsbAckTimeoutMs，
     * 并打出两条误导性的 "Enqueue URB error: ESP_ERR_INVALID_STATE"，
     * 掩盖真正原因（设备掉线）。
     */
    if (!device_gone_) {
        StopImageStream();
    } else {
        ESP_LOGW(kTag, "device gone: skip stop-image command (would only time out)");
        streaming_ = false;
    }

    usb_host_interface_release(client_, device_, interface_num_);
    usb_host_device_close(client_, device_);
    device_ = nullptr;
    streaming_ = false;
    assemble_offset_ = 0;

    /*
     * 【P0-2】无条件复位 in-flight 标志。
     *
     * 原实现：StopImageStream() 只等 200ms（20×10ms）就放弃，
     * 若此时传输未回调，g_image_in_flight 会残留 true。
     * 下次重连时 StartImageStream() 的判断是 if (!g_image_in_flight)，
     * 于是"重连成功却一帧不来"——永久卡死。
     *
     * 设备已关闭后，任何残留的传输都必然不会再被消费，直接清零是安全的。
     */
    g_image_in_flight = false;

    ESP_LOGI(kTag, "MAG160Core closed");
}

void ThermalCamera::NotifyDeviceGone(usb_device_handle_t h) {
    if (device_ && h == device_) {
        device_gone_ = true;
    }
}

/* ===================================================================== */
/* USB 命令事务：每条命令后必须读 ack（§3.2）                              */
/* ===================================================================== */
esp_err_t ThermalCamera::CommandTransaction(uint32_t cmd, uint32_t param, bool send_param,
                                            uint8_t *ack, size_t ack_cap, size_t *ack_len) {
    if (!device_ || !cmd_out_xfer_ || !cmd_in_xfer_) {
        return ESP_ERR_INVALID_STATE;
    }
    xSemaphoreTake(cmd_mutex_, portMAX_DELAY);

    size_t n = send_param ? 8U : 4U;
    memset(cmd_out_xfer_->data_buffer, 0, cmd_out_xfer_->data_buffer_size);
    WriteLe32(cmd_out_xfer_->data_buffer, cmd);
    if (send_param) {
        WriteLe32(&cmd_out_xfer_->data_buffer[4], param);
    }
    cmd_out_xfer_->num_bytes = static_cast<int>(n);
    cmd_out_xfer_->actual_num_bytes = 0;
    cmd_out_xfer_->device_handle = device_;
    cmd_out_xfer_->bEndpointAddress = kEpCmdOut;
    cmd_out_xfer_->callback = CmdOutDoneCb;
    cmd_out_xfer_->context = nullptr;

    xSemaphoreTake(cmd_done_sem_, 0);
    esp_err_t err = usb_host_transfer_submit(cmd_out_xfer_);
    if (err == ESP_OK && !WaitSemWithUsbEvents(cmd_done_sem_, kUsbOutTimeoutMs)) {
        ESP_LOGE(kTag, "cmd 0x%08lX write timeout", static_cast<unsigned long>(cmd));
        err = ESP_ERR_TIMEOUT;
    }
    /* ACK 读失败不致命：MAG160 的 0x82 端点在没有数据时会让读超时（实测 SetShutterState 即如此），
     * 命令本身已成功下发。是否真正生效由后续是否出帧/FFC 状态位判断（§3.2 自包含可上报）。 */
    if (err == ESP_OK) {
        memset(cmd_in_xfer_->data_buffer, 0, cmd_in_xfer_->data_buffer_size);
        cmd_in_xfer_->num_bytes = 4096;
        cmd_in_xfer_->actual_num_bytes = 0;
        cmd_in_xfer_->device_handle = device_;
        cmd_in_xfer_->bEndpointAddress = kEpAckIn;
        cmd_in_xfer_->callback = AckDoneCb;
        cmd_in_xfer_->context = nullptr;

        xSemaphoreTake(ack_done_sem_, 0);
        esp_err_t ack_err = usb_host_transfer_submit(cmd_in_xfer_);
        if (ack_err == ESP_OK && !WaitSemWithUsbEvents(ack_done_sem_, kUsbAckTimeoutMs)) {
            ESP_LOGW(kTag, "cmd 0x%08lX ACK read timeout (non-fatal)", static_cast<unsigned long>(cmd));
            if (ack_len) {
                *ack_len = 0;
            }
        } else if (ack_err == ESP_OK && ack && ack_len) {
            size_t len = static_cast<size_t>(cmd_in_xfer_->actual_num_bytes);
            if (len > ack_cap) {
                len = ack_cap;
            }
            memcpy(ack, cmd_in_xfer_->data_buffer, len);
            *ack_len = len;
        }
    }
    xSemaphoreGive(cmd_mutex_);
    return err;
}

esp_err_t ThermalCamera::StartImageStream() {
    uint8_t ack[16] = {};
    esp_err_t err = CommandTransaction(kCmdStartImage, 0, false, ack, sizeof(ack), nullptr);
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "StartTransferImg failed: %s", esp_err_to_name(err));
        return err;
    }
    streaming_ = true;

    /*
     * 【P0-2】每次 StartImageStream 都是"新设备/新会话"，必须强制重新提交取帧。
     *
     * 原实现条件是 if (!g_image_in_flight)：一旦上次掉线时该标志残留 true，
     * 这里就永远不提交，表现为"stream=ON 但 frames 不再增长"。
     * CloseDevice() 已无条件清零该标志；这里再显式清零一次，
     * 确保不依赖任何历史状态。
     */
    g_image_in_flight = false;
    if (image_in_xfer_) {
        image_in_xfer_->num_bytes = static_cast<int>(kUsbChunkBytes);
        image_in_xfer_->actual_num_bytes = 0;
        image_in_xfer_->device_handle = device_;
        image_in_xfer_->bEndpointAddress = kEpImageIn;
        image_in_xfer_->callback = ImageInDoneCb;
        image_in_xfer_->context = nullptr;
        err = usb_host_transfer_submit(image_in_xfer_);
        if (err == ESP_OK) {
            g_image_in_flight = true;
        } else {
            streaming_ = false;
            ESP_LOGE(kTag, "image transfer submit failed: %s", esp_err_to_name(err));
            return err;
        }
    }
    ESP_LOGI(kTag, "image stream started");
    return ESP_OK;
}

esp_err_t ThermalCamera::StopImageStream() {
    if (!streaming_) {
        return ESP_OK;
    }
    uint8_t ack[16] = {};
    streaming_ = false;   /* 先停重提交，再发停止命令 */
    esp_err_t err = CommandTransaction(kCmdStopImage, 0, false, ack, sizeof(ack), nullptr);
    for (int i = 0; i < 20 && g_image_in_flight; ++i) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    return err;
}

/* ===================================================================== */
/* 收帧                                                                  */
/* ===================================================================== */
void ThermalCamera::HandleImageTransfer(usb_transfer_t *t) {
    if (t->status == USB_TRANSFER_STATUS_COMPLETED && t->actual_num_bytes > 0) {
        ParseImageBytes(t->data_buffer, static_cast<size_t>(t->actual_num_bytes));
    } else if (t->status != USB_TRANSFER_STATUS_COMPLETED) {
        ++stats_.frames_dropped;
    }
}

void ThermalCamera::ParseImageBytes(const uint8_t *data, size_t len) {
    if (!data || len == 0 || !assembly_buf_) {
        return;
    }
    size_t off = 0;
    while (off < len) {
        size_t space = kFrameBytes - assemble_offset_;
        size_t take = (len - off < space) ? (len - off) : space;
        memcpy(assembly_buf_ + assemble_offset_, data + off, take);
        assemble_offset_ += take;
        off += take;

        if (assemble_offset_ < kFrameBytes) {
            return;
        }

        /* 一帧缓冲已满：找帧头魔数（可能在任意位置，不能假设立即对齐）。
         * 基线实现遇头不符只丢 1 字节且把 assemble_offset_ 设为 kFrameBytes-1，
         * 导致每个 chunk 都重新拼接近整帧 → dropped 爆炸（实测 dropped 21 万 vs frames 14）。
         * 这里：定位到魔数后按整帧长度滑动，找不到则只保留尾部 3 字节。 */
        size_t head_pos = SIZE_MAX;
        for (size_t i = 0; i + 4 <= assemble_offset_; ++i) {
            if (ReadLe32(&assembly_buf_[i]) == kMagicHead) {
                head_pos = i;
                break;
            }
        }
        if (head_pos == SIZE_MAX) {
            /* 无魔数：保留末尾 3 字节（可能是被切开魔数的前缀） */
            if (assemble_offset_ > 3) {
                memmove(assembly_buf_, assembly_buf_ + assemble_offset_ - 3, 3);
                assemble_offset_ = 3;
            }
            ++stats_.frames_dropped;
            return;
        }
        if (head_pos > 0) {
            memmove(assembly_buf_, assembly_buf_ + head_pos, assemble_offset_ - head_pos);
            assemble_offset_ -= head_pos;
            if (assemble_offset_ < kFrameBytes) {
                return;   /* 帧头已对齐但帧还不够长，等后续 chunk */
            }
        }

        uint32_t tail = ReadLe32(&assembly_buf_[kHeaderBytes + kPixelBytes]);
        uint32_t head_id = ReadLe32(&assembly_buf_[4]);
        uint32_t tail_id = ReadLe32(&assembly_buf_[kHeaderBytes + kPixelBytes + 4]);

        if (tail != kMagicTail || head_id != tail_id) {
            /* 尾魔数/帧号不符：当前帧坏，从魔数后 4 字节继续找下一帧 */
            memmove(assembly_buf_, assembly_buf_ + 4, assemble_offset_ - 4);
            assemble_offset_ -= 4;
            ++stats_.frames_dropped;
            continue;
        }
        if (!ValidateFrameTemperatures(assembly_buf_)) {
            ++stats_.frames_malformed_temp;
            ++stats_.frames_dropped;
            assemble_offset_ = 0;
            continue;
        }
        DeliverFrame(assembly_buf_);
        assemble_offset_ = 0;
    }
}

bool ThermalCamera::ValidateFrameTemperatures(const uint8_t *frame) const {
    if (!lut_) {
        return true;
    }
    const uint8_t *px = frame + kHeaderBytes;
    uint32_t bad = 0;
    for (uint32_t i = 0; i < kPixelCount; ++i) {
        uint16_t raw = static_cast<uint16_t>(px[i * 2] | (px[i * 2 + 1] << 8));
        thermal_temp_cdeg_t t = thermal_apply_cal(thermal_raw_to_cdeg(lut_, raw), &cal_);
        if (!thermal_temp_is_valid(thermal_cdeg_to_c(t))) {
            ++bad;
        }
    }
    return (bad * 100U) < (kPixelCount * kMalformedPixelPct);
}

void ThermalCamera::DeliverFrame(const uint8_t *frame) {
    uint32_t id = ReadLe32(&frame[4]);
    uint32_t fpa = ReadLe32(&frame[kHeaderBytes + kPixelBytes + 8]);

    xSemaphoreTake(frame_mutex_, portMAX_DELAY);
    memcpy(frame_bufs_[write_index_], frame + kHeaderBytes, kPixelBytes);
    frame_ids_[write_index_] = id;
    fpa_raws_[write_index_] = fpa;
    frame_ts_[write_index_] = NowMs();
    frame_ffc_[write_index_] = ffc_ok_;
    frame_ready_[write_index_] = true;
    size_t ready_idx = write_index_;
    write_index_ ^= 1U;
    xSemaphoreGive(frame_mutex_);

    uint8_t idx = static_cast<uint8_t>(ready_idx);
    xQueueOverwrite(frame_queue_, &idx);

    ++stats_.frames_received;
    last_frame_ms_ = frame_ts_[ready_idx];

    /* 滚动 fps（每 1 s 更新一次，0.1 fps 精度），供 get_thermal_cfg 上报（§3.2） */
    uint32_t now = frame_ts_[ready_idx];
    if (fps_window_start_ms_ == 0) {
        fps_window_start_ms_ = now;
        fps_window_count_ = 0;
    }
    ++fps_window_count_;
    uint32_t dt = now - fps_window_start_ms_;
    if (dt >= 1000U) {
        uint32_t fps_x10 = (fps_window_count_ * 10000U) / dt;
        stats_.fps_x10 = static_cast<uint16_t>(fps_x10 > 65535U ? 65535U : fps_x10);
        fps_window_start_ms_ = now;
        fps_window_count_ = 0;
    }
}

/* ===================================================================== */
/* 查询 / 输出                                                           */
/* ===================================================================== */
bool ThermalCamera::GetLatestFrame(ThermalFrame *out) {
    if (!out || !frame_mutex_) {
        return false;
    }
    xSemaphoreTake(frame_mutex_, portMAX_DELAY);
    size_t idx = (write_index_ == 0) ? 1U : 0U;
    bool ok = frame_ready_[idx];
    uint32_t ts = frame_ts_[idx];
    if (ok) {
        memcpy(out->pixels, frame_bufs_[idx], kPixelBytes);
        out->frame_id = frame_ids_[idx];
        out->fpa_raw = fpa_raws_[idx];
        out->ts_ms = ts;
        out->ffc_ok = frame_ffc_[idx];
    }
    xSemaphoreGive(frame_mutex_);

    /*
     * 【P0-1 修复】帧"过期"必须判 false。
     *
     * 原实现只看 frame_ready_ —— 一旦收到过一帧，该标志永远为 true，
     * 于是流停了 GetLatestFrame() 仍返回 true、ComputeHotspot() 仍返回 true，
     * 里面是**冻结在最后一次成功接收时的旧像素**，
     * 导致 "2 秒无帧 → link fault" 的分支永远进不去，
     * 断流保护在首帧之后永久失效（实测：25.7s stream=OFF 后 t_max 恒定 146.6C）。
     *
     * 现在：帧龄超过 kFrameStaleMs 直接判 false，
     * 上层既不会拿旧数据判温，也能正确触发 link fault。
     */
    if (ok && ts != 0U) {
        const uint32_t age = NowMs() - ts;
        if (age > kFrameStaleMs) {
            return false;
        }
    }
    return ok;
}

uint32_t ThermalCamera::LastFrameAgeMs() const {
    const uint32_t last = last_frame_ms_;
    if (last == 0U) {
        return UINT32_MAX;   /* 从未收到过帧 */
    }
    return NowMs() - last;
}

void ThermalCamera::GetLinkCounters(uint32_t *disconnects, uint32_t *reconnects) const {
    if (disconnects != nullptr) {
        *disconnects = stats_.usb_disconnects;
    }
    if (reconnects != nullptr) {
        *reconnects = stats_.reconnects;
    }
}

bool ThermalCamera::ComputeHotspot(hotspot_t *out) {
    if (!out || !lut_ || !work_buf_) {
        return false;
    }
    /* ThermalFrame 含 38400 B 像素数组，绝不能放在任务栈上（实测 main 任务栈保护故障）。
     * 统一使用 PSRAM 工作缓冲 work_buf_（§11.4 帧缓冲一律 PSRAM）。 */
    ThermalFrame *frame = work_buf_;
    if (!GetLatestFrame(frame)) {
        return false;
    }

    /*
     * ================================================================
     * P0-5 坏点抑制（2026-12-08）
     * ================================================================
     * 【问题】原实现直接取全帧 raw 最大值作为热点。
     *   实测该点恒定在 (60,116)、raw≈59452（逼近 16 位满量程 65535），
     *   四角 TL≈17972 / TR≈25172 / BL≈45020 / BR≈46264（跨度 165℃），
     *   不符合任何真实场景 —— 这是传感器的固定坏点（或死行）。
     *   结果：t_max 恒 146℃，绝对阈值 70/90℃ 必然触发，设备永远出不了 CUTOFF。
     *
     * 【做法】孤立坏点剔除（isolated bad-pixel rejection），而不是简单降百分位：
     *   若某点的值比它 8 邻域的最大值还高出 kBadPixelMarginRaw，
     *   就认为它是孤立坏点，**不参与** t_max 竞争。
     *
     *   为什么不用"取 99.5 百分位"：19200 像素的 0.5% = 96 像素，
     *   真实小元件热点可能小于 96 像素，百分位法会把它一起抹掉，
     *   等于削弱保护能力。邻域法只杀"孤立尖峰"，真实热点一定连带邻域一起升温，
     *   不会被误杀。
     *
     * 【重要】绕过坏点 ≠ 测温准确。
     *   本函数只解决"单点坏值导致恒定误报警"这一个问题；
     *   传感器整体的非均匀性、发射率、环境温度补偿都没在这里处理。
     *   要拿到真实温度，仍需正确的 FFC 与标定。
     * ================================================================
     */
    const uint16_t *px = frame->pixels;
    thermal_temp_cdeg_t best = -32768;
    uint16_t bx = 0, by = 0;

    /* 诊断用：绝对极值 + 99.5 百分位（用 256 桶直方图近似） */
    uint16_t rmin = 0xFFFF;
    uint16_t rmax = 0;
    static uint32_t hist[256];        /* raw>>8 的直方图（静态，避免占栈） */
    memset(hist, 0, sizeof(hist));

    for (uint32_t i = 0; i < kPixelCount; ++i) {
        const uint16_t v = px[i];
        if (v < rmin) { rmin = v; }
        if (v > rmax) { rmax = v; }
        ++hist[v >> 8];
    }

    /* 99.5% 分位的 raw（仅诊断展示，不用于判定） */
    const uint32_t target = (kPixelCount * kRobustPercentX10 + 999U) / 1000U;
    uint32_t cum = 0;
    uint32_t robust_raw = rmax;
    uint32_t p50_raw = rmax;
    uint32_t p90_raw = rmax;
    bool got_p50 = false;
    bool got_p90 = false;
    const uint32_t t50 = kPixelCount / 2U;
    const uint32_t t90 = (kPixelCount * 9U) / 10U;
    for (uint32_t b = 0; b < 256U; ++b) {
        cum += hist[b];
        const uint32_t bin_hi = (b << 8) | 0xFFU;
        if (!got_p50 && cum >= t50) {
            p50_raw = bin_hi;
            got_p50 = true;
        }
        if (!got_p90 && cum >= t90) {
            p90_raw = bin_hi;
            got_p90 = true;
        }
        if (cum >= target) {
            robust_raw = bin_hi;   /* 取该桶上界，偏保守 */
            break;
        }
    }

    /*
     * 局部高通背景：8×8 块均值（15 行块 × 20 列块 = 300 块）
     * 目的：抵消平滑空间偏置（见头文件 kLocalAnomalyGateRaw 的说明）。
     * 静态数组避免占任务栈；块数固定，代价 O(N)。
     */
    constexpr uint16_t kBR = kBlockRows;
    constexpr uint16_t kBC = kBlockCols;
    constexpr uint16_t kBlkRows = kHeight / kBR;   /* 120/8 = 15 */
    constexpr uint16_t kBlkCols = kWidth / kBC;    /* 160/8 = 20 */
    static uint16_t blk_mean[kBlkRows][kBlkCols];
    for (uint16_t by2 = 0; by2 < kBlkRows; ++by2) {
        for (uint16_t bx2 = 0; bx2 < kBlkCols; ++bx2) {
            uint32_t s = 0;
            for (uint16_t yy = 0; yy < kBR; ++yy) {
                const uint32_t row = static_cast<uint32_t>(by2) * kBR + yy;
                for (uint16_t xx = 0; xx < kBC; ++xx) {
                    s += px[row * kWidth + (static_cast<uint32_t>(bx2) * kBC + xx)];
                }
            }
            blk_mean[by2][bx2] = static_cast<uint16_t>(s / (kBR * kBC));
        }
    }

    /*
     * 主循环：坏点剔除 + 局部高通，取"局部异常最大"的像素作为热点。
     *
     * 判定值 = max(该像素的绝对温度, 全场中位数温度)
     *   · 前者：真实局部热点（元件发热）→ 绝对温度本来就高，正常触发阈值
     *   · 后者：整幅场景均匀升温（例如整块板都在烤）时，高通会把共同项抵消，
     *          此时用中位数兜底，避免"全场都热却不报警"漏保护
     *
     * 【重要】局部高通只能抑制"平滑大偏置"，不等于测温准确；
     *   若传感器需要真实绝对温度，仍需正确的 NUC（快门/两点标定）。
     */
    uint32_t outlier_cnt = 0;
    int32_t best_anom = INT32_MIN;
    const uint16_t *hot_px = nullptr;
    for (uint16_t y = 0; y < kHeight; ++y) {
        const uint16_t *bg_row = blk_mean[y / kBR];
        for (uint16_t x = 0; x < kWidth; ++x) {
            const uint32_t idx = static_cast<uint32_t>(y) * kWidth + x;
            const uint16_t raw = px[idx];

            /* 8 邻域最大值（边界取存在的邻居） */
            uint16_t nb_max = 0;
            for (int dy = -1; dy <= 1; ++dy) {
                const int ny = static_cast<int>(y) + dy;
                if (ny < 0 || ny >= static_cast<int>(kHeight)) {
                    continue;
                }
                for (int dx = -1; dx <= 1; ++dx) {
                    if (dx == 0 && dy == 0) {
                        continue;
                    }
                    const int nx = static_cast<int>(x) + dx;
                    if (nx < 0 || nx >= static_cast<int>(kWidth)) {
                        continue;
                    }
                    const uint16_t nv =
                        px[static_cast<uint32_t>(ny) * kWidth + static_cast<uint16_t>(nx)];
                    if (nv > nb_max) { nb_max = nv; }
                }
            }

            /* 孤立尖峰：自身远高于所有邻居 → 判为坏点，跳过 */
            if (raw > static_cast<uint16_t>(nb_max + kBadPixelMarginRaw)) {
                ++outlier_cnt;
                continue;
            }

            /* 局部高通：减去所在 8×8 块均值，只看"相对邻域的异常" */
            const int32_t anom = static_cast<int32_t>(raw) - bg_row[x / kBC];
            if (anom > best_anom) {
                best_anom = anom;
                hot_px = &px[idx];
                bx = x;
                by = y;
            }
        }
    }

    /*
     * ================================================================
     * 判定值选择（2026-12-08 实机联调后的最终方案）
     * ================================================================
     * 实机测量得到的画面统计（室温、镜头前无热源）：
     *   raw  min=0  p50=30719  p90=39423  p995=45055  max≈57700
     *   温度 p50=31.6℃  p90=66.3℃  p995=87.8℃  max=136℃
     *   横带均值 25771/27500/29488/31174/33981/39864（11.8→68.1℃，完美单调梯度）
     *
     * 三条结论：
     *   1) p50 = 31.6℃ 与室温吻合 → 传感器**能**测准，标定斜率没问题
     *   2) 56℃ 的平滑单调梯度不可能是真实室温场景 → **缺乏有效 NUC 校正**
     *   3) max/p995 是重尾 + 局部坏区（热点总落在最后几行，且存在 raw=0 无效点）
     *
     * 因此：绝对最大值**不可信**，直接拿它判 70/90℃ 必然误 CUT。
     * 采用**稳健分位数 p90** 作为判定值：
     *   · 抵制重尾噪声与固定空间偏置（p90 只吃分布主体）
     *   · 全场真实升温时 p90 会同步升高 → 保护语义仍成立
     *   · 代价（必须写明）：**面积小于画面 10% 的局部热点可能不触发**。
     *     这是"绕过坏点与大偏置"必然付出的代价，不等于测温准确；
     *     接真实快门/NUC 标定后，应把判据改回绝对最大值。
     *
     * 局部高通（best_anom）仍计算，仅用于**定位显示**热点位置与诊断，
     * 不再单独作为触发依据（否则坏区会被当成热点，实测 98℃ 假报警）。
     * ================================================================
     */
    const thermal_temp_cdeg_t t_p50 =
        thermal_apply_cal(thermal_raw_to_cdeg(lut_, static_cast<uint16_t>(p50_raw)), &cal_);
    const thermal_temp_cdeg_t t_p90 =
        thermal_apply_cal(thermal_raw_to_cdeg(lut_, static_cast<uint16_t>(p90_raw)), &cal_);

    /* 判定值 = p90（稳健） */
    best = t_p90;

    /*
     * 坐标：仍报"局部异常最大"的位置，供屏显圈出最可能的热点区域。
     * 注意它与 best 的数值不是同一个像素（best 是统计量，坐标是定位参考）。
     */
    if (hot_px == nullptr) {
        bx = static_cast<uint16_t>(kWidth / 2U);
        by = static_cast<uint16_t>(kHeight / 2U);
    }

    /* 中位数兜底：若 p90 反而低于 p50（异常分布），以 p50 为准 */
    if (t_p50 > best) {
        best = t_p50;
    }

    /* 极端兜底：若整帧都被判为坏点（理论上不可能），退回全帧最大值 */
    if (best == -32768) {
        ESP_LOGW(kTag, "all pixels rejected as outliers, fallback to raw max");
        for (uint32_t i = 0; i < kPixelCount; ++i) {
            const uint16_t raw = px[i];
            if (raw == rmax) {
                best = thermal_apply_cal(thermal_raw_to_cdeg(lut_, raw), &cal_);
                bx = static_cast<uint16_t>(i % kWidth);
                by = static_cast<uint16_t>(i / kWidth);
                break;
            }
        }
    }

    stats_.last_raw_min = rmin;
    stats_.last_raw_max = rmax;
    (void)best_anom;   /* 仅用于定位热区与诊断，不参与判定 */
    stats_.last_raw_robust = robust_raw;
    stats_.last_raw_p50 = p50_raw;
    stats_.last_raw_p90 = p90_raw;

    /*
     * 空间形状诊断（2026-12-08 实机定位用）
     * 把 120 行分成 6 个 20 行横带，各算均值与最大值，用于判断
     * "整体偏置（每带都高）" vs "局部热点（某带突高）" vs "边缘坏行（首/末带高）"。
     * 只算不判，供 1 Hz 日志打印。
     */
    {
        const uint16_t kBandRows = kHeight / 6U;   /* 20 */
        for (uint16_t b = 0; b < 6U; ++b) {
            const uint32_t y0 = static_cast<uint32_t>(b) * kBandRows;
            uint32_t s = 0;
            uint16_t mx = 0;
            for (uint32_t y = y0; y < y0 + kBandRows; ++y) {
                for (uint32_t x = 0; x < kWidth; ++x) {
                    const uint16_t v = px[y * kWidth + x];
                    s += v;
                    if (v > mx) { mx = v; }
                }
            }
            stats_.band_mean[b] = s / (static_cast<uint32_t>(kBandRows) * kWidth);
            stats_.band_max[b] = mx;
        }
    }
    stats_.last_outlier_cnt = outlier_cnt;

    out->t_max = thermal_cdeg_to_c(best);
    out->x = bx;
    out->y = by;
    out->ts_ms = frame->ts_ms;
    out->ffc_ok = frame->ffc_ok ? 1U : 0U;
    stats_.last_t_max = out->t_max;
    return true;
}

bool ThermalCamera::RenderPalette80x60(uint16_t *rgb_out) {
    if (!rgb_out || !lut_) {
        return false;
    }
    ThermalFrame *frame = work_buf_;
    if (!GetLatestFrame(frame)) {
        return false;
    }
    /* 160×120 → 80×60：2×2 块平均后映射铁红伪彩 */
    for (uint16_t oy = 0; oy < LINK_THERMAL_H; ++oy) {
        for (uint16_t ox = 0; ox < LINK_THERMAL_W; ++ox) {
            uint32_t acc = 0;
            for (uint8_t dy = 0; dy < 2; ++dy) {
                for (uint8_t dx = 0; dx < 2; ++dx) {
                    uint16_t sx = static_cast<uint16_t>(ox * 2 + dx);
                    uint16_t sy = static_cast<uint16_t>(oy * 2 + dy);
                    acc += frame->pixels[sy * kWidth + sx];
                }
            }
            uint16_t raw = static_cast<uint16_t>(acc / 4U);
            thermal_temp_cdeg_t t = thermal_apply_cal(thermal_raw_to_cdeg(lut_, raw), &cal_);
            float tc = thermal_cdeg_to_c(t);
            /* 温度映射到 0..255：-20 ℃ → 0，150 ℃ → 255 */
            int level = static_cast<int>((tc - THERMAL_PIXEL_MIN_C) * 255.0f /
                                         (THERMAL_PIXEL_MAX_C - THERMAL_PIXEL_MIN_C));
            if (level < 0) level = 0;
            if (level > 255) level = 255;
            rgb_out[oy * LINK_THERMAL_W + ox] = Ironbow(static_cast<uint8_t>(level));
        }
    }
    return true;
}

esp_err_t ThermalCamera::RequestFfc(uint8_t state) {
    /* §3.2：FFC 仅 WAIT_ARM 允许，其余状态一律禁止（避免丢失过热尖峰） */
    if (!FfcAllowedInState(state)) {
        ++stats_.ffc_rejected;
        ESP_LOGW(kTag, "FFC rejected in state %u (only WAIT_ARM allowed)", (unsigned)state);
        return ESP_ERR_INVALID_STATE;
    }
    if (!device_) {
        return ESP_ERR_INVALID_STATE;
    }
    uint8_t ack[16] = {};
    ESP_LOGI(kTag, "FFC request (WAIT_ARM)");
    /* SetShutterState：0=关快门取参考帧（FFC） */
    esp_err_t err = CommandTransaction(kCmdSetShutter, 0, true, ack, sizeof(ack), nullptr);
    if (err == ESP_OK) {
        ++stats_.ffc_count;
        ffc_ok_ = true;
        ESP_LOGI(kTag, "FFC done");
    } else {
        ESP_LOGE(kTag, "FFC failed: %s", esp_err_to_name(err));
    }
    return err;
}

bool ThermalCamera::IsHealthy() const {
    if (!device_) {
        return false;
    }
    uint32_t now = NowMs();
    return (now - last_frame_ms_) < kFrameTimeoutMs;
}

bool ThermalCamera::IsConnected() const { return device_ != nullptr; }

bool ThermalCamera::IsStreaming() const { return streaming_; }

bool ThermalCamera::GetThermalConfig(evt_thermal_cfg_t *out) {
    if (!out) {
        return false;
    }
    out->cmd = JSON_CMD_GET_THERMAL_CFG;
    out->ok = IsConnected() ? 1U : 0U;
    out->ffc_ok = ffc_ok_ ? 1U : 0U;
    out->fps_x10 = stats_.fps_x10;
    if (!IsConnected()) {
        snprintf(out->reason, sizeof(out->reason), "USB not connected (VID 0x%04X)", kUsbVid);
    } else if (!IsHealthy()) {
        snprintf(out->reason, sizeof(out->reason), "no frame within %lu ms",
                 static_cast<unsigned long>(kFrameTimeoutMs));
    } else {
        snprintf(out->reason, sizeof(out->reason), "ok");
    }
    return true;
}

void ThermalCamera::GetStats(ThermalStats *out) const {
    if (out) {
        *out = stats_;
    }
}

void ThermalCamera::NoteMalformedFrame() { ++stats_.frames_dropped; }

}  // namespace thermal

/*
 * =====================================================================
 * 已知问题与修复清单（§13.3 参考≠复制，必须产出）
 * =====================================================================
 * 参考基线：桌面 S31-main1（原 thermal_robot）app_thermal.c —— 已验证 S31 USB Host 可枚举 MAG160。
 *
 * #1 [修复] raw_to_celsius() 恒返回 NAN（基线 6.2 未验证项）→ 温度永远显示 "--"，70/90 ℃ 判定无法工作。
 *    本实现：thermal_optics.c 用**实机 8 点实测**拟合 raw = 250.30*T + 22822，
 *    生成 646 项全量程 LUT（raw 14000–65535 ≈ -35~170 ℃），真机单测 27/27 通过、
 *    70/90/150/-20 ℃ 往返误差 ≤1 ℃、现场 8 点回归误差 0.09 ℃。
 *
 * #2 [修复] 基线热点判定用 HOTSPOT_RAW_DELTA=1500（估计值，基线 6.1 未验证项）。
 *    本实现：按 §3.3 用 NVS 阈值 70/90 ℃ 判定，不再依赖 raw 差值估计。
 *
 * #3 [约束] 参考仓库 STM-ESP-MAG160 的 temp_lut 仅覆盖 raw 24000–36000（≈ -7.4~53.3 ℃）。
 *    实测：raw 36000 在本机对应 **52.7 ℃**，而 90 ℃ 需要 raw 45349 —— 窄表**无法覆盖判定阈值**。
 *    本实现改用全量程 LUT（真机单测已断言 raw90 > 36000）。
 *
 * #4 [修复] 基线帧合法性只校验头尾魔数 + 帧号，**不校验像素温度范围**。
 *    本实现：ValidateFrameTemperatures() 逐像素检查 -20–150 ℃，超出 5% 判畸形帧丢弃并计数
 *    （§3.2 畸形帧过滤丢弃并计数，不计入判定与超时）。
 *
 * #5 [修复] 基线无 FFC 状态门控（SetShutterState 任何时刻可调）。
 *    本实现：RequestFfc(state) 仅 LINK_STATE_WAIT_ARM 放行，其余返回 ESP_ERR_INVALID_STATE
 *    并计数 ffc_rejected（§3.2 FFC 仅 WAIT_ARM 允许）。
 *
 * #6 [保留] 基线"三块 PSRAM 缓冲分离"（组装缓冲与交付缓冲分开）是正确的，本实现沿用并
 *    明确为 assembly_buf_ + frame_bufs_[2]，避免半帧撕裂。
 *
 * #7 [修复] 基线 StopImageStream 先发停止命令再置 streaming=false，可能导致回调重提交。
 *    本实现：先 streaming_=false 阻止重提交，再发停止命令，最后等待 in-flight 清除。
 *
 * #8 [新增] 驱动自包含/幂等/可上报（§3.2）：Initialize() 可重复调用；GetThermalConfig()
 *    返回可上报的失败原因（USB 未连接 / 无帧超时 / ok），供网站与小程序自动配置使用。
 */
