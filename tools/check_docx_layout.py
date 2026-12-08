# -*- coding: utf-8 -*-
"""校验 docs/word 下关键 Word 的版式：A4 横向、表格零溢出、无残留反引号"""
import os
import sys

from docx import Document

WORD = r"C:\Users\yyn\Desktop\电路板过热保护器\docs\word"

# 重点检查本轮改过的几份
CHECK = ["接线表-最终版.docx", "WIRING.docx", "接完线怎么用.docx",
         "使用说明书.docx", "项目总起大纲.docx", "README.docx"]

bad = 0
for name in CHECK:
    p = os.path.join(WORD, name)
    if not os.path.isfile(p):
        print("[缺] %s" % name)
        bad += 1
        continue
    d = Document(p)
    s = d.sections[0]
    orient = "横向" if s.orientation == 1 else "纵向"
    avail = s.page_width.cm - s.left_margin.cm - s.right_margin.cm

    overflow = 0
    maxw = 0.0
    for t in d.tables:
        w = 0.0
        for c in t.rows[0].cells:
            if c.width:
                w += c.width.cm
        if w > maxw:
            maxw = w
        if w > avail + 0.5:
            overflow += 1

    # 反引号 / 星号残留
    residue = 0
    for par in d.paragraphs:
        if "`" in par.text or "**" in par.text:
            residue += 1
    for t in d.tables:
        for row in t.rows:
            for cell in row.cells:
                if "`" in cell.text or "**" in cell.text:
                    residue += 1
                    break

    ok = (overflow == 0 and residue == 0)
    print("%-26s %s 可用%.1fcm 表格%d张 最宽%.1fcm 溢出%d 残留%d  %s"
          % (name, orient, avail, len(d.tables), maxw, overflow, residue,
             "OK" if ok else "**问题**"))
    if not ok:
        bad += 1

print("")
print("检查 %d 份，问题 %d 份" % (len(CHECK), bad))
sys.exit(0 if bad == 0 else 1)
