/*
 * Native test for main/night_schedule.c.
 *   cc -std=c11 -I../main test_night_schedule.c ../main/night_schedule.c -lm && ./a.out
 *
 * Sun reference times for De Bilt (52.10 N, 5.18 E) were computed with the
 * Python `astral` package (an independent NOAA implementation); the check
 * allows 2 minutes of slack.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include "night_schedule.h"

static int failures = 0;

#define CHECK(cond, ...)                                  \
  do {                                                    \
    if (!(cond)) {                                        \
      printf("FAIL %s:%d: ", __FILE__, __LINE__);         \
      printf(__VA_ARGS__);                                \
      printf("\n");                                       \
      failures++;                                         \
    }                                                     \
  } while (0)

static time_t utc(int year, int month, int day, int hour, int minute)
{
  struct tm t = { 0 };
  t.tm_year = year - 1900;
  t.tm_mon = month - 1;
  t.tm_mday = day;
  t.tm_hour = hour;
  t.tm_min = minute;
  return timegm(&t);
}

/* Minute (UTC) on that day at which the sun crosses `altitude` going down
 * (setting) or up (rising). */
static int crossing_minute(int y, int m, int d, double altitude, int setting)
{
  for (int minute = setting ? 12 * 60 : 0; minute < (setting ? 24 * 60 : 12 * 60); ++minute) {
    double a0 = night_schedule_sun_altitude(utc(y, m, d, 0, minute), 52.10, 5.18);
    double a1 = night_schedule_sun_altitude(utc(y, m, d, 0, minute + 1), 52.10, 5.18);
    if (setting ? (a0 >= altitude && a1 < altitude) : (a0 < altitude && a1 >= altitude)) {
      return minute + 1;
    }
  }
  return -1;
}

static void check_crossing(const char *label, int y, int m, int d, double altitude, int setting, int expect_utc_minute)
{
  int got = crossing_minute(y, m, d, altitude, setting);
  CHECK(abs(got - expect_utc_minute) <= 2, "%s: got %02d:%02d UTC, expected %02d:%02d",
        label, got / 60, got % 60, expect_utc_minute / 60, expect_utc_minute % 60);
}

int main(void)
{
  /* 2026-12-08: sunrise 07:34, sunset 15:27, civil dusk 16:08 (UTC). */
  check_crossing("dec sunrise", 2026, 12, 8, -0.833, 0, 7 * 60 + 34);
  check_crossing("dec sunset", 2026, 12, 8, -0.833, 1, 15 * 60 + 27);
  check_crossing("dec civil dusk", 2026, 12, 8, -6.0, 1, 16 * 60 + 8);
  /* 2026-06-21: sunrise 03:18, sunset 20:03, civil dusk 20:53 (UTC). */
  check_crossing("jun sunrise", 2026, 6, 21, -0.833, 0, 3 * 60 + 18);
  check_crossing("jun sunset", 2026, 6, 21, -0.833, 1, 20 * 60 + 3);
  check_crossing("jun civil dusk", 2026, 6, 21, -6.0, 1, 20 * 60 + 53);

  /* Sun level */
  CHECK(night_schedule_sun_level(10.0) == 0.0f, "high sun is day");
  CHECK(night_schedule_sun_level(-0.833) == 0.0f, "sunset itself is still day");
  CHECK(night_schedule_sun_level(-6.0) == 1.0f, "civil dusk is night");
  CHECK(night_schedule_sun_level(-20.0) == 1.0f, "deep night");
  float mid = night_schedule_sun_level(-3.4165);
  CHECK(fabsf(mid - 0.5f) < 0.01f, "halfway twilight ~0.5, got %f", mid);

  /* Midsummer far north: sun never reaches -6, so night never gets full. */
  float lapland = night_schedule_sun_level(night_schedule_sun_altitude(utc(2026, 6, 21, 22, 0), 69.0, 25.0));
  CHECK(lapland == 0.0f, "midnight sun stays day, got %f", lapland);

  /* Fixed times 22:00-06:00, 30 min fade */
  const int s = 22 * 60, e = 6 * 60;
  CHECK(night_schedule_times_level(s, e, 21 * 60 + 59, 30) == 0.0f, "before start");
  CHECK(night_schedule_times_level(s, e, 22 * 60, 30) > 0.0f, "fade begins at start");
  CHECK(night_schedule_times_level(s, e, 22 * 60 + 14, 30) == 0.5f, "half way at 22:14");
  CHECK(night_schedule_times_level(s, e, 22 * 60 + 29, 30) == 1.0f, "full at 22:29");
  CHECK(night_schedule_times_level(s, e, 2 * 60, 30) == 1.0f, "night at 02:00");
  CHECK(night_schedule_times_level(s, e, 5 * 60 + 45, 30) == 0.5f, "half way at 05:45");
  CHECK(night_schedule_times_level(s, e, 6 * 60, 30) == 0.0f, "day at end");
  CHECK(night_schedule_times_level(s, e, 12 * 60, 30) == 0.0f, "noon");
  CHECK(night_schedule_times_level(s, e, 23 * 60, 0) == 1.0f, "no fade is instant");
  CHECK(night_schedule_times_level(600, 600, 0, 30) == 1.0f, "start == end is always night");
  CHECK(night_schedule_times_level(600, 620, 610, 30) < 1.0f, "short window never full");

  /* Backlight */
  CHECK(night_schedule_backlight(0.0f, 100, 10) == 100, "day");
  CHECK(night_schedule_backlight(1.0f, 100, 10) == 10, "night");
  CHECK(night_schedule_backlight(0.5f, 100, 10) == 32, "geometric halfway, got %d", night_schedule_backlight(0.5f, 100, 10));
  CHECK(night_schedule_backlight(0.5f, 100, 0) == 50, "linear when off at night");

  if (failures == 0) {
    printf("night_schedule: all checks passed\n");
  }
  return failures == 0 ? 0 : 1;
}
