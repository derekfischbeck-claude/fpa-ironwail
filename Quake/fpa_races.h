/* Core race data from monster.txt. IDs follow file order, including the
 * player at index zero. All pointers are valid until FPA_RacesShutdown. */
#ifndef FPA_RACES_H
#define FPA_RACES_H
/* Angband list-mon-race-flags.h order. NONE is the unused zero slot. */
#define FPA_RACE_FLAGS(X) \
	X(NONE) X(UNIQUE) X(QUESTOR) X(MALE) X(FEMALE) \
	X(GROUP_AI) X(NAME_COMMA) X(CHAR_CLEAR) X(ATTR_RAND) X(ATTR_CLEAR) \
	X(ATTR_MULTI) X(ATTR_FLICKER) X(FORCE_DEPTH) X(FORCE_SLEEP) X(FORCE_EXTRA) \
	X(SEASONAL) X(UNAWARE) X(MULTIPLY) X(REGENERATE) X(FRIGHTENED) \
	X(NEVER_BLOW) X(NEVER_MOVE) X(RAND_25) X(RAND_50) X(MIMIC_INV) \
	X(STUPID) X(SMART) X(SPIRIT) X(POWERFUL) X(ONLY_GOLD) \
	X(ONLY_ITEM) X(DROP_40) X(DROP_60) X(DROP_1) X(DROP_2) \
	X(DROP_3) X(DROP_4) X(DROP_GOOD) X(DROP_GREAT) X(DROP_20) \
	X(INVISIBLE) X(COLD_BLOOD) X(EMPTY_MIND) X(WEIRD_MIND) X(OPEN_DOOR) \
	X(BASH_DOOR) X(PASS_WALL) X(KILL_WALL) X(SMASH_WALL) X(MOVE_BODY) \
	X(KILL_BODY) X(TAKE_ITEM) X(KILL_ITEM) X(CLEAR_WEB) X(PASS_WEB) \
	X(ORC) X(TROLL) X(GIANT) X(DRAGON) X(DEMON) \
	X(ANIMAL) X(EVIL) X(UNDEAD) X(NONLIVING) X(METAL) \
	X(HURT_LIGHT) X(HURT_ROCK) X(HURT_FIRE) X(HURT_COLD) X(IM_ACID) \
	X(IM_ELEC) X(IM_FIRE) X(IM_COLD) X(IM_POIS) X(IM_NETHER) \
	X(IM_WATER) X(IM_PLASMA) X(IM_NEXUS) X(IM_DISEN) X(NO_FEAR) \
	X(NO_STUN) X(NO_CONF) X(NO_SLEEP) X(NO_HOLD) X(NO_SLOW)
#define FPA_FLAG_ID(name) FPA_RF_##name,
enum { FPA_RACE_FLAGS(FPA_FLAG_ID) FPA_RF_MAX };
#undef FPA_FLAG_ID

typedef struct fpa_base_s {
	const struct fpa_base_s *next;
	const char *name, *description;
	int pain;
	char glyph;
	unsigned char flags[FPA_RF_MAX];
} fpa_base_t;

typedef struct {
	const fpa_base_t *base;
	char glyph;
	unsigned char flags[FPA_RF_MAX];
	int ridx;
	const char *name;
	int speed, avg_hp, light, hearing, smell, ac, sleep;
	int level, rarity, mexp, freq_innate, freq_spell, spell_power;
} fpa_race_t;

int FPA_BasesInit (char *text);
const fpa_base_t *FPA_MonsterBases (void);
int FPA_RacesInit (char *text);
void FPA_RacesShutdown (void);
const fpa_race_t *FPA_RaceByIndex (int ridx);
const fpa_race_t *FPA_LookupMonster (const char *name);
#endif
