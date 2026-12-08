# 电路板过热保护器 · ESP32-S31 整机固件（一期集成：8 模块装配）
#
# NOTE: IDF v6.1 已把 USB Host 移出核心 IDF，改由组件管理器提供
#       ("espressif/usb" v1.6.0)。本项目离线运行（IDF_COMPONENT_MANAGER=0），
#       组件暂存于 managed_components/ 并在此显式注册。
#       路径写法与已验证的 smoke-02 工程保持一致（该工程已实机跑通 15 fps）。
cmake_minimum_required(VERSION 3.16)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

set(EXTRA_COMPONENT_DIRS
    ${CMAKE_CURRENT_LIST_DIR}/../../managed_components
    ${CMAKE_CURRENT_LIST_DIR}/../../managed_components/usb
    ${CMAKE_CURRENT_LIST_DIR}/../../managed_components/esp_codec_dev
    ${CMAKE_CURRENT_LIST_DIR}/../../managed_components/cmake_utilities
)

project(thermal_guard_s31_full)
