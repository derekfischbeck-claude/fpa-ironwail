/* Standalone CPU test. Compile with Quake/fpa_constants.c, pass the
 * Angband 4.2.6 lib/gamedata/constants.txt path as the only argument. */
#include "../Quake/fpa_constants.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { \
	fprintf(stderr, "line %d: %s\n", __LINE__, #expr); return 1; \
} } while (0)

int main(int argc, char **argv)
{
	static const char *bad[] = {
		"world:day-length:-1", "world:day-length:65536",
		"world:unknown:1", "world:day-length:abc",
		"o-melee-critical-level:0:1:HIT_GOOD",
		"o-ranged-critical-level:1:-1:HIT_GOOD",
		"melee-critical-level:1:2:3:BAD_MESSAGE",
		"ranged-critical-level:1:2:3:HIT_GOOD" /* previous -1 becomes interior */
	};
	FILE *file;
	char *original, *copy, *line;
	long size;
	size_t i;
	const struct angband_constants *z;

	CHECK(argc == 2);
	file = fopen(argv[1], "rb");
	CHECK(file && !fseek(file, 0, SEEK_END));
	size = ftell(file);
	CHECK(size > 0);
	rewind(file);
	original = malloc(size + 1);
	copy = malloc(size + 128);
	CHECK(original && copy);
	CHECK(fread(original, 1, size, file) == (size_t)size);
	fclose(file);
	original[size] = 0;

	FPA_ConstantsShutdown();
	for (i = 0; i < sizeof(bad)/sizeof(*bad); ++i) {
		sprintf(copy, "%s\n%s", original, bad[i]);
		CHECK(FPA_ConstantsInit(copy) && !FPA_Constants());
		FPA_ConstantsShutdown();
	}
	strcpy(copy, original);
	line = strstr(copy, "world:day-length:");
	CHECK(line);
	*line = '#';
	CHECK(FPA_ConstantsInit(copy) && !FPA_Constants());

	strcpy(copy, original);
	CHECK(!FPA_ConstantsInit(copy));
	z = FPA_Constants();
	CHECK(z && z->day_length == 12000 && z->move_energy == 100);
	CHECK(z->level_monster_max == 1024 && z->max_depth == 128 && z->max_obj_depth == 100);
	CHECK(z->m_crit_level_head && z->m_crit_level_head->cutoff == 400);
	CHECK(z->r_crit_level_head && z->r_crit_level_head->cutoff == 500);
	CHECK(z->o_m_crit_level_head && z->o_m_crit_level_head->chance == 40);
	CHECK(z->o_r_crit_level_head && z->o_r_crit_level_head->chance == 50);
	CHECK(!FPA_ConstantsInit(copy) && FPA_Constants() == z);
	FPA_ConstantsShutdown();
	FPA_ConstantsShutdown();
	CHECK(!FPA_Constants());

	/* No critical hits is a valid configuration. */
	strcpy(copy, original);
	for (line = copy; line && *line; ) {
		char *next = strchr(line, '\n');
		char *level = strstr(line, "-critical-level:");
		if (level && (!next || level < next))
			*line = '#';
		line = next ? next + 1 : NULL;
	}
	CHECK(!FPA_ConstantsInit(copy));
	z = FPA_Constants();
	CHECK(!z->m_crit_level_head && !z->r_crit_level_head);
	CHECK(!z->o_m_crit_level_head && !z->o_r_crit_level_head);
	FPA_ConstantsShutdown();
	free(copy);
	free(original);
	puts("Angband constants tests passed");
	return 0;
}
