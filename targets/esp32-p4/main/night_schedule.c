#include "night_schedule.h"

#include <math.h>

#define DEG_TO_RAD (M_PI / 180.0)
#define RAD_TO_DEG (180.0 / M_PI)

#define SUN_ALTITUDE_DAY (-0.833)    /* sunrise/sunset incl. refraction */
#define SUN_ALTITUDE_NIGHT (-6.0)    /* end of civil twilight */

static double wrap_degrees(double value)
{
  value = fmod(value, 360.0);
  return value < 0.0 ? value + 360.0 : value;
}

double night_schedule_sun_altitude(time_t utc, double latitude_deg, double longitude_deg)
{
  /* Days since J2000.0 (2000-01-01 12:00 UTC). */
  double n = ((double) utc / 86400.0) + 2440587.5 - 2451545.0;

  double mean_longitude = wrap_degrees(280.460 + 0.9856474 * n);
  double mean_anomaly = wrap_degrees(357.528 + 0.9856003 * n) * DEG_TO_RAD;
  double ecliptic_longitude = (mean_longitude
    + 1.915 * sin(mean_anomaly)
    + 0.020 * sin(2.0 * mean_anomaly)) * DEG_TO_RAD;
  double obliquity = (23.439 - 0.0000004 * n) * DEG_TO_RAD;

  double declination = asin(sin(obliquity) * sin(ecliptic_longitude));
  double right_ascension = atan2(cos(obliquity) * sin(ecliptic_longitude), cos(ecliptic_longitude));

  double sidereal_deg = wrap_degrees(280.46061837 + 360.98564736629 * n + longitude_deg);
  double hour_angle = (sidereal_deg * DEG_TO_RAD) - right_ascension;

  double latitude = latitude_deg * DEG_TO_RAD;
  double sin_altitude = sin(latitude) * sin(declination)
    + cos(latitude) * cos(declination) * cos(hour_angle);
  if (sin_altitude > 1.0) sin_altitude = 1.0;
  if (sin_altitude < -1.0) sin_altitude = -1.0;
  return asin(sin_altitude) * RAD_TO_DEG;
}

float night_schedule_sun_level(double sun_altitude_deg)
{
  if (sun_altitude_deg >= SUN_ALTITUDE_DAY) {
    return 0.0f;
  }
  if (sun_altitude_deg <= SUN_ALTITUDE_NIGHT) {
    return 1.0f;
  }
  return (float) ((SUN_ALTITUDE_DAY - sun_altitude_deg) / (SUN_ALTITUDE_DAY - SUN_ALTITUDE_NIGHT));
}

float night_schedule_times_level(int start_minutes, int end_minutes, int now_minutes, int fade_minutes)
{
  const int day = 24 * 60;
  if (start_minutes < 0 || end_minutes < 0 || now_minutes < 0) {
    return 0.0f;
  }
  if (start_minutes == end_minutes) {
    return 1.0f;
  }

  int length = (end_minutes - start_minutes + day) % day;
  int since_start = (now_minutes - start_minutes + day) % day;
  if (since_start >= length) {
    return 0.0f;
  }
  if (fade_minutes <= 0) {
    return 1.0f;
  }

  int until_end = length - since_start;
  /* +1: the minute that starts at the boundary already counts. */
  float in = (float) (since_start + 1) / (float) fade_minutes;
  float out = (float) until_end / (float) fade_minutes;
  float level = in < out ? in : out;
  return level > 1.0f ? 1.0f : level;
}

int night_schedule_backlight(float level, int day_percent, int night_percent)
{
  if (level <= 0.0f) {
    return day_percent;
  }
  if (level >= 1.0f) {
    return night_percent;
  }
  if (night_percent <= 0 || day_percent <= 0) {
    return (int) lroundf((float) day_percent + ((float) night_percent - (float) day_percent) * level);
  }
  double ratio = (double) night_percent / (double) day_percent;
  return (int) lround((double) day_percent * pow(ratio, (double) level));
}
