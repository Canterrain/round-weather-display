#pragma once

#include "lvgl.h"

// Settings panels for the device itself:
//  - "Web Page": QR code + address of the clock's web page
//  - "Factory Reset": confirmation, then all settings are erased
// Both go on `parent` (the settings overlay), but are only built while open:
// their LVGL objects take internal RAM that the radio needs.
void create_device_panels(lv_obj_t *parent);
void show_web_page_panel(void);
void show_factory_reset_panel(void);

// Countdown while the BOOT button is held for a factory reset. Pass the
// seconds it has been held (from device_reset_button_poll); shown on top of
// every screen from DEVICE_RESET_COUNTDOWN_S on, hidden again at 0.
// Call with the display lock held.
void update_reset_countdown(uint32_t held_s);
