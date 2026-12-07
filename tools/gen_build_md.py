# -*- coding: utf-8 -*-
"""
由 tools/build_all.bat 调用，生成 release/BUILD.md

用法：
  python gen_build_md.py <release_dir> <esp_result> <stm_result> <ard_result>
"""
import os
import re
import sys
import shutil
import datetime


def probe_idf_version():
    ver_txt = r"D:\esp\v6.1\esp-idf\version.txt"
    if os.path.exists(ver_txt):
        return open(ver_txt, encoding="utf-8", errors="ignore").read().strip()
    h = r"D:\esp\v6.1\esp-idf\components\esp_common\include\esp_idf_version.h"
    if os.path.exists(h):
        t = open(h, encoding="utf-8", errors="ignore").read()
        parts = []
        for name in ("MAJOR", "MINOR", "PATCH"):
            m = re.search(r"#define\s+ESP_IDF_VERSION_" + name + r"\s+(\d+)", t)
            parts.append(m.group(1) if m else "?")
        return ".".join(parts)
    return "unknown"


def probe_arduino():
    if shutil.which("arduino-cli"):
        return "installed"
    return "NOT_INSTALLED"


def collect(rel_dir):
    rows = []
    for root, _dirs, files in os.walk(rel_dir):
        for fn in files:
            if fn == "BUILD.md":
                continue
            p = os.path.join(root, fn)
            rel = os.path.relpath(p, rel_dir).replace("/", "\\")
            st = os.stat(p)
            rows.append((
                rel,
                st.st_size,
                datetime.datetime.fromtimestamp(st.st_mtime).strftime("%Y-%m-%d %H:%M:%S"),
            ))
    rows.sort(key=lambda r: r[0])
    return rows


def main():
    if len(sys.argv) < 5:
        print("usage: gen_build_md.py <release_dir> <esp> <stm> <ard>")
        return 1
    rel_dir, esp_r, stm_r, ard_r = sys.argv[1:5]

    lines = []
    A = lines.append

    A("# 三套工程编译记录")
    A("")
    A("> 由 tools/build_all.bat 自动生成的，勿手改")
    A("")
    A("## 编译时间")
    A("")
    A(datetime.datetime.now().strftime("%Y-%m-%d %H:%M:%S"))
    A("")
    A("## 工具链")
    A("")
    A("| 套 | 工具链 | 版本 |")
    A("| --- | --- | --- |")
    A("| ESP32-S31 | ESP-IDF | " + probe_idf_version() + " |")
    A("| STM32F103 | Keil ARMCC | V5.06 update 5 (build 528) |")
    A("| Arduino | arduino-cli | " + probe_arduino() + " |")
    A("")
    A("## 编译结果")
    A("")
    A("| 套 | 结果 | 说明 |")
    A("| --- | --- | --- |")
    A("| ESP32-S31 | " + esp_r + " | 整机固件 01-host-esp32s31/main/main.cpp |")
    A("| STM32F103 | " + stm_r + " | Keil 工程 C:\\Users\\yyn\\Desktop\\MAG160\\Project.uvprojx |")
    if ard_r == "SKIP_NO_TOOLCHAIN":
        A("| Arduino | SKIP | 缺 arduino-cli，见 tools/build_arduino.bat 安装说明 |")
    else:
        A("| Arduino | " + ard_r + " | 骨架 06-arduino-skeleton |")
    A("")
    A("## 产物清单")
    A("")

    rows = collect(rel_dir)
    if not rows:
        A("（无产物）")
    else:
        A("| 文件 | 大小 (B) | 时间 |")
        A("| --- | --- | --- |")
        for rel, size, t in rows:
            A("| " + rel + " | " + str(size) + " | " + t + " |")

    A("")
    A("## 编译命令")
    A("")
    A("```")
    A("tools\\build_all.bat            # 全部三套")
    A("tools\\build_esp32.bat          # 只编 ESP32")
    A("tools\\build_stm32.bat          # 只编 STM32（MAG160）")
    A("tools\\build_arduino.bat        # 只编 Arduino")
    A("```")
    A("")
    A("## 说明")
    A("")
    A("* ESP32 侧无 .hex（esptool 只出 bin）。合并镜像用 esptool merge_bin")
    A("* STM32 侧产物在 MAG160\\Objects\\，本脚本复制到 release\\stm32\\")
    A("* 本轮（提示词16 §6.5）只编译，不烧录")

    out = os.path.join(rel_dir, "BUILD.md")
    with open(out, "w", encoding="utf-8", newline="") as f:
        f.write("\r\n".join(lines))
    print("[ok] BUILD.md -> " + out)
    print("     ESP32=" + esp_r + " STM32=" + stm_r + " Arduino=" + ard_r)
    return 0


if __name__ == "__main__":
    sys.exit(main())
