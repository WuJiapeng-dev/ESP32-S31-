/**
 * @file judge.c
 * @brief 模块 03 · 3.3 异常判定实现（双阈值 + 坐标匹配 + 链路故障）
 *
 * 契约：judge.h / 00-shared（§11.1 hotspot / §11.3 匹配 / §6 阈值）
 *
 * 【关键契约数字（段首回锚）】
 *   ≥70 ℃ 持续 ≥3 s → WARN；≥90 ℃ 连续 2 帧（或 3 帧中 2 帧）→ CUT；
 *   单帧 ≥90 ℃ 尖峰只记日志；bbox 外扩 2 px；多命中取面积最小；最近 ≤8 px；否则兜底
 *   热像坐标 0–159 / 0–119；链路无帧 >2 s → link_fault（与超温同路径）
 *
 * 【纯 C，无平台依赖】
 */
#include "judge.h"

#include <math.h>
#include <string.h>

/* ===================================================================== */
/* 默认参数                                                              */
/* ===================================================================== */
void judge_default_config(judge_config_t *cfg)
{
    if (!cfg) {
        return;
    }
    cfg->thr_warn_c = JUDGE_THR_WARN_C;              /* 70.0（§3.3） */
    cfg->thr_cut_c = JUDGE_THR_CUT_C;                /* 90.0（§3.3） */
    cfg->warn_duration_ms = JUDGE_THR_WARN_MS;       /* 3000（§3.3） */
    cfg->cut_consecutive = JUDGE_THR_CUT_FRAMES;     /* 2（§3.3） */
    cfg->bbox_expand_px = MATCH_BBOX_EXPAND_PX;      /* 2（§11.3） */
    cfg->nearest_max_px = MATCH_NEAREST_MAX_PX;      /* 8（§11.3） */
    cfg->station = MATCH_DEFAULT_STATION;
}

void judge_init(judge_state_t *st)
{
    if (!st) {
        return;
    }
    memset(st, 0, sizeof(*st));
    judge_default_config(&st->cfg);
}

void judge_ack_cut(judge_state_t *st)
{
    if (!st) {
        return;
    }
    /* 复位流程：清闩锁 + 清计时，避免复位后立即再次脱扣 */
    st->cut_latched = 0U;
    st->cut_streak = 0U;
    st->cut_hist[0] = 0U;
    st->cut_hist[1] = 0U;
    st->cut_hist[2] = 0U;
    st->cut_hist_idx = 0U;
    st->warn_active = 0U;
    st->warn_start_ms = 0U;
    st->spike_count = 0U;
}

void judge_set_config(judge_state_t *st, const judge_config_t *cfg)
{
    if (!st || !cfg) {
        return;
    }
    st->cfg = *cfg;
    /* 阈值变化后重置计时，避免沿用旧阈值的计时（NVS 改阈值即时生效） */
    st->warn_active = 0U;
    st->warn_start_ms = 0;
    st->cut_streak = 0;
    st->cut_hist_idx = 0;
    memset(st->cut_hist, 0, sizeof(st->cut_hist));
}

/* ===================================================================== */
/* 仿射与匹配                                                            */
/* ===================================================================== */
void judge_affine_apply(const judge_affine_t *h, float x_img, float y_img,
                        float *x_therm, float *y_therm)
{
    float x = x_img;
    float y = y_img;
    if (!h || !h->valid) {
        /* 未标定：原样返回（调用方需自行保证 bbox 已是热像坐标） */
        if (x_therm) { *x_therm = x; }
        if (y_therm) { *y_therm = y; }
        return;
    }
    {
        float w = h->m[6] * x + h->m[7] * y + h->m[8];
        if (fabsf(w) < 1e-6f) {
            w = 1.0f;
        }
        if (x_therm) { *x_therm = (h->m[0] * x + h->m[1] * y + h->m[2]) / w; }
        if (y_therm) { *y_therm = (h->m[3] * x + h->m[4] * y + h->m[5]) / w; }
    }
}

/* bbox 在热像坐标系下的矩形 */
typedef struct {
    float x0, y0, x1, y1;
    float cx, cy;
    float area;
    uint32_t item_index;
} judge_box_t;

static void box_from_item(const element_item_t *it, uint8_t idx, const judge_affine_t *affine,
                          judge_box_t *out)
{
    float ax, ay, bx, by;
    /* bbox 为 VGA 像素 [x, y, w, h]；经仿射到热像坐标 */
    judge_affine_apply(affine, (float)it->bbox.x, (float)it->bbox.y, &ax, &ay);
    judge_affine_apply(affine, (float)(it->bbox.x + it->bbox.w),
                       (float)(it->bbox.y + it->bbox.h), &bx, &by);
    if (ax > bx) { float t = ax; ax = bx; bx = t; }
    if (ay > by) { float t = ay; ay = by; by = t; }
    out->x0 = ax;
    out->y0 = ay;
    out->x1 = bx;
    out->y1 = by;
    out->cx = (ax + bx) * 0.5f;
    out->cy = (ay + by) * 0.5f;
    out->area = (bx - ax) * (by - ay);
    out->item_index = idx;
}

/**
 * §11.3 命中判据实现：
 *   1. 外扩 expand_px 后包含热点 → 候选；多个候选取面积最小
 *   2. 无候选 → 中心距最近且 ≤ nearest_max_px
 *   3. 否则未命中
 */
bool judge_match_hotspot(const element_map_t *map, const judge_affine_t *affine,
                         uint16_t hx, uint16_t hy, int16_t expand_px, int16_t nearest_max_px,
                         judge_hit_t *hit)
{
    float px = (float)hx;
    float py = (float)hy;
    judge_box_t best;
    int best_found = 0;
    judge_box_t nearest;
    float nearest_dist = 1e9f;
    int nearest_found = 0;
    uint32_t i;

    if (!hit) {
        return false;
    }
    memset(hit, 0, sizeof(*hit));
    if (!map || map->count == 0U) {
        return false;
    }
    if (expand_px < 0) { expand_px = 0; }
    if (nearest_max_px < 0) { nearest_max_px = 0; }

    for (i = 0; i < map->count && i < ELEMENT_MAP_MAX_ITEMS; ++i) {
        judge_box_t b;
        float dist;
        box_from_item(&map->items[i], (uint8_t)i, affine, &b);

        /* 1. 外扩包含判定 */
        if (px >= (b.x0 - (float)expand_px) && px <= (b.x1 + (float)expand_px) &&
            py >= (b.y0 - (float)expand_px) && py <= (b.y1 + (float)expand_px)) {
            if (!best_found || b.area < best.area) {
                best = b;
                best_found = 1;
            }
        }
        /* 2. 中心距离（同时记录最近，供无命中时兜底） */
        {
            float dx = px - b.cx;
            float dy = py - b.cy;
            dist = sqrtf(dx * dx + dy * dy);
            if (dist < nearest_dist) {
                nearest_dist = dist;
                nearest = b;
                nearest_found = 1;
            }
        }
    }

    if (best_found) {
        const element_item_t *it = &map->items[best.item_index];
        hit->matched = 1U;
        hit->item_id = it->id;
        memcpy(hit->ref, it->ref, sizeof(hit->ref));
        memcpy(hit->name, it->name, sizeof(hit->name));
        hit->cat = (uint8_t)it->cat;
        return true;
    }
    if (nearest_found && nearest_dist <= (float)nearest_max_px) {
        const element_item_t *it = &map->items[nearest.item_index];
        hit->matched = 1U;
        hit->item_id = it->id;
        memcpy(hit->ref, it->ref, sizeof(hit->ref));
        memcpy(hit->name, it->name, sizeof(hit->name));
        hit->cat = (uint8_t)it->cat;
        return true;
    }
    /* 3. 未命中 → 兜底播报（§11.3） */
    memset(hit, 0, sizeof(*hit));
    return false;
}

/* ===================================================================== */
/* 双阈值判定                                                            */
/* ===================================================================== */
judge_result_t judge_feed(judge_state_t *st, const hotspot_t *hotspot, uint32_t now_ms)
{
    uint8_t is_cut;
    uint8_t hist_sum;
    int warn_active;
    uint32_t warn_elapsed;
    judge_result_t result = JUDGE_NONE;

    if (!st || !hotspot) {
        return JUDGE_NONE;
    }

    /*
     * 脱扣闩锁（集成实测新增）：一旦判定 CUT，在复位前不再重复判定。
     * 真机现象：热像稳定 120 ℃ 时，判定每 66 ms 返回一次 CUT，
     * 导致下层每帧重复断电/写 NVS/存快照/播报（报警风暴）。
     * 闩锁后返回 JUDGE_NONE，由 app 层保持 CUTOFF 状态即可。
     */
    if (st->cut_latched != 0U) {
        return JUDGE_NONE;
    }

    ++st->frames;

    /* =================================================================
     * 顺序很重要（单测发现并修正）：
     *   先判 ≥90 ℃ 立即路径，再判单帧尖峰（只记日志），最后判 ≥70 ℃ 持续路径。
     *   原实现把"持续路径"放在尖峰之前，导致首帧 ≥90 ℃ 被持续路径吞掉、
     *   且 spike_count 永不累加（真机/主机单测均暴露）。
     * ================================================================= */

    /* ---------- 1. ≥90 ℃ 连续计数 ---------- */
    is_cut = (hotspot->t_max >= st->cfg.thr_cut_c) ? 1U : 0U;
    st->cut_hist[st->cut_hist_idx] = is_cut;
    st->cut_hist_idx = (uint8_t)((st->cut_hist_idx + 1U) % 3U);

    if (is_cut) {
        if (st->cut_streak < 255U) {
            ++st->cut_streak;
        }
    } else {
        st->cut_streak = 0;
    }

    /* 连续 cut_consecutive 帧 → 立即 CUT（跳过持续时间窗口，§3.3） */
    if (st->cut_streak >= st->cfg.cut_consecutive) {
        st->cut_latched = 1U;   /* 闩锁：复位前不再重复判定 */
        return JUDGE_CUT;
    }
    /* "3 帧中 2 帧" 变体（§3.3） */
    hist_sum = (uint8_t)(st->cut_hist[0] + st->cut_hist[1] + st->cut_hist[2]);
    if (hist_sum >= 2U && st->frames >= 3U) {
        st->cut_latched = 1U;   /* 闩锁 */
        return JUDGE_CUT;
    }

    /* ---------- 2. 单帧 ≥90 ℃ 尖峰：只记日志不脱扣（§3.3） ---------- */
    if (is_cut && st->cut_streak == 1U) {
        ++st->spike_count;
        result = JUDGE_SPIKE_LOGGED;
        /* 注意：尖峰同时也是 ≥70 ℃，继续走持续路径计时（下一帧若仍高则累计） */
    }

    /* ---------- 3. ≥70 ℃ 持续 ≥3 s ---------- */
    if (hotspot->t_max >= st->cfg.thr_warn_c) {
        if (!st->warn_active) {
            st->warn_start_ms = now_ms;
            st->warn_active = 1U;
        }
        warn_elapsed = (uint32_t)(now_ms - st->warn_start_ms);
        if (warn_elapsed >= st->cfg.warn_duration_ms) {
            return JUDGE_WARN;
        }
    } else {
        st->warn_active = 0U;
        st->warn_start_ms = 0U;
    }

    return result;
}

bool judge_link_fault(uint32_t last_frame_ms, uint32_t now_ms, uint32_t timeout_ms)
{
    if (last_frame_ms == 0U) {
        /* 从未收到过帧：开机后等待 timeout 再判故障（避免开机即误报） */
        return (now_ms >= timeout_ms);
    }
    return (uint32_t)(now_ms - last_frame_ms) >= timeout_ms;
}

evt_id_t judge_result_to_event(judge_result_t r)
{
    switch (r) {
    case JUDGE_WARN:
    case JUDGE_CUT:
    case JUDGE_LINK_FAULT:
        return EVT_ALARM;
    case JUDGE_SPIKE_LOGGED:
        return EVT_LOG_REC;
    default:
        return EVT_NONE;
    }
}
