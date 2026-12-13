set(APP_ASSET_SOURCES)
include("${CMAKE_CURRENT_LIST_DIR}/assets/generated_sources.cmake" OPTIONAL)

if(NOT APP_ASSET_SOURCES)
  file(GLOB APP_ASSET_SOURCES "${CMAKE_CURRENT_LIST_DIR}/assets/*.c")
endif()

idf_component_register(
  SRCS
    ${APP_ASSET_SOURCES}
    "main.c"
    "night_schedule.c"
    "app_benchmark.c"
    "app_parity_lab.c"
    "app_ui.c"
    "app_ui_alarm.c"
    "app_ui_device.c"
    "audio_beep.c"
    "audio_alarm.c"
    "connectivity.c"
    "device_config.c"
    "device_discovery.c"
    "i18n.c"
    "forecast_representative.c"
    "location_lookup.c"
    "location_scoring.c"
    "message_service.c"
    "radio_stations.c"
    "radio_web.c"
    "settings_web.c"
    "storm_conditions.c"
    "timezone_table.c"
    "weather_client.c"
    "weather_icon_names.c"
  INCLUDE_DIRS
    "."
  EMBED_TXTFILES
    "web/index.html"
  REQUIRES
    nvs_flash
    esp_event
    esp_driver_gpio
    esp_http_client
    esp_http_server
    esp_netif
    esp_timer
    esp_wifi
    json
    lwip
    mbedtls
)
