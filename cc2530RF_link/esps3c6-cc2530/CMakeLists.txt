# ESP32-C6 802.15.4 电台固件（pic_link / CC2530 网关替代）
# 顶层 CMake：经典 ESP-IDF 工程（不启用 MINIMAL_BUILD，main 默认可依赖全部组件）
cmake_minimum_required(VERSION 3.22)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

project(esps3c6_cc2530)