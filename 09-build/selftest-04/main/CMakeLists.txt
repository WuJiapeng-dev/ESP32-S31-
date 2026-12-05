# Module 04 selftest main
set(SHARED_DIR ${CMAKE_CURRENT_LIST_DIR}/../../../00-shared)
set(MAIN_DIR ${CMAKE_CURRENT_LIST_DIR}/../../../01-host-esp32s31/main)

idf_component_register(
    SRCS
        "main.cpp"
        "${SHARED_DIR}/test/test_audio.c"
        "${MAIN_DIR}/audio/audio_cmdword.c"
        "${MAIN_DIR}/audio/audio_service.cpp"
        "${SHARED_DIR}/src/link_proto.c"
        "${SHARED_DIR}/src/contract.c"
    INCLUDE_DIRS
        "."
        "${SHARED_DIR}/include"
        "${MAIN_DIR}"
        "${MAIN_DIR}/audio"
        "${MAIN_DIR}/boards/cb_v1_1"
    REQUIRES
        esp_timer
        esp_driver_gpio
        esp_driver_i2s
)

target_compile_definitions(${COMPONENT_LIB} PRIVATE AUDIO_SELFTEST_NO_MAIN=1 BOARD_MIC_PRESENT=0)
