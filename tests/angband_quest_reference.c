/* Build with Angband's unit test core and test-utils, without unit-test.c.
 * Pass a private lib directory with trailing separator. Redirect stdout. */
#include "angband.h"
#include "init.h"
#include "monster.h"
#include "ui-visuals.h"
#include "mon-spell.h"
#include "mon-blows.h"
#include "object.h"
#include "player.h"
#include "player-quest.h"
#include "player-util.h"

int forcepath, verbose;

static void print_flags(const bitflag *flags)
{
	int i;
	for (i = 1; i < RF_MAX; ++i)
		putchar(rf_has(flags, i) ? '1' : '0');
	putchar('\n');
}

/* mon-init.c sets cycles before assigning ridx. Read the declared keys
 * independently and query Angband's initialized tables by group and name. */
static char **declared_cycles(const char *lib)
{
	char path[1024], line[1024];
	int i = -1;
	FILE *file;
	char **keys;
	snprintf(path, sizeof(path), "%sgamedata/monster.txt", lib);
	file = fopen(path, "r");
	if (!file)
		return NULL;
	keys = mem_zalloc(z_info->r_max * sizeof(*keys));
	while (fgets(line, sizeof(line), file)) {
		char *key, *sep;
		if (!strncmp(line, "name:", 5))
			++i;
		if (strncmp(line, "color-cycle:", 12))
			continue;
		key = line + 12;
		key[strcspn(key, "\r\n")] = 0;
		sep = strchr(key, ':');
		if (!sep || i < 0 || i >= z_info->r_max)
			exit(3);
		*sep = 0;
		if (visuals_cycler_get_attr_for_frame(key, sep + 1, 0) != BASIC_COLORS) {
			*sep = ':';
			string_free(keys[i]);
			keys[i] = string_make(key);
		}
	}
	fclose(file);
	return keys;
}

int main(int argc, char **argv)
{
	int i, mask, depth, added;
	if (argc != 2)
		return 1;
	init_file_paths(argv[1], argv[1], argv[1]);
	struct monster_base *b;
	init_angband();
	char **keys = declared_cycles(argv[1]);
	if (!keys)
		return 3;
	for (const struct blow_method *m = &blow_methods[1]; m; m = m->next) {
		printf("%s:%d:%d:%d:%d:%d:%d:%s\n", m->name, m->cut, m->stun, m->miss,
			m->phys, m->msgt, m->num_messages, m->desc);
		for (const struct blow_message *a = m->messages; a; a = a->next)
			printf("+%s\n", a->act_msg);
	}
	for (b = rb_info; b; b = b->next) {
		printf("%s:%c:%d:%s:", b->name, b->d_char, b->pain->pain_idx, b->text);
		print_flags(b->flags);
		for (int j = 0; j < 7; ++j)
			printf("+%s\n", b->pain->messages[j]);
	}
	for (i = 0; i < z_info->r_max; ++i) {
		const struct monster_race *r = &r_info[i];
		if (r->name) {
			printf("%d %d %d %d %d %d %d %d %d %d %d %d %d %d %s\n",
				r->ridx, r->speed, r->avg_hp, r->light, r->hearing, r->smell,
				r->ac, r->sleep, r->level, r->rarity, r->mexp, r->freq_innate,
				r->freq_spell, r->spell_power, r->name);
			printf("%s:%c:", r->base->name, r->d_char);
			print_flags(r->flags);
			for (int j = 1; j < RSF_MAX; ++j)
				putchar(rsf_has(r->spell_flags, j) ? '1' : '0');
			putchar('\n');
			for (int j = 0; j < z_info->mon_blows_max && r->blow[j].method; ++j) {
				const struct monster_blow *b = &r->blow[j];
				printf("%s:%s:%d:%d:%d:%d\n", b->method->name, b->effect->name,
					b->dice.base, b->dice.dice, b->dice.sides, b->dice.m_bonus);
			}
			putchar('\n');
			for (const struct monster_drop *d = r->drops; d; d = d->next) {
				const struct object_kind *k = d->kind;
				printf("%d:%d:%d:%u:%u:%u\n", k ? (int)k->tval : (int)d->tval,
					k ? (int)k->sval : 0, k ? (int)k->kidx : -1,
					d->percent_chance, d->min, d->max);
			}
			putchar('\n');
			for (const struct monster_friends *f = r->friends; f; f = f->next)
				printf("race:%d:%d:%u:%u:%u\n", f->race->ridx, f->role,
					f->percent_chance, f->number_dice, f->number_side);
			for (const struct monster_friends_base *f = r->friends_base; f; f = f->next)
				printf("base:%s:%d:%u:%u:%u\n", f->base->name, f->role,
					f->percent_chance, f->number_dice, f->number_side);
			putchar('\n');
			for (const struct monster_mimic *m = r->mimic_kinds; m; m = m->next)
				printf("mimic:%d:%d:%d\n", m->kind->tval, m->kind->sval, m->kind->kidx);
			putchar('\n');
			printf("shapes:%d\n", r->num_shapes);
			for (const struct monster_shape *s = r->shapes; s; s = s->next) {
				if (s->base)
					printf("base:%s\n", s->base->name);
				else
					printf("race:%d\n", s->race->ridx);
			}
			printf("%c%s\n", r->text ? '+' : '-', r->text ? r->text : "");
			printf("%c%s\n", r->plural ? '+' : '-', r->plural ? r->plural : "");
			for (const struct monster_altmsg *m = r->spell_msgs; m; m = m->next)
				printf("%d:%d:+%s\n", m->index, m->msg_type, m->message);
			putchar('\n');
			printf("%u:%s\n", r->d_attr, keys[i] ? keys[i] : "");
			char *sep = keys[i] ? strchr(keys[i], ':') : NULL;
			if (sep) *sep = 0;
			for (int frame = 0; frame < 64; ++frame) {
				unsigned int attr = sep ?
					visuals_cycler_get_attr_for_frame(keys[i], sep + 1, frame) :
					visuals_flicker_get_attr_for_frame(r->d_attr, frame);
				printf("%02x", attr);
			}
			putchar('\n');
			string_free(keys[i]);
		}
	}
	if (z_info->quest_max != 2)
		return 2;
	for (i = 0; i < z_info->quest_max; ++i)
		printf("%d %d %d %s\n", quests[i].level, quests[i].race->ridx,
			quests[i].max_num, quests[i].name);

	for (mask = 0; mask < 4; ++mask) {
		player_quests_reset(player);
		for (i = 0; i < z_info->quest_max; ++i)
			if (mask & (1 << i)) player->quests[i].level = 0;
		for (depth = 0; depth < z_info->max_depth; ++depth)
			for (added = -128; added <= 128; ++added)
				printf("%d\n", dungeon_get_next_level(player, depth, added));
	}
	mem_free(keys);
	cleanup_angband();
	return 0;
}
