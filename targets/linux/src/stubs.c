/* Step 1 stand-ins for the ESP32 modules that talk to hardware or the network:
 * Wi-Fi scanning, messages, audio and device discovery. They keep the
 * same API as targets/esp32-p4/main so app_ui.c runs unchanged; the real Linux
 * versions replace them one by one (Wi-Fi, web page, audio). */
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include "audio_alarm.h"
#include "connectivity.h"
#include "device_discovery.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/task.h"
#include "message_service.h"
#include "nvs_flash.h"
#include "radio_stations.h"

#include "platform.h"

static const char *TAG = "stubs";
static bool s_demo = true;

void stubs_set_demo(bool demo)
{
  s_demo = demo;
}

/* ---- connectivity ------------------------------------------------------------ */

esp_err_t connectivity_scan_networks(connectivity_scan_result_t *results, size_t max_results,
                                     size_t *out_result_count)
{
  static const struct { const char *ssid; int8_t rssi; bool lock; } demo[] = {
    { "Demo Wi-Fi", -48, true },
    { "Neighbours", -71, true },
    { "Open Cafe", -80, false },
  };
  vTaskDelay(pdMS_TO_TICKS(800));   /* a real scan takes a moment too */
  size_t n = 0;
  for (size_t i = 0; i < sizeof(demo) / sizeof(demo[0]) && n < max_results; ++i, ++n) {
    snprintf(results[n].ssid, sizeof(results[n].ssid), "%s", demo[i].ssid);
    results[n].rssi = demo[i].rssi;
    results[n].requires_password = demo[i].lock;
  }
  *out_result_count = n;
  return ESP_OK;
}

bool connectivity_get_local_ipv4(char *buffer, size_t buffer_size)
{
  struct ifaddrs *list;
  bool found = false;
  if (getifaddrs(&list) != 0) {
    return false;
  }
  for (struct ifaddrs *a = list; a != NULL && !found; a = a->ifa_next) {
    if (a->ifa_addr == NULL || a->ifa_addr->sa_family != AF_INET) continue;
    if ((a->ifa_flags & IFF_LOOPBACK) || !(a->ifa_flags & IFF_UP)) continue;
    struct sockaddr_in *sin = (struct sockaddr_in *) a->ifa_addr;
    found = inet_ntop(AF_INET, &sin->sin_addr, buffer, (socklen_t) buffer_size) != NULL;
  }
  freeifaddrs(list);
  return found;
}

bool connectivity_is_wifi_connected(void)
{
  char ip[INET_ADDRSTRLEN];
  return connectivity_get_local_ipv4(ip, sizeof(ip));
}

/* Name of the Wi-Fi network Linux is connected to (NetworkManager), or "". */
void connectivity_current_ssid(char *out, size_t out_size)
{
  out[0] = '\0';
  FILE *p = popen("nmcli -t -f active,ssid dev wifi 2>/dev/null", "r");
  if (p == NULL) {
    return;
  }
  char line[160];
  while (fgets(line, sizeof(line), p) != NULL) {
    if (strncmp(line, "yes:", 4) == 0) {
      line[strcspn(line, "\r\n")] = '\0';
      snprintf(out, out_size, "%s", line + 4);
      break;
    }
  }
  pclose(p);
}

bool connectivity_is_time_valid(void)
{
  return time(NULL) > 1700000000;   /* Linux keeps the clock in sync itself */
}

void connectivity_apply_timezone(const char *timezone)
{
  /* Linux understands the IANA names (Europe/Amsterdam) directly. */
  if (timezone != NULL && timezone[0]) {
    setenv("TZ", timezone, 1);
  } else {
    unsetenv("TZ");
  }
  tzset();
  ESP_LOGI("connectivity", "Applied timezone '%s'", timezone ? timezone : "");
}

/* ---- messages (one demo message until the message service is ported) ----------- */

static bool s_demo_message_read;

esp_err_t message_service_get_snapshot(const char *device_id, app_message_snapshot_t *out_snapshot,
                                       uint32_t *out_unread_count, bool *out_has_important)
{
  (void) device_id;
  memset(out_snapshot, 0, sizeof(*out_snapshot));
  *out_unread_count = 0;
  *out_has_important = false;
  if (!s_demo || s_demo_message_read) {
    return ESP_OK;
  }
  out_snapshot->available = true;
  snprintf(out_snapshot->id, sizeof(out_snapshot->id), "demo-1");
  snprintf(out_snapshot->text, sizeof(out_snapshot->text),
           "Hello from the Raspberry Pi! This is the ESP32 clock running on Linux.");
  snprintf(out_snapshot->sender, sizeof(out_snapshot->sender), "Demo");
  snprintf(out_snapshot->meta, sizeof(out_snapshot->meta), "Just now");
  *out_unread_count = 1;
  return ESP_OK;
}

esp_err_t message_service_acknowledge_active(const char *device_id)
{
  (void) device_id;
  s_demo_message_read = true;
  return ESP_OK;
}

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
  snprintf(out, out_size, "http://%s.local/", s_hostname);
}

bool discovery_ip_url(char *out, size_t out_size)
{
  char ip[INET_ADDRSTRLEN];
  if (!connectivity_get_local_ipv4(ip, sizeof(ip))) return false;
  snprintf(out, out_size, "http://%s/", ip);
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
