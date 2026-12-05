/**
 * @file audio_cmdword.c
 * @brief 模块 04 · 3.4 命令词表 + 二次确认状态机 + 状态门控（纯逻辑，可单测）
 *
 * 契约：audio_service.h / 00-shared/contract.h（§3.4 / §11.5 / §6）
 *
 * 【引脚落值（§17）】本文件为纯逻辑，不涉及 GPIO；
 *   硬件引脚见 audio_service.cpp 头注释（IO0/IO1 = I2C 共用，IO7 = PA_CTRL）。
 *
 * 【关键契约（段首回锚）】
 *   13 条命令词 id 1–13（contract.h VOICE_CMD_*）：
 *     1 闭合继电器 2 断开继电器 3 关闭移动 4 启动移动 5 关闭装置
 *     6 前进 7 后退 8 左转 9 右转 10 停止 11 重新识别电路板 12 保存元件地图 13 确认
 *   高危（1、5）→ pending_confirm=arm/shutdown，播"确认…请说确认"；10 s 超时播"确认超时"
 *   "确认"只作用于当前 pending；无 pending 播"无待确认项"
 *   运动命令（6–9）仅继电器断开时有效；MOVE 期间仅"停止"有效（§3.4）
 *   锁定态拒绝闭合播"请先复位"；MONITOR 中运动命令播"请先断开继电器"
 *
 * 【纯 C，无平台依赖】
 */
#include "audio_service.h"

#include <string.h>
#include <stdio.h>

/* ===================================================================== */
/* 命令词文本（13 条，NVS cfg/cmdwords 可覆盖；此处为默认）               */
/* 注：中文用 UTF-8 十六进制转义，保证 armcc/gcc 字节一致（同 08 的做法）  */
/* ===================================================================== */
static const char *const kCmdText[VOICE_CMD_MAX + 1] = {
    "",                                                              /* 0 */
    "\xe9\x97\xad\xe5\x90\x88\xe7\xbb\xa7\xe7\x94\xb5\xe5\x99\xa8", /* 1 闭合继电器 */
    "\xe6\x96\xad\xe5\xbc\x80\xe7\xbb\xa7\xe7\x94\xb5\xe5\x99\xa8", /* 2 断开继电器 */
    "\xe5\x85\xb3\xe9\x97\xad\xe7\xa7\xbb\xe5\x8a\xa8",             /* 3 关闭移动 */
    "\xe5\x90\xaf\xe5\x8a\xa8\xe7\xa7\xbb\xe5\x8a\xa8",             /* 4 启动移动 */
    "\xe5\x85\xb3\xe9\x97\xad\xe8\xa3\x85\xe7\xbd\xae",             /* 5 关闭装置 */
    "\xe5\x89\x8d\xe8\xbf\x9b",                                     /* 6 前进 */
    "\xe5\x90\x8e\xe9\x80\x80",                                     /* 7 后退 */
    "\xe5\xb7\xa6\xe8\xbd\xac",                                     /* 8 左转 */
    "\xe5\x8f\xb3\xe8\xbd\xac",                                     /* 9 右转 */
    "\xe5\x81\x9c\xe6\xad\xa2",                                     /* 10 停止 */
    "\xe9\x87\x8d\xe6\x96\xb0\xe8\xaf\x86\xe5\x88\xab\xe7\x94\xb5\xe8\xb7\xaf\xe6\x9d\xbf", /* 11 重新识别电路板 */
    "\xe4\xbf\x9d\xe5\xad\x98\xe5\x85\x83\xe4\xbb\xb6\xe5\x9c\xb0\xe5\x9b\xbe",             /* 12 保存元件地图 */
    "\xe7\xa1\xae\xe8\xae\xa4",                                     /* 13 确认 */
};

/* 固定句（§11.4 片段清单，UTF-8 转义） */
static const char *const kFixedPhrase[AUDIO_PH_COUNT] = {
    "\xe5\xbc\x82\xe5\xb8\xb8\xe5\x8f\x91\xe7\x83\xad\xe5\x8d\xb3\xe5\xb0\x86\xe6\x96\xad\xe7\x94\xb5", /* 异常发热即将断电 */
    "\xe6\x94\xb6\xe5\x88\xb0\xef\xbc\x8c\xe6\x89\xa7\xe8\xa1\x8c",                                      /* 收到，执行 */
    "\xe8\xaf\xb7\xe5\x85\x88\xe5\xa4\x8d\xe4\xbd\x8d",                                                  /* 请先复位 */
    "\xe7\xbb\xa7\xe7\x94\xb5\xe5\x99\xa8\xe5\xb7\xb2\xe9\x97\xad\xe5\x90\x88",                          /* 继电器已闭合 */
    "\xe5\xb7\xb2\xe6\x96\xad\xe5\xbc\x80",                                                              /* 已断开 */
    "\xe5\x88\xb0\xe7\xab\x99\xe5\xa4\xb1\xe8\xb4\xa5",                                                  /* 到站失败 */
    "\xe6\xb5\x8b\xe6\xb8\xa9\xe9\x93\xbe\xe8\xb7\xaf\xe6\x95\x85\xe9\x9a\x9c",                          /* 测温链路故障 */
    "\xe8\xaf\xb7\xe5\x85\x88\xe6\x96\xad\xe5\xbc\x80\xe7\xbb\xa7\xe7\x94\xb5\xe5\x99\xa8",              /* 请先断开继电器 */
    "\xe5\xb7\xb2\xe9\x97\xad\xe5\x90\x88",                                                              /* 已闭合 */
    "\xe5\xb7\xb2\xe6\x96\xad\xe5\xbc\x80",                                                              /* 已断开 */
    "\xe8\xaf\x86\xe5\x88\xab\xe6\x88\x90\xe5\x8a\x9f",                                                  /* 识别成功 */
    "\xe5\x99\xa8\xe4\xbb\xb6\xe6\xb8\xa9\xe5\xba\xa6\xe8\xbf\x87\xe9\xab\x98\xe8\xaf\xb7\xe7\xad\x89\xe5\xbe\x85\xe5\x86\xb7\xe5\x8d\xb4", /* 器件温度过高请等待冷却 */
    "\xe5\x85\x83\xe4\xbb\xb6\xe5\x9c\xb0\xe5\x9b\xbe\xe5\xb7\xb2\xe4\xbf\x9d\xe5\xad\x98",              /* 元件地图已保存 */
    "\xe4\xbb\x85\xe5\x8c\xba\xe5\x9f\x9f\xe5\x91\x8a\xe8\xad\xa6\xe6\x97\xa0\xe6\xb3\x95\xe5\xae\x9a\xe4\xbd\x8d\xe5\x85\x83\xe5\x99\xa8\xe4\xbb\xb6", /* 仅区域告警无法定位元器件 */
    "\xe5\x81\x9c\xe9\x9d\xa0\xe5\x81\x8f\xe7\xa7\xbb\xe8\xaf\xb7\xe6\xa0\xb8\xe5\xaf\xb9",              /* 停靠偏移请核对 */
    "\xe7\xa1\xae\xe8\xae\xa4\xe9\x97\xad\xe5\x90\x88\xe8\xaf\xb7\xe8\xaf\xb4\xe7\xa1\xae\xe8\xae\xa4",  /* 确认闭合请说确认 */
    "\xe7\xa1\xae\xe8\xae\xa4\xe5\x85\xb3\xe6\x9c\xba\xe8\xaf\xb7\xe8\xaf\xb4\xe7\xa1\xae\xe8\xae\xa4",  /* 确认关机请说确认 */
    "\xe7\xa1\xae\xe8\xae\xa4\xe8\xb6\x85\xe6\x97\xb6",                                                  /* 确认超时 */
    "\xe6\x97\xa0\xe5\xbe\x85\xe7\xa1\xae\xe8\xae\xa4\xe9\xa1\xb9",                                      /* 无待确认项 */
};

/* 元件类别词（§3.4 "元件类别名"） */
/* 7 个类别词 + 越界兜底共用最后一项（数组长度 = ELEMENT_CAT_MAX+1 = 7，不重复初始化） */
static const char *const kCatWord[ELEMENT_CAT_MAX + 1] = {
    "\xe7\xa8\xb3\xe5\x8e\x8b\xe8\x8a\xaf\xe7\x89\x87",                  /* regulator 稳压芯片 */
    "\xe9\x9b\x86\xe6\x88\x90\xe7\x94\xb5\xe8\xb7\xaf",                  /* ic 集成电路 */
    "\xe7\x94\xb5\xe9\x98\xbb",                                          /* resistor 电阻 */
    "\xe7\x94\xb5\xe5\xae\xb9",                                          /* capacitor 电容 */
    "\xe7\x94\xb5\xe6\x84\x9f",                                          /* inductor 电感 */
    "\xe8\xbf\x9e\xe6\x8e\xa5\xe5\x99\xa8",                              /* connector 连接器 */
    "\xe5\x85\x83\xe4\xbb\xb6",                                          /* other 元件（越界也用它） */
};

/* ===================================================================== */
/* 基础查询                                                              */
/* ===================================================================== */
const char *audio_cmd_text(uint8_t cmd_id)
{
    if (cmd_id < VOICE_CMD_MIN || cmd_id > VOICE_CMD_MAX) {
        return "";
    }
    return kCmdText[cmd_id];
}

const char *audio_fixed_phrase(audio_fixed_phrase_t id)
{
    if (id < 0 || id >= AUDIO_PH_COUNT) {
        return "";
    }
    return kFixedPhrase[id];
}

const char *audio_cat_word(uint8_t cat)
{
    if (cat > (uint8_t)ELEMENT_CAT_MAX) {
        return kCatWord[ELEMENT_CAT_MAX];
    }
    return kCatWord[cat];
}

/* ===================================================================== */
/* 播报语句拼接                                                          */
/* ===================================================================== */
int audio_build_alarm_sentence(const char *ref, uint8_t cat, char *out, uint32_t cap)
{
    /* 拼接：位号 + 类别名 + "异常发热即将断电" */
    char tmp[96];
    int n;

    if (!out || cap == 0U) {
        return 0;
    }
    tmp[0] = '\0';
    n = 0;
    if (ref && ref[0] != '\0') {
        n += snprintf(&tmp[n], sizeof(tmp) - (size_t)n, "%s", ref);
    }
    n += snprintf(&tmp[n], sizeof(tmp) - (size_t)n, "%s", audio_cat_word(cat));
    n += snprintf(&tmp[n], sizeof(tmp) - (size_t)n, "%s",
                  audio_fixed_phrase(AUDIO_PH_ALARM_TAIL));
    if (n < 0) {
        out[0] = '\0';
        return 0;
    }
    /* 复制到输出（截断保护） */
    {
        uint32_t len = (uint32_t)n;
        uint32_t copy = (len < (cap - 1U)) ? len : (cap - 1U);
        memcpy(out, tmp, copy);
        out[copy] = '\0';
        return (int)len;
    }
}

/* ===================================================================== */
/* 命令词状态机                                                          */
/* ===================================================================== */
void audio_cmd_init(audio_cmd_state_t *st)
{
    if (!st) {
        return;
    }
    memset(st, 0, sizeof(*st));
    st->pending = PENDING_NONE;
    st->pending_timeout_ms = PENDING_CONFIRM_TIMEOUT_MS;   /* 10000（§3.4） */
}

void audio_cmd_set_timeout(audio_cmd_state_t *st, uint32_t ms)
{
    if (st) {
        st->pending_timeout_ms = ms;
    }
}

static void set_tts(audio_recog_t *out, audio_fixed_phrase_t ph)
{
    if (out) {
        snprintf(out->tts, sizeof(out->tts), "%s", audio_fixed_phrase(ph));
    }
}

uint8_t audio_cmd_handle(audio_cmd_state_t *st, uint8_t cmd_id, uint16_t conf,
                         uint8_t src, const audio_gate_ctx_t *ctx, uint32_t now_ms,
                         audio_recog_t *out)
{
    audio_gate_ctx_t g;
    uint8_t speech_busy;

    if (!st || !out) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    out->cmd_id = cmd_id;
    out->source = src;
    out->confidence = conf;
    out->pending = st->pending;

    if (ctx) {
        g = *ctx;
    } else {
        memset(&g, 0, sizeof(g));
    }
    speech_busy = g.speech_busy;

    if (src == AUDIO_SRC_MIC) {
        ++st->mic_count;
    } else {
        ++st->sim_count;
    }

    /* ---------- 0. 播报期间不响应（§11.5 互斥：播报期间暂停识别） ---------- */
    if (speech_busy) {
        return 0;
    }

    /* ---------- 1. cmd 13 确认：只作用于当前 pending（§3.4） ---------- */
    if (cmd_id == VOICE_CMD_CONFIRM) {
        if (st->pending == PENDING_NONE) {
            set_tts(out, AUDIO_PH_NO_PENDING);   /* 无待确认项（§7.17） */
            return 0;
        }
        /* 确认生效：清除 pending，交由调用方按 pending 类型执行 */
        out->pending = st->pending;
        out->needs_confirm = 0U;
        {
            audio_fixed_phrase_t ph = (st->pending == PENDING_SHUTDOWN)
                                          ? AUDIO_PH_RECEIVED
                                          : AUDIO_PH_RECEIVED;
            set_tts(out, ph);
        }
        st->pending = PENDING_NONE;
        st->pending_start_ms = 0U;
        return 1;   /* 执行（调用方据 out->pending 判断是 arm 还是 shutdown） */
    }

    /* ---------- 2. 高危指令：进入二次确认（§3.4 / §7.17） ---------- */
    if (cmd_id == VOICE_CMD_CLOSE_RELAY) {
        if (g.locked) {
            set_tts(out, AUDIO_PH_PLEASE_RESET);   /* 锁定态拒绝闭合（§3.5） */
            return 0;
        }
        if (g.relay_closed) {
            set_tts(out, AUDIO_PH_ALREADY_CLOSED); /* MONITOR 中再说闭合（§11.2） */
            return 0;
        }
        st->pending = PENDING_ARM;
        st->pending_start_ms = now_ms ? now_ms : 1U;
        out->needs_confirm = 1U;
        out->pending = PENDING_ARM;
        set_tts(out, AUDIO_PH_CONFIRM_ARM);        /* 确认闭合请说"确认" */
        return 1;
    }
    if (cmd_id == VOICE_CMD_SHUTDOWN) {
        st->pending = PENDING_SHUTDOWN;
        st->pending_start_ms = now_ms ? now_ms : 1U;
        out->needs_confirm = 1U;
        out->pending = PENDING_SHUTDOWN;
        set_tts(out, AUDIO_PH_CONFIRM_SHUTDOWN);   /* 确认关机请说"确认" */
        return 1;
    }

    /* ---------- 3. 停止：最高优先级，任何状态立即执行（§3.4） ---------- */
    if (cmd_id == VOICE_CMD_STOP) {
        set_tts(out, AUDIO_PH_RECEIVED);
        return 1;
    }

    /* ---------- 4. MOVE 行进期间：仅接受"停止"（已上是），屏蔽其余（§3.4） ---------- */
    if (g.moving) {
        /* MOVE 中屏蔽除停止/急停外的语音命令，不播报以免干扰 */
        return 0;
    }

    /* ---------- 5. 运动类命令：仅继电器断开时有效（§3.4） ---------- */
    if (VOICE_CMD_IS_MOTION(cmd_id)) {
        if (g.relay_closed) {
            set_tts(out, AUDIO_PH_PLEASE_OPEN_RELAY);  /* MONITOR 中拒绝并提示 */
            return 0;
        }
        set_tts(out, AUDIO_PH_RECEIVED);
        return 1;
    }

    /* ---------- 6. 断开继电器：已断开播"已断开"（§11.2） ---------- */
    if (cmd_id == VOICE_CMD_OPEN_RELAY) {
        if (!g.relay_closed) {
            set_tts(out, AUDIO_PH_ALREADY_OPEN);
            return 0;
        }
        set_tts(out, AUDIO_PH_RELAY_OPEN);
        return 1;
    }

    /* ---------- 7. 其余命令（电机电源/识别/保存地图）：一次识别即执行（§3.4） ---------- */
    switch (cmd_id) {
    case VOICE_CMD_MOTOR_OFF:
    case VOICE_CMD_MOTOR_ON:
    case VOICE_CMD_REIDENTIFY:
    case VOICE_CMD_SAVE_MAP:
        set_tts(out, AUDIO_PH_RECEIVED);   /* 收到，执行 */
        return 1;
    default:
        return 0;
    }
}

uint8_t audio_cmd_tick(audio_cmd_state_t *st, uint32_t now_ms, char *tts_out, uint32_t cap)
{
    if (!st || st->pending == PENDING_NONE) {
        return 0;
    }
    if ((uint32_t)(now_ms - st->pending_start_ms) >= st->pending_timeout_ms) {
        st->pending = PENDING_NONE;
        st->pending_start_ms = 0U;
        if (tts_out && cap > 0U) {
            snprintf(tts_out, cap, "%s", audio_fixed_phrase(AUDIO_PH_CONFIRM_TIMEOUT));
        }
        return 1;
    }
    return 0;
}
