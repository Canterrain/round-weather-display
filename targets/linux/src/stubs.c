/* Device discovery and factory reset for Linux. mDNS is left to avahi, which
 * Raspberry Pi OS runs and which already announces <hostname>.local; there is
 * no BOOT button. Same API as targets/esp32-p4/main/device_discovery.c. */
#include <arpa/inet.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include "device_discovery.h"
#include "connectivity.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/task.h"
#include "nvs_flash.h"

#include "platform.h"

static const char *TAG = "stubs";

/* ---- device discovery ------------------------------------------------------------- */

static char s_hostname[DISCOVERY_HOSTNAME_MAX] = "weerklok";

void discovery_local_url(char *out, size_t out_size)
{
  gethostname(s_hostname, sizeof(s_hostname));
  s_hostname[sizeof(s_hostname) - 1] = '\0';
  uint16_t port = httpd_linux_port();
  if (port != 0 && port != 80) {
    snprintf(out, out_size, "http://%s.local:%u/", s_hostname, port);
  } else {
    snprintf(out, out_size, "http://%s.local/", s_hostname);
  }
}

bool discovery_ip_url(char *out, size_t out_size)
{
  char ip[INET_ADDRSTRLEN];
  if (!connectivity_get_local_ipv4(ip, sizeof(ip))) return false;
  uint16_t port = httpd_linux_port();
  if (port != 0 && port != 80) {
    snprintf(out, out_size, "http://%s:%u/", ip, port);
  } else {
    snprintf(out, out_size, "http://%s/", ip);
  }
  return true;
}

static void factory_reset_task(void *arg)
{
  vTaskDelay(pdMS_TO_TICKS((uint32_t) (uintptr_t) arg));
  ESP_LOGW(TAG, "Factory reset: erasing all settings");
  nvs_flash_erase();
  esp_restart();
}

void device_factory_reset_async(uint32_t delay_ms)
{
  xTaskCreate(factory_reset_task, "factory_reset", 4096, (void *) (uintptr_t) delay_ms, 5, NULL);
}

uint32_t device_reset_button_poll(void)
{
  return 0;   /* no BOOT button on a Pi */
}
