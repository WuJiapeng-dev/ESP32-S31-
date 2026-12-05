/**
 * @file element_map.c
 * @brief 模块 01 · 3.1 元件地图 JSON 编解码 + 原子落盘 + 识别状态机（纯 C，可单测）
 *
 * 契约：element_map.h / 00-shared/contract.h（§11.1 element_map / §11.4 存储）
 *
 * 【引脚落值（§17 板载 DVP 座）】SDA=IO0、SCL=IO1、D0–D7=IO46–IO53、PCLK=IO54、
 *   VSYNC=IO56、HSYNC=IO57、PWDN=IO42、RESET=IO60、LED_EN 悬空。
 *   本文件为纯逻辑，不直接操作这些引脚（寄存器/相机驱动在 camera 层）。
 *
 * 【关键契约（段首回锚）】
 *   map JSON：{"ver":1,"img_w":640,"img_h":480,"items":[{id,ref,name,cat,bbox[x,y,w,h]}]}
 *   原子落盘：tmp → rename → NVS 写 map_ptr + map_crc
 *   TF 缺失回退 NVS 小地图缓存；无缓存且断网 → 降级（仅区域告警）
 *   确认后锁定；清晰度预筛仅提示不作硬判据
 *
 * 【纯 C，无平台依赖（存储/网络通过 HAL 注入）】
 */
#include "element_map.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>

/* ===================================================================== */
/* CRC32（与 NVS map/map_crc 对应）                                       */
/* ===================================================================== */
static uint32_t s_crc_table[256];
static uint8_t s_crc_ready = 0;

static void crc32_build(void)
{
    uint32_t i;
    for (i = 0; i < 256U; ++i) {
        uint32_t c = i;
        uint8_t k;
        for (k = 0; k < 8U; ++k) {
            c = (c & 1U) ? (0xEDB88320U ^ (c >> 1)) : (c >> 1);
        }
        s_crc_table[i] = c;
    }
    s_crc_ready = 1;
}

static uint32_t crc32_update(uint32_t crc, const uint8_t *p, size_t n)
{
    size_t i;
    if (!s_crc_ready) {
        crc32_build();
    }
    for (i = 0; i < n; ++i) {
        crc = s_crc_table[(crc ^ p[i]) & 0xFFU] ^ (crc >> 8);
    }
    return crc;
}

uint32_t element_map_crc32(const element_map_t *map)
{
    uint32_t crc = 0xFFFFFFFFU;
    uint32_t i;
    if (!map) {
        return 0U;
    }
    crc = crc32_update(crc, (const uint8_t *)&map->ver, sizeof(map->ver));
    crc = crc32_update(crc, (const uint8_t *)&map->img_w, sizeof(map->img_w));
    crc = crc32_update(crc, (const uint8_t *)&map->img_h, sizeof(map->img_h));
    for (i = 0; i < map->count && i < ELEMENT_MAP_MAX_ITEMS; ++i) {
        const element_item_t *it = &map->items[i];
        crc = crc32_update(crc, (const uint8_t *)&it->id, sizeof(it->id));
        crc = crc32_update(crc, (const uint8_t *)it->ref, strlen(it->ref));
        crc = crc32_update(crc, (const uint8_t *)it->name, strlen(it->name));
        crc = crc32_update(crc, (const uint8_t *)&it->cat, sizeof(it->cat));
        crc = crc32_update(crc, (const uint8_t *)&it->bbox, sizeof(it->bbox));
    }
    return crc ^ 0xFFFFFFFFU;
}

/* ===================================================================== */
/* JSON 序列化                                                           */
/* ===================================================================== */
size_t element_map_to_json(const element_map_t *map, char *out, size_t cap)
{
    char buf[256];
    size_t total = 0;
    uint32_t i;

    if (!map) {
        return 0;
    }

#define EM_EMIT(...)                                                      \
    do {                                                                  \
        int n_ = snprintf(buf, sizeof(buf), __VA_ARGS__);                  \
        if (n_ < 0) { n_ = 0; }                                            \
        if (out && total + (size_t)n_ + 1U <= cap) {                       \
            memcpy(out + total, buf, (size_t)n_);                          \
            out[total + (size_t)n_] = '\0';                                \
        }                                                                  \
        total += (size_t)n_;                                               \
    } while (0)

    EM_EMIT("{\"ver\":%u,\"img_w\":%u,\"img_h\":%u,\"items\":[",
            (unsigned)map->ver, (unsigned)map->img_w, (unsigned)map->img_h);

    for (i = 0; i < map->count && i < ELEMENT_MAP_MAX_ITEMS; ++i) {
        const element_item_t *it = &map->items[i];
        EM_EMIT("%s{\"id\":%d,\"ref\":\"%s\",\"name\":\"%s\",\"cat\":\"%s\","
                "\"bbox\":[%d,%d,%d,%d]}",
                (i == 0U) ? "" : ",", (int)it->id, it->ref, it->name,
                element_cat_to_str(it->cat), (int)it->bbox.x, (int)it->bbox.y,
                (int)it->bbox.w, (int)it->bbox.h);
    }
    EM_EMIT("]}");
#undef EM_EMIT
    return total;
}

/* ===================================================================== */
/* JSON 解析（最小手写扫描，只认契约字段）                                */
/* ===================================================================== */
static const char *skip_ws(const char *p)
{
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') {
        ++p;
    }
    return p;
}

/* 读取字符串字面量到 dst（处理 \" 与 \\ 转义） */
static const char *read_string(const char *p, char *dst, size_t cap)
{
    size_t n = 0;
    if (*p != '"') {
        return NULL;
    }
    ++p;
    while (*p != '\0' && *p != '"') {
        char c = *p;
        if (c == '\\' && p[1] != '\0') {
            ++p;
            c = *p;
            switch (c) {
            case 'n': c = '\n'; break;
            case 't': c = '\t'; break;
            case 'r': c = '\r'; break;
            default: break;   /* \" \\ \/ 等直接取字符 */
            }
        }
        if (dst && n + 1U < cap) {
            dst[n++] = c;
        }
        ++p;
    }
    if (*p != '"') {
        return NULL;
    }
    if (dst && cap > 0U) {
        dst[n] = '\0';
    }
    return p + 1;
}

static const char *read_int(const char *p, int32_t *v)
{
    char *end = NULL;
    long x;
    p = skip_ws(p);
    x = strtol(p, &end, 10);
    if (end == p) {
        return NULL;
    }
    *v = (int32_t)x;
    return end;
}

/* 找键 "key": 并返回其值首字符 */
static const char *find_key(const char *p, const char *key, const char *limit)
{
    char pat[32];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    while (p && *p != '\0' && (!limit || p < limit)) {
        const char *hit = strstr(p, pat);
        if (!hit || (limit && hit >= limit)) {
            return NULL;
        }
        p = hit + strlen(pat);
        p = skip_ws(p);
        if (*p == ':') {
            return skip_ws(p + 1);
        }
    }
    return NULL;
}

bool element_map_from_json(const char *json, size_t len, element_map_t *map)
{
    const char *p, *limit;
    const char *items;
    int32_t v = 0;

    if (!json || !map || len < 8U) {
        return false;
    }
    limit = json + len;
    memset(map, 0, sizeof(*map));

    /* ver/img_w/img_h（必需） */
    p = find_key(json, "ver", limit);
    if (!p || !read_int(p, &v)) {
        return false;
    }
    map->ver = (uint32_t)v;
    if (map->ver != ELEMENT_MAP_VER) {
        return false;   /* 只接受 ver=1（§11.1） */
    }
    p = find_key(json, "img_w", limit);
    if (!p || !read_int(p, &v)) {
        return false;
    }
    map->img_w = (uint32_t)v;
    p = find_key(json, "img_h", limit);
    if (!p || !read_int(p, &v)) {
        return false;
    }
    map->img_h = (uint32_t)v;

    /* items 数组 */
    items = find_key(json, "items", limit);
    if (!items || *items != '[') {
        return false;
    }
    p = items + 1;
    for (;;) {
        element_item_t *it;
        const char *q;

        p = skip_ws(p);
        if (*p == ']') {
            break;
        }
        if (*p == ',') {
            ++p;
            continue;
        }
        if (*p != '{') {
            return false;
        }
        if (map->count >= ELEMENT_MAP_MAX_ITEMS) {
            return false;   /* 超上限（§11.1 128） */
        }
        it = &map->items[map->count];
        memset(it, 0, sizeof(*it));

        q = find_key(p, "id", p + 200);
        if (q && read_int(q, &v)) {
            it->id = v;
        }
        q = find_key(p, "ref", p + 400);
        if (!q || !read_string(q, it->ref, sizeof(it->ref))) {
            return false;   /* 位号必需（§3.4 播报位号） */
        }
        q = find_key(p, "name", p + 400);
        if (q) {
            (void)read_string(q, it->name, sizeof(it->name));
        }
        q = find_key(p, "cat", p + 400);
        if (q) {
            char catbuf[16] = {0};
            if (read_string(q, catbuf, sizeof(catbuf))) {
                it->cat = element_cat_from_str(catbuf);
            }
        } else {
            it->cat = ELEMENT_CAT_OTHER;
        }
        q = find_key(p, "bbox", p + 500);
        if (!q || *q != '[') {
            return false;   /* bbox 必需（§11.1） */
        }
        ++q;
        if (!read_int(q, &it->bbox.x)) { return false; }
        q = strchr(q, ',');
        if (!q || !read_int(q + 1, &it->bbox.y)) { return false; }
        q = strchr(q + 1, ',');
        if (!q || !read_int(q + 1, &it->bbox.w)) { return false; }
        q = strchr(q + 1, ',');
        if (!q || !read_int(q + 1, &it->bbox.h)) { return false; }

        /* 跳过本对象 */
        q = strchr(q, '}');
        if (!q) {
            return false;
        }
        p = q + 1;
        ++map->count;
    }

    return element_map_validate(map);
}

bool element_map_validate(const element_map_t *map)
{
    uint32_t i;
    if (!map) {
        return false;
    }
    if (map->ver != ELEMENT_MAP_VER) {
        return false;
    }
    if (map->img_w != ELEMENT_MAP_IMG_W || map->img_h != ELEMENT_MAP_IMG_H) {
        return false;   /* §11.1：OV2640 VGA 640×480 */
    }
    if (map->count > ELEMENT_MAP_MAX_ITEMS) {
        return false;
    }
    for (i = 0; i < map->count; ++i) {
        const element_item_t *it = &map->items[i];
        if (it->ref[0] == '\0') {
            return false;
        }
        /* bbox 在画面内（允许宽高为 0 的退化框，但坐标不得越界） */
        if (it->bbox.x < 0 || it->bbox.y < 0) {
            return false;
        }
        if ((uint32_t)it->bbox.x > map->img_w || (uint32_t)it->bbox.y > map->img_h) {
            return false;
        }
        if (it->bbox.w < 0 || it->bbox.h < 0) {
            return false;
        }
        if ((uint32_t)(it->bbox.x + it->bbox.w) > map->img_w ||
            (uint32_t)(it->bbox.y + it->bbox.h) > map->img_h) {
            return false;
        }
    }
    return true;
}

/* ===================================================================== */
/* 存储（原子落盘）                                                      */
/* ===================================================================== */
static map_store_hal_t g_store;
static uint8_t g_store_set = 0;

void element_map_set_store_hal(const map_store_hal_t *hal)
{
    if (hal) {
        g_store = *hal;
        g_store_set = 1U;
    } else {
        memset(&g_store, 0, sizeof(g_store));
        g_store_set = 0U;
    }
}

bool element_map_save(const element_map_t *map)
{
    char *json;
    size_t len;
    uint32_t crc;

    if (!map || !element_map_validate(map)) {
        return false;
    }
    if (!g_store_set || !g_store.write_tmp || !g_store.rename_tmp || !g_store.nvs_set_blob) {
        return false;   /* 无存储 HAL：调用方应处理降级 */
    }

    /* 序列化到 PSRAM（调用方保证 g_store 可用；此处用 malloc 由平台提供） */
    len = element_map_to_json(map, NULL, 0);
    if (len == 0U) {
        return false;
    }
    json = (char *)malloc(len + 1U);
    if (!json) {
        return false;
    }
    (void)element_map_to_json(map, json, len + 1U);

    /* 1. 写临时文件 */
    if (!g_store.write_tmp(MAP_PATH_TMP, json, len)) {
        free(json);
        return false;
    }
    /* 2. 原子重命名（断电不会留半文件，§11.4） */
    if (!g_store.rename_tmp(MAP_PATH_TMP, MAP_PATH_PRIMARY)) {
        free(json);
        return false;
    }
    /* 3. NVS 指针 + CRC（§11.4：NVS 只存指针/校验） */
    crc = element_map_crc32(map);
    if (g_store.nvs_set_blob) {
        (void)g_store.nvs_set_blob(MAP_NVS_PTR_KEY, MAP_PATH_PRIMARY, strlen(MAP_PATH_PRIMARY) + 1U);
        (void)g_store.nvs_set_blob(MAP_NVS_CRC_KEY, &crc, sizeof(crc));
        /* 4. NVS 小地图缓存（TF 缺失时回退） */
        (void)g_store.nvs_set_blob(MAP_NVS_CACHE_KEY, json, len);
    }
    free(json);
    return true;
}

bool element_map_load(element_map_t *map, uint8_t *degraded)
{
    char *buf = NULL;
    int32_t n;
    bool ok = false;

    if (degraded) {
        *degraded = 1U;
    }
    if (!map) {
        return false;
    }
    if (!g_store_set || !g_store.read_file) {
        return false;
    }

    /* 1. TF 主文件 */
    buf = (char *)malloc(16384U);
    if (!buf) {
        return false;
    }
    n = g_store.read_file(MAP_PATH_PRIMARY, buf, 16384U);
    if (n > 0) {
        buf[(n < 16383) ? (size_t)n : 16383U] = '\0';
        if (element_map_from_json(buf, (size_t)n, map)) {
            /* CRC 校验（NVS map_crc） */
            uint32_t crc_nvs = 0;
            int32_t cn = g_store.nvs_get_blob
                             ? g_store.nvs_get_blob(MAP_NVS_CRC_KEY, &crc_nvs, sizeof(crc_nvs))
                             : -1;
            if (cn == (int32_t)sizeof(crc_nvs) && crc_nvs != element_map_crc32(map)) {
                /* CRC 不符：视为地图损坏，走回退 */
            } else {
                ok = true;
            }
        }
    }

    /* 2. TF 缺失/损坏 → NVS 小缓存（§11.4 回退） */
    if (!ok && g_store.nvs_get_blob) {
        memset(buf, 0, 16384U);
        n = g_store.nvs_get_blob(MAP_NVS_CACHE_KEY, buf, 16384U);
        if (n > 0) {
            buf[(n < 16383) ? (size_t)n : 16383U] = '\0';
            ok = element_map_from_json(buf, (size_t)n, map);
        }
    }

    free(buf);
    if (ok && degraded) {
        *degraded = 0U;
    }
    return ok;
}

/* ===================================================================== */
/* 识别流程状态机（§3.1）                                                */
/* ===================================================================== */
void recog_init(recog_ctx_t *ctx)
{
    if (!ctx) {
        return;
    }
    memset(ctx, 0, sizeof(*ctx));
    ctx->state = RECOG_IDLE;
}

void recog_trigger(recog_ctx_t *ctx)
{
    if (!ctx) {
        return;
    }
    ctx->state = RECOG_PREVIEW;   /* 屏幕切摄像头预览（§3.1） */
    ctx->retry_count = 0U;
    ctx->fail_reason[0] = '\0';
}

void recog_on_captured(recog_ctx_t *ctx, float lap_var, float lap_threshold_hint)
{
    if (!ctx) {
        return;
    }
    /* 清晰度预筛**仅作辅助提示，不作硬判据**（§3.1）。
     * 因此即使低于阈值也照常进入 UPLOADING，只是置 laplacian_ok=0 供 UI 提示。 */
    ctx->laplacian_ok = (lap_var >= lap_threshold_hint) ? 1U : 0U;
    ctx->state = RECOG_CAPTURED;
    ctx->state = RECOG_UPLOADING;
}

void recog_on_result(recog_ctx_t *ctx, const element_map_t *map)
{
    if (!ctx) {
        return;
    }
    if (!map || !element_map_validate(map) || map->count == 0U) {
        recog_on_upload_failed(ctx, "invalid map");
        return;
    }
    ctx->item_count = (uint16_t)map->count;
    ctx->state = RECOG_WAIT_CONFIRM;   /* 叠加显示供人工核对（§3.1） */
    ctx->fail_reason[0] = '\0';
}

void recog_on_upload_failed(recog_ctx_t *ctx, const char *reason)
{
    if (!ctx) {
        return;
    }
    ctx->state = RECOG_FAILED;
    ctx->degrade = 1U;   /* 无缓存且断网 → 降级（§3.1/§7.14） */
    snprintf(ctx->fail_reason, sizeof(ctx->fail_reason), "%s", reason ? reason : "unknown");
}

bool recog_on_confirm(recog_ctx_t *ctx)
{
    if (!ctx) {
        return false;
    }
    /* 只在等待确认态可锁定（§3.1 "确认"→ 锁定该识别区域/元件地图） */
    if (ctx->state != RECOG_WAIT_CONFIRM) {
        return false;
    }
    ctx->state = RECOG_LOCKED;
    ctx->degrade = 0U;
    return true;
}

void recog_on_reidentify(recog_ctx_t *ctx)
{
    if (!ctx) {
        return;
    }
    /* 核对不符 → 重拍（§3.1） */
    ctx->state = RECOG_PREVIEW;
    ctx->retry_count++;
    ctx->item_count = 0U;
}

/* ===================================================================== */
/* 视觉上传 HAL                                                          */
/* ===================================================================== */
static vision_hal_t g_vision;
static uint8_t g_vision_set = 0;

void vision_set_hal(const vision_hal_t *hal)
{
    if (hal) {
        g_vision = *hal;
        g_vision_set = 1U;
    } else {
        memset(&g_vision, 0, sizeof(g_vision));
        g_vision_set = 0U;
    }
}
