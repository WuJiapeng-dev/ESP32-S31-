# Module 02 smoke main: ThermalCamera driver + optics (sources referenced in place)
set(SHARED_DIR ${CMAKE_CURRENT_LIST_DIR}/../../../00-shared)
set(MAIN_DIR ${CMAKE_CURRENT_LIST_DIR}/../../../01-host-esp32s31/main)

idf_component_register(
    SRCS
        "main.cpp"
        "${SHARED_DIR}/src/link_proto.c"
        "${SHARED_DIR}/src/contract.c"
        "${MAIN_DIR}/thermal/thermal_optics.c"
        "${MAIN_DIR}/thermal/thermal_camera.cpp"
        "${MAIN_DIR}/link/uart_link.cpp"
    INCLUDE_DIRS
        "."
        "${SHARED_DIR}/include"
        "${MAIN_DIR}"
        "${MAIN_DIR}/thermal"
        "${MAIN_DIR}/link"
        "${MAIN_DIR}/boards/cb_v1_1"
    REQUIRES
        esp_driver_uart
        esp_driver_gpio
        esp_timer
        usb
)

# 10 分钟长跑（§7 验收条：15fps 连续 10min 无看门狗复位）
target_compile_definitions(${COMPONENT_LIB} PRIVATE SMOKE02_WINDOW_MS=600000)