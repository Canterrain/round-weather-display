#pragma once
/* Glue between the Linux main loop, the screen backends and the shared UI. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RWD_SCREEN_SIZE 800   /* the clock's round panel: 800 x 800 */

/* ---- general -------------------------------------------------------------- */
void platform_set_argv(char **argv);
void platform_set_log_level(char level);   /* 'E', 'W', 'I', 'D' */
uint32_t platform_millis(void);
void platform_request_quit(void);
bool platform_quit_requested(void);
/* Redraw the whole picture on the next frame (brightness changed, ...). */
void platform_request_redraw(void);
/* Releases the screen (DRM) before exit or restart. */
void platform_shutdown(void);

/* ---- pointer (mouse or touch), in clock coordinates 0..799 ------------------ */
void platform_pointer_update(int x, int y, bool pressed);
/* A mouse needs a visible cursor; a finger on a touch screen does not. */
void platform_pointer_is_mouse(bool mouse);

/* ---- round simulation (round_sim.c) ---------------------------------------- */
/* Layout of the clock on the output: with `mask` the 800x800 picture is cut
 * round and gets a bezel ring of `border` px, like the real clock. */
typedef struct {
  bool mask;
  int border;        /* bezel width in clock pixels (0 without mask) */
  int canvas;        /* RWD_SCREEN_SIZE + 2 * border */
  float scale;       /* output pixels per clock pixel */
  int out_w, out_h;  /* output (screen or window) size */
  int dst_x, dst_y;  /* top-left of the scaled canvas on the output */
  int dst_size;      /* canvas size on the output */
} round_layout_t;

/* Turns the picture (and the touch/mouse input with it) by 0/90/180/270 degrees
 * clockwise: the round Waveshare HDMI screen is mounted turned by 90. */
void round_set_rotation(int degrees);
int round_get_rotation(void);
void round_layout_init(round_layout_t *layout, bool mask, float scale, int out_w, int out_h);
/* Draws the clock frame `fb` (800x800 XRGB8888) onto `out` (XRGB8888, stride
 * in pixels) using `layout`; `brightness` 0..100 dims only the screen part. */
void round_compose(const round_layout_t *layout, const uint32_t *fb, int brightness,
                   uint32_t *out, int out_stride);
/* Output pixel -> clock pixel. Returns false when outside the canvas. */
bool round_output_to_clock(const round_layout_t *layout, int ox, int oy, int *cx, int *cy);
/* Saves the composed canvas at 1:1 as a BMP file. */
bool round_save_bmp(const char *path, const uint32_t *fb, bool mask, int brightness);

/* ---- screen backends -------------------------------------------------------- */
typedef struct {
  const char *name;
  /* mask: <0 = automatic, 0 = off, 1 = on. scale <= 0 = automatic. */
  bool (*init)(int mask, float scale);
  void (*present)(const uint32_t *fb, int brightness);
  void (*poll)(void);
  void (*shutdown)(void);
} screen_backend_t;

#if RWD_WITH_SDL
extern const screen_backend_t g_backend_sdl;
#endif
#if RWD_WITH_DRM
extern const screen_backend_t g_backend_drm;
/* evdev input for the DRM backend */
void evdev_init(const round_layout_t *layout);
void evdev_poll(void);
void evdev_shutdown(void);
#endif

/* ---- demo data (--demo) and stand-ins (stubs.c) ------------------------------ */
#include "app_runtime.h"
#include "device_config.h"
void demo_config_fill(device_config_t *config);
void demo_runtime_fill(const device_config_t *config, app_runtime_state_t *runtime);
void connectivity_current_ssid(char *out, size_t out_size);
/* Joins the Wi-Fi network in `config` if it was changed on the clock (connectivity_linux.c). */
void connectivity_linux_apply_wifi(const device_config_t *config);
/* ALSA device for sound, e.g. "plughw:CARD=Device,DEV=0"; empty = automatic (audio_beep_linux.c). */
void audio_beep_linux_set_device(const char *device);
