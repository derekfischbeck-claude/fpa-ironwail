/**
 * \file fpa_quests.c
 * \brief Fixed quests and dungeon descent from player-quest.c and player-util.c.
 *
 * Copyright (c) 2011, 2013 Angband developers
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
#include "fpa_quests.h"
#include "fpa_constants.h"
#include "fpa_records.h"
#include "fpa_world.h"

static fpa_quest_t *quests;
static int quest_count;

const fpa_quest_t *FPA_QuestByIndex(int index)
{
	return index >= 0 && index < quest_count ? &quests[index] : NULL;
}

static void free_quests(fpa_quest_t *list, int count)
{
	while (count)
		free((void *)list[--count].name);
	free(list);
}

static int complete_record(const fpa_quest_t *q)
{
	return q->race && q->level > 0 && q->max_num > 0;
}

int FPA_QuestsInit(char *text)
{
	const struct angband_constants *z = FPA_Constants();
	fpa_quest_t *list = NULL, *q = NULL;
	int count = 0, line = 0;
	if (quests)
		return 0;
	if (!z)
		return 1;
	while (*text) {
		char *key = next_line(&text), *value;
		++line;
		if (!*key || *key == '#')
			continue;
		value = strchr(key, ':');
		if (!value || !value[1])
			goto fail;
		*value++ = 0;
		if (!strcmp(key, "name")) {
			fpa_quest_t *more;
			if (q && !complete_record(q))
				goto fail;
			more = realloc(list, (count + 1) * sizeof(*list));
			if (!more)
				goto fail;
			list = more;
			q = &list[count++];
			memset(q, 0, sizeof(*q));
			q->name = copy_name(value);
			if (!q->name)
				goto fail;
		} else if (!q) {
			goto fail;
		} else if (!strcmp(key, "level")) {
			if (!read_number(value, &q->level) || q->level <= 0 ||
			    q->level >= z->max_depth || !FPA_LevelByDepth(q->level))
				goto fail;
		} else if (!strcmp(key, "race")) {
			q->race = FPA_LookupMonster(value);
			if (!q->race)
				goto fail;
		} else if (!strcmp(key, "number")) {
			if (!read_number(value, &q->max_num) || q->max_num <= 0)
				goto fail;
		} else {
			goto fail;
		}
	}
	if (!q || !complete_record(q)) {
		++line;
		goto fail;
	}
	quests = list;
	quest_count = count;
	return 0;
fail:
	free_quests(list, count);
	return line;
}

void FPA_QuestsShutdown(void)
{
	free_quests(quests, quest_count);
	quests = NULL;
	quest_count = 0;
}

int *FPA_NewQuestProgress(void)
{
	return quest_count ? calloc(quest_count, sizeof(int)) : NULL;
}

int FPA_IsQuest(const int *progress, int depth)
{
	int i;
	if (!depth || !progress)
		return 0;
	for (i = 0; i < quest_count; ++i)
		if (quests[i].level == depth && progress[i] < quests[i].max_num)
			return 1;
	return 0;
}

/* dungeon_get_next_level checks the starting level too, only on descent. */
int FPA_NextDepth(const int *progress, int depth, int added)
{
	const struct angband_constants *z = FPA_Constants();
	int64_t target;
	int i;
	if (!progress || !quests || !z || depth < 0 || depth >= z->max_depth)
		return -1;
	target = depth + (int64_t)added * z->stair_skip;
	if (target >= z->max_depth) target = z->max_depth - 1;
	if (target < 0) target = 0;
	for (i = depth; i <= target; ++i)
		if (FPA_IsQuest(progress, i))
			return i;
	return (int)target;
}

int FPA_QuestKill(int *progress, int depth, int ridx)
{
	int completed = 0, i;
	if (!progress)
		return 0;
	for (i = 0; i < quest_count; ++i) {
		const fpa_quest_t *q = &quests[i];
		if (q->level == depth && q->race->ridx == ridx && progress[i] < q->max_num) {
			if (++progress[i] == q->max_num)
				++completed;
		}
	}
	return completed;
}
