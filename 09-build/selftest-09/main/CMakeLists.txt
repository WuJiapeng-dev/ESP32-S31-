set(SHARED_DIR ${CMAKE_CURRENT_LIST_DIR}/../../../00-shared)
set(TOOLS_DIR ${CMAKE_CURRENT_LIST_DIR}/../../../01-host-esp32s31/tools/calib)

idf_component_register(
    SRCS
        "main.cpp"
        "${SHARED_DIR}/test/test_calibrate.c"
        "${TOOLS_DIR}/calibrate.c"
        "${SHARED_DIR}/src/link_proto.c"
        "${SHARED_DIR}/src/contract.c"
    INCLUDE_DIRS
        "."
        "${SHARED_DIR}/include"
        "${TOOLS_DIR}"
    REQUIRES
        esp_timer
)

target_compile_definitions(${COMPONENT_LIB} PRIVATE CALIB_SELFTEST_NO_MAIN=1)
