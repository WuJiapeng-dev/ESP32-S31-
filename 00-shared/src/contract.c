/**
 * @file contract.c
 * @brief 模块 08 · 数据契约的字符串/枚举辅助实现（双端共用，纯 C，无平台依赖）
 *
 * 契约：contract.h（唯一源）。字符串名按 §11.1 / §3.4 固定，不得改动：
 *   cat: regulator/ic/resistor/capacitor/inductor/connector/other
 *   JSON cmd: move/stop/reset/arm/disarm/motor_on/motor_off/shutdown/set_threshold/
 *             set_cmdword/get_log/config_wifi/export_cfg/import_cfg/reidentify/save_map/
 *             thermal_init/thermal_calib/get_thermal_cfg
 *   JSON evt: alarm/cutoff/dock/reset/calib
 *
 * 引脚落值（§17）见 contract.h 文件头；本文件不涉及具体引脚。
 */
#include "contract.h"

#include <string.h>

/* ---------------- cat 枚举 <-> 字符串（§11.1 固定名） ---------------- */
/* 下标 0..6 对应 7 个枚举值；越界统一返回 "other" */
static const char *const kCatStr[7] = {
    "regulator",  /* ELEMENT_CAT_REGULATOR = 0 */
    "ic",         /* ELEMENT_CAT_IC        = 1 */
    "resistor",   /* ELEMENT_CAT_RESISTOR  = 2 */
    "capacitor",  /* ELEMENT_CAT_CAPACITOR = 3 */
    "inductor",   /* ELEMENT_CAT_INDUCTOR  = 4 */
    "connector",  /* ELEMENT_CAT_CONNECTOR = 5 */
    "other",      /* ELEMENT_CAT_OTHER     = 6 */
};

const char *element_cat_to_str(element_cat_t cat)
{
    if ((int)cat < 0 || (int)cat > (int)ELEMENT_CAT_MAX) {
        return kCatStr[6];   /* "other" 兜底 */
    }
    return kCatStr[(int)cat];
}

element_cat_t element_cat_from_str(const char *s)
{
    int i;
    if (!s) {
        return ELEMENT_CAT_OTHER;
    }
    for (i = 0; i <= (int)ELEMENT_CAT_MAX; ++i) {
        if (strcmp(s, kCatStr[i]) == 0) {
            return (element_cat_t)i;
        }
    }
    return ELEMENT_CAT_OTHER;
}

/* ---------------- 语音命令词默认文本（§3.4 / §6：13 条） ---------------- */
/* 下标 0 未使用（id 从 1 开始）；NVS cfg/cmdwords 有值时覆盖这里 */
const char *const kVoiceCmdDefaultText[VOICE_CMD_MAX + 1] = {
    "",                  /* 0 未使用 */
    "\xe9\x97\xad\xe5\x90\x88\xe7\xbb\xa7\xe7\x94\xb5\xe5\x99\xa8",         /* 1  VOICE_CMD_CLOSE_RELAY */
    "\xe6\x96\xad\xe5\xbc\x80\xe7\xbb\xa7\xe7\x94\xb5\xe5\x99\xa8",         /* 2  VOICE_CMD_OPEN_RELAY */
    "\xe5\x85\xb3\xe9\x97\xad\xe7\xa7\xbb\xe5\x8a\xa8",           /* 3  VOICE_CMD_MOTOR_OFF */
    "\xe5\x90\xaf\xe5\x8a\xa8\xe7\xa7\xbb\xe5\x8a\xa8",           /* 4  VOICE_CMD_MOTOR_ON */
    "\xe5\x85\xb3\xe9\x97\xad\xe8\xa3\x85\xe7\xbd\xae",           /* 5  VOICE_CMD_SHUTDOWN */
    "\xe5\x89\x8d\xe8\xbf\x9b",               /* 6  VOICE_CMD_FORWARD */
    "\xe5\x90\x8e\xe9\x80\x80",               /* 7  VOICE_CMD_BACKWARD */
    "\xe5\xb7\xa6\xe8\xbd\xac",               /* 8  VOICE_CMD_TURN_LEFT */
    "\xe5\x8f\xb3\xe8\xbd\xac",               /* 9  VOICE_CMD_TURN_RIGHT */
    "\xe5\x81\x9c\xe6\xad\xa2",               /* 10 VOICE_CMD_STOP */
    "\xe9\x87\x8d\xe6\x96\xb0\xe8\xaf\x86\xe5\x88\xab\xe7\x94\xb5\xe8\xb7\xaf\xe6\x9d\xbf",      /* 11 VOICE_CMD_REIDENTIFY */
    "\xe4\xbf\x9d\xe5\xad\x98\xe5\x85\x83\xe4\xbb\xb6\xe5\x9c\xb0\xe5\x9b\xbe",        /* 12 VOICE_CMD_SAVE_MAP */
    "\xe7\xa1\xae\xe8\xae\xa4",               /* 13 VOICE_CMD_CONFIRM */
};

/* ---------------- JSON cmd 枚举 <-> 字符串（§11.1 固定，不得改） ---------------- */
static const char *const kJsonCmdStr[JSON_CMD_COUNT] = {
    "move",             /* JSON_CMD_MOVE */
    "stop",             /* JSON_CMD_STOP */
    "reset",            /* JSON_CMD_RESET */
    "arm",              /* JSON_CMD_ARM */
    "disarm",           /* JSON_CMD_DISARM */
    "motor_on",         /* JSON_CMD_MOTOR_ON */
    "motor_off",        /* JSON_CMD_MOTOR_OFF */
    "shutdown",         /* JSON_CMD_SHUTDOWN */
    "set_threshold",    /* JSON_CMD_SET_THRESHOLD */
    "set_cmdword",      /* JSON_CMD_SET_CMDWORD */
    "get_log",          /* JSON_CMD_GET_LOG */
    "config_wifi",      /* JSON_CMD_CONFIG_WIFI */
    "export_cfg",       /* JSON_CMD_EXPORT_CFG */
    "import_cfg",       /* JSON_CMD_IMPORT_CFG */
    "reidentify",       /* JSON_CMD_REIDENTIFY */
    "save_map",         /* JSON_CMD_SAVE_MAP */
    "thermal_init",     /* JSON_CMD_THERMAL_INIT */
    "thermal_calib",    /* JSON_CMD_THERMAL_CALIB */
    "get_thermal_cfg",  /* JSON_CMD_GET_THERMAL_CFG */
};

const char *json_cmd_to_str(json_cmd_t c)
{
    if ((unsigned)c >= (unsigned)JSON_CMD_COUNT) {
        return "";
    }
    return kJsonCmdStr[(int)c];
}

/* ---------------- JSON evt 枚举 <-> 字符串 ---------------- */
static const char *const kJsonEvtStr[JSON_EVT_COUNT] = {
    "alarm",   /* JSON_EVT_ALARM */
    "cutoff",  /* JSON_EVT_CUTOFF */
    "dock",    /* JSON_EVT_DOCK */
    "reset",   /* JSON_EVT_RESET */
    "calib",   /* JSON_EVT_CALIB */
};

const char *json_evt_to_str(json_evt_t e)
{
    if ((unsigned)e >= (unsigned)JSON_EVT_COUNT) {
        return "";
    }
    return kJsonEvtStr[(int)e];
}
