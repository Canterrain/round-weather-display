/* DRM/KMS backend: draws straight to the HDMI (or DSI) screen, no desktop.
 * Runs from the console or a systemd service on Raspberry Pi OS Lite.
 * The user needs to be in the `video` and `input` groups (the default user is). */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

#include "platform.h"

typedef struct {
  uint32_t handle, fb_id, pitch;
  uint64_t size;
  uint32_t *map;
} dumb_buffer_t;

static int s_fd = -1;
static uint32_t s_conn_id, s_crtc_id;
static drmModeModeInfo s_mode;
static drmModeCrtc *s_saved_crtc;
static dumb_buffer_t s_buf[2];
static int s_front;
static bool s_flip_pending;
static round_layout_t s_layout;

static bool create_buffer(dumb_buffer_t *b, uint32_t w, uint32_t h)
{
  struct drm_mode_create_dumb create = { .width = w, .height = h, .bpp = 32 };
  if (drmIoctl(s_fd, DRM_IOCTL_MODE_CREATE_DUMB, &create) != 0) {
    perror("DRM create dumb buffer");
    return false;
  }
  b->handle = create.handle;
  b->pitch = create.pitch;
  b->size = create.size;
  if (drmModeAddFB(s_fd, w, h, 24, 32, b->pitch, b->handle, &b->fb_id) != 0) {
    perror("drmModeAddFB");
    return false;
  }
  struct drm_mode_map_dumb map = { .handle = b->handle };
  if (drmIoctl(s_fd, DRM_IOCTL_MODE_MAP_DUMB, &map) != 0) {
    perror("DRM map dumb buffer");
    return false;
  }
  b->map = mmap(NULL, b->size, PROT_READ | PROT_WRITE, MAP_SHARED, s_fd, (off_t) map.offset);
  if (b->map == MAP_FAILED) {
    perror("mmap");
    b->map = NULL;
    return false;
  }
  memset(b->map, 0, b->size);
  return true;
}

static void destroy_buffer(dumb_buffer_t *b)
{
  if (b->map) munmap(b->map, b->size);
  if (b->fb_id) drmModeRmFB(s_fd, b->fb_id);
  if (b->handle) {
    struct drm_mode_destroy_dumb d = { .handle = b->handle };
    drmIoctl(s_fd, DRM_IOCTL_MODE_DESTROY_DUMB, &d);
  }
  memset(b, 0, sizeof(*b));
}

/* First card with a connected screen. */
static bool open_card(void)
{
  const char *forced = getenv("RWD_DRM_DEVICE");
  for (int i = 0; i < 8; ++i) {
    char path[32];
    snprintf(path, sizeof(path), "/dev/dri/card%d", i);
    const char *dev = forced != NULL ? forced : path;
    int fd = open(dev, O_RDWR | O_CLOEXEC);
    if (fd < 0) {
      if (forced) break;
      continue;
    }
    drmModeRes *res = drmModeGetResources(fd);
    if (res != NULL) {
      for (int c = 0; c < res->count_connectors; ++c) {
        drmModeConnector *conn = drmModeGetConnector(fd, res->connectors[c]);
        if (conn == NULL) continue;
        if (conn->connection == DRM_MODE_CONNECTED && conn->count_modes > 0) {
          /* Preferred mode, else the first (largest). */
          s_mode = conn->modes[0];
          for (int m = 0; m < conn->count_modes; ++m) {
            if (conn->modes[m].type & DRM_MODE_TYPE_PREFERRED) {
              s_mode = conn->modes[m];
              break;
            }
          }
          s_conn_id = conn->connector_id;
          /* A CRTC this connector can use. */
          for (int e = 0; e < conn->count_encoders && s_crtc_id == 0; ++e) {
            drmModeEncoder *enc = drmModeGetEncoder(fd, conn->encoders[e]);
            if (enc == NULL) continue;
            if (enc->crtc_id) {
              s_crtc_id = enc->crtc_id;
            } else {
              for (int k = 0; k < res->count_crtcs; ++k) {
                if (enc->possible_crtcs & (1u << k)) {
                  s_crtc_id = res->crtcs[k];
                  break;
                }
              }
            }
            drmModeFreeEncoder(enc);
          }
          fprintf(stderr, "DRM: %s, connector %u, %ux%u@%u\n", dev, s_conn_id,
                  s_mode.hdisplay, s_mode.vdisplay, s_mode.vrefresh);
        }
        drmModeFreeConnector(conn);
        if (s_crtc_id) break;
      }
      drmModeFreeResources(res);
    }
    if (s_crtc_id) {
      /* Keep the mode the console already uses when there is one: that is the
       * one picked with video=... in /boot/firmware/cmdline.txt. */
      drmModeCrtc *crtc = drmModeGetCrtc(fd, s_crtc_id);
      if (crtc != NULL) {
        if (crtc->mode_valid && crtc->mode.hdisplay > 0) {
          s_mode = crtc->mode;
          fprintf(stderr, "DRM: using the current mode %ux%u@%u\n", s_mode.hdisplay,
                  s_mode.vdisplay, s_mode.vrefresh);
        }
        drmModeFreeCrtc(crtc);
      }
      s_fd = fd;
      return true;
    }
    close(fd);
    if (forced) break;
  }
  fprintf(stderr, "DRM: no connected screen found (is a desktop running? use --backend sdl there)\n");
  return false;
}

static bool drm_init(int mask, float scale)
{
  if (!open_card()) {
    return false;
  }
  for (int i = 0; i < 2; ++i) {
    if (!create_buffer(&s_buf[i], s_mode.hdisplay, s_mode.vdisplay)) {
      return false;
    }
  }
  s_saved_crtc = drmModeGetCrtc(s_fd, s_crtc_id);
  if (drmModeSetCrtc(s_fd, s_crtc_id, s_buf[0].fb_id, 0, 0, &s_conn_id, 1, &s_mode) != 0) {
    perror("drmModeSetCrtc (another program, e.g. a desktop, may own the screen)");
    return false;
  }
  s_front = 0;

  /* Automatic mask: off when the screen itself is the 800x800 round panel. */
  bool round_panel = s_mode.hdisplay == RWD_SCREEN_SIZE && s_mode.vdisplay == RWD_SCREEN_SIZE;
  bool use_mask = mask < 0 ? !round_panel : mask != 0;
  round_layout_init(&s_layout, use_mask, scale, s_mode.hdisplay, s_mode.vdisplay);
  fprintf(stderr, "DRM: clock %dpx at scale %.2f, round mask %s\n", s_layout.dst_size,
          s_layout.scale, use_mask ? "on" : "off");

  evdev_init(&s_layout);
  return true;
}

static void page_flip_handler(int fd, unsigned seq, unsigned sec, unsigned usec, void *data)
{
  (void) fd; (void) seq; (void) sec; (void) usec; (void) data;
  s_flip_pending = false;
}

static void wait_for_flip(void)
{
  drmEventContext ev = { .version = 2, .page_flip_handler = page_flip_handler };
  while (s_flip_pending) {
    struct pollfd pfd = { .fd = s_fd, .events = POLLIN };
    int rc = poll(&pfd, 1, 100);
    if (rc > 0) {
      drmHandleEvent(s_fd, &ev);
    } else if (rc == 0) {
      s_flip_pending = false;   /* no vblank event: don't hang */
    } else if (errno != EINTR) {
      s_flip_pending = false;
    }
  }
}

static void drm_present(const uint32_t *fb, int brightness)
{
  wait_for_flip();
  dumb_buffer_t *back = &s_buf[s_front ^ 1];
  round_compose(&s_layout, fb, brightness, back->map, (int) (back->pitch / 4));
  if (drmModePageFlip(s_fd, s_crtc_id, back->fb_id, DRM_MODE_PAGE_FLIP_EVENT, NULL) == 0) {
    s_flip_pending = true;
  } else {
    drmModeSetCrtc(s_fd, s_crtc_id, back->fb_id, 0, 0, &s_conn_id, 1, &s_mode);
  }
  s_front ^= 1;
}

static void drm_poll(void)
{
  evdev_poll();
}

static void drm_shutdown(void)
{
  if (s_fd < 0) {
    return;
  }
  wait_for_flip();
  evdev_shutdown();
  if (s_saved_crtc != NULL) {
    drmModeSetCrtc(s_fd, s_saved_crtc->crtc_id, s_saved_crtc->buffer_id, s_saved_crtc->x,
                   s_saved_crtc->y, &s_conn_id, 1, &s_saved_crtc->mode);
    drmModeFreeCrtc(s_saved_crtc);
    s_saved_crtc = NULL;
  }
  destroy_buffer(&s_buf[0]);
  destroy_buffer(&s_buf[1]);
  close(s_fd);
  s_fd = -1;
}

const screen_backend_t g_backend_drm = {
  .name = "drm",
  .init = drm_init,
  .present = drm_present,
  .poll = drm_poll,
  .shutdown = drm_shutdown,
};
