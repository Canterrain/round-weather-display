#include "app_ui_device.h"

#include <stdio.h>
#include <string.h>

#include "device_discovery.h"
#include "i18n.h"

#define PANEL_BG    0x1a1a2e
#define DANGER      0xc62828
#define QR_SIZE     220

/* The QR code needs CONFIG_LV_USE_QRCODE=y (in sdkconfig.defaults). An older
 * local sdkconfig may not have it yet: then the panel shows only the
 * addresses, and the build still works. */
#if defined(LV_USE_QRCODE) && LV_USE_QRCODE
#define HAVE_QRCODE 1
#else
#define HAVE_QRCODE 0
#endif

/* The panels are created when they are opened and deleted when they close.
 * LVGL allocates through malloc, which puts small blocks in internal RAM, and
 * that internal RAM is what the radio's I2S DMA buffers need: kept around from
 * boot, these panels (and the QR code buffer) left too little for the radio. */
static lv_obj_t *s_parent = NULL;

static lv_obj_t *s_web_panel = NULL;
static lv_obj_t *s_qr = NULL;
static lv_obj_t *s_ip_label = NULL;
static lv_obj_t *s_local_label = NULL;
static lv_obj_t *s_hint_label = NULL;

static lv_obj_t *s_reset_panel = NULL;
static lv_obj_t *s_reset_text = NULL;
static lv_obj_t *s_reset_buttons = NULL;

static lv_obj_t *s_countdown_panel = NULL;
static lv_obj_t *s_countdown_number = NULL;
static lv_obj_t *s_countdown_text = NULL;

// ---- helpers ------------------------------------------------------------------

static lv_obj_t *make_panel(lv_obj_t *parent, int w, int h) {
  lv_obj_t *panel = lv_obj_create(parent);
  lv_obj_set_size(panel, w, h);
  lv_obj_center(panel);
  lv_obj_set_style_bg_color(panel, lv_color_hex(PANEL_BG), 0);
  lv_obj_set_style_radius(panel, 20, 0);
  lv_obj_clear_flag(panel, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(panel, LV_OBJ_FLAG_HIDDEN);
  return panel;
}

static lv_obj_t *make_label(lv_obj_t *parent, const lv_font_t *font, lv_color_t color) {
  lv_obj_t *label = lv_label_create(parent);
  lv_obj_set_style_text_font(label, font, 0);
  lv_obj_set_style_text_color(label, color, 0);
  lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
  return label;
}

static lv_obj_t *make_button(lv_obj_t *parent, const char *text, uint32_t bg, lv_event_cb_t cb, void *user_data) {
  lv_obj_t *btn = lv_btn_create(parent);
  lv_obj_set_size(btn, 170, 48);
  lv_obj_set_style_bg_color(btn, lv_color_hex(bg), 0);
  lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, user_data);
  lv_obj_t *label = lv_label_create(btn);
  lv_label_set_text(label, text);
  lv_obj_center(label);
  return btn;
}

static void make_panel_visible(lv_obj_t *panel) {
  lv_obj_clear_flag(panel, LV_OBJ_FLAG_HIDDEN);
  lv_obj_move_foreground(panel);
}

static void close_web_panel(void);
static void close_reset_panel(void);

// ---- web page panel -------------------------------------------------------------

static void refresh_web_panel(void) {
  char ip_url[48];
  char local_url[64];
  discovery_local_url(local_url, sizeof(local_url));
  bool connected = discovery_ip_url(ip_url, sizeof(ip_url));

  // The IP address works on every phone; the .local name not on all of them.
  const char *qr_text = connected ? ip_url : local_url;
#if HAVE_QRCODE
  lv_qrcode_update(s_qr, qr_text, strlen(qr_text));
#else
  (void) qr_text;
#endif

  lv_label_set_text(s_ip_label, connected ? ip_url : tr("Not connected to Wi-Fi"));
  lv_label_set_text(s_local_label, local_url);
}

static void web_close_cb(lv_event_t *e) {
  (void) e;
  close_web_panel();
}

static void create_web_panel(lv_obj_t *parent) {
  s_web_panel = make_panel(parent, 520, 540);

  lv_obj_t *title = make_label(s_web_panel, &lv_font_montserrat_24, lv_color_white());
  lv_label_set_text(title, tr("Web Page"));
  lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 10);

  s_hint_label = make_label(s_web_panel, &lv_font_montserrat_18, lv_color_hex(0xb0bec5));
  lv_label_set_text(s_hint_label, tr("Scan with your phone camera"));
  lv_obj_align(s_hint_label, LV_ALIGN_TOP_MID, 0, 46);

#if HAVE_QRCODE
  s_qr = lv_qrcode_create(s_web_panel);
  lv_qrcode_set_size(s_qr, QR_SIZE);
  lv_qrcode_set_dark_color(s_qr, lv_color_black());
  lv_qrcode_set_light_color(s_qr, lv_color_white());
  // white quiet zone around the code, scanners need it
  lv_obj_set_style_border_color(s_qr, lv_color_white(), 0);
  lv_obj_set_style_border_width(s_qr, 10, 0);
  lv_obj_align(s_qr, LV_ALIGN_TOP_MID, 0, 80);
#else
  lv_label_set_text(s_hint_label, tr("Type this address in your browser"));
#endif

  s_ip_label = make_label(s_web_panel, &lv_font_montserrat_24, lv_color_white());
  lv_obj_align(s_ip_label, LV_ALIGN_TOP_MID, 0, 330);

  lv_obj_t *or_label = make_label(s_web_panel, &lv_font_montserrat_18, lv_color_hex(0xb0bec5));
  lv_label_set_text(or_label, tr("or"));
  lv_obj_align(or_label, LV_ALIGN_TOP_MID, 0, 366);

  s_local_label = make_label(s_web_panel, &lv_font_montserrat_18, lv_color_white());
  lv_obj_align(s_local_label, LV_ALIGN_TOP_MID, 0, 392);

  lv_obj_t *close = make_button(s_web_panel, tr("Close"), 0x37474f, web_close_cb, NULL);
  lv_obj_align(close, LV_ALIGN_BOTTOM_MID, 0, -12);
}

void show_web_page_panel(void) {
  if (s_parent == NULL) return;
  if (s_web_panel == NULL) create_web_panel(s_parent);
  refresh_web_panel();
  make_panel_visible(s_web_panel);
}

static void close_web_panel(void) {
  if (s_web_panel == NULL) return;
  // async: the Close button that called us is a child of the panel
  lv_obj_delete_async(s_web_panel);
  s_web_panel = NULL;
  s_qr = NULL;
  s_ip_label = NULL;
  s_local_label = NULL;
  s_hint_label = NULL;
}

// ---- factory reset panel ----------------------------------------------------------

static void erase_cb(lv_event_t *e) {
  (void) e;
  lv_label_set_text(s_reset_text, tr("Erasing all settings...\nThe clock restarts and opens the setup."));
  lv_obj_add_flag(s_reset_buttons, LV_OBJ_FLAG_HIDDEN);
  device_factory_reset_async(800);   // let the message draw first
}

static void reset_cancel_cb(lv_event_t *e) {
  (void) e;
  close_reset_panel();
}

static void create_reset_panel(lv_obj_t *parent) {
  s_reset_panel = make_panel(parent, 500, 360);

  lv_obj_t *title = make_label(s_reset_panel, &lv_font_montserrat_24, lv_color_white());
  lv_label_set_text(title, tr("Factory Reset"));
  lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 12);

  s_reset_text = make_label(s_reset_panel, &lv_font_montserrat_18, lv_color_white());
  lv_label_set_long_mode(s_reset_text, LV_LABEL_LONG_WRAP);
  lv_obj_set_width(s_reset_text, 420);
  lv_obj_align(s_reset_text, LV_ALIGN_TOP_MID, 0, 64);

  s_reset_buttons = lv_obj_create(s_reset_panel);
  lv_obj_remove_style_all(s_reset_buttons);
  lv_obj_set_size(s_reset_buttons, 420, 60);
  lv_obj_align(s_reset_buttons, LV_ALIGN_BOTTOM_MID, 0, -10);

  lv_obj_t *cancel = make_button(s_reset_buttons, tr("Cancel"), 0x37474f, reset_cancel_cb, NULL);
  lv_obj_align(cancel, LV_ALIGN_LEFT_MID, 10, 0);

  lv_obj_t *erase = make_button(s_reset_buttons, tr("Erase"), DANGER, erase_cb, NULL);
  lv_obj_align(erase, LV_ALIGN_RIGHT_MID, -10, 0);
}

void show_factory_reset_panel(void) {
  if (s_parent == NULL) return;
  if (s_reset_panel == NULL) create_reset_panel(s_parent);
  lv_label_set_text(s_reset_text,
    tr("Erase all settings?\nWi-Fi, location, radio stations, alarm and messages are removed. "
       "The clock restarts and opens the setup."));
  lv_obj_clear_flag(s_reset_buttons, LV_OBJ_FLAG_HIDDEN);
  make_panel_visible(s_reset_panel);
}

static void close_reset_panel(void) {
  if (s_reset_panel == NULL) return;
  lv_obj_delete_async(s_reset_panel);   // called from its own Cancel button
  s_reset_panel = NULL;
  s_reset_text = NULL;
  s_reset_buttons = NULL;
}

// ---- BOOT button countdown --------------------------------------------------------

// Lives on the top layer, so it shows over the clock, the settings and popups.
static void create_countdown_panel(void) {
  s_countdown_panel = make_panel(lv_layer_top(), 440, 300);
  lv_obj_set_style_border_color(s_countdown_panel, lv_color_hex(DANGER), 0);
  lv_obj_set_style_border_width(s_countdown_panel, 4, 0);

  lv_obj_t *title = make_label(s_countdown_panel, &lv_font_montserrat_24, lv_color_white());
  lv_label_set_text(title, tr("Factory Reset"));
  lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 8);

  s_countdown_number = make_label(s_countdown_panel, &lv_font_montserrat_48, lv_color_hex(0xef5350));
  lv_obj_align(s_countdown_number, LV_ALIGN_TOP_MID, 0, 56);

  s_countdown_text = make_label(s_countdown_panel, &lv_font_montserrat_18, lv_color_white());
  lv_label_set_long_mode(s_countdown_text, LV_LABEL_LONG_WRAP);
  lv_obj_set_width(s_countdown_text, 380);
  lv_obj_align(s_countdown_text, LV_ALIGN_TOP_MID, 0, 130);
}

void update_reset_countdown(uint32_t held_s) {
  if (held_s < DEVICE_RESET_COUNTDOWN_S) {
    if (s_countdown_panel != NULL) {
      lv_obj_delete(s_countdown_panel);
      s_countdown_panel = NULL;
      s_countdown_number = NULL;
      s_countdown_text = NULL;
    }
    return;
  }
  if (s_countdown_panel == NULL) create_countdown_panel();

  if (held_s >= DEVICE_RESET_HOLD_S) {
    lv_label_set_text(s_countdown_number, "");
    lv_label_set_text(s_countdown_text, tr("Erasing all settings...\nThe clock restarts and opens the setup."));
  } else {
    char number[8];
    snprintf(number, sizeof(number), "%lu", (unsigned long) (DEVICE_RESET_HOLD_S - held_s));
    lv_label_set_text(s_countdown_number, number);
    lv_label_set_text(s_countdown_text,
      tr("Keep holding the BOOT button to erase all settings.\nRelease it to cancel."));
  }
  lv_obj_clear_flag(s_countdown_panel, LV_OBJ_FLAG_HIDDEN);
  lv_obj_move_foreground(s_countdown_panel);
}

void create_device_panels(lv_obj_t *parent) {
  // Only remembers where the panels go; they are built when opened.
  s_parent = parent;
}
