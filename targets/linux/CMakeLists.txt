cmake_minimum_required(VERSION 3.16)
project(round_weather_display_linux VERSION 1.2.0 LANGUAGES C ASM)

# -----------------------------------------------------------------------------
# Linux target: runs the ESP32-P4 clock UI (targets/esp32-p4/main) unchanged on
# a Raspberry Pi or a desktop PC. Only the platform layer differs:
#   - ESP-IDF / FreeRTOS / BSP calls are mapped onto POSIX by compat/ + src/compat.c
#   - NVS is a small file store (src/nvs_file.c)
#   - esp_http_client is libcurl (src/http_client_curl.c), esp_http_server is
#     a small socket server (src/http_server.c)
#   - Wi-Fi goes through NetworkManager (src/connectivity_linux.c)
#   - sound goes to ALSA instead of the ES8311 codec (src/audio_beep_linux.c)
#   - the screen is DRM/KMS (Pi, no desktop needed) or an SDL window (PC)
#
# See README.md for build and run instructions.
# -----------------------------------------------------------------------------

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(RWD_WITH_SDL "Build the SDL window backend (desktop / simulator)" ON)
option(RWD_WITH_DRM "Build the DRM/KMS backend (Raspberry Pi, no desktop)" ON)

set(ESP_MAIN ${CMAKE_CURRENT_SOURCE_DIR}/../esp32-p4/main)

# --- Dependencies (same LVGL version as the ESP32-P4 build) -----------------
include(FetchContent)
if(POLICY CMP0169)
  cmake_policy(SET CMP0169 OLD)   # single-argument FetchContent_Populate
endif()
FetchContent_Declare(lvgl
  GIT_REPOSITORY https://github.com/lvgl/lvgl.git
  GIT_TAG v9.6.0
  GIT_SHALLOW TRUE)
FetchContent_Declare(cjson
  GIT_REPOSITORY https://github.com/DaveGamble/cJSON.git
  GIT_TAG v1.7.18
  GIT_SHALLOW TRUE)
FetchContent_GetProperties(lvgl)
if(NOT lvgl_POPULATED)
  FetchContent_Populate(lvgl)
endif()
FetchContent_GetProperties(cjson)
if(NOT cjson_POPULATED)
  FetchContent_Populate(cjson)
endif()

# LVGL is compiled directly (C sources only) with our lv_conf.h.
file(GLOB_RECURSE LVGL_SOURCES ${lvgl_SOURCE_DIR}/src/*.c)
add_library(lvgl STATIC ${LVGL_SOURCES})
target_include_directories(lvgl PUBLIC ${lvgl_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(lvgl PUBLIC LV_CONF_INCLUDE_SIMPLE=1)
target_compile_options(lvgl PRIVATE -w)

add_library(cjson STATIC ${cjson_SOURCE_DIR}/cJSON.c)
target_include_directories(cjson PUBLIC ${cjson_SOURCE_DIR})

# --- Clock UI shared with the ESP32-P4 target --------------------------------
set(APP_ASSET_SOURCES)
include(${ESP_MAIN}/assets/generated_sources.cmake OPTIONAL)
if(NOT APP_ASSET_SOURCES)
  file(GLOB APP_ASSET_SOURCES ${ESP_MAIN}/assets/*.c)
endif()
add_library(rwd_assets STATIC ${APP_ASSET_SOURCES})
target_link_libraries(rwd_assets PUBLIC lvgl cjson)
target_include_directories(rwd_assets PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/compat ${ESP_MAIN})
target_compile_options(rwd_assets PRIVATE -O1 -w)

set(SHARED_UI_SOURCES
  ${ESP_MAIN}/app_ui.c
  ${ESP_MAIN}/app_ui_alarm.c
  ${ESP_MAIN}/app_ui_device.c
  ${ESP_MAIN}/audio_alarm.c
  ${ESP_MAIN}/device_config.c
  ${ESP_MAIN}/forecast_representative.c
  ${ESP_MAIN}/i18n.c
  ${ESP_MAIN}/location_lookup.c
  ${ESP_MAIN}/location_scoring.c
  ${ESP_MAIN}/message_service.c
  ${ESP_MAIN}/night_schedule.c
  ${ESP_MAIN}/radio_stations.c
  ${ESP_MAIN}/radio_web.c
  ${ESP_MAIN}/settings_web.c
  ${ESP_MAIN}/storm_conditions.c
  ${ESP_MAIN}/weather_client.c
  ${ESP_MAIN}/weather_icon_names.c
)

set(LINUX_SOURCES
  src/main.c
  src/compat.c
  src/nvs_file.c
  src/stubs.c
  src/demo_data.c
  src/round_sim.c
  src/http_client_curl.c
  src/http_server.c
  src/audio_beep_linux.c
  src/connectivity_linux.c
  src/weather_service.c
  ${CMAKE_CURRENT_BINARY_DIR}/web_index_html.S
)
# The web page, embedded like EMBED_TXTFILES does on the ESP32
# (symbols _binary_index_html_start / _end).
configure_file(src/web_index_html.S.in ${CMAKE_CURRENT_BINARY_DIR}/web_index_html.S @ONLY)
set_property(SOURCE ${CMAKE_CURRENT_BINARY_DIR}/web_index_html.S APPEND PROPERTY OBJECT_DEPENDS ${ESP_MAIN}/web/index.html)
find_package(CURL REQUIRED)
find_package(ALSA REQUIRED)

if(RWD_WITH_SDL)
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(SDL2 IMPORTED_TARGET sdl2)
  if(SDL2_FOUND)
    list(APPEND LINUX_SOURCES src/backend_sdl.c)
  else()
    # Fine on Pi OS Lite: there is no desktop to open a window on anyway.
    message(WARNING "SDL2 not found (apt install libsdl2-dev): building without the window backend, drm only")
    set(RWD_WITH_SDL OFF)
  endif()
endif()
if(RWD_WITH_DRM)
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(DRM REQUIRED IMPORTED_TARGET libdrm)
  list(APPEND LINUX_SOURCES src/backend_drm.c src/input_evdev.c)
endif()

# strlcpy is in glibc from 2.38 (Trixie); Bookworm has 2.36.
include(CheckSymbolExists)
set(CMAKE_REQUIRED_DEFINITIONS -D_GNU_SOURCE)
check_symbol_exists(strlcpy "string.h" RWD_HAVE_STRLCPY)
unset(CMAKE_REQUIRED_DEFINITIONS)
if(NOT RWD_HAVE_STRLCPY)
  list(APPEND LINUX_SOURCES src/strlcpy.c)
endif()

add_executable(round-weather-clock ${SHARED_UI_SOURCES} ${LINUX_SOURCES})
if(NOT RWD_HAVE_STRLCPY)
  target_compile_options(round-weather-clock PRIVATE
    "$<$<COMPILE_LANGUAGE:C>:SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/compat/rwd_strlcpy.h>")
endif()
# compat/ comes first so the ESP-IDF header names resolve to the POSIX shims.
target_include_directories(round-weather-clock PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/compat
  ${CMAKE_CURRENT_SOURCE_DIR}/src
  ${ESP_MAIN})
target_link_libraries(round-weather-clock PRIVATE rwd_assets lvgl cjson CURL::libcurl ALSA::ALSA pthread m)
target_compile_definitions(round-weather-clock PRIVATE RWD_VERSION="${PROJECT_VERSION}")
# The shared UI still uses some LVGL calls that 9.6 marks deprecated (same on the ESP32).
set_source_files_properties(${SHARED_UI_SOURCES} PROPERTIES COMPILE_OPTIONS "-Wno-deprecated-declarations")
if(RWD_WITH_SDL)
  target_compile_definitions(round-weather-clock PRIVATE RWD_WITH_SDL=1)
  target_link_libraries(round-weather-clock PRIVATE PkgConfig::SDL2)
endif()
if(RWD_WITH_DRM)
  target_compile_definitions(round-weather-clock PRIVATE RWD_WITH_DRM=1)
  target_link_libraries(round-weather-clock PRIVATE PkgConfig::DRM)
endif()
