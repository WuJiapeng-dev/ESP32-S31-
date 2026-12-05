/**
 * @file main.cpp
 * @brief 模块 08 冒烟固件：验证契约 + 链路驱动在 esp32s31 / ESP-IDF v6.1 下编译链接通过
 *
 * 不烧录、不依赖外设：只打印一条与 Python 参考实现（00-shared/test/link_contract_ref.py）
 * 对拍的黄金向量，证明 C 实现与契约一致。
 *
 * 本模块引脚（§17）：UART1 TX=IO38 / RX=IO13(10K 上拉)，由 boards/cb_v1_1/board_pins.h 集中定义。
 */
#include <cstdio>
#include <cstring>

#include "esp_log.h"

#include "contract.h"
#include "link_proto.h"
#include "uart_link.h"

extern "C" void app_main(void) {
    static const char *kTag = "SMOKE08";

    /* 1. CRC 黄金向量（Python 参考实现同样得 0x29B1） */
    const uint8_t kCheck[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
    uint16_t crc = link_crc16(kCheck, sizeof(kCheck), LINK_CRC16_INIT);

    /* 2. 组一帧命令帧并与 Python 参考实现的字节序列对拍：
     *    参考: a55a030400 0a2e fb 4d8cd3  (cmd=10 前进? 否：cmd=0x0a=10=按键短按, arg=-1234, seq=77)
     *    期望: a5 5a 03 04 00 0a 2e fb 4d 8c d3
     */
    uint8_t payload[sizeof(link_cmd_payload_t)] = {};
    link_cmd_payload_t cmd = {};
    cmd.cmd = LINK_CMD_KEY_SHORT;   /* 10 */
    cmd.arg = -1234;
    cmd.seq = 77;
    link_encode_cmd(payload, &cmd);

    uint8_t frame[LINK_OVERHEAD_BYTES + sizeof(link_cmd_payload_t)] = {};
    size_t n = link_pack(frame, sizeof(frame), LINK_TYPE_CMD, payload, sizeof(payload));

    char hex[64] = {};
    for (size_t i = 0; i < n && (i * 2 + 2) < sizeof(hex); ++i) {
        std::snprintf(&hex[i * 2], 3, "%02x", frame[i]);
    }

    ESP_LOGI(kTag, "crc16(123456789)=0x%04X frame=%s bytes=%u", crc, hex, (unsigned)n);

    /* 3. 契约尺寸打印（与 §11.1 对照） */
    ESP_LOGI(kTag, "sizes: hotspot=%u log_rec=%u cmd=%u ack=%u status=%u overhead=%u",
             (unsigned)sizeof(hotspot_t), (unsigned)sizeof(log_rec_t),
             (unsigned)sizeof(link_cmd_payload_t), (unsigned)sizeof(link_ack_payload_t),
             (unsigned)sizeof(link_status_payload_t), (unsigned)LINK_OVERHEAD_BYTES);

    /* 4. 链路对象可实例化并可 Initialize（真机运行才继续；本冒烟不烧录） */
    GpioLink &link = Link();
    esp_err_t err = link.Initialize();
    ESP_LOGI(kTag, "GpioLink::Initialize -> %s", esp_err_to_name(err));
    if (err == ESP_OK) {
        (void)link.Stop();
    }

    ESP_LOGI(kTag, "SMOKE08 DONE");
}
