/* Touch screens and mice via /dev/input/event* (DRM backend only).
 * A touch screen reports absolute positions on the whole output; a mouse moves
 * a cursor. Both end up as the same pointer in clock coordinates, so a click
 * is a tap and dragging with the button down is a swipe.
 * Devices plugged in later are picked up within a few seconds. */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "platform.h"

#define MAX_DEVICES 16
#define RESCAN_MS 3000
#define BIT_IS_SET(bits, n) (((bits)[(n) / (8 * sizeof(long))] >> ((n) % (8 * sizeof(long)))) & 1UL)

typedef struct {
  int fd;
  char path[64];
  bool absolute;
  struct input_absinfo ax, ay;
  int abs_code_x, abs_code_y;
  int raw_x, raw_y;
} input_dev_t;

static input_dev_t s_devs[MAX_DEVICES];
static int s_dev_count;
static const round_layout_t *s_layout;
static float s_cursor_x = RWD_SCREEN_SIZE / 2.0f, s_cursor_y = RWD_SCREEN_SIZE / 2.0f;
static bool s_pressed;
static uint32_t s_last_scan;

static bool already_open(const char *path)
{
  for (int i = 0; i < s_dev_count; ++i) {
    if (strcmp(s_devs[i].path, path) == 0) return true;
  }
  return false;
}

static void try_open(const char *path)
{
  if (s_dev_count >= MAX_DEVICES || already_open(path)) {
    return;
  }
  int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
  if (fd < 0) {
    return;
  }
  unsigned long ev[(EV_MAX + 1) / (8 * sizeof(long)) + 1] = {0};
  unsigned long keys[(KEY_MAX + 1) / (8 * sizeof(long)) + 1] = {0};
  unsigned long abs[(ABS_MAX + 1) / (8 * sizeof(long)) + 1] = {0};
  unsigned long rel[(REL_MAX + 1) / (8 * sizeof(long)) + 1] = {0};
  ioctl(fd, EVIOCGBIT(0, sizeof(ev)), ev);
  ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keys)), keys);
  ioctl(fd, EVIOCGBIT(EV_ABS, sizeof(abs)), abs);
  ioctl(fd, EVIOCGBIT(EV_REL, sizeof(rel)), rel);

  input_dev_t d = { .fd = fd };
  snprintf(d.path, sizeof(d.path), "%s", path);
  bool has_button = BIT_IS_SET(keys, BTN_TOUCH) || BIT_IS_SET(keys, BTN_LEFT);

  if (BIT_IS_SET(ev, EV_ABS) && has_button
      && (BIT_IS_SET(abs, ABS_MT_POSITION_X) || BIT_IS_SET(abs, ABS_X))) {
    d.absolute = true;
    d.abs_code_x = BIT_IS_SET(abs, ABS_MT_POSITION_X) ? ABS_MT_POSITION_X : ABS_X;
    d.abs_code_y = BIT_IS_SET(abs, ABS_MT_POSITION_Y) ? ABS_MT_POSITION_Y : ABS_Y;
    ioctl(fd, EVIOCGABS(d.abs_code_x), &d.ax);
    ioctl(fd, EVIOCGABS(d.abs_code_y), &d.ay);
  } else if (BIT_IS_SET(ev, EV_REL) && BIT_IS_SET(rel, REL_X) && BIT_IS_SET(keys, BTN_LEFT)) {
    d.absolute = false;
    platform_pointer_is_mouse(true);
  } else {
    close(fd);
    return;
  }

  char name[128] = "?";
  ioctl(fd, EVIOCGNAME(sizeof(name)), name);
  fprintf(stderr, "Input: %s \"%s\" (%s)\n", path, name, d.absolute ? "touch" : "mouse");
  s_devs[s_dev_count++] = d;
}

static void scan(void)
{
  DIR *dir = opendir("/dev/input");
  if (dir == NULL) {
    return;
  }
  struct dirent *e;
  while ((e = readdir(dir)) != NULL) {
    if (strncmp(e->d_name, "event", 5) == 0) {
      char path[sizeof(((input_dev_t *) 0)->path)];
      snprintf(path, sizeof(path), "/dev/input/%.40s", e->d_name);
      try_open(path);
    }
  }
  closedir(dir);
  s_last_scan = platform_millis();
}

void evdev_init(const round_layout_t *layout)
{
  s_layout = layout;
  scan();
  if (s_dev_count == 0) {
    fprintf(stderr, "Input: no touch screen or mouse found yet (needs the 'input' group)\n");
  }
}

static float map_abs(int raw, const struct input_absinfo *info, int out_size)
{
  int range = info->maximum - info->minimum;
  if (range <= 0) return 0;
  return (float) (raw - info->minimum) * (out_size - 1) / range;
}

static void report(void)
{
  int cx = (int) s_cursor_x, cy = (int) s_cursor_y;
  cx = cx < 0 ? 0 : (cx >= RWD_SCREEN_SIZE ? RWD_SCREEN_SIZE - 1 : cx);
  cy = cy < 0 ? 0 : (cy >= RWD_SCREEN_SIZE ? RWD_SCREEN_SIZE - 1 : cy);
  platform_pointer_update(cx, cy, s_pressed);
}

static void remove_dev(int i)
{
  fprintf(stderr, "Input: %s removed\n", s_devs[i].path);
  close(s_devs[i].fd);
  s_devs[i] = s_devs[--s_dev_count];
}

void evdev_poll(void)
{
  if (platform_millis() - s_last_scan > RESCAN_MS) {
    scan();
  }
  for (int i = 0; i < s_dev_count; ++i) {
    input_dev_t *d = &s_devs[i];
    struct input_event ev[32];
    ssize_t n;
    bool moved = false;
    while ((n = read(d->fd, ev, sizeof(ev))) > 0) {
      for (size_t k = 0; k < (size_t) n / sizeof(ev[0]); ++k) {
        const struct input_event *e = &ev[k];
        if (e->type == EV_KEY && (e->code == BTN_TOUCH || e->code == BTN_LEFT)) {
          s_pressed = e->value != 0;
          moved = true;
        } else if (e->type == EV_ABS && d->absolute) {
          if (e->code == d->abs_code_x) d->raw_x = e->value;
          if (e->code == d->abs_code_y) d->raw_y = e->value;
        } else if (e->type == EV_REL && !d->absolute) {
          /* Mouse moves are in screen pixels; convert to clock pixels. */
          float k_scale = s_layout->scale > 0 ? s_layout->scale : 1.0f;
          float limit = (float) s_layout->border;
          if (e->code == REL_X) s_cursor_x += e->value / k_scale;
          if (e->code == REL_Y) s_cursor_y += e->value / k_scale;
          if (s_cursor_x < -limit) s_cursor_x = -limit;
          if (s_cursor_y < -limit) s_cursor_y = -limit;
          if (s_cursor_x > RWD_SCREEN_SIZE + limit) s_cursor_x = RWD_SCREEN_SIZE + limit;
          if (s_cursor_y > RWD_SCREEN_SIZE + limit) s_cursor_y = RWD_SCREEN_SIZE + limit;
          moved = true;
        } else if (e->type == EV_SYN && e->code == SYN_REPORT && d->absolute) {
          int ox = (int) map_abs(d->raw_x, &d->ax, s_layout->out_w);
          int oy = (int) map_abs(d->raw_y, &d->ay, s_layout->out_h);
          int cx, cy;
          round_output_to_clock(s_layout, ox, oy, &cx, &cy);
          s_cursor_x = (float) cx;
          s_cursor_y = (float) cy;
          moved = true;
        }
      }
    }
    if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
      remove_dev(i);
      --i;
      continue;
    }
    if (moved) {
      report();
    }
  }
}

void evdev_shutdown(void)
{
  while (s_dev_count > 0) {
    close(s_devs[--s_dev_count].fd);
  }
}
