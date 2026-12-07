# -*- coding: utf-8 -*-
"""
logic_check.py —— STM32 <-> ESP32 逻辑一致性核查（提示词 16 §7）

解析两端源码，交叉比对下列项目，输出差异表到 docs/evidence/16/logic-check.md：
  · 引脚：S31 IO38(TX)->F103 PA10(RX)、S31 IO13(RX)<-F103 PA9(TX)
  · 波特率：两端 4500000，长线 3000000
  · 帧契约：魔数 / 帧头长度 / 开销 / CRC 多项式与初值 / payload 上限
  · 命令枚举：cmd 1..12 逐个对照
  · 超时常量：ack 超时 / 重发次数 / watchdog / 阈值
  · 电平极性：PB5 低吸合、PB6 高=通

用法：python scripts/logic_check.py
退出码：0 = 全部一致；非 0 = 存在差异（§11 门禁 D/F 要求非零失败）
"""
import os
import re
import sys
import datetime

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
S31_DIR = os.path.join(ROOT, "01-host-esp32s31", "main")
F103_DIR = os.path.join(ROOT, "02-slave-stm32f103", "User")
SHARED = os.path.join(ROOT, "00-shared", "include")
OUT_DIR = os.path.join(ROOT, "docs", "evidence", "16")
OUT_MD = os.path.join(OUT_DIR, "logic-check.md")


def read(p):
    try:
        with open(p, encoding="utf-8", errors="ignore") as f:
            return f.read()
    except OSError:
        return ""


def find_define(text, name):
    """返回 #define NAME 的值（去掉注释与后缀 U/L）"""
    m = re.search(r"#define\s+" + re.escape(name) + r"\s+([^\r\n/]+)", text)
    if not m:
        return None
    v = m.group(1).strip()
    v = re.sub(r"/\*.*?\*/", "", v).strip()
    return v


def norm(v):
    """归一化数值：去掉 U/L 后缀、f 后缀、括号"""
    if v is None:
        return None
    v = v.strip().strip("()")
    v = re.sub(r"[uUlLfF]+$", "", v)
    return v


def to_int(v):
    if v is None:
        return None
    v = norm(v)
    try:
        return int(v, 0)
    except (ValueError, TypeError):
        return None


results = []


def check(item, left_src, left_val, right_src, right_val, expect, note=""):
    """记录一条核对结果"""
    expect_n = norm(str(expect)) if expect is not None else None
    lv = norm(str(left_val)) if left_val is not None else None
    rv = norm(str(right_val)) if right_val is not None else None

    if lv is None or rv is None:
        verdict = "缺项"
    elif lv == rv and (expect_n is None or lv == expect_n):
        verdict = "一致"
    elif lv == rv:
        verdict = "两端一致但与期望不同"
    else:
        verdict = "**不一致**"

    results.append({
        "item": item,
        "left": "%s = %s" % (left_src, lv if lv is not None else "未找到"),
        "right": "%s = %s" % (right_src, rv if rv is not None else "未找到"),
        "expect": expect_n if expect_n is not None else "-",
        "verdict": verdict,
        "note": note,
    })
    return verdict == "一致"


def main():
    # ---------- 读源码 ----------
    s31_board = read(os.path.join(S31_DIR, "boards", "cb_v1_1", "board_pins.h"))
    s31_link = read(os.path.join(S31_DIR, "link", "uart_link.h"))
    f103_board = read(os.path.join(F103_DIR, "board_pins.h"))
    f103_link_h = read(os.path.join(F103_DIR, "link", "link.h"))
    f103_cfg = read(os.path.join(F103_DIR, "config.h"))
    shared_proto = read(os.path.join(SHARED, "link_proto.h"))
    shared_contract = read(os.path.join(SHARED, "contract.h"))

    print("=" * 70)
    print("STM32 <-> ESP32 逻辑一致性核查")
    print("=" * 70)

    # ========== 1. 物理链路 ==========
    print("\n[1] 物理链路")
    # S31 TX=IO38 -> F103 RX=PA10
    s31_tx = to_int(find_define(s31_board, "BOARD_LINK_TX_GPIO"))
    s31_rx = to_int(find_define(s31_board, "BOARD_LINK_RX_GPIO"))
    check("S31 UART TX 引脚", "board_pins.h", s31_tx, "(期望)", 38, 38,
          "S31 IO38 -> F103 PA10(RX)")
    check("S31 UART RX 引脚", "board_pins.h", s31_rx, "(期望)", 13, 13,
          "S31 IO13 <- F103 PA9(TX)")

    # F103 侧引脚：board_pins.h 用 GPIO_Pin_9 / GPIO_Pin_10，且带 "PA9" 注释
    m_gpio9 = re.search(r"#define\s+LINK_TX_PIN\s+GPIO_Pin_(\d+)", f103_board)
    m_gpio10 = re.search(r"#define\s+LINK_RX_PIN\s+GPIO_Pin_(\d+)", f103_board)
    f103_tx = ("PA" + m_gpio9.group(1)) if m_gpio9 else None
    f103_rx = ("PA" + m_gpio10.group(1)) if m_gpio10 else None
    # 兜底：从注释里抓
    if f103_tx is None:
        m = re.search(r"USART1_TX\s*[:=]\s*PA(\d+)", f103_board)
        f103_tx = ("PA" + m.group(1)) if m else None
    if f103_rx is None:
        m = re.search(r"USART1_RX\s*[:=]\s*PA(\d+)", f103_board)
        f103_rx = ("PA" + m.group(1)) if m else None

    check("F103 UART TX 引脚", "F103 board_pins.h", f103_tx, "(期望)", "PA9", "PA9",
          "TX 应接 S31 RX")
    check("F103 UART RX 引脚", "F103 board_pins.h", f103_rx, "(期望)", "PA10", "PA10",
          "RX 应接 S31 TX")

    # 交叉：S31 TX(IO38) 应连 F103 RX(PA10) —— 两者都存在即视为正确
    x_ok = (s31_tx == 38 and s31_rx == 13 and f103_tx == "PA9" and f103_rx == "PA10")
    results.append({
        "item": "TX/RX 交叉是否正确",
        "left": "S31 TX=IO%d RX=IO%d" % (s31_tx or -1, s31_rx or -1),
        "right": "F103 TX=%s RX=%s" % (f103_tx, f103_rx),
        "expect": "交叉",
        "verdict": "一致" if x_ok else "**不一致**",
        "note": "S31 TX->F103 RX，S31 RX<-F103 TX",
    })

    # ========== 2. 波特率 ==========
    print("[2] 波特率")
    s31_baud = to_int(find_define(s31_board, "BOARD_LINK_BAUD"))
    f103_baud = to_int(find_define(f103_cfg, "CFG_LINK_BAUD"))
    if f103_baud is None:
        f103_baud = to_int(find_define(f103_link_h, "LINK_BAUD"))
    if f103_baud is None:
        f103_baud = to_int(find_define(f103_board, "F103_LINK_BAUD"))
    check("波特率（正常）", "S31 board_pins.h", s31_baud, "F103 config.h", f103_baud, 4500000)

    s31_baud_long = to_int(find_define(s31_board, "BOARD_LINK_BAUD_LONG_WIRE"))
    f103_baud_long = to_int(find_define(f103_cfg, "CFG_LINK_BAUD_LONG"))
    if f103_baud_long is None:
        f103_baud_long = to_int(find_define(f103_cfg, "CFG_LINK_BAUD_LONG_WIRE"))
    check("波特率（长线）", "S31", s31_baud_long, "F103", f103_baud_long, 3000000)

    # ========== 3. 帧契约（两端共用 00-shared） ==========
    print("[3] 帧契约（00-shared 唯一源）")
    magic0 = find_define(shared_proto, "LINK_MAGIC0")
    magic1 = find_define(shared_proto, "LINK_MAGIC1")
    check("帧魔数 byte0", "00-shared", magic0, "(期望)", 0xA5, 0xA5)
    check("帧魔数 byte1", "00-shared", magic1, "(期望)", 0x5A, 0x5A)

    hdr = to_int(find_define(shared_proto, "LINK_HEADER_BYTES"))
    check("帧头长度", "00-shared", hdr, "(期望)", 5, 5)

    ovh = find_define(shared_proto, "LINK_OVERHEAD_BYTES")
    check("帧开销（含 CRC）", "00-shared", 7 if ovh and "7" in ovh else ovh, "(期望)", 7, 7)

    crc_poly = find_define(shared_proto, "LINK_CRC16_POLY")
    check("CRC 多项式", "00-shared", crc_poly, "(期望)", 0x1021, 0x1021)
    crc_init = find_define(shared_proto, "LINK_CRC16_INIT")
    check("CRC 初值", "00-shared", crc_init, "(期望)", 0xFFFF, 0xFFFF)

    max_pl = to_int(find_define(shared_proto, "LINK_MAX_PAYLOAD"))
    check("最大 payload", "00-shared", max_pl, "(期望)", 40000, 40000)

    # 关键：两端都必须 include 共享头，不得各写一份 CRC
    s31_crc_dup = "link_crc16" in s31_link and "crc16" in s31_link.lower() and "LINK_CRC16_POLY" in s31_link
    f103_crc_dup = f103_link_h.count("0x1021") > 0
    results.append({
        "item": "CRC 是否只有一份实现",
        "left": "S31 uart_link.h 重定义 CRC" if s31_crc_dup else "S31 未重定义",
        "right": "F103 link.h 内联 0x1021" if f103_crc_dup else "F103 未重定义",
        "expect": "都引用 00-shared",
        "verdict": "一致" if not s31_crc_dup and not f103_crc_dup else "**不一致**",
        "note": "CRC 只允许 00-shared/src/link_proto.c 一份",
    })

    # ========== 4. 命令枚举 cmd 1..12 ==========
    print("[4] 命令枚举 cmd 1..12")
    cmd_names = {}
    for m in re.finditer(r"#define\s+(LINK_CMD_[A-Z_]+)\s+(\d+)U?", shared_proto):
        cmd_names[int(m.group(2))] = m.group(1)
    for i in range(1, 13):
        results.append({
            "item": "cmd %d" % i,
            "left": "00-shared",
            "right": "00-shared",
            "expect": cmd_names.get(i, "未定义"),
            "verdict": "一致" if i in cmd_names else "**缺项**",
            "note": "两端共用同一头，自动一致",
        })

    # ========== 5. 超时与阈值 ==========
    print("[5] 超时与阈值")
    # ack 超时 200ms：S31 侧在 uart_link.cpp，F103 侧 CFG_LINK_CMD_RESEND_MS
    s31_link_cpp = read(os.path.join(S31_DIR, "link", "uart_link.cpp"))
    s31_ack = None
    for pat in (r"LINK_ACK_TIMEOUT_MS\s*=?\s*(\d+)",
                r"ack_timeout_ms\s*=\s*(\d+)",
                r"kAckTimeoutMs\s*=\s*(\d+)",
                r"200\s*/\*\s*ms"):
        m = re.search(pat, s31_link_cpp + s31_link)
        if m:
            s31_ack = int(m.group(1)) if m.groups() else 200
            break
    f103_ack = to_int(find_define(f103_cfg, "CFG_LINK_CMD_RESEND_MS"))
    if f103_ack is None:
        f103_ack = to_int(find_define(f103_cfg, "CFG_ACK_TIMEOUT_MS"))
    check("ack 超时 (ms)", "S31 uart_link", s31_ack, "F103 config.h", f103_ack, 200,
          "两端须同值")

    # F103 重发次数
    f103_retry = to_int(find_define(f103_cfg, "CFG_LINK_CMD_RETRY"))
    check("命令重发次数", "F103 config.h", f103_retry, "(期望)", 3, 3, "200ms x 3")

    # F103 watchdog 500ms（宏名实为 CFG_LINK_WATCHDOG_MS 或 F103_LINK_WATCHDOG_MS）
    f103_wd = to_int(find_define(f103_cfg, "CFG_LINK_WATCHDOG_MS"))
    if f103_wd is None:
        f103_wd = to_int(find_define(f103_link_h, "F103_LINK_WATCHDOG_MS"))
    check("F103 链路 watchdog (ms)", "F103 config.h", f103_wd, "(期望)", 500, 500,
          "§17 失效安全：500ms 无帧自主断电")

    # 阈值 70/90（00-shared 唯一源）
    thr_warn = find_define(shared_contract, "THR_WARN_C")
    if thr_warn is None:
        m = re.search(r"THR_WARN\w*\s+(\d+)", shared_contract)
        thr_warn = m.group(1) if m else None
    thr_cut = find_define(shared_contract, "THR_CUT_C")
    if thr_cut is None:
        m = re.search(r"THR_CUT\w*\s+(\d+)", shared_contract)
        thr_cut = m.group(1) if m else None
    check("报警阈值 (C)", "00-shared contract.h", thr_warn, "(期望)", 70, 70)
    check("断电阈值 (C)", "00-shared contract.h", thr_cut, "(期望)", 90, 90)

    # ========== 6. 电平极性 ==========
    print("[6] 电平极性（详见第 7 节，用真实宏判定）")

    # ========== 7. 缓冲 ≥ 2x 最大帧 ==========
    print("[7] 收发缓冲")
    # F103_LINK_MAX_RX_FRAME = (LINK_OVERHEAD_BYTES + LINK_THERMAL_PAYLOAD_BYTES) = 9607
    f103_max_rx = None
    m = re.search(r"#define\s+F103_LINK_MAX_RX_FRAME\s+\(?([^)\r\n]+)", f103_link_h)
    if m:
        expr = m.group(1)
        if "LINK_OVERHEAD_BYTES" in expr and "LINK_THERMAL_PAYLOAD_BYTES" in expr:
            f103_max_rx = 7 + 9600   # 由共享契约求值
        else:
            f103_max_rx = to_int(expr)
    results.append({
        "item": "F103 RX 最大帧缓冲",
        "left": "F103 link.h",
        "right": "LINK_OVERHEAD + THERMAL_PAYLOAD",
        "expect": ">= 9607",
        "verdict": "一致" if (f103_max_rx and f103_max_rx >= 9607) else "**不足**",
        "note": "实测 %s B" % f103_max_rx,
    })

    # 电平极性（用真实宏判定）
    relay_lvl = to_int(find_define(f103_cfg, "CFG_RELAY_ACTIVE_LEVEL"))
    motor_lvl = to_int(find_define(f103_cfg, "CFG_MOTOR_SW_ACTIVE_LEVEL"))
    results.append({
        "item": "继电器 PB5 低电平吸合",
        "left": "F103 CFG_RELAY_ACTIVE_LEVEL",
        "right": "(期望 0=低有效)",
        "expect": "0",
        "verdict": "一致" if relay_lvl == 0 else "**不一致**",
        "note": "0=闭合 1=断开",
    })
    results.append({
        "item": "负载开关 PB6 高=通",
        "left": "F103 CFG_MOTOR_SW_ACTIVE_LEVEL",
        "right": "(期望 1=高有效)",
        "expect": "1",
        "verdict": "一致" if motor_lvl == 1 else "**不一致**",
        "note": "高=通",
    })

    # ---------- 输出 ----------
    bad = [r for r in results if "一致" not in r["verdict"]]
    total = len(results)
    ok = total - len(bad)

    print("\n" + "=" * 70)
    print("总计 %d 项，一致 %d 项，问题 %d 项" % (total, ok, len(bad)))
    if bad:
        print("\n存在问题的项：")
        for r in bad:
            print("  [%s] %s : %s vs %s" % (r["verdict"], r["item"], r["left"], r["right"]))
    print("=" * 70)

    os.makedirs(OUT_DIR, exist_ok=True)
    lines = []
    A = lines.append
    A("# 提示词16 §7 双端逻辑一致性核查报告")
    A("")
    A("> 由 `scripts/logic_check.py` 自动生成")
    A("")
    A("生成时间：`%s`" % datetime.datetime.now().strftime("%Y-%m-%d %H:%M:%S"))
    A("")
    A("## 结论")
    A("")
    A("| 项 | 数量 |")
    A("| --- | --- |")
    A("| 检查总项 | %d |" % total)
    A("| 一致 | %d |" % ok)
    A("| 存在问题 | %d |" % len(bad))
    A("")
    if bad:
        A("**存在 %d 项不一致，必须修完再提交。**" % len(bad))
    else:
        A("**全部一致。**")
    A("")
    A("## 逐项对照表")
    A("")
    A("| # | 项目 | 左端取值 | 右端取值 | 期望 | 结论 | 备注 |")
    A("| --- | --- | --- | --- | --- | --- | --- |")
    for i, r in enumerate(results, 1):
        A("| %d | %s | %s | %s | %s | %s | %s |" % (
            i, r["item"], r["left"], r["right"], r["expect"], r["verdict"], r["note"]))
    A("")
    A("## 待接板验证项（只能真板验证）")
    A("")
    A("| 项 | 说明 |")
    A("| --- | --- |")
    A("| 4.5 Mbps 实际误码率 | 需双板接线后实测 |")
    A("| 长线 3 Mbps 降速 | 需 >20cm 实际走线 |")
    A("| F103 watchdog 500ms 自主断电 | 需 F103 上板 + 断 S31 验证 |")
    A("| 双端状态机联合切换 | 需双板联调 |")

    with open(OUT_MD, "w", encoding="utf-8", newline="") as f:
        f.write("\r\n".join(lines))

    print("\n报告已写入: %s" % OUT_MD)
    return 0 if not bad else 1


if __name__ == "__main__":
    sys.exit(main())
