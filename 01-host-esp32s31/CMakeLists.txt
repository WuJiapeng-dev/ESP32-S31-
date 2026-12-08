# 电路板过热保护器 · ESP32-S31 整机固件 —— 可独立打开/构建的工程根
#
# ============================================================================
# 这个文件的作用
#   让 `01-host-esp32s31/` 本身就是一个完整的 ESP-IDF 工程：
#   VS Code 直接用这一层打开，或在此目录 `idf.py build` 即可产出
#   build/thermal_guard_s31_full.bin，不再依赖 09-build/app-full 那层壳。
#
# ============================================================================
# 为什么需要 EXTRA_COMPONENT_DIRS
#   ESP-IDF v6.1 已把 USB Host 从核心 IDF 移除，改由组件管理器提供
#   ("espressif/usb" v1.6.0)。本项目离线构建（不用组件管理器联网拉取），
#   组件已暂存到仓库根的 managed_components/，在此显式注册。
#
#   目录关系（与 09-build/app-full 那层壳等价，只是换了个视角）：
#       01-host-esp32s31/          <- 本工程根
#       ../managed_components/     <- 仓库根（IDE_COMPONENT 目录）
#       ../00-shared/              <- 契约唯一源
#       main/                      <- 本工程的 main 组件
#
# ============================================================================
# 注意
#   project() 名称必须与 09-build/app-full 完全一致（thermal_guard_s31_full），
#   否则产物文件名会变（build/thermal_guard_s31_full.bin ->
#   build/<新名>.bin），下游脚本与文档里的路径都会失效。
# ============================================================================
cmake_minimum_required(VERSION 3.16)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

set(EXTRA_COMPONENT_DIRS
    ${CMAKE_CURRENT_LIST_DIR}/../managed_components
    ${CMAKE_CURRENT_LIST_DIR}/../managed_components/usb
    ${CMAKE_CURRENT_LIST_DIR}/../managed_components/esp_codec_dev
    ${CMAKE_CURRENT_LIST_DIR}/../managed_components/cmake_utilities
)

project(thermal_guard_s31_full)
