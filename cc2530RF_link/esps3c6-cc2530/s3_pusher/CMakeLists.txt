# s3_pusher —— S3 控制 C6 推图（ESP32-S3 侧「上位机」固件，pic_link 协议）
# 顶层 CMake：经典 ESP-IDF 工程
cmake_minimum_required(VERSION 3.22)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

project(s3_pusher)