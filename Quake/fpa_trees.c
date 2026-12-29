/*
fpa_trees.c: First-Person Angband: far trees as flat pictures (DESIGN.md "A wider world")

Each tree and bush has its picture taken from eight sides, once for every skin it wears, with how
its leaves face. Past where that is as good, the tree is that picture, turned to the
eye and lit by its place; from where it is no longer lit dot by dot up to there its model is lit as the
picture is (FPA_TreeAdd). The wide land's own trees stand where a rule of
the place says, a stretch of land at a time.

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.
*/

#include "quakedef.h"
#include "fpa.h"
#include "fpa_land.h"

#define TREE_SIDE	160			// dots a picture is wide and high (gl_shaders.h too)
#define TREE_KINDS	96			// models by their skins that have pictures at once
#define TREE_MODELS	4096		// drawn as models lit as their pictures are, a frame
#define TREE_MAX	16384		// of the farm's own and those placed, a frame

typedef struct { float at[3], yaw, layer, wide, high, size; } fartree_t;	// its middle on the ground, facing, picture; its box

static struct { qmodel_t *model; int skin; float used; qboolean taken; } tree_kinds[TREE_KINDS];
extern cvar_t		fpa_snowdepth;
cvar_t				fpa_treefull = {"fpa_treefull", "40", CVAR_NONE};	// a tree is its picture when no higher on a 1440 high screen than this
cvar_t				fpa_treeseen = {"fpa_treeseen", "190", CVAR_NONE};	// and is no longer lit dot by dot when no higher than this
cvar_t				fpa_treepics = {"fpa_treepics", "1", CVAR_NONE};	// testing: 0 draws the farm's far trees as their models
static GLuint		tree_colors, tree_faces, tree_fbo;
static fartree_t	tree_near[TREE_MAX];
static int			tree_num;
typedef struct { float at[3], yaw, wide, low, high, size, lies[2], shades, none; int kind; } treemodel_t;	// (none: as the card has it, less the kind)
static treemodel_t	tree_models[TREE_MODELS];
static int			tree_nummodels;
static GLuint		tree_lights;		// what light comes to each of them

// the wide land's: stretches of WOOD_WIDE units, kept by their number modulo WOOD_ACROSS
#define WOOD_WIDE	4480		// 160 m
#define WOOD_ACROSS	40
#define WOOD_ROW	18			// places a tree may stand, each way
static const char	*const wood_names[] = {"spruce_6a", "spruce_6b", "spruce_5a", "pine_6a", "pine_6b", "blackspruce_6a", "tamarack_6a",
	"birch_6a", "birch_6b", "oak_6a", "oak_6b", "redmaple_6a", "rowan_6a", "willow_6a", "cedar_6a", "birch_5a"};
#define WOOD_KINDS	((int) countof (wood_names))
typedef struct { int at[2], num; qboolean made; float low, high; } wood_t;
static wood_t		woods[WOOD_ACROSS * WOOD_ACROSS];
static GLuint		wood_buffer;
static fartree_t	wood_trees[WOOD_ACROSS * WOOD_ACROSS][WOOD_ROW * WOOD_ROW];		// as the buffer has them
static qmodel_t		*wood_models[WOOD_KINDS];
static qboolean		wood_fresh;		// a map was just opened: none of its stretches is made

static float TreeBox (const qmodel_t *m)
{
	return q_max (q_max (fabsf (m->mins[0]), fabsf (m->maxs[0])), q_max (fabsf (m->mins[1]), fabsf (m->maxs[1])));
}

static float TreeFull (void)		// how many times its size a tree is a model (gl_shaders.h FPA_TREE_GOES)
{
	return fpa_treefull.value > 0.f ? 960.f / q_max (fpa_treefull.value, 20.f) : 0.f;
}

// one that isn't lit dot by dot: its model, or its picture, or for a stretch of the way both. at: where its
// middle on the ground is by its model; lies: how the ground it lies along rises, by its own length and width
static void TreeAdd (int kind, const float *at, float yaw, float size, const float *lies, qboolean hard)
{
	const qmodel_t	*m = tree_kinds[kind].model;
	float			wide = TreeBox (m) * size, high = (m->maxs[2] - m->mins[2]) * size, till = q_min (q_max (wide, high) * TreeFull (), 8000.f);
	float			dist = hypotf (at[0] - r_refdef.vieworg[0], at[1] - r_refdef.vieworg[1]);

	if (dist < till && tree_nummodels < TREE_MODELS)
	{
		treemodel_t	*t = &tree_models[tree_nummodels];
		vec3_t		lo, hi;
		VectorSet (lo, at[0] - wide, at[1] - wide, at[2] + m->mins[2] * size);
		VectorSet (hi, at[0] + wide, at[1] + wide, lo[2] + high);
		if (R_CullBox (lo, hi))
			return;
		VectorCopy (at, t->at);
		t->yaw = yaw;
		t->wide = wide;
		t->low = m->mins[2] * size;
		t->high = high;
		t->size = size;
		t->lies[0] = lies ? lies[0] : 0.f;
		t->lies[1] = lies ? lies[1] : 0.f;
		t->shades = hard ? 0.f : CLAMP (0.f, (high - 30.f) / 200.f, 1.f);
		t->shades *= t->shades * (3.f - 2.f * t->shades);
		t->kind = kind;
		tree_nummodels++;
	}
	if (dist > 0.86f * till && tree_num < TREE_MAX)
	{
		fartree_t	*t = &tree_near[tree_num++];
		VectorCopy (at, t->at);
		t->at[2] += m->mins[2] * size;
		t->yaw = yaw;
		t->layer = kind + (hard ? 0.5f : 0.f);
		t->wide = TreeBox (m);
		t->high = m->maxs[2] - m->mins[2];
		t->size = size;
	}
}

static int TreeOrder (const void *a, const void *b)
{
	return ((const treemodel_t *) a)->kind - ((const treemodel_t *) b)->kind;
}

static void TreeModels (void)
{
	static float	put[TREE_MODELS][12];
	GLuint			buf;
	GLbyte			*ofs;
	int				i, n;

	if (!tree_nummodels)
		return;
	qsort (tree_models, tree_nummodels, sizeof (tree_models[0]), TreeOrder);
	for (i = 0; i < tree_nummodels; i++)
		memcpy (put[i], &tree_models[i], sizeof (put[i]));
	if (!tree_lights)
		tree_lights = GL_CreateBuffer (GL_SHADER_STORAGE_BUFFER, GL_DYNAMIC_DRAW, "fpa trees' light", TREE_MODELS * 16 * 4 * sizeof (float), NULL);
	GL_Upload (GL_SHADER_STORAGE_BUFFER, put, tree_nummodels * sizeof (put[0]), &buf, &ofs);
	GL_BindBufferRange (GL_SHADER_STORAGE_BUFFER, 3, buf, (GLintptr) ofs, tree_nummodels * sizeof (put[0]));
	GL_BindBufferRange (GL_SHADER_STORAGE_BUFFER, 4, tree_lights, 0, tree_nummodels * 16 * 4 * sizeof (float));
	GL_UseProgram (glprogs.fpa_treelight);
	FPA_FarShadeUse ();
	GL_DispatchComputeFunc (tree_nummodels, 1, 1);
	GL_MemoryBarrierFunc (GL_SHADER_STORAGE_BARRIER_BIT);
	GL_UseProgram (glprogs.fpa_treemodel);
	GL_SetState (GLS_CULL_BACK | GLS_ATTRIBS (1) | GLS_BLEND_OPAQUE);
	GL_Uniform1iFunc (19, fpa_far);		// (Hills)
	GL_Uniform1fFunc (31, TreeFull ());
	for (i = 0; i < tree_nummodels; i += n)
	{
		int			kind = tree_models[i].kind, skin = tree_kinds[kind].skin;
		qmodel_t	*m = tree_kinds[kind].model;
		aliashdr_t	*hdr = (aliashdr_t *) Mod_Extradata (m);
		for (n = 1; i + n < tree_nummodels && tree_models[i + n].kind == kind; n++)
			;
		GL_Bind (GL_TEXTURE0, hdr->gltextures[skin < hdr->numskins ? skin : 0][0]);
		GL_BindBuffer (GL_ARRAY_BUFFER, m->meshvbo);
		GL_BindBuffer (GL_ELEMENT_ARRAY_BUFFER, m->meshindexesvbo);
		GL_BindBufferRange (GL_SHADER_STORAGE_BUFFER, 2, m->meshvbo, hdr->vbovertofs, sizeof (meshxyz_t) * hdr->numverts_vbo * hdr->numposes);
		GL_VertexAttribPointerFunc (0, 2, GL_FLOAT, GL_FALSE, sizeof (meshst_t), (void *) (intptr_t) hdr->vbostofs);
		GL_Uniform4fFunc (0, hdr->scale[0], hdr->scale[1], hdr->scale[2], 0.f);
		GL_Uniform4fFunc (1, hdr->scale_origin[0], hdr->scale_origin[1], hdr->scale_origin[2], 0.f);
		GL_Uniform1iFunc (2, i);
		GL_DrawElementsInstancedFunc (GL_TRIANGLES, hdr->numindexes, GL_UNSIGNED_SHORT, (void *) hdr->eboofs, n);
	}
}

// the picture of a model in a skin, -1 while it has none; it is taken before the next frame
static int TreeKind (qmodel_t *m, int skin)
{
	int		i, old = 0;

	for (i = 0; i < TREE_KINDS; i++)
	{
		if (tree_kinds[i].model == m && tree_kinds[i].skin == skin)
		{
			tree_kinds[i].used = realtime;
			return tree_kinds[i].taken ? i : -1;
		}
		if (!tree_kinds[i].model || (tree_kinds[old].model && tree_kinds[i].used < tree_kinds[old].used))
			old = i;
	}
	if (!tree_kinds[old].model || tree_kinds[old].used < realtime - 2.0)
	{
		tree_kinds[old].model = m;
		tree_kinds[old].skin = skin;
		tree_kinds[old].used = realtime;
		tree_kinds[old].taken = false;
	}
	return -1;
}

static void TreePicture (int kind)
{
	qmodel_t		*m = tree_kinds[kind].model;
	aliashdr_t		*hdr = (aliashdr_t *) Mod_Extradata (m);
	int				k, skin = tree_kinds[kind].skin;
	float			none[4] = {0.f, 0.f, 0.f, 0.f}, depth = gl_clipcontrol_able ? 0.f : 1.f;
	gltexture_t		*tex = hdr->gltextures[skin < hdr->numskins ? skin : 0][0];

	GL_FramebufferTextureLayerFunc (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, tree_colors, 0, kind);
	GL_FramebufferTextureLayerFunc (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, tree_faces, 0, kind);
	GL_SetState (GLS_CULL_BACK | GLS_ATTRIBS (1) | GLS_BLEND_OPAQUE);
	GL_ClearBufferfvFunc (GL_COLOR, 0, none);
	GL_ClearBufferfvFunc (GL_COLOR, 1, none);
	GL_ClearBufferfvFunc (GL_DEPTH, 0, &depth);
	GL_UseProgram (glprogs.fpa_treepic);
	GL_Bind (GL_TEXTURE0, tex);
	GL_BindBuffer (GL_ARRAY_BUFFER, m->meshvbo);
	GL_BindBuffer (GL_ELEMENT_ARRAY_BUFFER, m->meshindexesvbo);
	GL_BindBufferRange (GL_SHADER_STORAGE_BUFFER, 2, m->meshvbo, hdr->vbovertofs, sizeof (meshxyz_t) * hdr->numverts_vbo * hdr->numposes);
	GL_VertexAttribPointerFunc (0, 2, GL_FLOAT, GL_FALSE, sizeof (meshst_t), (void *) (intptr_t) hdr->vbostofs);
	GL_Uniform4fFunc (0, hdr->scale[0], hdr->scale[1], hdr->scale[2], TreeBox (m));
	GL_Uniform4fFunc (1, hdr->scale_origin[0], hdr->scale_origin[1], hdr->scale_origin[2], gl_clipcontrol_able ? 1.f : 0.f);
	GL_Uniform4fFunc (3, m->mins[2], m->maxs[2], 0.f, 0.f);
	for (k = 0; k < 8; k++)
	{
		glViewport ((k & 3) * TREE_SIDE, (k >> 2) * TREE_SIDE, TREE_SIDE, TREE_SIDE);
		GL_Uniform4fFunc (2, cos (k * M_PI / 4.0), sin (k * M_PI / 4.0), 0.f, 0.f);
		glDrawElements (GL_TRIANGLES, hdr->numindexes, GL_UNSIGNED_SHORT, (void *) hdr->eboofs);
	}
	tree_kinds[kind].taken = true;
}

/*
=============
Things placed by hand

maps/<name>.things, from the map editor (game/tools/worldedit/main.cpp exportWorld): a line each, "kind x
y turn wide deep number": where its middle is, which way it is turned (degrees, 0 its own right to the
east), how wide and deep its place on the map is, and a number that stays its own, from which all
that is left to chance comes. Any number of them, anywhere. What a kind is made of is told here (ThingMake); one
we have no models of yet is passed over. What it is made of are pieces, models that stand on the ground
where they are: near by they are props as the woods' trees are (FPA_ThingsIn), farther off pictures.
=============
*/
typedef struct { float at[3], yaw, size, room, lies[2]; short model; qboolean gone; } thing_t;	// yaw in degrees; how near the woods' own trees may come
typedef struct { int at[2], first, num; float lo[3], hi[3]; } thingspot_t;		// those of one stretch of land, WOOD_WIDE each way

static thing_t		*things;
static int			thing_num, thing_room;
static thingspot_t	*thing_spots;
static int			thing_numspots;
static struct { char name[32]; qmodel_t *model; qboolean tree, hard; } thing_models[512];	// hard: no leaves. (No model: there is no such file)
static int			thing_nummodels;

static float ThingDice (unsigned *seed)
{
	*seed = *seed * 1664525u + 1013904223u;
	return (*seed >> 8 & 0xffff) / 65536.f;
}

static int ThingModel (const char *name)
{
	int		i;

	for (i = 0; i < thing_nummodels; i++)
		if (!strcmp (thing_models[i].name, name))
			return thing_models[i].model ? i : -1;
	if (i == (int) countof (thing_models))
		return -1;
	q_strlcpy (thing_models[i].name, name, sizeof (thing_models[i].name));
	thing_models[i].model = Mod_ForName (va ("progs/%s.mdl", name), false);
	thing_models[i].tree = false;
	thing_models[i].hard = !strncmp (name, "stone_", 6) || !strncmp (name, "boat_", 5) || !strncmp (name, "fence_", 6);
	thing_nummodels++;
	return thing_models[i].model ? i : -1;
}

static void ThingPiece (int model, float x, float y, float z, float yaw, float size, float room)
{
	thing_t	*q;

	if (thing_num == thing_room)
		things = (thing_t *) realloc (things, (thing_room = q_max (256, thing_room * 2)) * sizeof (*things));
	q = &things[thing_num++];
	q->at[0] = x;
	q->at[1] = y;
	q->at[2] = z;
	q->yaw = anglemod (yaw);
	q->size = CLAMP (1.f, floorf (size * ENTSCALE_DEFAULT + 0.5f), 255.f) / ENTSCALE_DEFAULT;		// (as an entity's is kept)
	q->room = room;
	q->model = model;
	q->gone = false;
	{	// how the land it lies along rises, by its own length and width
		float	lean[2] = {0.f, 0.f}, c = cosf (DEG2RAD (q->yaw)), s = sinf (DEG2RAD (q->yaw));
		FPA_ThingLean (thing_models[model].name, x, y, q->yaw, q->size, lean);
		q->lies[0] = tanf (DEG2RAD (-(lean[0] * c + lean[1] * s)));
		q->lies[1] = tanf (DEG2RAD (-(lean[1] * c - lean[0] * s)));
	}
}

// a tree whose crown is so wide: a young one for a small place, not a full-grown one shrunk
static void ThingTree (const char *kind, float x, float y, float yaw, float wide, unsigned *seed)
{
	int		age, m = -1, side = ThingDice (seed) < 0.5f;
	float	is = 1.f;

	for (age = 6; age > 1; age--)
	{
		if ((m = ThingModel (va ("%s_%d%c", kind, age, 'a' + side))) < 0)
			continue;
		is = 2.f * TreeBox (thing_models[m].model);
		if (wide > 0.7f * is)
			break;
	}
	if (m >= 0)
	{
		thing_models[m].tree = true;
		ThingPiece (m, x, y, FPA_FarZ (x, y) - 6.f * wide / is, yaw, wide / is, 0.35f * wide + 30.f);
	}
}

// a bush or a wild plant (progs/weed_*), in the same way; what grows wild round it may stay
static void ThingBush (const char *kind, int age, float x, float y, float yaw, float wide, unsigned *seed)
{
	int		m = -1, side = ThingDice (seed) < 0.5f;
	float	is = 1.f;

	for (; age > 0; age--)
	{
		if ((m = ThingModel (va ("%s_%d%c", kind, age, 'a' + side))) < 0 && (m = ThingModel (va ("%s_%d", kind, age))) < 0)
			continue;
		is = 2.f * TreeBox (thing_models[m].model);
		if (wide > 0.7f * is)
			break;
	}
	if (m >= 0)
		ThingPiece (m, x, y, FPA_FarZ (x, y) - wide / is, yaw, wide / is, 0.35f * wide);
}

// so many lengths of it as fill its place, the last with a post at its end. They follow the land (FPA_ThingLean)
static void ThingFence (const char *name, float x, float y, float turn, float wide)
{
	const float	is = 130.f;			// from post to post
	int			i, m, n = CLAMP (1, (int) (wide / is + 0.5f), 400);
	float		c = cosf (DEG2RAD (turn)), s = sinf (DEG2RAD (turn)), step = wide / n;

	for (i = 0; i < n; i++)
	{
		float	u = i * step - 0.5f * wide, at[2] = {x + u * c, y + u * s};
		if ((m = ThingModel (i == n - 1 ? "fence_end" : name)) >= 0)
			ThingPiece (m, at[0], at[1], FPA_FarZ (at[0], at[1]), turn, step / is, 40.f);
	}
}

static void ThingBoat (const char *name, float x, float y, float turn, float wide)		// afloat, or drawn up on the land
{
	int		m = ThingModel (name);
	float	size, deep, water = FPA_FarWater (x, y);

	if (m < 0)
		return;
	size = wide / (thing_models[m].model->maxs[0] - thing_models[m].model->mins[0]);
	// (no deeper than its floor, so that no water stands in it: 2 up in the small ones; the cutter has a deck, the raft none)
	deep = !strncmp (name, "boat_cutter", 11) ? 12.6f : !strcmp (name, "boat_raft") || !strcmp (name, "boat_barge") ? 3.5f : 1.5f;
	ThingPiece (m, x, y, water != FPA_NO_LAND ? water - deep * size : FPA_FarZ (x, y), turn, size, 70.f);
}

// the boats, one after the other: the first from the i-th thing on, its middle, half its length and
// width along x and y; the next to ask for, 0 after the last (gl_rlight.c FPA_FindGrass)
int FPA_BoatNext (int i, float *at, float *along, float *across)
{
	for (; i < thing_num; i++)
	{
		const thing_t	*q = &things[i];
		const float		*most = thing_models[q->model].model->maxs;
		float			c = cosf (DEG2RAD (q->yaw)) * q->size, s = sinf (DEG2RAD (q->yaw)) * q->size;
		if (strncmp (thing_models[q->model].name, "boat_", 5))
			continue;
		at[0] = q->at[0]; at[1] = q->at[1];
		along[0] = c * most[0]; along[1] = s * most[0];
		across[0] = -s * most[1]; across[1] = c * most[1];
		return i + 1;
	}
	return 0;
}

// what lies along the land instead of standing: how far it leans, degrees along x and y (fpa_link.c fpaprop_t)
void FPA_ThingLean (const char *name, float x, float y, float yaw, float size, float *lean)
{
	qboolean	fence = !strncmp (name, "fence", 5);
	float		c = cosf (DEG2RAD (yaw)), s = sinf (DEG2RAD (yaw)), a, b = 0.f, r;

	if (!fence && (strncmp (name, "boat_", 5) || FPA_FarWater (x, y) != FPA_NO_LAND))
		return;
	r = (fence ? 130.f : 40.f) * size;
	a = RAD2DEG (atanf ((FPA_FarZ (x + r * c, y + r * s) - (fence ? FPA_FarZ (x, y) : FPA_FarZ (x - r * c, y - r * s))) / (fence ? r : 2.f * r)));
	if (!fence)
	{
		r = 14.f * size;
		b = RAD2DEG (atanf ((FPA_FarZ (x - r * s, y + r * c) - FPA_FarZ (x + r * s, y - r * c)) / (2.f * r)));
	}
	lean[0] = b * s - a * c;
	lean[1] = -b * c - a * s;
}

static const char *ThingLeafy (float x, float y, float wide, unsigned *seed)		// which grows there
{
	float	s[8], dice = ThingDice (seed);
	int		i;

	if (FPA_FarKinds (x, y, s) && s[4] > 0.5f)
		return "willow";
	for (i = 0; i < 6; i++)		// (FPA_FarSoak knows it better, but takes half a millisecond)
		if (FPA_FarWater (x + 280.f * cosf (i * 1.0472f), y + 280.f * sinf (i * 1.0472f)) != FPA_NO_LAND)
			return "willow";
	return dice < 0.45f ? "oak" : dice < 0.7f ? "birch" : dice < 0.9f || wide > 210.f ? "redmaple" : "rowan";
}

static void ThingStone (const char *kind, float x, float y, float yaw, float wide, unsigned *seed)		// kind: NULL for what lies there
{
	float	s[8], z = FPA_FarZ (x, y), lo = z, is;
	int		i, m, big = wide > 90.f ? 6 : wide > 42.f ? 5 : wide > 20.f ? 4 : 3;

	if (!kind)
		kind = FPA_FarWater (x, y) != FPA_NO_LAND ? "river" : !FPA_FarKinds (x, y, s) ? "field" : s[7] > 0.5f ? "dry" : s[5] > 0.4f ? "broken" : "field";

	if ((m = ThingModel (va ("stone_%s_%d%c", kind, big, 'a' + (int) (ThingDice (seed) * 3.f)))) < 0)
		return;
	is = 2.f * TreeBox (thing_models[m].model);
	for (i = 0; i < 6; i++)		// it lies in a slope, not on it
		lo = q_min (lo, FPA_FarZ (x + 0.3f * wide * cosf (i * 1.0472f), y + 0.3f * wide * sinf (i * 1.0472f)));
	ThingPiece (m, x, y, lo, yaw + 360.f * ThingDice (seed), wide / is, 0.5f * wide + 25.f);
}

static void ThingMake (const char *kind, float x, float y, float turn, float wide, float deep, unsigned seed)
{
	float	c = cosf (DEG2RAD (turn)), s = sinf (DEG2RAD (turn)), mean = 0.5f * (wide + deep);
	char	weed[40];
	int		i;

	seed = (seed * 2654435761u ^ seed >> 7) + 77u;
	if (!strncmp (kind, "tree_", 5))		// one of a kind chosen in the editor (game/tools/worldedit/models.py)
		ThingTree (kind + 5, x, y, turn, mean, &seed);
	else if (!strncmp (kind, "bush_", 5))
		ThingBush (kind + 5, 5, x, y, turn, mean, &seed);
	else if (!strncmp (kind, "plant_", 6))
	{
		q_snprintf (weed, sizeof (weed), "weed_%s", kind + 6);
		ThingBush (weed, 2, x, y, turn, mean, &seed);
	}
	else if (!strncmp (kind, "stone_", 6))
		ThingStone (kind + 6, x, y, turn, mean, &seed);
	else if (!strncmp (kind, "fence_", 6))
		ThingFence (kind, x, y, turn, wide);
	else if (!strncmp (kind, "boat_", 5))
		ThingBoat (kind, x, y, turn, wide);
	else if (!strcmp (kind, "tree"))
		ThingTree (ThingLeafy (x, y, mean, &seed), x, y, turn, mean, &seed);
	else if (!strcmp (kind, "spruce"))
		ThingTree ("spruce", x, y, turn, mean, &seed);
	else if (!strcmp (kind, "copse"))
	{	// a larger one has more trees, not larger ones, as the editor draws it (icons.h copseTrees)
		int			n = CLAMP (1, (int) (wide * deep / (28.f * 28.f) * 14.f / 1280.f + 0.5f), 400);
		fpawood_t	wood;
		for (i = 0; i < n; i++)
		{
			float	a = i * 2.4f, r = sqrtf ((i + 0.5f) / n) * 0.4f, u = cosf (a) * wide * r + 90.f * (ThingDice (&seed) - 0.5f), v = sinf (a) * deep * r + 90.f * (ThingDice (&seed) - 0.5f);
			float	big = 28.f * (6.5f + 5.f * ThingDice (&seed)), at[2] = {x + u * c - v * s, y + u * s + v * c};
			if (FPA_FarWood (at[0], at[1], &wood))		// (not in the road through it, nor in water)
				ThingTree (ThingLeafy (at[0], at[1], big, &seed), at[0], at[1], 360.f * ThingDice (&seed), big, &seed);
		}
	}
	else if (!strcmp (kind, "rock"))
	{	// one large, two by it
		static const float	lies[3][3] = {{-0.125f, 0.f, 0.6f}, {0.275f, -0.175f, 0.34f}, {0.225f, 0.275f, 0.26f}};
		for (i = 0; i < 3; i++)
		{
			float	u = lies[i][0] * wide, v = lies[i][1] * deep;
			ThingStone (NULL, x + u * c - v * s, y + u * s + v * c, turn, lies[i][2] * wide, &seed);
		}
	}
}

static int ThingOrder (const void *a, const void *b)
{
	const thing_t	*p = (const thing_t *) a, *q = (const thing_t *) b;
	int		py = (int) floorf (p->at[1] / WOOD_WIDE), qy = (int) floorf (q->at[1] / WOOD_WIDE), px = (int) floorf (p->at[0] / WOOD_WIDE), qx = (int) floorf (q->at[0] / WOOD_WIDE);

	return py != qy ? (py > qy) - (py < qy) : (px > qx) - (px < qx);
}

static void ThingsLoad (const char *mapname)
{
	char			path[MAX_QPATH], line[160], kind[32], *buf;
	const char		*t;
	float			v[5];
	unsigned		seed;
	int				i, k, n, given = 0;
	thingspot_t		*spot = NULL;
	double			began = Sys_DoubleTime ();

	thing_num = thing_nummodels = thing_numspots = 0;
	COM_StripExtension (mapname, path, sizeof (path));
	q_strlcat (path, ".things", sizeof (path));
	buf = (char *) COM_LoadMallocFile (path, NULL);
	for (t = buf; t && *t; t += n)
	{
		n = (int) strcspn (t, "\n");
		q_strlcpy (line, t, q_min (n + 1, (int) sizeof (line)));
		n += t[n] == '\n';
		if (sscanf (line, "%31s %f %f %f %f %f %u", kind, &v[0], &v[1], &v[2], &v[3], &v[4], &seed) != 7)
			continue;
		ThingMake (kind, v[0], v[1], v[2], v[3], v[4], seed);
		given++;
	}
	free (buf);
	if (!thing_num)
		return;
	qsort (things, thing_num, sizeof (*things), ThingOrder);
	thing_spots = (thingspot_t *) realloc (thing_spots, thing_num * sizeof (*thing_spots));
	for (i = 0; i < thing_num; i++)
	{
		const thing_t	*q = &things[i];
		const qmodel_t	*m = thing_models[q->model].model;
		int		at[2] = {(int) floorf (q->at[0] / WOOD_WIDE), (int) floorf (q->at[1] / WOOD_WIDE)};
		float	wide = TreeBox (m) * q->size;
		if (!spot || spot->at[0] != at[0] || spot->at[1] != at[1])
		{
			spot = &thing_spots[thing_numspots++];
			spot->at[0] = at[0];
			spot->at[1] = at[1];
			spot->first = i;
			spot->num = 0;
			VectorSet (spot->lo, 1e6f, 1e6f, 1e6f);
			VectorSet (spot->hi, -1e6f, -1e6f, -1e6f);
		}
		spot->num++;
		for (k = 0; k < 3; k++)
		{
			spot->lo[k] = q_min (spot->lo[k], q->at[k] + (k < 2 ? -wide : m->mins[2] * q->size));
			spot->hi[k] = q_max (spot->hi[k], q->at[k] + (k < 2 ? wide : m->maxs[2] * q->size));
		}
	}
	Con_DPrintf ("FPA: %d things placed, %d pieces of %d models, %.0f ms\n", given, thing_num, thing_nummodels, (Sys_DoubleTime () - began) * 1000.0);
}

static const thingspot_t *ThingSpot (int x, int y)
{
	int		lo = 0, hi = thing_numspots - 1;

	while (lo <= hi)
	{
		int					mid = (lo + hi) / 2;
		const thingspot_t	*s = &thing_spots[mid];
		if (s->at[0] == x && s->at[1] == y)
			return s;
		if (s->at[1] < y || (s->at[1] == y && s->at[0] < x))
			lo = mid + 1;
		else
			hi = mid - 1;
	}
	return NULL;
}

static thing_t *ThingAt (float x, float y)		// the very one that stands there
{
	const thingspot_t	*s = ThingSpot ((int) floorf (x / WOOD_WIDE), (int) floorf (y / WOOD_WIDE));
	int					i;

	for (i = 0; s && i < s->num; i++)
		if (things[s->first + i].at[0] == x && things[s->first + i].at[1] == y)
			return &things[s->first + i];
	return NULL;
}

static qboolean ThingNear (float x, float y)	// too near for a tree of the woods
{
	int		i, k, cx = (int) floorf (x / WOOD_WIDE), cy = (int) floorf (y / WOOD_WIDE);

	for (k = 0; k < 9 && thing_num; k++)
	{
		const thingspot_t	*s = ThingSpot (cx + k % 3 - 1, cy + k / 3 - 1);
		for (i = 0; s && i < s->num; i++)
		{
			const thing_t	*q = &things[s->first + i];
			if ((q->at[0] - x) * (q->at[0] - x) + (q->at[1] - y) * (q->at[1] - y) < q->room * q->room)
				return true;
		}
	}
	return false;
}

// those that aren't lit dot by dot now
static void ThingsFar (int season)
{
	int		i, j, layers[countof (thing_models)];
	vec3_t	lo, hi;

	for (i = 0; i < thing_nummodels; i++)
		layers[i] = -2;			// not asked for yet
	FPA_LightBox (lo, hi);
	for (i = 0; i < thing_numspots; i++)
	{
		thingspot_t	*s = &thing_spots[i];
		if (hypotf ((s->at[0] + 0.5f) * WOOD_WIDE - r_refdef.vieworg[0], (s->at[1] + 0.5f) * WOOD_WIDE - r_refdef.vieworg[1]) > 86000.f || R_CullBox (s->lo, s->hi))
			continue;
		for (j = 0; j < s->num && tree_num < TREE_MAX; j++)
		{
			const thing_t	*q = &things[s->first + j];
			const qmodel_t	*m = thing_models[q->model].model;
			if (q->gone || (q->at[0] > lo[0] && q->at[1] > lo[1] && q->at[0] < hi[0] && q->at[1] < hi[1]))
				continue;
			if (m->maxs[2] * q->size * 960.f < 2.f * hypotf (q->at[0] - r_refdef.vieworg[0], q->at[1] - r_refdef.vieworg[1]))
				continue;		// lower than two dots of a 1440 high screen
			if (layers[q->model] == -2)
				layers[q->model] = TreeKind (thing_models[q->model].model, strncmp (thing_models[q->model].name, "stone_", 6) ? season : fpa_snowdepth.value >= 3.f ? 2 : r_framedata.fpaskyhorizon[3] > 0.f);
			if (layers[q->model] < 0)
				continue;
			TreeAdd (layers[q->model], q->at, DEG2RAD (q->yaw), q->size, q->lies, thing_models[q->model].hard);
		}
	}
}

static int WoodAt (int i)
{
	return ((i % WOOD_ACROSS) + WOOD_ACROSS) % WOOD_ACROSS;
}

static float WoodDice (unsigned *seed)
{
	*seed = *seed * 1664525u + 1013904223u;
	return (*seed >> 8 & 0xffff) / 65536.f;
}

// places whose tree has been cut and is the map's own since (fpa_fell.c)
static int	wood_taken[256][2], wood_numtaken;

static qboolean WoodTaken (int x, int y)
{
	int		i;

	for (i = 0; i < wood_numtaken; i++)
		if (wood_taken[i][0] == x && wood_taken[i][1] == y)
			return true;
	return false;
}

void FPA_WoodTake (float x, float y)
{
	const float	step = (float) WOOD_WIDE / WOOD_ROW;
	int			at[2] = {(int) floorf (x / step), (int) floorf (y / step)}, c[2] = {(int) floorf (x / WOOD_WIDE), (int) floorf (y / WOOD_WIDE)};
	thing_t		*q = ThingAt (x, y);

	if (q)
	{
		q->gone = true;
		return;
	}
	if (wood_numtaken < (int) countof (wood_taken))
	{
		wood_taken[wood_numtaken][0] = at[0];
		wood_taken[wood_numtaken++][1] = at[1];
	}
	woods[WoodAt (c[1]) * WOOD_ACROSS + WoodAt (c[0])].made = false;
}

qboolean FPA_WoodGone (float x, float y)
{
	const float		step = (float) WOOD_WIDE / WOOD_ROW;
	const thing_t	*q = ThingAt (x, y);

	return q ? q->gone : WoodTaken ((int) floorf (x / step), (int) floorf (y / step));
}

// the tree of place x, y, if one stands there
static qboolean WoodPlace (int x, int y, fartree_t *t)
{
	const float	step = (float) WOOD_WIDE / WOOD_ROW;
	unsigned	seed = (unsigned) x * 374761393u + (unsigned) y * 668265263u;
	float		at[2], z, size, kind, thick, spruce;
	fpawood_t	wood;
	int			k;

	seed = (seed ^ seed >> 13) * 1274126177u;
	at[0] = (x + WoodDice (&seed)) * step;
	at[1] = (y + WoodDice (&seed)) * step;
	thick = WoodDice (&seed);
	if (!FPA_FarWood (at[0], at[1], &wood) || thick >= wood.thick || WoodTaken (x, y) || ThingNear (at[0], at[1]))
		return false;
	z = FPA_FarZ (at[0], at[1]);
	kind = WoodDice (&seed);
	spruce = wood.spruce;
	// Norway spruce, white pine, black spruce and tamarack with birch and rowan in the north and on the heights;
	// oak, maple, birch, lower down; willow and cedar in the wet
	if (wood.wet > 0.5f)
		k = kind < 0.45f ? 13 : kind < 0.6f ? 14 : kind < 0.8f ? 6 : 5;
	else if (WoodDice (&seed) < spruce)
		k = kind < 0.3f ? 0 : kind < 0.55f ? 1 : kind < 0.68f ? 2 : kind < 0.78f ? 3 : kind < 0.88f ? 4 : kind < 0.95f ? 5 : 6;
	else
		k = kind < 0.24f ? 9 : kind < 0.46f ? 10 : kind < 0.62f ? 7 : kind < 0.74f ? 8 : kind < 0.88f ? 11 : kind < 0.93f ? 12 : 15;
	size = (0.72f + 0.5f * WoodDice (&seed)) * wood.size;
	if (!wood_models[k])
		return false;
	t->at[0] = at[0];
	t->at[1] = at[1];
	t->at[2] = z + wood_models[k]->mins[2] * size;		// (its picture's foot, less what it stands in the ground)
	t->yaw = WoodDice (&seed) * 2.f * M_PI;
	t->layer = (float) k;		// its kind; the picture of the season is found as it is drawn
	t->size = size;
	t->wide = TreeBox (wood_models[k]);
	t->high = wood_models[k]->maxs[2] - wood_models[k]->mins[2];
	return true;
}

static void WoodMake (wood_t *w, int cx, int cy)
{
	fartree_t			*made = wood_trees[w - woods];
	int					x, y, n = 0;

	w->at[0] = cx;
	w->at[1] = cy;
	w->made = true;
	w->low = 1e6f;
	w->high = -1e6f;
	for (y = 0; y < WOOD_ROW; y++)
		for (x = 0; x < WOOD_ROW; x++)
		{
			fartree_t	*t = &made[n];

			if (!WoodPlace (cx * WOOD_ROW + x, cy * WOOD_ROW + y, t))
				continue;
			w->low = q_min (w->low, t->at[2]);
			w->high = q_max (w->high, t->at[2] + t->high * t->size);
			n++;
		}
	w->num = n;
	for (y = n - 1; y > 0; y--)		// in no order, so that far off the first of them will do (FPA_DrawTrees)
	{
		fartree_t	t = made[y];
		x = ((unsigned) y * 2654435761u >> 7) % (y + 1);
		made[y] = made[x];
		made[x] = t;
	}
	if (n)
	{
		GL_BindBuffer (GL_SHADER_STORAGE_BUFFER, wood_buffer);
		GL_BufferSubDataFunc (GL_SHADER_STORAGE_BUFFER, (GLintptr) (w - woods) * sizeof (wood_trees[0]), n * sizeof (made[0]), made);
	}
}

const char *FPA_WoodName (int i)
{
	return i < WOOD_KINDS ? wood_names[i] : NULL;
}

const char *FPA_ThingName (int i)
{
	return i < thing_nummodels ? thing_models[i].name : NULL;
}

void FPA_ThingsIn (const vec3_t mins, const vec3_t maxs, void (*thing) (const char *name, float x, float y, float z, float yaw, float size, qboolean tree))
{
	int		i;

	for (i = 0; i < thing_num; i++)
	{
		const thing_t	*q = &things[i];
		if (!q->gone && q->at[0] > mins[0] && q->at[1] > mins[1] && q->at[0] < maxs[0] && q->at[1] < maxs[1])
			thing (thing_models[q->model].name, q->at[0], q->at[1], q->at[2], q->yaw, q->size, thing_models[q->model].tree);
	}
}

/*
=============
FPA_WoodStart
=============
*/
void FPA_WoodStart (const char *mapname)
{
	int		i;
	char	path[64];

	wood_fresh = true;
	memset (woods, 0, sizeof (woods));
	wood_numtaken = 0;
	for (i = 0; i < WOOD_KINDS; i++)
	{
		q_snprintf (path, sizeof (path), "progs/%s.mdl", wood_names[i]);
		wood_models[i] = Mod_ForName (path, false);
	}
	ThingsLoad (mapname);
}

void FPA_WoodIn (const vec3_t mins, const vec3_t maxs, void (*thing) (const char *name, float x, float y, float z, float yaw, float size, qboolean tree))
{
	const float	step = (float) WOOD_WIDE / WOOD_ROW;
	int			x, y;
	fartree_t	t;

	for (y = (int) floorf (mins[1] / step); y <= (int) floorf (maxs[1] / step); y++)
		for (x = (int) floorf (mins[0] / step); x <= (int) floorf (maxs[0] / step); x++)
			if (WoodPlace (x, y, &t) && t.at[0] > mins[0] && t.at[1] > mins[1] && t.at[0] < maxs[0] && t.at[1] < maxs[1])
				thing (wood_names[(int) t.layer], t.at[0], t.at[1], t.at[2] - (6.f + wood_models[(int) t.layer]->mins[2]) * t.size, RAD2DEG (t.yaw), t.size, true);
}

/*
=============
FPA_TreesFrame

The pictures asked for last frame are taken, and the stretches of the wide land that have come
near get their trees, a few of each a frame
=============
*/
void FPA_TreesFrame (void)
{
	int		i, x, y, c[2], left = 8;
	GLint	was, view[4];

	tree_num = tree_nummodels = 0;
	if (!glprogs.fpa_treepic || !glprogs.fpa_trees)
		return;
	if (!tree_colors)
	{
		static const GLenum	both[2] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1};
		GLuint	depth;
		for (i = 0; i < 2; i++)
		{
			GLuint	*tex = i ? &tree_faces : &tree_colors;
			glGenTextures (1, tex);
			GL_BindNative (GL_TEXTURE0, GL_TEXTURE_2D_ARRAY, *tex);
			GL_ObjectLabelFunc (GL_TEXTURE, *tex, -1, i ? "fpa trees' leaves" : "fpa trees' pictures");
			GL_TexStorage3DFunc (GL_TEXTURE_2D_ARRAY, 5, GL_RGBA8, TREE_SIDE * 4, TREE_SIDE * 2, TREE_KINDS);
			glTexParameteri (GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
			glTexParameteri (GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
		}
		glGenTextures (1, &depth);
		GL_BindNative (GL_TEXTURE0, GL_TEXTURE_2D, depth);
		glTexImage2D (GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT32F, TREE_SIDE * 4, TREE_SIDE * 2, 0, GL_DEPTH_COMPONENT, GL_FLOAT, NULL);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
		glGetIntegerv (GL_FRAMEBUFFER_BINDING, &was);
		GL_GenFramebuffersFunc (1, &tree_fbo);
		GL_BindFramebufferFunc (GL_FRAMEBUFFER, tree_fbo);
		GL_FramebufferTexture2DFunc (GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, depth, 0);
		GL_DrawBuffersFunc (2, both);
		GL_BindFramebufferFunc (GL_FRAMEBUFFER, was);
	}
	for (i = 0, x = 0; i < TREE_KINDS; i++)
		x += tree_kinds[i].model && !tree_kinds[i].taken;
	if (x)
	{
		glGetIntegerv (GL_FRAMEBUFFER_BINDING, &was);
		glGetIntegerv (GL_VIEWPORT, view);
		GL_BindFramebufferFunc (GL_FRAMEBUFFER, tree_fbo);
		GL_BeginGroup ("fpa trees' pictures");
		for (i = 0; i < TREE_KINDS && left; i++)
			if (tree_kinds[i].model && !tree_kinds[i].taken)
			{
				TreePicture (i);
				left--;
			}
		GL_BindFramebufferFunc (GL_FRAMEBUFFER, was);
		glViewport (view[0], view[1], view[2], view[3]);
		GL_BindNative (GL_TEXTURE0, GL_TEXTURE_2D_ARRAY, tree_colors);
		GL_GenerateMipmapFunc (GL_TEXTURE_2D_ARRAY);
		GL_BindNative (GL_TEXTURE0, GL_TEXTURE_2D_ARRAY, tree_faces);
		GL_GenerateMipmapFunc (GL_TEXTURE_2D_ARRAY);
		GL_EndGroup ();
	}

	if (!fpa_far)
		return;
	if (!wood_buffer)
	{
		GL_GenBuffersFunc (1, &wood_buffer);
		GL_BindBuffer (GL_SHADER_STORAGE_BUFFER, wood_buffer);
		GL_BufferDataFunc (GL_SHADER_STORAGE_BUFFER, countof (woods) * WOOD_ROW * WOOD_ROW * sizeof (fartree_t), NULL, GL_DYNAMIC_DRAW);
	}
	left = 6;
	if (wood_fresh)
	{
		wood_fresh = false;
		left = 1 << 20;		// all of them at first
	}
	for (i = 0; i < 2; i++)
		c[i] = (int) floorf (r_refdef.vieworg[i] / WOOD_WIDE) - WOOD_ACROSS / 2 + 1;
	for (y = c[1]; y < c[1] + WOOD_ACROSS - 1 && left; y++)
		for (x = c[0]; x < c[0] + WOOD_ACROSS - 1 && left; x++)
		{
			wood_t	*w = &woods[WoodAt (y) * WOOD_ACROSS + WoodAt (x)];
			if (w->made && w->at[0] == x && w->at[1] == y)
				continue;
			WoodMake (w, x, y);
			left--;
		}
}

/*
=============
FPA_TreeFar

Whether a plant isn't lit dot by dot now (r_alias.c FPA_DrawStill)
=============
*/
qboolean FPA_TreeFar (const entity_t *e, float dist)
{
	const qmodel_t	*m = e->model;
	int				kind;
	float			size = ENTSCALE_DECODE (e->scale);

	if (!fpa_treepics.value || !tree_colors || tree_num >= TREE_MAX || m->maxs[2] * size < 24.f || !(m->flags & MF_HOLEY) || !strncmp (m->name, "progs/stone_", 12) || strchr (m->name, '*')	// (one that has been cut)
		|| dist < q_max (420.f, m->maxs[2] * size * 960.f / q_max (fpa_treeseen.value, 1.f)))
		return false;
	kind = TreeKind (e->model, e->skinnum);
	if (kind < 0)
		return false;
	TreeAdd (kind, e->origin, DEG2RAD (e->angles[1]), size, NULL, false);
	return true;
}

/*
=============
FPA_DrawTrees

Before the wide land, which they hide. The nearest stretches first; from 260 m off a tree is one
flat piece, and from 1 km on fewer of them stand for all
=============
*/
static int WoodNearer (const void *a, const void *b)
{
	const short	*p = (const short *) a, *q = (const short *) b;
	return p[0] * p[0] + p[1] * p[1] - q[0] * q[0] - q[1] * q[1];
}

// the woods' own that stand near enough to be models, but for those in the light's grid
static void WoodsNear (float (*layers)[4])
{
	int		i, x, y, c[2];
	vec3_t	lo, hi;

	FPA_LightBox (lo, hi);
	for (i = 0; i < 2; i++)
		c[i] = (int) floorf (r_refdef.vieworg[i] / WOOD_WIDE);
	for (y = c[1] - 2; y <= c[1] + 2; y++)
		for (x = c[0] - 2; x <= c[0] + 2; x++)
		{
			int		n = WoodAt (y) * WOOD_ACROSS + WoodAt (x);
			wood_t	*w = &woods[n];
			vec3_t	from, to;
			VectorSet (from, x * (float) WOOD_WIDE - 200.f, y * (float) WOOD_WIDE - 200.f, w->low - 20.f);
			VectorSet (to, from[0] + WOOD_WIDE + 400.f, from[1] + WOOD_WIDE + 400.f, w->high);
			if (!w->made || !w->num || w->at[0] != x || w->at[1] != y || R_CullBox (from, to))
				continue;
			for (i = 0; i < w->num; i++)
			{
				const fartree_t	*t = &wood_trees[n][i];
				int				kind = (int) layers[(int) t->layer][0], was = tree_num;
				float			at[3] = {t->at[0], t->at[1], t->at[2] - (6.f + wood_models[(int) t->layer]->mins[2]) * t->size};
				if (kind < 0 || (at[0] > lo[0] && at[1] > lo[1] && at[0] < hi[0] && at[1] < hi[1]))
					continue;
				TreeAdd (kind, at, t->yaw, t->size, NULL, false);
				tree_num = was;		// (its picture is drawn with all the others)
			}
		}
}

void FPA_DrawTrees (void)
{
	int			i, x, y, c[2], skin = fpa_snowdepth.value >= 3.f ? 2 : FPA_PlantSeason ();
	float		layers[WOOD_KINDS][4];
	GLuint		buf;
	GLbyte		*ofs;
	static short	order[(WOOD_ACROSS - 1) * (WOOD_ACROSS - 1)][2];
	static qboolean	sorted;
	static GLint	first[2][countof (order)];
	static GLsizei	count[2][countof (order)];
	int			plain, nums[2] = {0, 0};
	vec3_t		lo, hi;

	if (!tree_colors || (!tree_num && !tree_nummodels && !fpa_far))
		return;
	memset (layers, 0, sizeof (layers));
	if (fpa_far)
	{
		ThingsFar (skin);
		for (i = 0; i < WOOD_KINDS; i++)
			layers[i][0] = wood_models[i] ? (float) TreeKind (wood_models[i], skin) : -1.f;
		WoodsNear (layers);
	}
	GL_BeginGroup ("fpa trees farther off");
	TreeModels ();
	GL_EndGroup ();
	GL_BeginGroup ("fpa far trees");
	GL_UseProgram (glprogs.fpa_trees);
	GL_SetState (GLS_CULL_NONE | GLS_ATTRIBS (0) | GLS_BLEND_OPAQUE);
	GL_BindNative (GL_TEXTURE0, GL_TEXTURE_2D_ARRAY, tree_colors);
	GL_BindNative (GL_TEXTURE1, GL_TEXTURE_2D_ARRAY, tree_faces);
	FPA_FarShadeUse ();
	GL_Uniform1fFunc (31, TreeFull ());
	if (tree_num)
	{
		GL_Uniform1iFunc (0, 0);
		GL_Upload (GL_SHADER_STORAGE_BUFFER, tree_near, tree_num * sizeof (tree_near[0]), &buf, &ofs);
		GL_BindBufferRange (GL_SHADER_STORAGE_BUFFER, 2, buf, (GLintptr) ofs, tree_num * sizeof (tree_near[0]));
		glDrawArrays (GL_TRIANGLES, 0, tree_num * 24);
	}
	if (fpa_far)
	{
		GL_Uniform1iFunc (0, 1);
		GL_Uniform4fvFunc (1, WOOD_KINDS, layers[0]);
		FPA_LightBox (lo, hi);
		GL_Uniform4fFunc (30, lo[0], lo[1], hi[0], hi[1]);
		for (i = 0; i < 2; i++)
			c[i] = (int) floorf (r_refdef.vieworg[i] / WOOD_WIDE);
		if (!sorted)
		{
			for (i = 0; i < (int) countof (order); i++)
			{
				order[i][0] = i % (WOOD_ACROSS - 1) - WOOD_ACROSS / 2 + 1;
				order[i][1] = i / (WOOD_ACROSS - 1) - WOOD_ACROSS / 2 + 1;
			}
			qsort (order, countof (order), sizeof (order[0]), WoodNearer);
			sorted = true;
		}
		for (i = 0; i < (int) countof (order); i++)
		{
			int		n, far_ = q_max (abs (order[i][0]), abs (order[i][1])) * WOOD_WIDE, num;
			wood_t	*w;
			x = c[0] + order[i][0];
			y = c[1] + order[i][1];
			n = WoodAt (y) * WOOD_ACROSS + WoodAt (x);
			w = &woods[n];
			VectorSet (lo, x * (float) WOOD_WIDE - 200.f, y * (float) WOOD_WIDE - 200.f, w->low - 20.f);
			VectorSet (hi, lo[0] + WOOD_WIDE + 400.f, lo[1] + WOOD_WIDE + 400.f, w->high);
			if (!w->made || !w->num || w->at[0] != x || w->at[1] != y || R_CullBox (lo, hi) || !FPA_Seen (FPA_SEEN_WOODS, n, lo, hi))
				continue;
			plain = far_ > 2 * WOOD_WIDE;
			num = far_ > 14 * WOOD_WIDE ? (w->num + 1) / 2 : far_ > 8 * WOOD_WIDE ? (w->num * 3 + 3) / 4 : w->num;
			first[plain][nums[plain]] = n * WOOD_ROW * WOOD_ROW * (plain ? 6 : 24);
			count[plain][nums[plain]++] = num * (plain ? 6 : 24);
		}
		// all in two calls: one for each stretch took the card longer to be told than to draw
		GL_BindBufferRange (GL_SHADER_STORAGE_BUFFER, 2, wood_buffer, 0, (GLsizeiptr) WOOD_ACROSS * WOOD_ACROSS * WOOD_ROW * WOOD_ROW * sizeof (fartree_t));
		for (i = 0; i < 2; i++)
		{
			if (!nums[i])
				continue;
			GL_Uniform1iFunc (0, 1 + i);
			GL_MultiDrawArraysFunc (GL_TRIANGLES, first[i], count[i], nums[i]);
		}
	}
	GL_EndGroup ();
}
