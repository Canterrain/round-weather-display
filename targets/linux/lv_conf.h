/* LVGL configuration for the Linux target. Mirrors the options the ESP32-P4
 * build sets in sdkconfig.defaults; everything else keeps LVGL's default. */
#ifndef LV_CONF_H
#define LV_CONF_H

/* 32-bit XRGB8888: matches DRM dumb buffers and SDL textures directly. */
#define LV_COLOR_FORMAT_DEFAULT LV_COLOR_FORMAT_XRGB8888

#define LV_USE_STDLIB_MALLOC  LV_STDLIB_CLIB
#define LV_USE_STDLIB_STRING  LV_STDLIB_CLIB
#define LV_USE_STDLIB_SPRINTF LV_STDLIB_CLIB

/* LVGL runs on one thread; other threads take the display lock (compat.c). */
#define LV_USE_OS LV_OS_NONE

#define LV_DEF_REFR_PERIOD 16

#define LV_USE_LOG 1
#define LV_LOG_LEVEL LV_LOG_LEVEL_ERROR   /* 9.6 warns about every deprecated call the shared UI makes */
#define LV_LOG_PRINTF 1

/* Same as CONFIG_LV_FONT_MONTSERRAT_* in targets/esp32-p4/sdkconfig.defaults */
#define LV_FONT_MONTSERRAT_14 1
#define LV_FONT_MONTSERRAT_18 1
#define LV_FONT_MONTSERRAT_24 1
#define LV_FONT_MONTSERRAT_32 1
#define LV_FONT_MONTSERRAT_48 1

#define LV_USE_QRCODE 1
/* Night shift turns the settings menu amber with a colour filter. */
#define LV_USE_COLOR_FILTER 1

#endif /* LV_CONF_H */
