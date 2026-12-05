# Module 01 selftest main: element map JSON / atomic store / recog state machine
set(SHARED_DIR ${CMAKE_CURRENT_LIST_DIR}/../../../00-shared)
set(MAIN_DIR ${CMAKE_CURRENT_LIST_DIR}/../../../01-host-esp32s31/main)

idf_component_register(
    SRCS
        "main.cpp"
        "${SHARED_DIR}/test/test_element_map.c"
        "${MAIN_DIR}/recog/element_map.c"
        "${SHARED_DIR}/src/link_proto.c"
        "${SHARED_DIR}/src/contract.c"
    INCLUDE_DIRS
        "."
        "${SHARED_DIR}/include"
        "${MAIN_DIR}"
        "${MAIN_DIR}/recog"
    REQUIRES
        esp_timer
)

target_compile_definitions(${COMPONENT_LIB} PRIVATE ELEMENT_SELFTEST_NO_MAIN=1)
