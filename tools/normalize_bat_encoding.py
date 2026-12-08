# -*- coding: utf-8 -*-
"""
统一项目内 .bat 的编码与代码页（提示词15 第四节）

目标：
  · 全部改为 UTF-8（无 BOM）+ CRLF
  · 代码页统一 chcp 65001
  · 禁止 chcp 936
  · 禁止 UTF-8 BOM（cmd 会把 BOM 当命令）
  · 一键脚本\\00-脚本总菜单.bat 每次 call 子脚本返回后补 chcp 65001 >nul

范围（提示词点名 22 个）：
  tools\\*.bat                                    5 个
  00-shared\\tools\\serial\\*.bat                   3 个
  一键脚本\\*.bat                                  14 个

根目录 6 个入口脚本已是 UTF-8 + 65001，保持不动。

用法：
  python tools\normalize_bat_encoding.py            # 实际转换
  python tools\normalize_bat_encoding.py --check    # 只检查不修改
"""
import os
import re
import sys

ROOT = r"C:\Users\yyn\Desktop\电路板过热保护器"

TARGET_DIRS = [
    os.path.join(ROOT, "tools"),
    os.path.join(ROOT, "00-shared", "tools", "serial"),
    os.path.join(ROOT, "一键脚本"),
    # 根目录 6 个入口脚本：编码已是 UTF-8 + chcp 65001，但**换行是 LF**，
    # cmd.exe 需要 CRLF，否则会把中文行解析错位
    # （实测 跑主机单测.bat 报 '运算，不碰任何板子' is not recognized）。
    # 这里一并纳入，只为修换行 + 规整 chcp，不改变它们的设计。
    ROOT,
]

MENU_BAT = os.path.join(ROOT, "一键脚本", "00-脚本总菜单.bat")

CHECK_ONLY = "--check" in sys.argv


def decode_bytes(b):
    """先试 UTF-8（严格），失败再按 GBK 解"""
    try:
        return b.decode("utf-8"), "utf-8"
    except UnicodeDecodeError:
        pass
    try:
        return b.decode("gbk"), "gbk"
    except UnicodeDecodeError:
        return b.decode("gbk", errors="replace"), "gbk(replace)"


def normalize_text(txt, is_menu):
    # 统一换行到 \n 再处理
    txt = txt.replace("\r\n", "\n").replace("\r", "\n")

    # chcp 936 -> chcp 65001（大小写不敏感）
    # 注意 \1 已经含尾随空格，不要再加空格，否则出现 "chcp  65001"
    txt = re.sub(r"(?im)^(\s*chcp\s+)936(\s*>nul)?\s*$", r"\g<1>65001\g<2>", txt)
    # 规整可能已存在的多空格写法 "chcp  65001" -> "chcp 65001"
    txt = re.sub(r"(?im)^(\s*chcp)\s+65001(\s*>nul)?\s*$", r"\g<1> 65001\g<2>", txt)

    # 若完全没有 chcp 行，在 @echo off 后补一行
    if not re.search(r"(?im)^\s*chcp\s+65001", txt):
        txt = re.sub(r"(?im)^(@echo\s+off)\s*$",
                     r"\1\nchcp 65001 >nul", txt, count=1)

    if is_menu:
        # 菜单：每次 call 子脚本返回后补 chcp 65001 >nul，防止子脚本污染代码页
        # 幂等：若下一行已经是 chcp 就不重复插入
        lines = txt.split("\n")
        out = []
        for i, ln in enumerate(lines):
            out.append(ln)
            if re.match(r'(?i)^\s*if\s+"%CHOICE%"\s*==\s*"\d+"\s+call\s+"', ln):
                nxt = lines[i + 1] if i + 1 < len(lines) else ""
                if not re.match(r"(?i)^\s*chcp\s+65001", nxt):
                    out.append("chcp 65001 >nul")
        txt = "\n".join(out)

    # ---------------------------------------------------------------
    # 调 python 的脚本：必须同时把 Python 的 stdio 编码设为 UTF-8
    #
    # 【为什么】控制台被 chcp 65001 改成 UTF-8 后，
    #   Python 3 在 Windows 上仍按 ANSI(GBK) 编码 stdout，
    #   于是脚本里写的中文被当成 GBK 字节输出 → 控制台按 UTF-8 解 → 乱码。
    #   实测 serial_log.py 打印"通信端口"变成 "ͨ�Ŷ˿�"。
    #   PYTHONUTF8=1 打开 UTF-8 模式，PYTHONIOENCODING 兜底。
    # ---------------------------------------------------------------
    if re.search(r"(?i)\bpython\b", txt) and "PYTHONIOENCODING" not in txt:
        lines = txt.split("\n")
        out = []
        injected = False
        for ln in lines:
            out.append(ln)
            if not injected and re.match(r"(?i)^\s*chcp\s+65001", ln):
                out.append("set PYTHONUTF8=1")
                out.append("set PYTHONIOENCODING=utf-8")
                injected = True
        txt = "\n".join(out)

    # 输出统一 CRLF
    txt = txt.replace("\n", "\r\n")
    return txt


def main():
    changed = 0
    files = 0

    for d in TARGET_DIRS:
        if not os.path.isdir(d):
            print("[skip] 目录不存在: %s" % d)
            continue
        for name in sorted(os.listdir(d)):
            if not name.lower().endswith(".bat"):
                continue
            path = os.path.join(d, name)
            files += 1
            raw = open(path, "rb").read()

            has_bom = raw.startswith(b"\xef\xbb\xbf")
            body = raw[3:] if has_bom else raw
            txt, enc = decode_bytes(body)
            is_menu = os.path.abspath(path) == os.path.abspath(MENU_BAT)

            new_txt = normalize_text(txt, is_menu)
            new_bytes = new_txt.encode("utf-8")   # 无 BOM

            needs = has_bom or (raw != new_bytes)
            rel = os.path.relpath(path, ROOT)
            if needs:
                if CHECK_ONLY:
                    print("[需转换] %-46s 原编码=%s BOM=%s" % (rel, enc, has_bom))
                else:
                    with open(path, "wb") as f:
                        f.write(new_bytes)
                    print("[已转换] %-46s 原编码=%s BOM=%s -> UTF-8" % (rel, enc, has_bom))
                changed += 1
            else:
                print("[已合规] %s" % rel)

    print("")
    print("扫描 %d 个 .bat，需转换/已转换 %d 个%s"
          % (files, changed, "（仅检查）" if CHECK_ONLY else ""))
    return 0


if __name__ == "__main__":
    sys.exit(main())
