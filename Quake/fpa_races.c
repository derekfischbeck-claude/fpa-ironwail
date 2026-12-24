/**
 * \file fpa_races.c
 * \brief Core race fields adapted from mon-init.c and mon-util.c.
 *
 * Copyright (c) 1997-2007 Ben Harrison, James E. Wilson, Robert A. Koeneke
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

#include "fpa_races.h"
#include "fpa_constants.h"
#include "fpa_records.h"

static const fpa_base_t *bases;
static fpa_race_t *races;
static int race_count;

const fpa_race_t *FPA_RaceByIndex(int ridx)
{
	return ridx >= 0 && ridx < race_count ? &races[ridx] : NULL;
}

/* lookup_monster prefers exact matches, then the first substring. */
static const fpa_race_t *lookup_monster(const fpa_race_t *list, int count, const char *name)
{
	const fpa_race_t *closest = NULL;
	int i;
	if (!name || !*name)
		return NULL;
	for (i = 0; i < count; ++i) {
		const char *start;
		for (start = list[i].name; *start; ++start) {
			const char *p = start, *q = name;
			while (*q && toupper((unsigned char)*p) == toupper((unsigned char)*q)) {
				++p;
				++q;
			}
			if (!*q) {
				if (!*p && start == list[i].name)
					return &list[i];
				if (!closest)
					closest = &list[i];
			}
			if (closest)
				break;
		}
	}
	return closest;
}

const fpa_race_t *FPA_LookupMonster(const char *name)
{
	return lookup_monster(races, race_count, name);
}

static const fpa_base_t *lookup_base(const char *name)
{
	const fpa_base_t *b;
	for (b = bases; b; b = b->next)
		if (!strcmp(b->name, name))
			return b;
	return NULL;
}

const fpa_base_t *FPA_MonsterBases(void)
{
	return bases;
}

#define FLAG_NAME(name) #name,
static const char *const race_names[] = { FPA_RACE_FLAGS(FLAG_NAME) NULL };
static const char *const spell_names[] = { FPA_SPELL_FLAGS(FLAG_NAME) NULL };
#undef FLAG_NAME

static int parse_flags(const char *const *names, unsigned char *flags, char *value, unsigned char on)
{
	while (*(value += strspn(value, " |"))) {
		int i;
		char *end = value + strcspn(value, " |");
		if (*end)
			*end++ = 0;
		for (i = 1; names[i]; ++i)
			if (!strcmp(names[i], value))
				break;
		if (!names[i])
			return 0;
		flags[i] = on;
		value = end;
	}
	return 1;
}

static const fpa_pain_t *pain_sets;

static void free_pain(void)
{
	while (pain_sets) {
		const fpa_pain_t *next = pain_sets->next;
		int i;
		for (i = 0; i < 7; ++i)
			free((void *)pain_sets->messages[i]);
		free((void *)pain_sets);
		pain_sets = next;
	}
}

/* pain.txt specifies increasing type IDs and seven messages per type.
 * Preserve the grammar markers for the message formatter. */
int FPA_PainInit(char *text)
{
	fpa_pain_t *set = NULL;
	int line = 0, count = 0;
	if (pain_sets)
		return 0;
	while (*text) {
		char *key = next_line(&text);
		++line;
		if (!*key || *key == '#')
			continue;
		if (!strncmp(key, "type:", 5)) {
			int index;
			if (!read_number(key + 5, &index) || index < 0 || index >= UINT16_MAX ||
					(set && (count != 7 || index <= set->index)))
				goto fail;
			set = calloc(1, sizeof(*set));
			if (!set)
				goto fail;
			set->index = index;
			set->next = pain_sets;
			pain_sets = set;
			count = 0;
		} else if (!strncmp(key, "message:", 8)) {
			if (!set || count == 7 || !key[8])
				goto fail;
			set->messages[count] = copy_name(key + 8);
			if (!set->messages[count++])
				goto fail;
		} else {
			goto fail;
		}
	}
	if (count == 7)
		return 0;
fail:
	free_pain();
	return line ? line : 1;
}

static void free_bases(const fpa_base_t *b)
{
	while (b) {
		const fpa_base_t *next = b->next;
		free((void *)b->name);
		free((void *)b->description);
		free((void *)b);
		b = next;
	}
}

/* Angband's desc lines supply their own spaces between fragments. */
static int append_description(const char **description, const char *value)
{
	size_t n = *description ? strlen(*description) : 0;
	size_t bytes = strlen(value) + 1;
	char *desc;
	if (!*value)
		return 0;
	desc = realloc((void *)*description, n + bytes);
	if (!desc)
		return 0;
	memcpy(desc + n, value, bytes);
	*description = desc;
	return 1;
}

int FPA_BasesInit(char *text)
{
	fpa_base_t *b = NULL;
	int line = 0;
	if (bases)
		return 0;
	while (*text) {
		char *key = next_line(&text), *value;
		++line;
		if (!*key || *key == '#')
			continue;
		value = strchr(key, ':');
		if (!value)
			goto fail;
		*value++ = 0;
		if (!strcmp(key, "name")) {
			fpa_base_t *entry = calloc(1, sizeof(*entry));
			if (!entry)
				goto fail;
			entry->next = b;
			b = entry;
			if (!*value || !(b->name = copy_name(value)))
				goto fail;
		} else if (!b) {
			goto fail;
		} else if (!strcmp(key, "glyph")) {
			if (!*value || value[1])
				goto fail;
			b->glyph = *value;
		} else if (!strcmp(key, "pain")) {
			int index;
			if (!read_number(value, &index))
				goto fail;
			for (b->pain = pain_sets; b->pain && b->pain->index != index; b->pain = b->pain->next)
				;
			if (!b->pain)
				goto fail;
		} else if (!strcmp(key, "flags")) {
			if (!parse_flags(race_names, b->flags, value, 1))
				goto fail;
		} else if (!strcmp(key, "desc")) {
			if (!append_description(&b->description, value))
				goto fail;
		} else {
			goto fail;
		}
	}
	bases = b;
	return b ? 0 : 1;
fail:
	free_bases(b);
	return line;
}

/* Damage components in parser.c parse_random are decimal, even with leading zeros. */
static int damage_number(const char **text, int *value)
{
	char *end;
	unsigned long n;
	if (!isdigit((unsigned char)**text))
		return 0;
	n = strtoul(*text, &end, 10);
	if (n > INT_MAX)
		return 0;
	*value = (int)n;
	*text = end;
	return 1;
}

static int parse_damage(const char *p, fpa_blow_t *b)
{
	int negative = *p == '-';
	int n = 1, have_number;
	p += negative;
	have_number = isdigit((unsigned char)*p);
	if (have_number && !damage_number(&p, &n))
		return 0;
	if (have_number && (!*p || *p == '+')) {
		b->base = n;
		if (!*p) {
			if (negative)
				b->base = -b->base;
			return 1;
		}
		++p;
		n = 1;
		have_number = isdigit((unsigned char)*p);
		if (have_number && !damage_number(&p, &n))
			return 0;
	}
	if (*p == 'd') {
		b->dice = n;
		++p;
		if (!damage_number(&p, &b->sides))
			return 0;
	} else if (have_number || *p != 'M') {
		return 0;
	}
	if (*p == 'M') {
		++p;
		if (!damage_number(&p, &b->m_bonus))
			return 0;
	}
	if (negative) {
		int64_t base = -(int64_t)b->base - b->m_bonus - b->dice * ((int64_t)b->sides + 1);
		if (base < INT_MIN)
			return 0;
		b->base = (int)base;
	}
	return !*p;
}

static const char *blow_name(const char *const *names, const char *value)
{
	while (*names && strcmp(*names, value))
		++names;
	return *names;
}

static const fpa_method_t *methods;

const fpa_method_t *FPA_BlowMethods(void)
{
	return methods;
}

static void free_methods(void)
{
	while (methods) {
		const fpa_method_t *next = methods->next;
		const fpa_action_t *a = methods->actions;
		while (a) {
			const fpa_action_t *rest = a->next;
			free((void *)a->text);
			free((void *)a);
			a = rest;
		}
		free((void *)methods->name);
		free((void *)methods->description);
		free((void *)methods);
		methods = next;
	}
}

static int same_name(const char *a, const char *b);

/* message_lookup_by_name uses list-message.h order, excluding MSG_MAX. */
static int message_index(const char *value)
{
	static const char *const names[] = {
		"GENERIC", "BIRTH", "HIT", "MISS", "FLEE", "DROP",
		"KILL", "LEVEL", "DEATH", "STUDY", "TELEPORT", "SHOOT",
		"QUAFF", "ZAP_ROD", "WALK", "TPOTHER", "HITWALL", "EAT",
		"STORE1", "STORE2", "STORE3", "STORE4", "DIG", "OPENDOOR",
		"SHUTDOOR", "TPLEVEL", "BELL", "NOTHING_TO_OPEN", "LOCKPICK_FAIL", "STAIRS_DOWN",
		"HITPOINT_WARN", "ACT_ARTIFACT", "USE_STAFF", "DESTROY", "MON_HIT", "MON_TOUCH",
		"MON_PUNCH", "MON_KICK", "MON_CLAW", "MON_BITE", "MON_STING", "MON_BUTT",
		"MON_CRUSH", "MON_ENGULF", "MON_CRAWL", "MON_DROOL", "MON_SPIT", "MON_GAZE",
		"MON_WAIL", "MON_SPORE", "MON_BEG", "MON_INSULT", "MON_MOAN", "RECOVER",
		"BLIND", "CONFUSED", "POISONED", "AFRAID", "PARALYZED", "DRUGGED",
		"SPEED", "SLOW", "SHIELD", "BLESSED", "HERO", "BERSERK",
		"BOLD", "PROT_EVIL", "INVULN", "SEE_INVIS", "INFRARED", "RES_ACID",
		"RES_ELEC", "RES_FIRE", "RES_COLD", "RES_POIS", "STUN", "CUT",
		"STAIRS_UP", "STORE_ENTER", "STORE_LEAVE", "STORE_HOME", "MONEY1", "MONEY2",
		"MONEY3", "SHOOT_HIT", "STORE5", "LOCKPICK", "DISARM", "IDENT_BAD",
		"IDENT_EGO", "IDENT_ART", "BR_ELEMENTS", "BR_FROST", "BR_ELEC", "BR_ACID",
		"BR_GAS", "BR_FIRE", "BR_DISEN", "BR_CHAOS", "BR_SHARDS", "BR_SOUND",
		"BR_LIGHT", "BR_DARK", "BR_NETHER", "BR_NEXUS", "BR_TIME", "BR_INERTIA",
		"BR_GRAVITY", "BR_PLASMA", "BR_FORCE", "SUM_MONSTER", "SUM_AINU", "SUM_UNDEAD",
		"SUM_ANIMAL", "SUM_SPIDER", "SUM_HOUND", "SUM_HYDRA", "SUM_DEMON", "SUM_DRAGON",
		"SUM_HI_UNDEAD", "SUM_HI_DRAGON", "SUM_HI_DEMON", "SUM_WRAITH", "SUM_UNIQUE", "WIELD",
		"QUIVER", "CURSED", "RUNE", "HUNGRY", "NOTICE", "AMBIENT_DAY",
		"AMBIENT_NITE", "AMBIENT_DNG1", "AMBIENT_DNG2", "AMBIENT_DNG3", "AMBIENT_DNG4", "AMBIENT_DNG5",
		"CREATE_TRAP", "SHRIEK", "CAST_FEAR", "HIT_GOOD", "HIT_GREAT", "HIT_SUPERB",
		"HIT_HI_GREAT", "HIT_HI_SUPERB", "SPELL", "PRAYER", "KILL_UNIQUE", "KILL_KING",
		"DRAIN_STAT", "MULTIPLY", "SCRAMBLE",
	};
	char *end;
	unsigned long n = strtoul(value, &end, 10);
	if (end != value)
		return !end[strspn(end, " \t")] && n < sizeof(names) / sizeof(names[0]) ? (int)n : -1;
	for (n = 0; n < sizeof(names) / sizeof(names[0]); ++n)
		if (same_name(names[n], value))
			return (int)n;
	return -1;
}

int FPA_MethodsInit(char *text)
{
	fpa_method_t *m = NULL;
	int line = 0;
	if (methods)
		return 0;
	while (*text) {
		char *key = next_line(&text), *value;
		++line;
		if (!*key || *key == '#')
			continue;
		if (m && !strcmp(key, "msg"))
			continue;
		value = strchr(key, ':');
		if (!value)
			goto fail;
		*value++ = 0;
		if (!strcmp(key, "name")) {
			m = calloc(1, sizeof(*m));
			if (!m)
				goto fail;
			m->next = methods;
			methods = m;
			if (!*value || !(m->name = copy_name(value)))
				goto fail;
		} else if (!m) {
			goto fail;
		} else if (!strcmp(key, "msg")) {
			if (*value && (m->msgt = message_index(value)) < 0)
				goto fail;
		} else if (!strcmp(key, "desc")) {
			if (!append_description(&m->description, value))
				goto fail;
		} else if (!strcmp(key, "act")) {
			fpa_action_t *a = malloc(sizeof(*a));
			if (!a)
				goto fail;
			a->next = m->actions;
			m->actions = a;
			a->text = copy_name(value);
			if (!*value || !a->text)
				goto fail;
			++m->num_messages;
		} else {
			int n;
			if (!read_number(value, &n) || n < 0)
				goto fail;
			if (!strcmp(key, "cut")) m->cut = !!n;
			else if (!strcmp(key, "stun")) m->stun = !!n;
			else if (!strcmp(key, "miss")) m->miss = !!n;
			else if (!strcmp(key, "phys")) m->phys = !!n;
			else goto fail;
		}
	}
	if (methods)
		return 0;
fail:
	free_methods();
	return line ? line : 1;
}

static int parse_blow(fpa_race_t *r, char *value)
{
	/* Names from Angband 4.2.6 blow_effects.txt. */
	static const char *const effects[] = {
		"NONE", "HURT", "POISON", "DISENCHANT", "DRAIN_CHARGES", "EAT_GOLD",
		"EAT_ITEM", "EAT_FOOD", "EAT_LIGHT", "ACID", "ELEC", "FIRE", "COLD",
		"BLIND", "CONFUSE", "TERRIFY", "PARALYZE", "LOSE_STR", "LOSE_INT",
		"LOSE_WIS", "LOSE_DEX", "LOSE_CON", "LOSE_ALL", "SHATTER", "EXP_10",
		"EXP_20", "EXP_40", "EXP_80", "HALLU", "BLACK_BREATH", NULL
	};
	fpa_blow_t blow = {0}, *more;
	char *effect = strchr(value, ':');
	if (effect) {
		char *damage;
		*effect++ = 0;
		damage = strchr(effect, ':');
		if (damage) {
			*damage++ = 0;
			if (!parse_damage(damage, &blow))
				return 0;
		}
	}
	for (blow.method = methods; blow.method; blow.method = blow.method->next)
		if (!strcmp(blow.method->name, value))
			break;
	blow.effect = blow_name(effects, effect ? effect : "NONE");
	if (!blow.method || !blow.effect)
		return 0;
	more = realloc((void *)r->blows, (r->blow_count + 1) * sizeof(*more));
	if (!more)
		return 0;
	r->blows = more;
	more[r->blow_count++] = blow;
	return 1;
}

/* Type IDs follow Angband list-tvals.h. */
static const char *const types[] = {
	"none", "chest", "shot", "arrow", "bolt", "bow", "digger", "hafted",
	"polearm", "sword", "boots", "gloves", "helm", "crown", "shield", "cloak",
	"soft armor", "hard armor", "dragon armor", "light", "amulet", "ring",
	"staff", "wand", "rod", "scroll", "potion", "flask", "food", "mushroom",
	"magic book", "prayer book", "nature book", "shadow book", "other book", "gold"
};
#define TYPE_COUNT (sizeof(types) / sizeof(types[0]))

typedef struct drop_kind_s {
	struct drop_kind_s *next;
	char *name;
	int tval, sval, kidx;
} drop_kind_t;

static drop_kind_t *kinds;

static int same_name(const char *a, const char *b)
{
	while (*a && toupper((unsigned char)*a) == toupper((unsigned char)*b)) {
		++a;
		++b;
	}
	return !*a && !*b;
}

/* Angband z-color.c color_table order. Index 28 is reserved for shading. */
static const char color_codes[] = "dwsorgbuDWPyRGBUpvtmYiTVIMzZ";
static const fpa_color_cycle_t *cycles;
static unsigned char flicker[sizeof(color_codes) - 1][3];
static int visuals_loaded;

static unsigned char color_code(char code)
{
	const char *p = strchr(color_codes, code);
	if (code == ' ' || !code)
		return 0;
	return p ? (unsigned char)(p - color_codes) : 1;
}

static unsigned char color_attr(const char *value)
{
	static const char *const names[] = {
		"Dark", "White", "Slate", "Orange", "Red", "Green", "Blue", "Umber",
		"Light Dark", "Light Slate", "Light Purple", "Yellow", "Light Red",
		"Light Green", "Light Blue", "Light Umber", "Purple", "Violet", "Teal",
		"Mud", "Light Yellow", "Magenta-Pink", "Light Teal", "Light Violet",
		"Light Pink", "Mustard", "Blue Slate", "Deep Light Blue"
	};
	unsigned int i;
	if (!value[1])
		return color_code(*value);
	for (i = 0; i < sizeof(names) / sizeof(names[0]); ++i)
		if (same_name(names[i], value))
			return (unsigned char)i;
	return 1; /* Unknown colors default to white. */
}

static int valid_cycle_key(const char *key)
{
	const char *sep = strchr(key, ':');
	return sep && sep != key && sep[1] && !strchr(sep + 1, ':');
}

static void free_visuals(void)
{
	while (cycles) {
		const fpa_color_cycle_t *next = cycles->next;
		free((void *)cycles->key);
		free((void *)cycles);
		cycles = next;
	}
	memset(flicker, 0, sizeof(flicker));
	visuals_loaded = 0;
}

/* ui-visuals.c stores legacy three-step flickers separately from named cycles. */
int FPA_VisualsInit(char *text)
{
	fpa_color_cycle_t *cycle = NULL;
	int line = 0, attr = -1, step = 0;
	if (visuals_loaded)
		return 0;
	while (*text) {
		char *key = next_line(&text), *value;
		++line;
		if (!*key || *key == '#')
			continue;
		value = strchr(key, ':');
		if (!value || !value[1])
			goto fail;
		*value++ = 0;
		if (!strcmp(key, "cycle")) {
			if (!valid_cycle_key(value) || (cycle && !cycle->count))
				goto fail;
			cycle = calloc(1, sizeof(*cycle));
			if (!cycle)
				goto fail;
			cycle->next = cycles;
			cycles = cycle;
			cycle->key = copy_name(value);
			if (!cycle->key)
				goto fail;
		} else if (!strcmp(key, "cycle-color")) {
			if (!cycle || cycle->count >= sizeof(cycle->steps))
				goto fail;
			cycle->steps[cycle->count++] = color_code(*value);
		} else if (!strcmp(key, "flicker")) {
			if (!valid_cycle_key(value))
				goto fail;
			attr = color_code(*value);
			step = 0;
		} else if (!strcmp(key, "flicker-color")) {
			if (attr < 0)
				goto fail;
			if (step < 3)
				flicker[attr][step++] = color_code(*value);
		} else {
			goto fail;
		}
	}
	if ((cycle && !cycle->count) || (!cycle && attr < 0))
		goto fail;
	visuals_loaded = 1;
	return 0;
fail:
	free_visuals();
	return line ? line : 1;
}

unsigned char FPA_RaceFlickerColor(const fpa_race_t *race, unsigned int frame)
{
	const fpa_color_cycle_t *cycle = race->color_cycle;
	if (cycle)
		return cycle->steps[frame % cycle->count];
	return visuals_loaded ? flicker[race->d_attr][frame % 3] : race->d_attr;
}

static int object_type(char *name)
{
	int i;
	char *armour = strstr(name, "armour");
	if (armour && !armour[6])
		memmove(armour + 4, armour + 5, 2);
	if (isdigit((unsigned char)*name)) {
		char *end;
		unsigned long id = strtoul(name, &end, 10);
		return !*end && id < TYPE_COUNT ? (int)id : -1;
	}
	for (i = 0; i < (int)TYPE_COUNT; ++i)
		if (same_name(name, types[i]))
			return i;
	return -1;
}

static void free_kinds(void)
{
	while (kinds) {
		drop_kind_t *next = kinds->next;
		free(kinds->name);
		free(kinds);
		kinds = next;
	}
}

/* obj-init.c numbers kinds in file order and subtypes within each type.
 * Keep only the fields needed to resolve monster.txt item references. */
int FPA_DropKindsInit(char *text)
{
	int line = 0, count = 0, subtypes[TYPE_COUNT] = {0};
	drop_kind_t **tail = &kinds;
	char *name = NULL;
	if (kinds)
		return 0;
	while (*text) {
		char *key = next_line(&text);
		++line;
		if (!strncmp(key, "name:", 5)) {
			char *src, *dst;
			if (name)
				goto fail;
			name = key + 5;
			/* Singular object.txt names omit article and plural markers. */
			for (src = dst = name; *src; ++src) {
				if (*src == '&')
					src += strspn(src + 1, " ");
				else if (*src != '~')
					*dst++ = *src;
			}
			*dst = 0;
			if (!*name)
				goto fail;
		} else if (!strncmp(key, "type:", 5)) {
			int type = object_type(key + 5);
			drop_kind_t *k;
			if (!name || type < 0)
				goto fail;
			k = calloc(1, sizeof(*k));
			if (!k)
				goto fail;
			*tail = k;
			tail = &k->next;
			k->name = copy_name(name);
			if (!k->name)
				goto fail;
			k->kidx = count++;
			k->tval = type;
			k->sval = ++subtypes[type];
			name = NULL;
		}
	}
	if (kinds && !name)
		return 0;
fail:
	free_kinds();
	return line ? line : 1;
}

static const drop_kind_t *lookup_kind(int type, const char *name)
{
	const drop_kind_t *k;
	char *end;
	unsigned long id = strtoul(name, &end, 10);
	for (k = kinds; k; k = k->next) {
		if (k->tval == type && (end == name ? same_name(name, k->name) :
				!*end && id == (unsigned long)k->sval))
			return k;
	}
	return NULL;
}

static int parse_mimic(fpa_race_t *r, char *text)
{
	const drop_kind_t *k;
	fpa_mimic_t *m;
	char *name = strchr(text, ':');
	if (!name)
		return 0;
	*name++ = 0;
	k = lookup_kind(object_type(text), name);
	if (!k)
		return 0;
	m = malloc(sizeof(*m));
	if (!m)
		return 0;
	m->tval = k->tval;
	m->sval = k->sval;
	m->kidx = k->kidx;
	m->next = r->mimic_kinds;
	r->mimic_kinds = m;
	return 1;
}

static int parse_drop(fpa_race_t *r, char *text, int specific)
{
	fpa_drop_t drop = {0}, *entry;
	unsigned int *fields[] = { &drop.percent_chance, &drop.min, &drop.max };
	char *p = strchr(text, ':');
	int i;
	if (!p)
		return 0;
	*p++ = 0;
	drop.tval = object_type(text);
	if (drop.tval < 0)
		return 0;
	drop.kidx = -1;
	if (specific) {
		const drop_kind_t *k;
		char *name = p;
		p = strchr(name, ':');
		if (!p)
			return 0;
		*p++ = 0;
		k = lookup_kind(drop.tval, name);
		if (!k)
			return 0;
		drop.sval = k->sval;
		drop.kidx = k->kidx;
	}
	for (i = 0; i < 3; ++i) {
		char *end;
		unsigned long n;
		errno = 0;
		n = strtoul(p, &end, 0);
		if (errno || !isdigit((unsigned char)*p) || n > UINT_MAX || (i && n > 99))
			return 0;
		if (*end != (i == 2 ? '\0' : ':'))
			return 0;
		*fields[i] = (unsigned int)n;
		p = end + 1;
	}
	entry = malloc(sizeof(*entry));
	if (!entry)
		return 0;
	/* parse_monster_drop and parse_monster_drop_base prepend to one list. */
	drop.next = r->drops;
	*entry = drop;
	r->drops = entry;
	return 1;
}

/* Keep the target text in the input buffer until the race array stops moving.
 * Both directives prepend entries, but Angband traverses the lists separately. */
typedef struct {
	fpa_friend_t entry;
	const char *name;
	int line;
} pending_friend_t;

static int parse_friend(fpa_race_t *r, char *value, int by_base, int line)
{
	const fpa_friend_t **head = by_base ? &r->friends_base : &r->friends;
	fpa_group_role_t role = FPA_GROUP_MEMBER;
	fpa_blow_t number = {0};
	pending_friend_t *f;
	unsigned long chance;
	char *dice, *name, *role_name;

	errno = 0;
	chance = strtoul(value, &dice, 0);
	if (errno || !isdigit((unsigned char)*value) || chance > UINT_MAX || *dice != ':')
		return 0;
	name = strchr(++dice, ':');
	if (!name)
		return 0;
	*name++ = 0;
	if (!parse_damage(dice, &number))
		return 0;
	role_name = strchr(name, ':');
	if (role_name) {
		*role_name++ = 0;
		if (!strcmp(role_name, "servant"))
			role = FPA_GROUP_SERVANT;
		else if (!strcmp(role_name, "bodyguard"))
			role = FPA_GROUP_BODYGUARD;
		else
			return 0;
	}
	if (!*name)
		return 0;
	f = calloc(1, sizeof(*f));
	if (!f)
		return 0;
	f->entry.next = *head;
	f->entry.role = role;
	f->entry.percent_chance = (unsigned int)chance;
	f->entry.dice = number.dice;
	f->entry.sides = number.sides;
	*head = &f->entry;
	if (by_base) {
		f->entry.base = lookup_base(name);
		return f->entry.base != NULL;
	}
	f->name = name;
	f->line = line;
	return 1;
}

typedef struct {
	fpa_shape_t entry;
	const char *name;
	int line;
} pending_shape_t;

/* parse_monster_shape prefers an exact base even if a race has that name. */
static int parse_shape(fpa_race_t *r, const char *name, int line)
{
	pending_shape_t *s;
	if (!*name)
		return 0;
	s = calloc(1, sizeof(*s));
	if (!s)
		return 0;
	s->entry.base = lookup_base(name);
	if (!s->entry.base) {
		s->name = name;
		s->line = line;
	}
	s->entry.next = r->shapes;
	r->shapes = &s->entry;
	++r->num_shapes;
	return 1;
}

static int resolve_race_references(fpa_race_t *list, int count)
{
	int i;
	for (i = 0; i < count; ++i) {
		const fpa_friend_t *entry;
		const fpa_shape_t *shape;
		for (entry = list[i].friends; entry; entry = entry->next) {
			pending_friend_t *f = (pending_friend_t *)entry;
			f->entry.race = same_name(f->name, "same") ? &list[i] :
				lookup_monster(list, count, f->name);
			if (!f->entry.race)
				return f->line;
			f->name = NULL;
		}
		for (shape = list[i].shapes; shape; shape = shape->next) {
			pending_shape_t *s = (pending_shape_t *)shape;
			if (shape->base)
				continue;
			s->entry.race = lookup_monster(list, count, s->name);
			if (!s->entry.race)
				return s->line;
			s->name = NULL;
		}
	}
	return 0;
}

static int parse_message(fpa_race_t *r, char *value, fpa_altmsg_type_t type)
{
	fpa_altmsg_t *entry;
	char *text = strchr(value, ':');
	int spell;
	if (text)
		*text++ = 0;
	for (spell = 1; spell_names[spell]; ++spell)
		if (!strcmp(value, spell_names[spell]))
			break;
	if (!spell_names[spell])
		return 0;
	entry = malloc(sizeof(*entry));
	if (!entry)
		return 0;
	entry->message = copy_name(text && text[strspn(text, " \t")] ? text : "");
	if (!entry->message) {
		free(entry);
		return 0;
	}
	entry->type = type;
	entry->spell = spell;
	entry->next = r->spell_msgs;
	r->spell_msgs = entry;
	return 1;
}

const char *FPA_RaceSpellMessage(const fpa_race_t *race, int spell, fpa_altmsg_type_t type)
{
	const fpa_altmsg_t *m;
	for (m = race->spell_msgs; m; m = m->next)
		if (m->spell == spell && m->type == type)
			return m->message;
	return NULL;
}

static int parse_stat(fpa_race_t *r, const char *key, char *value)
{
	int n;
	if (!strcmp(key, "base")) {
		const fpa_base_t *b = lookup_base(value);
		if (!b)
			return 0;
		r->base = b;
		r->glyph = b->glyph;
		for (n = 1; n < FPA_RF_MAX; ++n)
			r->flags[n] |= b->flags[n];
		return 1;
	}
	if (!strcmp(key, "glyph")) {
		if (!*value || value[1])
			return 0;
		r->glyph = *value;
		return 1;
	}
	if (!strcmp(key, "color")) {
		if (!*value)
			return 0;
		r->d_attr = color_attr(value);
		return 1;
	}
	if (!strcmp(key, "color-cycle")) {
		const fpa_color_cycle_t *cycle;
		if (!valid_cycle_key(value))
			return 0;
		/* Bind to this record directly. Angband assigns ridx after parsing. */
		for (cycle = cycles; cycle; cycle = cycle->next) {
			if (!strcmp(cycle->key, value)) {
				r->color_cycle = cycle;
				break;
			}
		}
		return 1;
	}
	if (!strcmp(key, "plural")) {
		/* Optional override. Angband generates regular plurals at display time. */
		if (*value) {
			char *plural = copy_name(value);
			if (!plural)
				return 0;
			free((void *)r->plural);
			r->plural = plural;
		}
		return 1;
	}
	if (!strcmp(key, "desc")) return append_description(&r->description, value);
	if (!strcmp(key, "flags")) return parse_flags(race_names, r->flags, value, 1);
	if (!strcmp(key, "flags-off")) return parse_flags(race_names, r->flags, value, 0);
	if (!strcmp(key, "mimic")) return parse_mimic(r, value);
	if (!strcmp(key, "drop")) return parse_drop(r, value, 1);
	if (!strcmp(key, "drop-base")) return parse_drop(r, value, 0);
	if (!strcmp(key, "blow")) return parse_blow(r, value);
	if (!strcmp(key, "message-vis")) return parse_message(r, value, FPA_ALTMSG_SEEN);
	if (!strcmp(key, "message-invis")) return parse_message(r, value, FPA_ALTMSG_UNSEEN);
	if (!strcmp(key, "message-miss")) return parse_message(r, value, FPA_ALTMSG_MISS);
	if (!strcmp(key, "spells")) {
		if (!*value || !parse_flags(spell_names, r->spell_flags, value, 1))
			return 0;
		/* In 4.2.6 SHRIEK through WEAVE are innate, including all breaths.
		 * parse_monster_spells supplies a missing frequency for each group. */
		for (n = 1; n < FPA_RSF_MAX; ++n) {
			if (r->spell_flags[n]) {
				int *freq = n <= FPA_RSF_WEAVE ? &r->freq_innate : &r->freq_spell;
				if (!*freq)
					*freq = 4;
			}
		}
		return 1;
	}
	if (!strcmp(key, "speed")) return read_number(value, &r->speed);
	if (!strcmp(key, "hit-points")) return read_number(value, &r->avg_hp);
	if (!strcmp(key, "light")) return read_number(value, &r->light);
	if (!strcmp(key, "armor-class")) return read_number(value, &r->ac);
	if (!strcmp(key, "sleepiness")) return read_number(value, &r->sleep);
	if (!strcmp(key, "rarity")) return read_number(value, &r->rarity);
	if (!strcmp(key, "experience")) return read_number(value, &r->mexp);
	if (!strcmp(key, "spell-power"))
		return read_number(value, &r->spell_power) && r->spell_power >= 0;
	if (!strcmp(key, "depth")) {
		if (!read_number(value, &r->level))
			return 0;
		r->spell_power = r->level;
	} else if (!strcmp(key, "hearing") || !strcmp(key, "smell")) {
		int64_t scaled;
		if (!read_number(value, &n))
			return 0;
		scaled = (int64_t)n * FPA_Constants()->max_sight / 20;
		if (scaled < INT_MIN || scaled > INT_MAX)
			return 0;
		if (!strcmp(key, "hearing")) r->hearing = (int)scaled;
		else r->smell = (int)scaled;
	} else if (!strcmp(key, "innate-freq") || !strcmp(key, "spell-freq")) {
		if (!read_number(value, &n) || n < 1 || n > 100)
			return 0;
		if (!strcmp(key, "innate-freq")) r->freq_innate = 100 / n;
		else r->freq_spell = 100 / n;
	}
	/* Other directives remain server-owned. */
	return 1;
}

static void free_friends(const fpa_friend_t *f)
{
	while (f) {
		const fpa_friend_t *next = f->next;
		free((void *)f);
		f = next;
	}
}

static void free_races(fpa_race_t *list, int count)
{
	while (count) {
		const fpa_drop_t *d = list[--count].drops;
		const fpa_mimic_t *m = list[count].mimic_kinds;
		const fpa_shape_t *s = list[count].shapes;
		const fpa_altmsg_t *msg = list[count].spell_msgs;
		while (msg) {
			const fpa_altmsg_t *next = msg->next;
			free((void *)msg->message);
			free((void *)msg);
			msg = next;
		}
		while (s) {
			const fpa_shape_t *next = s->next;
			free((void *)s);
			s = next;
		}
		while (m) {
			const fpa_mimic_t *next = m->next;
			free((void *)m);
			m = next;
		}
		while (d) {
			const fpa_drop_t *next = d->next;
			free((void *)d);
			d = next;
		}
		free_friends(list[count].friends);
		free_friends(list[count].friends_base);
		free((void *)list[count].blows);
		free((void *)list[count].plural);
		free((void *)list[count].description);
		free((void *)list[count].name);
	}
	free(list);
}

int FPA_RacesInit(char *text)
{
	fpa_race_t *list = NULL;
	int count = 0, capacity = 0, line = 0;
	if (races)
		return 0;
	if (!bases || !FPA_Constants())
		return 1;
	while (*text) {
		char *key = next_line(&text), *value;
		++line;
		if (!*key || *key == '#')
			continue;
		value = strchr(key, ':');
		if (!value && count && !strcmp(key, "plural"))
			continue;
		if (!value)
			goto fail;
		*value++ = 0;
		if (!strcmp(key, "name")) {
			fpa_race_t race = {0};
			if (!*value)
				goto fail;
			if (count == capacity) {
				fpa_race_t *more;
				capacity = capacity ? capacity * 2 : 64;
				more = realloc(list, capacity * sizeof(*list));
				if (!more)
					goto fail;
				list = more;
			}
			race.ridx = count;
			race.name = copy_name(value);
			if (!race.name)
				goto fail;
			list[count++] = race;
		} else if (!count) {
			goto fail;
		} else if (!strcmp(key, "friends") || !strcmp(key, "friends-base")) {
			if (!parse_friend(&list[count - 1], value, !strcmp(key, "friends-base"), line))
				goto fail;
		} else if (!strcmp(key, "shape")) {
			if (!parse_shape(&list[count - 1], value, line))
				goto fail;
		} else if (!parse_stat(&list[count - 1], key, value)) {
			goto fail;
		}
	}
	if (!count)
		return 1;
	line = resolve_race_references(list, count);
	if (line)
		goto fail;
	races = list;
	race_count = count;
	return 0;
fail:
	free_races(list, count);
	return line;
}

void FPA_RacesShutdown(void)
{
	free_races(races, race_count);
	races = NULL;
	race_count = 0;
	free_visuals();
	free_bases(bases);
	free_pain();
	free_methods();
	free_kinds();
	bases = NULL;
}
