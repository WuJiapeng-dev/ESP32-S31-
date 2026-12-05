# 模块 08 冒烟固件 main
#
# 验证 08 产物（00-shared 契约 + S31 link 驱动）在 esp32s31 + ESP-IDF v6.1 下
# 完整编译链接（不烧录）。源文件均以相对路径引用工程根中的原件，不复制代码。
set(SHARED_DIR ${CMAKE_CURRENT_LIST_DIR}/../../../00-shared)
set(HOST_MAIN ${CMAKE_CURRENT_LIST_DIR}/../../../01-host-esp32s31/main)

idf_component_register(
    SRCS
        "main.cpp"
        "${SHARED_DIR}/src/link_proto.c"
        "${SHARED_DIR}/src/contract.c"
        "${HOST_MAIN}/link/uart_link.cpp"
    INCLUDE_DIRS
        "."
        "${SHARED_DIR}/include"
        "${HOST_MAIN}"
        "${HOST_MAIN}/link"
        "${HOST_MAIN}/boards/cb_v1_1"
    REQUIRES
        esp_driver_uart
        esp_driver_gpio
        esp_timer
)
