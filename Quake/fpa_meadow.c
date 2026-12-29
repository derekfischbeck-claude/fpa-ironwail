/*
fpa_meadow.c: First-Person Angband: standing grass past the light's window (DESIGN.md "Grass to where the eye loses it")

The light's window is some 80 m wide and lags behind the player, and the grass ended with it. The rest of the
meadow is worked out here by the same rules (fpa_ground.c), in squares four times as wide, on a thread of its
own, and drawn with the very same blades at the same places (gl_shaders.h fpa_grass_vertex_shader,
FPA_GRASS_FAR): each blade is the window's or this meadow's, never both, so none comes or goes as that moves.

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.
*/

#include "quakedef.h"
#include "fpa.h"
#include "fpa_land.h"
#include "fpa_ground.h"
#include "fpa_meadow.h"

#define SIDE		512			// squares each way
#define CELL		32			// units a square
#define PATCH		64			// as gl_rlight.c FPA_GRASS_PATCH
#define BLOCK		256			// patches are left out by so many units together
#define BLOCKS		(SIDE * CELL / BLOCK)
#define AFTER		700.f		// so far from its middle, and the next is begun
#define STEPS		64			// from one quarter-day's look to the next's
#define RINGS		24			// patches with about as many blades are drawn together

typedef struct { float low, high; unsigned short has; } block_t;	// its ground; which of its patches have any grass

typedef struct
{
	float		org[2];
	int			q;				// the quarter-day it goes toward
	block_t		blocks[BLOCKS * BLOCKS];
	byte		look[2][SIDE * SIDE * 4];	// at that one's beginning and end (FPA_GroundLook)
} meadow_t;

static meadow_t		meadow_now, meadow_next;
static qboolean		meadow_there, meadow_fresh;	// it is on the card; its mix isn't
static int			meadow_step;
static GLuint		meadow_texture;
static SDL_Thread	*meadow_thread;
static SDL_atomic_t	meadow_done, meadow_drop;
// the thread's own while it runs
static fpaground_t	meadow_ground;
static byte			*meadow_grass, *meadow_how, *meadow_over;
static fpaground_t	meadow_state;	// a band's, but for its tables
static float		*meadow_none;
static fpatold_t	meadow_told;
static int			meadow_for;		// which weather it was grown by
static qboolean		meadow_whole;	// from the start, or one quarter-day on

// the ground of w by h squares from org on, as it stands at the end of quarter-day q; look: at that one's beginning and end
static void MeadowGrow (fpaground_t *g, const float *org, int w, int h, int q, byte *made, byte *look[2])
{
	int			i, k, x, y, n = w * h;
	vec3_t		mins = {org[0], org[1], 0.f}, maxs = {org[0] + w * CELL, org[1] + h * CELL, 0.f};
	fpaplace_t	at;
	byte		*grass = made, *how = made + n, *over = (byte *) malloc (n);		// made: how much grass may grow, how dry and how near water it is
	float		*none = (float *) calloc (n, sizeof (float)), mid[2], along[2], across[2];

	FPA_FarHold (mins, maxs);
	for (y = i = 0; y < h; y++)
		for (x = 0; x < w; x++, i++)
		{
			float	u = org[0] + (x + 0.5f) * CELL, v = org[1] + (y + 0.5f) * CELL;
			if (SDL_AtomicGet (&meadow_drop))
				break;
			over[i] = FPA_G_OPEN;
			grass[i] = FPA_LandGrows (u, v, &how[i * 2]);
			for (k = 0; k < 9 && grass[i]; k++)
			{	// none under a house's floor
				vec3_t	p = {u + (k % 3 - 1) * 12.f, v + (k / 3 - 1) * 12.f, FPA_FarZ (u, v) + 3.4f};
				if (Mod_PointInLeaf (p, cl.worldmodel)->contents == CONTENTS_SOLID)
					grass[i] = 0;
			}
		}
	FPA_FarHold (NULL, NULL);
	for (i = 0; (i = FPA_BoatNext (i, mid, along, across)) != 0; )		// nor in a boat drawn up on it, as gl_rlight.c FPA_FindGrass
		for (k = 0; k < 51 * 21; k++)
		{
			float	u = k % 51 * 0.04f - 1.f, v = k / 51 * 0.1f - 1.f;
			if (fabsf (v) > 1.05f - u * u * u * u)
				continue;
			x = (int) floorf ((mid[0] + along[0] * u + across[0] * v - org[0]) / CELL);
			y = (int) floorf ((mid[1] + along[1] * u + across[1] * v - org[1]) / CELL);
			if (x >= 0 && y >= 0 && x < w && y < h)
				grass[y * w + x] = 0;
		}
	memset (&at, 0, sizeof (at));
	at.w = w;
	at.h = h;
	at.cell = CELL;
	at.grass = grass;
	at.over = over;
	at.top = at.under = none;
	at.x = org[0] - meadow_told.home[0];
	at.y = org[1] - meadow_told.home[1];
	at.how = how;
	at.plain = 1;
	if (!SDL_AtomicGet (&meadow_drop))
	{
		FPA_GroundStart (g, &at, meadow_told.seed, meadow_told.yearlong, meadow_told.quarters[0].q);
		for (i = 0; i < meadow_told.num && meadow_told.quarters[i].q <= q && !SDL_AtomicGet (&meadow_drop); i++)
		{
			if (meadow_told.quarters[i].q == q)
				FPA_GroundLook (g, look[0]);
			FPA_GroundStep (g, &meadow_told.quarters[i]);
		}
		FPA_GroundLook (g, look[1]);
	}
	free (over);
	free (none);
}

// a strip of the next one that the last hadn't: its squares x0, y0 on, w by h
typedef struct { meadow_t *m; int x0, y0, w, h; fpaground_t g; SDL_Thread *thread; } strip_t;

static int SDLCALL MeadowStrip (void *arg)
{
	strip_t		*s = (strip_t *) arg;
	int			y, k, w = s->w, n = s->w * s->h;
	byte		*made, *look[2];
	float		org[2] = {s->m->org[0] + s->x0 * CELL, s->m->org[1] + s->y0 * CELL};

	memset (&s->g, 0, sizeof (s->g));
	if (n <= 0 || SDL_AtomicGet (&meadow_drop))
		return 0;
	made = (byte *) malloc (n * 11);
	look[0] = made + n * 3;
	look[1] = made + n * 7;
	MeadowGrow (&s->g, org, w, s->h, s->m->q, made, look);
	for (y = 0; y < s->h && s->g.sq; y++)
	{
		int		to = (s->y0 + y) * SIDE + s->x0, from = y * w;
		memcpy (meadow_ground.sq + to, s->g.sq + from, w * sizeof (*s->g.sq));
		memcpy (meadow_ground.soil + to, s->g.soil + from, w * sizeof (*s->g.soil));
		memcpy (meadow_grass + to, made + from, w);
		memcpy (meadow_how + to * 2, made + n + from * 2, w * 2);
		for (k = 0; k < 2; k++)
			memcpy (s->m->look[k] + to * 4, look[k] + from * 4, w * 4);
	}
	free (made);
	if (!s->y0)
		meadow_state = s->g;
	FPA_GroundFree (&s->g);
	return 0;
}

// a table of a square's things each: what was at dx, dy comes first
static void MeadowShift (void *a, int size, int dx, int dy)
{
	FPA_LandShift (a, size, SIDE, SIDE, dx, dy);
}

static void MeadowBlocks (meadow_t *m)
{
	int		i, x, y;

	for (i = 0; i < BLOCKS * BLOCKS; i++)
	{
		m->blocks[i].low = 1e6f;
		m->blocks[i].high = -1e6f;
		m->blocks[i].has = 0;
	}
	for (y = i = 0; y < SIDE; y++)
		for (x = 0; x < SIDE; x++, i++)
			if (meadow_grass[i])
				m->blocks[y / (BLOCK / CELL) * BLOCKS + x / (BLOCK / CELL)].has |= 1 << (y / (PATCH / CELL) % (BLOCK / PATCH) * (BLOCK / PATCH) + x / (PATCH / CELL) % (BLOCK / PATCH));
	for (i = 0; i < BLOCKS * BLOCKS; i++)
		for (y = 0; y <= BLOCK && m->blocks[i].has; y += 64)
			for (x = 0; x <= BLOCK; x += 64)
			{
				float	z = FPA_FarZ (m->org[0] + i % BLOCKS * BLOCK + x, m->org[1] + i / BLOCKS * BLOCK + y);
				m->blocks[i].low = q_min (m->blocks[i].low, z);
				m->blocks[i].high = q_max (m->blocks[i].high, z);
			}
}

static int SDLCALL MeadowMake (void *unused)
{
	meadow_t	*m = &meadow_next;
	int			i, dx = (int) floorf ((m->org[0] - meadow_now.org[0]) / CELL + 0.5f), dy = (int) floorf ((m->org[1] - meadow_now.org[1]) / CELL + 0.5f);
	float		none[3] = {0.f, 0.f, 0.f};

	meadow_whole = meadow_whole || abs (dx) > SIDE / 2 || abs (dy) > SIDE / 2;
	if (meadow_whole)
	{
		static strip_t	bands[8];
		FPA_GroundFree (&meadow_ground);
		meadow_ground.sq = (fpasquare_t *) calloc (SIDE * SIDE, sizeof (*meadow_ground.sq));
		meadow_ground.soil = (fpasoil_t *) calloc (SIDE * SIDE, sizeof (*meadow_ground.soil));
		meadow_ground.was = (float *) malloc ((SIDE + 2) * (SIDE + 2) * sizeof (float));
		for (i = 0; i < 8; i++)
		{	// (as many threads as the machine leaves free)
			strip_t	*s = &bands[i];
			int		j = i - CLAMP (1, SDL_GetCPUCount () - 3, 8);
			if (j >= 0)
				SDL_WaitThread (bands[j].thread, NULL), bands[j].thread = NULL;
			s->m = m;
			s->y0 = i * SIDE / 8;
			s->w = SIDE;
			s->h = SIDE / 8;
			s->thread = SDL_CreateThread (MeadowStrip, "FPA meadow band", s);
		}
		for (i = 0; i < 8; i++)
			SDL_WaitThread (bands[i].thread, NULL);
		for (i = 0; i < (SIDE + 2) * (SIDE + 2); i++)
			meadow_ground.was[i] = -1.f;
	}
	else
	{
		memcpy (m->look, meadow_now.look, sizeof (m->look));
		if (dx || dy)
		{
			strip_t	a = {m, 0, dy > 0 ? SIDE - dy : 0, SIDE, abs (dy)}, b = {m, dx > 0 ? SIDE - dx : 0, q_max (-dy, 0), abs (dx), SIDE - abs (dy)};
			MeadowShift (meadow_ground.sq, sizeof (*meadow_ground.sq), dx, dy);
			MeadowShift (meadow_ground.soil, sizeof (*meadow_ground.soil), dx, dy);
			MeadowShift (meadow_grass, 1, dx, dy);
			MeadowShift (meadow_how, 2, dx, dy);
			MeadowShift (m->look[0], 4, dx, dy);
			MeadowShift (m->look[1], 4, dx, dy);
			MeadowStrip (&a);
			MeadowStrip (&b);
		}
		else
		{
			memcpy (m->look[0], m->look[1], sizeof (m->look[0]));
			for (i = 0; i < meadow_told.num; i++)
				if (meadow_told.quarters[i].q == m->q)
					FPA_GroundStep (&meadow_ground, &meadow_told.quarters[i]);
			FPA_GroundLook (&meadow_ground, m->look[1]);
		}
	}
	if (meadow_whole)
	{	// what holds for all of it, as any band has it
		fpasquare_t	*sq = meadow_ground.sq;
		fpasoil_t	*soil = meadow_ground.soil;
		float		*was = meadow_ground.was;
		meadow_ground = meadow_state;
		meadow_ground.sq = sq;
		meadow_ground.soil = soil;
		meadow_ground.was = was;
		meadow_ground.bank = NULL;
	}
	memset (&meadow_ground.at, 0, sizeof (meadow_ground.at));
	meadow_ground.at.w = meadow_ground.at.h = SIDE;
	meadow_ground.at.cell = CELL;
	meadow_ground.at.plain = 1;
	meadow_ground.at.grass = meadow_grass;
	meadow_ground.at.how = meadow_how;
	meadow_ground.at.over = meadow_over;
	meadow_ground.at.top = meadow_ground.at.under = meadow_none;
	if (!SDL_AtomicGet (&meadow_drop))
	{	// (something held: this thread asks for heights as the map has them, not as the game keeps them)
		FPA_FarHold (none, none);
		MeadowBlocks (m);
		FPA_FarHold (NULL, NULL);
	}
	SDL_AtomicSet (&meadow_done, 1);
	return 0;
}

static void MeadowJoin (void)
{
	if (!meadow_thread)
		return;
	SDL_WaitThread (meadow_thread, NULL);
	meadow_thread = NULL;
}

// a map is going
void FPA_MeadowStop (void)
{
	SDL_AtomicSet (&meadow_drop, 1);
	MeadowJoin ();
	SDL_AtomicSet (&meadow_drop, 0);
	FPA_GroundFree (&meadow_ground);
	meadow_there = false;
}

/*
=============
FPA_MeadowFrame

A new one is begun when the player has gone far from the middle of this, or a quarter-day is over
=============
*/
static void FPA_MeadowFrame (void)
{
	static byte	mix[SIDE * SIDE * 4];
	static double	began;
	int			i, k, told, q, step;
	double		now;

	told = FPA_GroundTold (NULL, &now);
	q = (int) floor (now);
	if (meadow_thread && SDL_AtomicGet (&meadow_done))
	{
		MeadowJoin ();
		memcpy (&meadow_now, &meadow_next, sizeof (meadow_now));
		meadow_there = meadow_fresh = true;
		Con_DPrintf ("FPA: the meadow round %.0f %.0f, %.1f s\n", meadow_now.org[0] + SIDE * CELL / 2, meadow_now.org[1] + SIDE * CELL / 2, Sys_DoubleTime () - began);
	}
	if (!meadow_thread && told && cls.signon == SIGNONS)
	{
		float		*o = meadow_now.org, half = SIDE * CELL / 2;
		qboolean	whole = !meadow_there || meadow_for != told, off = whole || fabsf (r_refdef.vieworg[0] - o[0] - half) > AFTER || fabsf (r_refdef.vieworg[1] - o[1] - half) > AFTER;
		if (off || q != meadow_now.q)	// (first the quarter-day, then the place)
		{
			if (!meadow_grass)
			{
				meadow_grass = (byte *) malloc (SIDE * SIDE * 3);
				meadow_how = meadow_grass + SIDE * SIDE;
				meadow_over = (byte *) malloc (SIDE * SIDE);
				memset (meadow_over, FPA_G_OPEN, SIDE * SIDE);
				meadow_none = (float *) calloc (SIDE * SIDE, sizeof (float));
			}
			FPA_GroundTold (&meadow_told, &now);
			meadow_for = told;
			meadow_whole = whole || (q != meadow_now.q && q != meadow_now.q + 1);
			memcpy (meadow_next.org, o, sizeof (meadow_next.org));
			if (meadow_whole || q == meadow_now.q)
				for (k = 0; k < 2; k++)
					meadow_next.org[k] = floorf (r_refdef.vieworg[k] / BLOCK + 0.5f) * BLOCK - half;
			meadow_next.q = q;
			SDL_AtomicSet (&meadow_done, 0);
			began = Sys_DoubleTime ();
			meadow_thread = SDL_CreateThread (MeadowMake, "FPA meadow", NULL);
		}
	}
	if (!meadow_there)
		return;
	step = (int) (CLAMP (0.0, now - meadow_now.q, 1.0) * STEPS);
	if (!meadow_fresh && step == meadow_step)
		return;
	meadow_fresh = false;
	meadow_step = step;
	for (i = 0; i < SIDE * SIDE * 4; i += 4)
	{
		const byte	*a = meadow_now.look[0] + i, *b = meadow_now.look[1] + i;
		mix[i] = a[0] + (b[0] - a[0]) * step / STEPS;
		mix[i + 1] = a[1] + (b[1] - a[1]) * step / STEPS;
		mix[i + 2] = ((unsigned) i / 4 * 0x9E3779B1u >> 26) < (unsigned) step ? b[2] : a[2];
		mix[i + 3] = a[3] + (b[3] - a[3]) * step / STEPS;
	}
	if (!meadow_texture)
	{
		glGenTextures (1, &meadow_texture);
		GL_BindNative (GL_TEXTURE7, GL_TEXTURE_2D, meadow_texture);
		GL_ObjectLabelFunc (GL_TEXTURE, meadow_texture, -1, "fpa meadow");
		glTexImage2D (GL_TEXTURE_2D, 0, GL_RGBA8, SIDE, SIDE, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	}
	GL_BindNative (GL_TEXTURE7, GL_TEXTURE_2D, meadow_texture);
	glTexSubImage2D (GL_TEXTURE_2D, 0, 0, 0, SIDE, SIDE, GL_RGBA, GL_UNSIGNED_BYTE, mix);
}

// before the window's grass is drawn: whether this meadow has the rest
qboolean FPA_MeadowReady (void)
{
	if (!fpa_far || !glprogs.fpa_meadow)
		return false;
	FPA_MeadowFrame ();
	return meadow_there;
}

void FPA_DrawMeadow (const fpablades_t *g)
{
	typedef struct { float at[2]; } patch_t;
	static patch_t	all[BLOCKS * BLOCKS * 16], sent[BLOCKS * BLOCKS * 16];
	static byte		ring[BLOCKS * BLOCKS * 16];
	int			i, k, x, y, n = 0, first[RINGS + 1], put[RINGS];
	float		*eye = r_refdef.vieworg;
	GLuint		buf;
	GLbyte		*ofs;

	memset (first, 0, sizeof (first));
	for (y = i = 0; y < BLOCKS; y++)
		for (x = 0; x < BLOCKS; x++, i++)
		{
			const block_t	*b = &meadow_now.blocks[i];
			vec3_t			lo = {meadow_now.org[0] + x * BLOCK, meadow_now.org[1] + y * BLOCK, b->low - 40.f}, hi = {lo[0] + BLOCK, lo[1] + BLOCK, b->high + 80.f};
			float			dx = q_max (q_max (lo[0] - eye[0], eye[0] - hi[0]), 0.f), dy = q_max (q_max (lo[1] - eye[1], eye[1] - hi[1]), 0.f);
			if (!b->has || dx * dx + dy * dy > g->reach * g->reach || FPA_GrassNear (lo, hi))
				continue;
			lo[0] -= 20.f; lo[1] -= 20.f; hi[0] += 20.f; hi[1] += 20.f;
			if (R_CullBox (lo, hi))
				continue;
			for (k = 0; k < 16; k++)
			{
				float	p[2] = {meadow_now.org[0] + x * BLOCK + k % 4 * PATCH, meadow_now.org[1] + y * BLOCK + k / 4 * PATCH}, q[2] = {p[0] + PATCH, p[1] + PATCH}, d;
				if (!(b->has >> k & 1) || FPA_GrassNear (p, q))
					continue;
				dx = q_max (q_max (p[0] - eye[0], eye[0] - q[0]), 0.f);
				dy = q_max (q_max (p[1] - eye[1], eye[1] - q[1]), 0.f);
				d = sqrtf (dx * dx + dy * dy);
				if (d > g->reach)
					continue;
				all[n].at[0] = p[0];
				all[n].at[1] = p[1];
				ring[n] = (byte) CLAMP (0, (int) ceilf (3.f * log2f (q_max (d, 1.f) / g->coarse)) + 7, RINGS - 1);	// ring 7 ends where a blade becomes one triangle
				first[ring[n++] + 1]++;
			}
		}
	if (!n)
		return;
	for (i = 0; i < RINGS; i++)
		first[i + 1] += first[i];
	memcpy (put, first, sizeof (put));
	for (i = 0; i < n; i++)
		sent[put[ring[i]]++] = all[i];

	GL_BeginGroup ("fpa meadow");
	GL_UseProgram (glprogs.fpa_meadow);
	GL_SetState (GLS_BLEND_OPAQUE | GLS_CULL_NONE | GLS_ATTRIBS (0));
	GL_BindNative (GL_TEXTURE7, GL_TEXTURE_2D, meadow_texture);
	FPA_FarGroundUse (0);
	FPA_FarShadeUse ();
	GL_Upload (GL_SHADER_STORAGE_BUFFER, sent, n * sizeof (*sent), &buf, &ofs);
	GL_BindBufferRange (GL_SHADER_STORAGE_BUFFER, 2, buf, (GLintptr) ofs, n * sizeof (*sent));
	GL_Uniform4fFunc (1, (float) g->blades, PATCH, g->full, g->reach);
	GL_Uniform4fFunc (2, g->px, g->dead, g->fallen, 1.f);
	GL_Uniform4fFunc (3, meadow_now.org[0], meadow_now.org[1], CELL, SIDE);
	for (i = 0; i < RINGS; i++)
	{
		float	from = i ? g->coarse * powf (2.f, (i - 8) / 3.f) : 1.f;		// its nearest patch
		int		blades = q_min ((int) ceil (q_min (1.f, powf (g->full / from, 1.5f)) * 1.3f * g->blades), g->blades);
		if (first[i + 1] == first[i])
			continue;
		GL_BindBuffer (GL_ELEMENT_ARRAY_BUFFER, FPA_GrassIndexes (i > 7));
		GL_Uniform4fFunc (0, g->blown[0], g->blown[1], g->blows, (float) first[i]);
		GL_DrawElementsInstancedFunc (GL_TRIANGLES, blades * (i > 7 ? 3 : 15), GL_UNSIGNED_SHORT, NULL, first[i + 1] - first[i]);
	}
	GL_EndGroup ();
}
