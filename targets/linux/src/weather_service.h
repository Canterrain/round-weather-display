#pragma once
#include "app_runtime.h"
#include "device_config.h"

/* Starts the background weather loop for `config` (must stay valid). */
void weather_service_start(const device_config_t *config);
/* Copy of the current runtime state (network, clock, weather, status text). */
void weather_service_snapshot(app_runtime_state_t *out);
