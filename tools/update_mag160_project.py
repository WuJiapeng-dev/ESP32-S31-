# -*- coding: utf-8 -*-
"""修正 MAG160 Project.uvprojx：IncludePath / Define / 编译器版本 / 分散加载 / 源文件组"""
import os
import re

UV = r"C:\Users\yyn\Desktop\MAG160\Project.uvprojx"
src = open(UV, encoding="utf-8").read()

# ---------- 定位 Cads 段 ----------
m = re.search(r"<Cads>.*?</Cads>", src, re.S)
assert m, "no Cads section"
cads = m.group(0)
print("[cads] found, len =", len(cads))

# ---------- 1. IncludePath（只改 Cads 内） ----------
inc = ("." "\\Start;." "\\User;." "\\User\\link;." "\\User\\display;." "\\User\\motion;"
       "." "\\User\\key;." "\\User\\protect;." "\\Library;." "\\Hardware;"
       "C:\\Users\\yyn\\Desktop\\电路板过热保护器\\00-shared\\include")
new_cads = re.sub(r"<IncludePath>[^<]*</IncludePath>",
                  lambda _: "<IncludePath>" + inc + "</IncludePath>",
                  cads, count=1)
print("[include]", inc)

# ---------- 2. Define ----------
new_cads = re.sub(r"<Define>[^<]*</Define>",
                  lambda _: "<Define>USE_STDPERIPH_DRIVER,STM32F10X_MD,HSE_VALUE=8000000</Define>",
                  new_cads, count=1)
print("[define] USE_STDPERIPH_DRIVER,STM32F10X_MD,HSE_VALUE=8000000")

src = src[:m.start()] + new_cads + src[m.end():]

# ---------- 3. 编译器版本 ----------
old_cc = "5060960::V5.06 update 7 (build 960)::.\\ARMCC\\ARMCC"
new_cc = "5060528::V5.06 update 5 (build 528)::ARMCC"
if old_cc in src:
    src = src.replace(old_cc, new_cc)
    print("[compiler] V5.06 update 5 (build 528)")

# ---------- 4. 分散加载 ----------
sct = "C:\\Users\\yyn\\Desktop\\电路板过热保护器\\02-slave-stm32f103\\thermal_guard_f103.sct"
src, n = re.subn(r"<ScatterFile>[^<]*</ScatterFile>",
                 lambda _: "<ScatterFile>" + sct + "</ScatterFile>", src, count=1)
print("[scatter]", "ok" if n else "NOT FOUND")

# ---------- 5. 源文件组 ----------
groups = re.findall(r"<Group>\s*<GroupName>([^<]*)</GroupName>", src)
print("[groups-before]", groups)

if "User" in groups:
    src = re.sub(r"\s*<Group>\s*<GroupName>User</GroupName>.*?</Group>",
                 "", src, count=1, flags=re.S)
    print("[group] removed old User")


def fx(p, t=1):
    return ("            <File>\n"
            "              <FileName>" + os.path.basename(p) + "</FileName>\n"
            "              <FileType>" + str(t) + "</FileType>\n"
            "              <FilePath>" + p + "</FilePath>\n"
            "            </File>\n")


user_files = [
    ".\\User\\main.c",
    ".\\User\\timebase.c",
    ".\\User\\stm32f10x_it.c",
    ".\\User\\link\\link.c",
    ".\\User\\link\\link_port.c",
    ".\\User\\display\\display.c",
    ".\\User\\motion\\motion.c",
    ".\\User\\key\\key.c",
    ".\\User\\protect\\protect.c",
]
shared_files = [
    "C:\\Users\\yyn\\Desktop\\电路板过热保护器\\00-shared\\src\\link_proto.c",
    "C:\\Users\\yyn\\Desktop\\电路板过热保护器\\00-shared\\src\\contract.c",
]

new_g = "        <Group>\n          <GroupName>User</GroupName>\n          <Files>\n"
for p in user_files:
    new_g += fx(p)
new_g += "          </Files>\n        </Group>\n"
new_g += "        <Group>\n          <GroupName>shared</GroupName>\n          <Files>\n"
for p in shared_files:
    new_g += fx(p)
new_g += "          </Files>\n        </Group>\n"

src = src.replace("<Groups>", "<Groups>\n" + new_g, 1)
print("[group] added User(9) + shared(2)")

open(UV, "w", encoding="utf-8", newline="").write(src)
print("[ok] written:", UV)
