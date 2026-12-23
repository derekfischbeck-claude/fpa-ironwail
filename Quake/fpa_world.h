/* Angband's world.txt level directory, independent of the loaded map. */
#ifndef FPA_WORLD_H
#define FPA_WORLD_H

typedef struct fpa_world_level {
	int depth;
	const char *name;
	const char *up, *down; /* NULL for None */
} fpa_world_level_t;

/* Parses a writable buffer, retaining no references to it. Returns zero
 * on success or a line number on failure. Results live until shutdown. */
int FPA_WorldInit (char *text);
void FPA_WorldShutdown (void);
const fpa_world_level_t *FPA_LevelByName (const char *name);
const fpa_world_level_t *FPA_LevelByDepth (int depth);
#endif
