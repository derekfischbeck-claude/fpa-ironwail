/**
 * \file fpa_world.c
 * \brief Angband level directory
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
 * Adapted from Angband init.c world_parser and game-world.c level_by_name
 * and level_by_depth (Ben Harrison, James E. Wilson, Robert A. Koeneke).
 */
#include "fpa_world.h"
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

struct level_entry {
	fpa_world_level_t level;
	struct level_entry *next;
	int line;
	/* The three strings follow the entry in the same allocation. */
};

static struct level_entry *world;

static const fpa_world_level_t *level_by_name(const struct level_entry *entry, const char *name)
{
	for (; entry; entry = entry->next)
		if (!strcmp(entry->level.name, name))
			return &entry->level;
	return NULL;
}

const fpa_world_level_t *FPA_LevelByName(const char *name)
{
	return name ? level_by_name(world, name) : NULL;
}

const fpa_world_level_t *FPA_LevelByDepth(int depth)
{
	const struct level_entry *entry;
	for (entry = world; entry; entry = entry->next)
		if (entry->level.depth == depth)
			return &entry->level;
	return NULL;
}

static void free_levels(struct level_entry *entry)
{
	while (entry) {
		struct level_entry *next = entry->next;
		free(entry);
		entry = next;
	}
}

static struct level_entry *parse_level(char *text, int line)
{
	char *end, *name, *up, *down, *strings;
	struct level_entry *entry;
	long depth;
	size_t bytes;

	if (strncmp(text, "level:", 6))
		return NULL;
	text += 6;
	errno = 0;
	depth = strtol(text, &end, 0);
	if (errno || end == text || *end != ':' || depth < INT_MIN || depth > INT_MAX)
		return NULL;

	name = end + 1;
	bytes = strlen(name) + 1;
	up = strchr(name, ':');
	if (!up || up == name)
		return NULL;
	*up++ = 0;
	down = strchr(up, ':');
	if (!down || down == up || !down[1] || strchr(down + 1, ':'))
		return NULL;
	*down++ = 0;

	entry = malloc(sizeof(*entry) + bytes);
	if (!entry)
		return NULL;
	strings = (char *)(entry + 1);
	memcpy(strings, name, bytes);
	entry->level.depth = (int)depth;
	entry->level.name = strings;
	entry->level.up = !strcmp(up, "None") ? NULL : strings + (up - name);
	entry->level.down = !strcmp(down, "None") ? NULL : strings + (down - name);
	entry->next = NULL;
	entry->line = line;
	return entry;
}

int FPA_WorldInit(char *text)
{
	struct level_entry *head = NULL, **tail = &head, *entry;
	int line = 1;
	if (world)
		return 0;
	while (*text) {
		char *next = text + strcspn(text, "\r\n");
		if (*next) {
			char eol = *next;
			*next++ = 0;
			if (eol == '\r' && *next == '\n')
				++next;
		}
		while (isspace((unsigned char)*text))
			++text;
		if (*text && *text != '#') {
			*tail = parse_level(text, line);
			if (!*tail) {
				free_levels(head);
				return line;
			}
			tail = &(*tail)->next;
		}
		text = next;
		++line;
	}
	if (!head)
		return line;

	/* Forward references are legal. Check both directions before publishing. */
	for (entry = head; entry; entry = entry->next) {
		const fpa_world_level_t *level = &entry->level;
		if ((level->up && !level_by_name(head, level->up)) ||
		    (level->down && !level_by_name(head, level->down))) {
			line = entry->line;
			free_levels(head);
			return line;
		}
	}
	world = head;
	return 0;
}

void FPA_WorldShutdown(void)
{
	free_levels(world);
	world = NULL;
}
