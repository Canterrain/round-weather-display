#include "audio_alarm.h"
#include "audio_beep.h"
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "heap_diag.h"

#define MINIMP3_IMPLEMENTATION
#include "minimp3.h"

#define RADIO_STACK_SIZE 24576
#define RADIO_MAX_RETRIES     5
#define RADIO_RETRY_DELAY_MS  2000
#define MP3_BUF_SIZE     8192
#define MP3_REFILL_AT    4096
#define STREAM_RATE      44100   // must match SAMPLE_RATE in audio_beep.c

static StaticTask_t s_radio_tcb;
static StackType_t *s_radio_stack = NULL;

static const char *TAG = "audio_alarm";
static const char *NVS_NAMESPACE = "alarm";

// The station list lives in radio_stations.c (editable from the web page).
// Only the selected index is kept here (NVS key "station" in "alarm").

static volatile uint8_t s_station = 0;
static volatile uint32_t s_station_gen = 0;   // bumped on every change; the radio task reconnects

static alarm_config_t s_alarm = {
  .enabled = false,
  .hour = 7,
  .minute = 0,
  .type = ALARM_TYPE_BEEP,
};
static bool s_alarm_triggered = false;
static bool s_ringing = false;
static time_t s_snooze_until = 0;
static TaskHandle_t s_radio_task = NULL;
static TaskHandle_t s_beep_task = NULL;
static int s_last_triggered_minute = -1;
static uint8_t s_volume = 70;
static TaskHandle_t s_preview_task = NULL;

// Radio started from the UI (not by the alarm).
static volatile bool s_radio_manual = false;
static volatile radio_state_t s_radio_state = RADIO_STATE_OFF;
static TickType_t s_radio_exit_tick = 0;
static bool s_radio_exited_once = false;

// The radio task runs while the user wants it, or while a radio alarm rings.
// A beep alarm ringing does not keep it alive.
static bool radio_active(void) {
  return s_radio_manual || (s_ringing && s_alarm.type == ALARM_TYPE_RADIO);
}

static esp_err_t load_from_nvs(void) {
  nvs_handle_t nvs;
  esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READONLY, &nvs);
  if (err != ESP_OK) return err;

  uint8_t enabled = 0, hour = 7, minute = 0, type = 0;
  nvs_get_u8(nvs, "enabled", &enabled);
  nvs_get_u8(nvs, "hour", &hour);
  nvs_get_u8(nvs, "minute", &minute);
  nvs_get_u8(nvs, "type", &type);
  uint8_t station = 0;
  nvs_get_u8(nvs, "station", &station);
  uint8_t volume = s_volume;
  nvs_get_u8(nvs, "volume", &volume);
  nvs_close(nvs);
  s_station = station < radio_stations_count() ? station : 0;
  s_volume = volume > 100 ? 100 : volume;

  s_alarm.enabled = enabled;
  s_alarm.hour = hour;
  s_alarm.minute = minute;
  s_alarm.type = type;
  return ESP_OK;
}

static esp_err_t save_to_nvs(void) {
  nvs_handle_t nvs;
  ESP_ERROR_CHECK(nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs));
  ESP_ERROR_CHECK(nvs_set_u8(nvs, "enabled", s_alarm.enabled));
  ESP_ERROR_CHECK(nvs_set_u8(nvs, "hour", s_alarm.hour));
  ESP_ERROR_CHECK(nvs_set_u8(nvs, "minute", s_alarm.minute));
  ESP_ERROR_CHECK(nvs_set_u8(nvs, "type", s_alarm.type));
  ESP_ERROR_CHECK(nvs_commit(nvs));
  nvs_close(nvs);
  return ESP_OK;
}

void audio_alarm_set_volume(uint8_t volume, bool persist) {
  s_volume = volume > 100 ? 100 : volume;
  audio_beep_set_volume(s_volume);
  if (!persist) return;
  nvs_handle_t nvs;
  if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs) == ESP_OK) {   // not fatal if it fails
    if (nvs_set_u8(nvs, "volume", s_volume) == ESP_OK) nvs_commit(nvs);
    nvs_close(nvs);
  }
}

uint8_t audio_alarm_get_volume(void) {
  return s_volume;
}

static void preview_task(void *arg) {
  (void)arg;
  if (audio_beep_init() == ESP_OK) {
    audio_beep_play(880, 200);
    if (!s_ringing) audio_beep_deinit();   // the alarm may have started meanwhile
  }
  s_preview_task = NULL;
  vTaskDelete(NULL);
}

void audio_alarm_preview_volume(void) {
  if (s_ringing || s_beep_task || s_radio_task || s_preview_task) return;
  xTaskCreate(preview_task, "vol_preview", 4096, NULL, 4, &s_preview_task);
}

static void beep_task(void *arg) {
  (void)arg;
  // A manual radio session must release the codec first (it exits on its own).
  for (int i = 0; i < 100 && s_radio_task; i++) vTaskDelay(pdMS_TO_TICKS(20));
  audio_beep_init();
  audio_beep_set_volume(s_volume);
  while (s_ringing) {
    audio_beep_play(1000, 250);
    vTaskDelay(pdMS_TO_TICKS(150));
    if (!s_ringing) break;
    audio_beep_play(1200, 250);
    vTaskDelay(pdMS_TO_TICKS(400));
  }
  audio_beep_deinit();
  s_beep_task = NULL;
  vTaskDelete(NULL);
}

// A fresh HTTP client per connection: a station can switch between http and
// https, and a new handle avoids any stale transport state.
static esp_http_client_handle_t radio_connect(const char *url) {
  esp_http_client_config_t config = {
    .url = url,
    .timeout_ms = 5000,
    .crt_bundle_attach = esp_crt_bundle_attach,
  };
  esp_http_client_handle_t client = esp_http_client_init(&config);
  if (!client) {
    ESP_LOGE(TAG, "HTTP client init failed");
    return NULL;
  }
  for (int attempt = 0; attempt < 5; attempt++) {
    if (esp_http_client_open(client, 0) != ESP_OK) {
      ESP_LOGE(TAG, "Failed to open radio stream");
      break;
    }
    esp_http_client_fetch_headers(client);
    int status = esp_http_client_get_status_code(client);
    if (status == 200) return client;
    if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308) {
      esp_http_client_set_redirection(client);
      esp_http_client_close(client);
      continue;
    }
    ESP_LOGE(TAG, "Unexpected HTTP status %d", status);
    break;
  }
  esp_http_client_close(client);
  esp_http_client_cleanup(client);
  return NULL;
}

static void *psram_alloc(size_t size) {
  void *p = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  return p != NULL ? p : malloc(size);
}

static void radio_task(void *arg) {
  (void)arg;

  // Decoder state and buffers go to PSRAM: ~19 KB that would otherwise come out
  // of the internal RAM the I2S DMA buffers and TLS need (the task stack is
  // already in PSRAM). Falls back to the normal heap if PSRAM is unavailable.
  mp3dec_t *dec = psram_alloc(sizeof(mp3dec_t));
  uint8_t *mp3_buf = psram_alloc(MP3_BUF_SIZE);
  int16_t *pcm = psram_alloc(MINIMP3_MAX_SAMPLES_PER_FRAME * sizeof(int16_t));
  if (!dec || !mp3_buf || !pcm) {
    ESP_LOGE(TAG, "Failed to allocate radio resources");
    s_radio_manual = false;
    s_radio_state = RADIO_STATE_FAILED;
    s_radio_exit_tick = xTaskGetTickCount();
    s_radio_exited_once = true;
    free(dec); free(mp3_buf); free(pcm);
    s_radio_task = NULL;
    vTaskDelete(NULL);
    return;
  }

  int cur_rate = STREAM_RATE;
  int failures = 0;
  bool gave_up = false;
  bool audio_failed = false;

  while (radio_active()) {
    s_radio_state = RADIO_STATE_CONNECTING;
    const uint32_t gen = s_station_gen;                       // read before the index (see audio_radio_set_station)
    // A copy: the list can be replaced from the web page while we play.
    radio_station_t station;
    if (!radio_stations_get(s_station, &station)) {
      ESP_LOGE(TAG, "No radio station configured");
      gave_up = true;   // a radio alarm falls back to the beep
      break;
    }
    ESP_LOGI(TAG, "Station: %s", station.name);

    // Audio output first, then the stream. The I2S DMA buffers need ~16 KB of
    // internal RAM; once the stream is connected, the station's initial burst
    // lands in Wi-Fi/lwIP receive buffers in that same RAM before we read it,
    // and the I2S allocation then fails (seen: DMA free 28 KB -> 4 KB within
    // the allocation). Already open on a reconnect, then this returns at once.
    if (audio_beep_init() != ESP_OK) {
      // Without this check the radio "played" into a closed codec: silent, but
      // reported as playing.
      ESP_LOGE(TAG, "Audio output unavailable");
      heap_diag("radio audio init failed");
      audio_failed = true;
      if (++failures >= RADIO_MAX_RETRIES) { gave_up = true; break; }
      vTaskDelay(pdMS_TO_TICKS(RADIO_RETRY_DELAY_MS));
      continue;
    }
    heap_diag("radio audio up");

    esp_http_client_handle_t client = radio_connect(station.url);
    if (!client) {
      if (++failures >= RADIO_MAX_RETRIES) { gave_up = true; break; }
      ESP_LOGW(TAG, "Retry %d/%d", failures, RADIO_MAX_RETRIES);
      vTaskDelay(pdMS_TO_TICKS(RADIO_RETRY_DELAY_MS));
      continue;
    }
    audio_beep_set_volume(s_volume);
    mp3dec_init(dec);
    int mp3_buf_len = 0;
    bool got_audio = false;

    while (radio_active() && gen == s_station_gen) {
      if (mp3_buf_len < MP3_REFILL_AT) {
        int n = esp_http_client_read(client, (char *)(mp3_buf + mp3_buf_len),
                                     MP3_BUF_SIZE - mp3_buf_len);
        if (n <= 0) { ESP_LOGW(TAG, "stream read returned %d", n); break; }
        mp3_buf_len += n;
      }

      mp3dec_frame_info_t info;
      int samples = mp3dec_decode_frame(dec, mp3_buf, mp3_buf_len, pcm, &info);
      int consumed = info.frame_bytes;

      if (samples > 0) {
        got_audio = true;
        if (radio_active()) s_radio_state = RADIO_STATE_PLAYING;
        if (info.hz != cur_rate) {
          if (audio_beep_set_format(info.hz, 2) == ESP_OK) cur_rate = info.hz;
        }
        int ch = info.channels;
        if (ch == 1) {
          for (int i = samples - 1; i >= 0; i--) {
            pcm[2 * i] = pcm[2 * i + 1] = pcm[i];
          }
          ch = 2;
        }
        audio_beep_write_pcm(pcm, (size_t)samples * ch * sizeof(int16_t));
      }

      if (consumed > 0 && consumed <= mp3_buf_len) {
        memmove(mp3_buf, mp3_buf + consumed, mp3_buf_len - consumed);
        mp3_buf_len -= consumed;
      } else if (consumed == 0 && mp3_buf_len >= MP3_REFILL_AT) {
        ESP_LOGW(TAG, "no MP3 frame in %d bytes, resyncing", mp3_buf_len);
        mp3_buf_len = 0;
      }

      vTaskDelay(1);
    }

    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    if (!radio_active()) break;
    if (gen != s_station_gen) {   // user picked another station: reconnect, no failure counted
      failures = 0;
      continue;
    }

    failures = got_audio ? 1 : failures + 1;
    if (failures >= RADIO_MAX_RETRIES) { gave_up = true; break; }
    ESP_LOGW(TAG, "Stream lost, reconnecting (%d/%d)", failures, RADIO_MAX_RETRIES);
    vTaskDelay(pdMS_TO_TICKS(RADIO_RETRY_DELAY_MS));
  }

  if (gave_up) ESP_LOGE(TAG, "Radio failed");
  if (gave_up && s_ringing && s_alarm.type == ALARM_TYPE_RADIO) {
    ESP_LOGE(TAG, "Falling back to beep");
    if (audio_beep_init() == ESP_OK) {
      audio_beep_set_volume(s_volume);
      if (cur_rate != STREAM_RATE && audio_beep_set_format(STREAM_RATE, 2) == ESP_OK) {
        cur_rate = STREAM_RATE;
      }
      while (s_ringing) {
        audio_beep_play(1000, 250);
        vTaskDelay(pdMS_TO_TICKS(150));
        if (!s_ringing) break;
        audio_beep_play(1200, 250);
        vTaskDelay(pdMS_TO_TICKS(400));
      }
    }
  }

  free(dec);
  free(mp3_buf);
  free(pcm);
  audio_beep_deinit();
  if (gave_up) s_radio_manual = false;   // the UI shows "failed", not "playing"
  s_radio_state = !gave_up ? RADIO_STATE_OFF
                : (audio_failed ? RADIO_STATE_AUDIO_FAILED : RADIO_STATE_FAILED);
  s_radio_exit_tick = xTaskGetTickCount();
  s_radio_exited_once = true;
  s_radio_task = NULL;
  vTaskDelete(NULL);
}

// Creates the radio task (stack in PSRAM, reused). The task control block is
// static, so it must not be reused before the idle task has freed the previous
// task; wait out a short guard time after the last exit.
static bool launch_radio_task(bool may_wait) {
  if (s_radio_task) return true;   // already running (e.g. radio alarm taking over a manual session)

  if (s_radio_exited_once) {
    TickType_t since = xTaskGetTickCount() - s_radio_exit_tick;
    if (since < pdMS_TO_TICKS(300)) {
      if (!may_wait) return false;
      vTaskDelay(pdMS_TO_TICKS(300) - since);
    }
  }
  if (!s_radio_stack) {
    s_radio_stack = heap_caps_malloc(RADIO_STACK_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  }
  if (!s_radio_stack) {
    ESP_LOGE(TAG, "No PSRAM for radio stack");
    return false;
  }
  s_radio_task = xTaskCreateStatic(radio_task, "radio", RADIO_STACK_SIZE,
                                   NULL, 5, s_radio_stack, &s_radio_tcb);
  return s_radio_task != NULL;
}

size_t audio_radio_station_count(void) {
  return radio_stations_count();
}

bool audio_radio_station(size_t index, radio_station_t *out) {
  return radio_stations_get(index, out);
}

static void save_station_index(uint8_t index) {
  nvs_handle_t nvs;   // best effort; a failed save must not break playback
  if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs) == ESP_OK) {
    if (nvs_set_u8(nvs, "station", index) == ESP_OK) nvs_commit(nvs);
    nvs_close(nvs);
  }
}

size_t audio_radio_get_station(void) {
  return s_station;
}

esp_err_t audio_radio_set_station(size_t index) {
  if (index >= radio_stations_count()) return ESP_ERR_INVALID_ARG;
  if (index == s_station) return ESP_OK;
  s_station = (uint8_t) index;   // index first, then the generation: the task reads them in the other order
  s_station_gen++;
  save_station_index((uint8_t) index);
  return ESP_OK;
}

void audio_radio_stations_changed(const char *previous_url) {
  if (radio_stations_count() == 0) {
    s_station = 0;
    s_station_gen++;
    audio_radio_stop();   // nothing left to play; a ringing radio alarm gives up and beeps
    return;
  }
  int found = radio_stations_find_url(previous_url);
  uint8_t index = found >= 0 ? (uint8_t) found : 0;
  bool same_stream = found >= 0;
  s_station = index;
  if (!same_stream) s_station_gen++;   // the playing stream is gone: reconnect to the new selection
  save_station_index(index);
}

esp_err_t audio_radio_start(void) {
  if (radio_stations_count() == 0) return ESP_ERR_NOT_FOUND;
  if (s_radio_task || s_ringing) return ESP_ERR_INVALID_STATE;   // busy or the alarm owns the audio
  s_radio_manual = true;
  s_radio_state = RADIO_STATE_CONNECTING;
  if (!launch_radio_task(false)) {
    s_radio_manual = false;
    s_radio_state = RADIO_STATE_OFF;
    return ESP_ERR_INVALID_STATE;   // still shutting down: the caller can simply retry
  }
  return ESP_OK;
}

void audio_radio_stop(void) {
  s_radio_manual = false;   // the task notices within one frame and shuts down
  if (!s_ringing) s_radio_state = RADIO_STATE_OFF;
}

radio_state_t audio_radio_get_state(void) {
  return s_radio_state;
}

static void start_alarm_sound(void) {
  s_ringing = true;
  // The alarm takes over the audio from a manually started radio. For a radio
  // alarm the running task simply continues; for a beep alarm it shuts down and
  // beep_task waits for it.
  s_radio_manual = false;
  if (s_alarm.type == ALARM_TYPE_RADIO) {
    ESP_LOGI(TAG, "Radio start requested by: alarm");
    if (!launch_radio_task(true)) {
      ESP_LOGE(TAG, "Radio task failed to start");
    }
  } else {
    if (!s_beep_task) {
      xTaskCreate(beep_task, "beep", 4096, NULL, 5, &s_beep_task);
    }
  }
}

static void stop_alarm_sound(void) {
  s_ringing = false;
}

esp_err_t audio_alarm_init(void) {
  load_from_nvs();
  audio_beep_set_volume(s_volume);
  ESP_LOGI(TAG, "Alarm loaded: %02d:%02d %s %s",
           s_alarm.hour, s_alarm.minute,
           s_alarm.enabled ? "ON" : "OFF",
           s_alarm.type == ALARM_TYPE_RADIO ? "RADIO" : "BEEP");
  return ESP_OK;
}

esp_err_t audio_alarm_set(const alarm_config_t *config) {
  if (!config) return ESP_ERR_INVALID_ARG;
  s_alarm = *config;
  s_alarm_triggered = false;
  s_snooze_until = 0;
  s_last_triggered_minute = -1;
  return save_to_nvs();
}

esp_err_t audio_alarm_get(alarm_config_t *config) {
  if (!config) return ESP_ERR_INVALID_ARG;
  *config = s_alarm;
  return ESP_OK;
}

void audio_alarm_check(void) {
  if (!s_alarm.enabled) return;

  time_t now = time(NULL);
  if (now < 1704067200) return;

  struct tm tm;
  localtime_r(&now, &tm);
  int current_minute_key = tm.tm_hour * 60 + tm.tm_min;

  if (s_last_triggered_minute != -1 && s_last_triggered_minute != current_minute_key) {
    s_alarm_triggered = false;
    s_last_triggered_minute = -1;
  }

  if (s_snooze_until > 0) {
    if (now >= s_snooze_until) {
      s_snooze_until = 0;
      s_alarm_triggered = false;
      ESP_LOGI(TAG, "Snooze ended, ringing again");
      start_alarm_sound();
    }
    return;
  }

  if (s_alarm_triggered || s_ringing) return;

  if (tm.tm_hour == s_alarm.hour && tm.tm_min == s_alarm.minute) {
    s_alarm_triggered = true;
    s_last_triggered_minute = current_minute_key;
    ESP_LOGI(TAG, "Alarm triggered!");
    start_alarm_sound();
  }
}

void audio_alarm_stop(void) {
  ESP_LOGI(TAG, "Alarm stopped");
  s_snooze_until = 0;
  stop_alarm_sound();
}

void audio_alarm_snooze(void) {
  ESP_LOGI(TAG, "Snoozed for 10 minutes");
  s_snooze_until = time(NULL) + 10 * 60;
  s_alarm_triggered = false;
  stop_alarm_sound();
}

bool audio_alarm_is_ringing(void) {
  return s_ringing;
}
