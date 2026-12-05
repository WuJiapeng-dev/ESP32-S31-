# Module 03 selftest main: judge module + its unit tests
set(SHARED_DIR ${CMAKE_CURRENT_LIST_DIR}/../../../00-shared)
set(MAIN_DIR ${CMAKE_CURRENT_LIST_DIR}/../../../01-host-esp32s31/main)

idf_component_register(
    SRCS
        "main.cpp"
        "${SHARED_DIR}/test/test_judge.c"
        "${MAIN_DIR}/judge/judge.c"
        "${SHARED_DIR}/src/link_proto.c"
        "${SHARED_DIR}/src/contract.c"
    INCLUDE_DIRS
        "."
        "${SHARED_DIR}/include"
        "${MAIN_DIR}"
        "${MAIN_DIR}/judge"
    REQUIRES
        esp_timer
)

# The unit-test file is invoked as a function on target (its own main() is disabled)
target_compile_definitions(${COMPONENT_LIB} PRIVATE JUDGE_SELFTEST_NO_MAIN=1)
