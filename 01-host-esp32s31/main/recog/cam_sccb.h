/**
 * @file cam_sccb.h
 * @brief OV2640/OV5640 SCCB（类 I2C）位 bang 驱动 —— 提示词 16 §4.3
 *
 * 契约来源：提示词 16 §4.1 落值表 / §4.3 驱动代码要求
 *
 * 【为什么用位 bang 而不是 I2C 外设】
 *   SCCB 与 I2C 时序兼容但不完全等同（OV 的 SCCB 对 ACK 位不严格，且
 *   部分芯片不支持 clock stretching）。用 GPIO 位 bang 最稳，也避免与外设
 *   总线的引脚复用冲突。提示词 16 §4.1 已规定 SCCB = IO39/IO55。
 *
 * 【引脚落值（§4.1，唯一来源 board_pins.h）】
 *   SCL = IO39（P1 第 12 脚，原 TP_RST 网络，板上 10K 上拉）
 *   SDA = IO55（P1 第 10 脚，原 TP_INT 网络，板上 10K 上拉）
 *   ⚠ 触摸 FPC 必须物理拔掉，否则与触摸芯片抢线
 *
 * 【电气】开漏（GPIO_MODE_INPUT_OUTPUT_OD）+ 外部/内部上拉，100 kHz
 */
#ifndef CAM_SCCB_H
#define CAM_SCCB_H

#include <stdint.h>
#include <stdbool.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* OV 传感器 8 位写地址（7 位地址 << 1，bit0=0 写） */
#define SCCB_ADDR_OV2640_W   0x60U   /* 7 位 0x30 */
#define SCCB_ADDR_OV5640_W   0x78U   /* 7 位 0x3C */
#define SCCB_ADDR_OV2640_R   0x61U   /* 读地址（SCCB 用 0x61 读） */

/* 只写 SCCB：OV 传感器的寄存器写不返回数据，故无"读寄存器"公共路径，
 * 读 PID 通过 SCCB 的"两段式"读（先写寄存器地址，再读）实现。 */

/**
 * @brief 初始化 SCCB 引脚（开漏 + 上拉），并把总线释放为空闲（双高）
 */
esp_err_t sccb_init(void);

/**
 * @brief 释放 SCCB 引脚（恢复为高阻输入，避免影响板载触摸网络）
 */
void sccb_deinit(void);

/**
 * @brief 写 8 位寄存器
 * @param dev_addr 8 位写地址（SCCB_ADDR_OV2640_W 等）
 * @param reg      寄存器地址（8 位传感器用单字节地址）
 * @param val      写入值
 */
esp_err_t sccb_write_reg(uint8_t dev_addr, uint8_t reg, uint8_t val);

/**
 * @brief 读 8 位寄存器
 *
 * OV 的 SCCB 读操作分两段：
 *   1) 写阶段：START + 设备写地址 + 寄存器地址 + STOP
 *   2) 读阶段：START + 设备读地址 + 读 1 字节 + NACK + STOP
 */
esp_err_t sccb_read_reg(uint8_t dev_addr_w, uint8_t dev_addr_r,
                        uint8_t reg, uint8_t *out);

/**
 * @brief 写任意字节序列（不自动插入寄存器帧）
 *
 * 用途：OV5640 用 16 位寄存器地址，需要一次写「地址高 + 地址低 + 数据」。
 *
 * @param dev_addr 8 位写地址
 * @param buf      待写字节序列
 * @param len      字节数
 */
esp_err_t sccb_write_reg_bytes(uint8_t dev_addr, const uint8_t *buf, size_t len);

/**
 * @brief 读传感器 PID（寄存器 0x0A 高字节 / 0x0B 低字节）
 *
 * @param pid_out 输出 16 位 PID，如 0x2640 / 0x5640
 * @return ESP_OK 读到有效 PID；ESP_ERR_NOT_FOUND 表示 0x0000/0xFFFF（无器件）
 *
 * 提示词 16 §4.3-5 要求 PID 自适应：0x2640 → OV2640 表；0x5640 → OV5640 表。
 */
esp_err_t sccb_read_pid(uint16_t *pid_out);

/**
 * @brief 扫描 SCCB 总线上常见 OV 写地址，返回第一个应答的设备地址
 * @return 0 表示无器件
 */
uint8_t sccb_probe(void);

/* 全总线扫描（诊断用）：打印 I2C0 上所有应答的 7 位地址 */
void sccb_scan_bus(void);

#ifdef __cplusplus
}
#endif

#endif /* CAM_SCCB_H */
