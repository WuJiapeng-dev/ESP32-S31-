/**
 * @file test_element_map.c
 * @brief 模块 01 · 3.1 OV2640 识别与元件地图 单测
 *
 * 覆盖提示词 01 自测项：
 *   1. JSON 序列化符合 §11.1 结构
 *   2. JSON 解析往返（round-trip）一致
 *   3. 解析拒绝：ver≠1 / 缺 bbox / 缺 ref / bbox 越界
 *   4. CRC32 稳定且对内容敏感
 *   5. 原子落盘顺序：tmp → rename → NVS ptr/crc（§11.4）
 *   6. TF 缺失 → NVS 小缓存回退（§11.4）
 *   7. 地图全部损坏 → 降级标记（§3.1）
 *   8. 识别流程：trigger→preview→captured(uploading)→result→wait_confirm→confirm→locked
 *   9. 清晰度预筛仅提示不作硬判据（§3.1）
 *  10. 重拍（重新识别电路板）
 *  11. 上云失败 → FAILED + degrade（断网降级）
 *
 * 编译运行：09-build/run_host_tests.ps1
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "element_map.h"

static int g_pass;
static int g_fail;

#define CHECK(cond, msg)                                          \
    do {                                                          \
        if (cond) {                                               \
            ++g_pass;                                             \
        } else {                                                  \
            ++g_fail;                                             \
            printf("  [FAIL] %s  (line %d)\n", (msg), __LINE__);  \
        }                                                         \
    } while (0)

/* ⚠ element_map_t 约 11 KB，禁止栈分配（README_03 约束） */
static element_map_t g_map;
static element_map_t g_map2;
static char g_json[16384];

static void build_map(element_map_t *m)
{
    memset(m, 0, sizeof(*m));
    m->ver = ELEMENT_MAP_VER;
    m->img_w = ELEMENT_MAP_IMG_W;
    m->img_h = ELEMENT_MAP_IMG_H;
    m->count = 3;

    m->items[0].id = 1;
    strcpy(m->items[0].ref, "U3");
    strcpy(m->items[0].name, "LDO");
    m->items[0].cat = ELEMENT_CAT_REGULATOR;
    m->items[0].bbox.x = 100; m->items[0].bbox.y = 120;
    m->items[0].bbox.w = 80;  m->items[0].bbox.h = 60;

    m->items[1].id = 2;
    strcpy(m->items[1].ref, "R7");
    strcpy(m->items[1].name, "10k");
    m->items[1].cat = ELEMENT_CAT_RESISTOR;
    m->items[1].bbox.x = 300; m->items[1].bbox.y = 200;
    m->items[1].bbox.w = 20;  m->items[1].bbox.h = 10;

    m->items[2].id = 3;
    strcpy(m->items[2].ref, "C12");
    strcpy(m->items[2].name, "100uF");
    m->items[2].cat = ELEMENT_CAT_CAPACITOR;
    m->items[2].bbox.x = 500; m->items[2].bbox.y = 400;
    m->items[2].bbox.w = 40;  m->items[2].bbox.h = 40;
}

/* ---------------- 1. 序列化 ---------------- */
static void test_serialize(void)
{
    size_t n;
    printf("1. JSON 序列化符合 §11.1 结构\n");
    build_map(&g_map);
    n = element_map_to_json(&g_map, g_json, sizeof(g_json));
    printf("   json(%u) = %s\n", (unsigned)n, g_json);
    CHECK(n > 0, "serialize returns length");
    CHECK(strcmp(g_json, "{}") != 0, "json non-empty");
    CHECK(strstr(g_json, "\"ver\":1") != 0, "has ver=1");
    CHECK(strstr(g_json, "\"img_w\":640") != 0, "has img_w=640");
    CHECK(strstr(g_json, "\"img_h\":480") != 0, "has img_h=480");
    CHECK(strstr(g_json, "\"items\":[") != 0, "has items array");
    CHECK(strstr(g_json, "\"ref\":\"U3\"") != 0, "has ref U3");
    CHECK(strstr(g_json, "\"cat\":\"regulator\"") != 0, "has cat regulator (a §11.1 name)");
    CHECK(strstr(g_json, "\"bbox\":[100,120,80,60]") != 0, "has bbox array");
    /* 长度探测（out=NULL）应与实际一致 */
    {
        size_t probe = element_map_to_json(&g_map, NULL, 0);
        CHECK(probe == n, "length probe matches actual length");
    }
}

/* ---------------- 2. 往返解析 ---------------- */
static void test_roundtrip(void)
{
    size_t n;
    printf("2. JSON 解析往返一致\n");
    build_map(&g_map);
    n = element_map_to_json(&g_map, g_json, sizeof(g_json));
    CHECK(element_map_from_json(g_json, n, &g_map2), "parse ok");
    CHECK(g_map2.ver == g_map.ver, "ver roundtrip");
    CHECK(g_map2.count == g_map.count, "count roundtrip");
    CHECK(strcmp(g_map2.items[0].ref, "U3") == 0, "ref roundtrip");
    CHECK(g_map2.items[1].id == 2, "id roundtrip");
    CHECK(g_map2.items[1].cat == ELEMENT_CAT_RESISTOR, "cat roundtrip");
    CHECK(g_map2.items[2].bbox.x == 500 && g_map2.items[2].bbox.w == 40, "bbox roundtrip");
    /* CRC 应一致 */
    CHECK(element_map_crc32(&g_map) == element_map_crc32(&g_map2), "crc equal after roundtrip");
}

/* ---------------- 3. 解析拒绝 ---------------- */
static void test_parse_reject(void)
{
    printf("3. 解析拒绝非法输入\n");
    /* ver != 1 */
    CHECK(!element_map_from_json("{\"ver\":2,\"img_w\":640,\"img_h\":480,\"items\":[]}", 44, &g_map2),
          "reject ver=2");
    /* 缺 items */
    CHECK(!element_map_from_json("{\"ver\":1,\"img_w\":640,\"img_h\":480}", 34, &g_map2),
          "reject missing items");
    /* 缺 bbox */
    CHECK(!element_map_from_json(
              "{\"ver\":1,\"img_w\":640,\"img_h\":480,\"items\":[{\"id\":1,\"ref\":\"U1\"}]}",
              70, &g_map2),
          "reject item without bbox");
    /* 缺 ref */
    CHECK(!element_map_from_json(
              "{\"ver\":1,\"img_w\":640,\"img_h\":480,\"items\":[{\"id\":1,\"bbox\":[0,0,1,1]}]}",
              78, &g_map2),
          "reject item without ref");
    /* bbox 越界 */
    CHECK(!element_map_from_json(
              "{\"ver\":1,\"img_w\":640,\"img_h\":480,\"items\":[{\"id\":1,\"ref\":\"U1\",\"bbox\":[600,400,100,100]}]}",
              97, &g_map2),
          "reject bbox out of VGA bounds");
    /* 空指针 */
    CHECK(!element_map_from_json(NULL, 0, &g_map2), "reject NULL json");
}

/* ---------------- 4. CRC ---------------- */
static void test_crc(void)
{
    uint32_t a, b;
    printf("4. CRC32 稳定且对内容敏感\n");
    build_map(&g_map);
    a = element_map_crc32(&g_map);
    b = element_map_crc32(&g_map);
    CHECK(a == b, "crc deterministic");
    g_map.items[0].bbox.x += 1;
    CHECK(element_map_crc32(&g_map) != a, "crc changes when content changes");
    g_map.items[0].bbox.x -= 1;
    CHECK(element_map_crc32(&g_map) == a, "crc restores");
}

/* ===================================================================== */
/* 假存储：记录调用顺序                                                  */
/* ===================================================================== */
static struct {
    int write_tmp_calls;
    int rename_calls;
    int nvs_set_calls;
    int nvs_get_calls;
    int read_calls;
    int order[8];
    int order_len;
    char tmp_data[16384];
    size_t tmp_len;
    char final_data[16384];
    size_t final_len;
    char nvs_cache[16384];
    size_t nvs_cache_len;
    char nvs_ptr[64];
    uint32_t nvs_crc;
    int have_tf;        /* 0=TF 缺失 */
    int fail_write;
} g_fs;

static uint8_t fs_write_tmp(const char *path, const void *data, size_t len)
{
    (void)path;
    if (g_fs.fail_write) {
        return 0;
    }
    ++g_fs.write_tmp_calls;
    if (g_fs.order_len < 8) { g_fs.order[g_fs.order_len++] = 1; }
    if (len < sizeof(g_fs.tmp_data)) {
        memcpy(g_fs.tmp_data, data, len);
        g_fs.tmp_len = len;
    }
    return 1;
}

static uint8_t fs_rename_tmp(const char *t, const char *f)
{
    (void)t;
    (void)f;
    ++g_fs.rename_calls;
    if (g_fs.order_len < 8) { g_fs.order[g_fs.order_len++] = 2; }
    memcpy(g_fs.final_data, g_fs.tmp_data, g_fs.tmp_len);
    g_fs.final_len = g_fs.tmp_len;
    g_fs.have_tf = 1;
    return 1;
}

static int32_t fs_read_file(const char *path, void *buf, size_t cap)
{
    (void)path;
    ++g_fs.read_calls;
    if (!g_fs.have_tf) {
        return -1;
    }
    {
        size_t n = g_fs.final_len < cap ? g_fs.final_len : cap;
        memcpy(buf, g_fs.final_data, n);
        return (int32_t)n;
    }
}

static uint8_t fs_nvs_set(const char *key, const void *data, size_t len)
{
    ++g_fs.nvs_set_calls;
    if (strcmp(key, MAP_NVS_PTR_KEY) == 0) {
        snprintf(g_fs.nvs_ptr, sizeof(g_fs.nvs_ptr), "%s", (const char *)data);
    } else if (strcmp(key, MAP_NVS_CRC_KEY) == 0 && len == sizeof(uint32_t)) {
        memcpy(&g_fs.nvs_crc, data, len);
    } else if (strcmp(key, MAP_NVS_CACHE_KEY) == 0) {
        if (len < sizeof(g_fs.nvs_cache)) {
            memcpy(g_fs.nvs_cache, data, len);
            g_fs.nvs_cache_len = len;
        }
        if (g_fs.order_len < 8) { g_fs.order[g_fs.order_len++] = 3; }
    }
    return 1;
}

static int32_t fs_nvs_get(const char *key, void *buf, size_t cap)
{
    ++g_fs.nvs_get_calls;
    if (strcmp(key, MAP_NVS_CRC_KEY) == 0) {
        if (cap < sizeof(uint32_t)) {
            return -1;
        }
        memcpy(buf, &g_fs.nvs_crc, sizeof(uint32_t));
        return (int32_t)sizeof(uint32_t);
    }
    if (strcmp(key, MAP_NVS_CACHE_KEY) == 0) {
        size_t n = g_fs.nvs_cache_len < cap ? g_fs.nvs_cache_len : cap;
        memcpy(buf, g_fs.nvs_cache, n);
        return (int32_t)n;
    }
    return -1;
}

static void fs_reset(void)
{
    memset(&g_fs, 0, sizeof(g_fs));
    g_fs.have_tf = 1;
}

static void install_store(void)
{
    map_store_hal_t hal;
    hal.write_tmp = fs_write_tmp;
    hal.rename_tmp = fs_rename_tmp;
    hal.read_file = fs_read_file;
    hal.nvs_set_blob = fs_nvs_set;
    hal.nvs_get_blob = fs_nvs_get;
    element_map_set_store_hal(&hal);
}

/* ---------------- 5. 原子落盘顺序 ---------------- */
static void test_atomic_save(void)
{
    uint8_t degraded = 1;

    printf("5. 原子落盘：tmp -> rename -> NVS(ptr/crc/cache)\n");
    fs_reset();
    install_store();
    build_map(&g_map);
    CHECK(element_map_save(&g_map), "save ok");
    printf("   order:");
    {
        int i;
        for (i = 0; i < g_fs.order_len; ++i) {
            printf(" %d", g_fs.order[i]);
        }
        printf("  (1=write_tmp 2=rename 3=nvs_set)\n");
    }
    CHECK(g_fs.write_tmp_calls == 1, "wrote tmp file");
    CHECK(g_fs.rename_calls == 1, "renamed tmp to final");
    CHECK(g_fs.order[0] == 1, "write_tmp FIRST");
    CHECK(g_fs.order[1] == 2, "rename SECOND (atomic replace)");
    CHECK(g_fs.order[2] == 3, "NVS write THIRD");
    CHECK(strcmp(g_fs.nvs_ptr, MAP_PATH_PRIMARY) == 0, "NVS map_ptr = primary path");
    CHECK(g_fs.nvs_crc == element_map_crc32(&g_map), "NVS map_crc == map CRC32");
    CHECK(g_fs.nvs_cache_len > 0, "NVS small-map cache written");

    /* 读回 */
    CHECK(element_map_load(&g_map2, &degraded), "load ok");
    CHECK(degraded == 0, "not degraded when TF present");
    CHECK(g_map2.count == 3, "loaded item count");
    CHECK(strcmp(g_map2.items[0].ref, "U3") == 0, "loaded ref");
}

/* ---------------- 6. TF 缺失回退 NVS ---------------- */
static void test_nvs_fallback(void)
{
    uint8_t degraded = 1;

    printf("6. TF 缺失 -> NVS 小地图缓存回退（§11.4）\n");
    fs_reset();
    install_store();
    build_map(&g_map);
    CHECK(element_map_save(&g_map), "save ok");
    /* 模拟 TF 拔出 */
    g_fs.have_tf = 0;
    degraded = 1;
    CHECK(element_map_load(&g_map2, &degraded), "load from NVS cache ok");
    printf("   degraded=%u item_count=%u\n", (unsigned)degraded, (unsigned)g_map2.count);
    CHECK(degraded == 0, "not degraded (NVS cache usable)");
    CHECK(g_map2.count == 3, "NVS cache preserved item count");
}

/* ---------------- 7. 全无 → 降级 ---------------- */
static void test_degrade_none(void)
{
    uint8_t degraded = 0;

    printf("7. 无 TF 且无 NVS 缓存 -> 降级标记\n");
    fs_reset();
    install_store();
    g_fs.have_tf = 0;
    g_fs.nvs_cache_len = 0;
    CHECK(!element_map_load(&g_map2, &degraded), "load fails");
    CHECK(degraded == 1, "degraded flag set (area-only alarm)");
}

/* ---------------- 8. 识别状态机 ---------------- */
static void test_recog_flow(void)
{
    recog_ctx_t ctx;

    printf("8. 识别流程状态机（§3.1）\n");
    recog_init(&ctx);
    CHECK(ctx.state == RECOG_IDLE, "initial IDLE");

    recog_trigger(&ctx);
    CHECK(ctx.state == RECOG_PREVIEW, "trigger -> PREVIEW (screen switches to camera)");

    recog_on_captured(&ctx, 200.0f, VISION_LAPLACIAN_HINT);
    CHECK(ctx.state == RECOG_UPLOADING, "captured -> UPLOADING");
    CHECK(ctx.laplacian_ok == 1U, "laplacian ok flag");

    build_map(&g_map);
    recog_on_result(&ctx, &g_map);
    CHECK(ctx.state == RECOG_WAIT_CONFIRM, "result -> WAIT_CONFIRM (overlay for review)");
    CHECK(ctx.item_count == 3, "item count recorded");

    CHECK(recog_on_confirm(&ctx), "confirm accepted");
    CHECK(ctx.state == RECOG_LOCKED, "confirm -> LOCKED (map takes effect)");
    CHECK(ctx.degrade == 0U, "not degraded after confirm");
}

/* ---------------- 9. 清晰度仅提示 ---------------- */
static void test_laplacian_hint_only(void)
{
    recog_ctx_t ctx;

    printf("9. 清晰度预筛仅提示，不作硬判据（§3.1）\n");
    recog_init(&ctx);
    recog_trigger(&ctx);
    /* 清晰度很低（10 << 120）：仍然进入 UPLOADING，不阻断 */
    recog_on_captured(&ctx, 10.0f, VISION_LAPLACIAN_HINT);
    printf("   low laplacian: state=%d laplacian_ok=%u\n", (int)ctx.state,
           (unsigned)ctx.laplacian_ok);
    CHECK(ctx.state == RECOG_UPLOADING, "low sharpness does NOT block upload (hint only)");
    CHECK(ctx.laplacian_ok == 0U, "laplacian_ok=0 for UI hint");
}

/* ---------------- 10. 重拍 ---------------- */
static void test_reidentify(void)
{
    recog_ctx_t ctx;

    printf("10. 核对不符 -> 重新识别电路板（重拍，§3.1）\n");
    recog_init(&ctx);
    recog_trigger(&ctx);
    recog_on_captured(&ctx, 500.0f, VISION_LAPLACIAN_HINT);
    build_map(&g_map);
    recog_on_result(&ctx, &g_map);
    CHECK(ctx.state == RECOG_WAIT_CONFIRM, "waiting confirm");
    recog_on_reidentify(&ctx);
    printf("   after reidentify: state=%d retry=%u\n", (int)ctx.state, (unsigned)ctx.retry_count);
    CHECK(ctx.state == RECOG_PREVIEW, "reidentify -> PREVIEW (retake)");
    CHECK(ctx.retry_count == 1U, "retry counted");
    /* 未确认前不能锁定 */
    CHECK(!recog_on_confirm(&ctx), "cannot lock while not in WAIT_CONFIRM");
}

/* ---------------- 11. 上云失败降级 ---------------- */
static void test_upload_fail(void)
{
    recog_ctx_t ctx;

    printf("11. 上云失败（断网）-> FAILED + 降级（§3.1/§7.14）\n");
    recog_init(&ctx);
    recog_trigger(&ctx);
    recog_on_captured(&ctx, 300.0f, VISION_LAPLACIAN_HINT);
    recog_on_upload_failed(&ctx, "network unreachable");
    printf("   state=%d degrade=%u reason=%s\n", (int)ctx.state, (unsigned)ctx.degrade,
           ctx.fail_reason);
    CHECK(ctx.state == RECOG_FAILED, "state FAILED");
    CHECK(ctx.degrade == 1U, "degraded=1 (area-only alarm + screen warning)");
    CHECK(strstr(ctx.fail_reason, "network") != NULL, "fail reason recorded");
    /* 降级态不能确认锁定 */
    CHECK(!recog_on_confirm(&ctx), "cannot confirm in FAILED state");
}

/* ---------------- 12. 校验边界 ---------------- */
static void test_validate(void)
{
    printf("12. 地图校验边界\n");
    build_map(&g_map);
    CHECK(element_map_validate(&g_map), "valid map passes");
    g_map.img_w = 320;
    CHECK(!element_map_validate(&g_map), "wrong img_w rejected (must be 640)");
    build_map(&g_map);
    g_map.items[0].ref[0] = '\0';
    CHECK(!element_map_validate(&g_map), "empty ref rejected");
    build_map(&g_map);
    g_map.count = ELEMENT_MAP_MAX_ITEMS + 1U;
    CHECK(!element_map_validate(&g_map), "over max items rejected");
}

#ifndef ELEMENT_SELFTEST_NO_MAIN
int main(void)
{
    printf("=== 模块 01 元件地图单测 ===\n");
#else
int run_element_selftest(void)
{
#endif
    test_serialize();
    test_roundtrip();
    test_parse_reject();
    test_crc();
    test_atomic_save();
    test_nvs_fallback();
    test_degrade_none();
    test_recog_flow();
    test_laplacian_hint_only();
    test_reidentify();
    test_upload_fail();
    test_validate();
    printf("=== 通过 %d / 失败 %d ===\n", g_pass, g_fail);
#ifndef ELEMENT_SELFTEST_NO_MAIN
    return g_fail == 0 ? 0 : 1;
#else
    return g_fail;
#endif
}
