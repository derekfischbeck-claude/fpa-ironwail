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
const fpa_race_t *FPA_LookupMonster(const char *name)
{
	const fpa_race_t *closest = NULL;
	int i;
	if (!name || !*name)
		return NULL;
	for (i = 0; i < race_count; ++i) {
		const char *start;
		for (start = races[i].name; *start; ++start) {
			const char *p = start, *q = name;
			while (*q && toupper((unsigned char)*p) == toupper((unsigned char)*q)) {
				++p;
				++q;
			}
			if (!*q) {
				if (!*p && start == races[i].name)
					return &races[i];
				if (!closest)
					closest = &races[i];
			}
			if (closest)
				break;
		}
	}
	return closest;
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
			if (!read_number(value, &b->pain) || b->pain < 0)
				goto fail;
		} else if (!strcmp(key, "flags")) {
			if (!parse_flags(race_names, b->flags, value, 1))
				goto fail;
		} else if (!strcmp(key, "desc")) {
			size_t n = b->description ? strlen(b->description) : 0;
			char *desc = realloc((void *)b->description, n + strlen(value) + 1);
			if (!desc)
				goto fail;
			memcpy(desc + n, value, strlen(value) + 1);
			b->description = desc;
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

static int parse_stat(fpa_race_t *r, const char *key, char *value)
{
	int n;
	if (!strcmp(key, "base")) {
		const fpa_base_t *b;
		for (b = bases; b && strcmp(b->name, value); b = b->next)
			;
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
	if (!strcmp(key, "flags")) return parse_flags(race_names, r->flags, value, 1);
	if (!strcmp(key, "flags-off")) return parse_flags(race_names, r->flags, value, 0);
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
	/* Other directives, including blows and drops, remain server-owned. */
	return 1;
}

static void free_races(fpa_race_t *list, int count)
{
	while (count)
		free((void *)list[--count].name);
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
		} else if (!count || !parse_stat(&list[count - 1], key, value)) {
			goto fail;
		}
	}
	if (!count)
		return 1;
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
	free_bases(bases);
	bases = NULL;
}
