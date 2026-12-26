/*
fpa_land.c: First-Person Angband: the land above ground (fpa_land.h; DESIGN.md "Digging the
land above ground"): the heights a map of ours comes with (maps/<name>.land, made by the map's
own script in game/tools), what meets them, and how they are drawn. The light grid takes them
in in gl_rlight.c.

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.
*/

#include "quakedef.h"
#include "fpa.h"
#include "fpa_land.h"
#include "fpa_water.h"

fpaland_t	fpa_land;

static void FPA_LandGrow (int box[4], int x0, int y0, int x1, int y1)
{
	box[0] = q_min (box[0], x0); box[1] = q_min (box[1], y0);
	box[2] = q_max (box[2], x1); box[3] = q_max (box[3], y1);
}

/*
=============
FPA_LandChanged

Corners x0..x1, y0..y1 have a new height or ground: their slopes and their neighbors' again
=============
*/
void FPA_LandChanged (int x0, int y0, int x1, int y1)
{
	int		x, y, w = fpa_land.w, h = fpa_land.h;

	x0 = q_max (x0 - 1, 0); y0 = q_max (y0 - 1, 0);
	x1 = q_min (x1 + 1, w); y1 = q_min (y1 + 1, h);
	for (y = y0; y <= y1; y++)
		for (x = x0; x <= x1; x++)
		{
			int		xa = q_max (x - 1, 0), xb = q_min (x + 1, w), ya = q_max (y - 1, 0), yb = q_min (y + 1, h);
			float	*v = fpa_land.v[y * (w + 1) + x];
			v[1] = (fpa_land.v[y * (w + 1) + xb][0] - fpa_land.v[y * (w + 1) + xa][0]) / ((xb - xa) * FPA_LAND_CELL);
			v[2] = (fpa_land.v[yb * (w + 1) + x][0] - fpa_land.v[ya * (w + 1) + x][0]) / ((yb - ya) * FPA_LAND_CELL);
			fpa_land.highest = q_max (fpa_land.highest, v[0]);
		}
	FPA_LandGrow (fpa_land.dirty, x0, y0, x1, y1);
}

/*
=============
FPA_LandLoad

"FPL1", the squares along x and y, the first corner's place (floats), every corner's height
(floats, row by row from the south), then every corner's four bytes of ground
=============
*/
void FPA_LandLoad (const char *mapname, qboolean fresh)
{
	char	name[MAX_QPATH];
	byte	*file;
	int		i, n, w, h;

	if (!fresh && !strcmp (fpa_land.name, mapname))
		return;
	free (fpa_land.v);
	free (fpa_land.mat);
	memset (&fpa_land, 0, sizeof (fpa_land));
	q_strlcpy (fpa_land.name, mapname, sizeof (fpa_land.name));
	COM_StripExtension (mapname, name, sizeof (name));
	COM_AddExtension (name, ".land", sizeof (name));
	file = COM_LoadMallocFile (name, NULL);
	if (!file)
		return;
	memcpy (&w, file + 4, 4);
	memcpy (&h, file + 8, 4);
	n = (w + 1) * (h + 1);
	if (memcmp (file, "FPL1", 4) || w < 1 || h < 1 || w > 4096 || h > 4096 || com_filesize < 20 + n * 8)
	{
		Con_Warning ("%s is no land\n", name);
		free (file);
		return;
	}
	fpa_land.w = w;
	fpa_land.h = h;
	memcpy (fpa_land.org, file + 12, 8);
	fpa_land.v = (float (*)[4]) malloc (n * sizeof (*fpa_land.v));
	fpa_land.mat = (byte (*)[4]) malloc (n * sizeof (*fpa_land.mat));
	for (i = 0; i < n; i++)
	{
		memcpy (&fpa_land.v[i][0], file + 20 + i * 4, 4);
		fpa_land.v[i][3] = fpa_land.v[i][0];
	}
	memcpy (fpa_land.mat, file + 20 + n * 4, n * 4);
	fpa_land.highest = FPA_NO_LAND;
	fpa_land.on = true;
	FPA_LandChanged (0, 0, w, h);
	FPA_WaterLoad (file + 20 + n * 8, (int) com_filesize - (20 + n * 8));
	free (file);
	Con_DPrintf ("FPA: land, %d by %d squares\n", w, h);
}

// the square a point is in and how far across it, false off the land
static qboolean FPA_LandAt (float x, float y, float **v, float *u, float *w)
{
	int		ix, iy;

	x = (x - fpa_land.org[0]) / FPA_LAND_CELL;
	y = (y - fpa_land.org[1]) / FPA_LAND_CELL;
	if (!fpa_land.on || x < 0.f || y < 0.f || x > fpa_land.w || y > fpa_land.h)
		return false;
	ix = q_min ((int) x, fpa_land.w - 1);
	iy = q_min ((int) y, fpa_land.h - 1);
	*v = fpa_land.v[iy * (fpa_land.w + 1) + ix];
	*u = x - ix;
	*w = y - iy;
	return true;
}

float FPA_LandZ (float x, float y)
{
	float	*v, u, w, *up;

	if (!FPA_LandAt (x, y, &v, &u, &w))
		return fpa_far ? FPA_FarZ (x, y) : FPA_NO_LAND;
	up = v + (fpa_land.w + 1) * 4;
	// two triangles, as drawn (FPA_DrawLand)
	if (u > w)
		return v[0] + u * (v[4] - v[0]) + w * (up[4] - v[4]);
	return v[0] + w * (up[0] - v[0]) + u * (up[4] - up[0]);
}

void FPA_LandSlope (float x, float y, float *out)
{
	float	*v, u, w, *up;
	int		k;

	out[0] = out[1] = 0.f;
	if (!FPA_LandAt (x, y, &v, &u, &w))
	{
		if (fpa_far)
		{
			out[0] = (FPA_FarZ (x + 8.f, y) - FPA_FarZ (x - 8.f, y)) / 16.f;
			out[1] = (FPA_FarZ (x, y + 8.f) - FPA_FarZ (x, y - 8.f)) / 16.f;
		}
		return;
	}
	up = v + (fpa_land.w + 1) * 4;
	for (k = 0; k < 2; k++)
		out[k] = (v[1 + k] * (1.f - u) + v[5 + k] * u) * (1.f - w) + (up[1 + k] * (1.f - u) + up[5 + k] * u) * w;
}

int FPA_LandMat (float x, float y)
{
	int		ix = (int) ((x - fpa_land.org[0]) / FPA_LAND_CELL + 0.5f), iy = (int) ((y - fpa_land.org[1]) / FPA_LAND_CELL + 0.5f), k, best = -1, most, turf = 255;
	byte	*m;

	if (!fpa_land.on || ix < 0 || iy < 0 || ix > fpa_land.w || iy > fpa_land.h)
		return -1;
	m = fpa_land.mat[iy * (fpa_land.w + 1) + ix];
	for (k = 0; k < FPA_MATS; k++)
		turf -= m[k];
	most = turf;
	for (k = 0; k < FPA_MATS; k++)
		if (m[k] > most)
			most = m[best = k];
	return best;
}

/*
=============
FPA_LandClip

What a move meets of the land. A body stands on its feet, not on the corners of its box: the
highest land within FPA_FEET of its middle counts, so it can go down a hole not much wider
than itself. A body already as low as the land, or lower (earth thrown at its feet), may move,
but no deeper; FPA_LandWalk lifts it out.
=============
*/
#define FPA_LAND_EPS	0.03125f

float FPA_LandUnder (float x, float y, float r)
{
	float	z = FPA_LandZ (x, y);
	int		i;

	if (r > 0.f)
		for (i = 0; i < 8; i++)
		{
			static const float	ring[8][2] = {{1, 0}, {0.7071f, 0.7071f}, {0, 1}, {-0.7071f, 0.7071f}, {-1, 0}, {-0.7071f, -0.7071f}, {0, -1}, {0.7071f, -0.7071f}};
			float	a = FPA_LandZ (x + ring[i][0] * r, y + ring[i][1] * r);
			z = q_max (z, a);
		}
	return z;
}

// what bears a foot there: the land, and the stones that lie on it (FPA_StonesNear first)
static float FPA_FootUnder (float x, float y, float r)
{
	static const float	ring[9][2] = {{0, 0}, {1, 0}, {0.7071f, 0.7071f}, {0, 1}, {-0.7071f, 0.7071f}, {-1, 0}, {-0.7071f, -0.7071f}, {0, -1}, {0.7071f, -0.7071f}};
	float	z = FPA_LandUnder (x, y, r);
	int		i;

	for (i = 0; i < (r > 0.f ? 9 : 1); i++)
	{
		float	a = FPA_StoneZ (x + ring[i][0] * r, y + ring[i][1] * r);
		z = q_max (z, a);
	}
	return z;
}

void FPA_LandClip (vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end, trace_t *trace)
{
	float	r = q_min (FPA_FEET, -mins[0]), foot = mins[2], d[3], len, least, t0 = 0.f, t1 = 0.f, at[2], n[3], l;
	int		i, k, steps;

	if (fpa_far)
		FPA_TrunkClip (start, mins, maxs, end, trace);
	if (!fpa_land.on || q_min (start[2], end[2]) + foot > (fpa_far ? 40000.f : fpa_land.highest + 200.f))	// (a stone may lie on the highest land)
		return;
	FPA_StonesNear (q_min (start[0], end[0]) - r - 1.f, q_min (start[1], end[1]) - r - 1.f, q_max (start[0], end[0]) + r + 1.f, q_max (start[1], end[1]) + r + 1.f);
	VectorSubtract (end, start, d);
	len = sqrt (d[0] * d[0] + d[1] * d[1]);
	least = q_min (start[2] + foot - FPA_FootUnder (start[0], start[1], r), FPA_LAND_EPS) - 0.004f;
	steps = CLAMP (1, (int) ceil (len * trace->fraction / 3.f), 8192);
	for (i = 1; i <= steps; i++, t0 = t1)
	{
		t1 = trace->fraction * i / steps;
		if (start[2] + d[2] * t1 + foot - FPA_FootUnder (start[0] + d[0] * t1, start[1] + d[1] * t1, r) < least)
			break;
	}
	if (i > steps)
		return;
	for (k = 0; k < 14; k++)
	{
		float	t = (t0 + t1) * 0.5f;
		if (start[2] + d[2] * t + foot - FPA_FootUnder (start[0] + d[0] * t, start[1] + d[1] * t, r) < least)
			t1 = t;
		else
			t0 = t;
	}
	trace->fraction = t0;
	for (k = 0; k < 3; k++)
		trace->endpos[k] = start[k] + d[k] * t0;
	// how it slopes just past where it was met
	for (k = 0; k < 2; k++)
		at[k] = trace->endpos[k] + (len > 0.f ? d[k] / len * 0.5f : 0.f);
	n[0] = FPA_FootUnder (at[0] - 0.5f, at[1], r) - FPA_FootUnder (at[0] + 0.5f, at[1], r);
	n[1] = FPA_FootUnder (at[0], at[1] - 0.5f, r) - FPA_FootUnder (at[0], at[1] + 0.5f, r);
	n[2] = 1.f;
	l = sqrt (n[0] * n[0] + n[1] * n[1] + 1.f);
	if (l > 1.f / 0.7f && fabs (d[2]) < len && l > 1.f)
	{	// too steep to walk up: a wall, which a body may step up on
		l = sqrt (n[0] * n[0] + n[1] * n[1]);
		n[2] = 0.f;
	}
	for (k = 0; k < 3; k++)
		trace->plane.normal[k] = n[k] / l;
	trace->plane.dist = DotProduct (trace->endpos, trace->plane.normal);
}

/*
=============
FPA_LandWalk

A body that walked stays on the land as it falls away before it, instead of leaping from each
rise; and one that earth has been thrown over stands on top of it.
=============
*/
void FPA_LandWalk (edict_t *ent, qboolean wasonground)
{
	float	z, foot = ent->v.origin[2] + ent->v.mins[2];

	FPA_StonesNear (ent->v.origin[0] - FPA_FEET, ent->v.origin[1] - FPA_FEET, ent->v.origin[0] + FPA_FEET, ent->v.origin[1] + FPA_FEET);
	z = FPA_FootUnder (ent->v.origin[0], ent->v.origin[1], q_min (FPA_FEET, -ent->v.mins[0])) + FPA_LAND_EPS;
	if (z < -1e5f)
		return;
	if (foot < z && foot > z - 64.f)
		ent->v.origin[2] += z - foot;
	else if (wasonground && !((int) ent->v.flags & FL_ONGROUND) && ent->v.velocity[2] <= 0.f && ent->v.waterlevel < 2 && foot > z && foot - z < 18.f)
	{
		vec3_t	down;
		trace_t	trace;
		VectorCopy (ent->v.origin, down);
		down[2] -= foot - z + 1.f;
		trace = SV_Move (ent->v.origin, ent->v.mins, ent->v.maxs, down, MOVE_NORMAL, ent);
		if (trace.fraction == 1.f || trace.plane.normal[2] <= 0.7f)
			return;
		VectorCopy (trace.endpos, ent->v.origin);
		ent->v.velocity[2] = 0.f;
		ent->v.flags = (int) ent->v.flags | FL_ONGROUND;
		ent->v.groundentity = EDICT_TO_PROG (trace.ent);
	}
}

/*
=============
Digging

A stroke of the shovel takes 36 liters of ground, a hole about a meter across and 12 cm deep, in
real time by what the ground is (fpa_digspeed quickens it, for testing). The earth stays on the
blade, to be carried about, till the player clicks again: then it is tossed where they look
(user, 2026-12-25: "after dig player should choose where to drop dirt with another click"),
never less nor more than was taken. A cut bank stands steeply, thrown earth lies at the slope
loose earth does; past that it slides.
=============
*/
#define DIG_LITERS		175.6f		// 8 liters in cubic units
#define DIG_STROKE		4.5f		// times that a stroke (user, 2026-12-26: "a little more dirt each time"; tiers of tools will set it)
#define DIG_CUT			0.34f		// where in a stroke the ground is cut, where it is carried, and the earth let go (shovel_blend.py)
#define DIG_CARRY		(21.f / 32.f)
#define DIG_THROW		0.82f
#define DIG_TOSS		0.9f		// seconds from the click to the shovel's rest
#define DIG_FAR			140.f		// from the eye: how far the earth can be tossed, 5 m
#define DIG_REACH		72.f		// from the eye: 2.6 m, looking down before one's feet
#define DIG_BANK		17.f		// the most a corner stands above the next: cut ground, 65 degrees
#define DIG_LOOSE		7.f			// thrown earth, 41

cvar_t	fpa_digspeed = {"fpa_digspeed", "1", CVAR_NONE};	// how many times faster than life, for testing

static qboolean	fpa_digkey, fpa_shovel;		// the key is down; the shovel is equipped
static qboolean	fpa_shovelswings;			// the attack button swings it instead of digging
static float	fpa_shovelswing = -1.f;		// how far through a swing, 0-1
static float	fpa_digheld;				// seconds the key has been down, by the game's clock, which a hitch can't stretch
#define SHOVEL_SWING	0.55f		// a swing's seconds
#define DIG_TAP			0.25		// a shorter press of the key only takes the shovel up or puts it away
static struct
{
	qboolean	on, cut, thrown, inhand;
	qboolean	loaded, spent;		// earth on the blade, waiting; this press of the button has done its work
	float		flies;				// seconds till the thrown earth lands
	float		t, takes, much;		// through the stroke 0-1; seconds; liters over 8
	float		at[2], dist, got;	// where; how far from the eye; cubic units on the blade
	byte		mat[4];				// of what
	string_t	was;				// what was in the hands
} fpa_dig;

static void FPA_DigDown_f (void)
{
	if (!fpa_digkey)
		fpa_digheld = 0.f;
	fpa_digkey = true;
}

static void FPA_DigUp_f (void)
{
	if (fpa_digkey && fpa_digheld < DIG_TAP && !fpa_dig.spent && !fpa_dig.loaded)
		fpa_shovel = !fpa_shovel;
	fpa_digkey = false;
}

static void FPA_ShovelMode_f (void)
{
	if (fpa_shovel)
		fpa_shovelswings = !fpa_shovelswings;
}

void FPA_DigInit (void)
{
	Cmd_AddCommand ("fpa_shovelmode", FPA_ShovelMode_f);
	Cmd_AddCommand ("+fpa_dig", FPA_DigDown_f);
	Cmd_AddCommand ("-fpa_dig", FPA_DigUp_f);
	Cvar_RegisterVariable (&fpa_digspeed);
}

float FPA_DigFraction (void)
{
	return fpa_dig.on && !fpa_dig.loaded ? fpa_dig.t : -1.f;
}

// frames 0-32 of its model are a stroke, 32-48 a swing (shovel_blend.py)
float FPA_ShovelFrame (void)
{
	return fpa_dig.on ? fpa_dig.t * 32.f : fpa_shovelswing >= 0.f ? 32.f + fpa_shovelswing * 16.f : -1.f;
}

float FPA_DigReach (void)
{
	float	f = fpa_dig.t, u = CLAMP (0.f, (f - 0.08f) / 0.16f, 1.f) * CLAMP (0.f, (0.60f - f) / 0.16f, 1.f);
	return fpa_dig.on ? u * u * (3.f - 2.f * u) * CLAMP (-16.f, fpa_dig.dist - 51.f, 20.f) : 0.f;
}

// ground that can't be dug: what the map is built of
static qboolean FPA_LandBed (float x, float y, float z)
{
	vec3_t	p = {x, y, z};
	return Mod_PointInLeaf (p, sv.worldmodel)->contents == CONTENTS_SOLID;
}

// takes (vol < 0) or lays vol cubic units round a place, most in the middle; what it could
static float FPA_LandHeap (float x, float y, float r, float vol, const byte *mat)
{
	int		w = fpa_land.w + 1, x0, y0, x1, y1, i, k, m, n, pass;
	float	sum = 0.f, moved = 0.f, *was, share[21 * 21];
	int		reach = (int) (r / FPA_LAND_CELL) + 1;

	x = (x - fpa_land.org[0]) / FPA_LAND_CELL;
	y = (y - fpa_land.org[1]) / FPA_LAND_CELL;
	r /= FPA_LAND_CELL;
	reach = q_min (reach + 5, 10);
	x0 = q_max ((int) x - reach, 0); y0 = q_max ((int) y - reach, 0);
	x1 = q_min ((int) x + reach, fpa_land.w); y1 = q_min ((int) y + reach, fpa_land.h);
	if (x1 <= x0 || y1 <= y0)
		return 0.f;
	n = x1 - x0 + 1;
	was = (float *) malloc (n * (y1 - y0 + 1) * sizeof (float));
	for (k = y0; k <= y1; k++)
		for (i = x0; i <= x1; i++)
		{
			float	*v = fpa_land.v[k * w + i], d = 1.f - sqrt ((i - x) * (i - x) + (k - y) * (k - y)) / r;
			m = (k - y0) * n + i - x0;
			was[m] = v[0];
			// none from the map's edge, nor through what the map is built of
			if (d <= 0.f || i == 0 || k == 0 || i == fpa_land.w || k == fpa_land.h
				|| (vol < 0.f && FPA_LandBed (fpa_land.org[0] + i * 8.f, fpa_land.org[1] + k * 8.f, v[0] - 3.f)))
				d = 0.f;
			share[m] = d;
			sum += d;
		}
	if (sum > 0.f)
	{
		moved = vol;
		for (m = 0; m < n * (y1 - y0 + 1); m++)
			fpa_land.v[(y0 + m / n) * w + x0 + m % n][0] += vol / (FPA_LAND_CELL * FPA_LAND_CELL) * share[m] / sum;
		// what is too steep slides, as much coming down as goes
		for (pass = 0; pass < 24; pass++)
		{
			qboolean	slid = false;
			for (k = y0; k <= y1; k++)
				for (i = x0; i <= x1; i++)
					for (m = 0; m < 4; m++)
					{	// east, north, and the two corners between, so a hole is round
						static const signed char	to[4][2] = {{1, 0}, {0, 1}, {1, 1}, {-1, 1}};
						float	*a = fpa_land.v[k * w + i], *b, *t, over;
						if (i + to[m][0] > x1 || i + to[m][0] < x0 || k + to[m][1] > y1)
							continue;
						b = a + (to[m][1] * w + to[m][0]) * 4;
						if (b[0] > a[0]) { t = a; a = b; b = t; }
						over = a[0] - b[0] - (a[0] > a[3] + 0.4f ? DIG_LOOSE : q_max (DIG_BANK, a[3] - b[3])) * (m > 1 ? 1.414f : 1.f);
						if (over <= 0.05f)
							continue;
						if (a[0] > a[3] + 0.4f)
							over = q_min (over, (a[0] - a[3]) * 2.f);	// only the loose earth on top
						a[0] -= over * 0.5f;
						b[0] += over * 0.5f;
						slid = true;
					}
			if (!slid)
				break;
		}
		// turf cut through or buried is turf no more
		for (k = y0; k <= y1; k++)
			for (i = x0; i <= x1; i++)
			{
				float	*v = fpa_land.v[k * w + i], d = v[0] - was[(k - y0) * n + i - x0], f;
				byte	*g = fpa_land.mat[k * w + i];
				int		turf = 255 - g[0] - g[1] - g[2];
				if (d < 0.f && turf > 0)
					g[FPA_EARTH] += (byte) (turf * CLAMP (0.f, (v[3] - v[0]) / 0.7f, 1.f));
				else if (d > 0.f)
				{
					f = CLAMP (0.f, d / 0.6f, 1.f);
					for (m = 0; m < FPA_MATS; m++)
						g[m] = (byte) (g[m] + (mat[m] - g[m]) * f + 0.5f);
				}
			}
		FPA_LandChanged (x0, y0, x1, y1);
	}
	free (was);
	return fabs (moved);
}

// what the digger looks at, if it is ground in reach
static qboolean FPA_DigAim (edict_t *ent)
{
	vec3_t	eye, end, fwd, right, up;
	trace_t	trace;
	byte	*m;
	float	z, *v, secs;
	int		i, k;

	VectorAdd (ent->v.origin, ent->v.view_ofs, eye);
	AngleVectors (ent->v.v_angle, fwd, right, up);
	VectorMA (eye, DIG_REACH, fwd, end);
	trace = SV_Move (eye, vec3_origin, vec3_origin, end, MOVE_NOMONSTERS, ent);
	z = FPA_LandZ (trace.endpos[0], trace.endpos[1]);
	if (trace.fraction == 1.f || trace.endpos[2] - z > 1.5f || trace.endpos[2] - z < -1.5f)
		return false;
	fpa_dig.at[0] = trace.endpos[0];
	fpa_dig.at[1] = trace.endpos[1];
	fpa_dig.dist = trace.fraction * DIG_REACH;
	i = (int) ((fpa_dig.at[0] - fpa_land.org[0]) / FPA_LAND_CELL + 0.5f);
	k = (int) ((fpa_dig.at[1] - fpa_land.org[1]) / FPA_LAND_CELL + 0.5f);
	m = fpa_land.mat[k * (fpa_land.w + 1) + i];
	v = fpa_land.v[k * (fpa_land.w + 1) + i];
	memcpy (fpa_dig.mat, m, 4);
	z = m[FPA_EARTH] + m[FPA_SAND] + m[FPA_STONY];
	fpa_dig.mat[FPA_EARTH] = q_min (255, m[FPA_EARTH] + 255 - (int) z);		// under turf is earth
	// the roots of turf hold, stones stop the blade; earth thrown up is loose
	secs = (4.f * m[FPA_EARTH] + 3.f * m[FPA_SAND] + 8.f * m[FPA_STONY] + 6.f * (255.f - z)) / 255.f;
	if (v[0] > v[3] + 1.f)
		secs = q_min (secs, 2.5f);
	fpa_dig.takes = secs / q_max (fpa_digspeed.value, 0.01f);
	fpa_dig.much = CLAMP (DIG_STROKE, 0.5f * DIG_STROKE / fpa_dig.takes, 18.f);		// faster than half a second: more at a time
	fpa_dig.takes = q_max (fpa_dig.takes, 0.5f);
	return true;
}

// where the earth on the blade is to go: the ground looked at, or as near before it as can be
static qboolean FPA_DropAim (edict_t *ent)
{
	vec3_t	eye, end, fwd, right, up, p, q;
	trace_t	trace;
	float	d, yaw = DEG2RAD (ent->v.v_angle[1]), z;

	VectorAdd (ent->v.origin, ent->v.view_ofs, eye);
	AngleVectors (ent->v.v_angle, fwd, right, up);
	VectorMA (eye, DIG_FAR, fwd, end);
	trace = SV_Move (eye, vec3_origin, vec3_origin, end, MOVE_NOMONSTERS, ent);
	d = sqrt ((trace.endpos[0] - eye[0]) * (trace.endpos[0] - eye[0]) + (trace.endpos[1] - eye[1]) * (trace.endpos[1] - eye[1]));
	// not on one's own feet; from the eye there, then down: nothing in between
	for (d = q_max (d, 36.f); d >= 36.f; d -= 8.f)
	{
		p[0] = eye[0] + cos (yaw) * d;
		p[1] = eye[1] + sin (yaw) * d;
		p[2] = q_max (eye[2] + (trace.endpos[2] - eye[2]) * 0.5f, FPA_LandZ (p[0], p[1]) + 6.f);
		if (SV_Move (eye, vec3_origin, vec3_origin, p, MOVE_NOMONSTERS, ent).fraction < 1.f)
			continue;
		VectorCopy (p, q);
		q[2] -= 400.f;
		z = FPA_LandZ (p[0], p[1]);
		if (z == FPA_NO_LAND || fabs (SV_Move (p, vec3_origin, vec3_origin, q, MOVE_NOMONSTERS, ent).endpos[2] - z) > 1.5f)
			continue;
		fpa_dig.at[0] = p[0];
		fpa_dig.at[1] = p[1];
		return true;
	}
	return false;
}

static void FPA_DigToss (edict_t *ent)
{
	vec3_t	from, vel, fwd, right, up;
	int		i;

	AngleVectors (ent->v.v_angle, fwd, right, up);
	for (i = 0; i < 3; i++)
		from[i] = ent->v.origin[i] + ent->v.view_ofs[i] + fwd[i] * 34.f + right[i] * 2.f - up[i] * 4.f;
	vel[0] = fpa_dig.at[0] - from[0];
	vel[1] = fpa_dig.at[1] - from[1];
	fpa_dig.flies = CLAMP (0.2f, sqrt (vel[0] * vel[0] + vel[1] * vel[1]) / 170.f, 0.6f);
	vel[0] /= fpa_dig.flies;
	vel[1] /= fpa_dig.flies;
	vel[2] = (FPA_LandZ (fpa_dig.at[0], fpa_dig.at[1]) - from[2]) / fpa_dig.flies + 137.5f * fpa_dig.flies;
	R_FPAParticles (from, vel, 16.f, 160, pt_clod);
}

static void FPA_DigLay (void)
{
	FPA_LandHeap (fpa_dig.at[0], fpa_dig.at[1], 15.f * cbrtf (fpa_dig.much), fpa_dig.got, fpa_dig.mat);
	fpa_dig.got = 0.f;
}

void FPA_DigFrame (edict_t *ent)
{
	qboolean	press;

	if (!fpa_land.on)
	{
		memset (&fpa_dig, 0, sizeof (fpa_dig));
		fpa_shovel = false;
		fpa_shovelswing = -1.f;
		return;
	}
	if (fpa_digkey)
		fpa_digheld += host_frametime;
	if (ent->v.health <= 0.f && fpa_dig.got > 0.f)
	{	// a dead hand lets it fall
		FPA_DigLay ();
		fpa_dig.on = fpa_dig.loaded = false;
	}
	// one press, one deed: dig, or let the earth go
	press = ((fpa_shovel || fpa_dig.loaded) && ent->v.button0) || (fpa_digkey && (fpa_dig.loaded || fpa_digheld >= DIG_TAP));
	if (!press && !fpa_digkey)
		fpa_dig.spent = false;
	if (!fpa_dig.on)
	{
		if ((!fpa_digkey && !fpa_shovel) || ent->v.health <= 0.f)
		{
			if (fpa_dig.inhand)
				ent->v.weaponmodel = fpa_dig.was;
			fpa_dig.inhand = false;
			fpa_shovelswing = -1.f;
			return;
		}
		if (!fpa_dig.inhand)
			fpa_dig.was = ent->v.weaponmodel;
		fpa_dig.inhand = true;
		ent->v.weaponmodel = PR_SetEngineString ("progs/v_shovel.mdl");		// precached by our QuakeC
		// the attack button digs with an equipped shovel, or swings it (user, 2026-12-25)
		if (fpa_shovelswing >= 0.f)
		{
			fpa_shovelswing += host_frametime / SHOVEL_SWING;
			if (fpa_shovelswing >= 1.f)
				fpa_shovelswing = -1.f;
			return;
		}
		if (fpa_shovel && fpa_shovelswings && ent->v.button0)
		{
			fpa_shovelswing = 0.f;		// nothing on a map of our own to hit yet
			return;
		}
		if (!press || fpa_dig.spent)
			return;
		if (!FPA_DigAim (ent))
			return;
		fpa_dig.on = fpa_dig.spent = true;
		fpa_dig.cut = fpa_dig.thrown = false;
		fpa_dig.got = fpa_dig.t = 0.f;
	}
	if (fpa_dig.loaded)
	{
		if (!press || fpa_dig.spent)
			return;
		fpa_dig.spent = true;
		if (!FPA_DropAim (ent))
			return;
		fpa_dig.loaded = false;
	}
	if (fpa_dig.t < DIG_CARRY)
	{
		fpa_dig.t += host_frametime / fpa_dig.takes;
		if (!fpa_dig.cut && fpa_dig.t >= DIG_CUT)
		{
			fpa_dig.cut = true;
			fpa_dig.got = FPA_LandHeap (fpa_dig.at[0], fpa_dig.at[1], 9.f * cbrtf (fpa_dig.much), -DIG_LITERS * fpa_dig.much, fpa_dig.mat);
		}
		if (fpa_dig.t >= DIG_CARRY)
		{
			fpa_dig.t = DIG_CARRY;
			fpa_dig.loaded = fpa_dig.got > 0.f;		// nothing came: the shovel goes back
		}
		return;
	}
	fpa_dig.t = q_min (fpa_dig.t + host_frametime * (1.f - DIG_CARRY) / DIG_TOSS, 1.f);
	if (!fpa_dig.thrown && fpa_dig.t >= DIG_THROW)
	{
		fpa_dig.thrown = true;
		if (fpa_dig.got > 0.f)
			FPA_DigToss (ent);
	}
	else if (fpa_dig.thrown && fpa_dig.got > 0.f && (fpa_dig.flies -= host_frametime) <= 0.f)
		FPA_DigLay ();
	if (fpa_dig.t >= 1.f && fpa_dig.got <= 0.f)
		fpa_dig.on = false;
}

/*
=============
The land on the card: a texture of every corner's height and slopes, one of its ground, and
squares of FPA_LAND_PATCH to be drawn, each two triangles, their corners made from their
numbers (gl_shaders.h fpa_land_vertex_shader). Drawn in the world's own passes
(r_world.c R_DrawBrushModels) by the world's own fragment shader, so it is lit as the world is.
=============
*/
static GLuint	fpa_landtexture, fpa_landmats, fpa_landindexes;
static int		fpa_landonw, fpa_landonh;		// their size on the card
static float	(*fpa_landpatch)[2];			// each patch's lowest and highest

static void FPA_LandTexture (GLuint *t, GLenum unit, const char *name, GLint format, GLenum type, const void *data)
{
	if (!*t)
		glGenTextures (1, t);
	GL_BindNative (unit, GL_TEXTURE_2D, *t);
	GL_ObjectLabelFunc (GL_TEXTURE, *t, -1, name);
	glTexImage2D (GL_TEXTURE_2D, 0, format, fpa_land.w + 1, fpa_land.h + 1, 0, GL_RGBA, type, data);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

void FPA_LandFrame (void)
{
	int		x, y, i, k, *u = fpa_land.dirty, w = fpa_land.w + 1, pw = (fpa_land.w + FPA_LAND_PATCH - 1) / FPA_LAND_PATCH;

	r_framedata.fpaland[2] = 0.f;
	if (!fpa_land.on)
		return;
	r_framedata.fpaland[0] = fpa_land.org[0];
	r_framedata.fpaland[1] = fpa_land.org[1];
	r_framedata.fpaland[2] = FPA_LAND_CELL;
	if (fpa_landonw != fpa_land.w || fpa_landonh != fpa_land.h || !fpa_landpatch)
	{
		FPA_LandTexture (&fpa_landtexture, GL_TEXTURE24, "fpa land", GL_RGBA32F, GL_FLOAT, NULL);
		FPA_LandTexture (&fpa_landmats, GL_TEXTURE25, "fpa land's ground", GL_RGBA8, GL_UNSIGNED_BYTE, NULL);
		fpa_landonw = fpa_land.w;
		fpa_landonh = fpa_land.h;
		free (fpa_landpatch);
		fpa_landpatch = (float (*)[2]) malloc (pw * ((fpa_land.h + FPA_LAND_PATCH - 1) / FPA_LAND_PATCH) * sizeof (*fpa_landpatch));
		u[0] = u[1] = 0;
		u[2] = fpa_land.w;
		u[3] = fpa_land.h;
	}
	GL_BindNative (GL_TEXTURE25, GL_TEXTURE_2D, fpa_landmats);
	GL_BindNative (GL_TEXTURE24, GL_TEXTURE_2D, fpa_landtexture);
	if (u[2] < u[0])
		return;
	glPixelStorei (GL_UNPACK_ROW_LENGTH, w);
	glTexSubImage2D (GL_TEXTURE_2D, 0, u[0], u[1], u[2] - u[0] + 1, u[3] - u[1] + 1, GL_RGBA, GL_FLOAT, fpa_land.v[u[1] * w + u[0]]);
	GL_BindNative (GL_TEXTURE25, GL_TEXTURE_2D, fpa_landmats);
	glTexSubImage2D (GL_TEXTURE_2D, 0, u[0], u[1], u[2] - u[0] + 1, u[3] - u[1] + 1, GL_RGBA, GL_UNSIGNED_BYTE, fpa_land.mat[u[1] * w + u[0]]);
	glPixelStorei (GL_UNPACK_ROW_LENGTH, 0);
	for (y = q_max (u[1] - 1, 0) / FPA_LAND_PATCH; y <= q_min (u[3], fpa_land.h - 1) / FPA_LAND_PATCH; y++)
		for (x = q_max (u[0] - 1, 0) / FPA_LAND_PATCH; x <= q_min (u[2], fpa_land.w - 1) / FPA_LAND_PATCH; x++)
		{
			float	*p = fpa_landpatch[y * pw + x];
			p[0] = 1e6f;
			p[1] = -1e6f;
			for (i = 0; i <= FPA_LAND_PATCH; i++)
				for (k = 0; k <= FPA_LAND_PATCH; k++)
				{
					float	z = fpa_land.v[q_min (y * FPA_LAND_PATCH + i, fpa_land.h) * w + q_min (x * FPA_LAND_PATCH + k, fpa_land.w)][0];
					p[0] = q_min (p[0], z);
					p[1] = q_max (p[1], z);
				}
		}
	{
		double	t = Sys_DoubleTime ();
		FPA_LandRelight (u[0], u[1], u[2], u[3]);
		Con_DPrintf ("FPA: %d by %d corners of land moved, %.2f ms\n", u[2] - u[0], u[3] - u[1], (Sys_DoubleTime () - t) * 1000.0);
	}
	u[0] = u[1] = 1 << 20;
	u[2] = u[3] = -1;
}

void FPA_LandBind (void)
{
	GL_BindNative (GL_TEXTURE24, GL_TEXTURE_2D, fpa_landtexture);
	GL_BindNative (GL_TEXTURE25, GL_TEXTURE_2D, fpa_landmats);
}

void FPA_DrawPatches (const float (*patches)[4], int n, int each)
{
	GLuint	buf;
	GLbyte	*ofs;
	int		i;

	if (!fpa_landindexes)
	{
		unsigned short	ix[FPA_LAND_PATCH * FPA_LAND_PATCH * 6];
		for (i = 0; i < (int) countof (ix); i++)
		{
			static const byte	corner[6][2] = {{0, 0}, {1, 1}, {1, 0}, {0, 0}, {0, 1}, {1, 1}};	// clockwise from above, as Quake's
			int		q = i / 6;
			ix[i] = (unsigned short) ((q / FPA_LAND_PATCH + corner[i % 6][1]) * (FPA_LAND_PATCH + 1) + q % FPA_LAND_PATCH + corner[i % 6][0]);
		}
		fpa_landindexes = GL_CreateBuffer (GL_ELEMENT_ARRAY_BUFFER, GL_STATIC_DRAW, "fpa land", sizeof (ix), ix);
	}
	GL_Upload (GL_SHADER_STORAGE_BUFFER, patches, n * sizeof (*patches), &buf, &ofs);
	GL_BindBufferRange (GL_SHADER_STORAGE_BUFFER, 2, buf, (GLintptr) ofs, n * sizeof (*patches));
	GL_BindBuffer (GL_ELEMENT_ARRAY_BUFFER, fpa_landindexes);
	GL_DrawElementsInstancedFunc (GL_TRIANGLES, FPA_LAND_PATCH * FPA_LAND_PATCH * 6, GL_UNSIGNED_SHORT, NULL, n / each);
}

void FPA_DrawLand (int pass)
{
	static float	(*sent)[4];
	static int		room;
	int				x, y, i, n = 0, pw = (fpa_land.w + FPA_LAND_PATCH - 1) / FPA_LAND_PATCH, ph = (fpa_land.h + FPA_LAND_PATCH - 1) / FPA_LAND_PATCH;
	unsigned		state = GLS_CULL_BACK | GLS_ATTRIBS (0) | GLS_BLEND_OPAQUE;
	texture_t		*turf = NULL;

	if (!fpa_land.on || !fpa_landpatch || !glprogs.fpa_land[0])
		return;
	if (room < pw * ph)
		sent = (float (*)[4]) realloc (sent, (room = pw * ph) * sizeof (*sent));
	for (y = 0; y < ph; y++)
		for (x = 0; x < pw; x++)
		{
			float	*p = fpa_landpatch[y * pw + x];
			vec3_t	lo = {fpa_land.org[0] + x * FPA_LAND_PATCH * FPA_LAND_CELL, fpa_land.org[1] + y * FPA_LAND_PATCH * FPA_LAND_CELL, p[0] - 1.f};
			vec3_t	hi = {lo[0] + FPA_LAND_PATCH * FPA_LAND_CELL, lo[1] + FPA_LAND_PATCH * FPA_LAND_CELL, p[1] + 1.f};
			if (R_CullBox (lo, hi))
				continue;
			sent[n][0] = x * FPA_LAND_PATCH;
			sent[n][1] = y * FPA_LAND_PATCH;
			n++;
		}
	if (!n)
		return;
	for (i = 0; i < cl.worldmodel->numtextures; i++)
		if (cl.worldmodel->textures[i] && !strcmp (cl.worldmodel->textures[i]->name, "pasture"))
			turf = cl.worldmodel->textures[i];

	GL_BeginGroup ("fpa land");
	GL_UseProgram (pass == 0 ? glprogs.fpa_landdepth : pass == 1 ? glprogs.fpa_landfind : glprogs.fpa_land[FPA_SpotsOn () ? 1 : 0]);
	if (pass == 1)
		state |= GLS_NO_ZWRITE;
	GL_SetState (state);
	GL_Bind (GL_TEXTURE0, turf ? turf->gltexture : greytexture);
	GL_Bind (GL_TEXTURE2, greytexture);
	FPA_LandBind ();
	if (fpa_watertexture)
		GL_BindNative (GL_TEXTURE26, GL_TEXTURE_2D, fpa_watertexture);
	FPA_DrawPatches (sent, n, 1);
	GL_EndGroup ();
}
