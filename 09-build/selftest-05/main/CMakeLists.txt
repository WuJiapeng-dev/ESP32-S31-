# Module 05 selftest main: power manager + its unit tests
set(SHARED_DIR ${CMAKE_CURRENT_LIST_DIR}/../../../00-shared)
set(MAIN_DIR ${CMAKE_CURRENT_LIST_DIR}/../../../01-host-esp32s31/main)

idf_component_register(
    SRCS
        "main.cpp"
        "${SHARED_DIR}/test/test_power_manager.c"
        "${MAIN_DIR}/protect/power_manager.c"
        "${SHARED_DIR}/src/link_proto.c"
        "${SHARED_DIR}/src/contract.c"
    INCLUDE_DIRS
        "."
        "${SHARED_DIR}/include"
        "${MAIN_DIR}"
        "${MAIN_DIR}/protect"
    REQUIRES
        esp_timer
)

# The unit-test file is invoked as a function on target (its own main() is disabled)
target_compile_definitions(${COMPONENT_LIB} PRIVATE POWER_SELFTEST_NO_MAIN=1)
