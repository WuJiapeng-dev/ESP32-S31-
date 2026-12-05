# Module 02 long-run: 10 min @ 15 fps stability (no watchdog reset)
#
# Verifies the ThermalCamera driver + optics compile and link for esp32s31/IDF v6.1,
# and (when flashed) enumerates the real MAG160Core on the onboard USB-A and streams frames.
#
# NOTE: IDF v6.1 removed the USB host layer from core IDF; it now comes from the
# component manager ("espressif/usb" v1.6.0, supports esp32s31). We run fully offline
# (IDF_COMPONENT_MANAGER=0), so the component is staged under managed_components/
# and registered explicitly here.
cmake_minimum_required(VERSION 3.16)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

set(EXTRA_COMPONENT_DIRS
    ${CMAKE_CURRENT_LIST_DIR}/../../managed_components
    ${CMAKE_CURRENT_LIST_DIR}/../../managed_components/usb
)

project(s31_thermal_longrun)
