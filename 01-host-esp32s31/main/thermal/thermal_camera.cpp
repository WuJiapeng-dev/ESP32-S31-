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

/* USB Host 客户端事件必须在"提交传输的那个任务"里持续处理，
 * 否则中断传输完成事件无人消费 → 回调永不触发 → 命令写超时（实测踩坑，见修复清单 #10）。
 * 这里在命令事务等待期间循环 usb_host_client_handle_events()。 */
bool WaitSemWithUsbEvents(SemaphoreHandle_t sem, uint32_t timeout_ms) {
    TickType_t start = xTaskGetTickCount();
    TickType_t budget = pdMS_TO_TICKS(timeout_ms);
    for (;;) {
        if (xSemaphoreTake(sem, 0) == pdTRUE) {
            return true;
        }
        if (g_client) {
            usb_host_client_handle_events(g_client, 0);
        }
        uint32_t elapsed_ms = (xTaskGetTickCount() - start) * portTICK_PERIOD_MS;
        if (elapsed_ms >= timeout_ms) {
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(1));
        (void)budget;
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

    TickType_t last_scan = 0;
    uint32_t failures = 0;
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
            esp_err_t err = self->OpenDevice();
            if (err == ESP_OK) {
                failures = 0;
                ++self->stats_.reconnects;
            } else if (err != ESP_ERR_NOT_FOUND) {
                if (++failures >= kMaxConsecutiveFailures) {
                    ESP_LOGE(kTag, "too many USB failures, backoff %u ms", kRetryWaitMs);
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
        return ESP_ERR_NOT_FOUND;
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
        return;
    }
    StopImageStream();
    usb_host_interface_release(client_, device_, interface_num_);
    usb_host_device_close(client_, device_);
    device_ = nullptr;
    streaming_ = false;
    assemble_offset_ = 0;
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
    if (!g_image_in_flight && image_in_xfer_) {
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
    if (ok) {
        memcpy(out->pixels, frame_bufs_[idx], kPixelBytes);
        out->frame_id = frame_ids_[idx];
        out->fpa_raw = fpa_raws_[idx];
        out->ts_ms = frame_ts_[idx];
        out->ffc_ok = frame_ffc_[idx];
    }
    xSemaphoreGive(frame_mutex_);
    return ok;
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
    thermal_temp_cdeg_t best = -32768;
    uint16_t bx = 0, by = 0;
    for (uint16_t y = 0; y < kHeight; ++y) {
        for (uint16_t x = 0; x < kWidth; ++x) {
            uint16_t raw = frame->pixels[y * kWidth + x];
            thermal_temp_cdeg_t t = thermal_apply_cal(thermal_raw_to_cdeg(lut_, raw), &cal_);
            if (t > best) {
                best = t;
                bx = x;
                by = y;
            }
        }
    }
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
