set(SHARED_DIR ${CMAKE_CURRENT_LIST_DIR}/../../../00-shared)
set(MAIN_DIR   ${CMAKE_CURRENT_LIST_DIR}/../../../01-host-esp32s31/main)

idf_component_register(
    SRCS
        "${MAIN_DIR}/main.cpp"
        "${MAIN_DIR}/link/uart_link.cpp"
        "${MAIN_DIR}/thermal/thermal_camera.cpp"
        "${MAIN_DIR}/thermal/thermal_optics.c"
        "${MAIN_DIR}/judge/judge.c"
        "${MAIN_DIR}/protect/power_manager.c"
        "${MAIN_DIR}/audio/audio_cmdword.c"
        "${MAIN_DIR}/audio/audio_service.cpp"
        "${MAIN_DIR}/recog/element_map.c"
        "${MAIN_DIR}/app/app_state.c"
        "${SHARED_DIR}/src/link_proto.c"
        "${SHARED_DIR}/src/contract.c"
    INCLUDE_DIRS
        "."
        "${SHARED_DIR}/include"
        "${MAIN_DIR}"
        "${MAIN_DIR}/link"
        "${MAIN_DIR}/thermal"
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
        esp_driver_i2s
        esp_driver_i2c
        esp_timer
        nvs_flash
)
