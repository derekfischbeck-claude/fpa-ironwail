/* Link with fpa_constants.c and fpa_time.c. Arguments are constants.txt
 * and the text output of angband_time_reference.c for the same file. */
#include "../Quake/fpa_constants.h"
#include "../Quake/fpa_time.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#define CHECK(expr) do { if (!(expr)) { \
	fprintf(stderr, "line %d, sample %d: %s\n", __LINE__, count, #expr); return 1; \
} } while (0)

int main(int argc, char **argv)
{
	FILE *file;
	long size;
	char *data;
	int count = 0, i, t, season, moon, energy, total;
	double seconds, balance = 0, worst = 0;
	fpa_calendar_t c, ref;

	CHECK(!FPA_CalendarAt(0, 7, 7, &c));
	CHECK(FPA_TurnEnergy(110) == -1);
	CHECK(argc == 3 && (file = fopen(argv[1], "rb")) != NULL);
	CHECK(!fseek(file, 0, SEEK_END));
	size = ftell(file);
	CHECK(size > 0);
	rewind(file);
	data = malloc(size + 1);
	CHECK(data && fread(data, 1, size, file) == (size_t)size);
	fclose(file);
	data[size] = 0;
	CHECK(!FPA_ConstantsInit(data));
	free(data);

	CHECK((file = fopen(argv[2], "r")) != NULL);
	for (i = 0; i < 200; i++) {
		CHECK(fscanf(file, "%d", &energy) == 1);
		CHECK(FPA_TurnEnergy(i) == energy);
	}
	CHECK(FPA_TurnEnergy(-1) == FPA_TurnEnergy(0));
	CHECK(FPA_TurnEnergy(200) == FPA_TurnEnergy(199));
	while (fscanf(file, "%d", &t) == 1) {
		CHECK(fscanf(file, "%d%d%d%d%d%d%d%d%lf%lf%lf%lf%lf",
			&season, &moon, &ref.day_turns, &ref.day, &ref.season, &ref.daytime,
			&ref.time_of_day, &ref.moon_phase, &ref.year, &ref.sun_time,
			&ref.sun_height, &ref.moon_height, &ref.daylight) == 13);
		CHECK(FPA_CalendarAt(t, season, moon, &c));
		CHECK(c.day_turns == ref.day_turns && c.day == ref.day);
		CHECK(c.season == ref.season && c.daytime == ref.daytime);
		CHECK(c.time_of_day == ref.time_of_day && c.moon_phase == ref.moon_phase);
#define COMPARE(field) do { double err = fabs(c.field - ref.field); \
	CHECK(err < 1e-10); if (err > worst) worst = err; } while (0)
		COMPARE(year);
		COMPARE(sun_time);
		COMPARE(sun_height);
		COMPARE(moon_height);
		COMPARE(daylight);
#undef COMPARE
		++count;
	}
	CHECK(feof(file) && !ferror(file) && count == 4 * 57 * 48 * 3);
	fclose(file);

	seconds = FPA_GameTurnSeconds(0.6);
	CHECK(fabs(seconds - 0.06) < 1e-12);
	CHECK(fabs(FPA_PlayerTurnMilliseconds(110, seconds) - 600) < 1e-9);
	CHECK(FPA_TurnsDue(21, seconds, &balance) == 10);
	CHECK(FPA_TurnsDue(-1, seconds, &balance) == -1);
	CHECK(FPA_TurnsDue(1, 0, &balance) == -1);
	for (i = 1; i <= 35; ++i) {
		int ticks = 35 * 7200;
		total = 0;
		balance = 0;
		while (ticks) {
			int batch = ticks < i ? ticks : i;
			total += FPA_TurnsDue(batch, seconds, &balance);
			ticks -= batch;
		}
		CHECK(total == c.day_turns && fabs(balance) < 1e-9);
	}
	FPA_ConstantsShutdown();
	CHECK(!FPA_CalendarAt(0, 7, 7, &c));
	printf("200 speeds, %d calendar samples, max error %.9g, 35 tick batches passed\n", count, worst);
	return 0;
}
