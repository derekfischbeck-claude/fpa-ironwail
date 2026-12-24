/**
 * \file fpa_constants.c
 * \brief Native Angband game constants
 *
 * Copyright (c) 1997 Ben Harrison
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
 *
 * Adapted from Angband 4.2.6 init.c. The scalar callbacks are folded
 * into a field table. Only constants.txt needs to be parsed here.
 */
#include "fpa_constants.h"
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

static struct angband_constants *z_info;

#define FIELD(key, member) {key, offsetof(struct angband_constants, member), sizeof(z_info->member)}
static const struct {
	const char *key;
	size_t offset, width;
} fields[] = {
	FIELD("level-max:monsters", level_monster_max),
	FIELD("mon-gen:chance", alloc_monster_chance),
	FIELD("mon-gen:level-min", level_monster_min),
	FIELD("mon-gen:town-day", town_monsters_day),
	FIELD("mon-gen:town-night", town_monsters_night),
	FIELD("mon-gen:repro-max", repro_monster_max),
	FIELD("mon-gen:ood-chance", ood_monster_chance),
	FIELD("mon-gen:ood-amount", ood_monster_amount),
	FIELD("mon-gen:group-max", monster_group_max),
	FIELD("mon-gen:group-dist", monster_group_dist),
	FIELD("mon-play:break-glyph", glyph_hardness),
	FIELD("mon-play:mult-rate", repro_monster_rate),
	FIELD("mon-play:life-drain", life_drain_percent),
	FIELD("mon-play:flee-range", flee_range),
	FIELD("mon-play:turn-range", turn_range),
	FIELD("dun-gen:cent-max", level_room_max),
	FIELD("dun-gen:door-max", level_door_max),
	FIELD("dun-gen:wall-max", wall_pierce_max),
	FIELD("dun-gen:tunn-max", tunn_grid_max),
	FIELD("dun-gen:amt-room", room_item_av),
	FIELD("dun-gen:amt-item", both_item_av),
	FIELD("dun-gen:amt-gold", both_gold_av),
	FIELD("dun-gen:pit-max", level_pit_max),
	FIELD("world:max-depth", max_depth),
	FIELD("world:day-length", day_length),
	FIELD("world:dungeon-hgt", dungeon_hgt),
	FIELD("world:dungeon-wid", dungeon_wid),
	FIELD("world:town-hgt", town_hgt),
	FIELD("world:town-wid", town_wid),
	FIELD("world:feeling-total", feeling_total),
	FIELD("world:feeling-need", feeling_need),
	FIELD("world:stair-skip", stair_skip),
	FIELD("world:move-energy", move_energy),
	FIELD("carry-cap:pack-size", pack_size),
	FIELD("carry-cap:quiver-size", quiver_size),
	FIELD("carry-cap:quiver-slot-size", quiver_slot_size),
	FIELD("carry-cap:thrown-quiver-mult", thrown_quiver_mult),
	FIELD("carry-cap:floor-size", floor_size),
	FIELD("store:inven-max", store_inven_max),
	FIELD("store:turns", store_turns),
	FIELD("store:shuffle", store_shuffle),
	FIELD("store:magic-level", store_magic_level),
	FIELD("obj-make:max-depth", max_obj_depth),
	FIELD("obj-make:great-obj", great_obj),
	FIELD("obj-make:great-ego", great_ego),
	FIELD("obj-make:fuel-torch", fuel_torch),
	FIELD("obj-make:fuel-lamp", fuel_lamp),
	FIELD("obj-make:default-lamp", default_lamp),
	FIELD("player:max-sight", max_sight),
	FIELD("player:max-range", max_range),
	FIELD("player:start-gold", start_gold),
	FIELD("player:food-value", food_value),
	FIELD("melee-critical:debuff-toh", m_crit_debuff_toh),
	FIELD("melee-critical:chance-weight-scale", m_crit_chance_weight_scl),
	FIELD("melee-critical:chance-toh-scale", m_crit_chance_toh_scl),
	FIELD("melee-critical:chance-level-scale", m_crit_chance_level_scl),
	FIELD("melee-critical:chance-toh-skill-scale", m_crit_chance_toh_skill_scl),
	FIELD("melee-critical:chance-offset", m_crit_chance_offset),
	FIELD("melee-critical:chance-range", m_crit_chance_range),
	FIELD("melee-critical:power-weight-scale", m_crit_power_weight_scl),
	FIELD("melee-critical:power-random", m_crit_power_random),
	FIELD("ranged-critical:debuff-toh", r_crit_debuff_toh),
	FIELD("ranged-critical:chance-weight-scale", r_crit_chance_weight_scl),
	FIELD("ranged-critical:chance-toh-scale", r_crit_chance_toh_scl),
	FIELD("ranged-critical:chance-level-scale", r_crit_chance_level_scl),
	FIELD("ranged-critical:chance-launched-toh-skill-scale", r_crit_chance_launched_toh_skill_scl),
	FIELD("ranged-critical:chance-thrown-toh-skill-scale", r_crit_chance_thrown_toh_skill_scl),
	FIELD("ranged-critical:chance-offset", r_crit_chance_offset),
	FIELD("ranged-critical:chance-range", r_crit_chance_range),
	FIELD("ranged-critical:power-weight-scale", r_crit_power_weight_scl),
	FIELD("ranged-critical:power-random", r_crit_power_random),
	FIELD("o-melee-critical:debuff-toh", o_m_crit_debuff_toh),
	FIELD("o-melee-critical:power-toh-scale-numerator", o_m_crit_power_toh_scl_num),
	FIELD("o-melee-critical:power-toh-scale-denominator", o_m_crit_power_toh_scl_den),
	FIELD("o-melee-critical:chance-power-scale-numerator", o_m_crit_chance_power_scl_num),
	FIELD("o-melee-critical:chance-power-scale-denominator", o_m_crit_chance_power_scl_den),
	FIELD("o-melee-critical:chance-add-denominator", o_m_crit_chance_add_den),
	FIELD("o-ranged-critical:debuff-toh", o_r_crit_debuff_toh),
	FIELD("o-ranged-critical:power-launched-toh-scale-numerator", o_r_crit_power_launched_toh_scl_num),
	FIELD("o-ranged-critical:power-launched-toh-scale-denominator", o_r_crit_power_launched_toh_scl_den),
	FIELD("o-ranged-critical:power-thrown-toh-scale-numerator", o_r_crit_power_thrown_toh_scl_num),
	FIELD("o-ranged-critical:power-thrown-toh-scale-denominator", o_r_crit_power_thrown_toh_scl_den),
	FIELD("o-ranged-critical:chance-power-scale-numerator", o_r_crit_chance_power_scl_num),
	FIELD("o-ranged-critical:chance-power-scale-denominator", o_r_crit_chance_power_scl_den),
	FIELD("o-ranged-critical:chance-add-denominator", o_r_crit_chance_add_den),
};
#undef FIELD

/* Angband list-message.h in enum order, excluding the MAX sentinel. */
static const char *const messages[] = {
	"GENERIC", "BIRTH", "HIT", "MISS", "FLEE",
	"DROP", "KILL", "LEVEL", "DEATH", "STUDY",
	"TELEPORT", "SHOOT", "QUAFF", "ZAP_ROD", "WALK",
	"TPOTHER", "HITWALL", "EAT", "STORE1", "STORE2",
	"STORE3", "STORE4", "DIG", "OPENDOOR", "SHUTDOOR",
	"TPLEVEL", "BELL", "NOTHING_TO_OPEN", "LOCKPICK_FAIL", "STAIRS_DOWN",
	"HITPOINT_WARN", "ACT_ARTIFACT", "USE_STAFF", "DESTROY", "MON_HIT",
	"MON_TOUCH", "MON_PUNCH", "MON_KICK", "MON_CLAW", "MON_BITE",
	"MON_STING", "MON_BUTT", "MON_CRUSH", "MON_ENGULF", "MON_CRAWL",
	"MON_DROOL", "MON_SPIT", "MON_GAZE", "MON_WAIL", "MON_SPORE",
	"MON_BEG", "MON_INSULT", "MON_MOAN", "RECOVER", "BLIND",
	"CONFUSED", "POISONED", "AFRAID", "PARALYZED", "DRUGGED",
	"SPEED", "SLOW", "SHIELD", "BLESSED", "HERO",
	"BERSERK", "BOLD", "PROT_EVIL", "INVULN", "SEE_INVIS",
	"INFRARED", "RES_ACID", "RES_ELEC", "RES_FIRE", "RES_COLD",
	"RES_POIS", "STUN", "CUT", "STAIRS_UP", "STORE_ENTER",
	"STORE_LEAVE", "STORE_HOME", "MONEY1", "MONEY2", "MONEY3",
	"SHOOT_HIT", "STORE5", "LOCKPICK", "DISARM", "IDENT_BAD",
	"IDENT_EGO", "IDENT_ART", "BR_ELEMENTS", "BR_FROST", "BR_ELEC",
	"BR_ACID", "BR_GAS", "BR_FIRE", "BR_DISEN", "BR_CHAOS",
	"BR_SHARDS", "BR_SOUND", "BR_LIGHT", "BR_DARK", "BR_NETHER",
	"BR_NEXUS", "BR_TIME", "BR_INERTIA", "BR_GRAVITY", "BR_PLASMA",
	"BR_FORCE", "SUM_MONSTER", "SUM_AINU", "SUM_UNDEAD", "SUM_ANIMAL",
	"SUM_SPIDER", "SUM_HOUND", "SUM_HYDRA", "SUM_DEMON", "SUM_DRAGON",
	"SUM_HI_UNDEAD", "SUM_HI_DRAGON", "SUM_HI_DEMON", "SUM_WRAITH", "SUM_UNIQUE",
	"WIELD", "QUIVER", "CURSED", "RUNE", "HUNGRY",
	"NOTICE", "AMBIENT_DAY", "AMBIENT_NITE", "AMBIENT_DNG1", "AMBIENT_DNG2",
	"AMBIENT_DNG3", "AMBIENT_DNG4", "AMBIENT_DNG5", "CREATE_TRAP", "SHRIEK",
	"CAST_FEAR", "HIT_GOOD", "HIT_GREAT", "HIT_SUPERB", "HIT_HI_GREAT",
	"HIT_HI_SUPERB", "SPELL", "PRAYER", "KILL_UNIQUE", "KILL_KING",
	"DRAIN_STAT", "MULTIPLY", "SCRAMBLE",
};

static int check_critical_levels(const struct critical_level *head)
{
	/*
	 * Reject if the cutoffs, except for the last one which is unused, do
	 * not strictly increase.
	 */
	if (!head) {
		return 0;
	}
	while (head->next) {
		int prev_cutoff = head->cutoff;

		head = head->next;
		if (head->next && head->cutoff <= prev_cutoff) {
			return 1;
		}
	}
	return 0;
}

static void cleanup_critical_levels(struct critical_level *head)
{
	while (head) {
		struct critical_level *target = head;

		head = head->next;
		free(target);
	}
}

static void cleanup_o_critical_levels(struct o_critical_level *head)
{
	while (head) {
		struct o_critical_level *target = head;

		head = head->next;
		free(target);
	}
}

static void free_constants(struct angband_constants *z)
{
	if (!z)
		return;
	cleanup_critical_levels(z->m_crit_level_head);
	cleanup_critical_levels(z->r_crit_level_head);
	cleanup_o_critical_levels(z->o_m_crit_level_head);
	cleanup_o_critical_levels(z->o_r_crit_level_head);
	free(z);
}

static int message_lookup_by_name(const char *name)
{
	char *end;
	unsigned long number = strtoul(name, &end, 10);
	size_t i;
	if (end != name) {
		while (isspace((unsigned char)*end))
			end++;
		return !*end && number < sizeof(messages)/sizeof(*messages) ? (int)number : -1;
	}
	for (i = 0; i < sizeof(messages)/sizeof(*messages); ++i) {
		const char *s = name, *m = messages[i];
		while (*m && toupper((unsigned char)*s) == *m) {
			++s;
			++m;
		}
		if (!*m && !*s)
			return (int)i;
	}
	return -1;
}

static int parse_int(char **text, int *value, char delimiter)
{
	char *end;
	long n;
	errno = 0;
	n = strtol(*text, &end, 0);
	if (errno || end == *text || *end != delimiter || n < INT_MIN || n > INT_MAX)
		return 0;
	*value = (int)n;
	*text = end + (delimiter != 0);
	return 1;
}

static int parse_uint(char **text, unsigned int *value)
{
	char *end;
	unsigned long n;
	errno = 0;
	while (isspace((unsigned char)**text))
		++*text;
	n = strtoul(*text, &end, 0);
	if (errno || end == *text || *end != ':' || **text == '-' || n > UINT_MAX)
		return 0;
	*value = (unsigned int)n;
	*text = end + 1;
	return 1;
}

/* init.c's four critical-level handlers, paired by record format.
 * Preserve file order, including the final catch-all entry. */
static int parse_critical_level(struct critical_level **tail, char *text)
{
	struct critical_level level = {0};
	if (!parse_int(&text, &level.cutoff, ':') ||
	    !parse_int(&text, &level.mult, ':') ||
	    !parse_int(&text, &level.add, ':'))
		return 0;
	level.msgt = message_lookup_by_name(text);
	if (level.msgt < 0)
		return 0;
	while (*tail)
		tail = &(*tail)->next;
	*tail = malloc(sizeof(level));
	if (!*tail)
		return 0;
	**tail = level;
	return 1;
}

static int parse_o_critical_level(struct o_critical_level **tail, char *text)
{
	struct o_critical_level level = {0};
	if (!parse_uint(&text, &level.chance) || !level.chance ||
	    !parse_uint(&text, &level.added_dice))
		return 0;
	level.msgt = message_lookup_by_name(text);
	if (level.msgt < 0)
		return 0;
	while (*tail)
		tail = &(*tail)->next;
	*tail = malloc(sizeof(level));
	if (!*tail)
		return 0;
	**tail = level;
	return 1;
}

static int parse_line(struct angband_constants *z, char *line, unsigned char *seen)
{
	char *text;
	size_t i;
	int value;

	while (isspace((unsigned char)*line))
		++line;
	if (!*line || *line == '#')
		return 1;
	text = strchr(line, ':');
	if (!text)
		return 0;
	*text++ = 0;
	if (!strcmp(line, "melee-critical-level"))
		return parse_critical_level(&z->m_crit_level_head, text);
	if (!strcmp(line, "ranged-critical-level"))
		return parse_critical_level(&z->r_crit_level_head, text);
	if (!strcmp(line, "o-melee-critical-level"))
		return parse_o_critical_level(&z->o_m_crit_level_head, text);
	if (!strcmp(line, "o-ranged-critical-level"))
		return parse_o_critical_level(&z->o_r_crit_level_head, text);

	text[-1] = ':';
	text = strchr(text, ':');
	if (!text)
		return 0;
	*text++ = 0;
	if (!parse_int(&text, &value, 0))
		return 0;
	for (i = 0; i < sizeof(fields)/sizeof(*fields); ++i) {
		char *dest;
		if (strcmp(fields[i].key, line))
			continue;
		dest = (char *)z + fields[i].offset;
		if (fields[i].width == sizeof(uint16_t)) {
			if (value < 0 || value > UINT16_MAX)
				return 0;
			*(uint16_t *)dest = (uint16_t)value;
		} else {
			*(int *)dest = value;
		}
		seen[i] = 1;
		return 1;
	}
	return 0;
}

int FPA_ConstantsInit(char *text)
{
	unsigned char seen[sizeof(fields)/sizeof(*fields)] = {0};
	struct angband_constants *z;
	int line = 1;
	if (z_info)
		return 0;
	z = calloc(1, sizeof(*z));
	if (!z)
		return line;
	while (*text) {
		char *next = text + strcspn(text, "\r\n");
		if (*next) {
			char eol = *next;
			*next++ = 0;
			if (eol == '\r' && *next == '\n')
				++next;
		}
		if (!parse_line(z, text, seen)) {
			free_constants(z);
			return line;
		}
		text = next;
		++line;
	}
	/* Require all scalar settings. Angband allows empty critical lists. */
	if (memchr(seen, 0, sizeof(seen)) ||
	    check_critical_levels(z->m_crit_level_head) ||
	    check_critical_levels(z->r_crit_level_head)) {
		free_constants(z);
		return line;
	}
	z_info = z;
	return 0;
}

const struct angband_constants *FPA_Constants(void)
{
	return z_info;
}

void FPA_ConstantsShutdown(void)
{
	free_constants(z_info);
	z_info = NULL;
}
