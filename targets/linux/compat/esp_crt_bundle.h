#pragma once
#include "esp_err.h"
/* On Linux the system's CA certificates are used; this only has to exist. */
esp_err_t esp_crt_bundle_attach(void *conf);
