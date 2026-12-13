cmake_minimum_required(VERSION 3.16)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

# Night shift turns the settings menu amber with an LVGL colour filter.
# Set here for every component (LVGL included) rather than only through
# CONFIG_LV_USE_COLOR_FILTER, which an existing local sdkconfig would keep off.
idf_build_set_property(COMPILE_DEFINITIONS "LV_USE_COLOR_FILTER=1" APPEND)

project(round_weather_display_esp32_p4)
