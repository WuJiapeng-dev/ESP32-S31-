# -*- coding: utf-8 -*-
"""
把《接线表-最终版.md》转成排版优化的 Word 文档。

相比通用 md2docx.py，本脚本针对接线表做了优化：
  1. 标题里的反引号也去掉（通用版只在正文里处理）
  2. A4 横向（6 列表格需要），页边距收窄
  3. 表格自适应页宽，表头深色底纹、加粗
  4. 关键警告（⚠️ / 禁 / 必须）标红加粗
  5. 章节间加分隔线，清单项用 ☐/☑ 符号

用法：python tools/md2docx_wiring.py
"""
import os
import re

from docx import Document
from docx.enum.section import WD_ORIENT
from docx.enum.table import WD_TABLE_ALIGNMENT
from docx.oxml import OxmlElement
from docx.oxml.ns import qn
from docx.shared import Pt, Cm, RGBColor

ROOT = r"C:\Users\yyn\Desktop\电路板过热保护器"
SRC = os.path.join(ROOT, "接线表-最终版.md")
OUT = os.path.join(ROOT, "docs", "word", "接线表-最终版.docx")

CN = "Microsoft YaHei"
MONO = "Consolas"

# 需要标红的强调词
WARN_WORDS = ["禁接 5V", "禁 5V", "禁止", "必须", "⚠️", "⚠", "不接", "重大"]


def cn_font(run, font=CN):
    run.font.name = font
    rPr = run._element.get_or_add_rPr()
    rFonts = rPr.find(qn("w:rFonts"))
    if rFonts is None:
        rFonts = OxmlElement("w:rFonts")
        rPr.append(rFonts)
    rFonts.set(qn("w:eastAsia"), font)
    rFonts.set(qn("w:ascii"), font)
    rFonts.set(qn("w:hAnsi"), font)


def shade_cell(cell, color):
    tcPr = cell._tc.get_or_add_tcPr()
    shd = OxmlElement("w:shd")
    shd.set(qn("w:val"), "clear")
    shd.set(qn("w:color"), "auto")
    shd.set(qn("w:fill"), color)
    tcPr.append(shd)


def strip_md(text):
    """去掉 Markdown 行内标记"""
    text = re.sub(r"`([^`]+)`", r"\1", text)            # 反引号
    text = re.sub(r"\*\*([^*]+)\*\*", r"\1", text)      # 粗体
    text = re.sub(r"\[([^\]]+)\]\([^)]*\)", r"\1", text)  # 链接
    return text


def add_inline(par, text, size=9.5, force_bold=False):
    """行内渲染：**粗体** 转真粗体，`代码` 转等宽，警告词标红"""
    text = re.sub(r"\[([^\]]+)\]\([^)]*\)", r"\1", text)
    parts = re.split(r"(\*\*.+?\*\*|`[^`]+`)", text)
    for part in parts:
        if not part:
            continue
        if part.startswith("**") and part.endswith("**") and len(part) > 4:
            inner = part[2:-2]
            run = par.add_run(inner)
            run.bold = True
            cn_font(run)
            run.font.size = Pt(size)
            # 警告词标红
            if any(w in inner for w in WARN_WORDS):
                run.font.color.rgb = RGBColor(0xC0, 0x00, 0x00)
        elif part.startswith("`") and part.endswith("`") and len(part) > 2:
            run = par.add_run(part[1:-1])
            run.font.name = MONO
            run.font.size = Pt(size - 0.5)
            run.font.color.rgb = RGBColor(0x1F, 0x4E, 0x79)
        else:
            run = par.add_run(part)
            cn_font(run)
            run.font.size = Pt(size)
            if force_bold:
                run.bold = True


def add_table(doc, rows, avail_width_cm):
    if not rows:
        return
    ncol = max(len(r) for r in rows)
    table = doc.add_table(rows=0, cols=ncol)
    table.style = "Table Grid"
    table.alignment = WD_TABLE_ALIGNMENT.CENTER
    table.autofit = True

    # 按内容长度分配列宽（粗估）
    content_len = [0] * ncol
    for row in rows:
        for ci in range(min(ncol, len(row))):
            content_len[ci] = max(content_len[ci], len(strip_md(row[ci])))
    total = sum(content_len) or 1
    widths = [max(1.6, avail_width_cm * (l / total)) for l in content_len]
    # 归一化到可用宽度
    scale = avail_width_cm / sum(widths)
    widths = [w * scale for w in widths]

    for ri, row in enumerate(rows):
        cells = table.add_row().cells
        for ci in range(ncol):
            txt = row[ci] if ci < len(row) else ""
            cell = cells[ci]
            cell.width = Cm(widths[ci])
            cell.text = ""
            p = cell.paragraphs[0]
            p.paragraph_format.space_before = Pt(1)
            p.paragraph_format.space_after = Pt(1)
            add_inline(p, txt, size=9.0, force_bold=(ri == 0))
            if ri == 0:
                shade_cell(cell, "1F4E79")
                for run in p.runs:
                    run.font.color.rgb = RGBColor(0xFF, 0xFF, 0xFF)
                    run.bold = True
            elif ri % 2 == 0:
                shade_cell(cell, "F2F6FA")
    doc.add_paragraph()


def add_hr(doc):
    p = doc.add_paragraph()
    pPr = p._p.get_or_add_pPr()
    pbdr = OxmlElement("w:pBdr")
    bottom = OxmlElement("w:bottom")
    bottom.set(qn("w:val"), "single")
    bottom.set(qn("w:sz"), "6")
    bottom.set(qn("w:color"), "BFBFBF")
    pbdr.append(bottom)
    pPr.append(pbdr)


def main():
    with open(SRC, encoding="utf-8") as f:
        raw = f.read()

    doc = Document()

    # A4 横向（6 列表格需要更宽）
    for s in doc.sections:
        s.orientation = WD_ORIENT.LANDSCAPE
        s.page_width = Cm(29.7)
        s.page_height = Cm(21.0)
        s.left_margin = Cm(1.5)
        s.right_margin = Cm(1.5)
        s.top_margin = Cm(1.5)
        s.bottom_margin = Cm(1.5)
    avail_width = 29.7 - 3.0   # 26.7 cm

    st = doc.styles["Normal"]
    st.font.name = CN
    st.font.size = Pt(10)
    st.element.rPr.rFonts.set(qn("w:eastAsia"), CN)

    lines = raw.split("\n")
    i = 0
    table_rows = []
    in_code = False

    while i < len(lines):
        line = lines[i].rstrip("\n")

        # 代码块
        if line.strip().startswith("```"):
            in_code = not in_code
            i += 1
            continue
        if in_code:
            p = doc.add_paragraph()
            p.paragraph_format.left_indent = Cm(0.5)
            r = p.add_run(line)
            r.font.name = MONO
            r.font.size = Pt(8.5)
            shd = OxmlElement("w:shd")
            shd.set(qn("w:val"), "clear")
            shd.set(qn("w:fill"), "F5F5F5")
            p._p.get_or_add_pPr().append(shd)
            i += 1
            continue

        # 表格
        if line.strip().startswith("|") and line.strip().endswith("|"):
            cells = [c.strip() for c in line.strip().strip("|").split("|")]
            if all(re.fullmatch(r":?-{2,}:?", c) for c in cells if c):
                i += 1
                continue
            table_rows.append(cells)
            i += 1
            continue
        else:
            if table_rows:
                add_table(doc, table_rows, avail_width)
                table_rows = []

        stripped = line.strip()
        if not stripped:
            i += 1
            continue

        # 水平线
        if re.fullmatch(r"-{3,}|\*{3,}", stripped):
            add_hr(doc)
            i += 1
            continue

        # 标题（反引号也去掉）
        m = re.match(r"^(#{1,6})\s+(.*)$", stripped)
        if m:
            lvl = min(len(m.group(1)), 4)
            text = strip_md(m.group(2))
            h = doc.add_heading(level=lvl)
            h.paragraph_format.space_before = Pt(8 if lvl <= 2 else 5)
            h.paragraph_format.space_after = Pt(3)
            run = h.add_run(text)
            cn_font(run)
            if lvl == 1:
                run.font.size = Pt(20)
                run.font.color.rgb = RGBColor(0x1F, 0x4E, 0x79)
            elif lvl == 2:
                run.font.size = Pt(14)
                run.font.color.rgb = RGBColor(0x1F, 0x4E, 0x79)
            else:
                run.font.size = Pt(11.5)
                run.font.color.rgb = RGBColor(0x2E, 0x74, 0xB5)
            i += 1
            continue

        # 引用
        if stripped.startswith(">"):
            text = stripped.lstrip("> ").strip()
            p = doc.add_paragraph()
            p.paragraph_format.left_indent = Cm(0.5)
            add_inline(p, text, size=9.5)
            for run in p.runs:
                run.font.color.rgb = RGBColor(0x55, 0x55, 0x55)
            i += 1
            continue

        # 复选框
        m = re.match(r"^-\s+\[([ xX])\]\s+(.*)$", stripped)
        if m:
            mark = "☑" if m.group(1).lower() == "x" else "☐"
            p = doc.add_paragraph()
            p.paragraph_format.left_indent = Cm(0.4)
            p.paragraph_format.space_after = Pt(1)
            add_inline(p, "%s  %s" % (mark, m.group(2)), size=9.5)
            i += 1
            continue

        # 列表
        m = re.match(r"^[-*+]\s+(.*)$", stripped)
        if m:
            p = doc.add_paragraph(style="List Bullet")
            p.paragraph_format.space_after = Pt(1)
            add_inline(p, m.group(1), size=9.5)
            i += 1
            continue

        m = re.match(r"^(\d+)[.)]\s+(.*)$", stripped)
        if m:
            p = doc.add_paragraph(style="List Number")
            p.paragraph_format.space_after = Pt(1)
            add_inline(p, m.group(2), size=9.5)
            i += 1
            continue

        # 普通段落
        p = doc.add_paragraph()
        add_inline(p, stripped, size=9.5)
        i += 1

    if table_rows:
        add_table(doc, table_rows, avail_width)

    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    doc.save(OUT)
    print("[ok] %s (%d 字节)" % (OUT, os.path.getsize(OUT)))


if __name__ == "__main__":
    main()
