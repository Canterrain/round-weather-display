/* Round Weather Clock for Linux (Raspberry Pi or PC).
 *
 * Runs the ESP32-P4 clock UI (targets/esp32-p4/main/app_ui*.c) unchanged.
 * This file does what main.c + the Waveshare BSP do on the ESP32: load the
 * settings, start LVGL with a screen and a pointer, show the clock and update
 * it once a second. See README.md for the options. */
#include <getopt.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "app_ui.h"
#include "app_ui_alarm.h"
#include "app_ui_device.h"
#include "audio_alarm.h"
#include "bsp/esp32_p4_wifi6_touch_lcd_xc.h"
#include "bsp_shims.h"
#include "connectivity.h"
#include "device_config.h"
#include "device_discovery.h"
#include "esp_log.h"
#include "i18n.h"
#include "lvgl.h"
#include "message_service.h"
#include "nvs_flash.h"
#include "radio_stations.h"
#include "radio_web.h"
#include "settings_web.h"

#include "platform.h"
#include "weather_service.h"

static const char *TAG = "main";

static const screen_backend_t *s_backend;
static uint32_t s_fb[RWD_SCREEN_SIZE * RWD_SCREEN_SIZE];
static volatile sig_atomic_t s_quit;
static bool s_redraw;
static bool s_shut_down;

static device_config_t s_config;
static bool s_demo = false;
static bool s_popup_visible;

static int s_pointer_x = RWD_SCREEN_SIZE / 2, s_pointer_y = RWD_SCREEN_SIZE / 2;
static bool s_pointer_pressed;
static bool s_pointer_is_mouse;
static lv_indev_t *s_indev;
static lv_obj_t *s_cursor;

/* ---- platform.h ------------------------------------------------------------ */

void platform_request_quit(void) { s_quit = 1; }
bool platform_quit_requested(void) { return s_quit != 0; }
void platform_request_redraw(void) { s_redraw = true; }

void platform_shutdown(void)
{
  if (s_shut_down) return;
  s_shut_down = true;
  if (s_backend != NULL && s_backend->shutdown != NULL) {
    s_backend->shutdown();
  }
}

void platform_pointer_update(int x, int y, bool pressed)
{
  s_pointer_x = x;
  s_pointer_y = y;
  s_pointer_pressed = pressed;
}

static void create_cursor(void)
{
  if (s_cursor != NULL || s_indev == NULL) return;
  s_cursor = lv_obj_create(lv_layer_sys());
  lv_obj_remove_style_all(s_cursor);
  lv_obj_set_size(s_cursor, 18, 18);
  lv_obj_set_style_radius(s_cursor, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_bg_color(s_cursor, lv_color_white(), 0);
  lv_obj_set_style_bg_opa(s_cursor, LV_OPA_70, 0);
  lv_obj_set_style_border_color(s_cursor, lv_color_black(), 0);
  lv_obj_set_style_border_width(s_cursor, 2, 0);
  lv_obj_set_clickable(s_cursor, false);
  lv_indev_set_cursor(s_indev, s_cursor);
}

void platform_pointer_is_mouse(bool mouse)
{
  s_pointer_is_mouse = mouse;
}

/* ---- LVGL glue ----------------------------------------------------------------- */

static void flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map)
{
  (void) area;
  (void) px_map;
  if (lv_display_flush_is_last(disp)) {
    s_backend->present(s_fb, bsp_display_brightness_get());
  }
  lv_display_flush_ready(disp);
}

static void pointer_read_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
  (void) indev;
  data->point.x = s_pointer_x;
  data->point.y = s_pointer_y;
  data->state = s_pointer_pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

/* Same as ui_heartbeat_task in targets/esp32-p4/main/main.c. Runs inside
 * lv_timer_handler(), so the display lock is already held. */
static void heartbeat_cb(lv_timer_t *timer)
{
  (void) timer;
  static uint32_t uptime_seconds;
  static app_runtime_state_t runtime;
  uptime_seconds += 1;

  if (s_demo) {
    demo_runtime_fill(&s_config, &runtime);
  } else {
    weather_service_snapshot(&runtime);
  }
  message_service_get_snapshot(s_config.device_id, &runtime.message,
                               &runtime.unread_message_count, &runtime.has_important_message);
  app_ui_update_runtime(&s_config, &runtime, uptime_seconds);

  bool ringing = audio_alarm_is_ringing();
  if (ringing && !s_popup_visible) {
    show_alarm_ring_popup();
    s_popup_visible = true;
  } else if (!ringing && s_popup_visible) {
    hide_alarm_ring_popup();
    s_popup_visible = false;
  }
  update_reset_countdown(device_reset_button_poll());

  audio_alarm_check();   /* starts the alarm at its minute, ends snooze */
}

/* ---- options ---------------------------------------------------------------------- */

static void usage(const char *argv0)
{
  printf(
    "Usage: %s [options]\n"
    "  --backend sdl|drm   sdl: window on a desktop (PC, or Pi with a desktop)\n"
    "                      drm: full screen without desktop (Pi OS Lite)\n"
    "                      default: sdl when a desktop is running, else drm\n"
    "  --sim / --no-sim    round mask + bezel on/off (default: on, except on the\n"
    "                      real 800x800 round screen with drm)\n"
    "  --scale X           size of the clock on screen; 1 = one pixel per pixel,\n"
    "                      0.5 = half size (to match the real 8.6 cm round screen)\n"
    "  --rotate DEG        turn the picture 0, 90, 180 or 270 degrees clockwise\n"
    "                      (the round Waveshare HDMI screen needs 90)\n"
    "  --demo              made-up weather and a message instead of Open-Meteo\n"
    "  --audio DEVICE      ALSA device for alarm and radio, e.g. plughw:CARD=Device,DEV=0\n"
    "                      (default: the first USB sound card, else 'default')\n"
    "  --data-dir DIR      where settings are kept (default ~/.local/share/round-weather-clock)\n"
    "  --snapshot FILE     save a screenshot (.bmp) after --snapshot-after ms and quit\n"
    "  --snapshot-after MS default 3000\n"
    "  -v                  more logging\n"
    "  --version           print the version\n"
    "In the sdl window: + / - resize, S screenshot, Q or Esc quit.\n",
    argv0);
}

static const screen_backend_t *pick_backend(const char *name)
{
#if RWD_WITH_SDL
  if (name != NULL && strcmp(name, "sdl") == 0) return &g_backend_sdl;
#endif
#if RWD_WITH_DRM
  if (name != NULL && strcmp(name, "drm") == 0) return &g_backend_drm;
#endif
  if (name != NULL) return NULL;
#if RWD_WITH_SDL
  if (getenv("DISPLAY") != NULL || getenv("WAYLAND_DISPLAY") != NULL) return &g_backend_sdl;
#endif
#if RWD_WITH_DRM
  return &g_backend_drm;
#elif RWD_WITH_SDL
  return &g_backend_sdl;
#else
  return NULL;
#endif
}

static void on_signal(int sig)
{
  (void) sig;
  s_quit = 1;
}

int main(int argc, char **argv)
{
  platform_set_argv(argv);

  const char *backend_name = NULL;
  const char *snapshot_path = NULL;
  uint32_t snapshot_after_ms = 3000;
  int mask = -1;
  float scale = 0.0f;

  static const struct option options[] = {
    { "backend", required_argument, NULL, 'b' },
    { "sim", no_argument, NULL, 'm' },
    { "no-sim", no_argument, NULL, 'M' },
    { "scale", required_argument, NULL, 's' },
    { "demo", no_argument, NULL, 'D' },
    { "rotate", required_argument, NULL, 'r' },
    { "data-dir", required_argument, NULL, 'd' },
    { "audio", required_argument, NULL, 'A' },
    { "snapshot", required_argument, NULL, 'p' },
    { "snapshot-after", required_argument, NULL, 'a' },
    { "help", no_argument, NULL, 'h' },
    { "version", no_argument, NULL, 'V' },
    { 0, 0, 0, 0 },
  };
  int opt;
  while ((opt = getopt_long(argc, argv, "vh", options, NULL)) != -1) {
    switch (opt) {
      case 'b': backend_name = optarg; break;
      case 'm': mask = 1; break;
      case 'M': mask = 0; break;
      case 's': scale = strtof(optarg, NULL); break;
      case 'D': s_demo = true; break;
      case 'r': round_set_rotation(atoi(optarg)); break;
      case 'd': setenv("RWD_DATA_DIR", optarg, 1); break;
      case 'A': audio_beep_linux_set_device(optarg); break;
      case 'p': snapshot_path = optarg; break;
      case 'a': snapshot_after_ms = (uint32_t) strtoul(optarg, NULL, 10); break;
      case 'v': platform_set_log_level('D'); break;
      case 'h': usage(argv[0]); return 0;
      case 'V': printf("round-weather-clock %s\n", RWD_VERSION); return 0;
      default: usage(argv[0]); return 2;
    }
  }

  s_backend = pick_backend(backend_name);
  if (s_backend == NULL) {
    fprintf(stderr, "Unknown or unavailable backend '%s'\n", backend_name ? backend_name : "");
    return 2;
  }

  signal(SIGINT, on_signal);
  signal(SIGTERM, on_signal);

  /* Settings, like app_main on the ESP32. */
  ESP_ERROR_CHECK(nvs_flash_init());
  ESP_ERROR_CHECK(device_config_load_or_init(&s_config));
  if (s_demo) {
    demo_config_fill(&s_config);
  } else {
    /* Linux joins the network itself (step 3 adds Wi-Fi setup through
     * NetworkManager), so the clock never has to ask for a Wi-Fi profile. */
    s_config.wifi_ready = true;
    if (s_config.wifi_ssid[0] == '\0') {
      connectivity_current_ssid(s_config.wifi_ssid, sizeof(s_config.wifi_ssid));
    }
  }
  i18n_set_language_code(s_config.language);
  connectivity_apply_timezone(s_config.timezone);
  if (radio_stations_init() != ESP_OK) {   /* before audio_alarm_init, as on the ESP32 */
    ESP_LOGW(TAG, "Radio stations could not be loaded");
  }
  audio_alarm_init();

  /* LVGL with one 800x800 frame that the backend shows after each refresh. */
  lv_init();
  lv_tick_set_cb(platform_millis);
  if (!s_backend->init(mask, scale)) {
    platform_shutdown();
    return 1;
  }
  lv_display_t *disp = lv_display_create(RWD_SCREEN_SIZE, RWD_SCREEN_SIZE);
  lv_display_set_color_format(disp, LV_COLOR_FORMAT_XRGB8888);
  lv_display_set_buffers(disp, s_fb, NULL, sizeof(s_fb), LV_DISPLAY_RENDER_MODE_DIRECT);
  lv_display_set_flush_cb(disp, flush_cb);

  s_indev = lv_indev_create();
  lv_indev_set_type(s_indev, LV_INDEV_TYPE_POINTER);
  lv_indev_set_read_cb(s_indev, pointer_read_cb);

  if (!s_demo) {
    connectivity_linux_apply_wifi(&s_config);
    weather_service_start(&s_config);
  }

  /* Web page (Messages / Settings / Radio tabs) and messaging between clocks,
   * as on the ESP32: message_service starts the server, the others add pages. */
  if (message_service_init(&s_config) == ESP_OK) {
    if (radio_web_register(message_service_http_server()) != ESP_OK) {
      ESP_LOGW(TAG, "Radio web API could not be registered");
    }
    if (settings_web_register(message_service_http_server(), &s_config) != ESP_OK) {
      ESP_LOGW(TAG, "Settings web API could not be registered");
    }
  } else {
    ESP_LOGW(TAG, "Web page and messaging could not be started");
  }

  bsp_display_lock(0);
  ESP_ERROR_CHECK(app_ui_show_boot_screen(&s_config, true));
  lv_timer_create(heartbeat_cb, 1000, NULL);
  bsp_display_unlock();
  bsp_display_backlight_on();
  ESP_LOGI(TAG, "Clock %s running (%s%s)", RWD_VERSION, s_backend->name, s_demo ? ", demo data" : "");

  uint32_t start_ms = platform_millis();
  while (!s_quit) {
    s_backend->poll();

    bsp_display_lock(0);
    if (s_pointer_is_mouse && s_cursor == NULL) {
      create_cursor();
    }
    if (s_redraw) {
      s_redraw = false;
      lv_obj_invalidate(lv_screen_active());
    }
    uint32_t idle_ms = lv_timer_handler();
    if (snapshot_path != NULL && platform_millis() - start_ms >= snapshot_after_ms) {
      lv_refr_now(disp);
      bool ok = round_save_bmp(snapshot_path, s_fb, mask != 0, bsp_display_brightness_get());
      fprintf(stderr, "%s %s\n", ok ? "Saved" : "Could not save", snapshot_path);
      s_quit = 1;
    }
    bsp_display_unlock();

    if (idle_ms > 10) idle_ms = 10;
    if (idle_ms == 0) idle_ms = 1;
    usleep(idle_ms * 1000);
  }

  platform_shutdown();
  return 0;
}
