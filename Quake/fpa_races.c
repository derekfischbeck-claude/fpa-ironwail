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

static int parse_stat(fpa_race_t *r, const char *key, const char *value)
{
	int n;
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
	/* Other directives, including blows and spell lists, remain server-owned. */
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
	if (!FPA_Constants())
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
}
