# Module 02 selftest main: build and run the thermal algorithm unit tests
# (MAG160 uses onboard USB-A / USB Host; no GPIO. Pins per boards/<board>/.)
set(SHARED_DIR ${CMAKE_CURRENT_LIST_DIR}/../../../00-shared)
set(MAIN_DIR ${CMAKE_CURRENT_LIST_DIR}/../../../01-host-esp32s31/main)

idf_component_register(
    SRCS
        "main.cpp"
        "${SHARED_DIR}/test/test_thermal_optics.c"
        "${MAIN_DIR}/thermal/thermal_optics.c"
    INCLUDE_DIRS
        "."
        "${SHARED_DIR}/include"
        "${MAIN_DIR}"
        "${MAIN_DIR}/thermal"
    REQUIRES
        esp_driver_uart
)

# The unit-test file is called as a function on target (its own main() is disabled)
target_compile_definitions(${COMPONENT_LIB} PRIVATE THERMAL_SELFTEST_NO_MAIN=1)
