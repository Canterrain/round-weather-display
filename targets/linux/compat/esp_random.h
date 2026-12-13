#pragma once
#include <stdint.h>
/* Random 32-bit number (getrandom), like the ESP32's hardware RNG. */
uint32_t esp_random(void);
