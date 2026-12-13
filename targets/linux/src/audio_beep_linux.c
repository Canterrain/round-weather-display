/* audio_beep.h on ALSA: the same API as targets/esp32-p4/main/audio_beep.c
 * (ES8311 codec over I2S), so audio_alarm.c (alarm, radio, MP3 decoding)
 * runs unchanged. Output goes to:
 *   --audio DEVICE / $RWD_AUDIO_DEVICE   when given (e.g. plughw:CARD=Device,DEV=0)
 *   else the first USB sound card        (a USB-to-jack adapter)
 *   else "default"                       (HDMI, or an I2S amp set up in config.txt)
 */
#include <alsa/asoundlib.h>
#include <math.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audio_beep.h"
#include "esp_log.h"

static const char *TAG = "audio_beep";

#define SAMPLE_RATE  44100   /* same as the ESP32: STREAM_RATE in audio_alarm.c */
#define AMPLITUDE    8000
#define LATENCY_US   200000  /* 0.2 s buffer: smooth, still quick to stop */
#define VOLUME_DB_RANGE 50.0f

static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static snd_pcm_t *s_pcm;
static int s_rate = SAMPLE_RATE;
static int s_channels = 2;
static uint8_t s_volume = 70;
static int32_t s_gain_q15 = 32767;   /* volume as a factor, 1.0 = 32768 */
static char s_device[128];

/* The ES8311 volume is roughly logarithmic; 100 = full, 0 = silent. */
static void update_gain(void)
{
  if (s_volume == 0) {
    s_gain_q15 = 0;
    return;
  }
  float db = ((float) s_volume - 100.0f) * (VOLUME_DB_RANGE / 100.0f);
  float gain = powf(10.0f, db / 20.0f);
  s_gain_q15 = (int32_t) lroundf(gain * 32768.0f);
}

void audio_beep_linux_set_device(const char *device)
{
  snprintf(s_device, sizeof(s_device), "%s", device != NULL ? device : "");
}

/* First card whose driver is USB-Audio, from /proc/asound/cards. */
static bool find_usb_card(char *out, size_t size)
{
  FILE *f = fopen("/proc/asound/cards", "r");
  if (f == NULL) return false;
  char line[256];
  bool found = false;
  while (!found && fgets(line, sizeof(line), f) != NULL) {
    int index;
    char id[64];
    /* " 2 [Device         ]: USB-Audio - USB Audio Device" */
    if (sscanf(line, " %d [%63[^] ] ]: ", &index, id) == 2 && strstr(line, "USB-Audio") != NULL) {
      snprintf(out, size, "plughw:CARD=%s,DEV=0", id);
      found = true;
    }
  }
  fclose(f);
  return found;
}

static const char *pick_device(void)
{
  static char chosen[128];
  if (s_device[0]) return s_device;
  const char *env = getenv("RWD_AUDIO_DEVICE");
  if (env != NULL && env[0]) return env;
  if (find_usb_card(chosen, sizeof(chosen))) return chosen;
  return "default";
}

static esp_err_t open_locked(void)
{
  const char *device = pick_device();
  int err = snd_pcm_open(&s_pcm, device, SND_PCM_STREAM_PLAYBACK, 0);
  if (err < 0) {
    ESP_LOGE(TAG, "Cannot open audio device '%s': %s", device, snd_strerror(err));
    s_pcm = NULL;
    return ESP_FAIL;
  }
  err = snd_pcm_set_params(s_pcm, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED,
                           (unsigned) s_channels, (unsigned) s_rate, 1 /* resample */, LATENCY_US);
  if (err < 0) {
    ESP_LOGE(TAG, "Audio device '%s' rejects %d Hz / %d ch: %s", device, s_rate, s_channels,
             snd_strerror(err));
    snd_pcm_close(s_pcm);
    s_pcm = NULL;
    return ESP_FAIL;
  }
  ESP_LOGI(TAG, "Audio on '%s' (%d Hz, %d ch)", device, s_rate, s_channels);
  return ESP_OK;
}

esp_err_t audio_beep_init(void)
{
  pthread_mutex_lock(&s_lock);
  esp_err_t err = ESP_OK;
  if (s_pcm == NULL) {
    s_rate = SAMPLE_RATE;
    s_channels = 2;
    err = open_locked();
  }
  pthread_mutex_unlock(&s_lock);
  return err;
}

esp_err_t audio_beep_set_format(int sample_rate, int channels)
{
  pthread_mutex_lock(&s_lock);
  if (s_pcm == NULL) {
    pthread_mutex_unlock(&s_lock);
    return ESP_FAIL;
  }
  esp_err_t err = ESP_OK;
  if (sample_rate != s_rate || channels != s_channels) {
    snd_pcm_drain(s_pcm);
    snd_pcm_close(s_pcm);
    s_pcm = NULL;
    s_rate = sample_rate;
    s_channels = channels;
    err = open_locked();
  }
  pthread_mutex_unlock(&s_lock);
  return err;
}

/* Writes interleaved frames, recovering from underruns (a slow stream). */
static void write_frames_locked(const int16_t *pcm, snd_pcm_uframes_t frames)
{
  while (frames > 0 && s_pcm != NULL) {
    snd_pcm_sframes_t n = snd_pcm_writei(s_pcm, pcm, frames);
    if (n < 0) {
      n = snd_pcm_recover(s_pcm, (int) n, 1);
      if (n < 0) {
        static int errors;
        if (errors++ < 10) ESP_LOGE(TAG, "Audio write failed: %s", snd_strerror((int) n));
        return;
      }
      continue;
    }
    pcm += (size_t) n * (size_t) s_channels;
    frames -= (snd_pcm_uframes_t) n;
  }
}

void audio_beep_write_pcm(const int16_t *pcm, size_t bytes)
{
  if (pcm == NULL || bytes == 0) return;
  pthread_mutex_lock(&s_lock);
  if (s_pcm != NULL) {
    size_t samples = bytes / sizeof(int16_t);
    int16_t scaled[4096];
    const int32_t gain = s_gain_q15;
    while (samples > 0) {
      size_t n = samples < 4096 ? samples : 4096;
      n -= n % (size_t) s_channels;
      if (n == 0) break;
      for (size_t i = 0; i < n; ++i) {
        scaled[i] = (int16_t) (((int32_t) pcm[i] * gain) >> 15);
      }
      write_frames_locked(scaled, n / (size_t) s_channels);
      pcm += n;
      samples -= n;
    }
  }
  pthread_mutex_unlock(&s_lock);
}

void audio_beep_play(int frequency_hz, int duration_ms)
{
  const int rate = s_rate, channels = s_channels;
  size_t frames_total = (size_t) rate * (size_t) duration_ms / 1000;
  enum { CHUNK = 256 };
  int16_t buffer[CHUNK * 2];
  static float phase;
  const float step = (float) frequency_hz * 2.0f * (float) M_PI / (float) rate;
  while (frames_total > 0) {
    size_t n = frames_total < CHUNK ? frames_total : CHUNK;
    for (size_t i = 0; i < n; ++i) {
      int16_t sample = (int16_t) (sinf(phase) * AMPLITUDE);
      for (int c = 0; c < channels && c < 2; ++c) buffer[i * (size_t) channels + (size_t) c] = sample;
      phase += step;
      if (phase > 2.0f * (float) M_PI) phase -= 2.0f * (float) M_PI;
    }
    audio_beep_write_pcm(buffer, n * (size_t) channels * sizeof(int16_t));
    frames_total -= n;
  }
}

void audio_beep_set_volume(uint8_t volume)
{
  pthread_mutex_lock(&s_lock);
  s_volume = volume > 100 ? 100 : volume;
  update_gain();
  pthread_mutex_unlock(&s_lock);
}

/* Lets what is buffered play out, then releases the device (amp off on the ESP32). */
void audio_beep_deinit(void)
{
  pthread_mutex_lock(&s_lock);
  if (s_pcm != NULL) {
    snd_pcm_drain(s_pcm);
    snd_pcm_close(s_pcm);
    s_pcm = NULL;
  }
  pthread_mutex_unlock(&s_lock);
}
