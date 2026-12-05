# 模块 08 · 3.8 S31↔F103 链路 —— 冒烟测试固件（纯编译验证，不烧录）
#
# 目的：在无整机硬件时，验证 00-shared 契约头 + link 驱动能在 esp32s31 目标上
#       真实的 ESP-IDF v6.1 工具链下编译、链接通过（§7.19 契约一致性的一半）。
#
# 组件名说明：IDF 组件名取自目录名，而契约目录是 "00-shared"（不是合法目标名），
# 故这里把契约源直接纳入 main 组件编译（源文件仍在 00-shared/ 原地，不复制）。
cmake_minimum_required(VERSION 3.16)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

project(s31_uart_link_smoke)
