# esp-c6-single —— 单 ESP32-C6 的 pic_link 网关/推图机（USB Serial/JTAG ↔ 802.15.4 → CC2530）
# 顶层 CMake：经典 ESP-IDF 工程（不启用 MINIMAL_BUILD，main 默认可依赖全部组件）
cmake_minimum_required(VERSION 3.22)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

project(esp_c6_single)