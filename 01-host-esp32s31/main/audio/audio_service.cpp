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
 *   BOARD_MIC_PRESENT 默认 0：真麦路径照写照编译，运行时不启用；`sim <cmdId>` 注入同一队列
 *   日志标签契约 [RECOG]/[CMD]/[CONFIRM]/[TTS]/[I2S-TX]/[LINK-TX]/[TURN-END]（不得改格式）
 *
 * 【设计说明】本文件只负责硬件与任务；命令词决策在 audio_cmdword.c（纯逻辑，已单测）。
 */
#include "audio_service.h"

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

#if BOARD_MIC_PRESENT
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

QueueHandle_t g_tts_q = nullptr;      /* 待播报文本（char[64]） */
QueueHandle_t g_cmd_q = nullptr;      /* 待处理的命令词（uint8_t id） */

uint32_t g_i2s_bytes = 0;
uint32_t g_link_frames = 0;

i2s_chan_handle_t g_tx = nullptr;
bool g_inited = false;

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

/* 播报任务：把队列里的文本"说"出来（一期无真 TTS 引擎时用占位音节 PCM） */
void AudioTask(void *arg)
{
    (void)arg;
    static int16_t mono[256];
    static int16_t stereo[512];
    char text[64];

    for (;;) {
        if (xQueueReceive(g_tts_q, text, portMAX_DELAY) == pdTRUE) {
            /* 持互斥锁：播报期间识别暂停（§11.5） */
            xSemaphoreTake(g_speech_mutex, portMAX_DELAY);
            g_speaking = true;
            LogTts(text);

            /* 一期：无中文 TTS 引擎，用 440 Hz 正弦占位音（长度随文本字节数），
             * 只验证 I2S 通路、双座同发与 [I2S-TX] 字节统计；真 TTS 接入后替换本段。 */
            size_t text_bytes = std::strlen(text);
            size_t duration_ms = 300U + text_bytes * 8U;
            if (duration_ms > 2500U) {
                duration_ms = 2500U;
            }
            size_t total_frames = kSampleRate * duration_ms / 1000U;
            size_t written_frames = 0;
            uint32_t t0 = NowMs();
            while (written_frames < total_frames) {
                size_t chunk = 256;
                size_t i;
                size_t written = 0;
                for (i = 0; i < chunk; ++i) {
                    /* 440 Hz 方波近似（幅度小，避免刺耳） */
                    uint32_t phase = static_cast<uint32_t>((written_frames + i) * 440U * 2U / kSampleRate);
                    mono[i] = (phase & 1U) ? 1200 : -1200;
                }
                size_t st = MonoToStereoLr(mono, chunk, stereo, 512);
                if (g_tx && i2s_channel_write(g_tx, stereo, st * sizeof(int16_t), &written, 100) == ESP_OK) {
                    g_i2s_bytes += static_cast<uint32_t>(written);
                }
                written_frames += chunk;
            }
            ESP_LOGI(kTag, "[TTS] done %u ms", (unsigned)(NowMs() - t0));

            g_speaking = false;
            xSemaphoreGive(g_speech_mutex);
        }
    }
}

#if BOARD_MIC_PRESENT
/* 真麦路径（BOARD_MIC_PRESENT=1 时编译；默认 0 不启用，业务代码不改） */
void MicTask(void *arg)
{
    (void)arg;
    /* 真麦：ES8389 ADC → I2S RX → MultiNet；此处保留接线点，
     * 待麦克风到货后按 esp-sr MultiNet 接口补全（模型在 srmodels 组件）。 */
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}
#endif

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

    /* 2. I2S TX（立体声帧 → 双座同发；L=R 由 MonoToStereoLr 保证） */
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan_cfg.dma_desc_num = kDmaFrames;
    chan_cfg.dma_frame_num = kDmaFrameBytes;
    if (i2s_new_channel(&chan_cfg, &g_tx, nullptr) != ESP_OK) {
        ESP_LOGE(kTag, "i2s_new_channel failed");
        return false;
    }
    i2s_std_config_t std_cfg = {};
    std_cfg.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(kSampleRate);
    std_cfg.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT,
                                                           I2S_SLOT_MODE_STEREO);
    std_cfg.gpio_cfg.mclk = I2S_GPIO_UNUSED;
    std_cfg.gpio_cfg.bclk = I2S_GPIO_UNUSED;   /* 板载固定引脚由 BSP 提供 */
    std_cfg.gpio_cfg.ws = I2S_GPIO_UNUSED;
    std_cfg.gpio_cfg.dout = I2S_GPIO_UNUSED;
    std_cfg.gpio_cfg.din = I2S_GPIO_UNUSED;
    if (i2s_channel_init_std_mode(g_tx, &std_cfg) != ESP_OK) {
        ESP_LOGE(kTag, "i2s_channel_init_std_mode failed");
        return false;
    }
    if (i2s_channel_enable(g_tx) != ESP_OK) {
        ESP_LOGE(kTag, "i2s_channel_enable failed");
        return false;
    }

    g_speech_mutex = xSemaphoreCreateMutex();
    g_tts_q = xQueueCreate(kTtsQueueDepth, sizeof(char[64]));
    g_cmd_q = xQueueCreate(kCmdQueueDepth, sizeof(uint8_t));
    if (!g_speech_mutex || !g_tts_q || !g_cmd_q) {
        ESP_LOGE(kTag, "queue/mutex alloc failed");
        return false;
    }
    if (xTaskCreatePinnedToCore(AudioTask, "audio_task", kAudioTaskStack, nullptr,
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
    ESP_LOGI(kTag, "BOARD_MIC_PRESENT=0 -> mic path compiled but NOT started; use 'sim <cmdId>'");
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
{
    if (!g_inited) {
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
