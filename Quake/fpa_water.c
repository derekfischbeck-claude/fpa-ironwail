/*
fpa_water.c: First-Person Angband: water on the land (fpa_water.h; DESIGN.md "Water that
flows"). It runs downhill from corner to corner, never more nor less of it than springs, rain
and the ground water give and the ground and the way out take: so a ditch dug from the pond
fills, and earth thrown into it stops it.

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.
*/

#include "quakedef.h"
#include "fpa.h"
#include "fpa_land.h"
#include "fpa_water.h"

#define WATER_STEP		(1.f / 30.f)
#define WATER_WET		0.05f		// units: less is only damp
#define WATER_LIT		360			// corners each way whose light is kept where the land follows the player: more than its window has, and whole patches
#define WATER_GRAVITY	275.f		// units a second a second
#define WATER_ROUGH		0.0746f		// Manning's friction, a weedy, stony bed (n 0.05), for units

typedef struct { float at[2], r, flow, level; } spring_t;	// flow cubic units a second; 0: a way out, down to level

static struct
{
	qboolean	on;
	int			w, h;				// corners
	float		*rock;				// how high a stone that lies there stands over the land: it is its bed (FPA_WaterStones)
	float		*d, *qx, *qy;		// depth; what runs to the next corner east, north, square units a second
	float		(*show)[4];			// as drawn: surface, depth, speed east and north
	float		(*calm)[4];			// its surface and depth without the waves, and the snow heaped up there (fpa_land.snow): what the lying snow is shaped by
	float		calmed;				// seconds since that was last brought on
	byte		*home;				// wet as the map was made: its bed holds water
	int			(*row)[2];			// each row's first and last wet corner
	float		(*rest)[3];			// where the land follows the player: its level left alone (FPA_NO_LAND: none), how it runs then
	float		*stir;				// and for how long still each tile of it is worked out, seconds
	int			stirred[4], shown;	// the corners that were, first x, y, last x, y; as drawn, they follow so many steps more
	qboolean	whole;				// all of it goes to the card
	spring_t	spring[8];
	int			springs;
	double		time;
	float		slow;				// seconds since the rain and the soaking were last counted
	float		rain, table;
} fpa_water;

GLuint			fpa_watertexture;
static GLuint	fpa_calmtexture;
static GLuint	fpa_mirrortexture[2];	// what stands in it, for one pixel of MIRROR_EVERY each way: this frame's and the last's, turn about
static int		fpa_mirrornow;
#define MIRROR_EVERY	(vid.height >= 1200 ? 3 : 2)
static int		fpa_wateronw, fpa_wateronh;

#define RIP_N		128
#define RIP_CELL	2.f
#define RIP_STEP	(1.f / 60.f)
#define RIP_SPEED	28.f		// units a second: a meter

static struct
{	// the ripples round the player (FPA_RippleStep)
	float		h[RIP_N][RIP_N], v[RIP_N][RIP_N], body[RIP_N][RIP_N], foam[RIP_N][RIP_N];
	byte		wet[RIP_N][RIP_N];
	float		org[2], run[2];		// its first cell; how the water there runs
	float		at[2], vel[2], legs[2][2];	// the body: where, how fast; its legs from there
	float		foot, draft, walked, wobble;
	double		time, seen;
	qboolean	live;
	int			steps;
} fpa_rip;

static void FPA_WaterRow (int y)
{
	int		x, *r = fpa_water.row[y];
	float	*d = fpa_water.d + y * fpa_water.w;

	r[0] = fpa_water.w;
	r[1] = -1;
	for (x = 0; x < fpa_water.w; x++)
		if (d[x] > 0.f)
		{
			r[0] = q_min (r[0], x);
			r[1] = x;
		}
}

/*
=============
FPA_WaterFace

How much runs across a square unit's width between two corners, after dt more: pushed by the
surface's slope, held back by the bed (Bates, Horritt and Fewtrell 2010, the simple inertial
form of the shallow water equations: it stays steady at long steps)
=============
*/
static float FPA_WaterFace (float q, float za, float da, float zb, float db, float dt)
{
	float	a = za + da, b = zb + db, hf = q_max (a, b) - q_max (za, zb), most;

	if (hf < 0.02f || (a > b ? da : db) < 0.02f)
		return 0.f;
	q = (q - WATER_GRAVITY * hf * dt * (b - a) / FPA_LAND_CELL) / (1.f + dt * WATER_ROUGH * fabsf (q) / (hf * hf * cbrtf (hf)));
	most = hf * sqrtf (WATER_GRAVITY * hf);
	return CLAMP (-most, q, most);
}

static void FPA_WaterRound (void);

static void FPA_WaterStep (float dt)
{
	int		x, y, i, k, w = fpa_water.w, h = fpa_water.h;
	float	*d = fpa_water.d, *qx = fpa_water.qx, *qy = fpa_water.qy, (*v)[4] = fpa_land.v, *r = fpa_water.rock, k1 = dt / FPA_LAND_CELL;
	static int	(*span)[2], room;

	if (room < h)
		span = (int (*)[2]) realloc (span, (room = h) * sizeof (*span));
	for (y = 0; y < h; y++)
	{	// where water is or may come to
		span[y][0] = w;
		span[y][1] = -1;
		for (k = q_max (y - 1, 0); k <= q_min (y + 1, h - 1); k++)
			if (fpa_water.row[k][1] >= 0)
			{
				span[y][0] = q_min (span[y][0], q_max (fpa_water.row[k][0] - 1, 0));
				span[y][1] = q_max (span[y][1], q_min (fpa_water.row[k][1] + 1, w - 1));
			}
	}
	for (y = 0; y < h; y++)
		for (x = span[y][0], i = y * w + x; x <= span[y][1]; x++, i++)
		{
			if (x < w - 1)
				qx[i] = d[i] > 0.f || d[i + 1] > 0.f ? FPA_WaterFace (qx[i], v[i][0] + r[i], d[i], v[i + 1][0] + r[i + 1], d[i + 1], dt) : 0.f;
			if (y < h - 1)
				qy[i] = d[i] > 0.f || d[i + w] > 0.f ? FPA_WaterFace (qy[i], v[i][0] + r[i], d[i], v[i + w][0] + r[i + w], d[i + w], dt) : 0.f;
		}
	FPA_WaterRound ();
	// no corner gives more than it has
	for (y = 0; y < h; y++)
		for (x = span[y][0], i = y * w + x; x <= span[y][1]; x++, i++)
		{
			float	out = q_max (qx[i], 0.f) + q_max (qy[i], 0.f) + (x ? q_max (-qx[i - 1], 0.f) : 0.f) + (y ? q_max (-qy[i - w], 0.f) : 0.f);
			if (out * k1 <= d[i] || out <= 0.f)
				continue;
			out = d[i] / (out * k1);
			if (qx[i] > 0.f) qx[i] *= out;
			if (qy[i] > 0.f) qy[i] *= out;
			if (x && qx[i - 1] < 0.f) qx[i - 1] *= out;
			if (y && qy[i - w] < 0.f) qy[i - w] *= out;
		}
	for (y = 0; y < h; y++)
		for (x = span[y][0], i = y * w + x; x <= span[y][1]; x++, i++)
		{
			d[i] += k1 * ((x ? qx[i - 1] : 0.f) - qx[i] + (y ? qy[i - w] : 0.f) - qy[i]);
			if (d[i] < 1e-4f)
				d[i] = 0.f;
		}
	for (k = 0; k < fpa_water.springs; k++)
	{
		spring_t	*s = &fpa_water.spring[k];
		int			x0 = q_max ((int) ceilf ((s->at[0] - s->r - fpa_land.org[0]) / FPA_LAND_CELL), 0), x1 = q_min ((int) ((s->at[0] + s->r - fpa_land.org[0]) / FPA_LAND_CELL), w - 1);
		int			y0 = q_max ((int) ceilf ((s->at[1] - s->r - fpa_land.org[1]) / FPA_LAND_CELL), 0), y1 = q_min ((int) ((s->at[1] + s->r - fpa_land.org[1]) / FPA_LAND_CELL), h - 1);
		int			pass, n = 0;
		for (pass = 0; pass < 2; pass++)
			for (y = y0; y <= y1; y++)
				for (x = x0; x <= x1; x++)
				{
					i = y * w + x;
					if (!s->flow)
						d[i] = q_min (d[i], q_max (s->level - v[i][0] - r[i], 0.f));
					else if (v[i][0] + r[i] < s->level)
					{
						if (!pass)
							n++;
						else
							d[i] += s->flow * dt / (n * FPA_LAND_CELL * FPA_LAND_CELL);
					}
				}
		for (y = y0; y <= y1; y++)
			span[y][0] = q_min (span[y][0], span[y][1] = q_max (span[y][1], 0));
	}
	for (y = 0; y < h; y++)
		if (span[y][1] >= 0)
			FPA_WaterRow (y);
}

/*
=============
FPA_WaterStir

The same on land that follows the player, where a lake may fill all of it: water left alone lies as
the map has it, or runs as its river does, and costs nothing. Only where something moved it (a body
in it, a hole dug by it) is it worked out, tiles of STIR_N corners, on to their neighbors as far as
it goes; and it comes to rest again as the map has it. True if any was.
=============
*/
#define STIR_N		16
#define STIR_ACROSS(n)	(((n) + STIR_N - 1) / STIR_N)
#define STIR_MOST	49			// tiles at a time

void FPA_WaterStirs (int x0, int y0, int x1, int y1)
{
	int		x, y, tw = STIR_ACROSS (fpa_water.w);

	if (!fpa_water.stir)
		return;
	for (y = q_max (y0, 0) / STIR_N; y <= q_min (y1, fpa_water.h - 1) / STIR_N; y++)
		for (x = q_max (x0, 0) / STIR_N; x <= q_min (x1, fpa_water.w - 1) / STIR_N; x++)
			fpa_water.stir[y * tw + x] = 1.f;
}

// what runs from a corner to the next (w 0 to the east, or the one w on), left alone
static float FPA_WaterRest (int i, int w)
{
	int		j = i + (w ? w : 1), k = w != 0;
	float	a, b;

	if (!fpa_water.home[i] || !fpa_water.home[j])
		return 0.f;
	a = q_max (fpa_water.rest[i][0] - fpa_land.v[i][0], 0.f);
	b = q_max (fpa_water.rest[j][0] - fpa_land.v[j][0], 0.f);
	return 0.5f * (a * fpa_water.rest[i][1 + k] + b * fpa_water.rest[j][1 + k]);
}

static qboolean FPA_WaterStir (float dt)
{
	int			list[STIR_MOST][4], n = 0, t, x, y, i, w = fpa_water.w, h = fpa_water.h, tw = STIR_ACROSS (w), th = STIR_ACROSS (h), *b = fpa_water.stirred;
	float		*d = fpa_water.d, *qx = fpa_water.qx, *qy = fpa_water.qy, (*v)[4] = fpa_land.v, k1 = dt / FPA_LAND_CELL;
	const float	still = 1.f - expf (-dt / 6.f), calm = 1.f - expf (-dt / 2.f);

	if (fpa_rip.draft >= 2.f)
	{
		x = (int) ((fpa_rip.at[0] - fpa_land.org[0]) / FPA_LAND_CELL);
		y = (int) ((fpa_rip.at[1] - fpa_land.org[1]) / FPA_LAND_CELL);
		FPA_WaterStirs (x - 5, y - 5, x + 5, y + 5);
	}
	for (t = 0; t < tw * th; t++)
		if (fpa_water.stir[t] > 0.f && n < STIR_MOST)
		{
			list[n][0] = t % tw * STIR_N; list[n][1] = t / tw * STIR_N;
			list[n][2] = q_min (list[n][0] + STIR_N, w) - 1; list[n][3] = q_min (list[n][1] + STIR_N, h) - 1;
			n++;
		}
	if (!n)
		return false;
	#define EACH_STIRRED	for (t = 0; t < n; t++) for (y = list[t][1]; y <= list[t][3]; y++) for (x = list[t][0], i = y * w + x; x <= list[t][2]; x++, i++)
	EACH_STIRRED
	{
		if (x < w - 1)
			qx[i] = d[i] > 0.f || d[i + 1] > 0.f ? FPA_WaterFace (qx[i], v[i][0], d[i], v[i + 1][0], d[i + 1], dt) : 0.f;
		if (y < h - 1)
			qy[i] = d[i] > 0.f || d[i + w] > 0.f ? FPA_WaterFace (qy[i], v[i][0], d[i], v[i + w][0], d[i + w], dt) : 0.f;
		if (fpa_water.home[i])
		{
			if (x < w - 1 && fpa_water.home[i + 1])
				qx[i] += (FPA_WaterRest (i, 0) - qx[i]) * calm;
			if (y < h - 1 && fpa_water.home[i + w])
				qy[i] += (FPA_WaterRest (i, w) - qy[i]) * calm;
		}
	}
	FPA_WaterRound ();
	EACH_STIRRED
	{	// no corner gives more than it has
		float	out = q_max (qx[i], 0.f) + q_max (qy[i], 0.f) + (x ? q_max (-qx[i - 1], 0.f) : 0.f) + (y ? q_max (-qy[i - w], 0.f) : 0.f);
		if (out * k1 <= d[i] || out <= 0.f)
			continue;
		out = d[i] / (out * k1);
		if (qx[i] > 0.f) qx[i] *= out;
		if (qy[i] > 0.f) qy[i] *= out;
		if (x && qx[i - 1] < 0.f) qx[i - 1] *= out;
		if (y && qy[i - w] < 0.f) qy[i - w] *= out;
	}
	b[0] = w; b[1] = h; b[2] = b[3] = -1;
	for (t = 0; t < n; t++)
	{
		float	most = 0.f, *left = &fpa_water.stir[list[t][1] / STIR_N * tw + list[t][0] / STIR_N];
		for (y = list[t][1]; y <= list[t][3]; y++)
			for (x = list[t][0], i = y * w + x; x <= list[t][2]; x++, i++)
			{
				float	off;
				d[i] += k1 * ((x ? qx[i - 1] : 0.f) - qx[i] + (y ? qy[i - w] : 0.f) - qy[i]);
				if (d[i] < 1e-4f)
					d[i] = 0.f;
				if (fpa_water.home[i])
				{
					off = q_max (fpa_water.rest[i][0] - v[i][0], 0.f) - d[i];
					d[i] += off * still;
				}
				else	// on dry land: as long as it runs
					off = d[i] > WATER_WET ? (fabsf (qx[i]) + fabsf (qy[i])) * 0.1f : 0.f;
				most = q_max (most, fabsf (off));
			}
		if (most > 0.15f)
			FPA_WaterStirs (list[t][0] - 1, list[t][1] - 1, list[t][2] + 1, list[t][3] + 1);
		else if (most > 0.04f)
			*left = q_max (*left, 0.3f);
		*left -= dt;
		if (*left <= 0.f)
			for (*left = 0.f, y = list[t][1]; y <= list[t][3]; y++)
				for (x = list[t][0], i = y * w + x; x <= list[t][2]; x++, i++)
				{	// at rest
					if (fpa_water.home[i])
						d[i] = q_max (fpa_water.rest[i][0] - v[i][0], 0.f);
					qx[i] = x < w - 1 ? FPA_WaterRest (i, 0) : 0.f;
					qy[i] = y < h - 1 ? FPA_WaterRest (i, w) : 0.f;
				}
		b[0] = q_min (b[0], list[t][0] - 2); b[1] = q_min (b[1], list[t][1] - 2);
		b[2] = q_max (b[2], list[t][2] + 2); b[3] = q_max (b[3], list[t][3] + 2);
	}
	b[0] = q_max (b[0], 0); b[1] = q_max (b[1], 0);
	b[2] = q_min (b[2], w - 1); b[3] = q_min (b[3], h - 1);
	return true;
}

/*
=============
FPA_WaterSlow

What rain, the ground water and the ground do to it, a second at a time. Rain runs together in
what was dug, if it falls faster than the ground drinks (above 0.4 of the hardest); a hole deeper than the ground water stands fills from below, fast beside a lake or
river and through gravel and sand; and what lies on ground that was dry soaks away.
=============
*/
static void FPA_WaterSlow (float t)
{
	static float	told;
	float	most[3] = {0.f, 0.f, 0.f};
	int		x, y, i;

	for (y = 1, i = fpa_water.w; y < fpa_water.h - 1; y++)
	{
		qboolean	any = fpa_water.row[y][1] >= 0;
		for (x = 0; x < fpa_water.w; x++, i++)
		{
			float	*v = fpa_land.v[i], *d = &fpa_water.d[i], deep = v[3] - v[0], under, fast = 0.f;
			if (*d > 0.f && !fpa_water.home[i])
				*d = q_max (*d - t * (*d < 0.25f && fpa_water.rain < 0.4f ? 0.03f : 0.002f), 0.f);
			fpa_water.calm[i][3] = -90.f;
			if (deep < 1.f || fpa_water.home[i])
				continue;
			*d += t * fpa_water.rain * 0.0056f * q_min (deep / 8.f, 1.f);
			under = 75.f - 45.f * fpa_water.table;		// 1.1 to 2.7 m down
			if (fpa_land.follows)
			{
				under = FPA_FarSoak (fpa_land.org[0] + x * FPA_LAND_CELL, fpa_land.org[1] + y * FPA_LAND_CELL, v[3], under, &fast);
				fast *= fast * (0.4f + 0.6f * q_max (fpa_land.mat[i][FPA_SAND], fpa_land.mat[i][FPA_STONY]) / 255.f);
			}
			else
				under = v[3] - under;
			fpa_water.calm[i][3] = under - v[0];	// (the earth over it is wet: gl_shaders.h)
			if (deep > most[0])
				most[0] = deep, most[1] = v[3] - under, most[2] = *d;
			under -= v[0] + *d;
			if (under > 0.f)
				*d += q_min (under, t * q_min (under * (0.02f + 0.4f * fast), 0.06f + 1.8f * fast));
			any = any || *d > 0.f;
			if (fpa_water.stir && *d > 0.f)
				FPA_WaterStirs (x, y, x, y);
		}
		if (any)
			FPA_WaterRow (y);
	}
	if (most[0] > 0.f && (told += t) > 2.f)
	{
		Con_DPrintf2 ("FPA: a hole %.1f deep, ground water %.1f down, %.2f of water in it, rain %.2f\n", most[0], most[1], most[2], fpa_water.rain);
		told = 0.f;
	}
}

/*
=============
FPA_WaterLoad

"FPW1", how many springs, each its place, reach, flow and level (floats), then how deep the
water stands at every corner. It is let run a while, till the streams have settled in their beds.
=============
*/
void FPA_WaterLoad (const byte *file, int size)
{
	int		i, n = (fpa_land.w + 1) * (fpa_land.h + 1);
	double	t = Sys_DoubleTime ();

	free (fpa_water.d);
	free (fpa_water.rock);
	free (fpa_water.qx);
	free (fpa_water.qy);
	free (fpa_water.show);
	free (fpa_water.calm);
	free (fpa_water.home);
	free (fpa_water.row);
	free (fpa_water.rest);
	free (fpa_water.stir);
	memset (&fpa_water, 0, sizeof (fpa_water));
	if (!fpa_land.on)
		return;
	fpa_water.on = true;
	fpa_water.w = fpa_land.w + 1;
	fpa_water.h = fpa_land.h + 1;
	fpa_water.d = (float *) calloc (n, sizeof (float));
	fpa_water.rock = (float *) calloc (n, sizeof (float));
	fpa_water.qx = (float *) calloc (n, sizeof (float));
	fpa_water.qy = (float *) calloc (n, sizeof (float));
	fpa_water.home = (byte *) calloc (n, 1);
	fpa_water.show = (float (*)[4]) calloc (n, sizeof (*fpa_water.show));
	fpa_water.calm = (float (*)[4]) calloc (n, sizeof (*fpa_water.calm));
	fpa_water.calmed = -1.f;		// (none yet)
	fpa_water.row = (int (*)[2]) malloc (fpa_water.h * sizeof (*fpa_water.row));
	fpa_water.time = -1.0;
	if (fpa_land.follows)
	{
		fpa_water.rest = (float (*)[3]) calloc (n, sizeof (*fpa_water.rest));
		fpa_water.stir = (float *) calloc (STIR_ACROSS (fpa_water.w) * STIR_ACROSS (fpa_water.h), sizeof (float));
	}
	if (size >= 8 && !memcmp (file, "FPW1", 4))
	{
		memcpy (&fpa_water.springs, file + 4, 4);
		if (fpa_water.springs < 0 || fpa_water.springs > (int) countof (fpa_water.spring) || size < 8 + fpa_water.springs * (int) sizeof (spring_t) + n * 4)
			fpa_water.springs = 0;
		else
		{
			memcpy (fpa_water.spring, file + 8, fpa_water.springs * sizeof (spring_t));
			memcpy (fpa_water.d, file + 8 + fpa_water.springs * sizeof (spring_t), n * 4);
		}
	}
	for (i = 0; i < fpa_water.h; i++)
		FPA_WaterRow (i);
	for (i = 0; i < 1500 && fpa_water.springs; i++)
		FPA_WaterStep (WATER_STEP);
	for (i = 0; i < n; i++)
		fpa_water.home[i] = fpa_water.d[i] > 0.f;
	Con_DPrintf ("FPA: water settled, %.0f ms\n", (Sys_DoubleTime () - t) * 1000.0);
}

void FPA_WaterShift (int dx, int dy)
{
	int		w = fpa_water.w, h = fpa_water.h, tw = STIR_ACROSS (w), th = STIR_ACROSS (h), x, y;
	float	*was = (float *) malloc (tw * th * sizeof (float));

	FPA_LandShift (fpa_water.d, sizeof (float), w, h, dx, dy);
	FPA_LandShift (fpa_water.qx, sizeof (float), w, h, dx, dy);
	FPA_LandShift (fpa_water.qy, sizeof (float), w, h, dx, dy);
	FPA_LandShift (fpa_water.home, 1, w, h, dx, dy);
	FPA_LandShift (fpa_water.show, sizeof (*fpa_water.show), w, h, dx, dy);
	FPA_LandShift (fpa_water.calm, sizeof (*fpa_water.calm), w, h, dx, dy);
	FPA_LandShift (fpa_water.rest, sizeof (*fpa_water.rest), w, h, dx, dy);
	memcpy (was, fpa_water.stir, tw * th * sizeof (float));
	for (y = 0; y < th; y++)	// (it moves by whole tiles)
		for (x = 0; x < tw; x++)
		{
			int		xx = x + dx / STIR_N, yy = y + dy / STIR_N;
			fpa_water.stir[y * tw + x] = xx < 0 || yy < 0 || xx >= tw || yy >= th ? 0.f : was[yy * tw + xx];
		}
	free (was);
	fpa_water.shown = 0;
}

static void FPA_WaterShow (int bx0, int by0, int bx1, int by1, qboolean now);

void FPA_WaterFill (int x0, int y0, int x1, int y1)
{
	int		x, y, i, k, w = fpa_water.w, h = fpa_water.h;

	for (y = y0; y <= y1; y++)
		for (x = x0, i = y * w + x; x <= x1; x++, i++)
		{
			float	z = fpa_land.v[i][3], *s = fpa_water.rest[i];
			s[0] = FPA_FarRun (fpa_land.org[0] + x * FPA_LAND_CELL, fpa_land.org[1] + y * FPA_LAND_CELL, z, s + 1);
			fpa_water.home[i] = s[0] > z;
			fpa_water.d[i] = q_max (s[0] - z, 0.f);
			fpa_water.show[i][1] = 0.f;
		}
	for (y = q_max (y0 - 1, 0); y <= y1; y++)
		for (x = q_max (x0 - 1, 0), i = y * w + x; x <= x1; x++, i++)
		{
			fpa_water.qx[i] = x < w - 1 ? FPA_WaterRest (i, 0) : 0.f;
			fpa_water.qy[i] = y < h - 1 ? FPA_WaterRest (i, w) : 0.f;
		}
	FPA_WaterShow (q_max (x0 - 1, 0), q_max (y0 - 1, 0), q_min (x1 + 1, w - 1), q_min (y1 + 1, h - 1), true);
	for (y = y0; y <= y1; y++)
		for (x = x0, i = y * w + x; x <= x1; x++, i++)
			for (k = 0; k < 2; k++)
				fpa_water.calm[i][k] = fpa_water.show[i][k];
	fpa_water.whole = true;
}

float FPA_WaterIn (int i)
{
	return fpa_water.d[i];
}

void FPA_WaterPut (int i, float deep)
{
	int		x = i % fpa_water.w, y = i / fpa_water.w;

	fpa_water.d[i] = fpa_water.home[i] ? q_max (fpa_water.rest[i][0] - fpa_land.v[i][0], 0.f) : deep;
	fpa_water.show[i][1] = fpa_water.d[i];
	FPA_WaterStirs (x, y, x, y);
}

/*
=============
FPA_WaterStones

The stones that lie on the land are in its way: it runs round them, piles up before them, falls over
the low ones. Once, when they are there (fpa_link.c FPA_StonesLoad)
=============
*/
void FPA_WaterStones (void)
{
	int		x, y, i, n = 0;
	double	t = Sys_DoubleTime ();

	if (!fpa_water.on || !fpa_water.springs)
		return;
	for (y = 0, i = 0; y < fpa_water.h; y++)
	{
		float	at = fpa_land.org[1] + y * FPA_LAND_CELL;
		FPA_StonesNear (-1e6f, at - 1.f, 1e6f, at + 1.f);
		for (x = 0; x < fpa_water.w; x++, i++)
		{
			float	up = 0.f;
			if (fpa_water.row[y][1] >= 0 && x >= fpa_water.row[y][0] - 1 && x <= fpa_water.row[y][1] + 1)
				up = q_max (0.f, FPA_StoneZ (fpa_land.org[0] + x * FPA_LAND_CELL, at) - fpa_land.v[i][0]);
			fpa_water.rock[i] = up;
			fpa_water.d[i] = q_max (0.f, fpa_water.d[i] - up);
			n += up > 0.f;
		}
	}
	for (i = 0; i < 900 && n; i++)
		FPA_WaterStep (WATER_STEP);
	Con_DPrintf ("FPA: stones in the water on %d corners, %.0f ms\n", n, (Sys_DoubleTime () - t) * 1000.0);
}

/*
=============
FPA_WaterShow

As drawn: eased, so a wave a square wide isn't a jerk; and past its edge the surface goes on
level under the bank, so it meets the land where it should and not at a square's corner. The
corners from bx0, by0 to bx1, by1; now: not eased
=============
*/
#define WATER_LIES(i)	(fpa_water.show[i][1] > (fpa_water.rock[i] > 0.f ? 1.5f : 0.f))		// (a film on a stone's top is only wet stone)

static void FPA_WaterShow (int bx0, int by0, int bx1, int by1, qboolean now)
{
	int		x, y, i, j, k, w = fpa_water.w, h = fpa_water.h, x0 = w, x1 = -1, y0 = h, y1 = -1;

	for (y = by0; y <= by1; y++)
		for (x = bx0, i = y * w + x; x <= bx1; x++, i++)
		{
			float	*s = fpa_water.show[i], d = fpa_water.d[i], hf = q_max (d, 1.f);	// speed is what runs over how deep
			if (d <= 0.f && s[1] <= 0.f)
				continue;
			s[1] += (d - s[1]) * (now ? 1.f : 0.35f);
			if (s[1] < WATER_WET && d < WATER_WET)
				s[1] = 0.f;
			s[2] += (((x ? fpa_water.qx[i - 1] : 0.f) + fpa_water.qx[i]) * 0.5f / hf - s[2]) * (now ? 1.f : 0.2f);
			s[3] += (((y ? fpa_water.qy[i - w] : 0.f) + fpa_water.qy[i]) * 0.5f / hf - s[3]) * (now ? 1.f : 0.2f);
			x0 = q_min (x0, x); x1 = q_max (x1, x);
			y0 = q_min (y0, y); y1 = q_max (y1, y);
		}
	for (y = by0; y <= by1; y++)
		for (x = bx0, i = y * w + x; x <= bx1; x++, i++)
		{
			float	*s = fpa_water.show[i], z = fpa_land.v[i][0] + fpa_water.rock[i], sum = 0.f;
			int		n = 0;
			if (WATER_LIES (i) && fpa_water.rock[i] <= 0.f)
			{
				s[0] = z + s[1];
				continue;
			}
			s[0] = fpa_land.v[i][0] - 3.f;
			if (x < x0 - 1 || x > x1 + 1 || y < y0 - 1 || y > y1 + 1)
				continue;
			for (k = 0; k < 9; k++)
			{
				int		xx = x + k % 3 - 1, yy = y + k / 3 - 1;
				if (xx < 0 || yy < 0 || xx >= w || yy >= h)
					continue;
				j = yy * w + xx;
				if (WATER_LIES (j))
				{
					sum += fpa_land.v[j][0] + fpa_water.rock[j] + fpa_water.show[j][1];
					n++;
				}
			}
			if (n)		// (at a stone it stands level: the stone's own shape makes the line)
				s[0] = fpa_water.rock[i] > 0.f ? sum / n : q_min (sum / n, z - 0.02f);
		}
}

/*
=============
FPA_WaterCalm

The bank's snow is cut back where the water stands, not where a wave happens to be (user,
2026-12-26: "the whole shore still moves up and down with water"): so its level here follows
the water over some 20 seconds. Where no water is near, at once.
=============
*/
#define WATER_CALM_EVERY	0.25f	// seconds
#define WATER_CALM			20.f

static void FPA_WaterCalm (qboolean whole)
{
	int		i, k, n = fpa_water.w * fpa_water.h;

	for (i = 0; i < n; i++)
	{
		const float	*s = fpa_water.show[i];
		float		*c = fpa_water.calm[i], by = whole || (s[1] <= 0.f && c[1] < 0.01f && s[0] < fpa_land.v[i][0] - 2.9f) ? 1.f : fpa_water.calmed / WATER_CALM;
		for (k = 0; k < 2; k++)
			c[k] += (s[k] - c[k]) * by;
		c[2] = fpa_land.snow[i];
	}
	fpa_water.calmed = 0.f;
	if (!fpa_calmtexture)
		glGenTextures (1, &fpa_calmtexture);
	GL_BindNative (GL_TEXTURE31, GL_TEXTURE_2D, fpa_calmtexture);
	if (whole)
	{
		glTexImage2D (GL_TEXTURE_2D, 0, GL_RGBA16F, fpa_water.w, fpa_water.h, 0, GL_RGBA, GL_FLOAT, fpa_water.calm);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	}
	else
		glTexSubImage2D (GL_TEXTURE_2D, 0, 0, 0, fpa_water.w, fpa_water.h, GL_RGBA, GL_FLOAT, fpa_water.calm);
}

/*
=============
Ripples (user, 2026-12-25: "splashes, ripples, etc. If i go in the moving water and stop the water
will collide with my legs/body in a realistic way")

A field of small waves round the player, two units a cell, by the wave equation, laid over the
water's own surface where it is drawn. It drifts with the stream, so one who stands still in
running water moves through it: a body shoves the water it comes into up and lets it down behind,
and rings, a bow wave and a wake follow of themselves. The big water's part of it, piling up
before a body and going round it, is FPA_WaterRound's.
=============
*/

float FPA_WaterDeep (float x, float y, float *run)
{
	int		ix, iy, k;
	float	deep = 0.f;

	if (run)
		run[0] = run[1] = 0.f;
	x = (x - fpa_land.org[0]) / FPA_LAND_CELL;
	y = (y - fpa_land.org[1]) / FPA_LAND_CELL;
	if (x < 0.f || y < 0.f || x >= fpa_water.w - 1 || y >= fpa_water.h - 1)
		return 0.f;
	ix = (int) x;
	iy = (int) y;
	for (k = 0; k < 4; k++)
	{
		float	*s = fpa_water.show[(iy + (k >> 1)) * fpa_water.w + ix + (k & 1)];
		float	share = ((k & 1) ? x - ix : ix + 1 - x) * ((k >> 1) ? y - iy : iy + 1 - y);
		deep += share * s[1];
		if (run)
		{
			run[0] += share * s[2];
			run[1] += share * s[3];
		}
	}
	return deep;
}

// shoves the water up by that much, all told about the area of a hand's breadth round
static void FPA_Ripple (float x, float y, float r, float up, float foam)
{
	int		i, j, x0, x1, y0, y1;

	if (!fpa_rip.live)
		return;
	x = (x - fpa_rip.org[0]) / RIP_CELL;
	y = (y - fpa_rip.org[1]) / RIP_CELL;
	r /= RIP_CELL;
	x0 = q_max ((int) (x - r), 1); x1 = q_min ((int) (x + r) + 1, RIP_N - 2);
	y0 = q_max ((int) (y - r), 1); y1 = q_min ((int) (y + r) + 1, RIP_N - 2);
	for (j = y0; j <= y1; j++)
		for (i = x0; i <= x1; i++)
		{
			float	d = 1.f - ((i - x) * (i - x) + (j - y) * (j - y)) / (r * r);
			if (d <= 0.f || !fpa_rip.wet[j][i])
				continue;
			fpa_rip.h[j][i] = CLAMP (-3.f, fpa_rip.h[j][i] + up * d * d, 3.f);
			fpa_rip.foam[j][i] = q_min (fpa_rip.foam[j][i] + foam * d, 1.f);
		}
}

static void FPA_RippleMove (float *a, int size, int dx, int dy)
{	// the field's cells dx, dy on
	int		x, y;
	byte	*old = (byte *) malloc (RIP_N * RIP_N * size), *to = (byte *) a;

	memcpy (old, a, RIP_N * RIP_N * size);
	for (y = 0; y < RIP_N; y++)
		for (x = 0; x < RIP_N; x++)
		{
			int		xx = x + dx, yy = y + dy;
			if (xx < 0 || yy < 0 || xx >= RIP_N || yy >= RIP_N)
				memset (to + (y * RIP_N + x) * size, 0, size);
			else
				memcpy (to + (y * RIP_N + x) * size, old + (yy * RIP_N + xx) * size, size);
		}
	free (old);
}

static void FPA_RippleStep (float dt)
{
	static float	now[RIP_N][RIP_N];
	int				i, j, k, dx, dy;
	float			c = RIP_SPEED * RIP_SPEED / (RIP_CELL * RIP_CELL) * dt, most = 0.f, rush, side[2], to[2];
	float			half = RIP_N * RIP_CELL * 0.5f;

	for (i = 0; i < 2; i++)
	{
		fpa_rip.org[i] += fpa_rip.run[i] * dt;
		fpa_rip.at[i] += fpa_rip.vel[i] * dt;
		to[i] = fpa_rip.at[i] - fpa_rip.org[i] - half;
	}
	dx = fabsf (to[0]) > 32.f ? (int) (to[0] / RIP_CELL) : 0;
	dy = fabsf (to[1]) > 32.f ? (int) (to[1] / RIP_CELL) : 0;
	if (dx || dy)
	{
		FPA_RippleMove (fpa_rip.h[0], sizeof (float), dx, dy);
		FPA_RippleMove (fpa_rip.v[0], sizeof (float), dx, dy);
		FPA_RippleMove (fpa_rip.body[0], sizeof (float), dx, dy);
		FPA_RippleMove (fpa_rip.foam[0], sizeof (float), dx, dy);
		fpa_rip.org[0] += dx * RIP_CELL;
		fpa_rip.org[1] += dy * RIP_CELL;
	}
	if (dx || dy || fpa_rip.steps++ % 4 == 0)
		for (j = 0; j < RIP_N; j++)
			for (i = 0; i < RIP_N; i++)
				fpa_rip.wet[j][i] = FPA_WaterDeep (fpa_rip.org[0] + i * RIP_CELL, fpa_rip.org[1] + j * RIP_CELL, NULL) > 0.3f;
	// what the body fills: two legs, and from the hips up all of it
	memset (now, 0, sizeof (now));
	rush = sqrtf ((fpa_rip.run[0] - fpa_rip.vel[0]) * (fpa_rip.run[0] - fpa_rip.vel[0]) + (fpa_rip.run[1] - fpa_rip.vel[1]) * (fpa_rip.run[1] - fpa_rip.vel[1]));
	side[0] = rush > 1.f ? -(fpa_rip.run[1] - fpa_rip.vel[1]) / rush : 0.f;
	side[1] = rush > 1.f ? (fpa_rip.run[0] - fpa_rip.vel[0]) / rush : 0.f;
	fpa_rip.wobble += rush > 6.f ? dt * 2.f * M_PI * 0.2f * rush / 10.f : 0.f;	// the eddies let go to left and right by turns (Strouhal's 0.2)
	if (fpa_rip.draft > 0.f)
		for (k = 0; k < 3; k++)
		{
			float	r = k < 2 ? 4.5f : 11.f, amount = CLAMP (0.f, k < 2 ? fpa_rip.draft / 10.f : (fpa_rip.draft - 24.f) / 14.f, 1.f), w = sin (fpa_rip.wobble) * 1.5f;
			float	x = (fpa_rip.at[0] + (k < 2 ? fpa_rip.legs[k][0] : 0.f) + side[0] * w - fpa_rip.org[0]) / RIP_CELL;
			float	y = (fpa_rip.at[1] + (k < 2 ? fpa_rip.legs[k][1] : 0.f) + side[1] * w - fpa_rip.org[1]) / RIP_CELL;
			if (fpa_rip.draft > 56.f)	// it closes over the head
				amount *= CLAMP (0.f, 1.f - (fpa_rip.draft - 56.f) / 10.f, 1.f);
			r /= RIP_CELL;
			for (j = q_max ((int) (y - r), 1); j <= q_min ((int) (y + r) + 1, RIP_N - 2); j++)
				for (i = q_max ((int) (x - r), 1); i <= q_min ((int) (x + r) + 1, RIP_N - 2); i++)
				{
					float	d = 1.f - ((i - x) * (i - x) + (j - y) * (j - y)) / (r * r);
					if (d > 0.f)
						now[j][i] = q_max (now[j][i], amount * q_min (d * 2.f, 1.f) * 2.f);
				}
		}
	for (j = 1; j < RIP_N - 1; j++)
		for (i = 1; i < RIP_N - 1; i++)
		{
			float	d = now[j][i] - fpa_rip.body[j][i];
			fpa_rip.h[j][i] = CLAMP (-3.f, fpa_rip.h[j][i] + d, 3.f);
			if (d < 0.f && rush > 14.f)	// where the water falls in behind it, it breaks
				fpa_rip.foam[j][i] = q_min (fpa_rip.foam[j][i] - d * (rush - 14.f) / 40.f, 1.f);
			fpa_rip.body[j][i] = now[j][i];
		}
	for (j = 1; j < RIP_N - 1; j++)
		for (i = 1; i < RIP_N - 1; i++)
		{
			float	h = fpa_rip.h[j][i], *v = &fpa_rip.v[j][i];
			byte	*w = &fpa_rip.wet[j][i];
			if (!w[0])
			{
				*v = 0.f;
				continue;
			}
			*v += c * ((w[1] ? fpa_rip.h[j][i + 1] : h) + (w[-1] ? fpa_rip.h[j][i - 1] : h) + (w[RIP_N] ? fpa_rip.h[j + 1][i] : h) + (w[-RIP_N] ? fpa_rip.h[j - 1][i] : h) - 4.f * h);
		}
	for (j = 0; j < RIP_N; j++)
	{
		int		edge = q_min (j, RIP_N - 1 - j);
		for (i = 0; i < RIP_N; i++)
		{
			int		e = q_min (edge, q_min (i, RIP_N - 1 - i));
			float	*h = &fpa_rip.h[j][i], keep = e < 10 ? 0.7f + 0.03f * e : 1.f;
			fpa_rip.v[j][i] *= (1.f - 1.1f * dt) * keep;
			*h = fpa_rip.wet[j][i] ? CLAMP (-3.f, (*h + fpa_rip.v[j][i] * dt) * keep * (1.f - 0.5f * dt), 3.f) : 0.f;
			fpa_rip.foam[j][i] = fpa_rip.foam[j][i] < 0.01f ? 0.f : fpa_rip.foam[j][i] * (1.f - 1.4f * dt);
			most = q_max (most, q_max (fabsf (*h), fpa_rip.foam[j][i]));
		}
	}
	if (most < 0.01f && fpa_rip.draft <= 0.f)
		fpa_rip.live = false;
}

static void FPA_RippleStart (float x, float y)
{
	int		i, j;

	if (fpa_rip.live)
		return;
	memset (fpa_rip.h, 0, sizeof (fpa_rip.h));
	memset (fpa_rip.v, 0, sizeof (fpa_rip.v));
	memset (fpa_rip.body, 0, sizeof (fpa_rip.body));
	memset (fpa_rip.foam, 0, sizeof (fpa_rip.foam));
	fpa_rip.org[0] = x - RIP_N * RIP_CELL * 0.5f;
	fpa_rip.org[1] = y - RIP_N * RIP_CELL * 0.5f;
	for (j = 0; j < RIP_N; j++)
		for (i = 0; i < RIP_N; i++)
			fpa_rip.wet[j][i] = FPA_WaterDeep (fpa_rip.org[0] + i * RIP_CELL, fpa_rip.org[1] + j * RIP_CELL, NULL) > 0.3f;
	fpa_rip.live = true;
	fpa_rip.time = cl.time;
}

// drops thrown up from the surface there: count of them, out and up at those speeds
static void FPA_Splash (float x, float y, float z, float r, float out, float up, const float *with, int count)
{
	int		i;

	for (i = 0; i < count; i++)
	{
		float	a = (rand () & 1023) * (float) M_PI / 512.f, s = 0.4f + 0.6f * (rand () & 255) / 255.f;
		vec3_t	from = {x + cos (a) * r, y + sin (a) * r, z + 0.5f};
		vec3_t	vel = {with[0] + cos (a) * out * s, with[1] + sin (a) * out * s, up * (0.35f + 0.65f * (rand () & 255) / 255.f)};
		R_FPAParticles (from, vel, up * 0.12f, 1, pt_drop);
	}
}

qboolean FPA_WaterHit (float *p, float hard)
{
	float	z = fpa_water.on ? FPA_WaterZ (p[0], p[1]) : FPA_NO_LAND;

	if (z == FPA_NO_LAND || p[2] > z)
		return false;
	if (fabsf (p[0] - fpa_rip.at[0]) + fabsf (p[1] - fpa_rip.at[1]) < RIP_N * RIP_CELL * 0.6f)
		FPA_RippleStart (fpa_rip.at[0], fpa_rip.at[1]);
	FPA_Ripple (p[0], p[1], 3.f, -hard, hard * 0.2f);
	return true;
}

/*
=============
FPA_WaterStruck

What is thrown into water splashes piece by piece (user, 2026-12-27: "the splash pattern should vary
based on distance from the water, angle, etc. ... for dry dirt, the splash should be lots of tiny
splashes like rain sprinkles all at once in one place"). So there is no splash of a shovelful: each
crumb makes its own small one and each lump a bigger. One that falls from high up strikes harder and
throws drops higher; one that comes in flat sends them on ahead of it, one that comes down steep, up
and all round.
=============
*/
qboolean FPA_WaterStruck (float *p, const float *vel, float size, float hard)
{
	float	down = q_max (-vel[2], 0.f), flat = sqrtf (vel[0] * vel[0] + vel[1] * vel[1]), speed = sqrtf (down * down + flat * flat);
	float	slant = flat / q_max (speed, 1.f), with[2] = {vel[0] * 0.35f * slant, vel[1] * 0.35f * slant}, much, z;

	if (!FPA_WaterHit (p, hard * size * CLAMP (0.2f, speed / 200.f, 2.f) * (size > 1.5f ? 0.25f : 0.5f)))
		return false;
	z = FPA_WaterZ (p[0], p[1]);
	much = hard * q_min (speed, 400.f) / 160.f * (size < 1.5f ? 0.6f + 1.2f * size : 2.f * size * size);
	FPA_Splash (p[0], p[1], z, 0.4f * size, hard * (6.f + 0.10f * down) * (1.f + 0.12f * size), hard * (14.f + (0.20f * down + 0.06f * flat) * (1.f + 0.12f * size)), with, (int) (q_min (much, 70.f) + (rand () & 255) / 256.f));
	return true;
}

void FPA_WaterLit (const float *p, float sky, float *light)
{
	static const float	open[3] = {0.8f, 0.85f, 1.f};		// the open sky's, as on every surface (gl_shaders.h)
	int		i, k;

	for (k = 0; k < 3; k++)
		light[k] = (0.08f + 0.92f * sky) * (1.5f * r_framedata.fpasuncolor[3] * open[k] + 0.6f * CLAMP (0.f, 8.f * r_framedata.fpasun[2], 1.f) * r_framedata.fpasuncolor[k] + 0.6f * CLAMP (0.f, 8.f * r_framedata.fpamoon[2], 1.f) * r_framedata.fpamooncolor[k]);
	for (i = 0; i < r_framedata.numlights; i++)
	{
		gpulight_t	*l = &r_lightbuffer.lights[i];
		vec3_t		d;
		float		x, edge;
		VectorSubtract (l->pos, p, d);
		x = DotProduct (d, d) / (l->radius * l->radius);
		edge = q_max (1.f - x, 0.f);
		for (k = 0; k < 3; k++)		// as gl_shaders.h FPA_LampFall
			light[k] += l->radius / 256.f * 1.1f * edge * edge / (1.f + x) * l->color[k];
	}
	for (k = 0; k < 3; k++)
		light[k] = CLAMP (0.02f, light[k], 1.f);
}

/*
=============
FPA_WaterRound

A body in the way of the big water holds back what runs through it, toward the body's own pace:
the stream piles up a little before it and goes round, and one who wades takes some along
=============
*/
static void FPA_WaterRound (void)
{
	int		x, y, k, w = fpa_water.w, x0, x1, y0, y1;
	float	r = 11.f;

	if (fpa_rip.draft < 2.f || fpa_rip.draft > 70.f)
		return;
	x0 = q_max ((int) ((fpa_rip.at[0] - r - 8.f - fpa_land.org[0]) / FPA_LAND_CELL), 0); x1 = q_min ((int) ((fpa_rip.at[0] + r + 8.f - fpa_land.org[0]) / FPA_LAND_CELL), w - 2);
	y0 = q_max ((int) ((fpa_rip.at[1] - r - 8.f - fpa_land.org[1]) / FPA_LAND_CELL), 0); y1 = q_min ((int) ((fpa_rip.at[1] + r + 8.f - fpa_land.org[1]) / FPA_LAND_CELL), fpa_water.h - 2);
	for (y = y0; y <= y1; y++)
		for (x = x0; x <= x1; x++)
			for (k = 0; k < 2; k++)
			{
				int		i = y * w + x, j = k ? i + w : i + 1;
				float	px = fpa_land.org[0] + (x + (k ? 0.f : 0.5f)) * FPA_LAND_CELL - fpa_rip.at[0], py = fpa_land.org[1] + (y + (k ? 0.5f : 0.f)) * FPA_LAND_CELL - fpa_rip.at[1];
				float	in = CLAMP (0.f, (r + 4.f - sqrtf (px * px + py * py)) / 8.f, 1.f), *q = k ? &fpa_water.qy[i] : &fpa_water.qx[i];
				float	hf = q_max (fpa_land.v[i][0] + fpa_water.d[i], fpa_land.v[j][0] + fpa_water.d[j]) - q_max (fpa_land.v[i][0], fpa_land.v[j][0]);
				if (in <= 0.f || hf < 0.1f || (!fpa_water.d[i] && !fpa_water.d[j]))
					continue;
				// the drag of two legs, or of the whole body, shared among the squares it stands in
				px = CLAMP (-90.f, fpa_rip.vel[k], 90.f) * q_min (hf, fpa_rip.draft) - *q * q_min (1.f, fpa_rip.draft / hf);
				*q += px * q_min (0.5f, in * (fpa_rip.draft > 24.f ? 0.05f : 0.02f) * fabsf (px) / hf * WATER_STEP);
			}
}

// the player in it: once a frame, where he is, his legs, what he splashes
static void FPA_WaterBody (void)
{
	entity_t	*e = &cl_entities[cl.viewentity];
	float		dt = (float) (cl.time - fpa_rip.seen), was = fpa_rip.draft, z, deep, foot = e->origin[2] - 24.f, vz, pace, run[2], way[2], yaw = DEG2RAD (cl.viewangles[1]), rel;
	int			i;

	if (dt <= 0.f)
		return;
	fpa_rip.seen = cl.time;
	vz = (foot - fpa_rip.foot) / dt;
	if (dt > 0.5f || fabsf (e->origin[0] - fpa_rip.at[0]) + fabsf (e->origin[1] - fpa_rip.at[1]) > 100.f || fabsf (foot - fpa_rip.foot) > 60.f)
	{	// put there
		vz = 0.f;
		fpa_rip.at[0] = e->origin[0];
		fpa_rip.at[1] = e->origin[1];
		fpa_rip.live = false;
	}
	for (i = 0; i < 2; i++)
	{
		float	v = (e->origin[i] - fpa_rip.at[i]) / q_max (dt, 1.f / 60.f);	// FPA_RippleStep carries it there
		fpa_rip.vel[i] += (CLAMP (-400.f, v, 400.f) - fpa_rip.vel[i]) * q_min (1.f, dt * 20.f);
	}
	fpa_rip.foot = foot;
	z = FPA_WaterZ (e->origin[0], e->origin[1]);
	deep = FPA_WaterDeep (e->origin[0], e->origin[1], run);
	fpa_rip.draft = z == FPA_NO_LAND || deep < 0.3f ? 0.f : q_max (0.f, z - foot);
	if (fpa_rip.draft <= 0.f)
		return;
	FPA_RippleStart (e->origin[0], e->origin[1]);
	for (i = 0; i < 2; i++)
		fpa_rip.run[i] += (run[i] - fpa_rip.run[i]) * q_min (1.f, dt * 4.f);
	pace = sqrtf (fpa_rip.vel[0] * fpa_rip.vel[0] + fpa_rip.vel[1] * fpa_rip.vel[1]);
	way[0] = pace > 1.f ? fpa_rip.vel[0] / pace : 0.f;
	way[1] = pace > 1.f ? fpa_rip.vel[1] / pace : 0.f;
	for (i = 0; i < 2; i++)
	{	// a stride: one leg swings past the other
		float	s = i ? -1.f : 1.f, swing = sin (fpa_rip.walked * (float) M_PI / 22.f) * s * q_min (pace / 60.f, 1.f) * 8.f;
		fpa_rip.legs[i][0] = sin (yaw) * 5.f * s + way[0] * swing;
		fpa_rip.legs[i][1] = -cos (yaw) * 5.f * s + way[1] * swing;
	}
	if (was <= 0.f && vz < -40.f)
	{	// jumped or fell in
		float	hard = q_min (-vz, 400.f);
		FPA_Splash (e->origin[0], e->origin[1], z, 9.f, 30.f + hard * 0.16f, 50.f + hard * 0.35f, fpa_rip.run, (int) (60 + hard * 1.4f));
		FPA_Ripple (e->origin[0], e->origin[1], 16.f, hard * 0.008f, 1.f);
	}
	rel = pace * dt;
	if (fpa_rip.draft < 60.f && (int) ((fpa_rip.walked + rel) / 22.f) != (int) (fpa_rip.walked / 22.f) && pace > 25.f)
	{	// a foot set down, or an arm's stroke
		i = (int) (fpa_rip.walked / 22.f) & 1;
		if (fpa_rip.draft < 40.f)
			FPA_Splash (e->origin[0] + fpa_rip.legs[i][0] + way[0] * 5.f, e->origin[1] + fpa_rip.legs[i][1] + way[1] * 5.f, z, 3.f, 10.f + pace * 0.12f, 20.f + pace * 0.28f, way, (int) (pace * 0.3f));
		else
		{
			float	x = e->origin[0] + way[0] * 20.f + (i ? -1.f : 1.f) * way[1] * 11.f, y = e->origin[1] + way[1] * 20.f - (i ? -1.f : 1.f) * way[0] * 11.f;
			FPA_Splash (x, y, z, 2.f, 14.f, 34.f, way, 24);
			FPA_Ripple (x, y, 6.f, -0.8f, 0.7f);
		}
	}
	fpa_rip.walked += rel;
	// running water breaks on him
	rel = sqrtf ((run[0] - fpa_rip.vel[0]) * (run[0] - fpa_rip.vel[0]) + (run[1] - fpa_rip.vel[1]) * (run[1] - fpa_rip.vel[1]));
	if (rel > 20.f && fpa_rip.draft < 50.f && (rand () & 1023) / 1024.f < dt * (rel - 20.f) * 0.5f)
	{
		float	x = (run[0] - fpa_rip.vel[0]) / rel, y = (run[1] - fpa_rip.vel[1]) / rel;
		i = rand () & 1;
		FPA_Splash (e->origin[0] + fpa_rip.legs[i][0] - x * 5.f, e->origin[1] + fpa_rip.legs[i][1] - y * 5.f, z, 1.5f, 14.f, 20.f + rel * 0.3f, run, 4);
	}
}

static void FPA_RippleFrame (void)
{
	static GLuint	tex;
	static float	out[RIP_N][RIP_N][2];
	int				i, j, n;

	FPA_WaterBody ();
	if (fpa_rip.live)
	{
		if (developer.value >= 2.f && host_framecount % 60 == 0)
			Con_Printf ("FPA: water runs %.0f %.0f, draft %.0f, going %.0f %.0f\n", fpa_rip.run[0], fpa_rip.run[1], fpa_rip.draft, fpa_rip.vel[0], fpa_rip.vel[1]);
		if (cl.time < fpa_rip.time || cl.time > fpa_rip.time + 0.25)
			fpa_rip.time = cl.time - RIP_STEP;
		for (n = 0; n < 6 && cl.time >= fpa_rip.time + RIP_STEP; n++, fpa_rip.time += RIP_STEP)
			FPA_RippleStep (RIP_STEP);
	}
	else
	{
		fpa_rip.at[0] = cl_entities[cl.viewentity].origin[0];
		fpa_rip.at[1] = cl_entities[cl.viewentity].origin[1];
		return;
	}
	for (j = 0; j < RIP_N; j++)
		for (i = 0; i < RIP_N; i++)
		{
			out[j][i][0] = fpa_rip.h[j][i];
			out[j][i][1] = fpa_rip.foam[j][i];
		}
	n = !tex;
	if (n)
		glGenTextures (1, &tex);
	GL_BindNative (GL_TEXTURE28, GL_TEXTURE_2D, tex);
	if (n)
	{
		glTexImage2D (GL_TEXTURE_2D, 0, GL_RG16F, RIP_N, RIP_N, 0, GL_RG, GL_FLOAT, out);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	}
	else
		glTexSubImage2D (GL_TEXTURE_2D, 0, 0, 0, RIP_N, RIP_N, GL_RG, GL_FLOAT, out);
}

void FPA_WaterRuns (edict_t *ent, float *run)
{
	run[0] = run[1] = 0.f;
	if (fpa_water.on && fpa_land.on && FPA_InWater (ent->v.origin))
		FPA_WaterDeep (ent->v.origin[0], ent->v.origin[1], run);
}

void FPA_WaterPush (edict_t *ent, float *vel)
{	// drag on one of 75 kg, 28 cm across his legs and body: half the water's weight, its speed squared, what stands in it
	float	run[2], rel, foot = ent->v.origin[2] + ent->v.mins[2], z = fpa_water.on && fpa_land.on ? FPA_WaterZ (ent->v.origin[0], ent->v.origin[1]) : FPA_NO_LAND;

	if (z == FPA_NO_LAND || z <= foot)
		return;
	FPA_WaterDeep (ent->v.origin[0], ent->v.origin[1], run);
	rel = sqrtf (run[0] * run[0] + run[1] * run[1]);	// his own wading is slowed by FPA_WadeScale
	if (rel < 4.f)
		return;
	rel = q_min (0.067f * q_min (z - foot, 56.f) / 28.f * rel, 8.f) * (float) host_frametime;
	vel[0] += run[0] * rel;
	vel[1] += run[1] * rel;
}
void FPA_WaterFrame (float rain, float table)
{
	int			n, *b = fpa_water.stirred;
	qboolean	show;

	if (!fpa_water.on)
		return;
	fpa_water.rain = rain;
	fpa_water.table = table;
	if (fpa_water.time < 0.0 || cl.time < fpa_water.time || cl.time > fpa_water.time + 0.5)
		fpa_water.time = cl.time - WATER_STEP;
	for (n = 0; n < 4 && cl.time >= fpa_water.time + WATER_STEP; n++, fpa_water.time += WATER_STEP)
	{
		if (!fpa_water.stir)
			FPA_WaterStep (WATER_STEP);
		else if (FPA_WaterStir (WATER_STEP))
			fpa_water.shown = 30;
		if (fpa_water.stir && fpa_water.shown > 0)
		{
			FPA_WaterShow (b[0], b[1], b[2], b[3], false);
			fpa_water.shown--;
		}
		if ((fpa_water.slow += WATER_STEP) >= (fpa_water.stir ? 0.25f : 1.f))
		{
			FPA_WaterSlow (fpa_water.slow);
			fpa_water.slow = 0.f;
		}
	}
	show = fpa_water.stir ? n && fpa_water.shown > 0 : n > 0;
	if (show || fpa_water.whole || !fpa_watertexture || fpa_wateronw != fpa_water.w || fpa_wateronh != fpa_water.h)
	{
		if (!fpa_water.stir)
			FPA_WaterShow (0, 0, fpa_water.w - 1, fpa_water.h - 1, false);
		if (!fpa_watertexture)
			glGenTextures (1, &fpa_watertexture);
		GL_BindNative (GL_TEXTURE26, GL_TEXTURE_2D, fpa_watertexture);
		if (fpa_wateronw != fpa_water.w || fpa_wateronh != fpa_water.h)
		{
			glTexImage2D (GL_TEXTURE_2D, 0, GL_RGBA16F, fpa_water.w, fpa_water.h, 0, GL_RGBA, GL_FLOAT, fpa_water.show);
			glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
			glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
			glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
			glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
			glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
			fpa_wateronw = fpa_water.w;
			fpa_wateronh = fpa_water.h;
		}
		else if (fpa_water.stir && !fpa_water.whole)
		{
			glPixelStorei (GL_UNPACK_ROW_LENGTH, fpa_water.w);
			glTexSubImage2D (GL_TEXTURE_2D, 0, b[0], b[1], b[2] - b[0] + 1, b[3] - b[1] + 1, GL_RGBA, GL_FLOAT, fpa_water.show[b[1] * fpa_water.w + b[0]]);
			glPixelStorei (GL_UNPACK_ROW_LENGTH, 0);
		}
		else
			glTexSubImage2D (GL_TEXTURE_2D, 0, 0, 0, fpa_water.w, fpa_water.h, GL_RGBA, GL_FLOAT, fpa_water.show);
		if (fpa_water.whole)
			fpa_water.calmed = q_max (fpa_water.calmed, WATER_CALM_EVERY);		// where the bank's snow ends, too
		fpa_water.whole = false;
	}
	if (fpa_water.calmed >= 0.f)
		fpa_water.calmed += n * WATER_STEP;
	if (fpa_water.calmed < 0.f || fpa_water.calmed >= WATER_CALM_EVERY)
		FPA_WaterCalm (fpa_water.calmed < 0.f);
	GL_BindNative (GL_TEXTURE31, GL_TEXTURE_2D, fpa_calmtexture);
	GL_BindNative (GL_TEXTURE26, GL_TEXTURE_2D, fpa_watertexture);
	FPA_RippleFrame ();
}

float FPA_WaterZ (float x, float y)
{
	int		ix, iy, k;
	float	sum = 0.f, all = 0.f;

	if (fpa_far && (x < fpa_land.org[0] || y < fpa_land.org[1] || x > fpa_land.org[0] + fpa_land.w * FPA_LAND_CELL || y > fpa_land.org[1] + fpa_land.h * FPA_LAND_CELL))
		return FPA_FarWater (x, y);
	x = (x - fpa_land.org[0]) / FPA_LAND_CELL;
	y = (y - fpa_land.org[1]) / FPA_LAND_CELL;
	if (!fpa_water.on || !fpa_land.on || x < 0.f || y < 0.f || x >= fpa_water.w - 1 || y >= fpa_water.h - 1)
		return FPA_NO_LAND;
	ix = (int) x;
	iy = (int) y;
	for (k = 0; k < 4; k++)
	{
		int		i = (iy + (k >> 1)) * fpa_water.w + ix + (k & 1);
		float	share = ((k & 1) ? x - ix : ix + 1 - x) * ((k >> 1) ? y - iy : iy + 1 - y) + 1e-3f;
		if (fpa_water.d[i] < WATER_WET)
			continue;
		sum += share * (fpa_land.v[i][0] + fpa_water.rock[i] + fpa_water.d[i]);
		all += share;
	}
	return all > 0.f ? sum / all : FPA_NO_LAND;
}

qboolean FPA_InWater (const vec3_t p)
{
	return p[2] < FPA_WaterZ (p[0], p[1]);
}

/*
=============
FPA_Float

A body floats: the eyes stay a hand above the water, and from the deep it drifts up slowly.
way: 1 swims up (at the top, lifts the chest to climb out), -1 down. Swimming ahead while
looking well down, one dives too (sv_user.c).
=============
*/
qboolean FPA_Float (edict_t *ent, int way, float *rise)
{
	float	z = FPA_WaterZ (ent->v.origin[0], ent->v.origin[1]);

	if (z == FPA_NO_LAND)
		return false;
	z += 6.5f - ent->v.origin[2] - ent->v.view_ofs[2];
	if (way < 0)
		*rise = -110.f;
	else if (way > 0)
		*rise = CLAMP (0.f, (z + 9.f) * 6.f, 110.f);
	else
		*rise = CLAMP (-60.f, z * 4.f, z > 16.f ? 12.f : 60.f);
	return true;
}

float FPA_WadeScale (edict_t *ent)
{
	float	z = FPA_WaterZ (ent->v.origin[0], ent->v.origin[1]);
	return z == FPA_NO_LAND ? 1.f : 1.f - 0.5f * CLAMP (0.f, (z - ent->v.origin[2] - ent->v.mins[2]) / 28.f, 1.f);
}

static GLuint FPA_MirrorBuffer (qboolean *kept)
{
	static GLuint	fbo[2];
	static int		w, h;
	int				i;

	if (!fbo[0])
		GL_GenFramebuffersFunc (2, fbo);
	if (w != (vid.width + MIRROR_EVERY - 1) / MIRROR_EVERY || h != (vid.height + MIRROR_EVERY - 1) / MIRROR_EVERY)
	{
		w = (vid.width + MIRROR_EVERY - 1) / MIRROR_EVERY;
		h = (vid.height + MIRROR_EVERY - 1) / MIRROR_EVERY;
		if (!fpa_mirrortexture[0])
			glGenTextures (2, fpa_mirrortexture);
		for (i = 0; i < 2; i++)
		{
			GL_BindFramebufferFunc (GL_FRAMEBUFFER, fbo[i]);
			GL_BindNative (GL_TEXTURE27, GL_TEXTURE_2D, fpa_mirrortexture[i]);
			glTexImage2D (GL_TEXTURE_2D, 0, GL_RGBA16F, w, h, 0, GL_RGBA, GL_FLOAT, NULL);
			glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
			glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
			glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
			GL_FramebufferTexture2DFunc (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, fpa_mirrortexture[i], 0);
		}
		*kept = false;
	}
	fpa_mirrornow ^= 1;
	GL_BindNative (GL_TEXTURE27, GL_TEXTURE_2D, fpa_mirrortexture[fpa_mirrornow ^ 1]);
	return fbo[fpa_mirrornow];
}

// The light on the patches to be drawn, kept from frame to frame: a patch new to view at once, the
// others once a round (gl_rlight.c FPA_LightClock), but where a torch reaches an eighth a frame, half of them after dark
static int FPA_WaterPatch (float x, float y)	// a number that stays with the place as the window moves
{
	return (((int) floorf (fpa_land.org[1] / FPA_LAND_CELL + 0.5f) + (int) y) / FPA_LAND_PATCH & 63) * 64 + (((int) floorf (fpa_land.org[0] / FPA_LAND_CELL + 0.5f) + (int) x) / FPA_LAND_PATCH & 63);
}

// where a corner's light is kept: by its place in the world, as the picture's size goes round (gl_shaders.h)
static void FPA_WaterLightAt (int at)
{
	int		k, off[2] = {0, 0};

	for (k = 0; k < 2 && fpa_land.follows; k++)
		off[k] = (((int) floorf (fpa_land.org[k] / FPA_LAND_CELL + 0.5f)) % WATER_LIT + WATER_LIT) % WATER_LIT;
	GL_Uniform4iFunc (at, off[0], off[1], 0, 0);
}

static void FPA_WaterLight (float (*sent)[4], int n)
{
	static GLuint	tex;
	static int		tw, th, *lit;
	static double	now_, *due;		// rounds; when each is to be lit again, or 0
	static int		(*whose)[2];	// the place each number stands for
	static float	(*now)[4];
	qboolean		dark = false;		// some of it has had none yet
	float			share;
	int				i, j, k, m = 0, wide = fpa_land.w / FPA_LAND_PATCH + 1, high = fpa_land.h / FPA_LAND_PATCH + 1, tow = fpa_water.w, toh = fpa_water.h, turn = r_framedata.fpasun[2] > 0.1f ? 8 : 2;
	GLuint			buf;
	GLbyte			*ofs;

	if (fpa_land.follows)
	{
		wide = high = 64;
		tow = toh = WATER_LIT;
	}
	if (!tex || tw != tow || th != toh)
	{
		tw = tow;
		th = toh;
		if (!tex)
			glGenTextures (1, &tex);
		GL_BindNative (GL_TEXTURE30, GL_TEXTURE_2D, tex);
		glTexImage2D (GL_TEXTURE_2D, 0, GL_RGBA16F, tw, th, 0, GL_RGBA, GL_FLOAT, NULL);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
		k = wide * high;
		whose = (int (*)[2]) realloc (whose, k * sizeof (*whose));
		memset (whose, 0, k * sizeof (*whose));
		lit = (int *) realloc (lit, k * sizeof (*lit));
		due = (double *) realloc (due, k * sizeof (*due));
		memset (due, 0, k * sizeof (*due));
		now = (float (*)[4]) realloc (now, k * sizeof (*now));
		for (i = 0; i < k; i++)
			lit[i] = -1000;
	}
	GL_BindNative (GL_TEXTURE30, GL_TEXTURE_2D, tex);
	share = FPA_LightShare (4);
	now_ += share;
	for (i = 0; i < n; i++)
	{
		qboolean	carried = false;
		k = fpa_land.follows ? FPA_WaterPatch (sent[i][0], sent[i][1]) : (int) (sent[i][1] / FPA_LAND_PATCH) * wide + (int) (sent[i][0] / FPA_LAND_PATCH);
		if (fpa_land.follows)
		{
			int		at[2] = {(int) (fpa_land.org[0] / FPA_LAND_CELL + sent[i][0]), (int) (fpa_land.org[1] / FPA_LAND_CELL + sent[i][1])};
			if (whose[k][0] != at[0] || whose[k][1] != at[1])
			{
				whose[k][0] = at[0];
				whose[k][1] = at[1];
				lit[k] = -1000;
				due[k] = 0.;
			}
		}
		for (j = 0; j < (int) r_framedata.numlights; j++)
		{
			const gpulight_t	*l = &r_lightbuffer.lights[j];
			const float			wide_ = FPA_LAND_PATCH * FPA_LAND_CELL * 0.5f;
			if (fabsf (l->pos[0] - fpa_land.org[0] - sent[i][0] * FPA_LAND_CELL - wide_) < l->radius + wide_
				&& fabsf (l->pos[1] - fpa_land.org[1] - sent[i][1] * FPA_LAND_CELL - wide_) < l->radius + wide_)
			{
				carried = l->minlight < 0.f;
				break;
			}
		}
		if (j < (int) r_framedata.numlights)
			due[k] = carried ? 0. : 1e-9;	// a torch flickers on it: every turn, or every frame where it is the player's own
		if (due[k] > 0. ? !share || now_ < due[k] : r_framecount >= lit[k] && r_framecount - lit[k] <= turn && (r_framecount + k) % turn)
			continue;
		if (j == (int) r_framedata.numlights)
			due[k] = now_ + 0.5 + 0.5 * (rand () % 100) / 100.;
		dark |= lit[k] < 0;
		lit[k] = r_framecount;
		memcpy (now[m++], sent[i], sizeof (*now));
	}
	if (!m)
		return;
	GL_UseProgram (glprogs.fpa_waterlight);
	FPA_WaterLightAt (0);
	GL_Upload (GL_SHADER_STORAGE_BUFFER, now, m * sizeof (*now), &buf, &ofs);
	GL_BindBufferRange (GL_SHADER_STORAGE_BUFFER, 2, buf, (GLintptr) ofs, m * sizeof (*now));
	GL_BindImageTextureFunc (0, tex, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA16F);
	GL_DispatchComputeFunc (m, 1, 1);
	if (dark)	// else the next frame reads it, and nothing waits (gl_rlight.c FPA_LightKept)
		GL_MemoryBarrierFunc (GL_TEXTURE_FETCH_BARRIER_BIT);
}

void FPA_DrawWater (void)
{
	static const GLfloat	none[4] = {0.f, 0.f, 0.f, 0.f};
	static float	was[16];		// the last frame's view, for the mirror kept from it
	static int		wasframe;
	static vec3_t	wasorg;
	GLint			view[4], target;
	GLuint			hide;
	qboolean		kept;
	vec3_t			gone;
	static float	(*sent)[4];
	static int		room;
	int				x, y, i, k, n = 0, w = fpa_water.w, pw, ph;

	if (!fpa_water.on || !fpa_land.on || !fpa_watertexture || !glprogs.fpa_water || !r_framedata.fpagridsize[3])
		return;
	pw = (fpa_land.w + FPA_LAND_PATCH - 1) / FPA_LAND_PATCH;
	ph = (fpa_land.h + FPA_LAND_PATCH - 1) / FPA_LAND_PATCH;
	if (room < pw * ph)
		sent = (float (*)[4]) realloc (sent, (room = pw * ph) * sizeof (*sent));
	for (y = 0; y < ph; y++)
		for (x = 0; x < pw; x++)
		{
			vec3_t	lo = {fpa_land.org[0] + x * FPA_LAND_PATCH * FPA_LAND_CELL, fpa_land.org[1] + y * FPA_LAND_PATCH * FPA_LAND_CELL, 1e6f};
			vec3_t	hi = {lo[0] + FPA_LAND_PATCH * FPA_LAND_CELL, lo[1] + FPA_LAND_PATCH * FPA_LAND_CELL, -1e6f};
			for (i = 0; i <= FPA_LAND_PATCH; i++)
				for (k = 0; k <= FPA_LAND_PATCH; k++)
				{
					float	*s = fpa_water.show[q_min (y * FPA_LAND_PATCH + i, fpa_land.h) * w + q_min (x * FPA_LAND_PATCH + k, fpa_land.w)];
					if (s[1] <= 0.f)
						continue;
					lo[2] = q_min (lo[2], s[0]);
					hi[2] = q_max (hi[2], s[0]);
				}
			if (hi[2] < lo[2])
				continue;
			lo[2] -= 1.f;
			hi[2] += 1.f;
			if (R_CullBox (lo, hi) || !FPA_Seen (FPA_SEEN_WATER, fpa_land.follows ? FPA_WaterPatch (x * FPA_LAND_PATCH, y * FPA_LAND_PATCH) : y * pw + x, lo, hi))
				continue;
			sent[n][0] = x * FPA_LAND_PATCH;
			sent[n][1] = y * FPA_LAND_PATCH;
			n++;
		}
	if (!n)
		return;
	GL_BeginGroup ("fpa water light");
	FPA_LandBind ();
	GL_BindNative (GL_TEXTURE26, GL_TEXTURE_2D, fpa_watertexture);
	FPA_WaterLight (sent, n);
	GL_EndGroup ();
	GL_BeginGroup ("fpa water mirror");
	VectorSubtract (r_refdef.vieworg, wasorg, gone);
	kept = wasframe == r_framecount - 1 && VectorLength (gone) < 32.f;
	// first what stands in it, fewer pixels: a ray for each pixel is most of its cost
	glGetIntegerv (GL_VIEWPORT, view);
	glGetIntegerv (GL_DRAW_FRAMEBUFFER_BINDING, &target);
	GL_BindFramebufferFunc (GL_FRAMEBUFFER, FPA_MirrorBuffer (&kept));
	glViewport (0, 0, (view[2] + MIRROR_EVERY - 1) / MIRROR_EVERY, (view[3] + MIRROR_EVERY - 1) / MIRROR_EVERY);
	GL_ClearBufferfvFunc (GL_COLOR, 0, none);
	GL_UseProgram (glprogs.fpa_mirror);
	hide = !target || framebufs.scene.samples > 1 ? 0 : GL_NeedsSceneEffects () ? framebufs.scene.depth_stencil_tex : framebufs.composite.depth_stencil_tex;
	if (hide)
		GL_BindNative (GL_TEXTURE29, GL_TEXTURE_2D, hide);
	GL_Uniform3fFunc (4, fpa_rip.org[0] - RIP_CELL * 0.5f, fpa_rip.org[1] - RIP_CELL * 0.5f, fpa_rip.live ? 1.f / (RIP_N * RIP_CELL) : 0.f);
	FPA_WaterLightAt (12);
	GL_Uniform4iFunc (0, view[0], view[1], !hide ? 0 : gl_clipcontrol_able ? 1 : -1, MIRROR_EVERY);
	// a quarter of it is worked out each frame, by blocks; the rest is the last frame's, moved as the view did
	GL_UniformMatrix4fvFunc (5, 1, GL_FALSE, was);
	GL_Uniform1iFunc (9, kept ? r_framecount & 3 : -1);
	GL_Uniform2fFunc (10, (view[2] + MIRROR_EVERY - 1) / MIRROR_EVERY, (view[3] + MIRROR_EVERY - 1) / MIRROR_EVERY);
	memcpy (was, r_matviewproj, sizeof (was));
	wasframe = r_framecount;
	VectorCopy (r_refdef.vieworg, wasorg);
	GL_SetState (GLS_BLEND_OPAQUE | GLS_NO_ZTEST | GLS_NO_ZWRITE | GLS_CULL_NONE | GLS_ATTRIBS (0));
	FPA_DrawPatches (sent, n, 1);
	GL_BindFramebufferFunc (GL_FRAMEBUFFER, target);
	glViewport (view[0], view[1], view[2], view[3]);
	GL_EndGroup ();

	GL_BeginGroup ("fpa water");
	GL_UseProgram (glprogs.fpa_water);
	GL_BindNative (GL_TEXTURE27, GL_TEXTURE_2D, fpa_mirrortexture[fpa_mirrornow]);
	GL_Uniform3fFunc (4, fpa_rip.org[0] - RIP_CELL * 0.5f, fpa_rip.org[1] - RIP_CELL * 0.5f, fpa_rip.live ? 1.f / (RIP_N * RIP_CELL) : 0.f);
	FPA_WaterLightAt (12);
	GL_Uniform3fFunc (0, view[0], view[1], MIRROR_EVERY);
	GL_SetState (GLS_BLEND_ALPHA | GLS_CULL_NONE | GLS_ATTRIBS (0));
	FPA_DrawPatches (sent, n, 1);
	GL_EndGroup ();
}
