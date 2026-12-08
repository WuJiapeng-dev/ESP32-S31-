# -*- coding: utf-8 -*-
"""
把 Markdown 转成排版优化的 Word（通用版，适配技术文档）。

相比 09-build/md2docx.py 的改进：
  1. 标题里的反引号也去掉（原版只在正文处理，标题会漏）
  2. 正文里的 `代码` 转真等宽字体（原版会保留反引号）
  3. **粗体** 转真粗体
  4. 表格表头深色底纹 + 白字，偶数行斑马纹
  5. 警告词（❌ / 不能 / 禁止 / 禁 / 必须 / 风险）标红加粗
  6. 代码块灰底等宽
  7. 复选框 - [ ] 转 ☐

用法：
  python tools/md2docx_general.py <输入.md> [输出.docx]
  python tools/md2docx_general.py docs/接完线怎么用.md
"""
import os
import re
import sys

from docx import Document
from docx.enum.table import WD_TABLE_ALIGNMENT
from docx.oxml import OxmlElement
from docx.oxml.ns import qn
from docx.shared import Pt, Cm, RGBColor

ROOT = r"C:\Users\yyn\Desktop\电路板过热保护器"
CN = "Microsoft YaHei"
MONO = "Consolas"

WARN_WORDS = ["❌", "不能", "禁止", "禁接", "禁 5V", "必须", "风险", "损坏", "❌"]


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


def shade(cell, color):
    tcPr = cell._tc.get_or_add_tcPr()
    shd = OxmlElement("w:shd")
    shd.set(qn("w:val"), "clear")
    shd.set(qn("w:color"), "auto")
    shd.set(qn("w:fill"), color)
    tcPr.append(shd)


def strip_md(text):
    text = re.sub(r"`([^`]+)`", r"\1", text)
    text = re.sub(r"\*\*([^*]+)\*\*", r"\1", text)
    text = re.sub(r"\[([^\]]+)\]\([^)]*\)", r"\1", text)
    return text


def add_inline(par, text, size=10.0, bold_all=False):
    """行内渲染。支持 **粗体** 内嵌 `代码` 的嵌套写法。"""
    text = re.sub(r"\[([^\]]+)\]\([^)]*\)", r"\1", text)

    # 先处理「粗体内嵌代码」：**文本 `code` 文本**
    def repl_bold_code(m):
        inner = m.group(1)
        # 粗体 + 代码混排：整段为粗体，其中代码片段额外用等宽
        segs = re.split(r"(`[^`]+`)", inner)
        for seg in segs:
            if not seg:
                continue
            if seg.startswith("`") and seg.endswith("`") and len(seg) > 2:
                run = par.add_run(seg[1:-1])
                cn_font(run)
                run.font.name = MONO
                run.font.size = Pt(size - 0.5)
                run.bold = True
                run.font.color.rgb = RGBColor(0x1F, 0x4E, 0x79)
            else:
                run = par.add_run(seg)
                cn_font(run)
                run.font.size = Pt(size)
                run.bold = True
                if any(w in seg for w in WARN_WORDS):
                    run.font.color.rgb = RGBColor(0xC0, 0x00, 0x00)

    # 处理 **...`code`...** —— 粗体里含反引号
    text = re.sub(r"\*\*((?:[^*]|`[^`]*`)+?)\*\*", repl_bold_code, text)

    # 剩余普通片段
    parts = re.split(r"(`[^`]+`)", text)
    for part in parts:
        if not part:
            continue
        if part.startswith("`") and part.endswith("`") and len(part) > 2:
            run = par.add_run(part[1:-1])
            run.font.name = MONO
            run.font.size = Pt(size - 0.5)
            run.font.color.rgb = RGBColor(0x1F, 0x4E, 0x79)
        else:
            run = par.add_run(part)
            cn_font(run)
            run.font.size = Pt(size)
            if bold_all:
                run.bold = True
            if any(w in part for w in WARN_WORDS):
                run.font.color.rgb = RGBColor(0xC0, 0x00, 0x00)


def add_table(doc, rows, avail_cm):
    if not rows:
        return
    ncol = max(len(r) for r in rows)
    t = doc.add_table(rows=0, cols=ncol)
    t.style = "Table Grid"
    t.alignment = WD_TABLE_ALIGNMENT.CENTER
    t.autofit = True

    lens = [0] * ncol
    for row in rows:
        for ci in range(min(ncol, len(row))):
            lens[ci] = max(lens[ci], len(strip_md(row[ci])))
    total = sum(lens) or 1
    widths = [max(1.5, avail_cm * (l / total)) for l in lens]
    scale = avail_cm / sum(widths)
    widths = [w * scale for w in widths]

    for ri, row in enumerate(rows):
        cells = t.add_row().cells
        for ci in range(ncol):
            txt = row[ci] if ci < len(row) else ""
            c = cells[ci]
            c.width = Cm(widths[ci])
            c.text = ""
            p = c.paragraphs[0]
            p.paragraph_format.space_before = Pt(1)
            p.paragraph_format.space_after = Pt(1)
            add_inline(p, txt, size=9.0, bold_all=(ri == 0))
            if ri == 0:
                shade(c, "1F4E79")
                for run in p.runs:
                    run.font.color.rgb = RGBColor(0xFF, 0xFF, 0xFF)
                    run.bold = True
            elif ri % 2 == 0:
                shade(c, "F2F6FA")
    doc.add_paragraph()


def add_hr(doc):
    p = doc.add_paragraph()
    pPr = p._p.get_or_add_pPr()
    pbdr = OxmlElement("w:pBdr")
    b = OxmlElement("w:bottom")
    b.set(qn("w:val"), "single")
    b.set(qn("w:sz"), "6")
    b.set(qn("w:color"), "BFBFBF")
    pbdr.append(b)
    pPr.append(pbdr)


def convert(src, out):
    raw = open(src, encoding="utf-8").read()
    doc = Document()

    # ---------------------------------------------------------------
    # 版式：默认 A4 纵向；若文档里有「宽表」（列数 >= 6），自动改 A4 横向
    #
    # 【为什么】接线表这类文档有 6~8 列的表格，纵向 A4 可用宽只有 18 cm，
    #   列会挤成一团。任务要求「A4 横向、表格零溢出」，故按内容自适应：
    #   任意一张表 >= kWideTableCols 列 → 整篇用横向（29.7×21.0 cm，可用 26.7 cm），
    #   保证每一张表都能完整铺开，不会因为个别表变宽就把别的表压扁。
    # ---------------------------------------------------------------
    kLandscape = any(
        len([c for c in ln.strip().strip("|").split("|")]) >= 6
        for ln in raw.split("\n")
        if ln.strip().startswith("|") and ln.strip().endswith("|")
        and not re.fullmatch(r"[\s|:\-]+", ln.strip())
    )
    if kLandscape:
        from docx.enum.section import WD_ORIENT
        for s in doc.sections:
            s.orientation = WD_ORIENT.LANDSCAPE
            s.page_width = Cm(29.7)
            s.page_height = Cm(21.0)

    for s in doc.sections:
        s.left_margin = Cm(1.5)
        s.right_margin = Cm(1.5)
        s.top_margin = Cm(1.5)
        s.bottom_margin = Cm(1.5)
    avail = doc.sections[0].page_width.cm - 3.0

    st = doc.styles["Normal"]
    st.font.name = CN
    st.font.size = Pt(10)
    st.element.rPr.rFonts.set(qn("w:eastAsia"), CN)

    lines = raw.split("\n")
    i = 0
    trows = []
    in_code = False
    code_lang = ""

    while i < len(lines):
        line = lines[i]

        # 代码块
        # 同时兼容引用块内的围栏写法 "> ```"，否则这些围栏会被当成普通文本，
        # 生成一个只含反引号的空段落（实测 docx 里出现 2 处残留 "`"）。
        if re.match(r"^>?\s*```", line.strip()):
            if not in_code:
                in_code = True
                code_lang = line.strip().lstrip(">").strip()[3:]
            else:
                in_code = False
            i += 1
            continue
        if in_code:
            p = doc.add_paragraph()
            p.paragraph_format.left_indent = Cm(0.4)
            p.paragraph_format.space_before = Pt(0)
            p.paragraph_format.space_after = Pt(0)
            r = p.add_run(line if line else " ")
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
            trows.append(cells)
            i += 1
            continue
        elif trows:
            add_table(doc, trows, avail)
            trows = []

        s = line.strip()
        if not s:
            i += 1
            continue

        if re.fullmatch(r"-{3,}|\*{3,}", s):
            add_hr(doc)
            i += 1
            continue

        # 标题（去反引号）
        m = re.match(r"^(#{1,6})\s+(.*)$", s)
        if m:
            lvl = min(len(m.group(1)), 4)
            h = doc.add_heading(level=lvl)
            h.paragraph_format.space_before = Pt(10 if lvl <= 2 else 6)
            h.paragraph_format.space_after = Pt(3)
            run = h.add_run(strip_md(m.group(2)))
            cn_font(run)
            if lvl == 1:
                run.font.size = Pt(19)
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
        if s.startswith(">"):
            p = doc.add_paragraph()
            p.paragraph_format.left_indent = Cm(0.5)
            add_inline(p, s.lstrip("> ").strip(), size=9.5)
            for run in p.runs:
                run.font.color.rgb = RGBColor(0x55, 0x55, 0x55)
            i += 1
            continue

        # 复选框
        m = re.match(r"^-\s+\[([ xX])\]\s+(.*)$", s)
        if m:
            mark = "☑" if m.group(1).lower() == "x" else "☐"
            p = doc.add_paragraph()
            p.paragraph_format.left_indent = Cm(0.4)
            p.paragraph_format.space_after = Pt(1)
            add_inline(p, "%s  %s" % (mark, m.group(2)), size=9.5)
            i += 1
            continue

        # 列表
        m = re.match(r"^[-*+]\s+(.*)$", s)
        if m:
            p = doc.add_paragraph(style="List Bullet")
            p.paragraph_format.space_after = Pt(1)
            add_inline(p, m.group(1), size=9.5)
            i += 1
            continue

        m = re.match(r"^(\d+)[.)]\s+(.*)$", s)
        if m:
            p = doc.add_paragraph(style="List Number")
            p.paragraph_format.space_after = Pt(1)
            add_inline(p, m.group(2), size=9.5)
            i += 1
            continue

        # 普通段落
        p = doc.add_paragraph()
        p.paragraph_format.space_after = Pt(3)
        add_inline(p, s, size=9.5)
        i += 1

    if trows:
        add_table(doc, trows, avail)

    os.makedirs(os.path.dirname(out), exist_ok=True)
    doc.save(out)
    print("[ok] %s (%d 字节)" % (out, os.path.getsize(out)))


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 1
    src = sys.argv[1]
    if not os.path.isabs(src):
        src = os.path.join(ROOT, src)
    if len(sys.argv) >= 3:
        out = sys.argv[2]
        if not os.path.isabs(out):
            out = os.path.join(ROOT, out)
    else:
        base = os.path.splitext(os.path.basename(src))[0]
        out = os.path.join(ROOT, "docs", "word", base + ".docx")
    convert(src, out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
