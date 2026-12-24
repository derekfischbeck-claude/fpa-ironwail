/* Link with Quake/fpa_world.c. Pass Angband 4.2.6 world.txt.
 * Define ANGBAND_REFERENCE and link the server test core for direct parity. */
#ifdef ANGBAND_REFERENCE
#include "angband.h"
#include "init.h"
#include "game-world.h"
#include "parser.h"
int forcepath, verbose;
#endif
#include "../Quake/fpa_world.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { \
	fprintf(stderr, "line %d: %s\n", __LINE__, #expr); return 1; \
} } while (0)

static int same(const char *a, const char *b)
{
	return a && b ? !strcmp(a, b) : a == b;
}

int main(int argc, char **argv)
{
	FILE *file;
	char *data;
	long size;
	int depth;
	char missing_down[] = "# test\r\nlevel:0:Town:None:Missing\r\n";
	char missing_up[] = "level:0:Town:None:Below\nlevel:1:Below:Missing:None";
	char malformed[] = "level:0:Town:None:None\nlevel:bad:Below:Town:None";
	char blank[] = "  # comment\n";
	char custom[] = " level:9:Old Mill:None:Cellar\r\nlevel:25:Cellar:Old Mill:None";
	const fpa_world_level_t *level;
#ifdef ANGBAND_REFERENCE
	struct parser *parser = world_parser.init();
	char line[1024];
#endif
	FPA_WorldShutdown();
	CHECK(FPA_WorldInit(missing_down) == 2);
	CHECK(FPA_WorldInit(missing_up) == 2);
	CHECK(FPA_WorldInit(malformed) == 2);
	CHECK(FPA_WorldInit(blank) != 0);
	CHECK(!FPA_LevelByName("Town") && !FPA_LevelByDepth(0));
	CHECK(!FPA_WorldInit(custom));
	level = FPA_LevelByName("Old Mill");
	CHECK(level && level->depth == 9 && FPA_LevelByName(level->down) == FPA_LevelByDepth(25));
	CHECK(!FPA_WorldInit(custom) && FPA_LevelByDepth(9) == level);
	FPA_WorldShutdown();

	CHECK(argc == 2 && (file = fopen(argv[1], "rb")) != NULL);
#ifdef ANGBAND_REFERENCE
	while (fgets(line, sizeof(line), file)) {
		line[strcspn(line, "\r\n")] = 0;
		CHECK(!parser_parse(parser, line));
	}
	CHECK(!ferror(file) && !world_parser.finish(parser));
#endif
	CHECK(!fseek(file, 0, SEEK_END));
	size = ftell(file);
	CHECK(size > 0);
	rewind(file);
	data = malloc(size + 1);
	CHECK(data && fread(data, 1, size, file) == (size_t)size);
	fclose(file);
	data[size] = 0;
	CHECK(!FPA_WorldInit(data));
	free(data);

	for (depth = 0; depth < 128; ++depth) {
		const fpa_world_level_t *up = FPA_LevelByDepth(depth - 1);
		const fpa_world_level_t *down = FPA_LevelByDepth(depth + 1);
		level = FPA_LevelByDepth(depth);
		CHECK(level && level == FPA_LevelByName(level->name));
		CHECK(same(level->up, up ? up->name : NULL));
		CHECK(same(level->down, down ? down->name : NULL));
#ifdef ANGBAND_REFERENCE
		{
			struct level *ref = level_by_depth(depth);
			CHECK(ref && ref == level_by_name(level->name));
			CHECK(same(ref->up, level->up) && same(ref->down, level->down));
		}
#endif
	}
	CHECK(!FPA_LevelByDepth(-1) && !FPA_LevelByDepth(128));
	CHECK(!FPA_LevelByName(NULL) && !FPA_LevelByName("town"));
#ifdef ANGBAND_REFERENCE
	world_parser.cleanup();
#endif
	FPA_WorldShutdown();
	FPA_WorldShutdown();
	CHECK(!FPA_LevelByName("Town") && !FPA_LevelByDepth(127));
	puts("128 level names, depths and links passed");
	return 0;
}
