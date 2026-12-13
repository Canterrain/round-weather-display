#pragma once
/* The display part of the Waveshare BSP, implemented by the Linux target. */
#include <stdint.h>
#include "esp_err.h"
#include "lvgl.h"

/* Recursive lock around everything LVGL; the main loop holds it while it renders. */
esp_err_t bsp_display_lock(uint32_t timeout_ms);
void bsp_display_unlock(void);
