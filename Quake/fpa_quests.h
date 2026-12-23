/* Fixed quests from quest.txt. Definitions live as long as the race list.
 * A player owns a separate progress array, zeroed at birth. */
#ifndef FPA_QUESTS_H
#define FPA_QUESTS_H
#include "fpa_races.h"

typedef struct {
	const char *name;
	const fpa_race_t *race;
	int level, max_num;
} fpa_quest_t;

int FPA_QuestsInit (char *text);
void FPA_QuestsShutdown (void);
const fpa_quest_t *FPA_QuestByIndex (int index);

/* Free with free() before shutting down quest data. */
int *FPA_NewQuestProgress (void);
int FPA_IsQuest (const int *progress, int depth);
int FPA_NextDepth (const int *progress, int depth, int added);
/* Returns the number of quests newly completed. No map or victory effects. */
int FPA_QuestKill (int *progress, int depth, int ridx);
#endif
