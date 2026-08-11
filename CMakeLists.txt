cmake_minimum_required(VERSION 3.16)

# A clean checkout has no generated sdkconfig, so ESP-IDF would otherwise
# default to the original ESP32, which cannot satisfy the TinyUSB dependency.
if(NOT DEFINED IDF_TARGET)
    set(IDF_TARGET "esp32s3")
endif()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(s3_ducky)
