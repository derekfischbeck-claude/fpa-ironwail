/* Run in a private lib/gamedata directory. Pass the Angband reference
 * output from angband_quest_reference.c as the only argument. */
#include "../Quake/fpa_quests.h"
#include "../Quake/fpa_constants.h"
#include "../Quake/fpa_world.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { \
	fprintf(stderr, "line %d, record %d: %s\n", __LINE__, i, #expr); return 1; \
} } while (0)

static int load(const char *name, int (*parse)(char *))
{
	FILE *file = fopen(name, "rb");
	int result = -1;
	if (file && !fseek(file, 0, SEEK_END)) {
		long size = ftell(file);
		char *data = size > 0 ? malloc(size + 1) : NULL;
		rewind(file);
		if (data && fread(data, 1, size, file) == (size_t)size) {
			data[size] = 0;
			result = parse(data);
		}
		free(data);
	}
	if (file) fclose(file);
	return result;
}

static int load_bases(void)
{
	return load("blow_methods.txt", FPA_MethodsInit) ||
		load("pain.txt", FPA_PainInit) || load("monster_base.txt", FPA_BasesInit);
}

static int match_flags(FILE *ref, const char *prefix, const unsigned char *flags, int count)
{
	int j;
	while (*prefix)
		if (getc(ref) != *prefix++)
			return 0;
	for (j = 1; j < count; ++j)
		if (getc(ref) != '0' + flags[j])
			return 0;
	return getc(ref) == '\n';
}

static int match_optional_text(FILE *ref, const char *text)
{
	if (getc(ref) != (text ? '+' : '-'))
		return 0;
	while (text && *text)
		if (getc(ref) != (unsigned char)*text++)
			return 0;
	return getc(ref) == '\n';
}

int main(int argc, char **argv)
{
	int i = 0, mask, depth, added, expected, *progress, *other;
	char line[1024], actual[1024];
	char bad_race[] = "name:one\nspeed:110\nname:two\nspell-freq:0";
	char bad_target[] = "name:test\nlevel:99\nrace:missing target\nnumber:1";
	char bad_depth[] = "name:test\nlevel:128\nrace:Sauron\nnumber:1";
	char partial[] = "name:test\nlevel:99\nrace:Sauron";
	char multi[] = "name:test\r\nlevel:12\r\nrace:SAURON, THE SORCERER\r\nnumber:2";
	const fpa_base_t *b;
	char invalid[] = "name:test\nflags:UNKNOWN";
	char missing[] = "name:test\nbase:missing";
	int cycles = 0, messages = 0, actions = 0;
	char bad_msg_type[] = "name:test\nact:one\nmsg:UNKNOWN";
	char bad_flag[] = "name:test\nphys:-1";
	char custom[] = "name:TEST\nmsg:mon_hit\ncut:2\ndesc:one\ndesc: two\nact:first\nact:last";
	char custom_race[] = "name:test\nblow:TEST";
	char orphan_pain[] = "message:ouch";
	char short_pain[] = "type:1\nmessage:ouch";
	char long_pain[] = "type:1\nmessage:a\nmessage:b\nmessage:c\nmessage:d\n"
		"message:e\nmessage:f\nmessage:g\nmessage:h";
	char missing_pain[] = "name:test\npain:13";
	int seen_pain[13] = {0};
	char bad_msg[] = "name:first\nmessage-vis:WOUND:old\nmessage-miss:unknown";
	char msgs[] = "name:first\nmessage-vis:WOUND:old\nmessage-vis:WOUND: {name}: new  \n"
		"message-invis:WOUND: \t\nmessage-miss:WOUND\nmessage-vis:SHRIEK:";
	char no_steps[] = "cycle:bad:empty";
	char no_cycle[] = "cycle-color:r";
	char missing_color[] = "name:test\ncolor:";
	char no_group[] = "name:test\ncolor-cycle::storm";
	char no_key[] = "name:test\ncolor-cycle:fancy:";
	char visuals[] = "cycle:test:case\ncycle-color:b\ncycle:test:case\ncycle-color:r\ncycle-color:R";
	char colors[] = "name:a\ncolor:LiGhT sLaTe\ncolor-cycle:test:case\ncolor-cycle:test:missing\n"
		"name:b\ncolor:unknown\ncolor-cycle:Test:case\nname:c\ncolor:?\nname:d\ncolor: ";
	int mimics = 0, shapes = 0, descriptions = 0, plurals = 0;
	char orphan[] = "plural:mice";
	char names[] = "name:mouse\r\nplural:mouses\r\nplural:mice:  grey\r\nplural:\r\n"
		"name:cat\r\nplural:\r\nname:dog\r\nplural";
	char empty_desc[] = "name:test\ndesc:first\ndesc:";
	char prose[] = "name:first\r\ndesc:One: two\r\ndesc:  thr\r\ndesc:ee.\r\nname:second";
	char unknown_shape[] = "name:first\nshape:person\nshape:Same\nname:second";
	char empty_shape[] = "name:first\nshape:";
	char forms[] = "name:first\nshape:person\nshape:PERSON\nshape:cat\nshape:wild\n"
		"shape:person\nname:wild cat\nname:cat\nname:person";
	char bad_mimic[] = "name:test\nmimic:gold:copper\nmimic:food:Phase Door";
	char unknown_type[] = "name:test\nmimic:missing:1";
	char missing_kind[] = "name:test\nmimic:chest";
	char unknown_id[] = "name:test\nmimic:19:9999";
	int blows = 0, drops = 0, friends = 0, bases = 0;
	char unknown_friend[] = "name:first\nfriends:50:2d4:unknown\nname:second";
	char unknown_base[] = "name:first\nfriends-base:5:1d2:missing";
	char bad_role[] = "name:first\nfriends:20:1d3:same:leader";
	char bad_base_role[] = "name:first\nfriends-base:5:1d2:person:member";
	char bad_group[] = "name:first\nfriends:50:2d:same";
	char bad_percent[] = "name:first\nfriends:-1:1d2:same";
	char group[] = "name:first\nfriends:55:3+2d4M1:Cat:bodyguard\nfriends-base:7:d3:person:servant\n"
		"friends:100:1d2:sAmE\nname:wild cat\nfriends:30:1d1:FIR\nname:cat";
	char bad_object[] = "name:one\ntype:food\nname:two\ntype:missing";
	char bad_type[] = "name:test\ndrop-base:no category:5:1:2";
	char bad_kind[] = "name:test\ndrop:food:Phase Door:5:1:2";
	char bad_min[] = "name:test\ndrop-base:food:10:1:1\ndrop:scroll:Phase Door:5:100:1";
	char bad_max[] = "name:test\ndrop-base:food:10:1:100";
	char bad_chance[] = "name:test\ndrop-base:food:-1:1:2";
	char incomplete[] = "name:test\ndrop:scroll:Phase Door:5:1";
	char items[] = "name:test\ndrop:LIGHT:wooden torch:100:0:99\ndrop-base:magic book:7:1:1\n"
		"drop:19:1:5:2:3\nmimic:LIGHT:wooden torch\nmimic:light:Lantern\nmimic:19:1";
	char bad_method[] = "name:test\nblow:HIT\nblow:HURT";
	char bad_effect[] = "name:test\nblow:HIT:BITE";
	char bad_dice[] = "name:test\nblow:HIT:HURT:2d";
	char bad_range[] = "name:test\nblow:HIT:HURT:2147483648d6";
	char mixed[] = "name:test\nblow:BEG\nblow:TOUCH:POISON\nblow:HIT:HURT:-3+2d6M4\n"
		"blow:KICK:HURT:d8\nblow:KICK:HURT:10";
	char invalid_spell[] = "name:test\nspells:BR_FIRE | EVIL";
	char spells[] = "name:first\nspells:WEAVE | BR_FIRE\nspells:BA_ACID | WEAVE\n"
		"name:second\nspell-freq:5\nspells:BA_ACID | SHRIEK\ninnate-freq:2\n"
		"name:third\nspells:BR_COLD\nname:fourth\nspells:S_UNIQUE";
	char invalid_off[] = "name:test\nflags-off:UNKNOWN";
	char order[] = "name:test\nflags:ORC\nbase:ancient dragon\nflags-off:EVIL | SMART\nflags:SMART";
	FILE *ref;

	CHECK(argc == 2 && (ref = fopen(argv[1], "r")) != NULL);
	CHECK(!load("constants.txt", FPA_ConstantsInit));
	CHECK(!load("world.txt", FPA_WorldInit));
	CHECK(FPA_VisualsInit(no_steps) == 1);
	CHECK(FPA_VisualsInit(no_cycle) == 1);
	CHECK(!load("visuals.txt", FPA_VisualsInit));
	CHECK(FPA_PainInit(orphan_pain) == 1);
	CHECK(FPA_PainInit(short_pain) == 2);
	CHECK(FPA_PainInit(long_pain) == 9);
	CHECK(FPA_MethodsInit(bad_msg_type) == 3 && !FPA_BlowMethods());
	CHECK(FPA_MethodsInit(bad_flag) == 2 && !FPA_BlowMethods());
	CHECK(!load("blow_methods.txt", FPA_MethodsInit));
	for (const fpa_method_t *m = FPA_BlowMethods(); m; m = m->next) {
		int count = 0;
		snprintf(actual, sizeof(actual), "%s:%d:%d:%d:%d:%d:%d:%s\n", m->name,
			m->cut, m->stun, m->miss, m->phys, m->msgt, m->num_messages, m->description);
		CHECK(fgets(line, sizeof(line), ref) && !strcmp(actual, line));
		for (const fpa_action_t *a = m->actions; a; a = a->next) {
			CHECK(match_optional_text(ref, a->text));
			++count;
		}
		CHECK(count == m->num_messages);
		actions += count;
		++i;
	}
	CHECK(i == 19 && actions == 33);
	i = 0;
	CHECK(!load("pain.txt", FPA_PainInit));
	CHECK(FPA_BasesInit(missing_pain) == 2 && !FPA_MonsterBases());
	CHECK(FPA_BasesInit(invalid) == 2 && !FPA_MonsterBases());
	CHECK(!load("monster_base.txt", FPA_BasesInit));
	for (b = FPA_MonsterBases(); b; b = b->next, ++i) {
		CHECK(b->pain && b->pain->index >= 1 && b->pain->index <= 12);
		seen_pain[b->pain->index] = 1;
		snprintf(actual, sizeof(actual), "%s:%c:%d:%s:", b->name, b->glyph, b->pain->index, b->description);
		CHECK(match_flags(ref, actual, b->flags, FPA_RF_MAX));
		for (int j = 0; j < 7; ++j)
			CHECK(match_optional_text(ref, b->pain->messages[j]));
	}
	CHECK(i == 56);
	for (int j = 1; j <= 12; ++j)
		CHECK(seen_pain[j]);
	CHECK(FPA_RacesInit(missing_color) == 2 && !FPA_RaceByIndex(0));
	CHECK(FPA_RacesInit(no_group) == 2 && !FPA_RaceByIndex(0));
	CHECK(FPA_RacesInit(no_key) == 2 && !FPA_RaceByIndex(0));
	CHECK(FPA_RacesInit(bad_msg) == 3 && !FPA_RaceByIndex(0));
	CHECK(FPA_RacesInit(orphan) == 1 && !FPA_RaceByIndex(0));
	CHECK(FPA_RacesInit(empty_desc) == 3 && !FPA_RaceByIndex(0));
	CHECK(FPA_RacesInit(unknown_shape) == 3 && !FPA_RaceByIndex(0));
	CHECK(FPA_RacesInit(empty_shape) == 2 && !FPA_RaceByIndex(0));
	CHECK(FPA_RacesInit(unknown_friend) == 2 && !FPA_RaceByIndex(0));
	CHECK(FPA_RacesInit(unknown_base) == 2 && !FPA_RaceByIndex(0));
	CHECK(FPA_RacesInit(bad_role) == 2 && !FPA_RaceByIndex(0));
	CHECK(FPA_RacesInit(bad_base_role) == 2 && !FPA_RaceByIndex(0));
	CHECK(FPA_RacesInit(bad_group) == 2 && !FPA_RaceByIndex(0));
	CHECK(FPA_RacesInit(bad_percent) == 2 && !FPA_RaceByIndex(0));
	CHECK(FPA_DropKindsInit(bad_object) == 4);
	CHECK(!load("object.txt", FPA_DropKindsInit));
	CHECK(FPA_RacesInit(bad_mimic) == 3 && !FPA_RaceByIndex(0));
	CHECK(FPA_RacesInit(unknown_type) == 2 && !FPA_RaceByIndex(0));
	CHECK(FPA_RacesInit(missing_kind) == 2 && !FPA_RaceByIndex(0));
	CHECK(FPA_RacesInit(unknown_id) == 2 && !FPA_RaceByIndex(0));
	CHECK(FPA_RacesInit(bad_type) == 2 && !FPA_RaceByIndex(0));
	CHECK(FPA_RacesInit(bad_kind) == 2 && !FPA_RaceByIndex(0));
	CHECK(FPA_RacesInit(bad_min) == 3 && !FPA_RaceByIndex(0));
	CHECK(FPA_RacesInit(bad_max) == 2 && !FPA_RaceByIndex(0));
	CHECK(FPA_RacesInit(bad_chance) == 2 && !FPA_RaceByIndex(0));
	CHECK(FPA_RacesInit(incomplete) == 2 && !FPA_RaceByIndex(0));
	CHECK(FPA_RacesInit(bad_method) == 3 && !FPA_RaceByIndex(0));
	CHECK(FPA_RacesInit(bad_effect) == 2 && !FPA_RaceByIndex(0));
	CHECK(FPA_RacesInit(bad_dice) == 2 && !FPA_RaceByIndex(0));
	CHECK(FPA_RacesInit(bad_range) == 2 && !FPA_RaceByIndex(0));
	CHECK(FPA_RacesInit(invalid_spell) == 2 && !FPA_RaceByIndex(0));
	CHECK(FPA_RacesInit(missing) == 2 && !FPA_RaceByIndex(0));
	CHECK(FPA_RacesInit(invalid_off) == 2 && !FPA_RaceByIndex(0));
	CHECK(FPA_RacesInit(bad_race) == 4 && !FPA_RaceByIndex(0));
	CHECK(!load("monster.txt", FPA_RacesInit));
	for (i = 0; i < 624; ++i) {
		const fpa_race_t *r = FPA_RaceByIndex(i);
		CHECK(r && FPA_LookupMonster(r->name) == r);
		snprintf(actual, sizeof(actual), "%d %d %d %d %d %d %d %d %d %d %d %d %d %d %s",
			r->ridx, r->speed, r->avg_hp, r->light, r->hearing, r->smell, r->ac,
			r->sleep, r->level, r->rarity, r->mexp, r->freq_innate, r->freq_spell,
			r->spell_power, r->name);
		CHECK(fgets(line, sizeof(line), ref));
		line[strcspn(line, "\r\n")] = 0;
		CHECK(!strcmp(actual, line));
		CHECK(r->base);
		snprintf(actual, sizeof(actual), "%s:%c:", r->base->name, r->glyph);
		CHECK(match_flags(ref, actual, r->flags, FPA_RF_MAX));
		CHECK(match_flags(ref, "", r->spell_flags, FPA_RSF_MAX));
		for (int j = 0; j < r->blow_count; ++j) {
			const fpa_blow_t *blow = &r->blows[j];
			snprintf(actual, sizeof(actual), "%s:%s:%d:%d:%d:%d\n",
				blow->method->name, blow->effect, blow->base, blow->dice, blow->sides, blow->m_bonus);
			CHECK(fgets(line, sizeof(line), ref) && !strcmp(actual, line));
			++blows;
		}
		CHECK(getc(ref) == '\n');
		for (const fpa_drop_t *d = r->drops; d; d = d->next) {
			snprintf(actual, sizeof(actual), "%d:%d:%d:%u:%u:%u\n", d->tval, d->sval,
				d->kidx, d->percent_chance, d->min, d->max);
			CHECK(fgets(line, sizeof(line), ref) && !strcmp(actual, line));
			++drops;
		}
		CHECK(getc(ref) == '\n');
		for (const fpa_friend_t *f = r->friends; f; f = f->next) {
			CHECK(f->race && !f->base && FPA_RaceByIndex(f->race->ridx) == f->race);
			snprintf(actual, sizeof(actual), "race:%d:%d:%u:%d:%d\n", f->race->ridx,
				f->role, f->percent_chance, f->dice, f->sides);
			CHECK(fgets(line, sizeof(line), ref) && !strcmp(actual, line));
			++friends;
		}
		for (const fpa_friend_t *f = r->friends_base; f; f = f->next) {
			CHECK(f->base && !f->race);
			snprintf(actual, sizeof(actual), "base:%s:%d:%u:%d:%d\n", f->base->name,
				f->role, f->percent_chance, f->dice, f->sides);
			CHECK(fgets(line, sizeof(line), ref) && !strcmp(actual, line));
			++bases;
		}
		CHECK(getc(ref) == '\n');
		for (const fpa_mimic_t *m = r->mimic_kinds; m; m = m->next) {
			snprintf(actual, sizeof(actual), "mimic:%d:%d:%d\n", m->tval, m->sval, m->kidx);
			CHECK(fgets(line, sizeof(line), ref) && !strcmp(actual, line));
			++mimics;
		}
		CHECK(getc(ref) == '\n');
		snprintf(actual, sizeof(actual), "shapes:%d\n", r->num_shapes);
		CHECK(fgets(line, sizeof(line), ref) && !strcmp(actual, line));
		int count = 0;
		for (const fpa_shape_t *s = r->shapes; s; s = s->next) {
			CHECK((s->base != NULL) != (s->race != NULL));
			if (s->base)
				snprintf(actual, sizeof(actual), "base:%s\n", s->base->name);
			else {
				CHECK(s->race == FPA_RaceByIndex(s->race->ridx));
				snprintf(actual, sizeof(actual), "race:%d\n", s->race->ridx);
			}
			CHECK(fgets(line, sizeof(line), ref) && !strcmp(actual, line));
			++count;
		}
		CHECK(count == r->num_shapes);
		shapes += count;
		CHECK(match_optional_text(ref, r->description));
		CHECK(match_optional_text(ref, r->plural));
		for (const fpa_altmsg_t *m = r->spell_msgs; m; m = m->next) {
			snprintf(actual, sizeof(actual), "%d:%d:", m->spell, m->type);
			for (const char *p = actual; *p; ++p)
				CHECK(getc(ref) == *p);
			CHECK(match_optional_text(ref, m->message));
			++messages;
		}
		CHECK(getc(ref) == '\n');
		if (r->description) ++descriptions;
		if (r->plural) ++plurals;
		if (r->color_cycle) ++cycles;
		snprintf(actual, sizeof(actual), "%u:%s\n", r->d_attr,
			r->color_cycle ? r->color_cycle->key : "");
		CHECK(fgets(line, sizeof(line), ref) && !strcmp(actual, line));
		for (unsigned int frame = 0; frame < 64; ++frame) {
			unsigned int attr = FPA_RaceFlickerColor(r, frame);
			snprintf(actual + frame * 2, 3, "%02x", attr);
		}
		CHECK(fgets(line, sizeof(line), ref) && line[128] == '\n' && !strncmp(actual, line, 128));
	}
	/* Angband uses the first substring when there is no exact name. */
	CHECK(FPA_LookupMonster("sauron") == FPA_RaceByIndex(540));
	CHECK(!FPA_RaceByIndex(i) && !FPA_RaceByIndex(-1));
	CHECK(FPA_QuestsInit(bad_target) == 3 && !FPA_QuestByIndex(0));
	CHECK(FPA_QuestsInit(bad_depth) == 2 && !FPA_NewQuestProgress());
	CHECK(FPA_QuestsInit(partial) && !FPA_QuestByIndex(0));
	CHECK(!load("quest.txt", FPA_QuestsInit));
	for (i = 0; i < 2; ++i) {
		const fpa_quest_t *q = FPA_QuestByIndex(i);
		CHECK(q);
		snprintf(actual, sizeof(actual), "%d %d %d %s", q->level, q->race->ridx, q->max_num, q->name);
		CHECK(fgets(line, sizeof(line), ref));
		line[strcspn(line, "\r\n")] = 0;
		CHECK(!strcmp(actual, line));
	}
	CHECK(!FPA_QuestByIndex(2));
	other = FPA_NewQuestProgress();
	CHECK(other);
	for (mask = 0; mask < 4; ++mask) {
		progress = FPA_NewQuestProgress();
		CHECK(progress && !FPA_IsQuest(progress, 0));
		for (i = 0; i < 2; ++i) {
			const fpa_quest_t *q = FPA_QuestByIndex(i);
			CHECK(!FPA_QuestKill(progress, q->level - 1, q->race->ridx));
			CHECK(!FPA_QuestKill(progress, q->level, 1));
			if (mask & (1 << i)) {
				CHECK(FPA_QuestKill(progress, q->level, q->race->ridx) == 1);
				CHECK(!FPA_QuestKill(progress, q->level, q->race->ridx));
			}
		}
		for (depth = 0; depth < 128; ++depth) {
			for (added = -128; added <= 128; ++added) {
				CHECK(fscanf(ref, "%d", &expected) == 1);
				CHECK(FPA_NextDepth(progress, depth, added) == expected);
			}
		}
		CHECK(FPA_IsQuest(other, 99) && FPA_IsQuest(other, 100));
		free(progress);
	}
	free(other);
	CHECK(fscanf(ref, "%d", &expected) == EOF && feof(ref));
	fclose(ref);
	FPA_QuestsShutdown();
	CHECK(!FPA_QuestsInit(multi));
	progress = FPA_NewQuestProgress();
	CHECK(progress && !FPA_QuestKill(progress, 12, 619));
	CHECK(FPA_NextDepth(progress, 11, 2) == 12);
	CHECK(FPA_QuestKill(progress, 12, 619) == 1);
	CHECK(FPA_NextDepth(progress, 11, 2) == 13);
	free(progress);
	FPA_QuestsShutdown();
	FPA_RacesShutdown();
	CHECK(!FPA_MonsterBases() && !FPA_BlowMethods());
	CHECK(!FPA_MethodsInit(custom));
	memset(custom, 0, sizeof(custom));
	CHECK(!load("pain.txt", FPA_PainInit));
	CHECK(!load("monster_base.txt", FPA_BasesInit));
	CHECK(!FPA_RacesInit(custom_race));
	{
		const fpa_method_t *m = FPA_BlowMethods();
		CHECK(FPA_RaceByIndex(0)->blows[0].method == m);
		CHECK(m->cut == 1 && !strcmp(m->description, "one two"));
		CHECK(!strcmp(m->actions->text, "last") && !strcmp(m->actions->next->text, "first"));
	}
	FPA_RacesShutdown();
	CHECK(!load_bases());
	CHECK(!load("object.txt", FPA_DropKindsInit));
	CHECK(!FPA_RacesInit(items));
	{
		const fpa_drop_t *d = FPA_RaceByIndex(0)->drops;
		const fpa_mimic_t *m = FPA_RaceByIndex(0)->mimic_kinds;
		CHECK(m && m->kidx == 4 && m->tval == 19 && m->sval == 1);
		CHECK(m->next && m->next->kidx == 5);
		CHECK(m->next->next && m->next->next->kidx == 4 && !m->next->next->next);
		CHECK(d && d->kidx == 4 && d->percent_chance == 5);
		d = d->next;
		CHECK(d && d->kidx == -1 && d->tval == 30 && !d->sval);
		d = d->next;
		CHECK(d && d->kidx == 4 && !d->min && d->max == 99 && !d->next);
	}
	FPA_RacesShutdown();
	CHECK(!load_bases());
	CHECK(!FPA_RacesInit(mixed));
	{
		const fpa_race_t *r = FPA_RaceByIndex(0);
		CHECK(r && r->blow_count == 5);
		CHECK(!strcmp(r->blows[0].effect, "NONE") && !r->blows[1].dice);
		CHECK(r->blows[2].base == -21 && r->blows[2].m_bonus == 4);
		CHECK(r->blows[3].dice == 1 && r->blows[3].sides == 8);
		CHECK(r->blows[4].base == 10 && !r->blows[4].dice);
	}
	FPA_RacesShutdown();
	CHECK(!load_bases());
	CHECK(!FPA_RacesInit(spells));
	CHECK(FPA_RaceByIndex(0)->spell_flags[FPA_RSF_BR_FIRE]);
	CHECK(FPA_RaceByIndex(0)->spell_flags[FPA_RSF_WEAVE]);
	CHECK(FPA_RaceByIndex(0)->spell_flags[FPA_RSF_BA_ACID]);
	CHECK(FPA_RaceByIndex(0)->freq_innate == 4 && FPA_RaceByIndex(0)->freq_spell == 4);
	CHECK(FPA_RaceByIndex(1)->freq_innate == 50 && FPA_RaceByIndex(1)->freq_spell == 20);
	CHECK(FPA_RaceByIndex(2)->freq_innate == 4 && !FPA_RaceByIndex(2)->freq_spell);
	CHECK(!FPA_RaceByIndex(3)->freq_innate && FPA_RaceByIndex(3)->freq_spell == 4);
	FPA_RacesShutdown();
	CHECK(!load_bases());
	CHECK(!FPA_RacesInit(group));
	{
		const fpa_race_t *r = FPA_RaceByIndex(0);
		const fpa_friend_t *f = r->friends;
		CHECK(f && f->race == r && f->role == FPA_GROUP_MEMBER);
		f = f->next;
		CHECK(f && !f->next && f->race == FPA_RaceByIndex(2) && f->role == FPA_GROUP_BODYGUARD);
		CHECK(f->percent_chance == 55 && f->dice == 2 && f->sides == 4);
		f = r->friends_base;
		CHECK(f && !f->next && f->role == FPA_GROUP_SERVANT && f->dice == 1 && f->sides == 3);
		CHECK(FPA_RaceByIndex(1)->friends->race == r);
	}
	FPA_RacesShutdown();
	CHECK(!load_bases());
	CHECK(!FPA_RacesInit(forms));
	{
		const fpa_race_t *r = FPA_RaceByIndex(0);
		const fpa_shape_t *s = r->shapes;
		CHECK(r->num_shapes == 5 && s && s->base && !strcmp(s->base->name, "person"));
		s = s->next;
		CHECK(s && s->race == FPA_RaceByIndex(1));
		s = s->next;
		CHECK(s && s->race == FPA_RaceByIndex(2));
		s = s->next;
		CHECK(s && s->race == FPA_RaceByIndex(3));
		CHECK(s->next && s->next->base == r->shapes->base && !s->next->next);
	}
	FPA_RacesShutdown();
	CHECK(!load_bases());
	CHECK(!FPA_VisualsInit(visuals));
	CHECK(!FPA_RacesInit(colors));
	memset(visuals, 0, sizeof(visuals));
	memset(colors, 0, sizeof(colors));
	CHECK(FPA_RaceByIndex(0)->d_attr == 9);
	CHECK(FPA_RaceFlickerColor(FPA_RaceByIndex(0), 2) == 4);
	CHECK(FPA_RaceFlickerColor(FPA_RaceByIndex(0), 3) == 12);
	CHECK(!FPA_RaceByIndex(1)->color_cycle && FPA_RaceByIndex(1)->d_attr == 1);
	CHECK(FPA_RaceByIndex(2)->d_attr == 1 && !FPA_RaceByIndex(3)->d_attr);
	FPA_RacesShutdown();
	CHECK(!load_bases());
	CHECK(!FPA_RacesInit(msgs));
	memset(msgs, 0, sizeof(msgs));
	{
		const fpa_race_t *r = FPA_RaceByIndex(0);
		CHECK(!strcmp(FPA_RaceSpellMessage(r, FPA_RSF_WOUND, FPA_ALTMSG_SEEN), " {name}: new  "));
		CHECK(!strcmp(FPA_RaceSpellMessage(r, FPA_RSF_WOUND, FPA_ALTMSG_UNSEEN), ""));
		CHECK(!strcmp(FPA_RaceSpellMessage(r, FPA_RSF_WOUND, FPA_ALTMSG_MISS), ""));
		CHECK(!strcmp(FPA_RaceSpellMessage(r, FPA_RSF_SHRIEK, FPA_ALTMSG_SEEN), ""));
		CHECK(!FPA_RaceSpellMessage(r, FPA_RSF_SHRIEK, FPA_ALTMSG_MISS));
	}
	FPA_RacesShutdown();
	CHECK(!load_bases());
	CHECK(!FPA_RacesInit(names));
	memset(names, 0, sizeof(names));
	CHECK(!strcmp(FPA_RaceByIndex(0)->plural, "mice:  grey"));
	CHECK(!FPA_RaceByIndex(1)->plural && !FPA_RaceByIndex(2)->plural);
	FPA_RacesShutdown();
	CHECK(!load_bases());
	CHECK(!FPA_RacesInit(prose));
	memset(prose, 0, sizeof(prose));
	CHECK(!strcmp(FPA_RaceByIndex(0)->description, "One: two  three."));
	CHECK(!FPA_RaceByIndex(1)->description);
	FPA_RacesShutdown();
	CHECK(!load_bases());
	CHECK(!FPA_RacesInit(order));
	CHECK(FPA_RaceByIndex(0)->flags[FPA_RF_ORC] && FPA_RaceByIndex(0)->flags[FPA_RF_SMART]);
	CHECK(!FPA_RaceByIndex(0)->flags[FPA_RF_EVIL] && FPA_RaceByIndex(0)->base->flags[FPA_RF_EVIL]);
	FPA_RacesShutdown();
	FPA_WorldShutdown();
	FPA_ConstantsShutdown();
	CHECK(!FPA_QuestByIndex(0) && !FPA_RaceByIndex(0));
	printf("%d alternate messages, %d named cycles, ", messages, cycles);
	printf("%d explicit plurals, ", plurals);
	printf("%d descriptions, %d shapes, %d mimic kinds, ", descriptions, shapes, mimics);
	printf("%d race friends, %d base friends, ", friends, bases);
	printf("%d drops, %d ordered blows, ", drops, blows);
	puts("19 methods, 33 actions, 84 pain messages, 56 bases, 624 race records with spell flags, 2 quest targets and 131584 depth decisions passed");
	return 0;
}
