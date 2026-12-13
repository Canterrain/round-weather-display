/* Weather loop for Linux: the same steps as weather_service_task in
 * targets/esp32-p4/main/main.c, minus what Linux does by itself (joining
 * Wi-Fi and setting the clock): wait for a network connection and a valid
 * clock, then fetch from Open-Meteo every 10 minutes (retry after 20 s). */
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "connectivity.h"
#include "esp_log.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "i18n.h"
#include "weather_client.h"

#include "weather_service.h"

static const char *TAG = "weather";

#define WEATHER_REFRESH_INTERVAL_MS (10 * 60 * 1000)
#define WEATHER_RETRY_INTERVAL_MS   20000
#define POLL_INTERVAL_MS            2000

static const device_config_t *s_config;
static SemaphoreHandle_t s_mutex;
static app_runtime_state_t s_state;

static void update(bool wifi_connected, bool time_synced, bool fetching,
                   const app_weather_snapshot_t *weather, bool mark_stale, const char *status)
{
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  s_state.wifi_configured = s_config->wifi_ready;
  s_state.wifi_connected = wifi_connected;
  s_state.time_synced = time_synced;
  s_state.weather_fetch_in_progress = fetching;
  if (weather != NULL) {
    s_state.weather = *weather;
  }
  if (mark_stale && s_state.weather.valid) {
    s_state.weather.stale = true;
  }
  snprintf(s_state.weather_status, sizeof(s_state.weather_status), "%s", status ? status : "");
  xSemaphoreGive(s_mutex);
}

static bool has_valid_weather(void)
{
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  bool valid = s_state.weather.valid;
  xSemaphoreGive(s_mutex);
  return valid;
}

static void weather_task(void *arg)
{
  (void) arg;
  bool reported_offline = false;

  while (true) {
    bool online = connectivity_is_wifi_connected();
    bool time_ok = connectivity_is_time_valid();

    if (!online) {
      if (!reported_offline) {
        ESP_LOGW(TAG, "No network connection yet");
        reported_offline = true;
      }
      update(false, time_ok, false, NULL, true, tr("Connecting to Wi-Fi..."));
      vTaskDelay(pdMS_TO_TICKS(POLL_INTERVAL_MS));
      continue;
    }
    reported_offline = false;

    if (!time_ok) {
      /* systemd-timesyncd sets the clock shortly after the network is up. */
      update(true, false, false, NULL, false, "Wi-Fi connected. Syncing time...");
      vTaskDelay(pdMS_TO_TICKS(POLL_INTERVAL_MS));
      continue;
    }

    if (!s_config->location_ready) {
      update(true, true, false, NULL, false, tr("Set your location to enable local weather."));
      vTaskDelay(pdMS_TO_TICKS(POLL_INTERVAL_MS));
      continue;
    }

    update(true, true, true, NULL, false, tr("Fetching live weather..."));
    ESP_LOGI(TAG, "Requesting live weather for %s,%s (%s units)", s_config->latitude,
             s_config->longitude, s_config->units);

    app_weather_snapshot_t snapshot;
    memset(&snapshot, 0, sizeof(snapshot));
    esp_err_t err = weather_client_fetch(s_config, &snapshot);
    if (err != ESP_OK) {
      bool had_previous = has_valid_weather();
      ESP_LOGW(TAG, "Weather refresh failed: %s", esp_err_to_name(err));
      update(true, true, false, NULL, true,
             had_previous ? tr("Weather refresh failed. Showing last update until retry.")
                          : tr("Weather request failed. Retrying..."));
      vTaskDelay(pdMS_TO_TICKS(WEATHER_RETRY_INTERVAL_MS));
      continue;
    }

    update(true, true, false, &snapshot, false, "");
    ESP_LOGI(TAG, "Live weather updated (%d, H:%d L:%d)", snapshot.temp, snapshot.high, snapshot.low);
    vTaskDelay(pdMS_TO_TICKS(WEATHER_REFRESH_INTERVAL_MS));
  }
}

void weather_service_start(const device_config_t *config)
{
  s_config = config;
  s_mutex = xSemaphoreCreateMutex();
  memset(&s_state, 0, sizeof(s_state));
  s_state.wifi_configured = config->wifi_ready;
  snprintf(s_state.weather_status, sizeof(s_state.weather_status), "%s",
           config->location_ready
             ? tr("Stored Wi-Fi profile found. Connecting for time sync and live weather...")
             : tr("Stored Wi-Fi profile found. Finish location setup for local weather."));
  xTaskCreate(weather_task, "weather", 8192, NULL, 5, NULL);
}

void weather_service_snapshot(app_runtime_state_t *out)
{
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  *out = s_state;
  xSemaphoreGive(s_mutex);
}
