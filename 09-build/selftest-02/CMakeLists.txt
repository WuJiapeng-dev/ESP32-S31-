# 模块 02 · 3.2 MAG160 测温 —— 算法自测固件（烧录运行单测，结果走串口）
#
# 目的：在没有主机原生 C 编译器的环境下，用 ESP32-S31 真实工具链编译并**在真机运行**
#       00-shared/test 下的单测，把断言结果打印到串口留证（等价于主机单测，且更贴近目标）。
cmake_minimum_required(VERSION 3.16)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

project(s31_thermal_selftest)
