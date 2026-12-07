# -*- coding: utf-8 -*-
"""
整合 F103 源文件的头文件包含（提示词：将必要的留下，重复的删除，整合到一起）

策略：
  · 每个 .c 都需要 stm32f10x.h + board_pins.h + config.h → 合并为 project.h 一行
  · 各模块自己的功能头（display.h/link.h/...）保留不动
  · 标准 C 头（stdio.h/string.h）保留，但归到 project.h 之后
  · 有保护宏，重复 include 不会出错，但可读性差 → 统一收口

用法：python tools/merge_f103_includes.py [--dry-run]
"""
import os
import re
import sys

USER = r"C:\Users\yyn\Desktop\电路板过热保护器\02-slave-stm32f103\User"

# 这些头由 project.h 统一提供，.c 里不再单独写
COMMON = {"stm32f10x.h", "board_pins.h", "config.h",
          "stdint.h", "stdbool.h", "stddef.h"}

DRY = "--dry-run" in sys.argv

# 需要处理的 .c 文件（相对 USER）
TARGETS = [
    r"main.c",
    r"stm32f10x_it.c",
    r"timebase.c",
    r"display\display.c",
    r"key\key.c",
    r"link\link.c",
    r"link\link_port.c",
    r"motion\motion.c",
    r"protect\protect.c",
]

INC_RE = re.compile(r'^\s*#include\s+[<"]([^>"]+)[>"]\s*(?:/\*.*?\*/)?\s*$')


def process(rel):
    path = os.path.join(USER, rel)
    if not os.path.exists(path):
        print("  [skip] %s 不存在" % rel)
        return False

    with open(path, encoding="utf-8", errors="ignore") as f:
        lines = f.read().split("\n")

    # 找出所有 #include 行及其行号
    include_idx = []
    for i, ln in enumerate(lines):
        m = INC_RE.match(ln)
        if m:
            include_idx.append((i, m.group(1)))

    if not include_idx:
        print("  [skip] %s 无 include" % rel)
        return False

    present = {name for _i, name in include_idx}
    common_found = present & COMMON
    if not common_found:
        print("  [skip] %s 无公共头" % rel)
        return False

    # 收集需要保留的（非公共头）
    keep = []
    for i, name in include_idx:
        if name not in COMMON:
            keep.append((i, name))

    # 构造替换：第一个公共头的位置插入 project.h，删掉所有其它公共头行，
    # 保留的私有头放到 project.h 之后
    first_common_line = None
    for i, name in include_idx:
        if name in COMMON:
            first_common_line = i
            break

    if first_common_line is None:
        return False

    new_lines = []
    inserted = False
    for i, ln in enumerate(lines):
        m = INC_RE.match(ln)
        if m and m.group(1) in COMMON:
            if not inserted:
                new_lines.append('#include "project.h"')
                inserted = True
            # 其它公共头整行丢弃
            continue
        new_lines.append(ln)

    # 统计
    removed = len(common_found)
    old_count = sum(1 for _i, n in include_idx)
    new_count = 1 + len(keep)

    print("  [%s] %-22s include %d -> %d 行（删除 %d 个重复公共头）%s"
          % ("dry" if DRY else "ok", rel, old_count, new_count, removed,
             "" if DRY else ""))

    if not DRY:
        with open(path, "w", encoding="utf-8", newline="") as f:
            f.write("\n".join(new_lines))
    return True


def main():
    print("=== 整合 F103 头文件包含 ===")
    print("公共头（归入 project.h）：stm32f10x.h / board_pins.h / config.h / stdint.h 等")
    print("")
    n = 0
    for rel in TARGETS:
        if process(rel):
            n += 1
    print("")
    print("处理了 %d 个文件" % n)
    return 0


if __name__ == "__main__":
    sys.exit(main())
