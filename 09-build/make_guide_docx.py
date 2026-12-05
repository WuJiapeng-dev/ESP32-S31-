# -*- coding: utf-8 -*-
"""生成《主程序路径与烧录指南》Word 文档到工程根目录"""
import os
from docx import Document
from docx.shared import Pt, Cm, RGBColor
from docx.enum.text import WD_ALIGN_PARAGRAPH
from docx.oxml import OxmlElement
from docx.oxml.ns import qn

ROOT = r"C:\Users\yyn\Desktop\电路板过热保护器"
OUT = os.path.join(ROOT, "主程序路径与烧录指南.docx")

CN = "Microsoft YaHei"
MONO = "Consolas"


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
    shd.set(qn("w:fill"), color)
    tcPr.append(shd)


def add_path_box(doc, text):
    """路径用等宽字体 + 灰底，方便复制"""
    p = doc.add_paragraph()
    p.paragraph_format.left_indent = Cm(0.4)
    p.paragraph_format.space_before = Pt(2)
    p.paragraph_format.space_after = Pt(6)
    pPr = p._p.get_or_add_pPr()
    shd = OxmlElement("w:shd")
    shd.set(qn("w:val"), "clear")
    shd.set(qn("w:fill"), "F0F4F8")
    pPr.append(shd)
    run = p.add_run(text)
    run.font.name = MONO
    run.font.size = Pt(9.5)
    run.font.color.rgb = RGBColor(0x0B, 0x4F, 0x8A)
    run.bold = True


def add_cmd_box(doc, lines):
    p = doc.add_paragraph()
    p.paragraph_format.left_indent = Cm(0.4)
    p.paragraph_format.space_before = Pt(2)
    p.paragraph_format.space_after = Pt(6)
    pPr = p._p.get_or_add_pPr()
    shd = OxmlElement("w:shd")
    shd.set(qn("w:val"), "clear")
    shd.set(qn("w:fill"), "F2F2F2")
    pPr.append(shd)
    run = p.add_run("\n".join(lines))
    run.font.name = MONO
    run.font.size = Pt(9)


def add_table(doc, rows, widths=None):
    t = doc.add_table(rows=0, cols=len(rows[0]))
    t.style = "Table Grid"
    for ri, row in enumerate(rows):
        cells = t.add_row().cells
        for ci, txt in enumerate(row):
            cells[ci].text = ""
            pp = cells[ci].paragraphs[0]
            r = pp.add_run(txt)
            cn_font(r)
            r.font.size = Pt(9.5)
            if ri == 0:
                r.bold = True
                shade_cell(cells[ci], "D9E7F5")
    doc.add_paragraph()
    return t


doc = Document()
for s in doc.sections:
    s.left_margin = Cm(1.8)
    s.right_margin = Cm(1.8)
    s.top_margin = Cm(1.8)
    s.bottom_margin = Cm(1.8)

st = doc.styles["Normal"]
st.font.name = CN
st.font.size = Pt(10.5)
st.element.rPr.rFonts.set(qn("w:eastAsia"), CN)

# ========== 标题 ==========
h = doc.add_heading(level=0)
r = h.add_run("主程序路径与烧录指南")
cn_font(r)
r.font.size = Pt(22)
r.font.color.rgb = RGBColor(0x0B, 0x4F, 0x8A)

p = doc.add_paragraph()
r = p.add_run("电路板过热保护器 · 一期    工程根：C:\\Users\\yyn\\Desktop\\电路板过热保护器\\")
cn_font(r)
r.font.size = Pt(9)
r.font.color.rgb = RGBColor(0x66, 0x66, 0x66)

doc.add_paragraph()

# ========== 一、两张表的路径速查 ==========
h1 = doc.add_heading("一、主程序路径速查", level=1)
r = h1.add_run("一、主程序路径速查")
cn_font(r)

p = doc.add_paragraph()
r = p.add_run("两个芯片的主程序各一处，直接复制下面路径到资源管理器地址栏即可打开所在文件夹：")
cn_font(r)

doc.add_heading("ESP32-S31 主程序", level=2)
add_path_box(doc, "C:\\Users\\yyn\\Desktop\\电路板过热保护器\\09-build\\smoke-02\\main\\main.cpp")
p = doc.add_paragraph()
r = p.add_run("说明：ESP32 目前没有统一的整机主程序，现有的是各模块的验证固件。")
cn_font(r)
r.font.color.rgb = RGBColor(0xC0, 0x00, 0x00)
r.font.size = Pt(9.5)

add_table(doc, [
    ["固件", "路径", "用途"],
    ["smoke-02", "09-build\\smoke-02\\main\\main.cpp", "热像测温（最完整，139行）"],
    ["longrun-02", "09-build\\longrun-02\\main\\main.cpp", "10分钟长跑测试"],
    ["smoke-08", "09-build\\smoke-08\\main\\main.cpp", "UART 链路冒烟"],
    ["selftest-01~09", "09-build\\selftest-0X\\main\\main.cpp", "各模块单元测试"],
])

doc.add_heading("STM32F103 主程序", level=2)
add_path_box(doc, "C:\\Users\\yyn\\Desktop\\电路板过热保护器\\02-slave-stm32f103\\User\\main.c")
p = doc.add_paragraph()
r = p.add_run("这是 F103 完整的整机主程序（288 行），包含：链路收发、显示刷新、电机控制、按键处理、软到站、断电保护。")
cn_font(r)
r.font.size = Pt(9.5)

doc.add_page_break()

# ========== 二、烧录方法 ==========
h1 = doc.add_heading("二、怎么烧录", level=1)
r = h1.add_run("二、怎么烧录")
cn_font(r)

# --- ESP32 ---
doc.add_heading("ESP32-S31 烧录", level=2)
p = doc.add_paragraph()
r = p.add_run("① 双击脚本（最简单）")
cn_font(r)
r.bold = True
p = doc.add_paragraph()
r = p.add_run("工程根\\烧录ESP32-热像.bat      ← 烧热像固件并抓45秒日志")
cn_font(r, MONO)
r.font.size = Pt(9.5)
r.font.color.rgb = RGBColor(0x0B, 0x4F, 0x8A)

p = doc.add_paragraph()
r = p.add_run("② 命令行方式（可指定任意固件）")
cn_font(r)
r.bold = True
add_cmd_box(doc, [
    "cd C:\\Users\\yyn\\Desktop\\电路板过热保护器",
    "09-build\\flash_and_log.ps1 -Target smoke-02 -Port COM8 -Seconds 45",
])

add_table(doc, [
    ["参数", "说明"],
    ["-Target", "固件名：smoke-02 / smoke-08 / selftest-01~09 / longrun-02"],
    ["-Port", "串口，当前是 COM8（设备管理器确认）"],
    ["-Seconds", "抓日志秒数"],
])

# --- F103 ---
doc.add_heading("STM32F103 烧录", level=2)
p = doc.add_paragraph()
r = p.add_run("① 用 Keil（改代码时）")
cn_font(r)
r.bold = True
add_cmd_box(doc, [
    "1. 双击打开:  02-slave-stm32f103\\thermal_guard_f103.uvprojx",
    "2. 按 F7      编译",
    "3. 按 F8      烧录到芯片",
])

p = doc.add_paragraph()
r = p.add_run("② 只烧 hex，不改代码（最快）")
cn_font(r)
r.bold = True
p = doc.add_paragraph()
r = p.add_run("用 STM32 ST-LINK Utility 或 STM32CubeProgrammer 打开这个文件：")
cn_font(r)
add_path_box(doc, "02-slave-stm32f103\\Objects\\thermal_guard_f103.hex")

p = doc.add_paragraph()
r = p.add_run("③ 命令行烧录")
cn_font(r)
r.bold = True
add_cmd_box(doc, [
    'STM32_Programmer_CLI.exe -c port=SWD -w "Objects\\thermal_guard_f103.hex" -v -rst',
])

doc.add_heading("F103 必须先接线（SWD 4 根）", level=2)
add_table(doc, [
    ["ST-Link", "F103 引脚", "说明"],
    ["SWDIO", "PA13", "数据线"],
    ["SWCLK", "PA14", "时钟线"],
    ["GND", "GND", "必须共地"],
    ["3.3V", "3.3V", "给板子供电"],
])

doc.add_page_break()

# ========== 三、当前状态 ==========
h1 = doc.add_heading("三、当前硬件状态", level=1)
r = h1.add_run("三、当前硬件状态")
cn_font(r)

add_table(doc, [
    ["硬件", "状态", "说明"],
    ["ESP32-S31 主板", "已在位", "串口 COM8，可直接烧录"],
    ["MAG160 热像", "已在位", "实测 15.10 fps 稳定出图"],
    ["STM32F103 板", "不在位", "hex 已生成，接板后即可烧"],
    ["屏幕 / 电机 / 按键", "不在位", "F103 外设，接上后才能验证"],
    ["麦克风", "未到货", "语音识别暂用 sim 注入替代"],
])

p = doc.add_paragraph()
r = p.add_run("F103 编译结果（已验证）：")
cn_font(r)
r.bold = True
add_cmd_box(doc, [
    "Program Size: Code=12492 RO-data=748 RW-data=120 ZI-data=14800",
    '"Objects\\thermal_guard_f103.axf" - 0 Error(s), 3 Warning(s)',
    "",
    "Flash: 13 KB / 128 KB  (10.2%)",
    "RAM  : 14.6 KB / 20 KB  (72.9%)",
])

# ========== 四、常用 .bat ==========
h1 = doc.add_heading("四、常用双击脚本（.bat）", level=1)
r = h1.add_run("四、常用双击脚本（.bat）")
cn_font(r)

p = doc.add_paragraph()
r = p.add_run("全部放在工程根目录，双击即用：")
cn_font(r)

add_table(doc, [
    ["脚本", "作用"],
    ["监视ESP32串口.bat", "实时查看 S31 串口日志"],
    ["烧录ESP32-热像.bat", "烧热像固件 + 抓 45 秒日志"],
    ["跑主机单测.bat", "电脑上跑 667 项断言（不碰板子）"],
    ["编译F103.bat", "用 Keil 命令行编译 F103 并生成 hex"],
    ["生成Word文档.bat", "把 .md 重新转成 Word"],
])

p = doc.add_paragraph()
r = p.add_run("工程根：C:\\Users\\yyn\\Desktop\\电路板过热保护器\\")
cn_font(r, MONO)
r.font.size = Pt(9)
r.font.color.rgb = RGBColor(0x66, 0x66, 0x66)

doc.save(OUT)
print(f"[ok] 已生成: {OUT}")
print(f"     大小: {os.path.getsize(OUT)} 字节")
