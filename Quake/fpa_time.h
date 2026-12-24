/* CPU-side Angband time calculations. No simulation or rendering state. */
#ifndef FPA_TIME_H
#define FPA_TIME_H
#include <stdint.h>

typedef struct {
	int day_turns, day, season, daytime;
	int time_of_day, moon_phase; /* per mille, from dawn and new moon */
	double year, sun_time;       /* fractions, from March 1 and midnight */
	double sun_height, moon_height; /* sine of apparent elevation */
	double daylight;             /* plant light relative to midsummer */
} fpa_calendar_t;

/* Use loaded constants. Invalid or missing timing inputs return -1. */
int FPA_TurnEnergy (int speed);
double FPA_GameTurnSeconds (double normal_turn_seconds);
double FPA_PlayerTurnMilliseconds (int speed, double game_turn_seconds);

/* Input is a batch of 35 Hz world ticks. The caller owns the fractional
 * turn balance, initially zero. No world turns are executed here. */
int FPA_TurnsDue (int ticks, double game_turn_seconds, double *balance);

/* Returns 1 on success, 0 if the calendar is unavailable. */
int FPA_CalendarAt (int32_t turn, int season_days, int moon_days, fpa_calendar_t *out);
#endif
