/* Build with the Angband unit-test core, without its main. Write the
 * reference data to stdout for native_time.c. No game or socket needed. */
#include "angband.h"
#include "init.h"
#include "parser.h"
#include "game-world.h"

int forcepath, verbose; /* test-utils.c */

static void sample(int32_t t)
{
	turn = t;
	printf("%d %d %d %ld %d %d %d %d %d %.17g %.17g %.17g %.17g %.17g\n",
		(int)t, fpa_season_days, fpa_moon_days, fpa_day_length(), fpa_day(t),
		fpa_season(t), is_daytime(), fpa_time_of_day(t), fpa_moon_phase(t),
		fpa_year(t), fpa_sun_time(t), fpa_sun_height(t), fpa_moon_height(t),
		fpa_daylight(t));
}

int main(int argc, char **argv)
{
	static const int periods[][2] = {{7,7}, {3,11}, {1,1}, {0,0}};
	FILE *file;
	struct parser *p;
	char line[2048];
	int i, day, part;
	if (argc != 2 || !(file = fopen(argv[1], "r")))
		return 1;
	p = constants_parser.init();
	while (fgets(line, sizeof(line), file)) {
		line[strcspn(line, "\r\n")] = 0;
		if (parser_parse(p, line))
			return 1;
	}
	if (ferror(file) || constants_parser.finish(p))
		return 1;
	fclose(file);

	for (i = 0; i < 200; ++i)
		printf("%d\n", turn_energy(i));
	for (i = 0; i < 4; ++i) {
		fpa_season_days = periods[i][0];
		fpa_moon_days = periods[i][1];
		for (day = 0; day < 57; ++day) {
			for (part = 0; part < 48; ++part) {
				int32_t t = day * fpa_day_length() + part * fpa_day_length() / 48;
				if (t) sample(t - 1);
				sample(t);
				sample(t + 1);
			}
		}
		sample(INT32_MAX);
	}
	constants_parser.cleanup();
	return 0;
}
