/**
 * @file audio_service.cpp
 * @brief 模块 04 · 3.4 语音硬件服务（ES8389 codec + I2S + PA_CTRL + ESP-SR MultiNet）
 *
 * 契约：audio_service.h / 00-shared（§3.4 / §11.4 / §11.5 / §17）
 *
 * 【本模块引脚落值（§17 板载座，不占 P1）】
 *   ES8389 I2C：SDA=IO0、SCL=IO1（与 OV2640 SCCB 共用总线，地址不同不冲突）
 *   I2S：板载固定引脚；16 kHz / 16 bit / **立体声帧 L=R=单声道 PCM**
 *   功放使能 PA_CTRL = **IO7**（U4/U5 双功放同使能）
 *   喇叭 SPKL/SPKR 双座 → 单只插任一座均响（§3.4）
 *
 * 【关键契约（段首回锚）】
 *   13 条命令词（contract.h voice_cmd_id_t 1–13），无唤醒词常开识别
 *   高危（闭合继电器/关闭装置）二次确认，pending_confirm ∈ {none,recog,arm,shutdown}，10 s 超时
 *   播报/识别互斥：播报期间丢麦帧防自激（§11.5）
 *   播报启动即置断电标志，≤2 s 断电不等播完（§3.4）
 *   BOARD_MIC_PRESENT = 1（2026-12-08 起）：板载双 MEMS 实测在位，启用 I2S RX 采集；
 *   ESP-SR 推理由 CONFIG_SR_MN_CN_MULTINET 决定，模型未就绪时只采集不推理
 *   日志标签契约 [RECOG]/[CMD]/[CONFIRM]/[TTS]/[I2S-TX]/[LINK-TX]/[TURN-END]（不得改格式）
 *
 * 【设计说明】本文件只负责硬件与任务；命令词决策在 audio_cmdword.c（纯逻辑，已单测）。
 */
#include "audio_service.h"

#include <cmath>
#include <cstring>
#include <cstdio>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/i2s_std.h"

#include "board_pins.h"

/* ES8389 编解码器（必须，否则 I2S 读回来全是静音） */
#include "driver/i2c_master.h"
#include "esp_codec_dev.h"
#include "esp_codec_dev_defaults.h"
#include "es8389_codec.h"

/*
 * ESP-SR 语音识别（MultiNet）—— 模型库未就绪时自动降级为"仅采集"。
 *
 * 【现状 2026-12-08】
 *   ESP-IDF v6.1 的 components/ 里**没有 esp-sr**，慧勤智远官方例程也未附带。
 *   ESP-SR 需要：
 *     1. 从 espressif/esp-sr 仓库拉组件（或组件管理器联网获取）
 *     2. 下载中文命令词模型（srmodels 资源包，约 10 MB）
 *     3. sdkconfig 打开 CONFIG_SR_MN_CN_MULTINET*
 *   这三项都未完成，故 CONFIG 未定义时只做麦克风采集（验证链路），不做推理。
 *
 * 【如何启用】把上面三项做完后，在 sdkconfig 打开对应的 SR 选项，
 *   本文件会自动编译 ESP-SR 分支（下面的 #ifdef 判断）。
 */
#if defined(CONFIG_SR_MN_CN_MULTINET) || defined(CONFIG_SR_MN_EN_MULTINET)
#define AUDIO_HAVE_ESPSR 1
#include "esp_mn_iface.h"
#include "esp_mn_models.h"
#include "model_path.h"
#endif

namespace {
constexpr const char *kTag = "AUDIO";

/* 音频参数（§3.4：16 kHz / 16 bit / 单声道 → 双座同发用 L=R 复制） */
constexpr uint32_t kSampleRate = 16000;
constexpr uint16_t kBitsPerSample = 16;
constexpr uint16_t kChannels = 2;          /* I2S 立体声帧，L=R 同内容 */
constexpr size_t kDmaFrameBytes = 512;
constexpr size_t kDmaFrames = 6;
constexpr size_t kTtsQueueDepth = 8;
constexpr size_t kCmdQueueDepth = 8;
constexpr int kAudioTaskPrio = 5;
constexpr size_t kAudioTaskStack = 6144;

/* 播报/识别互斥（§11.5） */
SemaphoreHandle_t g_speech_mutex = nullptr;
volatile bool g_speaking = false;
/* 2026-12-10：云端 ASR 录音期间置 true，MicTask 必须让出 I2S RX，
 * 否则两个任务抢同一个 DMA 通道，两边都读不到数据。 */
static volatile bool g_mic_recording = false;

QueueHandle_t g_tts_q = nullptr;      /* 待播报文本（char[64]） */
QueueHandle_t g_cmd_q = nullptr;      /* 待处理的命令词（uint8_t id） */

uint32_t g_i2s_bytes = 0;
uint32_t g_link_frames = 0;

i2s_chan_handle_t g_tx = nullptr;
/* RX 通道：仅在有麦克风时创建（BOARD_MIC_PRESENT=1） */
i2s_chan_handle_t g_rx = nullptr;
bool g_inited = false;
volatile uint32_t g_mic_bytes = 0;    /* 麦克风累计读到字节数（健康度观测） */

inline uint32_t NowMs() {
    return static_cast<uint32_t>(esp_timer_get_time() / 1000ULL);
}

/* [TTS] 标签：同时输出可读文本与 UTF-8 hex（与 04 约定一致） */
void LogTts(const char *text) {
    char hex[192];
    size_t n = std::strlen(text);
    size_t i;
    size_t pos = 0;
    for (i = 0; i < n && pos + 2 < sizeof(hex); ++i) {
        std::snprintf(&hex[pos], 3, "%02X", static_cast<unsigned char>(text[i]));
        pos += 2;
    }
    hex[pos] = '\0';
    ESP_LOGI(kTag, "[TTS] %s", text);
    ESP_LOGI(kTag, "[TTS] hex=%s", hex);
}

/* 把单声道 PCM 复制为立体声帧（L=R，§3.4 双座同发） */
size_t MonoToStereoLr(const int16_t *mono, size_t mono_samples, int16_t *stereo, size_t stereo_cap)
{
    size_t i;
    size_t max_frames = stereo_cap / 2U;
    if (mono_samples > max_frames) {
        mono_samples = max_frames;
    }
    for (i = 0; i < mono_samples; ++i) {
        stereo[i * 2U] = mono[i];
        stereo[i * 2U + 1U] = mono[i];
    }
    return mono_samples * 2U;   /* 写入的 int16 个数 */
}

/* 前置声明：Es8389SetDacRef 定义在文件后面的 ES8389 初始化块里，
 * 但 TtsTask / audio_play_test_tone 播放前后都要用它切 PLL 状态。 */
static void Es8389SetDacRef(bool enable);

/* 播报任务：把队列里的文本"说"出来（一期无真 TTS 引擎时用占位音节 PCM） */
void TtsTask(void *arg)
{
    (void)arg;
    static int16_t mono[256];
    static int16_t stereo[512];
    char text[64];

    for (;;) {
        if (xQueueReceive(g_tts_q, text, portMAX_DELAY) == pdTRUE) {
            /*
             * 持互斥锁：播报期间识别暂停（§11.5）
             *
             * 【P2-11 已知隐患，接入识别后必须重新设计】
             *   当前持锁最长 2500 ms（duration_ms 上限）。现在只有本任务争锁，
             *   所以没问题；一旦真麦识别跑起来（MicTask 也要拿这把锁喂 PCM），
             *   TTS 连续播 2.5 s 会直接把识别饿死。
             *   届时应改为"分片持锁 + 播报间隙让出"或改用队列解耦。
             */
            xSemaphoreTake(g_speech_mutex, portMAX_DELAY);
            g_speaking = true;

            /* 切到 DAC 态（PLL×4）+ 拉高 PA_CTRL(IO7) 使能双功放（§3.4） */
            Es8389SetDacRef(true);
            (void)gpio_set_level(static_cast<gpio_num_t>(BOARD_AUDIO_PA_CTRL_GPIO), 1);

            LogTts(text);

            /* 一期：无中文 TTS 引擎，用 440 Hz 方波占位音（长度随文本字节数），
             * 只验证 I2S 通路、双座同发与 [I2S-TX] 字节统计；真 TTS 接入后替换本段。 */
            size_t text_bytes = std::strlen(text);
            size_t duration_ms = 300U + text_bytes * 8U;
            if (duration_ms > 2500U) {
                duration_ms = 2500U;
            }
            size_t total_frames = kSampleRate * duration_ms / 1000U;
            size_t sent_frames = 0;
            uint32_t t0 = NowMs();
            while (sent_frames < total_frames) {
                size_t chunk = 256;
                if (chunk > (total_frames - sent_frames)) {
                    chunk = total_frames - sent_frames;
                }
                size_t i;
                size_t written = 0;
                for (i = 0; i < chunk; ++i) {
                    /* 440 Hz 方波近似（幅度小，避免刺耳） */
                    uint32_t phase = static_cast<uint32_t>((sent_frames + i) * 440U * 2U / kSampleRate);
                    mono[i] = (phase & 1U) ? 1200 : -1200;
                }
                size_t st = MonoToStereoLr(mono, chunk, stereo, 512);
                esp_err_t werr = ESP_FAIL;
                if (g_tx != nullptr) {
                    werr = i2s_channel_write(g_tx, stereo, st * sizeof(int16_t), &written, 100);
                }
                if (werr == ESP_OK) {
                    g_i2s_bytes += static_cast<uint32_t>(written);
                    /*
                     * 【P2-10 修复】进度按 I2S **实际写入**推进，不再盲加 chunk。
                     * 原实现 written_frames += chunk（固定 256 帧），
                     * 一旦 DMA 欠载导致 written < 请求量，进度仍是假的全速，
                     * [TTS] done 的毫秒数就偏乐观（听着还没播完就报告完成）。
                     */
                    size_t frames_done = written / (2U * sizeof(int16_t));  /* 立体声 16bit */
                    if (frames_done == 0U) {
                        /* 完全没写进去：稍等再试，避免死循环占满 CPU */
                        vTaskDelay(pdMS_TO_TICKS(2));
                    } else {
                        sent_frames += frames_done;
                    }
                } else {
                    /* 写失败：记一次并推进，避免卡死；欠载会被上层统计看出 */
                    ESP_LOGW(kTag, "[TTS] i2s write failed: %s", esp_err_to_name(werr));
                    sent_frames += chunk;
                    vTaskDelay(pdMS_TO_TICKS(2));
                }
            }
            ESP_LOGI(kTag, "[TTS] done %u ms (frames=%u, i2s_bytes=%u)",
                     (unsigned)(NowMs() - t0), (unsigned)sent_frames,
                     (unsigned)g_i2s_bytes);

            /* 停止后拉低 PA_CTRL 回静音，再切回 ADC 态（PLL×2）恢复录音 */
            (void)gpio_set_level(static_cast<gpio_num_t>(BOARD_AUDIO_PA_CTRL_GPIO), 0);
            Es8389SetDacRef(false);

            g_speaking = false;
            xSemaphoreGive(g_speech_mutex);
        }
    }
}

#if BOARD_MIC_PRESENT
/* 真麦采集任务（2026-12-08 由空循环改为真实采集）
 *
 * 链路：板载双 MEMS -> ES8389 ADC -> I2S RX(IO6) -> 本任务
 *
 * 本任务职责（当前实现）：
 *   1. 持续从 I2S RX 读 16k/16bit/立体声帧，统计字节数与 RMS 电平
 *   2. 供串口日志观测麦克风是否真的在工作（mic_bytes / mic_rms 递增）
 *
 * 尚未接入（如实标注）：ESP-SR MultiNet 语音识别推理。
 *   原因：ESP-SR 需要 wake word 模型 + mn 语言模型打包进 srmodels 组件，
 *   本工程当前 sdkconfig 未启用 CONFIG_SR_*，模型资源未就绪。
 *   接口点已留好：拿到模型后在本循环内把 PCM 喂给 MultiNet 即可，
 *   识别到命令词后调用 audio_sim_inject((uint8_t)cmd_id) 走同一队列。
 */
void MicTask(void *arg)
{
    (void)arg;
    constexpr size_t kReadBytes = 1024;   /* 立体声 16bit = 256 帧 */
    static int16_t buf[kReadBytes / sizeof(int16_t)];
    uint32_t last_log_ms = 0;

    /*
     * 【声道映射（按 SP32-S31 CB V1.1 原理图 SCH V1.1 第 3 页）】
     *   两个板载 LMA3729T381-OAS02 模拟 MEMS 麦克风，与 ES8389 是**交叉**接的：
     *     MIC1: OUT(pin4) --R25 0R--> ES_MIC2P(ES8389 pin22)
     *           MIC1 pin3 --R26 0R--> ES_MIC2N(ES8389 pin21)   ← 以自身 GND 作反相端（伪差分）
     *     MIC2: OUT(pin4) --R30 0R--> ES_MIC1P(ES8389 pin24)
     *           MIC2 pin3 --R31 0R--> ES_MIC1N(ES8389 pin23)
     *
     *   即：codec 的 MIC1 通道接的是 MIC2，codec 的 MIC2 通道接的是 MIC1。
     *   所以**不能**假设"I2S 左声道 = MIC1"。
     *
     *   本任务的处理：分别统计两个声道的 RMS/峰值，日志标注为
     *   "ch0(codec MIC1=MIC2)" 与 "ch1(codec MIC2=MIC1)"，
     *   需要单一声道做识别时再按用途择一，不在此处硬编码"左=MIC1"。
     */
    ESP_LOGI(kTag, "mic task started: I2S RX IO%d, %u Hz / 16 bit / stereo "
                   "(ch0 = codec MIC1 = board MIC2, ch1 = codec MIC2 = board MIC1, crossed)",
             BOARD_AUDIO_I2S_DIN_GPIO, (unsigned)kSampleRate);

    /* 每秒结算一次（任务要求：每秒一行 mic 统计，含 RMS / 峰值 / 丢帧） */
    int64_t acc0 = 0, acc1 = 0;
    int32_t peak0 = 0, peak1 = 0;
    uint32_t n0 = 0, n1 = 0;
    uint32_t read_err = 0;

    for (;;) {
        if (g_rx == nullptr) {
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }
        /*
         * 【2026-12-10 修复"语音说了没反应"的真正根因】
         *
         * 本任务死循环读 I2S RX；而云端 ASR 的 audio_record_pcm() 也要读
         * 同一个 I2S RX。两个任务抢一个 DMA 通道的结果：
         *   · MicTask 时不时能读到（日志 [MIC] 每秒正常）
         *   · audio_record_pcm() 读不到（实测 [MIC-TEST] 录音失败）
         * → 上传的 WAV 是空的 → ASR 返回空文本 → 说了没反应
         *
         * 修复：ASR 录音期间（g_mic_recording=true）本任务暂停读取，
         * 把 I2S RX 完全让给录音方；录音结束立刻恢复统计。
         */
        if (g_mic_recording) {
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        size_t got = 0;
        esp_err_t err = i2s_channel_read(g_rx, buf, sizeof(buf), &got, 100);
        if (err != ESP_OK || got == 0) {
            ++read_err;
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }
        g_mic_bytes += static_cast<uint32_t>(got);

        /* 累加两个声道（交错：偶数索引=ch0，奇数索引=ch1） */
        const size_t samples = got / sizeof(int16_t);
        for (size_t i = 0; i + 1 < samples; i += 2) {
            const int32_t s0 = buf[i];
            const int32_t s1 = buf[i + 1];
            acc0 += static_cast<int64_t>(s0) * s0;
            acc1 += static_cast<int64_t>(s1) * s1;
            if (s0 > peak0) { peak0 = s0; }
            if (-s0 > peak0) { peak0 = -s0; }
            if (s1 > peak1) { peak1 = s1; }
            if (-s1 > peak1) { peak1 = -s1; }
            ++n0;
            ++n1;
        }

        const uint32_t now = NowMs();
        if ((now - last_log_ms) >= 1000U) {
            const int32_t rms0 = (n0 > 0) ? static_cast<int32_t>(
                                     std::sqrt(static_cast<double>(acc0) / n0)) : 0;
            const int32_t rms1 = (n1 > 0) ? static_cast<int32_t>(
                                     std::sqrt(static_cast<double>(acc1) / n1)) : 0;
            ESP_LOGI(kTag,
                     "[MIC] 1s bytes=%u rms0=%d rms1=%d peak0=%d peak1=%d "
                     "err=%u (16bit full-scale 32767)",
                     (unsigned)g_mic_bytes, (int)rms0, (int)rms1,
                     (int)peak0, (int)peak1, (unsigned)read_err);
            /* 重置 1 秒窗口 */
            last_log_ms = now;
            acc0 = acc1 = 0;
            peak0 = peak1 = 0;
            n0 = n1 = 0;
            read_err = 0;
        }
    }
}
#endif

/* ===================================================================== */
/* ES8389 编解码器初始化                                                  */
/* ===================================================================== */
/*
 * 依据官方例程 20_recoding/components/BSP/MYES8389/myes8389.c
 * 把 ES8389 绑到我们已创建的 I2S tx/rx 句柄上，然后用 esp_codec_dev
 * 打开 IN(录音) 与 OUT(播放) 两个设备。
 *
 * 关键点：
 *   · is_master = false —— ES8389 作从机，时钟由 S31 的 BCLK 提供
 *   · no_mclk   = true  —— 板载无 MCLK
 *   · digital_mic = false —— 板载是模拟 MEMS 麦
 *   · pa_pin = -1       —— PA_CTRL(IO7) 由本文件自己管，不交 codec 驱动
 */
static const audio_codec_if_t *s_codec_if = nullptr;
static const audio_codec_data_if_t *s_data_if = nullptr;
static esp_codec_dev_handle_t s_rec_dev = nullptr;
static esp_codec_dev_handle_t s_play_dev = nullptr;
static bool s_codec_ready = false;
static const audio_codec_ctrl_if_t *s_ctrl_if = nullptr;

/*
 * ES8389 的 ADC / DAC 两种工作态，参考时钟倍频不同（厂商 myes8389.c 的做法）：
 *   录音态（ADC 设备，PLL×2）: 0x23 bit7=0, 0xF0 bit3=0, 0x05=0x55, 0x06=0x84,
 *                              0x07=0xD0, 0x09=0xC1
 *   播放态（DAC 设备，PLL×4）: 0x23 bit7=1, 0xF0 bit3=1, 0x05=0x45, 0x06=0x24,
 *                              0x07=0xC0, 0x09=0xD1
 *
 * 【为什么必须切】MCLK 悬空（R56 NC），ES8389 只能从 BCLK 派生时钟。
 *   厂商实现里 DAC 与 ADC 需要的 PLL 倍频不同，同一时刻只能处一种状态。
 *   本项目不是全双工同时录放，而是"识别完 → 播报"，因此在播报前后切换即可。
 */
static void Es8389SetDacRef(bool enable)
{
    if (s_ctrl_if == nullptr) {
        return;
    }
    uint8_t v = 0;
    const struct { uint8_t reg; uint8_t play; uint8_t rec; } kTbl[] = {
        {0x05, 0x45, 0x55},
        {0x06, 0x24, 0x84},
        {0x07, 0xC0, 0xD0},
        {0x09, 0xD1, 0xC1},
    };
    /* 0x23 bit7 与 0xF0 bit3 是读改写 */
    (void)s_ctrl_if->read_reg(s_ctrl_if, 0x23, 1, &v, 1);
    v = enable ? static_cast<uint8_t>(v | 0x80) : static_cast<uint8_t>(v & ~0x80);
    (void)s_ctrl_if->write_reg(s_ctrl_if, 0x23, 1, &v, 1);

    (void)s_ctrl_if->read_reg(s_ctrl_if, 0xF0, 1, &v, 1);
    v = enable ? static_cast<uint8_t>(v | 0x08) : static_cast<uint8_t>(v & ~0x08);
    (void)s_ctrl_if->write_reg(s_ctrl_if, 0xF0, 1, &v, 1);

    for (size_t i = 0; i < sizeof(kTbl) / sizeof(kTbl[0]); ++i) {
        uint8_t val = enable ? kTbl[i].play : kTbl[i].rec;
        (void)s_ctrl_if->write_reg(s_ctrl_if, kTbl[i].reg, 1, &val, 1);
    }
}

static esp_err_t InitEs8389(void)
{
    if (s_codec_ready) {
        return ESP_OK;
    }

    /* 1. I2C 控制总线（与摄像头 SCCB 共用 IO0/IO1，地址不同不冲突）
     *    若摄像头已先建好 I2C0，则复用，不重复创建（否则 ESP_ERR_INVALID_STATE）。 */
    i2c_master_bus_handle_t bus = nullptr;
    if (i2c_master_get_bus_handle(I2C_NUM_0, &bus) != ESP_OK || bus == nullptr) {
        i2c_master_bus_config_t bus_cfg = {};
        bus_cfg.i2c_port = I2C_NUM_0;
        bus_cfg.sda_io_num = static_cast<gpio_num_t>(BOARD_AUDIO_I2C_SDA_GPIO);
        bus_cfg.scl_io_num = static_cast<gpio_num_t>(BOARD_AUDIO_I2C_SCL_GPIO);
        bus_cfg.clk_source = I2C_CLK_SRC_DEFAULT;
        bus_cfg.glitch_ignore_cnt = 7;
        bus_cfg.flags.enable_internal_pullup = true;
        esp_err_t err = i2c_new_master_bus(&bus_cfg, &bus);
        if (err != ESP_OK) {
            ESP_LOGW(kTag, "i2c_new_master_bus failed: %s", esp_err_to_name(err));
            return err;
        }
        ESP_LOGI(kTag, "created I2C0 bus for ES8389 (SDA=IO%d SCL=IO%d)",
                 BOARD_AUDIO_I2C_SDA_GPIO, BOARD_AUDIO_I2C_SCL_GPIO);
    } else {
        ESP_LOGI(kTag, "reuse existing I2C0 bus for ES8389");
    }

    /* 2. 编解码器 I2C 控制接口 */
    audio_codec_i2c_cfg_t i2c_cfg = {};
    i2c_cfg.addr = ES8389_CODEC_DEFAULT_ADDR;
    i2c_cfg.bus_handle = bus;
    const audio_codec_ctrl_if_t *ctrl_if = audio_codec_new_i2c_ctrl(&i2c_cfg);
    if (ctrl_if == nullptr) {
        ESP_LOGE(kTag, "audio_codec_new_i2c_ctrl failed");
        return ESP_FAIL;
    }
    s_ctrl_if = ctrl_if;   /* 保存，供 Es8389SetDacRef() 做 PLL 切换 */

    /* 3. I2S 数据接口（复用已建的 tx/rx 句柄） */
    audio_codec_i2s_cfg_t i2s_cfg = {};
    i2s_cfg.port = I2S_NUM_0;
    i2s_cfg.rx_handle = g_rx;
    i2s_cfg.tx_handle = g_tx;
    s_data_if = audio_codec_new_i2s_data(&i2s_cfg);
    if (s_data_if == nullptr) {
        ESP_LOGE(kTag, "audio_codec_new_i2s_data failed");
        return ESP_FAIL;
    }

    /* 4. GPIO 接口（编码器内部用，这里不接管 IO7） */
    const audio_codec_gpio_if_t *gpio_if = audio_codec_new_gpio();
    if (gpio_if == nullptr) {
        ESP_LOGE(kTag, "audio_codec_new_gpio failed");
        return ESP_FAIL;
    }

    /* 5. ES8389 配置 */
    es8389_codec_cfg_t codec_cfg = {};
    codec_cfg.ctrl_if = ctrl_if;
    codec_cfg.gpio_if = gpio_if;
    codec_cfg.sys_cfg.is_master = false;   /* 从机 */
    codec_cfg.sys_cfg.no_mclk = true;      /* 无 MCLK */
    codec_cfg.adc_cfg.digital_mic = false; /* 模拟 MEMS 麦 */
    codec_cfg.adc_cfg.label = "FL,FR";
    codec_cfg.dac_cfg.ref_enable = false;  /* 默认 ADC 设备态 */
    codec_cfg.pa_cfg.pa_pin = -1;          /* PA 由本文件管 */
    codec_cfg.pa_cfg.pa_active_low = false;

    s_codec_if = es8389_codec_new(&codec_cfg);
    if (s_codec_if == nullptr) {
        ESP_LOGE(kTag, "es8389_codec_new failed");
        return ESP_FAIL;
    }

    /* 6. 两套 esp_codec_dev 包装 */
    esp_codec_dev_cfg_t rec_cfg = {};
    rec_cfg.dev_type = ESP_CODEC_DEV_TYPE_IN;
    rec_cfg.codec_if = s_codec_if;
    rec_cfg.data_if = s_data_if;
    s_rec_dev = esp_codec_dev_new(&rec_cfg);

    esp_codec_dev_cfg_t play_cfg = {};
    play_cfg.dev_type = ESP_CODEC_DEV_TYPE_OUT;
    play_cfg.codec_if = s_codec_if;
    play_cfg.data_if = s_data_if;
    s_play_dev = esp_codec_dev_new(&play_cfg);

    if (s_rec_dev == nullptr || s_play_dev == nullptr) {
        ESP_LOGE(kTag, "esp_codec_dev_new failed");
        return ESP_FAIL;
    }

    /* 7. 打开录音（这一步才真正使能 ADC！） */
    esp_codec_dev_sample_info_t fs = {};
    fs.bits_per_sample = 16;
    fs.channel = 2;
    fs.channel_mask = 0x03;
    fs.sample_rate = kSampleRate;
    int rc = esp_codec_dev_open(s_rec_dev, &fs);
    if (rc != ESP_CODEC_DEV_OK) {
        ESP_LOGW(kTag, "record dev open failed: %d", rc);
        return ESP_FAIL;
    }
    /* ADC 增益 30 dB（官方例程用值） */
    (void)esp_codec_dev_set_in_gain(s_rec_dev, 30.0f);

    /*
     * 8. 打开播放（DAC 输出 LOUTP/LOUTN + ROUTP/ROUTN）
     *
     * 【注意】打开播放设备不会立刻切换 PLL；真正切到 DAC 态由 TtsTask 在
     *   每次播报前调用 Es8389SetDacRef(true) 完成（厂商实现就是这样做的）。
     *   这里先打开是为了拿到可用的 s_play_dev 句柄并设置音量。
     */
    rc = esp_codec_dev_open(s_play_dev, &fs);
    if (rc != ESP_CODEC_DEV_OK) {
        ESP_LOGW(kTag, "play dev open failed: %d (speaker will be silent)", rc);
    } else {
        (void)esp_codec_dev_set_out_vol(s_play_dev, 60);   /* 0–100，留余量防削顶 */
        ESP_LOGI(kTag, "DAC opened: LOUTP/LOUTN -> U4 -> SPKL, "
                       "ROUTP/ROUTN -> U5 -> SPKR (BTL: never ground either speaker terminal)");
    }

    s_codec_ready = true;
    ESP_LOGI(kTag, "ES8389 ready: ADC+DAC opened 16k/16bit/stereo, ADC gain=30dB "
                   "(I2C SDA=IO%d SCL=IO%d)", BOARD_AUDIO_I2C_SDA_GPIO, BOARD_AUDIO_I2C_SCL_GPIO);
    return ESP_OK;
}

}  // namespace

/* ===================================================================== */
/* 对外接口                                                              */
/* ===================================================================== */
bool audio_service_init(void)
{
    if (g_inited) {
        return true;
    }

    /* 1. 功放使能 PA_CTRL = IO7（§17：U4/U5 双功放同使能） */
    gpio_config_t io = {};
    io.pin_bit_mask = (1ULL << BOARD_AUDIO_PA_CTRL_GPIO);
    io.mode = GPIO_MODE_OUTPUT;
    io.pull_down_en = GPIO_PULLDOWN_DISABLE;
    io.pull_up_en = GPIO_PULLUP_DISABLE;
    io.intr_type = GPIO_INTR_DISABLE;
    if (gpio_config(&io) != ESP_OK) {
        ESP_LOGE(kTag, "PA_CTRL(IO%d) config failed", BOARD_AUDIO_PA_CTRL_GPIO);
        return false;
    }
    /* 初始关闭功放，避免上电爆音 */
    gpio_set_level(static_cast<gpio_num_t>(BOARD_AUDIO_PA_CTRL_GPIO), 0);

    /* 2. I2S 引脚配置
     *    【2026-12-08 修正】此前 bclk/ws/dout/din 全填 I2S_GPIO_UNUSED，
     *    注释写"由 BSP 提供"但实际没有 BSP 层，等于 I2S 从未真正接线。
     *    引脚以官方例程 myi2s.h 为准：
     *      BCLK=IO3 / WS=IO4 / DOUT=IO5 / DIN=IO6 / MCLK=无
     *    TX(播放) 与 RX(录音) 共用同一组 BCLK/WS（I2S 全双工同通道）。 */
    i2s_chan_config_t chan_cfg =
        I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan_cfg.dma_desc_num = kDmaFrames;
    chan_cfg.dma_frame_num = kDmaFrameBytes;
    /* 需要 RX 时一次性申请 TX+RX 两个句柄（共用同一 I2S port） */
    if (i2s_new_channel(&chan_cfg, &g_tx,
                        (BOARD_MIC_PRESENT != 0) ? &g_rx : nullptr) != ESP_OK) {
        ESP_LOGE(kTag, "i2s_new_channel failed");
        return false;
    }

    i2s_std_config_t std_cfg = {};
    std_cfg.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(kSampleRate);
    std_cfg.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT,
                                                           I2S_SLOT_MODE_STEREO);
    std_cfg.gpio_cfg.mclk = (BOARD_AUDIO_I2S_MCLK_GPIO >= 0)
                                ? static_cast<gpio_num_t>(BOARD_AUDIO_I2S_MCLK_GPIO)
                                : I2S_GPIO_UNUSED;
    std_cfg.gpio_cfg.bclk = static_cast<gpio_num_t>(BOARD_AUDIO_I2S_BCLK_GPIO);
    std_cfg.gpio_cfg.ws = static_cast<gpio_num_t>(BOARD_AUDIO_I2S_WS_GPIO);
    std_cfg.gpio_cfg.dout = static_cast<gpio_num_t>(BOARD_AUDIO_I2S_DOUT_GPIO);
    std_cfg.gpio_cfg.din = static_cast<gpio_num_t>(BOARD_AUDIO_I2S_DIN_GPIO);
    std_cfg.gpio_cfg.invert_flags.mclk_inv = false;
    std_cfg.gpio_cfg.invert_flags.bclk_inv = false;
    std_cfg.gpio_cfg.invert_flags.ws_inv = false;

    if (i2s_channel_init_std_mode(g_tx, &std_cfg) != ESP_OK) {
        ESP_LOGE(kTag, "i2s_channel_init_std_mode(TX) failed");
        return false;
    }
    if (i2s_channel_enable(g_tx) != ESP_OK) {
        ESP_LOGE(kTag, "i2s_channel_enable(TX) failed");
        return false;
    }

    /* 3. I2S RX（麦克风录音）—— 与 TX 共用 BCLK/WS，只开 din 方向 */
    if (g_rx != nullptr) {
        if (i2s_channel_init_std_mode(g_rx, &std_cfg) != ESP_OK) {
            ESP_LOGW(kTag, "i2s_channel_init_std_mode(RX) failed -> mic disabled");
            i2s_del_channel(g_rx);
            g_rx = nullptr;
        } else if (i2s_channel_enable(g_rx) != ESP_OK) {
            ESP_LOGW(kTag, "i2s_channel_enable(RX) failed -> mic disabled");
            i2s_del_channel(g_rx);
            g_rx = nullptr;
        }
    }

    /*
     * 4. ES8389 编解码器初始化（关键！）
     *
     * 【2026-12-08 实机发现】只有 I2S 通道而没初始化 ES8389 时，
     *   I2S 能读回数据但**全是 0**（实测 rms=0、bytes 一直在涨）：
     *   ADC 根本没使能，I2S 读到的是静音。
     *
     * 官方例程 20_recoding 的链路：
     *   ES8389(I2C 控制) + I2S(rx/tx 句柄) + esp_codec_dev 包装
     *   -> esp_codec_dev_open(IN) 才会真正开 ADC
     *
     * 本工程按同样方式接线，但 I2C 总线复用已有的一条
     * （与摄像头 SCCB 同源 IO0/IO1，地址不同不冲突）。
     */
    if (g_rx != nullptr) {
        esp_err_t cerr = InitEs8389();
        if (cerr != ESP_OK) {
            ESP_LOGW(kTag, "ES8389 init failed (%s) -> mic will read silence",
                     esp_err_to_name(cerr));
        }
    }

    g_speech_mutex = xSemaphoreCreateMutex();
    g_tts_q = xQueueCreate(kTtsQueueDepth, sizeof(char[64]));
    g_cmd_q = xQueueCreate(kCmdQueueDepth, sizeof(uint8_t));
    if (!g_speech_mutex || !g_tts_q || !g_cmd_q) {
        ESP_LOGE(kTag, "queue/mutex alloc failed");
        return false;
    }
    if (xTaskCreatePinnedToCore(TtsTask, "tts", kAudioTaskStack, nullptr,
                                kAudioTaskPrio, nullptr, 0) != pdPASS) {
        ESP_LOGE(kTag, "audio task create failed");
        return false;
    }

    g_inited = true;
    ESP_LOGI(kTag, "audio ready: 16k/16bit/stereo L=R, PA_CTRL=IO%d, mic_present=%d",
             BOARD_AUDIO_PA_CTRL_GPIO, BOARD_MIC_PRESENT);
    return true;
}

bool audio_service_start(void)
{
    if (!g_inited) {
        return false;
    }
#if BOARD_MIC_PRESENT
    if (xTaskCreatePinnedToCore(MicTask, "mic_task", 8192, nullptr, 6, nullptr, 0) != pdPASS) {
        ESP_LOGE(kTag, "mic task create failed");
        return false;
    }
    ESP_LOGI(kTag, "MultiNet mic path started");
#else
    ESP_LOGW(kTag, "BOARD_MIC_PRESENT=0 -> mic path NOT started; use 'sim <cmdId>' injection");
#endif
    return true;
}

bool audio_speak(const char *text)
{
    if (!g_inited || !text) {
        return false;
    }
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%s", text);
    if (xQueueSend(g_tts_q, buf, 0) != pdTRUE) {
        ESP_LOGW(kTag, "tts queue full, dropped");
        return false;
    }
    /* 播报启动即置标志（主状态机据此 ≤2 s 内断电，不等播完，§3.4） */
    return true;
}

bool audio_speak_phrase(audio_fixed_phrase_t id)
{
    return audio_speak(audio_fixed_phrase(id));
}

bool audio_is_speaking(void)
{
    return g_speaking;
}

bool audio_sim_inject(uint8_t cmd_id)
{
    if (!g_inited || cmd_id < VOICE_CMD_MIN || cmd_id > VOICE_CMD_MAX) {
        return false;
    }
    /* sim 注入进入与真麦命中完全相同的命令队列（§04 仿真约定） */
    if (xQueueSend(g_cmd_q, &cmd_id, 0) != pdTRUE) {
        return false;
    }
    ESP_LOGI(kTag, "[RECOG] src=sim id=%u conf=100", (unsigned)cmd_id);
    return true;
}

void audio_service_poll(audio_recognized_cb_t on_recog, audio_turn_end_cb_t on_turn_end)
{
    uint8_t cmd_id = 0;
    while (g_cmd_q && xQueueReceive(g_cmd_q, &cmd_id, 0) == pdTRUE) {
        audio_recog_t r;
        char tts[64];
        uint32_t start_ms = NowMs();
        uint32_t i2s0 = g_i2s_bytes;
        uint32_t link0 = g_link_frames;

        /* 本函数只把识别结果交给决策层（audio_cmdword.c 由 Application 调用）；
         * 为避免在音频任务里做业务判断，这里把原始 id 通过回调传出。 */
        std::memset(&r, 0, sizeof(r));
        r.cmd_id = cmd_id;
        r.source = AUDIO_SRC_SIM;
        r.confidence = 100;
        ESP_LOGI(kTag, "[CMD] id=%u", (unsigned)cmd_id);
        if (on_recog) {
            on_recog(&r);
        }
        tts[0] = '\0';
        if (on_turn_end) {
            on_turn_end(cmd_id, g_i2s_bytes - i2s0, g_link_frames - link0, NowMs() - start_ms);
        }
        (void)tts;
    }
}

uint32_t audio_take_i2s_bytes(void)
{
    uint32_t v = g_i2s_bytes;
    g_i2s_bytes = 0;
    return v;
}

uint32_t audio_take_link_frames(void)
{
    uint32_t v = g_link_frames;
    g_link_frames = 0;
    return v;
}

bool audio_self_test(char *reason, uint32_t cap)
{    if (!g_inited) {
        if (reason && cap) {
            std::snprintf(reason, cap, "audio not initialized");
        }
        return false;
    }
    if (!g_tx) {
        if (reason && cap) {
            std::snprintf(reason, cap, "i2s tx channel missing");
        }
        return false;
    }
    if (reason && cap) {
        std::snprintf(reason, cap, "ok (PA_CTRL=IO%d, %u Hz stereo L=R)", BOARD_AUDIO_PA_CTRL_GPIO,
                      (unsigned)kSampleRate);
    }
    return true;
}
/* ===================================================================== */
/* 播放测试音（验收用：确认 SPKL / SPKR 均出声）                          */
/* ===================================================================== */
bool audio_play_test_tone(uint32_t freq_hz, uint32_t ms)
{
    if (!g_inited || g_tx == nullptr) {
        ESP_LOGW(kTag, "test tone skipped: audio not ready");
        return false;
    }
    if (freq_hz < 100U) {
        freq_hz = 100U;
    }
    if (ms == 0U) {
        ms = 200U;
    }
    if (ms > 2000U) {
        ms = 2000U;
    }

    static int16_t mono[256];
    static int16_t stereo[512];

    /* 与 TTS 相同的通路：切 DAC 态 + 使能功放 */
    Es8389SetDacRef(true);
    (void)gpio_set_level(static_cast<gpio_num_t>(BOARD_AUDIO_PA_CTRL_GPIO), 1);

    const size_t total_frames = static_cast<size_t>(kSampleRate) * ms / 1000U;
    size_t sent = 0;
    const uint32_t t0 = NowMs();
    while (sent < total_frames) {
        size_t chunk = 256;
        if (chunk > (total_frames - sent)) {
            chunk = total_frames - sent;
        }
        for (size_t i = 0; i < chunk; ++i) {
            /* 方波（幅度 2000，约 -24 dBFS，够听但不刺耳） */
            const uint32_t phase =
                static_cast<uint32_t>((sent + i) * freq_hz * 2U / kSampleRate);
            mono[i] = (phase & 1U) ? 2000 : -2000;
        }
        /* 单声道复制到 L/R（BOARD_AUDIO_SPEAKER_L_R_SAME=1）：
         * U4(SPKL) 与 U5(SPKR) 收到同一份单声道内容，故两座同响。 */
        const size_t st = MonoToStereoLr(mono, chunk, stereo, 512);
        size_t written = 0;
        const esp_err_t werr =
            i2s_channel_write(g_tx, stereo, st * sizeof(int16_t), &written, 100);
        if (werr == ESP_OK && written > 0U) {
            g_i2s_bytes += static_cast<uint32_t>(written);
            const size_t frames = written / (2U * sizeof(int16_t));
            sent += (frames > 0U) ? frames : chunk;
        } else {
            ESP_LOGW(kTag, "test tone write failed: %s", esp_err_to_name(werr));
            sent += chunk;
            vTaskDelay(pdMS_TO_TICKS(2));
        }
    }

    /* 静音 + 切回 ADC 态 */
    (void)gpio_set_level(static_cast<gpio_num_t>(BOARD_AUDIO_PA_CTRL_GPIO), 0);
    Es8389SetDacRef(false);

    ESP_LOGI(kTag, "[TONE] %u Hz for %u ms done (%u ms elapsed, i2s_bytes=%u)",
             (unsigned)freq_hz, (unsigned)ms, (unsigned)(NowMs() - t0),
             (unsigned)g_i2s_bytes);
    return true;
}

/* ===================================================================== */
/* 云端语音支持：任意 PCM 录音 / 播放（2026-12-08 新增）                 */
/*                                                                        */
/* 为什么需要：原 audio_service 只有"占位音节"播报与周期性麦克风统计，    */
/* 没有对外提供「录一段 PCM」与「播一段外部 PCM」的能力，而云端 TTS/ASR   */
/* 正需要这两件事。这里只加两个最薄的接口，复用已有的                    */
/* Es8389SetDacRef()（ADC/DAC 态切换）与 I2S 句柄，不改原有逻辑。         */
/* ===================================================================== */

/** 播报用的立体声缓冲（L=R），8 KB 单声道对应 16 KB */
static int16_t s_pcm_mono[1024];
static int16_t s_pcm_stereo[2048];

bool audio_play_pcm_begin(void)
{
    if (!g_inited || g_tx == nullptr) {
        return false;
    }
    /* 播放期间禁止麦克风喂识别（防自激），与原 TTS 一致 */
    g_speaking = true;
    Es8389SetDacRef(true);
    (void)gpio_set_level(static_cast<gpio_num_t>(BOARD_AUDIO_PA_CTRL_GPIO), 1);
    return true;
}

bool audio_play_pcm_write(const int16_t *mono, size_t samples)
{
    if (!g_inited || g_tx == nullptr || mono == nullptr || samples == 0U) {
        return false;
    }
    size_t off = 0;
    while (off < samples) {
        size_t n = samples - off;
        if (n > (sizeof(s_pcm_mono) / sizeof(s_pcm_mono[0]))) {
            n = sizeof(s_pcm_mono) / sizeof(s_pcm_mono[0]);
        }
        const size_t st = MonoToStereoLr(mono + off,
                                        n,
                                        s_pcm_stereo,
                                        sizeof(s_pcm_stereo) / sizeof(s_pcm_stereo[0]));
        size_t written = 0;
        const esp_err_t err = i2s_channel_write(g_tx, s_pcm_stereo,
                                               st * sizeof(int16_t), &written, 200);
        if (err != ESP_OK) {
            ESP_LOGW(kTag, "play_pcm write failed: %s", esp_err_to_name(err));
            return false;
        }
        g_i2s_bytes += static_cast<uint32_t>(written);
        off += n;
    }
    return true;
}

void audio_play_pcm_end(void)
{
    if (!g_inited) {
        return;
    }
    (void)gpio_set_level(static_cast<gpio_num_t>(BOARD_AUDIO_PA_CTRL_GPIO), 0);
    Es8389SetDacRef(false);
    g_speaking = false;
}

/**
 * @brief 录入一段单声道 16 kHz PCM（阻塞）
 *
 * 与 MicTask 共用 I2S RX，所以调用方必须保证不在播报期间调用
 * （播报会切 DAC 态，RX 数据无意义）。本工程里 ASR 与播报严格串行。
 */
bool audio_record_pcm(int16_t *mono, size_t samples, uint32_t timeout_ms)
{
    if (!g_inited || g_rx == nullptr || mono == nullptr || samples == 0U) {
        return false;
    }
    /*
     * 【2026-12-10 关键修复】抢占 I2S RX
     *
     * MicTask 在死循环读同一个 g_rx，两边竞争导致本函数读不到数据
     * （实机：* [MIC-TEST] 录音失败 / rms=0）。这里先置标志让 MicTask
     * 停下，再等它走完当前一轮，然后独占读取。
     */
    g_mic_recording = true;
    vTaskDelay(pdMS_TO_TICKS(60));

    static int16_t s_rec_buf[512 * 2];   /* 立体声帧，读左声道 */
    size_t got = 0;
    const uint32_t t0 = NowMs();
    esp_err_t last_err = ESP_OK;
    while (got < samples) {
        if ((NowMs() - t0) > timeout_ms) {
            ESP_LOGW(kTag, "record timeout: %u/%u samples (last_err=%s)",
                     (unsigned)got, (unsigned)samples, esp_err_to_name(last_err));
            break;
        }
        size_t want = samples - got;
        if (want > 512U) {
            want = 512U;
        }
        size_t bytes = 0;
        const esp_err_t err = i2s_channel_read(g_rx, s_rec_buf, want * 2U * sizeof(int16_t),
                                               &bytes, 200);
        last_err = err;
        if (err != ESP_OK || bytes == 0U) {
            vTaskDelay(pdMS_TO_TICKS(2));
            continue;
        }
        const size_t frames = bytes / (2U * sizeof(int16_t));
        for (size_t i = 0; i < frames && got < samples; ++i) {
            mono[got++] = s_rec_buf[i * 2];   /* 取左声道 */
        }
    }

    /* 交还麦克风给 MicTask */
    g_mic_recording = false;
    return got >= samples;
}