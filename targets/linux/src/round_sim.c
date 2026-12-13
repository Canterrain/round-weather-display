/* Round-screen simulation: cuts the square 800x800 picture round, draws a
 * bezel ring around it and places it (scaled) on the output. Without the mask
 * the picture is only placed, for the real round panel. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"

#define SIM_BORDER 36
#define BG_COLOR   0x000000u

static int s_rotation;              /* 0, 90, 180 or 270 degrees clockwise */
static int s_mask_canvas;          /* canvas size the tables below were made for */
static uint8_t *s_inner_alpha;     /* 255 = screen, 0 = bezel/background */
static uint32_t *s_outer_color;    /* bezel or background colour */

static uint32_t mix(uint32_t a, uint32_t b, unsigned t)   /* t: 0 = a, 255 = b */
{
  unsigned ra = (a >> 16) & 0xff, ga = (a >> 8) & 0xff, ba = a & 0xff;
  unsigned rb = (b >> 16) & 0xff, gb = (b >> 8) & 0xff, bb = b & 0xff;
  unsigned r = (ra * (255 - t) + rb * t + 127) / 255;
  unsigned g = (ga * (255 - t) + gb * t + 127) / 255;
  unsigned bl = (ba * (255 - t) + bb * t + 127) / 255;
  return (r << 16) | (g << 8) | bl;
}

static float clamp01(float v)
{
  return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
}

static void build_mask(int border)
{
  int canvas = RWD_SCREEN_SIZE + 2 * border;
  if (s_mask_canvas == canvas) {
    return;
  }
  free(s_inner_alpha);
  free(s_outer_color);
  s_inner_alpha = malloc((size_t) canvas * canvas);
  s_outer_color = malloc((size_t) canvas * canvas * sizeof(uint32_t));
  if (s_inner_alpha == NULL || s_outer_color == NULL) {
    fprintf(stderr, "round_sim: out of memory\n");
    exit(1);
  }
  s_mask_canvas = canvas;

  const float c = canvas / 2.0f;
  const float r_screen = RWD_SCREEN_SIZE / 2.0f;
  const float r_ring = r_screen + border * 0.85f;

  for (int y = 0; y < canvas; ++y) {
    for (int x = 0; x < canvas; ++x) {
      float dx = x + 0.5f - c, dy = y + 0.5f - c;
      float d = sqrtf(dx * dx + dy * dy);
      size_t i = (size_t) y * canvas + x;

      /* Screen coverage with a one-pixel soft edge. */
      s_inner_alpha[i] = (uint8_t) lroundf(255.0f * clamp01(r_screen - d + 0.5f));

      /* Bezel: dark grey, a little lighter towards the top, with a thin dark
       * line against the screen; soft outer edge into the background. */
      float light = clamp01(0.5f - dy / (2.0f * r_ring));
      unsigned grey = (unsigned) (0x26 + 0x1c * light);
      uint32_t bezel = (grey << 16) | (grey << 8) | grey;
      if (d - r_screen < 2.5f) {
        bezel = 0x101010u;
      }
      float ring_cov = clamp01(r_ring - d + 0.5f);
      s_outer_color[i] = mix(BG_COLOR, bezel, (unsigned) lroundf(255.0f * ring_cov));
    }
  }
}

void round_set_rotation(int degrees)
{
  degrees %= 360;
  if (degrees < 0) degrees += 360;
  s_rotation = (degrees / 90) * 90;
}

int round_get_rotation(void)
{
  return s_rotation;
}

/* Shown position -> clock (frame buffer) position, for the current rotation.
 * The same map serves drawing (which clock pixel is shown here) and input
 * (which clock pixel was touched here). */
static inline void rotate_point(int x, int y, int *fx, int *fy)
{
  const int n = RWD_SCREEN_SIZE - 1;
  switch (s_rotation) {
    case 90:  *fx = y;     *fy = n - x; break;
    case 180: *fx = n - x; *fy = n - y; break;
    case 270: *fx = n - y; *fy = x;     break;
    default:  *fx = x;     *fy = y;     break;
  }
}

void round_layout_init(round_layout_t *layout, bool mask, float scale, int out_w, int out_h)
{
  memset(layout, 0, sizeof(*layout));
  layout->mask = mask;
  layout->border = mask ? SIM_BORDER : 0;
  layout->canvas = RWD_SCREEN_SIZE + 2 * layout->border;
  layout->out_w = out_w;
  layout->out_h = out_h;

  if (scale <= 0.0f) {   /* automatic: 1:1, smaller only if it doesn't fit */
    int room = out_w < out_h ? out_w : out_h;
    scale = room >= layout->canvas ? 1.0f : (float) room / layout->canvas;
  }
  layout->scale = scale;
  layout->dst_size = (int) lroundf(layout->canvas * scale);
  layout->dst_x = (out_w - layout->dst_size) / 2;
  layout->dst_y = (out_h - layout->dst_size) / 2;
  if (mask) {
    build_mask(layout->border);
  }
}

static inline uint32_t dim(uint32_t px, unsigned mul)   /* mul: 0..256 */
{
  if (mul >= 256) {
    return px & 0xffffffu;
  }
  unsigned r = (((px >> 16) & 0xff) * mul) >> 8;
  unsigned g = (((px >> 8) & 0xff) * mul) >> 8;
  unsigned b = ((px & 0xff) * mul) >> 8;
  return (r << 16) | (g << 8) | b;
}

void round_compose(const round_layout_t *layout, const uint32_t *fb, int brightness,
                   uint32_t *out, int out_stride)
{
  const int canvas = layout->canvas;
  const int border = layout->border;
  const int size = layout->dst_size;
  const unsigned mul = (unsigned) (brightness * 256 / 100);

  static int *xmap;
  static int xmap_size, xmap_canvas;
  if (xmap_size != size || xmap_canvas != canvas) {
    free(xmap);
    xmap = malloc(sizeof(int) * (size_t) size);
    for (int i = 0; i < size; ++i) {
      int cx = (int) (((long) i * canvas) / size);
      xmap[i] = cx < canvas ? cx : canvas - 1;
    }
    xmap_size = size;
    xmap_canvas = canvas;
  }

  for (int oy = 0; oy < size; ++oy) {
    int ty = layout->dst_y + oy;
    if (ty < 0 || ty >= layout->out_h) {
      continue;
    }
    int cy = xmap[oy];
    uint32_t *row = out + (size_t) ty * out_stride;
    const bool on_screen_row = cy >= border && cy < border + RWD_SCREEN_SIZE;
    const uint32_t *fb_row = (on_screen_row && s_rotation == 0)
      ? fb + (size_t) (cy - border) * RWD_SCREEN_SIZE : NULL;

    for (int ox = 0; ox < size; ++ox) {
      int tx = layout->dst_x + ox;
      if (tx < 0 || tx >= layout->out_w) {
        continue;
      }
      int cx = xmap[ox];
      uint32_t src;
      if (fb_row != NULL) {
        src = (cx >= border && cx < border + RWD_SCREEN_SIZE) ? fb_row[cx - border] : 0;
      } else if (on_screen_row && cx >= border && cx < border + RWD_SCREEN_SIZE) {
        int fx, fy;
        rotate_point(cx - border, cy - border, &fx, &fy);
        src = fb[(size_t) fy * RWD_SCREEN_SIZE + fx];
      } else {
        src = 0;
      }
      if (!layout->mask) {
        row[tx] = dim(src, mul);
        continue;
      }
      size_t mi = (size_t) cy * canvas + cx;
      unsigned a = s_inner_alpha[mi];
      if (a == 0 || !on_screen_row) {
        row[tx] = s_outer_color[mi];
        continue;
      }
      uint32_t px = dim(src, mul);
      row[tx] = a == 255 ? px : mix(s_outer_color[mi], px, a);
    }
  }
}

bool round_output_to_clock(const round_layout_t *layout, int ox, int oy, int *cx, int *cy)
{
  float fx = (ox - layout->dst_x) / layout->scale - layout->border;
  float fy = (oy - layout->dst_y) / layout->scale - layout->border;
  bool inside = fx >= -layout->border && fy >= -layout->border
    && fx < RWD_SCREEN_SIZE + layout->border && fy < RWD_SCREEN_SIZE + layout->border;
  int x = (int) floorf(fx), y = (int) floorf(fy);
  x = x < 0 ? 0 : (x >= RWD_SCREEN_SIZE ? RWD_SCREEN_SIZE - 1 : x);
  y = y < 0 ? 0 : (y >= RWD_SCREEN_SIZE ? RWD_SCREEN_SIZE - 1 : y);
  rotate_point(x, y, cx, cy);
  return inside;
}

static void put_le32(uint8_t *p, uint32_t v)
{
  p[0] = v & 0xff; p[1] = (v >> 8) & 0xff; p[2] = (v >> 16) & 0xff; p[3] = (v >> 24) & 0xff;
}

bool round_save_bmp(const char *path, const uint32_t *fb, bool mask, int brightness)
{
  round_layout_t layout;
  int canvas = RWD_SCREEN_SIZE + (mask ? 2 * SIM_BORDER : 0);
  round_layout_init(&layout, mask, 1.0f, canvas, canvas);
  uint32_t *img = calloc((size_t) canvas * canvas, sizeof(uint32_t));
  if (img == NULL) {
    return false;
  }
  round_compose(&layout, fb, brightness, img, canvas);

  FILE *f = fopen(path, "wb");
  if (f == NULL) {
    free(img);
    return false;
  }
  const uint32_t row_bytes = (uint32_t) canvas * 3;
  const uint32_t pad = (4 - row_bytes % 4) % 4;
  const uint32_t data_size = (row_bytes + pad) * (uint32_t) canvas;
  uint8_t header[54] = { 'B', 'M' };
  put_le32(header + 2, 54 + data_size);
  put_le32(header + 10, 54);
  put_le32(header + 14, 40);
  put_le32(header + 18, (uint32_t) canvas);
  put_le32(header + 22, (uint32_t) canvas);
  header[26] = 1;
  header[28] = 24;
  put_le32(header + 34, data_size);
  fwrite(header, 1, sizeof(header), f);

  uint8_t *line = malloc(row_bytes + pad);
  memset(line, 0, row_bytes + pad);
  for (int y = canvas - 1; y >= 0; --y) {   /* BMP rows go bottom-up */
    for (int x = 0; x < canvas; ++x) {
      uint32_t px = img[(size_t) y * canvas + x];
      line[x * 3 + 0] = px & 0xff;
      line[x * 3 + 1] = (px >> 8) & 0xff;
      line[x * 3 + 2] = (px >> 16) & 0xff;
    }
    fwrite(line, 1, row_bytes + pad, f);
  }
  free(line);
  free(img);
  return fclose(f) == 0;
}
