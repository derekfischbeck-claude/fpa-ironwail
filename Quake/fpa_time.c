/**
 * \file fpa_time.c
 * \brief Time and energy adapted from Angband game-world.c
 *
 * Copyright (c) 1997 Ben Harrison, James E. Wilson, Robert A. Koeneke
 *
 * This work is free software; you can redistribute it and/or modify it
 * under the terms of either:
 *
 * a) the GNU General Public License as published by the Free Software
 *    Foundation, version 2, or
 *
 * b) the "Angband licence":
 *    This software may be copied and distributed for educational, research,
 *    and not for profit purposes provided that this copyright and statement
 *    are included in all such copies.  Other copyrights may also apply.
 */

#include "fpa_time.h"
#include "fpa_constants.h"
#include <limits.h>
#include <math.h>

static const uint8_t extract_energy[200] =
{
	/* Slow */     1,  1,  1,  1,  1,  1,  1,  1,  1,  1,
	/* Slow */     1,  1,  1,  1,  1,  1,  1,  1,  1,  1,
	/* Slow */     1,  1,  1,  1,  1,  1,  1,  1,  1,  1,
	/* Slow */     1,  1,  1,  1,  1,  1,  1,  1,  1,  1,
	/* Slow */     1,  1,  1,  1,  1,  1,  1,  1,  1,  1,
	/* Slow */     1,  1,  1,  1,  1,  1,  1,  1,  1,  1,
	/* S-50 */     1,  1,  1,  1,  1,  1,  1,  1,  1,  1,
	/* S-40 */     2,  2,  2,  2,  2,  2,  2,  2,  2,  2,
	/* S-30 */     2,  2,  2,  2,  2,  2,  2,  3,  3,  3,
	/* S-20 */     3,  3,  3,  3,  3,  4,  4,  4,  4,  4,
	/* S-10 */     5,  5,  5,  5,  6,  6,  7,  7,  8,  9,
	/* Norm */    10, 11, 12, 13, 14, 15, 16, 17, 18, 19,
	/* F+10 */    20, 21, 22, 23, 24, 25, 26, 27, 28, 29,
	/* F+20 */    30, 31, 32, 33, 34, 35, 36, 36, 37, 37,
	/* F+30 */    38, 38, 39, 39, 40, 40, 40, 41, 41, 41,
	/* F+40 */    42, 42, 42, 43, 43, 43, 44, 44, 44, 44,
	/* F+50 */    45, 45, 45, 45, 45, 46, 46, 46, 46, 46,
	/* F+60 */    47, 47, 47, 47, 47, 48, 48, 48, 48, 48,
	/* F+70 */    49, 49, 49, 49, 49, 49, 49, 49, 49, 49,
	/* Fast */    49, 49, 49, 49, 49, 49, 49, 49, 49, 49,
};

/* game-world.c turn_energy, clamped as in fpa/fpa-level.c player_turn_ms. */
int FPA_TurnEnergy (int speed)
{
	const struct angband_constants *z = FPA_Constants ();
	if (!z || !z->move_energy)
		return -1;
	if (speed < 0) speed = 0;
	if (speed > 199) speed = 199;
	return extract_energy[speed] * z->move_energy / 100;
}

/* fpa/fpa-server.c set_tuning and the TICK handler. */
double FPA_GameTurnSeconds (double normal_turn_seconds)
{
	int energy = FPA_TurnEnergy (110);
	if (energy <= 0 || !isfinite(normal_turn_seconds) || normal_turn_seconds <= 0)
		return -1;
	return normal_turn_seconds * energy / FPA_Constants ()->move_energy;
}

double FPA_PlayerTurnMilliseconds (int speed, double game_turn_seconds)
{
	int energy = FPA_TurnEnergy (speed);
	if (energy < 0 || !isfinite(game_turn_seconds) || game_turn_seconds <= 0)
		return -1;
	return game_turn_seconds * 1000.0 * FPA_Constants ()->move_energy / (energy ? energy : 1);
}

int FPA_TurnsDue (int ticks, double game_turn_seconds, double *balance)
{
	double turns;
	int due;
	if (ticks < 0 || !isfinite(game_turn_seconds) || game_turn_seconds <= 0)
		return -1;
	turns = *balance + ticks * (1.0 / 35) / game_turn_seconds;
	if (!isfinite(turns) || turns < -1e-9 || turns + 1e-9 > INT_MAX)
		return -1;
	due = (int)(turns + 1e-9);
	*balance = turns - due;
	return due;
}

/* How far the sky has turned through its day, as a fraction, at a fraction p
 * of the day's clock (0 sunrise). The sun lingers near the horizon and hurries
 * through the night (DESIGN.md "Longer dawn and dusk, a shorter night"): dawn
 * takes the clock's first and last sixteenth round sunrise, the day dp of it,
 * dusk an eighth, the night the rest; the sky's speed in each (vt in dawn and
 * dusk, vd by day, vn by night, 1 the day's average) eased from one to the
 * next over 5 minutes. The engine has the same (gl_rlight.c FPA_SkyWarp). */
static double fpa_sky_warp(double p, double dp, double vt, double vd, double vn)
{
	const double h = 1 / 48.0, b = 1 / 16.0 + dp;
	const double x[10] = { 0, 1 / 16.0 - h, 1 / 16.0 + h, b - h, b + h,
		b + 1 / 8.0 - h, b + 1 / 8.0 + h, 15 / 16.0 - h, 15 / 16.0 + h, 1 };
	const double v[10] = { vt, vt, vd, vd, vt, vt, vn, vn, vt, vt };
	double s = 0;
	int i;

	p -= floor(p);
	for (i = 0; i < 9 && p > x[i]; i++) {
		double w = fmin(p, x[i + 1]) - x[i];
		double vb = v[i] + (v[i + 1] - v[i]) * w / (x[i + 1] - x[i]);
		s += (v[i] + vb) / 2 * w;
	}
	return s;
}

#define FPA_TAU 6.28318530717959
#define FPA_RAD(a) ((a) * FPA_TAU / 360.0)

/* The sun on the Earth's tilt (DESIGN.md "The sun follows the Earth's tilt"):
 * the town at Marquette's latitude, the axis tilted 23.44 degrees, the year
 * starting on 1 March (spring) with the equinox 19 days in. The engine has
 * the same (gl_rlight.c). */
#define FPA_LATITUDE 46.5
#define FPA_TILT 23.44
#define FPA_EQUINOX (19.0 / 365.0)

/* Hours from sunrise to sunset at declination dec: the sun's top edge on the
 * horizon, its middle 0.833 degrees below it (its half-width and the air's
 * bending there), as almanacs count it */
static double fpa_daylight_hours(double dec)
{
	double lat = FPA_RAD(FPA_LATITUDE);
	double c = (sin(FPA_RAD(-0.833)) - sin(lat) * sin(dec)) / (cos(lat) * cos(dec));
	return acos(fmin(1.0, fmax(-1.0, c))) * 48 / FPA_TAU;
}

/* The sine of a body's seen height from the sine s of its true one: the air
 * bends its light down to us, lifting it 34 arcminutes on the horizon, 5 at
 * 10 degrees up, nearly none overhead (Saemundsson's formula, from the true
 * height); the lift easing off below the horizon, gone 3 degrees down. The
 * engine has the same (gl_rlight.c FPA_Refract). */
static double fpa_refract(double s)
{
	double h = asin(fmin(1.0, fmax(-1.0, s))) * 360 / FPA_TAU;
	double k = fmax(h, -1.0), lift;
	lift = 1.02 / tan(FPA_RAD(k + 10.3 / (k + 5.11))) / 60;
	if (h < -1.0) lift *= fmax(0.0, (h + 3) / 2);
	return sin(FPA_RAD(fmin(90.0, h + lift)));
}

/* The sun's hour at turn t, as a fraction of the real day (0 midnight, 0.5
 * noon). The day's clock starts at sunrise; dawn and dusk (the golden hour
 * and civil twilight, 1.5 real hours each) take 15 minutes of the 2 hours, the
 * other 90 shared so that an hour of real day counts twice an hour of night:
 * at the equinox day 60 minutes and night 30, in June 72 and 18, in December
 * 44 and 46. */
static double fpa_sun_time(double p, double dec)
{
	double light = fpa_daylight_hours(dec);
	double d = fmax(0.0, light - 1.5) / 24, n = fmax(0.0, 22.5 - light) / 24;
	double dp = 0.75 * 2 * d / (2 * d + n), np = 0.75 - dp;
	double s = fpa_sky_warp(p, dp, 0.5, d / fmax(dp, 1e-6), n / fmax(np, 1e-6));
	return fmod(0.5 - light / 48 + s + 1, 1.0);
}

/* The sine of a body's height in the sky at declination dec and hour h (as
 * fpa_sun_time) */
static double fpa_height(double dec, double h)
{
	double lat = FPA_RAD(FPA_LATITUDE);
	return sin(lat) * sin(dec) + cos(lat) * cos(dec) * cos(FPA_TAU * (h - 0.5));
}

/* The light a clear day gives the plants (visible light, by the sun's height
 * over the whole day), 1 for midsummer */
static double fpa_daylight(double dec)
{
	double lat = FPA_RAD(FPA_LATITUDE), light = 0, most = 0;
	int i;
	for (i = 0; i < 48; i++) {
		double h = cos(FPA_TAU * (i + 0.5) / 48);
		light += pow(fmax(0.0, sin(lat) * sin(dec) + cos(lat) * cos(dec) * h), 1.15);
		most += pow(fmax(0.0, sin(lat) * sin(FPA_RAD(FPA_TILT)) + cos(lat) * cos(FPA_RAD(FPA_TILT)) * h), 1.15);
	}
	return light / most;
}

/* game-world.c is_daytime, calendar, sun and moon. Angband's daytime
 * flag uses half the day even when the visible sunset is seasonal. */
int FPA_CalendarAt (int32_t turn, int season_days, int moon_days, fpa_calendar_t *out)
{
	const struct angband_constants *z = FPA_Constants ();
	int64_t day, year, cycle;
	double angle, dec, phase;

	if (!z || !z->day_length || turn < 0)
		return 0;
	if (season_days < 1) season_days = 1;
	if (moon_days < 1) moon_days = 1;
	day = 10 * z->day_length;
	year = 4 * day * season_days;
	cycle = day * moon_days;
	out->day_turns = (int)day;
	out->day = (int)(turn / day);
	out->season = (out->day / season_days) % 4;
	out->daytime = (turn % day) < day / 2;
	out->time_of_day = (int)((turn % day) * 1000 / day);
	out->moon_phase = (int)((turn % cycle) * 1000 / cycle);
	out->year = (turn % year) / (double)year;

	angle = turn / (double)year - FPA_EQUINOX;
	dec = FPA_RAD(FPA_TILT) * sin(FPA_TAU * angle);
	out->sun_time = fpa_sun_time((turn % day) / (double)day, dec);
	out->sun_height = fpa_refract(fpa_height(dec, out->sun_time));
	out->daylight = fpa_daylight(dec);
	phase = out->moon_phase / 1000.0;
	dec = FPA_RAD(FPA_TILT) * sin(FPA_TAU * (angle + phase));
	out->moon_height = fpa_refract(fpa_height(dec, out->sun_time - phase));
	return 1;
}
