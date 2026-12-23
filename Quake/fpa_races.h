/* Core race data from monster.txt. IDs follow file order, including the
 * player at index zero. All pointers are valid until FPA_RacesShutdown. */
#ifndef FPA_RACES_H
#define FPA_RACES_H
typedef struct {
	int ridx;
	const char *name;
	int speed, avg_hp, light, hearing, smell, ac, sleep;
	int level, rarity, mexp, freq_innate, freq_spell, spell_power;
} fpa_race_t;

int FPA_RacesInit (char *text);
void FPA_RacesShutdown (void);
const fpa_race_t *FPA_RaceByIndex (int ridx);
const fpa_race_t *FPA_LookupMonster (const char *name);
#endif
