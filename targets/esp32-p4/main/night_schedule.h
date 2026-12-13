#pragma once

#include <stdbool.h>
#include <time.h>

/*
 * Night-shift schedule maths, free of ESP-IDF so it compiles and is tested
 * natively (tests/test_night_schedule.c).
 *
 * The schedule produces a night level from 0.0 (day) to 1.0 (full night);
 * values in between are the slow evening and morning transitions.
 */

#define NIGHT_SCHEDULE_FADE_MINUTES 30

/* Sun altitude in degrees above the horizon (negative = below) for a UTC
 * moment and a location. Accurate to roughly 0.1 degree, plenty here. */
double night_schedule_sun_altitude(time_t utc, double latitude_deg, double longitude_deg);

/* Sun mode: day at sunrise/sunset altitude (-0.833 deg) and above, full night
 * at the end of civil twilight (-6 deg), linear in between. In the
 * Netherlands that is a 35-50 minute transition depending on the season. */
float night_schedule_sun_level(double sun_altitude_deg);

/* Fixed-times mode: full night inside [start, end) except for a fade of
 * fade_minutes after start and before end, so night never extends outside
 * the window. Minutes are since local midnight; start == end means always
 * night. fade_minutes 0 switches instantly. */
float night_schedule_times_level(int start_minutes, int end_minutes, int now_minutes, int fade_minutes);

/* Backlight percent for a night level, easing from day_percent to
 * night_percent geometrically (equal steps look equal to the eye). */
int night_schedule_backlight(float level, int day_percent, int night_percent);
