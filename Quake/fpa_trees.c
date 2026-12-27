/*
fpa_trees.c: First-Person Angband: far trees as flat pictures (DESIGN.md "A wider world")

Each tree and bush has its picture taken from eight sides, once for every skin it wears, with how
its leaves face. Past where a picture has as many dots as the screen shows of it, the tree is that
picture, turned to the eye and lit by its place. The wide land's own trees stand where a rule of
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
#define TREE_SEEN	190.f		// drawn as a picture when no higher on a 1440 high screen than this
#define TREE_MAX	4096		// of the farm's own, a frame

typedef struct { float at[3], yaw, layer, wide, high, size; } fartree_t;	// its middle on the ground, facing, picture; its box

static struct { qmodel_t *model; int skin; float used; qboolean taken; } tree_kinds[TREE_KINDS];
extern cvar_t		fpa_snowdepth;
cvar_t				fpa_treepics = {"fpa_treepics", "1", CVAR_NONE};	// testing: 0 draws the farm's far trees as their models
static GLuint		tree_colors, tree_faces, tree_fbo;
static fartree_t	tree_near[TREE_MAX];
static int			tree_num;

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
static qmodel_t		*wood_models[WOOD_KINDS];
static char			wood_map[MAX_QPATH];

static float TreeBox (const qmodel_t *m)
{
	return q_max (q_max (fabsf (m->mins[0]), fabsf (m->maxs[0])), q_max (fabsf (m->mins[1]), fabsf (m->maxs[1])));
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

	if (wood_numtaken < (int) countof (wood_taken))
	{
		wood_taken[wood_numtaken][0] = at[0];
		wood_taken[wood_numtaken++][1] = at[1];
	}
	woods[WoodAt (c[1]) * WOOD_ACROSS + WoodAt (c[0])].made = false;
}

qboolean FPA_WoodGone (float x, float y)
{
	const float	step = (float) WOOD_WIDE / WOOD_ROW;

	return WoodTaken ((int) floorf (x / step), (int) floorf (y / step));
}

// the trees of one stretch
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
	if (!FPA_FarWood (at[0], at[1], &wood) || thick >= wood.thick || WoodTaken (x, y))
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
	t->at[2] = z;
	t->yaw = WoodDice (&seed) * 2.f * M_PI;
	t->layer = (float) k;		// its kind; the picture of the season is found as it is drawn
	t->size = size;
	t->wide = TreeBox (wood_models[k]);
	t->high = wood_models[k]->maxs[2];
	return true;
}

static void WoodMake (wood_t *w, int cx, int cy)
{
	static fartree_t	made[WOOD_ROW * WOOD_ROW];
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
		GL_BufferSubDataFunc (GL_SHADER_STORAGE_BUFFER, (GLintptr) (w - woods) * sizeof (made), n * sizeof (made[0]), made);
	}
}

const char *FPA_WoodName (int i)
{
	return i < WOOD_KINDS ? wood_names[i] : NULL;
}

void FPA_WoodIn (const vec3_t mins, const vec3_t maxs, void (*tree) (const char *name, float x, float y, float z, float yaw, float size))
{
	const float	step = (float) WOOD_WIDE / WOOD_ROW;
	int			x, y;
	fartree_t	t;

	for (y = (int) floorf (mins[1] / step); y <= (int) floorf (maxs[1] / step); y++)
		for (x = (int) floorf (mins[0] / step); x <= (int) floorf (maxs[0] / step); x++)
			if (WoodPlace (x, y, &t) && t.at[0] > mins[0] && t.at[1] > mins[1] && t.at[0] < maxs[0] && t.at[1] < maxs[1])
				tree (wood_names[(int) t.layer], t.at[0], t.at[1], t.at[2] - 6.f * t.size, RAD2DEG (t.yaw), t.size);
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

	tree_num = 0;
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
	if (strcmp (wood_map, cl.worldmodel->name))
	{
		char	path[64];
		q_strlcpy (wood_map, cl.worldmodel->name, sizeof (wood_map));
		memset (woods, 0, sizeof (woods));
		wood_numtaken = 0;
		for (i = 0; i < WOOD_KINDS; i++)
		{
			q_snprintf (path, sizeof (path), "progs/%s.mdl", wood_names[i]);
			wood_models[i] = Mod_ForName (path, false);
		}
		if (!wood_buffer)
		{
			GL_GenBuffersFunc (1, &wood_buffer);
			GL_BindBuffer (GL_SHADER_STORAGE_BUFFER, wood_buffer);
			GL_BufferDataFunc (GL_SHADER_STORAGE_BUFFER, countof (woods) * WOOD_ROW * WOOD_ROW * sizeof (fartree_t), NULL, GL_DYNAMIC_DRAW);
		}
		left = 1 << 20;		// all of them at first
	}
	else
		left = 6;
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

Whether a plant of the farm's is drawn as its picture now (r_alias.c FPA_DrawStill)
=============
*/
qboolean FPA_TreeFar (const entity_t *e, float dist)
{
	const qmodel_t	*m = e->model;
	fartree_t		*t;
	int				kind;
	float			size = ENTSCALE_DECODE (e->scale);

	if (!fpa_treepics.value || !tree_colors || tree_num >= TREE_MAX || m->maxs[2] * size < 24.f || !(m->flags & MF_HOLEY) || !strncmp (m->name, "progs/stone_", 12) || strchr (m->name, '*')	// (one that has been cut)
		|| dist < q_max (420.f, m->maxs[2] * size * 960.f / TREE_SEEN))
		return false;
	kind = TreeKind (e->model, e->skinnum);
	if (kind < 0)
		return false;
	t = &tree_near[tree_num++];
	t->at[0] = e->origin[0];
	t->at[1] = e->origin[1];
	t->at[2] = e->origin[2] + m->mins[2] * size;
	t->yaw = DEG2RAD (e->angles[1]);
	t->layer = (float) kind;
	t->wide = TreeBox (m);
	t->high = m->maxs[2] - m->mins[2];
	t->size = size;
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

	if (!tree_colors || (!tree_num && !fpa_far))
		return;
	GL_BeginGroup ("fpa far trees");
	GL_UseProgram (glprogs.fpa_trees);
	GL_SetState (GLS_CULL_NONE | GLS_ATTRIBS (0) | GLS_BLEND_OPAQUE);
	GL_BindNative (GL_TEXTURE0, GL_TEXTURE_2D_ARRAY, tree_colors);
	GL_BindNative (GL_TEXTURE1, GL_TEXTURE_2D_ARRAY, tree_faces);
	FPA_FarShadeUse ();
	memset (layers, 0, sizeof (layers));
	if (tree_num)
	{
		GL_Uniform1iFunc (0, 0);
		GL_Upload (GL_SHADER_STORAGE_BUFFER, tree_near, tree_num * sizeof (tree_near[0]), &buf, &ofs);
		GL_BindBufferRange (GL_SHADER_STORAGE_BUFFER, 2, buf, (GLintptr) ofs, tree_num * sizeof (tree_near[0]));
		glDrawArrays (GL_TRIANGLES, 0, tree_num * 24);
	}
	if (fpa_far)
	{
		for (i = 0; i < WOOD_KINDS; i++)
			layers[i][0] = wood_models[i] ? (float) TreeKind (wood_models[i], skin) : -1.f;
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
