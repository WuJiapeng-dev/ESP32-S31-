# -*- coding: utf-8 -*-
"""
一次性把项目内所有源 Markdown 转成 Word（覆盖式，不产生 _1/_2 副本）

被 生成Word文档.bat / 一键脚本\\14-生成Word文档.bat 调用。

设计要点：
  · 复用 tools/md2docx_general.py 的排版逻辑（表格零溢出、标题去反引号、
    警告词标红、代码块灰底等），不再另写一套
  · **覆盖**输出到 docs/word/ 同名 .docx —— 原 09-build/md2docx.py --all
    遇到同名文件会生成 xxx_1.docx，导致改了 md 但 Word 没真正更新
  · 跳过第三方组件目录（managed_components），避免把别人的 README 也转进来

用法：
    python tools/gen_all_docx.py
    python tools/gen_all_docx.py --list     # 只列出会转换哪些
"""
import os
import sys

ROOT = r"C:\Users\yyn\Desktop\电路板过热保护器"
WORD_DIR = os.path.join(ROOT, "docs", "word")

sys.path.insert(0, os.path.join(ROOT, "tools"))
import md2docx_general as G   # noqa: E402

# 需要转换的源 md（相对 ROOT）→ 输出文件名（不含扩展名）
TARGETS = [
    ("README.md", "README"),
    ("WIRING.md", "WIRING"),
    ("接线表-最终版.md", "接线表-最终版"),
    ("项目总起大纲.md", "项目总起大纲"),
    ("docs/一期交付总览.md", "一期交付总览"),
    ("docs/使用说明书.md", "使用说明书"),
    ("docs/接完线怎么用.md", "接完线怎么用"),
    ("docs/网站使用与配置.md", "网站使用与配置"),
    ("docs/架构变更-SPI显示.md", "架构变更-SPI显示"),
    ("docs/WiFi联网与网站使用.md", "WiFi联网与网站使用"),
    ("docs/功能清单.md", "功能清单"),
    ("docs/云端语音与标定快照.md", "云端语音与标定快照"),
    ("docs/使用与配置手册.md", "使用与配置手册"),
    ("docs/本期改动与网站配置使用.md", "本期改动与网站配置使用"),
    ("docs/提示词/00-索引.md", "00-阅读索引"),
    # 各模块 README
    ("01-host-esp32s31/main/recog/README_01.md", "README_01"),
    ("01-host-esp32s31/main/thermal/README_02.md", "README_02"),
    ("01-host-esp32s31/main/judge/README_03.md", "README_03"),
    ("01-host-esp32s31/main/audio/README_04.md", "README_04"),
    ("01-host-esp32s31/main/protect/README_05.md", "README_05"),
    ("01-host-esp32s31/main/app/README_06.md", "README_06"),
    ("02-slave-stm32f103/User/README_07.md", "README_07"),
    ("01-host-esp32s31/main/link/README_08.md", "README_08"),
    ("01-host-esp32s31/tools/calib/README_09.md", "README_09"),
    ("03-web-verify/README_13.md", "README_13"),
    ("docs/evidence/app/README_集成验证.md", "README_集成验证"),
]


def main():
    list_only = "--list" in sys.argv
    os.makedirs(WORD_DIR, exist_ok=True)

    ok = 0
    skipped = 0
    for rel, outname in TARGETS:
        src = os.path.join(ROOT, rel)
        if not os.path.isfile(src):
            print("[skip] 源文件不存在: %s" % rel)
            skipped += 1
            continue
        dst = os.path.join(WORD_DIR, outname + ".docx")
        if list_only:
            print("%-52s -> docs/word/%s.docx" % (rel, outname))
            continue
        try:
            G.convert(src, dst)      # 覆盖写，不产生副本
            ok += 1
        except PermissionError:
            print("[占用] %s 正被 Word 打开，跳过（关掉 Word 后重跑）" % dst)
            skipped += 1
        except Exception as e:      # noqa: BLE001
            print("[失败] %s: %s" % (rel, e))
            skipped += 1

    if list_only:
        return 0
    print("")
    print("共转换 %d 个，跳过/失败 %d 个，输出目录: %s" % (ok, skipped, WORD_DIR))
    return 0


if __name__ == "__main__":
    sys.exit(main())
