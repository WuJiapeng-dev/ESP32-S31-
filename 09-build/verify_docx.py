# -*- coding: utf-8 -*-
"""校验转换后的 Word 文档结构是否完整"""
import os
from docx import Document

D = r"C:\Users\yyn\Desktop\电路板过热保护器\docs\word"

total_bad_links = 0
print(f"{'文件':<28} {'段落':>6} {'表格':>5} {'未处理链接':>10}")
print("-" * 56)
for name in sorted(os.listdir(D)):
    if not name.endswith(".docx"):
        continue
    doc = Document(os.path.join(D, name))
    bad = sum(1 for p in doc.paragraphs if "](" in p.text)
    total_bad_links += bad
    print(f"{name:<28} {len(doc.paragraphs):>6} {len(doc.tables):>5} {bad:>10}")

print("-" * 56)
print(f"未处理 Markdown 链接总计: {total_bad_links}")

# 抽样检查关键文档内容
print("\n=== 抽样：一期交付总览.docx 前几行 ===")
doc = Document(os.path.join(D, "一期交付总览.docx"))
n = 0
for p in doc.paragraphs:
    if p.text.strip():
        print(f"[{p.style.name}] {p.text[:60]}")
        n += 1
        if n >= 8:
            break

print("\n=== 抽样：WIRING.docx 表格数 ===")
doc = Document(os.path.join(D, "WIRING.docx"))
print(f"表格数: {len(doc.tables)}")
for i, t in enumerate(doc.tables[:3]):
    hdr = " | ".join(c.text[:14] for c in t.rows[0].cells)
    print(f"  表{i+1} ({len(t.rows)}行): {hdr}")
