/* Stand-ins for the ESP32 modules that are not ported yet (audio) or that
 * Linux mostly does itself (device discovery: avahi already announces
 * <hostname>.local). Same API as targets/esp32-p4/main, so the shared code
 * runs unchanged. */
#include <arpa/inet.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include "audio_alarm.h"
#include "device_discovery.h"
#include "connectivity.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "radio_stations.h"

#include "platform.h"

static const char *TAG = "stubs";

/* ---- audio (silent until step 4; settings are kept) ------------------------------ */

static alarm_config_t s_alarm = { .enabled = false, .hour = 7, .minute = 0, .type = ALARM_TYPE_BEEP };
static uint8_t s_volume = 60;
static size_t s_station;
static radio_state_t s_radio_state = RADIO_STATE_OFF;
static uint32_t s_radio_started_ms;

esp_err_t audio_alarm_set(const alarm_config_t *config)
{
  s_alarm = *config;
  return ESP_OK;
}

esp_err_t audio_alarm_get(alarm_config_t *config)
{
  *config = s_alarm;
  return ESP_OK;
}

void audio_alarm_stop(void) {}
void audio_alarm_snooze(void) {}
bool audio_alarm_is_ringing(void) { return false; }

size_t audio_radio_station_count(void) { return radio_stations_count(); }
bool audio_radio_station(size_t index, radio_station_t *out) { return radio_stations_get(index, out); }
size_t audio_radio_get_station(void) { return s_station; }

esp_err_t audio_radio_set_station(size_t index)
{
  if (index >= radio_stations_count()) return ESP_ERR_INVALID_ARG;
  s_station = index;
  return ESP_OK;
}

void audio_radio_stations_changed(const char *previous_url)
{
  /* Keep playing the same station if it is still in the list (as on the ESP32). */
  int index = previous_url != NULL ? radio_stations_find_url(previous_url) : -1;
  s_station = index >= 0 ? (size_t) index : 0;
}

esp_err_t audio_radio_start(void)
{
  s_radio_state = RADIO_STATE_CONNECTING;
  s_radio_started_ms = platform_millis();
  ESP_LOGI(TAG, "Radio would start now (no audio yet on Linux)");
  return ESP_OK;
}

void audio_radio_stop(void)
{
  s_radio_state = RADIO_STATE_OFF;
}

radio_state_t audio_radio_get_state(void)
{
  if (s_radio_state == RADIO_STATE_CONNECTING && platform_millis() - s_radio_started_ms > 1500) {
    s_radio_state = RADIO_STATE_PLAYING;   /* pretend, so the radio screen can be tried */
  }
  return s_radio_state;
}

void audio_alarm_set_volume(uint8_t volume, bool persist)
{
  (void) persist;
  s_volume = volume > 100 ? 100 : volume;
}

uint8_t audio_alarm_get_volume(void) { return s_volume; }
void audio_alarm_preview_volume(void) {}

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
