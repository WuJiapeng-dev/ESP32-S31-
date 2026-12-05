/**
 * @file element_map.h
 * @brief 模块 01 · 3.1 OV2640 识别与元件地图（JSON 编解码 + 原子落盘 + 降级）—— 头文件
 *
 * 契约来源：《项目总起大纲》§3.1 / §11.1（element_map）/ §11.4（存储）/ §6；提示词 01。
 *
 * 【地图契约（§11.1 逐字）】
 *   {"ver":1,"img_w":640,"img_h":480,
 *    "items":[{"id":n,"ref":"U3","name":"...","cat":"regulator","bbox":[x,y,w,h]}]}
 *   bbox 为 OV2640 VGA 像素坐标（见 contract.h element_map_t）
 *
 * 【存储策略（§3.1 / §11.4）】
 *   - 主存：TF 卡 FAT32 JSON 文件（原子落盘：写 .tmp → fsync → rename）
 *   - NVS 只存 **指针 + CRC**（map/map_ptr、map/map_crc）与**小地图缓存**（TF 缺失时回退）
 *   - 内存：PSRAM（element_map_t 约 11 KB，**禁止栈分配**，见 README_03 约束）
 *
 * 【识别流程（§3.1）】
 *   触发（开机无缓存 / 语音"重新识别电路板"）→ 屏幕切摄像头预览 → 上云识别 →
 *   结果（元件框+名称）叠加摄像头画面供人工核对 → 用户说"确认" → 锁定地图（内存生效）→
 *   播"识别成功" → 屏幕自动切回热像；核对不符说"重新识别电路板"重拍。
 *   清晰度预筛（拉普拉斯方差）**仅作辅助提示，不作硬判据**（§3.1）。
 *
 * 【降级（§3.1 / §7.14）】
 *   脱机复用已保存地图；无缓存且断网时播"电路板某区域异常发热"，屏幕常驻
 *   "仅区域告警，无法定位元器件"。
 *
 * 【引脚落值（§17 板载 DVP 座）】
 *   SDA=IO0、SCL=IO1、D0–D7=IO46–IO53、PCLK=IO54、VSYNC=IO56、HSYNC=IO57、
 *   PWDN=IO42、RESET=IO60（与 LCD_RST 同网络）、LED_EN 悬空
 *
 * 本文件为**纯逻辑 + 文件 IO 抽象**（存储/网络通过回调注入），可单测。
 */
#ifndef ELEMENT_MAP_H
#define ELEMENT_MAP_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#include "contract.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ===================================================================== */
/* 1. JSON 编解码（§11.1 element_map）                                    */
/* ===================================================================== */

/**
 * @brief 把地图序列化为 §11.1 JSON
 * @param map 地图
 * @param out 输出缓冲（可为 NULL 用于探测长度）
 * @param cap 容量
 * @return 所需/已写字节数（不含结尾 0）；缓冲不足时返回所需长度且 out 不被截断写坏
 */
size_t element_map_to_json(const element_map_t *map, char *out, size_t cap);

/**
 * @brief 从 §11.1 JSON 解析地图
 *
 * 解析器为手写最小 JSON 扫描（不引入 cJSON 依赖，F103/主机都能跑），
 * 只接受契约字段；缺字段或 ver != 1 → 失败。
 *
 * @param json 输入
 * @param len  长度
 * @param map  输出（调用方提供存储，**不可栈上分配**）
 * @return true 解析成功
 */
bool element_map_from_json(const char *json, size_t len, element_map_t *map);

/** @brief 地图 CRC32（用于 NVS map/map_crc 校验） */
uint32_t element_map_crc32(const element_map_t *map);

/** @brief 地图基本校验：ver/img_w/img_h 正确、bbox 在画面内、ref 非空 */
bool element_map_validate(const element_map_t *map);

/* ===================================================================== */
/* 2. 存储抽象（TF 卡 / NVS，通过回调注入 → 可单测）                       */
/* ===================================================================== */
typedef struct {
    /* 写临时文件（返回 1 成功）；随后 rename 完成原子替换 */
    uint8_t (*write_tmp)(const char *path, const void *data, size_t len);
    /* 原子替换：把 tmp 重命名为正式文件 */
    uint8_t (*rename_tmp)(const char *tmp_path, const char *final_path);
    /* 读文件（返回读取字节数，-1 失败） */
    int32_t (*read_file)(const char *path, void *buf, size_t cap);
    /* 写/读 NVS 指针与 CRC（map_ptr / map_crc / 小地图缓存） */
    uint8_t (*nvs_set_blob)(const char *key, const void *data, size_t len);
    int32_t (*nvs_get_blob)(const char *key, void *buf, size_t cap);
} map_store_hal_t;

#define MAP_PATH_PRIMARY   "/sdcard/map.json"
#define MAP_PATH_TMP       "/sdcard/map.json.tmp"
#define MAP_NVS_PTR_KEY    NVS_KEY_MAP_PTR
#define MAP_NVS_CRC_KEY    NVS_KEY_MAP_CRC
#define MAP_NVS_CACHE_KEY  "map_cache"      /* TF 缺失时的小地图缓存（§11.4） */

/** @brief 注入存储实现（TF / NVS） */
void element_map_set_store_hal(const map_store_hal_t *hal);

/**
 * @brief 保存地图（TF 原子落盘 + NVS 指针/CRC）
 *
 * 顺序（§11.4 原子落盘）：
 *   1. 写 /sdcard/map.json.tmp
 *   2. rename 到 /sdcard/map.json（原子替换，断电不会留半文件）
 *   3. NVS 写 map_ptr = MAP_PATH_PRIMARY、map_crc = CRC32
 *   4. 同时写 NVS 小地图缓存（TF 缺失时回退用）
 *
 * @return true 全部步骤成功
 */
bool element_map_save(const element_map_t *map);

/**
 * @brief 加载地图（TF 优先；TF 缺失回退 NVS 小缓存；并校验 CRC）
 * @param map     输出（调用方提供存储）
 * @param degraded 输出：1=走降级（无可用地图）
 * @return true 加载到有效地图
 */
bool element_map_load(element_map_t *map, uint8_t *degraded);

/* ===================================================================== */
/* 3. 识别流程状态机（§3.1，纯逻辑）                                      */
/* ===================================================================== */
typedef enum {
    RECOG_IDLE = 0,      /* 无识别任务 */
    RECOG_PREVIEW,       /* 屏幕切摄像头预览（取景） */
    RECOG_CAPTURED,      /* 已 VGA 拍照，待上云 */
    RECOG_UPLOADING,     /* 上云识别中 */
    RECOG_WAIT_CONFIRM,  /* 结果叠加显示，等用户说"确认"（§3.1） */
    RECOG_LOCKED,        /* 已确认锁定，地图生效 */
    RECOG_FAILED,        /* 识别失败/断网 → 降级 */
} recog_state_t;

typedef struct {
    recog_state_t state;
    uint8_t  degrade;          /* 1=无缓存且断网，仅区域告警 */
    uint8_t  laplacian_ok;     /* 清晰度预筛结果（仅提示，不作硬判据，§3.1） */
    uint16_t item_count;
    uint8_t  retry_count;
    char     fail_reason[48];
} recog_ctx_t;

/** @brief 初始化识别流程 */
void recog_init(recog_ctx_t *ctx);

/** @brief 触发识别（开机无缓存 / 语音"重新识别电路板"） */
void recog_trigger(recog_ctx_t *ctx);

/** @brief 拍摄完成 → 进入上云；lap_var 为清晰度（仅提示） */
void recog_on_captured(recog_ctx_t *ctx, float lap_var, float lap_threshold_hint);

/** @brief 上云返回结果 → 进入等待确认 */
void recog_on_result(recog_ctx_t *ctx, const element_map_t *map);

/** @brief 上云失败/超时 → 降级 */
void recog_on_upload_failed(recog_ctx_t *ctx, const char *reason);

/** @brief 用户"确认" → 锁定（§3.1 确认后锁定该识别区域/地图） */
bool recog_on_confirm(recog_ctx_t *ctx);

/** @brief 用户"重新识别电路板" → 重拍（重置到 PREVIEW） */
void recog_on_reidentify(recog_ctx_t *ctx);

/* ===================================================================== */
/* 4. 视觉上传抽象（HTTPS + deepseek-flash，§3.1；通过回调注入 → 可单测）   */
/* ===================================================================== */
typedef struct {
    /* 返回 1 成功，0 失败；reason 输出失败原因（断网/超时/HTTP 错误） */
    uint8_t (*post_image_and_get_json)(const uint8_t *jpeg, size_t jpeg_len,
                                       char *json_out, size_t json_cap,
                                       char *reason, size_t reason_cap);
} vision_hal_t;

void vision_set_hal(const vision_hal_t *hal);

/** @brief 图片 token 上限（§3.1：384） */
#define VISION_MAX_TOKENS 384U

/** @brief 分区域拍摄上限（§3.1：小元件密集板可 2–4 张） */
#define VISION_MAX_REGIONS 4U

/** @brief 清晰度预筛默认提示阈值（**仅提示**，不作硬判据） */
#define VISION_LAPLACIAN_HINT 120.0f

#ifdef __cplusplus
}
#endif

#endif /* ELEMENT_MAP_H */
