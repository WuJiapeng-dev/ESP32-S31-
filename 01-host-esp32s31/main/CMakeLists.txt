# 电路板过热保护器 · 主组件（整机固件 8 模块装配）
#
# ============================================================================
# 路径视角（与 09-build/app-full/main/CMakeLists.txt 等价，但改为本目录视角）
#
#   09-build/app-full/main/CMakeLists.txt 里写的是「反引用」：
#       SHARED_DIR = ../../../00-shared
#       MAIN_DIR   = ../../../01-host-esp32s31/main
#
#   现在本文件自己就在 01-host-esp32s31/main/，所以：
#       CMAKE_CURRENT_LIST_DIR = ...\01-host-esp32s31\main
#       SHARED_DIR = ../../00-shared              （上两级到仓库根，再进 00-shared）
#       MAIN_DIR   = .                            （源码就在本目录）
#
# ============================================================================
# 15 个 SRCS / 11 个 INCLUDE_DIRS / 9 个 REQUIRES 与 app-full 那层壳完全一致，
# 一个不少、一个不多，保证两种构建路径产出的二进制等价。
# ============================================================================

set(SHARED_DIR ${CMAKE_CURRENT_LIST_DIR}/../../00-shared)
set(MAIN_DIR   ${CMAKE_CURRENT_LIST_DIR})

idf_component_register(
    SRCS
        "${MAIN_DIR}/main.cpp"
        "${MAIN_DIR}/link/uart_link.cpp"
        "${MAIN_DIR}/disp/thermal_preview.c"
        "${MAIN_DIR}/net/app_config.c"
        "${MAIN_DIR}/net/wifi_sta.c"
        "${MAIN_DIR}/net/ws_server.c"
        "${MAIN_DIR}/net/storage.c"
        "${MAIN_DIR}/net/cloud_voice.c"
        "${MAIN_DIR}/net/view_bridge.cpp"
        "${MAIN_DIR}/../tools/calib/calibrate.c"
        "${MAIN_DIR}/thermal/thermal_optics.c"
        "${MAIN_DIR}/judge/judge.c"
        "${MAIN_DIR}/protect/power_manager.c"
        "${MAIN_DIR}/audio/audio_cmdword.c"
        "${MAIN_DIR}/audio/audio_service.cpp"
        "${MAIN_DIR}/recog/element_map.c"
        "${MAIN_DIR}/recog/cam_sccb.c"
        "${MAIN_DIR}/recog/cam_dvp.c"
        "${MAIN_DIR}/recog/cam_service.c"
        "${MAIN_DIR}/app/app_state.c"
        "${SHARED_DIR}/src/link_proto.c"
        "${SHARED_DIR}/src/contract.c"
    INCLUDE_DIRS
        "."
        "${SHARED_DIR}/include"
        "${MAIN_DIR}"
        "${MAIN_DIR}/link"
        "${MAIN_DIR}/thermal"
        "${MAIN_DIR}/disp"
        "${MAIN_DIR}/net"
        "${MAIN_DIR}/../tools/calib"
        "${MAIN_DIR}/judge"
        "${MAIN_DIR}/protect"
        "${MAIN_DIR}/audio"
        "${MAIN_DIR}/recog"
        "${MAIN_DIR}/app"
        "${MAIN_DIR}/boards/cb_v1_1"
    REQUIRES
        usb
        esp_driver_uart
        esp_driver_gpio
        esp_driver_spi
        esp_http_server
        esp_http_client
        esp-tls
        mbedtls
        esp_wifi
        esp_netif
        esp_event
        sdmmc
        esp_driver_sdmmc
        fatfs
        vfs
        esp_driver_i2s
        esp_driver_i2c
        esp_driver_cam
        esp_hal_cam
        esp_timer
        nvs_flash
        esp_codec_dev
)
