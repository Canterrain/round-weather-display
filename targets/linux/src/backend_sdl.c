/* SDL window backend: for developing on a PC (or a Pi with a desktop).
 * The mouse acts as the finger. Keys: + / - resize, S screenshot, Q / Esc quit. */
#include <SDL2/SDL.h>
#include <stdio.h>
#include <time.h>

#include "platform.h"

static SDL_Window *s_window;
static SDL_Renderer *s_renderer;
static SDL_Texture *s_texture;
static round_layout_t s_canvas_layout;   /* canvas at 1:1 into the texture */
static bool s_mask;
static float s_scale;
static const uint32_t *s_last_fb;
static int s_last_brightness = 100;

static void apply_window_size(void)
{
  int size = (int) (s_canvas_layout.canvas * s_scale + 0.5f);
  SDL_SetWindowSize(s_window, size, size);
}

static bool sdl_init(int mask, float scale)
{
  if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS) != 0) {
    fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
    return false;
  }
  s_mask = mask != 0;   /* automatic = on: a desktop window is never round */
  round_layout_init(&s_canvas_layout, s_mask, 1.0f, 0, 0);
  s_canvas_layout.out_w = s_canvas_layout.out_h = s_canvas_layout.canvas;
  s_canvas_layout.dst_x = s_canvas_layout.dst_y = 0;

  if (scale <= 0.0f) {   /* automatic: 1:1 unless the desktop is too small */
    SDL_Rect usable;
    scale = 1.0f;
    if (SDL_GetDisplayUsableBounds(0, &usable) == 0) {
      int room = (usable.w < usable.h ? usable.w : usable.h) - 60;
      if (room > 100 && room < s_canvas_layout.canvas) {
        scale = (float) room / s_canvas_layout.canvas;
      }
    }
  }
  s_scale = scale;

  SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "1");
  int size = (int) (s_canvas_layout.canvas * s_scale + 0.5f);
  s_window = SDL_CreateWindow("Round Weather Clock", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                              size, size, 0);
  if (s_window == NULL) {
    fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
    return false;
  }
  s_renderer = SDL_CreateRenderer(s_window, -1, SDL_RENDERER_PRESENTVSYNC);
  if (s_renderer == NULL) {
    s_renderer = SDL_CreateRenderer(s_window, -1, SDL_RENDERER_SOFTWARE);
  }
  if (s_renderer == NULL) {
    fprintf(stderr, "SDL_CreateRenderer failed: %s\n", SDL_GetError());
    return false;
  }
  s_texture = SDL_CreateTexture(s_renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING,
                                s_canvas_layout.canvas, s_canvas_layout.canvas);
  if (s_texture == NULL) {
    fprintf(stderr, "SDL_CreateTexture failed: %s\n", SDL_GetError());
    return false;
  }
  platform_pointer_is_mouse(false);   /* the desktop already shows a cursor */
  fprintf(stderr, "SDL window %dx%d (scale %.2f, round mask %s)\n", size, size, s_scale,
          s_mask ? "on" : "off");
  return true;
}

static void render(void)
{
  SDL_RenderClear(s_renderer);
  SDL_RenderCopy(s_renderer, s_texture, NULL, NULL);
  SDL_RenderPresent(s_renderer);
}

static void sdl_present(const uint32_t *fb, int brightness)
{
  void *pixels;
  int pitch;
  if (SDL_LockTexture(s_texture, NULL, &pixels, &pitch) != 0) {
    return;
  }
  round_compose(&s_canvas_layout, fb, brightness, pixels, pitch / 4);
  SDL_UnlockTexture(s_texture);
  s_last_fb = fb;
  s_last_brightness = brightness;
  render();
}

static void screenshot(void)
{
  if (s_last_fb == NULL) {
    return;
  }
  char path[64];
  time_t now = time(NULL);
  strftime(path, sizeof(path), "clock-%Y%m%d-%H%M%S.bmp", localtime(&now));
  if (round_save_bmp(path, s_last_fb, s_mask, s_last_brightness)) {
    fprintf(stderr, "Saved %s\n", path);
  }
}

static void pointer_from_window(int wx, int wy, bool pressed)
{
  int w, h;
  SDL_GetWindowSize(s_window, &w, &h);
  float scale = (float) w / s_canvas_layout.canvas;
  round_layout_t view = s_canvas_layout;
  view.scale = scale;
  int cx, cy;
  round_output_to_clock(&view, wx, wy, &cx, &cy);
  platform_pointer_update(cx, cy, pressed);
}

static void sdl_poll(void)
{
  SDL_Event e;
  while (SDL_PollEvent(&e)) {
    switch (e.type) {
      case SDL_QUIT:
        platform_request_quit();
        break;
      case SDL_MOUSEMOTION:
        pointer_from_window(e.motion.x, e.motion.y, (e.motion.state & SDL_BUTTON_LMASK) != 0);
        break;
      case SDL_MOUSEBUTTONDOWN:
      case SDL_MOUSEBUTTONUP:
        if (e.button.button == SDL_BUTTON_LEFT) {
          pointer_from_window(e.button.x, e.button.y, e.type == SDL_MOUSEBUTTONDOWN);
        }
        break;
      case SDL_KEYDOWN:
        switch (e.key.keysym.sym) {
          case SDLK_ESCAPE:
          case SDLK_q:
            platform_request_quit();
            break;
          case SDLK_s:
          case SDLK_F12:
            screenshot();
            break;
          case SDLK_PLUS:
          case SDLK_EQUALS:
          case SDLK_KP_PLUS:
            s_scale *= 1.1f;
            apply_window_size();
            break;
          case SDLK_MINUS:
          case SDLK_KP_MINUS:
            if (s_scale > 0.2f) {
              s_scale /= 1.1f;
              apply_window_size();
            }
            break;
          default:
            break;
        }
        break;
      case SDL_WINDOWEVENT:
        if (e.window.event == SDL_WINDOWEVENT_EXPOSED || e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED) {
          render();
        }
        break;
      default:
        break;
    }
  }
}

static void sdl_shutdown(void)
{
  if (s_texture) SDL_DestroyTexture(s_texture);
  if (s_renderer) SDL_DestroyRenderer(s_renderer);
  if (s_window) SDL_DestroyWindow(s_window);
  s_texture = NULL;
  s_renderer = NULL;
  s_window = NULL;
  SDL_Quit();
}

const screen_backend_t g_backend_sdl = {
  .name = "sdl",
  .init = sdl_init,
  .present = sdl_present,
  .poll = sdl_poll,
  .shutdown = sdl_shutdown,
};
