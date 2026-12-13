/* Step 1: made-up weather so every screen can be seen before the weather
 * client is ported. Values roughly follow the time of day. */
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "platform.h"
#include "weather_icon_names.h"

void demo_config_fill(device_config_t *config)
{
  /* Only what the setup flow would otherwise ask for; nothing is saved. */
  if (!config->wifi_ready) {
    snprintf(config->wifi_ssid, sizeof(config->wifi_ssid), "Demo Wi-Fi");
    config->wifi_ready = true;
  }
  if (!config->location_ready) {
    snprintf(config->location, sizeof(config->location), "Amsterdam,NL");
    snprintf(config->timezone, sizeof(config->timezone), "Europe/Amsterdam");
    snprintf(config->latitude, sizeof(config->latitude), "52.3740");
    snprintf(config->longitude, sizeof(config->longitude), "4.8897");
    config->location_ready = true;
  }
}

static void set_day(app_forecast_day_t *day, int high, int low, int code, const char *summary)
{
  day->high = high;
  day->low = low;
  day->code = code;
  day->is_day = true;
  day->thundersnow = false;
  snprintf(day->summary, sizeof(day->summary), "%s", summary);
  snprintf(day->icon_name, sizeof(day->icon_name), "%s",
           weather_icon_name_for_conditions(code, true, false));
}

void demo_runtime_fill(const device_config_t *config, app_runtime_state_t *runtime)
{
  memset(runtime, 0, sizeof(*runtime));
  bool metric = strcmp(config->units, "metric") == 0;
  time_t now = time(NULL);
  struct tm lt;
  localtime_r(&now, &lt);
  bool is_day = lt.tm_hour >= 8 && lt.tm_hour < 17;

  runtime->wifi_configured = config->wifi_ready;
  runtime->wifi_connected = true;
  runtime->time_synced = true;
  runtime->weather_status[0] = '\0';   /* empty = all fine, like the ESP32 */

  /* Temperatures in the configured unit. */
#define T(c) (metric ? (c) : (int) ((c) * 9 / 5 + 32))
  app_weather_snapshot_t *w = &runtime->weather;
  w->valid = true;
  w->stale = false;
  /* Changes once an hour, so the UI doesn't redo its weather layout every second. */
  w->updated_at = now - (now % 3600);
  w->temp = T(7);
  w->high = T(9);
  w->low = T(3);
  w->code = 3;   /* overcast */
  w->is_day = is_day;
  snprintf(w->summary, sizeof(w->summary), "Cloudy");
  snprintf(w->icon_name, sizeof(w->icon_name), "%s", weather_icon_name_for_conditions(3, is_day, false));

  set_day(&w->forecast[0], T(9), T(3), 3, "Cloudy");
  set_day(&w->forecast[1], T(8), T(4), 61, "Rain");
  set_day(&w->forecast[2], T(6), T(1), 2, "Partly Cloudy");
  set_day(&w->forecast[3], T(4), T(-1), 71, "Snow");
  set_day(&w->forecast[4], T(10), T(5), 0, "Clear");
#undef T

  w->has_conditions = true;
  storm_conditions_t *c = &w->conditions;
  snprintf(c->wind_unit, sizeof(c->wind_unit), "%s", metric ? "km/h" : "mph");
  snprintf(c->pressure_unit, sizeof(c->pressure_unit), "%s", metric ? "hPa" : "inHg");
  snprintf(c->precip_unit, sizeof(c->precip_unit), "%s", metric ? "mm" : "in");
  snprintf(c->headline, sizeof(c->headline), "Rain arriving tonight");
  c->has_detail = true;
  snprintf(c->detail, sizeof(c->detail), "Breezy, pressure falling slowly");
  c->change_level = STORM_CHANGE_MAY_CHANGE;
  snprintf(c->change_label, sizeof(c->change_label), "May change");
  c->has_speed = true;
  c->speed = metric ? 22 : 14;
  c->has_gust = true;
  c->gust = metric ? 41 : 25;
  c->has_direction = true;
  c->direction = 225.0;
  snprintf(c->cardinal, sizeof(c->cardinal), "SW");
  snprintf(c->from, sizeof(c->from), "from SW");
  c->has_peak_gust = true;
  c->peak_gust = metric ? 52 : 32;
  snprintf(c->peak_gust_time, sizeof(c->peak_gust_time), "%s", config->time_format[0] == '2' ? "22:00" : "10 PM");
  snprintf(c->outlook_status, sizeof(c->outlook_status), "Breezy");
  snprintf(c->outlook_detail, sizeof(c->outlook_detail), "Gusts peak late evening");
  c->has_pressure = true;
  c->pressure_value = metric ? 1008.0 : 29.77;
  c->has_pressure_change = true;
  c->pressure_change = metric ? -2.4 : -0.07;
  snprintf(c->pressure_trend, sizeof(c->pressure_trend), "falling");
  snprintf(c->pressure_status, sizeof(c->pressure_status), "Falling");
  snprintf(c->pressure_meaning, sizeof(c->pressure_meaning), "Unsettled weather ahead");
  snprintf(c->precip_label, sizeof(c->precip_label), "Rain");
  c->has_precip_now = true;
  c->precip_now = 0.0;
  c->has_precip_outlook = true;
  c->precip_outlook = metric ? 4.2 : 0.17;
  c->outlook_hours = 12;
  c->has_chance = true;
  c->chance = 80.0;
  snprintf(c->precip_status, sizeof(c->precip_status), "80%% chance");
  c->has_precip_detail = true;
  snprintf(c->precip_detail, sizeof(c->precip_detail), "Rain starting around 9 PM");
  c->alert_count = 0;
}
