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

/* Angband list-mon-spells.h order, including innate attacks. */
#define FPA_SPELL_FLAGS(X) \
	X(NONE) X(SHRIEK) X(WHIP) X(SPIT) X(SHOT) \
	X(ARROW) X(BOLT) X(BR_ACID) X(BR_ELEC) X(BR_FIRE) \
	X(BR_COLD) X(BR_POIS) X(BR_NETH) X(BR_LIGHT) X(BR_DARK) \
	X(BR_SOUN) X(BR_CHAO) X(BR_DISE) X(BR_NEXU) X(BR_TIME) \
	X(BR_INER) X(BR_GRAV) X(BR_SHAR) X(BR_PLAS) X(BR_WALL) \
	X(BR_MANA) X(BOULDER) X(WEAVE) X(BA_ACID) X(BA_ELEC) \
	X(BA_FIRE) X(BA_COLD) X(BA_POIS) X(BA_SHAR) X(BA_NETH) \
	X(BA_WATE) X(BA_MANA) X(BA_HOLY) X(BA_DARK) X(BA_LIGHT) \
	X(STORM) X(DRAIN_MANA) X(MIND_BLAST) X(BRAIN_SMASH) X(WOUND) \
	X(BO_ACID) X(BO_ELEC) X(BO_FIRE) X(BO_COLD) X(BO_POIS) \
	X(BO_NETH) X(BO_WATE) X(BO_MANA) X(BO_PLAS) X(BO_ICE) \
	X(MISSILE) X(BE_ELEC) X(BE_NETH) X(SCARE) X(BLIND) \
	X(CONF) X(SLOW) X(HOLD) X(HASTE) X(HEAL) \
	X(HEAL_KIN) X(BLINK) X(TPORT) X(TELE_TO) X(TELE_SELF_TO) \
	X(TELE_AWAY) X(TELE_LEVEL) X(DARKNESS) X(TRAPS) X(FORGET) \
	X(SHAPECHANGE) X(S_KIN) X(S_HI_DEMON) X(S_MONSTER) X(S_MONSTERS) \
	X(S_ANIMAL) X(S_SPIDER) X(S_HOUND) X(S_HYDRA) X(S_AINU) \
	X(S_DEMON) X(S_UNDEAD) X(S_DRAGON) X(S_HI_UNDEAD) X(S_HI_DRAGON) \
	X(S_WRAITH) X(S_UNIQUE)
#define FPA_SPELL_ID(name) FPA_RSF_##name,
enum { FPA_SPELL_FLAGS(FPA_SPELL_ID) FPA_RSF_MAX };
#undef FPA_SPELL_ID

typedef struct fpa_pain_s {
	const struct fpa_pain_s *next;
	int index;
	const char *messages[7];
} fpa_pain_t;

typedef struct fpa_base_s {
	const struct fpa_base_s *next;
	const char *name, *description;
	const fpa_pain_t *pain;
	char glyph;
	unsigned char flags[FPA_RF_MAX];
} fpa_base_t;

typedef struct fpa_action_s {
	const char *text;
	const struct fpa_action_s *next;
} fpa_action_t;

typedef struct fpa_method_s {
	const struct fpa_method_s *next;
	const char *name, *description;
	const fpa_action_t *actions;
	int cut, stun, miss, phys, msgt, num_messages;
} fpa_method_t;

typedef struct {
	const fpa_method_t *method;
	const char *effect;
	int base, dice, sides, m_bonus;
} fpa_blow_t;

typedef struct fpa_drop_s {
	const struct fpa_drop_s *next;
	int tval, sval, kidx; /* Category drops have sval 0 and kidx -1. */
	unsigned int percent_chance, min, max;
} fpa_drop_t;

/* Values match monster.h monster_group_role. */
typedef enum {
	FPA_GROUP_SERVANT = 1, FPA_GROUP_BODYGUARD, FPA_GROUP_MEMBER
} fpa_group_role_t;

typedef struct fpa_friend_s {
	const struct fpa_friend_s *next;
	const struct fpa_race_s *race;
	const fpa_base_t *base;
	fpa_group_role_t role;
	unsigned int percent_chance;
	int dice, sides;
} fpa_friend_t;

typedef struct fpa_mimic_s {
	const struct fpa_mimic_s *next;
	int tval, sval, kidx;
} fpa_mimic_t;

typedef struct fpa_shape_s {
	const struct fpa_shape_s *next;
	const struct fpa_race_s *race;
	const fpa_base_t *base;
} fpa_shape_t;

typedef struct fpa_color_cycle_s {
	const struct fpa_color_cycle_s *next;
	const char *key; /* group:name */
	unsigned char steps[32];
	unsigned int count;
} fpa_color_cycle_t;

typedef enum {
	FPA_ALTMSG_SEEN, FPA_ALTMSG_UNSEEN, FPA_ALTMSG_MISS
} fpa_altmsg_type_t;

typedef struct fpa_altmsg_s {
	const struct fpa_altmsg_s *next;
	const char *message;
	fpa_altmsg_type_t type;
	int spell;
} fpa_altmsg_t;

typedef struct fpa_race_s {
	const fpa_altmsg_t *spell_msgs;
	unsigned char d_attr;
	const fpa_color_cycle_t *color_cycle;
	const fpa_shape_t *shapes;
	int num_shapes;
	const fpa_mimic_t *mimic_kinds;
	const fpa_base_t *base;
	const fpa_friend_t *friends, *friends_base;
	const fpa_drop_t *drops;
	const fpa_blow_t *blows;
	int blow_count;
	char glyph;
	unsigned char flags[FPA_RF_MAX];
	unsigned char spell_flags[FPA_RSF_MAX];
	int ridx;
	const char *name, *plural, *description;
	int speed, avg_hp, light, hearing, smell, ac, sleep;
	int level, rarity, mexp, freq_innate, freq_spell, spell_power;
} fpa_race_t;

/* NULL keeps the default message. An empty string suppresses it. */
const char *FPA_RaceSpellMessage (const fpa_race_t *race, int spell, fpa_altmsg_type_t type);
int FPA_VisualsInit (char *text);
unsigned char FPA_RaceFlickerColor (const fpa_race_t *race, unsigned int frame);
int FPA_DropKindsInit (char *text);
int FPA_MethodsInit (char *text);
const fpa_method_t *FPA_BlowMethods (void);
int FPA_PainInit (char *text);
int FPA_BasesInit (char *text);
const fpa_base_t *FPA_MonsterBases (void);
int FPA_RacesInit (char *text);
void FPA_RacesShutdown (void);
const fpa_race_t *FPA_RaceByIndex (int ridx);
const fpa_race_t *FPA_LookupMonster (const char *name);
#endif
