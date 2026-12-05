#!/usr/bin/env python
# -*- coding: utf-8 -*-
"""
md2docx.py — 把工程里的 Markdown 文档批量转成 Word(.docx)，方便阅读

支持：标题(#~####)、表格(|a|b|)、代码块(```)、有序/无序列表、引用(>)、
      行内粗体(**x**)、行内代码(`x`)、水平线。

用法：
  python md2docx.py             # 转换 docs/*.md + 根目录 *.md
  python md2docx.py --all       # 连各模块 README 一起转
  python md2docx.py 某个文件.md  # 只转指定文件
"""
import os
import re
import sys

from docx import Document
from docx.enum.table import WD_TABLE_ALIGNMENT
from docx.enum.text import WD_ALIGN_PARAGRAPH
from docx.oxml import OxmlElement
from docx.oxml.ns import qn
from docx.shared import Pt, RGBColor, Cm

ROOT = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(ROOT)  # 上跳一层到工程根

CN_FONT = "Microsoft YaHei"
MONO_FONT = "Consolas"


def set_cn_font(run, font=CN_FONT):
    run.font.name = font
    r = run._element
    rPr = r.get_or_add_rPr()
    rFonts = rPr.find(qn("w:rFonts"))
    if rFonts is None:
        rFonts = OxmlElement("w:rFonts")
        rPr.append(rFonts)
    rFonts.set(qn("w:eastAsia"), font)
    rFonts.set(qn("w:ascii"), font)
    rFonts.set(qn("w:hAnsi"), font)


def shade(cell, hex_color):
    tcPr = cell._tc.get_or_add_tcPr()
    shd = OxmlElement("w:shd")
    shd.set(qn("w:val"), "clear")
    shd.set(qn("w:color"), "auto")
    shd.set(qn("w:fill"), hex_color)
    tcPr.append(shd)


def add_inline(par, text, base_size=10.5):
    """处理行内 **粗体** / `代码` / [文本](链接)"""
    # 先把 Markdown 链接 [文本](url) 压平为 文本，避免原样显示方括号
    text = re.sub(r"\[([^\]]+)\]\([^)]*\)", r"\1", text)
    parts = re.split(r"(\*\*.+?\*\*|`[^`]+`)", text)
    for part in parts:
        if not part:
            continue
        if part.startswith("**") and part.endswith("**") and len(part) > 4:
            run = par.add_run(part[2:-2])
            run.bold = True
            set_cn_font(run)
            run.font.size = Pt(base_size)
        elif part.startswith("`") and part.endswith("`") and len(part) > 2:
            run = par.add_run(part[1:-1])
            run.font.name = MONO_FONT
            run.font.size = Pt(base_size - 0.5)
            run.font.color.rgb = RGBColor(0xC7, 0x25, 0x4E)
        else:
            run = par.add_run(part)
            set_cn_font(run)
            run.font.size = Pt(base_size)


def flush_table(doc, rows):
    """rows: list[list[str]]，第一行为表头"""
    if not rows:
        return
    ncol = max(len(r) for r in rows)
    table = doc.add_table(rows=0, cols=ncol)
    table.style = "Table Grid"
    table.alignment = WD_TABLE_ALIGNMENT.CENTER
    for ri, row in enumerate(rows):
        cells = table.add_row().cells
        for ci in range(ncol):
            txt = row[ci] if ci < len(row) else ""
            cell = cells[ci]
            cell.text = ""
            p = cell.paragraphs[0]
            add_inline(p, txt, base_size=9.5)
            if ri == 0:
                shade(cell, "D9E7F5")
                for run in p.runs:
                    run.bold = True
    doc.add_paragraph()


def flush_code(doc, lines, lang=""):
    if not lines:
        return
    par = doc.add_paragraph()
    par.paragraph_format.left_indent = Cm(0.5)
    par.paragraph_format.space_before = Pt(4)
    par.paragraph_format.space_after = Pt(4)
    # 底纹
    pPr = par._p.get_or_add_pPr()
    shd = OxmlElement("w:shd")
    shd.set(qn("w:val"), "clear")
    shd.set(qn("w:fill"), "F2F2F2")
    pPr.append(shd)
    run = par.add_run("\n".join(lines))
    run.font.name = MONO_FONT
    run.font.size = Pt(9)
    run.font.color.rgb = RGBColor(0x1A, 0x1A, 0x1A)


def convert(md_path, docx_path):
    with open(md_path, "r", encoding="utf-8") as f:
        raw = f.read()

    doc = Document()
    # 页边距
    for s in doc.sections:
        s.left_margin = Cm(2.0)
        s.right_margin = Cm(2.0)
        s.top_margin = Cm(2.0)
        s.bottom_margin = Cm(2.0)

    # 正文默认字体
    style = doc.styles["Normal"]
    style.font.name = CN_FONT
    style.font.size = Pt(10.5)
    style.element.rPr.rFonts.set(qn("w:eastAsia"), CN_FONT)

    lines = raw.split("\n")
    i = 0
    table_rows = []
    code_lines = []
    in_code = False
    code_lang = ""

    while i < len(lines):
        line = lines[i].rstrip("\n")

        # 代码块
        if line.strip().startswith("```"):
            if not in_code:
                in_code = True
                code_lang = line.strip()[3:]
                code_lines = []
            else:
                flush_code(doc, code_lines, code_lang)
                in_code = False
                code_lang = ""
            i += 1
            continue
        if in_code:
            code_lines.append(line)
            i += 1
            continue

        # 表格行
        if line.strip().startswith("|") and line.strip().endswith("|"):
            cells = [c.strip() for c in line.strip().strip("|").split("|")]
            # 跳过 |---|---| 分隔行
            if all(re.fullmatch(r":?-{2,}:?", c) for c in cells if c):
                i += 1
                continue
            table_rows.append(cells)
            i += 1
            continue
        else:
            if table_rows:
                flush_table(doc, table_rows)
                table_rows = []

        stripped = line.strip()

        # 水平线
        if re.fullmatch(r"-{3,}|\*{3,}|_{3,}", stripped):
            p = doc.add_paragraph()
            pPr = p._p.get_or_add_pPr()
            pbdr = OxmlElement("w:pBdr")
            bottom = OxmlElement("w:bottom")
            bottom.set(qn("w:val"), "single")
            bottom.set(qn("w:sz"), "6")
            bottom.set(qn("w:color"), "BBBBBB")
            pbdr.append(bottom)
            pPr.append(pbdr)
            i += 1
            continue

        if not stripped:
            i += 1
            continue

        # 标题
        m = re.match(r"^(#{1,6})\s+(.*)$", stripped)
        if m:
            level = len(m.group(1))
            text = m.group(2).strip()
            h = doc.add_heading(level=min(level, 4))
            run = h.add_run(text)
            set_cn_font(run)
            if level <= 2:
                run.font.size = Pt(18 if level == 1 else 15)
            i += 1
            continue

        # 引用
        if stripped.startswith(">"):
            text = stripped.lstrip("> ").strip()
            p = doc.add_paragraph()
            p.paragraph_format.left_indent = Cm(0.6)
            add_inline(p, text)
            for run in p.runs:
                run.font.color.rgb = RGBColor(0x55, 0x55, 0x55)
            i += 1
            continue

        # 无序列表
        m = re.match(r"^[-*+]\s+(.*)$", stripped)
        if m:
            p = doc.add_paragraph(style="List Bullet")
            add_inline(p, m.group(1))
            i += 1
            continue

        # 有序列表
        m = re.match(r"^(\d+)[.)]\s+(.*)$", stripped)
        if m:
            p = doc.add_paragraph(style="List Number")
            add_inline(p, m.group(2))
            i += 1
            continue

        # 复选框列表
        m = re.match(r"^-\s+\[([ xX])\]\s+(.*)$", stripped)
        if m:
            mark = "☑" if m.group(1).lower() == "x" else "☐"
            p = doc.add_paragraph()
            add_inline(p, f"{mark} {m.group(2)}")
            i += 1
            continue

        # 普通段落
        p = doc.add_paragraph()
        add_inline(p, stripped)
        i += 1

    if table_rows:
        flush_table(doc, table_rows)

    # 页脚页码
    doc.save(docx_path)
    return docx_path


def main():
    args = sys.argv[1:]
    do_all = "--all" in args
    files = [a for a in args if not a.startswith("--")]

    if files:
        targets = []
        for f in files:
            p = f if os.path.isabs(f) else os.path.join(ROOT, f)
            targets.append(p)
    else:
        targets = []
        # 根目录
        for name in ["README.md", "WIRING.md", "项目总起大纲.md"]:
            p = os.path.join(ROOT, name)
            if os.path.exists(p):
                targets.append(p)
        # docs/
        docs = os.path.join(ROOT, "docs")
        if os.path.isdir(docs):
            for name in sorted(os.listdir(docs)):
                if name.endswith(".md"):
                    targets.append(os.path.join(docs, name))
        if do_all:
            for dirpath, dirnames, filenames in os.walk(ROOT):
                if ".git" in dirpath:
                    continue
                for name in filenames:
                    if name.endswith(".md") and name.startswith("README_"):
                        targets.append(os.path.join(dirpath, name))

    out_dir = os.path.join(ROOT, "docs", "word")
    os.makedirs(out_dir, exist_ok=True)

    done = []
    for md in targets:
        if not os.path.exists(md):
            print(f"[skip] 不存在: {md}")
            continue
        base = os.path.splitext(os.path.basename(md))[0]
        out_name = base + ".docx"
        out = os.path.join(out_dir, out_name)
        # 同名冲突才改名（例如两个模块都有 README.md）；索引文件本身在 word 目录里，不算冲突
        n = 1
        while os.path.exists(out):
            src_is_self = os.path.abspath(os.path.dirname(md)) == os.path.abspath(out_dir)
            if src_is_self:
                break
            out = os.path.join(out_dir, f"{base}_{n}.docx")
            n += 1
        try:
            convert(md, out)
            size = os.path.getsize(out)
            print(f"[ok] {os.path.relpath(md, ROOT)} -> docs/word/{os.path.basename(out)} ({size} B)")
            done.append(out)
        except Exception as e:
            print(f"[FAIL] {md}: {e}")

    print(f"\n共转换 {len(done)} 个文件，输出目录: {out_dir}")


if __name__ == "__main__":
    main()
