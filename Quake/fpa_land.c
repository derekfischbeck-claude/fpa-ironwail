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

extern cvar_t	fpa_snowdepth, fpa_temp;		// gl_rlight.c

fpaland_t	fpa_land;

static void FPA_RainMark (int x0, int y0, int x1, int y1);

/*
=============
What was dug or laid on land that follows the player, kept by its place in the world for as long as
the map is loaded: the window takes it in again when it comes back there. The light's own thread
reads it too, so a piece is only ever added, whole.
=============
*/
#define DUG_N		32			// corners a piece, each way
#define DUG_ROWS	256
typedef struct dugpiece_s
{
	struct dugpiece_s	*next;
	int		at[2];
	byte	is[DUG_N * DUG_N], mat[DUG_N * DUG_N][4];
	float	up[DUG_N * DUG_N];							// how much higher than the map has it
	float	wet[DUG_N * DUG_N], snow[DUG_N * DUG_N];	// how deep water stood there and how high snow was heaped when last seen
	float	snowy;				// how deep it lay then
} dugpiece_t;
static dugpiece_t	*land_dug[DUG_ROWS];
static qboolean		land_anydug;
static struct { int n, next; struct { int box[4]; double when; } at[64]; } land_strokes;	// corners of the world dug of late, for a light grid that was made meanwhile

static dugpiece_t *FPA_DugPiece (int x, int y, qboolean make)
{
	int			at[2] = {x >= 0 ? x / DUG_N : -((DUG_N - 1 - x) / DUG_N), y >= 0 ? y / DUG_N : -((DUG_N - 1 - y) / DUG_N)};
	unsigned	row = ((unsigned) at[0] * 73856093u ^ (unsigned) at[1] * 19349663u) % DUG_ROWS;
	dugpiece_t	*p;

	for (p = land_dug[row]; p; p = p->next)
		if (p->at[0] == at[0] && p->at[1] == at[1])
			return p;
	if (!make)
		return NULL;
	p = (dugpiece_t *) calloc (1, sizeof (*p));
	p->at[0] = at[0];
	p->at[1] = at[1];
	p->next = land_dug[row];
	SDL_MemoryBarrierRelease ();
	land_dug[row] = p;
	land_anydug = true;
	return p;
}
#define DUG_I(x, y)		(((y) & (DUG_N - 1)) * DUG_N + ((x) & (DUG_N - 1)))

static float FPA_DugUp (int x, int y)
{
	const dugpiece_t	*p = FPA_DugPiece (x, y, false);
	return p ? p->up[DUG_I (x, y)] : 0.f;
}

static void FPA_DugForget (void)
{
	int			i;
	dugpiece_t	*p;

	for (i = 0; i < DUG_ROWS; i++)
		while ((p = land_dug[i]) != NULL)
		{
			land_dug[i] = p->next;
			free (p);
		}
	land_anydug = false;
	land_strokes.n = land_strokes.next = 0;
}

// how high a wide land's ground is without the window: as the map has it, and what was dug
static float FPA_LandFar (float x, float y)
{
	float	z = FPA_FarZ (x, y), a, b, s;
	int		ix, iy;

	if (!land_anydug)
		return z;
	x /= FPA_LAND_CELL; y /= FPA_LAND_CELL;
	ix = (int) floorf (x); iy = (int) floorf (y);
	x -= ix; y -= iy;
	a = FPA_DugUp (ix, iy);
	b = FPA_DugUp (ix + 1, iy + 1);
	s = x > y ? FPA_DugUp (ix + 1, iy) : FPA_DugUp (ix, iy + 1);
	return z + (x > y ? a + x * (s - a) + y * (b - s) : a + y * (s - a) + x * (b - s));
}

static void FPA_LandGrow (int box[4], int x0, int y0, int x1, int y1)
{
	box[0] = q_min (box[0], x0); box[1] = q_min (box[1], y0);
	box[2] = q_max (box[2], x1); box[3] = q_max (box[3], y1);
}

static void FPA_LandSlopes (int x0, int y0, int x1, int y1)
{
	int		x, y, w = fpa_land.w, h = fpa_land.h;

	for (y = y0; y <= y1; y++)
		for (x = x0; x <= x1; x++)
		{
			int		xa = q_max (x - 1, 0), xb = q_min (x + 1, w), ya = q_max (y - 1, 0), yb = q_min (y + 1, h);
			float	*v = fpa_land.v[y * (w + 1) + x];
			v[1] = (fpa_land.v[y * (w + 1) + xb][0] - fpa_land.v[y * (w + 1) + xa][0]) / ((xb - xa) * FPA_LAND_CELL);
			v[2] = (fpa_land.v[yb * (w + 1) + x][0] - fpa_land.v[ya * (w + 1) + x][0]) / ((yb - ya) * FPA_LAND_CELL);
			fpa_land.highest = q_max (fpa_land.highest, v[0]);
		}
}

// the window's first corner, by the world's own count
static int FPA_LandCorner (int k)
{
	return (int) floorf (fpa_land.org[k] / FPA_LAND_CELL + 0.5f);
}

// what was changed there is kept, wherever the window goes
static void FPA_DugKeep (int x0, int y0, int x1, int y1)
{
	int		x, y, i, k, ox = FPA_LandCorner (0), oy = FPA_LandCorner (1), *b;
	double	now = Sys_DoubleTime ();

	for (y = q_max (y0, 0); y <= q_min (y1, fpa_land.h); y++)
		for (x = q_max (x0, 0); x <= q_min (x1, fpa_land.w); x++)
		{
			float		*v = fpa_land.v[y * (fpa_land.w + 1) + x];
			dugpiece_t	*p = FPA_DugPiece (ox + x, oy + y, v[0] != v[3]);
			k = DUG_I (ox + x, oy + y);
			if (!p || (v[0] == v[3] && !p->is[k]))
				continue;
			memcpy (p->mat[k], fpa_land.mat[y * (fpa_land.w + 1) + x], 4);
			p->up[k] = v[0] - v[3];
			p->is[k] = 1;
		}
	x0 += ox; x1 += ox; y0 += oy; y1 += oy;
	for (i = 0; i < land_strokes.n; i++)
	{	// a hole dug stroke by stroke is one place
		b = land_strokes.at[i].box;
		if (x0 <= b[2] && x1 >= b[0] && y0 <= b[3] && y1 >= b[1] && q_max (b[2], x1) - q_min (b[0], x0) < 48 && q_max (b[3], y1) - q_min (b[1], y0) < 48)
			break;
	}
	if (i == land_strokes.n)
	{
		if (land_strokes.n < (int) countof (land_strokes.at))
			land_strokes.n++;
		else
			i = land_strokes.next++ % countof (land_strokes.at);
		b = land_strokes.at[i].box;
		b[0] = x0; b[1] = y0; b[2] = x1; b[3] = y1;
	}
	b[0] = q_min (b[0], x0); b[1] = q_min (b[1], y0);
	b[2] = q_max (b[2], x1); b[3] = q_max (b[3], y1);
	land_strokes.at[i].when = now;
}

/*
=============
FPA_LandChanged

Corners x0..x1, y0..y1 have a new height or ground: their slopes and their neighbors' again
=============
*/
void FPA_LandChanged (int x0, int y0, int x1, int y1)
{
	if (fpa_land.follows)
	{
		FPA_DugKeep (x0, y0, x1, y1);
		FPA_WaterStirs (x0, y0, x1, y1);
	}
	x0 = q_max (x0 - 1, 0); y0 = q_max (y0 - 1, 0);
	x1 = q_min (x1 + 1, fpa_land.w); y1 = q_min (y1 + 1, fpa_land.h);
	FPA_LandSlopes (x0, y0, x1, y1);
	FPA_LandGrow (fpa_land.dirty, x0, y0, x1, y1);
}

/*
=============
FPA_LandLoad

"FPL1", the squares along x and y, the first corner's place (floats), every corner's height
(floats, row by row from the south), then every corner's four bytes of ground
=============
*/
static void FPA_ClodsClear (void);
void FPA_LandLoad (const char *mapname, qboolean fresh)
{
	char	name[MAX_QPATH];
	byte	*file;
	int		i, n, w, h;

	if (!fresh && !strcmp (fpa_land.name, mapname))
		return;
	free (fpa_land.v);
	free (fpa_land.mat);
	free (fpa_land.snow);
	memset (&fpa_land, 0, sizeof (fpa_land));
	FPA_DugForget ();
	FPA_WaterLoad (NULL, 0);	// the last map's water goes with its land
	FPA_ClodsClear ();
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
	fpa_land.snow = (float *) calloc (n, sizeof (float));
	for (i = 0; i < n; i++)
	{
		memcpy (&fpa_land.v[i][0], file + 20 + i * 4, 4);
		fpa_land.v[i][3] = fpa_land.v[i][0];
	}
	memcpy (fpa_land.mat, file + 20 + n * 4, n * 4);
	for (i = 0; i < n; i++)
		fpa_land.mat[i][3] = 128;	// (FPA_FarMats)
	fpa_land.highest = FPA_NO_LAND;
	fpa_land.on = true;
	FPA_LandChanged (0, 0, w, h);
	FPA_WaterLoad (file + 20 + n * 8, (int) com_filesize - (20 + n * 8));
	free (file);
	Con_DPrintf ("FPA: land, %d by %d squares\n", w, h);
}

/*
=============
FPA_LandFollow

On a wide land the fine land is a window round the player (user, 2026-12-28: the engine runs any
map, and nothing in it is set): the ground he can dig and the water that runs, wherever he is. It
has the very heights of the wide land there (fpa_far.c), what was dug added, so it makes no
difference to a body or to the light where its edge is; and it moves by whole steps, keeping what
it still covers.
=============
*/
#define LAND_SIDE	352			// squares each way, as much ground as the farm had
#define LAND_STEP	16			// squares: a light grid's step, a rain's and a water's tile
#define LAND_OFF	(LAND_STEP * FPA_LAND_CELL * 0.75f)		// so far from its middle the player may be

void FPA_LandShift (void *a, int size, int w, int h, int dx, int dy)
{
	int		i, y, n = w - abs (dx);
	byte	*b = (byte *) a;

	if (n <= 0)
		return;
	for (i = 0; i < h - abs (dy); i++)
	{
		y = dy >= 0 ? i : h - 1 - i;
		memmove (b + ((size_t) y * w + q_max (-dx, 0)) * size, b + ((size_t) (y + dy) * w + q_max (dx, 0)) * size, (size_t) n * size);
	}
}

// corners that came into the window: as the map has them, and what was dug there
static void FPA_LandFill (int x0, int y0, int x1, int y1)
{
	int		x, y, i, k, w = fpa_land.w + 1, ox = FPA_LandCorner (0), oy = FPA_LandCorner (1);
	float	lo[2] = {fpa_land.org[0] + x0 * FPA_LAND_CELL, fpa_land.org[1] + y0 * FPA_LAND_CELL}, hi[2] = {fpa_land.org[0] + x1 * FPA_LAND_CELL, fpa_land.org[1] + y1 * FPA_LAND_CELL};

	FPA_FarHold (lo, hi);
	for (y = y0; y <= y1; y++)
		for (x = x0; x <= x1; x++)
		{
			float	*v, at[2] = {fpa_land.org[0] + x * FPA_LAND_CELL, fpa_land.org[1] + y * FPA_LAND_CELL};
			i = y * w + x;
			v = fpa_land.v[i];
			v[0] = v[3] = FPA_FarZ (at[0], at[1]);
			FPA_FarMats (at[0], at[1], v[3], fpa_land.mat[i]);
			fpa_land.snow[i] = 0.f;
		}
	FPA_FarHold (NULL, NULL);
	FPA_WaterFill (x0, y0, x1, y1);
	if (land_anydug)
		for (y = y0; y <= y1; y++)
			for (x = x0; x <= x1; x++)
			{
				const dugpiece_t	*p = FPA_DugPiece (ox + x, oy + y, false);
				if (!p)
				{	// on to the next piece
					x += DUG_N - 1 - ((ox + x) & (DUG_N - 1));
					continue;
				}
				i = y * w + x;
				k = DUG_I (ox + x, oy + y);
				fpa_land.snow[i] = p->snow[k] * (p->snowy > fpa_snowdepth.value ? fpa_snowdepth.value / p->snowy : 1.f);
				if (!p->is[k])
					continue;
				fpa_land.v[i][0] += p->up[k];
				memcpy (fpa_land.mat[i], p->mat[k], 4);
				FPA_WaterPut (i, p->wet[k]);
			}
	FPA_LandSlopes (q_max (x0 - 1, 0), q_max (y0 - 1, 0), q_min (x1 + 1, fpa_land.w), q_min (y1 + 1, fpa_land.h));
}

// the snow heaped up and the water in what was dug, before the window leaves them
static void FPA_LandPutBy (void)
{
	int		x, y, i, k, w = fpa_land.w + 1, ox = FPA_LandCorner (0), oy = FPA_LandCorner (1);

	for (y = 0, i = 0; y <= fpa_land.h; y++)
		for (x = 0; x < w; x++, i++)
			if (fpa_land.snow[i] > 0.f)
				FPA_DugPiece (ox + x, oy + y, true);
	for (i = 0; i < DUG_ROWS; i++)
	{
		dugpiece_t	*p;
		for (p = land_dug[i]; p; p = p->next)
			for (k = 0; k < DUG_N * DUG_N; k++)
			{
				x = p->at[0] * DUG_N + k % DUG_N - ox;
				y = p->at[1] * DUG_N + k / DUG_N - oy;
				if (x < 0 || y < 0 || x > fpa_land.w || y > fpa_land.h)
					continue;
				p->snow[k] = fpa_land.snow[y * w + x];
				p->wet[k] = FPA_WaterIn (y * w + x);
				p->snowy = fpa_snowdepth.value;
			}
	}
}

void FPA_LandFollow (const float *at)
{
	const int	row = LAND_SIDE + 1, n = row * row;
	float		org[2];
	int			i, k, d[2];
	double		t = Sys_DoubleTime ();

	for (k = 0; k < 2; k++)
		org[k] = floorf (at[k] / (LAND_STEP * FPA_LAND_CELL) + 0.5f) * (LAND_STEP * FPA_LAND_CELL) - LAND_SIDE / 2 * FPA_LAND_CELL;
	if (!fpa_land.on)
	{
		fpa_land.w = fpa_land.h = LAND_SIDE;
		fpa_land.v = (float (*)[4]) calloc (n, sizeof (*fpa_land.v));
		fpa_land.mat = (byte (*)[4]) calloc (n, sizeof (*fpa_land.mat));
		fpa_land.snow = (float *) calloc (n, sizeof (float));
		fpa_land.highest = FPA_FarHigh ();
		fpa_land.on = fpa_land.follows = true;
		FPA_WaterLoad (NULL, 0);
		d[0] = d[1] = row;
	}
	else
	{
		for (k = 0; k < 2; k++)
			d[k] = CLAMP (-row, (int) floorf ((org[k] - fpa_land.org[k]) / FPA_LAND_CELL + 0.5f), row);
		if (!d[0] && !d[1])
			return;
		FPA_LandPutBy ();
		FPA_LandShift (fpa_land.v, sizeof (*fpa_land.v), row, row, d[0], d[1]);
		FPA_LandShift (fpa_land.mat, sizeof (*fpa_land.mat), row, row, d[0], d[1]);
		FPA_LandShift (fpa_land.snow, sizeof (float), row, row, d[0], d[1]);
		FPA_WaterShift (d[0], d[1]);
	}
	fpa_land.org[0] = org[0];
	fpa_land.org[1] = org[1];
	if (abs (d[0]) >= row || abs (d[1]) >= row)
		FPA_LandFill (0, 0, row - 1, row - 1);
	else
	{
		if (d[1])
			FPA_LandFill (0, d[1] > 0 ? row - d[1] : 0, row - 1, d[1] > 0 ? row - 1 : -d[1] - 1);
		if (d[0])
			FPA_LandFill (d[0] > 0 ? row - d[0] : 0, d[1] < 0 ? -d[1] : 0, d[0] > 0 ? row - 1 : -d[0] - 1, d[1] > 0 ? row - 1 - d[1] : row - 1);
	}
	fpa_land.dirty[0] = fpa_land.dirty[1] = 0;
	fpa_land.dirty[2] = fpa_land.dirty[3] = LAND_SIDE;
	FPA_RainMark (0, 0, -1, -1);
	for (i = 0; i < DUG_ROWS; i++)
	{
		const dugpiece_t	*p;
		for (p = land_dug[i]; p; p = p->next)
		{
			int		x = p->at[0] * DUG_N - FPA_LandCorner (0), y = p->at[1] * DUG_N - FPA_LandCorner (1);
			FPA_RainMark (x, y, x + DUG_N - 1, y + DUG_N - 1);
		}
	}
	Con_DPrintf ("FPA: the fine land is round %.0f %.0f, %.1f ms\n", at[0], at[1], (Sys_DoubleTime () - t) * 1000.0);
}

// the square a point is in and how far across it, false off the land
static qboolean FPA_LandAt (float x, float y, float **v, float *u, float *w)
{
	int		ix, iy;

	if (fpa_land.follows && FPA_FarApart ())
		return false;		// (it may move at any time)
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
		return fpa_far ? FPA_LandFar (x, y) : FPA_NO_LAND;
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
			out[0] = (FPA_LandFar (x + 8.f, y) - FPA_LandFar (x - 8.f, y)) / 16.f;
			out[1] = (FPA_LandFar (x, y + 8.f) - FPA_LandFar (x, y - 8.f)) / 16.f;
		}
		return;
	}
	up = v + (fpa_land.w + 1) * 4;
	for (k = 0; k < 2; k++)
		out[k] = (v[1 + k] * (1.f - u) + v[5 + k] * u) * (1.f - w) + (up[1 + k] * (1.f - u) + up[5 + k] * u) * w;
}

qboolean FPA_LandTurned (float x, float y)
{
	int		ix = (int) floorf ((x - fpa_land.org[0]) / FPA_LAND_CELL + 0.5f), iy = (int) floorf ((y - fpa_land.org[1]) / FPA_LAND_CELL + 0.5f);

	if (fpa_land.follows && (FPA_FarApart () || ix < 0 || iy < 0 || ix > fpa_land.w || iy > fpa_land.h))
	{
		const dugpiece_t	*p;
		ix = (int) floorf (x / FPA_LAND_CELL + 0.5f);
		iy = (int) floorf (y / FPA_LAND_CELL + 0.5f);
		p = land_anydug ? FPA_DugPiece (ix, iy, false) : NULL;
		return p && p->is[DUG_I (ix, iy)] && fabsf (p->up[DUG_I (ix, iy)]) > 0.3f;
	}
	if (!fpa_land.on || ix < 0 || iy < 0 || ix > fpa_land.w || iy > fpa_land.h)
		return false;
	return fabsf (fpa_land.v[iy * (fpa_land.w + 1) + ix][0] - fpa_land.v[iy * (fpa_land.w + 1) + ix][3]) > 0.3f;
}

int FPA_LandMat (float x, float y)
{
	int		ix = (int) floorf ((x - fpa_land.org[0]) / FPA_LAND_CELL + 0.5f), iy = (int) floorf ((y - fpa_land.org[1]) / FPA_LAND_CELL + 0.5f), k, best = -1, most, turf = 255;
	byte	*m, far_[4];

	if (fpa_land.follows && (FPA_FarApart () || ix < 0 || iy < 0 || ix > fpa_land.w || iy > fpa_land.h))
	{
		const dugpiece_t	*p;
		ix = (int) floorf (x / FPA_LAND_CELL + 0.5f);
		iy = (int) floorf (y / FPA_LAND_CELL + 0.5f);
		p = land_anydug ? FPA_DugPiece (ix, iy, false) : NULL;
		if (p && p->is[DUG_I (ix, iy)])
			memcpy (far_, p->mat[DUG_I (ix, iy)], 4);
		else
			FPA_FarMats (ix * (float) FPA_LAND_CELL, iy * (float) FPA_LAND_CELL, FPA_FarZ (ix * (float) FPA_LAND_CELL, iy * (float) FPA_LAND_CELL), far_);
		m = far_;
	}
	else if (!fpa_land.on || ix < 0 || iy < 0 || ix > fpa_land.w || iy > fpa_land.h)
		return -1;
	else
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
	if (!fpa_land.on || q_min (start[2], end[2]) + foot > (fpa_far ? q_max (FPA_FarHigh (), fpa_land.highest) : fpa_land.highest) + 200.f)	// (a stone may lie on the highest land)
		return;
	FPA_StonesNear (q_min (start[0], end[0]) - r - 5.f, q_min (start[1], end[1]) - r - 5.f, q_max (start[0], end[0]) + r + 5.f, q_max (start[1], end[1]) + r + 5.f);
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
	{	// too steep to walk up: a wall, which a body may step up on. It faces away from where all that is
		// higher lies: a stone's own side is ragged, and one caught in its nooks instead of sliding by
		float	from[2] = {0.f, 0.f}, z = trace->endpos[2] + foot;
		for (i = 0; i < 48; i++)
		{
			float	a = i * (float) M_PI / 8.f, m = r + (i / 16) * 2.f, c = cosf (a), s = sinf (a);
			float	h = q_max (FPA_LandZ (at[0] + c * m, at[1] + s * m), FPA_StoneZ (at[0] + c * m, at[1] + s * m)) - z;
			h = CLAMP (0.f, h, 18.f);
			from[0] -= c * h;
			from[1] -= s * h;
		}
		if (from[0] * d[0] + from[1] * d[1] < 0.f)
		{
			n[0] = from[0];
			n[1] = from[1];
		}
		l = sqrt (n[0] * n[0] + n[1] * n[1]);
		n[2] = 0.f;
	}
	for (k = 0; k < 3; k++)
		trace->plane.normal[k] = n[k] / l;
	trace->plane.dist = DotProduct (trace->endpos, trace->plane.normal);
}

/*
=============
FPA_LandStride

A leg reaches over what is steep but low: a cobble's side, a ledge's round edge. A body moves
less than a unit a frame, so it always comes to stand on that side before it is over it, and
used to be put back each time (user, 2026-12-26: "the rocks in the river are very hard to walk
over realistically I kept getting stuck"). It may go on if within a stride there is a place to
set the foot, no more than a step above or below where it came from, with nothing higher on the way.
=============
*/
#define FPA_STRIDE	20.f		// units, 70 cm
#define FPA_STEP	18.f		// as STEPSIZE (sv_phys.c)

qboolean FPA_LandStride (edict_t *ent, const vec3_t from, const vec3_t vel)
{
	float	speed = sqrtf (vel[0] * vel[0] + vel[1] * vel[1]), foot = from[2] + ent->v.mins[2], r = q_min (FPA_FEET, -ent->v.mins[0]), d;
	float	*at = ent->v.origin;

	if (!fpa_land.on || speed < 1.f)
		return false;
	d = FPA_STRIDE + r + 4.f;
	FPA_StonesNear (at[0] - d, at[1] - d, at[0] + d, at[1] + d);
	for (d = 0.f; d <= FPA_STRIDE; d += 2.f)
	{
		float	z = FPA_FootUnder (at[0] + vel[0] / speed * d, at[1] + vel[1] / speed * d, r);
		float	on = FPA_FootUnder (at[0] + vel[0] / speed * (d + 2.f), at[1] + vel[1] / speed * (d + 2.f), r);
		if (z - foot > FPA_STEP || z - foot < -FPA_STEP)
			return false;
		if (fabsf (on - z) <= 2.f)
			return true;
	}
	return false;
}

/*
=============
FPA_LandWalk

A body that walked stays on the land as it falls away before it, instead of leaping from each
rise; and one that earth has been thrown over stands on top of it. One that rests on what is steep
and slides no more (a stone's rim, a cleft) stands there: held for falling, it could neither step nor jump.
=============
*/
void FPA_LandWalk (edict_t *ent, qboolean wasonground, const vec3_t from)
{
	float	z, foot = ent->v.origin[2] + ent->v.mins[2];
	vec3_t	moved;

	VectorSubtract (ent->v.origin, from, moved);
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
		if (trace.fraction == 1.f || (trace.plane.normal[2] <= 0.7f && !FPA_LandStride (ent, ent->v.origin, ent->v.velocity)))
			return;
		VectorCopy (trace.endpos, ent->v.origin);
		ent->v.velocity[2] = 0.f;
		ent->v.flags = (int) ent->v.flags | FL_ONGROUND;
		ent->v.groundentity = EDICT_TO_PROG (trace.ent);
	}
	else if (!((int) ent->v.flags & FL_ONGROUND) && ent->v.velocity[2] <= 0.f && foot - z < 0.1f && VectorLength (moved) < 5.f * host_frametime)
	{
		ent->v.velocity[2] = 0.f;
		ent->v.flags = (int) ent->v.flags | FL_ONGROUND;
		ent->v.groundentity = EDICT_TO_PROG (qcvm->edicts);
	}
}

/*
=============
Digging

A stroke of the shovel takes 36 liters of ground, a hole about a meter across and 12 cm deep, in
real time by what the ground is (fpa_digspeed quickens it, for testing). The earth stays on the
blade, to be carried about, till the player clicks again: then it is tossed where they look
(user, 2026-12-25: "after dig player should choose where to drop dirt with another click"),
never less nor more than was taken, and lands on whatever is there ("Thrown earth" below). A cut bank stands steeply, thrown earth lies at the slope
loose earth does; past that it slides.
=============
*/
#define DIG_LITERS		175.6f		// 8 liters in cubic units
#define DIG_STROKE		4.5f		// times that a stroke (user, 2026-12-26: "a little more dirt each time"; tiers of tools will set it)
#define DIG_CUT			0.34f		// where in a stroke the ground is cut, where it is carried, and the earth let go (shovel_blend.py)
#define DIG_CARRY		(21.f / 32.f)
#define DIG_THROW		0.82f
#define DIG_TOSS		0.6f		// seconds from the click to the shovel's rest
#define DIG_LIFT		0.6f		// seconds from the cut till the load is up, whatever the ground (user, 2026-12-27: "takes too long and will get tedious")
#define DIG_FAR			140.f		// from the eye: how far the earth can be tossed, 5 m
#define DIG_REACH		68.f		// from the eye: 2.4 m, looking down before one's feet
#define DIG_ARMS		44.f		// how far of that the arms and the shovel reach; for the rest the digger leans and steps in
#define DIG_SNOW		5.5f		// how deep a stroke goes into snow, which comes easier
#define DIG_DROP		1.25f		// seconds to pour the load out (user, 2026-12-28: "the pour dirt is a weird fast motion")
#define DIG_DROPS		0.34f		// from where to where in that it slides off the blade (shovel_blend.py)
#define DIG_DROPPED		0.66f
#define DIG_POURS		8.f			// how much nearer the digger's body the blade is held then than the place, so that it is over it
#define DIG_PRY			1.7f		// seconds to rock the blade among a plant's roots
#define DIG_BANK		17.f		// the most a corner stands above the next: cut ground, 65 degrees
#define DIG_LOOSE		7.f			// thrown earth, 41

cvar_t	fpa_digspeed = {"fpa_digspeed", "1", CVAR_NONE};	// how many times faster than life, for testing

static qboolean	fpa_tosskey;				// that which throws the load is down
static qboolean	fpa_digkey, fpa_shovel;		// the key is down; the shovel is equipped
static qboolean	fpa_shovelswings;			// the attack button swings it instead of digging
static float	fpa_shovelswing = -1.f;		// how far through a swing, 0-1
static float	fpa_digheld;				// seconds the key has been down, by the game's clock, which a hitch can't stretch
#define SHOVEL_SWING	0.55f		// a swing's seconds
#define DIG_TAP			0.25		// a shorter press of the key only takes the shovel up or puts it away
static struct
{
	qboolean	on, cut, thrown, inhand;
	qboolean	snow, tosses;		// it digs snow; the load is to be thrown, not dropped
	qboolean	pile;				// it takes up what was thrown there and lies on something
	double		again;				// a click while it was busy: when
	float		drop;				// through letting it fall, 0-1
	qboolean	loaded, spent;		// earth on the blade, waiting; this press of the button has done its work
	float		wet;				// the earth on the blade, 0-1
	float		t, takes, much;		// through the stroke 0-1; seconds; liters over 8
	float		load;				// what was on the blade when he began to pour it out
	float		at[3], dist, got;	// where (its height only for a pile); how far from the eye; cubic units on the blade
	byte		mat[4];				// of what
	string_t	was;				// what was in the hands
	float		pry;				// through loosening a plant's roots, 0-1
	int			plant, side;		// the one loosened, dug round or carried, 0 none, else its number and one; which side of it, 100 it comes up
} fpa_dig;
static qboolean	fpa_tosswas;

static float	fpa_soaked;			// the ground, by the rain, 0-1

static void FPA_DigDown_f (void)
{
	if (!fpa_digkey)
		fpa_digheld = 0.f;
	fpa_digkey = true;
	FPA_AxeAway ();
}

// for the axe (fpa_fell.c); not while there is earth on it, or a plant
qboolean FPA_ShovelAway (void)
{
	if (fpa_dig.on || fpa_dig.loaded || fpa_dig.pry > 0.f)
		return false;
	if (fpa_dig.inhand)
		svs.clients[0].edict->v.weaponmodel = fpa_dig.was;
	fpa_dig.inhand = fpa_shovel = fpa_digkey = false;
	fpa_shovelswing = -1.f;
	return true;
}

static void FPA_DigUp_f (void)
{
	if (fpa_digkey && fpa_digheld < DIG_TAP && !fpa_dig.spent && !fpa_dig.loaded)
		fpa_shovel = !fpa_shovel;
	fpa_digkey = false;
}

static void FPA_TossDown_f (void)
{
	fpa_tosskey = true;
}

static void FPA_TossUp_f (void)
{
	fpa_tosskey = false;
}

static void FPA_ShovelMode_f (void)
{
	if (!FPA_AxeMode () && fpa_shovel)
		fpa_shovelswings = !fpa_shovelswings;
}

// testing aids: fpa_plantup <command> runs it only while a plant is carried, fpa_plantset only once one has been set down since
static void FPA_PlantTest_f (void)
{
	static qboolean	was;
	qboolean		up = fpa_dig.plant && FPA_PlantUp (fpa_dig.plant - 1), set = !strcmp (Cmd_Argv (0), "fpa_plantset");

	if (set ? was && !up : up)
		Cbuf_InsertText (va ("%s\n", Cmd_Args ()));
	was = up || (was && !set);
}

void FPA_DigInit (void)
{
	Cmd_AddCommand ("fpa_plantup", FPA_PlantTest_f);
	Cmd_AddCommand ("fpa_plantset", FPA_PlantTest_f);
	Cmd_AddCommand ("fpa_shovelmode", FPA_ShovelMode_f);
	Cmd_AddCommand ("+fpa_dig", FPA_DigDown_f);
	Cmd_AddCommand ("-fpa_dig", FPA_DigUp_f);
	Cmd_AddCommand ("+fpa_toss", FPA_TossDown_f);
	Cmd_AddCommand ("-fpa_toss", FPA_TossUp_f);
	Cvar_RegisterVariable (&fpa_digspeed);
}

float FPA_DigFraction (void)
{
	return fpa_dig.on && !fpa_dig.loaded ? fpa_dig.t : -1.f;
}

// frames 0-32 of its model are a stroke, 32-48 a swing, 49-65 the load let fall, 66-90 roots loosened (shovel_blend.py)
float FPA_ShovelFrame (void)
{
	if (FPA_AxeFrame () >= 0.f)
		return FPA_AxeFrame ();
	return fpa_dig.pry > 0.f ? 66.f + fpa_dig.pry * 24.f : fpa_dig.drop > 0.f ? 49.f + fpa_dig.drop * 16.f : fpa_dig.on ? fpa_dig.t * 32.f : fpa_shovelswing >= 0.f ? 32.f + fpa_shovelswing * 16.f : -1.f;
}

float FPA_DigLean (void)
{
	float	f = fpa_dig.t, u = CLAMP (0.f, (f - 0.04f) / 0.20f, 1.f) * CLAMP (0.f, (0.62f - f) / 0.18f, 1.f);
	float	push = CLAMP (0.f, 1.f - fabsf (f - DIG_CUT) / 0.10f, 1.f);		// his weight on it, and the blade goes in
	if (FPA_AxeFrame () >= 0.f)
		return FPA_AxeLean ();
	push *= push * (3.f - 2.f * push);
	if (fpa_dig.drop > 0.f)		// he holds it out over the place
	{
		u = CLAMP (0.f, fpa_dig.drop / 0.3f, 1.f) * CLAMP (0.f, (1.f - fpa_dig.drop) / 0.34f, 1.f);
		return u * u * (3.f - 2.f * u) * CLAMP (-DIG_POURS, fpa_dig.dist - DIG_ARMS - DIG_POURS, 24.f);
	}
	if (fpa_dig.pry > 0.f)
	{
		u = CLAMP (0.f, fpa_dig.pry / 0.25f, 1.f) * CLAMP (0.f, (1.f - fpa_dig.pry) / 0.2f, 1.f);
		push = 0.3f * CLAMP (0.f, 1.f - fabsf (fpa_dig.pry - 0.30f) / 0.05f, 1.f);
	}
	return fpa_dig.on || fpa_dig.pry > 0.f ? u * u * (3.f - 2.f * u) * CLAMP (0.f, fpa_dig.dist - DIG_ARMS, 24.f) + 5.f * push : 0.f;
}

int FPA_ShovelSkin (void)
{
	return fpa_dig.on && fpa_dig.mat[FPA_SNOW] > 127;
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

static int FPA_PileAt (const vec3_t eye, const vec3_t fwd, float far_);

// The snow's or the ground's own place there is what he digs
static void FPA_DigSnowAt (float x, float y, float dist)
{
	fpa_dig.snow = true;
	fpa_dig.at[0] = x;
	fpa_dig.at[1] = y;
	fpa_dig.dist = dist;
	VectorSet (fpa_dig.mat, 0, 0, 0);
	fpa_dig.mat[FPA_SNOW] = 255;
	fpa_dig.takes = 1.5f / q_max (fpa_digspeed.value, 0.01f);
	fpa_dig.much = CLAMP (DIG_STROKE, 0.5f * DIG_STROKE / fpa_dig.takes, 18.f);
	fpa_dig.takes = q_max (fpa_dig.takes, 0.5f);
}

// the ground itself at a place, by what it is
static void FPA_DigLandAt (float x, float y, float dist)
{
	byte	*m;
	float	z, *v, secs;
	int		i, k;

	fpa_dig.at[0] = x;
	fpa_dig.at[1] = y;
	fpa_dig.dist = dist;
	i = (int) ((x - fpa_land.org[0]) / FPA_LAND_CELL + 0.5f);
	k = (int) ((y - fpa_land.org[1]) / FPA_LAND_CELL + 0.5f);
	m = fpa_land.mat[k * (fpa_land.w + 1) + i];
	v = fpa_land.v[k * (fpa_land.w + 1) + i];
	memcpy (fpa_dig.mat, m, 3);
	fpa_dig.mat[FPA_SNOW] = 0;
	z = m[FPA_EARTH] + m[FPA_SAND] + m[FPA_STONY];
	fpa_dig.mat[FPA_EARTH] = q_min (255, m[FPA_EARTH] + 255 - (int) z);		// under turf is earth
	// the roots of turf hold, stones stop the blade; earth thrown up is loose, or loosened round a plant
	secs = (4.f * m[FPA_EARTH] + 3.f * m[FPA_SAND] + 8.f * m[FPA_STONY] + 6.f * (255.f - z)) / 255.f;
	if (v[0] > v[3] + 1.f || fpa_dig.plant)
		secs = q_min (secs, 2.5f);
	fpa_dig.takes = secs / q_max (fpa_digspeed.value, 0.01f);
	fpa_dig.much = CLAMP (DIG_STROKE, 0.5f * DIG_STROKE / fpa_dig.takes, 18.f);		// faster than half a second: more at a time
	fpa_dig.takes = q_max (fpa_dig.takes, 0.5f);
}

// What the digger looks at: a plant whose roots are loose, what was thrown there before, snow, or ground. Who looks farther
// ahead than the shovel reaches digs as far that way as it does reach
static qboolean FPA_DigAim (edict_t *ent)
{
	vec3_t	eye, end, fwd, right, up;
	trace_t	trace;
	float	z, secs;
	int		i;

	VectorAdd (ent->v.origin, ent->v.view_ofs, eye);
	AngleVectors (ent->v.v_angle, fwd, right, up);
	fpa_dig.plant = 0;
	if (FPA_PlantLoose (i = FPA_PlantAt (eye, fwd, DIG_REACH)))
	{
		float	flat = fwd[0] * fwd[0] + fwd[1] * fwd[1], ball = FPA_PlantBall (i, up), t = fwd[2] < -0.05f ? (up[2] - eye[2]) / fwd[2] : 0.f;
		// where his look meets the ground it stands on, or the plant
		VectorMA (eye, t, fwd, end);
		if (t <= 0.f || (end[0] - up[0]) * (end[0] - up[0]) + (end[1] - up[1]) * (end[1] - up[1]) > (ball + 24.f) * (ball + 24.f) || flat < 1e-4f)
			VectorCopy (up, end);
		fpa_dig.side = FPA_PlantSide (i, end, eye);
		if (fpa_dig.side >= 0 && FPA_LandZ (end[0], end[1]) != FPA_NO_LAND)
		{
			fpa_dig.plant = i + 1;
			fpa_dig.snow = fpa_dig.pile = false;
			end[2] = FPA_LandZ (end[0], end[1]);
			VectorSubtract (end, eye, up);
			FPA_DigLandAt (end[0], end[1], VectorLength (up));
			return true;
		}
	}
	VectorMA (eye, DIG_REACH, fwd, end);
	trace = SV_Move (eye, vec3_origin, vec3_origin, end, MOVE_NOMONSTERS, ent);
	if (trace.fraction == 1.f && fwd[2] < -0.17f)		// (10 degrees down)
	{
		float	flat = 50.f / sqrtf (fwd[0] * fwd[0] + fwd[1] * fwd[1] + 1e-6f);
		VectorSet (end, eye[0] + fwd[0] * flat, eye[1] + fwd[1] * flat, eye[2] - 80.f);
		up[2] = eye[2];
		up[0] = end[0];
		up[1] = end[1];
		if (SV_Move (eye, vec3_origin, vec3_origin, up, MOVE_NOMONSTERS, ent).fraction == 1.f)
		{
			trace = SV_Move (up, vec3_origin, vec3_origin, end, MOVE_NOMONSTERS, ent);
			VectorSubtract (trace.endpos, eye, fwd);
			VectorNormalize (fwd);
			VectorMA (eye, DIG_REACH + 14.f, fwd, end);
			trace = SV_Move (eye, vec3_origin, vec3_origin, end, MOVE_NOMONSTERS, ent);
		}
	}
	VectorSubtract (trace.endpos, eye, end);
	secs = VectorLength (end);		// how far off it is
	fpa_dig.snow = fpa_dig.pile = false;
	// what lies on top comes first: what was thrown there
	i = FPA_PileAt (eye, fwd, secs);
	if (i)
		return true;
	// then the snow, till the ground under it is bare
	for (i = 1; i <= (int) (secs + 0.5f); i++)
	{
		vec3_t	p;
		float	over;
		VectorMA (eye, (float) i, fwd, p);
		z = FPA_SnowBase (p[0], p[1]);
		if (z == FPA_NO_LAND || p[2] - z > 100.f || (over = FPA_SnowOver (p[0], p[1])) < 1.f || p[2] > z + over)
			continue;
		if (p[2] < z - 2.f)
			break;
		FPA_DigSnowAt (p[0], p[1], i);
		return true;
	}
	z = FPA_LandZ (trace.endpos[0], trace.endpos[1]);
	if (trace.fraction == 1.f || z == FPA_NO_LAND || fabsf (trace.endpos[2] - z) > 5.f)		// (on a steep bank it is off by a little)
		return false;
	FPA_DigLandAt (trace.endpos[0], trace.endpos[1], secs);
	return true;
}

/*
=============
Thrown earth

What leaves the shovel is so many clods, each a body of its own that holds its share of the load
and flies, falls and lands by itself; what one sees of it in the air is grains and dust, or strings of
mud (r_part.c R_FPAEarth), and where it lies a loose pile or a splat (clod.mdl). It lands on whatever is there (user, 2026-12-26: "should be able to
throw dirt anywhere"). On open land it joins the land. On a floor or a stone it lies, and what
lands by it joins it in a heap. On a wall, a tree or a ceiling dry earth breaks off and falls;
of wet earth a part sticks, by how wet it is, and of that some holds, some slides down and some
lets go after a while. On a fire it damps it (gl_rlight.c FPA_FireEarth). Nothing is lost: the
volumes always add up to what was dug.
=============
*/
#define FPA_MAX_CLODS	512
#define CLOD_GRAVITY	275.f		// 28 units a meter
#define CLOD_WET		0.4f		// from here on it looks wet and sticks well

typedef struct
{
	entity_t	ent;
	enum {CLOD_NONE, CLOD_FLIES, CLOD_LIES, CLOD_STICKS, CLOD_FLOATS} is;		// floats: snow, till it has melted
	vec3_t		pos, vel, n;		// n: out of what bears it
	float		vol, shown;			// cubic units; as drawn, which follows
	float		wet, age;
	float		slides, holds;		// how fast it slides down; seconds till it lets go, 0 never
	float		slid;				// how far since it last left some behind
	float		sinks;				// how fast it goes down in water
	float		most;				// how big the heap has been
	int			shape;
	byte		mat[4];
	qboolean	burnt, sunk;		// has fallen on a fire; into water
	qboolean	onsnow, melts;		// lies on the snow; is snow, and it is warm there
	float		snowed;				// how deep the snow was then, cm
	edict_t		*on;				// what it sticks to, the world or a door, and where that was
	float		onat;
} fpaclod_t;
static fpaclod_t	fpa_clods[FPA_MAX_CLODS];
static struct {float x, y, wide, vol, mat[3], age;} fpa_pile;	// come down on the land, and not yet part of it
#define RND()	(rand () / (float) RAND_MAX)

static fpaclod_t *FPA_NewClod (const fpaclod_t *like)
{
	static int	next;
	int			i;
	fpaclod_t	*c = NULL;

	for (i = 0; i < FPA_MAX_CLODS && !c; i++)
		if (!fpa_clods[i].is)
			c = &fpa_clods[i];
	if (!c)		// all in use: the one that has been there longest
		c = &fpa_clods[next++ % FPA_MAX_CLODS];
	if (like)
		*c = *like;
	else
		memset (c, 0, sizeof (*c));
	c->shape = rand () & 3;
	c->age = 0.f;
	return c;
}

static void FPA_ClodsClear (void)
{
	memset (fpa_clods, 0, sizeof (fpa_clods));
	memset (&fpa_pile, 0, sizeof (fpa_pile));
}

static void FPA_RainMark (int x0, int y0, int x1, int y1);

static void FPA_PileLay (void)
{
	byte	mat[4] = {0, 0, 0, 0};
	int		i;

	if (fpa_pile.vol > 0.f)
	{
		for (i = 0; i < 3; i++)
			mat[i] = (byte) (fpa_pile.mat[i] / fpa_pile.vol + 0.5f);
		// as steep as loose earth lies (35 degrees), or as wide as it came down
		float	r = q_max (q_max (9.f, 1.12f * cbrtf (fpa_pile.vol)), 1.6f * sqrtf (fpa_pile.wide / fpa_pile.vol));
		FPA_SnowTake (fpa_pile.x, fpa_pile.y, r, 100.f);		// (what little there was)
		if (FPA_LandHeap (fpa_pile.x, fpa_pile.y, r, fpa_pile.vol, mat))
		{
			int		x = (int) ((fpa_pile.x - fpa_land.org[0]) / FPA_LAND_CELL), y = (int) ((fpa_pile.y - fpa_land.org[1]) / FPA_LAND_CELL);
			FPA_RainMark (x - 6, y - 6, x + 6, y + 6);
		}
	}
	memset (&fpa_pile, 0, sizeof (fpa_pile));
}

static void FPA_ClodToLand (fpaclod_t *c)
{
	float	all = fpa_pile.vol + c->vol;
	int		i;

	if (c->mat[FPA_SNOW] > 127)
	{
		if (!c->sunk && fpa_snowdepth.value >= 1.f)		// (else it has melted at once)
			FPA_SnowLay (c->pos[0], c->pos[1], c->vol);
		c->is = CLOD_NONE;
		return;
	}
	if (fpa_pile.vol > 0.f && fabsf (c->pos[0] - fpa_pile.x) + fabsf (c->pos[1] - fpa_pile.y) > 36.f)
	{
		FPA_PileLay ();
		all = c->vol;
	}
	{
		float	dx = c->pos[0] - fpa_pile.x, dy = c->pos[1] - fpa_pile.y;
		if (fpa_pile.vol > 0.f)
			fpa_pile.wide += (dx * dx + dy * dy) * fpa_pile.vol * c->vol / all;
		fpa_pile.x += dx * c->vol / all;
		fpa_pile.y += dy * c->vol / all;
	}
	for (i = 0; i < 3; i++)
		fpa_pile.mat[i] += c->mat[i] * c->vol;
	fpa_pile.vol = all;
	c->is = CLOD_NONE;
}

static float FPA_HeapSize (const fpaclod_t *c)		// its half width, the grains or drops round it included
{
	return cbrtf (c->shown) * (c->is == CLOD_STICKS ? (c->shape == 3 ? 1.5f : 1.9f) : c->wet >= CLOD_WET ? 1.75f : 1.88f);
}

float FPA_SkyOver (const vec3_t at)
{
	vec3_t	from = {at[0], at[1], at[2] + 1.f}, to = {at[0], at[1], at[2] + 600.f};
	trace_t	trace = SV_Move (from, vec3_origin, vec3_origin, to, MOVE_NOMONSTERS, svs.clients[0].edict);
	to[2] = trace.endpos[2] + 2.f;
	return trace.fraction == 1.f || Mod_PointInLeaf (to, sv.worldmodel)->contents == CONTENTS_SKY ? 1.f : 0.f;
}

static void FPA_ClodLies (fpaclod_t *c, const vec3_t n)
{
	int		i, k;

	VectorCopy (n, c->n);
	VectorCopy (vec3_origin, c->vel);
	c->is = CLOD_LIES;
	c->shown = 0.1f * c->vol;		// it grows as the grains come down
	for (i = 0; i < FPA_MAX_CLODS; i++)
	{
		fpaclod_t	*h = &fpa_clods[i];
		float		dx = c->pos[0] - h->pos[0], dy = c->pos[1] - h->pos[1], reach;
		if (h == c || h->is != CLOD_LIES || h->vol > 3000.f || fabsf (c->pos[2] - h->pos[2]) > (c->onsnow ? 6.f : 2.f) || DotProduct (n, h->n) < 0.98f
			|| h->onsnow != c->onsnow || (h->mat[FPA_SNOW] ^ c->mat[FPA_SNOW]) > 127)
			continue;
		reach = 1.1f * cbrtf (h->vol + c->vol);
		if (dx * dx + dy * dy > reach * reach)
			continue;
		h->pos[0] += dx * c->vol / (h->vol + c->vol);
		h->pos[1] += dy * c->vol / (h->vol + c->vol);
		h->wet += (c->wet - h->wet) * c->vol / (h->vol + c->vol);
		for (k = 0; k < 4; k++)
			h->mat[k] = (byte) (h->mat[k] + (c->mat[k] - h->mat[k]) * c->vol / (h->vol + c->vol) + 0.5f);
		h->vol += c->vol;
		c->is = CLOD_NONE;
		return;
	}
}

static qboolean FPA_OnLand (const vec3_t at)
{
	float	z = FPA_LandZ (at[0], at[1]);
	return z != FPA_NO_LAND && fabsf (at[2] - z) < 1.5f;
}

// changes when it moves or turns
static float FPA_MoverAt (const edict_t *e)
{
	return e->v.origin[0] + 1.3f * e->v.origin[1] + 1.7f * e->v.origin[2] + e->v.angles[0] + 1.3f * e->v.angles[1];
}

static trace_t FPA_ClodMove (vec3_t from, vec3_t to, edict_t *ent)
{
	trace_t	trace = SV_Move (from, vec3_origin, vec3_origin, to, MOVE_NOMONSTERS, ent);
	FPA_StemClip (from, to, &trace);
	return trace;
}

// what one sees of that: grains knocked loose and dust, or mud flung out along the surface
static void FPA_ClodBursts (const fpaclod_t *c, const vec3_t n, float into)
{
	qboolean	wet = c->wet >= CLOD_WET;
	int			i, k, num = (int) ((wet ? 14.f : 10.f) * q_min (1.f, c->vol / 40.f) + 0.5f);
	float		open = FPA_SkyOver (c->pos), hard = CLAMP (0.3f, -into / 200.f, 1.f);

	for (i = 0; i < num; i++)
	{
		vec3_t	d, vel;
		float	a;
		for (k = 0; k < 3; k++)
			d[k] = RND () + RND () - 1.f;
		a = DotProduct (d, n);
		for (k = 0; k < 3; k++)
			vel[k] = (d[k] - n[k] * a) * 130.f * hard + n[k] * (10.f + 60.f * RND ()) * hard + 0.12f * (c->vel[k] - n[k] * into);
		R_FPAEarth (c->pos, vel, 0.f, wet ? pt_mud : pt_grain, c->mat, open);
		if (!wet && i < 5 && RND () > c->wet / CLOD_WET)
		{
			VectorScale (vel, 0.7f, vel);
			R_FPAEarth (c->pos, vel, 6.f, pt_dust, c->mat, open);
		}
	}
}

// what a trunk or a heavy thing knocks up where it lands: dust off dry earth and sand, little of it off
// turf, none off wet ground, which spatters; snow flies up in a cloud. hard 0-1, wide the thing's half width
void FPA_GroundDust (const vec3_t at, float hard, float wide)
{
	int			on = FPA_LandMat (at[0], at[1]), i, dust, grains;
	float		wet = fpa_soaked, open = FPA_SkyOver (at), snow = FPA_SnowOver (at[0], at[1]), z = FPA_WaterZ (at[0], at[1]);
	byte		mat[4] = {on < 0 || on == FPA_EARTH ? 200 : 40, on == FPA_SAND ? 230 : 0, on == FPA_STONY ? 200 : 0, 0};

	if (z != FPA_NO_LAND && z > at[2] - 2.f)
		return;		// (into water)
	if (snow > 1.f)
	{	// (off the top of it, however deep the thing went in)
		z = FPA_LandZ (at[0], at[1]) + snow;
		mat[FPA_SNOW] = 255;
		wet = fpa_temp.value > 0.f ? 0.4f : 0.f;
	}
	dust = (int) ((snow > 1.f ? 14.f : on < 0 ? 2.f : 4.f) * hard * (0.5f + 0.15f * wide) * q_max (0.f, 1.f - 2.5f * wet) + RND ());
	grains = (int) ((on < 0 && snow <= 1.f ? 2.f : 5.f) * hard * (0.5f + 0.15f * wide) + RND ());
	for (i = 0; i < dust + grains; i++)
	{
		float	a = 2.f * (float) M_PI * RND (), s = (30.f + 90.f * RND ()) * (0.3f + 0.7f * hard);
		vec3_t	from = {at[0] + cosf (a) * wide * 0.7f, at[1] + sinf (a) * wide * 0.7f, q_max (at[2], z != FPA_NO_LAND && snow > 1.f ? z : FPA_LandZ (at[0], at[1])) + 1.f}, vel = {cosf (a) * s, sinf (a) * s, (i < dust ? 0.25f : 0.8f) * s};
		particle_t	*p = R_FPAEarth (from, vel, 8.f, i < dust ? pt_dust : wet >= CLOD_WET ? pt_mud : pt_grain, mat, open);
		if (p && i < dust)
			p->size *= (0.8f + 0.7f * hard) * (snow > 1.f ? 1.6f : 1.2f);
	}
}

// for the grains and drops themselves
static float FPA_GrainMove (vec3_t from, vec3_t to, vec3_t at, vec3_t n)
{
	trace_t	trace = FPA_ClodMove (from, to, svs.clients[0].edict);
	VectorCopy (trace.endpos, at);
	VectorCopy (trace.plane.normal, n);
	return trace.startsolid ? -1.f : trace.fraction;
}

// it struck something: true if it goes on moving
static qboolean FPA_ClodStrikes (fpaclod_t *c, const trace_t *trace, edict_t *ent)
{
	const float	*n = trace->plane.normal;
	float		into = DotProduct (c->vel, n), sticks, r;
	fpaclod_t	*s;
	int			i;

	VectorMA (trace->endpos, 0.3f, n, c->pos);
	if (into < -60.f)
		FPA_ClodBursts (c, n, into);
	if (FPA_OnLand (trace->endpos))
	{
		FPA_ClodToLand (c);
		return false;
	}
	if (n[2] >= 0.6f)
	{
		if ((into > -40.f && VectorLength (c->vel) < 60.f) || c->wet >= CLOD_WET || c->age > 5.f)
		{
			float	reach = 0.35f * FPA_HeapSize (c);
			for (i = 0; i < 4 && c->age < 5.f; i++)
			{	// on a narrow ledge it topples off
				vec3_t	from = {c->pos[0] + (i == 0 ? reach : i == 1 ? -reach : 0.f), c->pos[1] + (i == 2 ? reach : i == 3 ? -reach : 0.f), c->pos[2] + 1.f}, to;
				VectorCopy (from, to);
				to[2] -= 2.f + 2.f * reach;
				if (FPA_ClodMove (from, to, ent).fraction < 1.f)
					continue;
				VectorSet (c->vel, (from[0] - c->pos[0]) / reach * 30.f, (from[1] - c->pos[1]) / reach * 30.f, 10.f);
				return true;
			}
			VectorCopy (trace->endpos, c->pos);
			FPA_ClodLies (c, n);
			return false;
		}
		for (i = 0; i < 3; i++)
			c->vel[i] = (c->vel[i] - n[i] * into) * 0.45f - n[i] * into * 0.18f;
		return true;
	}
	sticks = c->wet < CLOD_WET ? 0.f : CLAMP (0.f, 1.1f * c->wet - 0.15f + 0.5f * (RND () - 0.5f), 1.f) * (n[2] < -0.6f ? 0.6f : 1.f);
	if (sticks * c->vol > 8.f)
	{
		if ((1.f - sticks) * c->vol < 8.f)
			sticks = 1.f;
		s = sticks < 1.f ? FPA_NewClod (c) : c;
		s->is = CLOD_STICKS;
		s->vol = c->vol * sticks;
		s->shown = 0.4f * s->vol;
		s->shape = rand () % 3;
		VectorCopy (trace->endpos, s->pos);
		VectorCopy (n, s->n);
		s->on = trace->ent;
		s->onat = FPA_MoverAt (s->on);
		s->slides = s->holds = s->slid = 0.f;
		for (i = 0; i < FPA_MAX_CLODS; i++)
		{	// into a splat already there, if it strikes near its middle
			fpaclod_t	*h = &fpa_clods[i];
			vec3_t		d;
			if (h == s || h->is != CLOD_STICKS || h->shape == 3 || (h->mat[FPA_SNOW] ^ s->mat[FPA_SNOW]) > 127 || h->on != s->on || h->vol > 400.f || DotProduct (h->n, n) < 0.95f)
				continue;
			VectorSubtract (s->pos, h->pos, d);
			if (DotProduct (d, d) > 0.4f * FPA_HeapSize (h) * FPA_HeapSize (h))
				continue;
			h->vol += s->vol;
			s->is = CLOD_NONE;
			break;
		}
		r = RND ();
		if (!s->is)
			;
		else if (n[2] < -0.6f || r > 0.75f)
			s->holds = 0.5f + 6.f * RND () * RND ();
		else if (r > 0.35f)
		{	// the splat stays, and a part of it runs down
			fpaclod_t	*run = FPA_NewClod (s);
			run->shape = 3;
			run->vol = run->shown = 0.35f * s->vol;
			s->vol -= run->vol;
			run->slides = (6.f + 16.f * RND ()) * c->wet;
		}
		if (s == c)
			return false;
		c->vol -= s->vol;
		c->shown = c->vol;
	}
	for (i = 0; i < 3; i++)		// what is left drops off it
		c->vel[i] = (c->vel[i] - n[i] * into) * 0.4f + n[i] * (8.f + 14.f * RND ());
	return true;
}

// a clod set flying, as one sees it: a swarm of num grains, or half as many drops drawn out in a string
static void FPA_ClodSeen (const fpaclod_t *c, int num)
{
	qboolean	wet = c->wet >= CLOD_WET;
	float		open = FPA_SkyOver (c->pos);
	int			i, k;

	num = wet ? q_max (8, num / 2) : num;
	for (i = 0; i < num; i++)
	{
		float		back = wet ? 0.3f * i / num : 0.24f * (RND () - 0.5f);
		vec3_t		at, vel;
		particle_t	*p;
		for (k = 0; k < 3; k++)
		{
			at[k] = c->pos[k] + (wet ? 2.f : 6.f) * (RND () - 0.5f);
			vel[k] = c->vel[k] * (1.f - back);
		}
		p = R_FPAEarth (at, vel, wet ? 5.f : 13.f, wet ? pt_mud : pt_grain, c->mat, open);
		if (p && wet)
			p->size = 0.9f * (1.f - (float) i / num) * (0.4f + 0.8f * RND ()) + 0.22f;
		VectorCopy (c->pos, at);
		if (p)
			VectorCopy (at, p->was);
	}
}

// snow in water lies on it and goes where it goes
static void FPA_ClodFloats (fpaclod_t *c, float water)
{
	int		i;

	c->is = CLOD_FLOATS;
	c->pos[2] = water;
	c->shown = 0.3f * c->vol;
	VectorSet (c->n, 0.f, 0.f, 1.f);
	for (i = 0; i < FPA_MAX_CLODS; i++)
	{
		fpaclod_t	*h = &fpa_clods[i];
		float		dx = c->pos[0] - h->pos[0], dy = c->pos[1] - h->pos[1];
		if (h == c || h->is != CLOD_FLOATS || h->vol > 250.f || dx * dx + dy * dy > 25.f)
			continue;
		h->vol += c->vol;
		c->is = CLOD_NONE;
		return;
	}
}

static void FPA_ClodDrifts (fpaclod_t *c, edict_t *ent, float dt)
{
	float	run[2], water = FPA_WaterZ (c->pos[0], c->pos[1]);
	vec3_t	to;
	trace_t	trace;

	if ((c->vol -= (0.03f * c->vol + 0.4f) * dt) < 2.f)		// gone in half a minute to a minute
	{
		c->is = CLOD_NONE;
		return;
	}
	if (water == FPA_NO_LAND)
	{	// left on the bank
		c->is = CLOD_FLIES;
		c->sunk = false;
		return;
	}
	FPA_WaterDeep (c->pos[0], c->pos[1], run);
	c->pos[2] += (water - c->pos[2]) * q_min (1.f, 6.f * dt);
	VectorSet (to, c->pos[0] + run[0] * dt, c->pos[1] + run[1] * dt, c->pos[2]);
	trace = FPA_ClodMove (c->pos, to, ent);
	if (trace.fraction == 1.f && !trace.startsolid)
		VectorCopy (to, c->pos);
}

static void FPA_ClodFlies (fpaclod_t *c, edict_t *ent, float dt)
{
	vec3_t	to;
	trace_t	trace;
	float	water;

	if (c->vol > 20.f && RND () < dt / 0.05f * (1.f - c->wet / CLOD_WET))
	{	// it leaves dust hanging where it goes
		VectorScale (c->vel, 0.3f, to);
		R_FPAEarth (c->pos, to, 10.f, pt_dust, c->mat, FPA_SkyOver (c->pos));
	}
	if (c->sunk)
	{	// the stream carries it along while it goes down, so in a swift one it comes to rest farther on
		float	run[2], keeps = q_max (0.f, 1.f - 4.f * dt);
		FPA_WaterDeep (c->pos[0], c->pos[1], run);
		c->vel[0] = run[0] + (c->vel[0] - run[0]) * keeps;
		c->vel[1] = run[1] + (c->vel[1] - run[1]) * keeps;
		c->vel[2] = -c->sinks + (c->vel[2] + c->sinks) * keeps;
	}
	else
		c->vel[2] -= CLOD_GRAVITY * dt;
	VectorMA (c->pos, dt, c->vel, to);
	trace = FPA_ClodMove (c->pos, to, ent);
	if (trace.startsolid || c->age > 12.f)
	{	// wedged in somewhere
		FPA_ClodToLand (c);
		return;
	}
	if (!c->burnt && FPA_FireEarth (trace.endpos, c->vol / (DIG_LITERS * DIG_STROKE)))
	{
		c->burnt = true;		// and it stops there, in the wood
		c->vel[0] *= 0.45f;
		c->vel[1] *= 0.45f;
	}
	water = FPA_WaterZ (to[0], to[1]);
	if (!c->sunk && water != FPA_NO_LAND && to[2] < water && c->pos[2] >= water)
	{
		float	hit[3] = {to[0], to[1], to[2]};		// dry, it is crumbs, which splash each for itself (r_part.c); wet, a lump
		FPA_WaterStruck (hit, c->vel, c->wet >= CLOD_WET ? cbrtf (c->vol) : 0.6f, c->mat[FPA_SNOW] > 127 ? 0.4f : 1.f);
		VectorScale (c->vel, 0.25f, c->vel);
		c->sunk = true;
		c->wet = 1.f;
		c->sinks = 12.f + 22.f * RND ();		// the crumbs slower than the lumps
		if (c->mat[FPA_SNOW] > 127)
		{
			FPA_ClodFloats (c, water);
			return;
		}
	}
	if (!c->sunk)
	{	// the snow is over the land, or a bridge: snow joins it, earth lies on it
		float	z = FPA_SnowBase (trace.endpos[0], trace.endpos[1]), over = z == FPA_NO_LAND || trace.endpos[2] > z + 60.f || trace.endpos[2] < z - 3.f ? 0.f : FPA_SnowOver (trace.endpos[0], trace.endpos[1]);
		if (over > 0.5f && trace.endpos[2] < z + over)
		{
			vec3_t	up = {0.f, 0.f, 1.f};
			VectorSet (c->pos, trace.endpos[0], trace.endpos[1], z + over);
			if (c->vel[2] < -60.f)
				FPA_ClodBursts (c, up, c->vel[2]);
			if (c->mat[FPA_SNOW] > 127)
				FPA_ClodToLand (c);
			else
			{
				c->onsnow = true;
				c->snowed = fpa_snowdepth.value;
				FPA_ClodLies (c, up);
			}
			return;
		}
	}
	if (trace.fraction < 1.f)
		FPA_ClodStrikes (c, &trace, ent);
	else
		VectorCopy (to, c->pos);
}

static void FPA_ClodSticks (fpaclod_t *c, edict_t *ent, float dt)
{
	vec3_t		down, from, to;
	trace_t		trace;
	fpaclod_t	*s;
	int			i;

	if (c->on->free || fabsf (FPA_MoverAt (c->on) - c->onat) > 0.5f)
	{	// a door swung: it is shaken off
		c->is = CLOD_FLIES;
		VectorMA (c->pos, 3.f, c->n, c->pos);
		VectorScale (c->n, 20.f, c->vel);
		FPA_ClodSeen (c, 20);
		return;
	}
	if (c->holds > 0.f && (c->holds -= dt) <= 0.f)
	{	// most of it lets go
		s = FPA_NewClod (c);
		s->is = CLOD_FLIES;
		s->vol = s->shown = c->vol * 0.7f;
		FPA_ClodSeen (s, 10);
		VectorMA (c->pos, 2.f, c->n, s->pos);
		VectorScale (c->n, 5.f, s->vel);
		c->vol -= s->vol;
		c->holds = 0.f;
		return;
	}
	if (c->slides < 0.6f)
		return;
	for (i = 0; i < 3; i++)
		down[i] = (i == 2 ? -1.f : 0.f) + c->n[2] * c->n[i];
	VectorNormalize (down);
	VectorMA (c->pos, 1.f, c->n, from);
	VectorMA (from, c->slides * dt, down, to);
	trace = FPA_ClodMove (from, to, ent);
	if (trace.fraction < 1.f)
	{	// down at the wall's foot
		VectorCopy (trace.endpos, c->pos);
		if (FPA_OnLand (trace.endpos))
			FPA_ClodToLand (c);
		else if (trace.plane.normal[2] >= 0.6f)
			FPA_ClodLies (c, trace.plane.normal);
		else
			c->slides = 0.f;
		return;
	}
	VectorMA (to, -4.f, c->n, from);
	trace = FPA_ClodMove (to, from, ent);
	if (trace.fraction == 1.f || trace.startsolid)
	{	// nothing behind it any more
		c->is = CLOD_FLIES;
		VectorCopy (to, c->pos);
		VectorScale (down, c->slides, c->vel);
		FPA_ClodSeen (c, 10);
		return;
	}
	VectorCopy (trace.endpos, c->pos);
	c->slid += c->slides * dt;
	c->slides *= 1.f - 0.45f * dt;
	if (c->slid > 0.9f * FPA_HeapSize (c) && c->vol > 25.f)
	{	// some stays behind on its way
		s = FPA_NewClod (c);
		s->slides = s->slid = 0.f;
		s->shape = 3;
		s->vol = s->shown = c->vol * 0.12f;
		c->vol -= s->vol;
		c->slid = 0.f;
	}
}

/*
=============
FPA_LandRains

Rain on what was thrown up (user, 2026-12-27: "dirt should dissolve slowly in the rain ... huge piles
should kind of dissolve at the top like real dirt piles do"): a load or two is washed away in some
minutes; a big heap keeps its earth, but slumps from the top till it lies at 20 degrees. A tile
of the land at a time, and only where there is any (FPA_LandHeap marks them).
=============
*/
#define RAIN_TILE	16			// corners
#define RAIN_EVERY	4.f			// seconds a tile, in hard rain
#define RAIN_SMALL	9.f			// units high: what is lower all round washes away

static byte		*fpa_raintiles;
static int		fpa_raintw, fpa_rainth;

static void FPA_RainMark (int x0, int y0, int x1, int y1)		// (nothing: all of it is unmarked)
{
	int		x, y, tw = fpa_land.w / RAIN_TILE + 1, th = fpa_land.h / RAIN_TILE + 1;

	if (x1 < x0 || !fpa_raintiles || tw != fpa_raintw || th != fpa_rainth)
	{
		free (fpa_raintiles);
		fpa_raintiles = (byte *) calloc (tw, th);
		fpa_raintw = tw;
		fpa_rainth = th;
	}
	if (x1 < x0 || x1 < 0 || y1 < 0 || x0 > fpa_land.w || y0 > fpa_land.h)
		return;
	for (y = q_max (y0, 0) / RAIN_TILE; y <= q_min (y1, fpa_land.h) / RAIN_TILE; y++)
		for (x = q_max (x0, 0) / RAIN_TILE; x <= q_min (x1, fpa_land.w) / RAIN_TILE; x++)
			fpa_raintiles[y * tw + x] = 1;
}

static void FPA_LandRains (float rain)
{
	static float	due;
	static int		at;
	int				i, k, m, n = fpa_raintw * fpa_rainth, marked = 0, w = fpa_land.w + 1, x0, y0, x1, y1, ex, ey;
	qboolean		any = false, did = false;

	if (rain < 0.02f || !fpa_raintiles || fpa_raintw != fpa_land.w / RAIN_TILE + 1 || fpa_rainth != fpa_land.h / RAIN_TILE + 1)
		return;
	for (i = 0; i < n; i++)
		marked += fpa_raintiles[i];
	if (!marked || (due += rain * (float) host_frametime * marked) < RAIN_EVERY)
		return;
	due = 0.f;
	do
		at = (at + 1) % n;
	while (!fpa_raintiles[at]);
	x0 = at % fpa_raintw * RAIN_TILE; y0 = at / fpa_raintw * RAIN_TILE;
	x1 = q_min (x0 + RAIN_TILE - 1, fpa_land.w - 1); y1 = q_min (y0 + RAIN_TILE - 1, fpa_land.h - 1);
	x0 = q_max (x0, 1); y0 = q_max (y0, 1);
	ex = x1; ey = y1;
	for (k = y0; k <= y1; k++)
		for (i = x0; i <= x1; i++)
		{
			float	*a = fpa_land.v[k * w + i], high = 0.f;
			int		dx, dy;
			if (a[0] <= a[3] + 0.02f)
				continue;
			any = true;
			for (dy = -3; dy <= 3; dy++)
				for (dx = -3; dx <= 3; dx++)
					if (i + dx >= 0 && k + dy >= 0 && i + dx <= fpa_land.w && k + dy <= fpa_land.h)
					{
						const float	*b = fpa_land.v[(k + dy) * w + i + dx];
						high = q_max (high, b[0] - b[3]);
					}
			if (high < RAIN_SMALL)
			{
				a[0] = q_max (a[3], a[0] - 0.1f);
				did = true;
				continue;
			}
			for (m = 0; m < 4; m++)
			{	// down to whichever side is lower
				static const signed char	to[4][2] = {{1, 0}, {0, 1}, {-1, 0}, {0, -1}};
				float	*b = fpa_land.v[(k + to[m][1]) * w + i + to[m][0]], over = a[0] - b[0] - 2.9f;
				if (over <= 0.f)
					continue;
				over = q_min (0.05f * over, a[0] - a[3]);
				a[0] -= over;
				b[0] += over;
				if (!FPA_LandMat (fpa_land.org[0] + (i + to[m][0]) * 8.f, fpa_land.org[1] + (k + to[m][1]) * 8.f) || over > 0.02f)
					memcpy (fpa_land.mat[(k + to[m][1]) * w + i + to[m][0]], fpa_land.mat[k * w + i], 4);
				did = true;
			}
		}
	if (did)
	{
		FPA_RainMark (x0 - 1, y0 - 1, ex + 1, ey + 1);
		FPA_LandChanged (x0 - 1, y0 - 1, ex + 1, ey + 1);
	}
	if (!any)
		fpa_raintiles[at] = 0;
}

static void FPA_ClodsFrame (edict_t *ent)
{
	static qboolean	snowy;
	float	dt = q_min ((float) host_frametime, 0.1f), t, step, rain = fpa_temp.value > 0.f ? r_framedata.fpaskyhorizon[3] : 0.f;
	int		i;

	if (snowy && fpa_snowdepth.value < 1.f)		// all of it out here has gone, and what was thrown with it (user, 2026-12-27: "snow stayed on bridge when i changed to autumn")
		for (i = 0; i < FPA_MAX_CLODS; i++)
			if (fpa_clods[i].is && fpa_clods[i].mat[FPA_SNOW] > 127 && FPA_SkyOver (fpa_clods[i].pos))
				fpa_clods[i].is = CLOD_NONE;
	snowy = fpa_snowdepth.value >= 1.f;
	FPA_LandRains (rain);
	for (i = 0; i < FPA_MAX_CLODS; i++)
	{
		fpaclod_t	*c = &fpa_clods[i];
		if (!c->is)
			continue;
		c->age += dt;
		c->shown += (c->vol - c->shown) * q_min (1.f, 7.f * dt);
		for (t = dt; t > 0.f && c->is == CLOD_FLIES; t -= step)
			FPA_ClodFlies (c, ent, step = q_min (t, 0.02f));
		if (c->is == CLOD_STICKS)
			FPA_ClodSticks (c, ent, dt);
		if (c->is == CLOD_FLOATS)
			FPA_ClodDrifts (c, ent, dt);
		if (c->is == CLOD_LIES && c->onsnow)
		{	// it sinks with the snow, comes to lie on the ground, or is snowed in
			float	over = FPA_SnowOver (c->pos[0], c->pos[1]);
			float	base = FPA_SnowBase (c->pos[0], c->pos[1]);
			c->pos[2] = base + over;
			if (over < 0.5f && fabsf (base - FPA_LandZ (c->pos[0], c->pos[1])) > 2.f)
				c->onsnow = false;		// on a bridge's boards now
			else if (over < 0.5f || fpa_snowdepth.value > c->snowed + 4.f)
				FPA_ClodToLand (c);
		}
		if (c->mat[FPA_SNOW] > 127 && (c->is == CLOD_LIES || c->is == CLOD_STICKS))
		{	// under a roof or in mild air it melts away in some two minutes
			if ((int) c->age != (int) (c->age - dt))
				c->melts = fpa_temp.value > 0.f || FPA_SkyOver (c->pos) == 0.f;
			if (c->melts && (c->vol -= (c->vol / 60.f + 0.3f) * dt) < 3.f)
				c->is = CLOD_NONE;
		}
		else if (c->is == CLOD_LIES || c->is == CLOD_STICKS)
		{	// rain washes it away: a load in some minutes, of a big heap a part
			c->most = q_max (c->most, c->vol);
			if (rain > 0.02f && (int) c->age != (int) (c->age - dt) && FPA_SkyOver (c->pos))
			{
				c->wet = q_min (1.f, c->wet + 0.05f * rain);
				if (c->most < 1.5f * DIG_LITERS * DIG_STROKE || c->vol > 0.6f * c->most)
					c->vol -= (q_min (c->vol, DIG_LITERS * DIG_STROKE) / 180.f + 0.5f) * rain;
				if (c->vol < 3.f)
					c->is = CLOD_NONE;
			}
		}
	}
	R_FPAEarthFrame (FPA_GrainMove, FPA_SkyOver);
	if (fpa_pile.vol > 0.f && (fpa_pile.age += dt) > 0.35f)
		FPA_PileLay ();
}

int FPA_IsClod (const entity_t *e)
{
	const fpaclod_t	*c = (const fpaclod_t *) e;		// (its first part)
	if ((const byte *) e < (const byte *) fpa_clods || (const byte *) e >= (const byte *) (fpa_clods + FPA_MAX_CLODS))
		return 0;
	return c->slides < 0.6f && fabsf (c->shown - c->vol) < 0.02f * c->vol ? 2 : 1;
}

void FPA_DrawClods (void)
{
	qmodel_t	*mod;
	int			i;

	if (!fpa_land.on || !(mod = Mod_ForName ("progs/clod.mdl", false)))
		return;
	for (i = 0; i < FPA_MAX_CLODS && cl_numvisedicts < MAX_VISEDICTS; i++)
	{
		fpaclod_t	*c = &fpa_clods[i];
		entity_t	*e = &c->ent;
		float		r;
		int			kind = c->mat[FPA_SNOW] > 127 ? 3 : c->mat[FPA_SAND] > q_max (c->mat[FPA_EARTH], c->mat[FPA_STONY]) ? 1 : c->mat[FPA_STONY] > c->mat[FPA_EARTH] ? 2 : 0;
		if (!c->is || c->is == CLOD_FLIES)
			continue;
		r = FPA_HeapSize (c);
		e->model = mod;
		if (c->is == CLOD_LIES && c->wet < CLOD_WET)		// as make_clod.py has them
		{
			e->frame = c->shape;
			e->skinnum = kind;
		}
		else
		{
			e->frame = c->shape + (c->is == CLOD_LIES ? 4 : 8);
			e->skinnum = kind * 4 + c->shape + (c->is == CLOD_LIES ? 4 : 20);
		}
		e->scale = CLAMP (1, (int) (ENTSCALE_DEFAULT * r * 0.5f + 0.5f), 255);
		// its foot on what bears it, no two of them in one plane
		VectorMA (c->pos, 0.04f + 0.03f * (i % 7), c->n, e->origin);
		e->angles[0] = -RAD2DEG (acos (CLAMP (-1.f, c->n[2], 1.f)));
		e->angles[1] = fabsf (c->n[2]) > 0.999f ? i * 77.f : RAD2DEG (atan2 (c->n[1], c->n[0]));
		cl_visedicts[cl_numvisedicts++] = e;
	}
}

// how wet the ground is where it is dug, 0-1: by the rain, water near by, and how deep one digs
static float FPA_DugWet (void)
{
	int		i, k = (int) ((fpa_dig.at[1] - fpa_land.org[1]) / FPA_LAND_CELL + 0.5f);
	float	*v = fpa_land.v[k * (fpa_land.w + 1) + (int) ((fpa_dig.at[0] - fpa_land.org[0]) / FPA_LAND_CELL + 0.5f)];
	float	wet = q_max (0.1f, 0.9f * sqrtf (fpa_soaked)) + 0.35f * CLAMP (0.f, (v[3] - v[0] - 6.f) / 20.f, 1.f);

	for (i = 0; i < 9; i++)
	{
		float	water = FPA_WaterZ (fpa_dig.at[0] + (i % 3 - 1) * 40.f, fpa_dig.at[1] + (i / 3 - 1) * 40.f);
		if (water != FPA_NO_LAND && water > v[0] - 14.f)
			wet = 0.95f;
	}
	Con_DPrintf ("FPA: earth dug, %.2f wet\n", q_min (wet, 1.f));
	return q_min (wet, 1.f);
}

// the load leaves the blade: thrown at what the player looks at, or as far that way as it will go;
// or let fall from where the blade is held out
static void FPA_DigToss (edict_t *ent, qboolean thrown)
{
	vec3_t	eye, from, to, vel, fwd, right, up;
	trace_t	trace;
	float	d, t, all = 0.f, part[40], yaw = DEG2RAD (ent->v.v_angle[1]);
	int		i, k, n = CLAMP (6, (int) (3.2f * fpa_dig.much), 40);

	VectorAdd (ent->v.origin, ent->v.view_ofs, eye);
	AngleVectors (ent->v.v_angle, fwd, right, up);
	VectorMA (eye, DIG_FAR, fwd, to);
	trace = SV_Move (eye, vec3_origin, vec3_origin, to, MOVE_NOMONSTERS, ent);
	VectorCopy (trace.endpos, to);
	if (FPA_OnLand (to) && (to[0] - eye[0]) * (to[0] - eye[0]) + (to[1] - eye[1]) * (to[1] - eye[1]) < 36.f * 36.f)
	{	// not on one's own feet
		to[0] = eye[0] + cos (yaw) * 36.f;
		to[1] = eye[1] + sin (yaw) * 36.f;
	}
	for (i = 0; i < 3; i++)
		from[i] = eye[i] + fwd[i] * (thrown ? 34.f : 40.f) + right[i] * 2.f - up[i] * 4.f;
	if (!thrown)
	{	// over the place one looks at, as far as the shovel reaches (user, 2026-12-27: "dirt doesn't get put when I put it")
		VectorSubtract (to, eye, from);
		d = q_min (VectorLength (from), DIG_REACH);
		VectorMA (eye, d, fwd, from);
		d = sqrtf (fwd[0] * fwd[0] + fwd[1] * fwd[1]) * d;
		if (d < 22.f)
		{	// beside one's feet, not on them
			from[0] = eye[0] + cos (yaw) * 22.f;
			from[1] = eye[1] + sin (yaw) * 22.f;
		}
		from[2] = q_max (q_min (from[2] + 14.f, eye[2] - 6.f), eye[2] - 46.f);
	}
	trace = SV_Move (eye, vec3_origin, vec3_origin, from, MOVE_NOMONSTERS, ent);
	if (trace.fraction < 1.f)
		VectorMA (trace.endpos, -6.f, fwd, from);
	VectorSubtract (to, from, vel);
	d = VectorLength (vel);
	t = CLAMP (0.12f, d / 230.f, 0.7f);
	VectorScale (vel, 1.f / t, vel);
	vel[2] += 0.5f * CLOD_GRAVITY * t;
	if (!thrown)
		VectorCopy (vec3_origin, vel);
	for (i = 0; i < n; i++)
		all += part[i] = 0.4f + 1.2f * RND ();
	for (i = 0; i < n; i++)
	{
		fpaclod_t	*c = FPA_NewClod (NULL);
		vec3_t		at;
		c->is = CLOD_FLIES;
		c->vol = c->shown = fpa_dig.got * part[i] / all;
		c->wet = fpa_dig.wet;
		memcpy (c->mat, fpa_dig.mat, 4);
		for (k = 0; k < 3; k++)
		{
			at[k] = from[k] + (thrown ? 8.f : 5.f) * (RND () - 0.5f);
			c->vel[k] = vel[k] + (thrown ? 0.16f * d / t + 10.f : 8.f) * (RND () - 0.5f);
		}
		VectorCopy (from, c->pos);
		if (SV_Move (from, vec3_origin, vec3_origin, at, MOVE_NOMONSTERS, ent).fraction == 1.f)
			VectorCopy (at, c->pos);
		FPA_ClodSeen (c, (int) CLAMP (10.f, 150.f * fpa_dig.much / n, 50.f));
	}
	fpa_dig.got = 0.f;
}

// The load slides off the tipped blade: what of it has gone by now, if share of it should have, leaves
// over the blade's lower corner, a clod at a time, and comes down where he looks.
static void FPA_DigPour (edict_t *ent, float share)
{
	vec3_t	eye, to, fwd, right, up;
	float	far_, goes, one = fpa_dig.load / CLAMP (10.f, 5.f * fpa_dig.much, 40.f), yaw = DEG2RAD (ent->v.v_angle[1]);
	int		k;

	VectorAdd (ent->v.origin, ent->v.view_ofs, eye);
	AngleVectors (ent->v.v_angle, fwd, right, up);
	VectorMA (eye, DIG_REACH, fwd, to);
	VectorCopy (SV_Move (eye, vec3_origin, vec3_origin, to, MOVE_NOMONSTERS, ent).endpos, to);
	far_ = sqrtf ((to[0] - eye[0]) * (to[0] - eye[0]) + (to[1] - eye[1]) * (to[1] - eye[1]));
	if (far_ < 22.f)
	{	// beside one's feet, not on them
		to[0] = eye[0] + cos (yaw) * 22.f;
		to[1] = eye[1] + sin (yaw) * 22.f;
	}
	while (fpa_dig.got > 0.f && fpa_dig.got > fpa_dig.load * (1.f - share))
	{
		fpaclod_t	*c = FPA_NewClod (NULL);
		vec3_t		from, down;
		trace_t		trace;
		float		t, along = 33.f + 9.f * RND ();		// the blade's lower half (shovel_blend.py DROP)

		goes = one * (0.5f + RND ());
		if (share >= 1.f && fpa_dig.got < 1.5f * one)
			goes = fpa_dig.got;
		goes = q_min (goes, fpa_dig.got);
		for (k = 0; k < 3; k++)
			from[k] = eye[k] + fwd[k] * (along + FPA_DigLean ()) + right[k] * (3.f + 2.f * RND ()) - up[k] * (8.f + 0.15f * (along - 33.f));
		trace = SV_Move (eye, vec3_origin, vec3_origin, from, MOVE_NOMONSTERS, ent);
		if (trace.fraction < 1.f)
			VectorMA (trace.endpos, -6.f, fwd, from);
		VectorCopy (from, down);
		down[2] -= 60.f;
		t = 60.f * SV_Move (from, vec3_origin, vec3_origin, down, MOVE_NOMONSTERS, ent).fraction;
		t = q_max (0.2f, sqrtf (2.f * t / CLOD_GRAVITY));		// till it is down
		c->is = CLOD_FLIES;
		c->vol = c->shown = goes;
		c->wet = fpa_dig.wet;
		memcpy (c->mat, fpa_dig.mat, 4);
		VectorCopy (from, c->pos);
		for (k = 0; k < 2; k++)
			c->vel[k] = CLAMP (-70.f, (to[k] - from[k]) / t, 70.f) + 12.f * (RND () - 0.5f);
		c->vel[2] = -10.f * RND ();
		FPA_ClodSeen (c, (int) CLAMP (8.f, 150.f * fpa_dig.much * goes / fpa_dig.load, 50.f));
		fpa_dig.got -= goes;
	}
}

// the first heap or splat his look meets nearer than that, which then is what he digs
static int FPA_PileAt (const vec3_t eye, const vec3_t fwd, float far_)
{
	fpaclod_t	*best = NULL;
	float		near_ = far_ + 6.f;
	int			i;

	for (i = 0; i < FPA_MAX_CLODS; i++)
	{
		fpaclod_t	*c = &fpa_clods[i];
		vec3_t		d;
		float		t, r;
		if ((c->is != CLOD_LIES && c->is != CLOD_STICKS) || c->vol < 3.f)
			continue;
		VectorSubtract (c->pos, eye, d);
		t = DotProduct (d, fwd);
		r = q_max (5.f, FPA_HeapSize (c));
		if (t <= 0.f || t >= near_ || DotProduct (d, d) - t * t > r * r)
			continue;
		near_ = t;
		best = c;
	}
	if (!best)
		return false;
	fpa_dig.pile = true;
	fpa_dig.snow = best->mat[FPA_SNOW] > 127;
	VectorCopy (best->pos, fpa_dig.at);
	memcpy (fpa_dig.mat, best->mat, 4);
	fpa_dig.dist = near_;
	fpa_dig.takes = 1.2f / q_max (fpa_digspeed.value, 0.01f);		// loose, on something hard
	fpa_dig.much = CLAMP (DIG_STROKE, 0.5f * DIG_STROKE / fpa_dig.takes, 18.f);
	fpa_dig.takes = q_max (fpa_dig.takes, 0.4f);
	return true;
}

// takes up what lies or sticks round the place, no more than a load
static float FPA_TakeClods (void)
{
	float	got = 0.f, most = DIG_LITERS * fpa_dig.much, d[3], part;
	int		i;

	for (i = 0; i < FPA_MAX_CLODS && got < most; i++)
	{
		fpaclod_t	*c = &fpa_clods[i];
		if (fpa_dig.pile ? c->is != CLOD_LIES && c->is != CLOD_STICKS : c->is != CLOD_LIES || !c->onsnow)
			continue;
		if (fpa_dig.pile && (c->mat[FPA_SNOW] ^ fpa_dig.mat[FPA_SNOW]) > 127)
			continue;		// (snow is one load, earth another)
		d[0] = c->pos[0] - fpa_dig.at[0];
		d[1] = c->pos[1] - fpa_dig.at[1];
		d[2] = fpa_dig.pile ? c->pos[2] - fpa_dig.at[2] : 0.f;
		if (DotProduct (d, d) > 15.f * 15.f)
			continue;
		part = q_min (c->vol, most - got);
		if (part > got)
		{
			memcpy (fpa_dig.mat, c->mat, 4);
			fpa_dig.wet = c->wet;
		}
		got += part;
		if ((c->vol -= part) < 3.f)
			c->is = CLOD_NONE;
	}
	return got;
}

// the plant on the blade is stood where one looks, its ball of earth round it: in a hole that fills the hole, on
// flat ground it makes a mound. On a floor the earth falls about it
static void FPA_PlantDown (edict_t *ent)
{
	vec3_t	eye, end, fwd, right, up;
	trace_t	trace;
	float	d, ball, z, yaw = DEG2RAD (ent->v.v_angle[1]);

	VectorAdd (ent->v.origin, ent->v.view_ofs, eye);
	AngleVectors (ent->v.v_angle, fwd, right, up);
	VectorMA (eye, DIG_REACH, fwd, end);
	VectorCopy (SV_Move (eye, vec3_origin, vec3_origin, end, MOVE_NOMONSTERS, ent).endpos, end);
	VectorMA (end, -2.f, fwd, end);
	ball = FPA_PlantBall (fpa_dig.plant - 1, up);
	d = sqrtf ((end[0] - eye[0]) * (end[0] - eye[0]) + (end[1] - eye[1]) * (end[1] - eye[1]));
	if (d < 22.f + ball)
	{	// not on one's own feet
		end[0] = eye[0] + cos (yaw) * (22.f + ball);
		end[1] = eye[1] + sin (yaw) * (22.f + ball);
		end[2] = eye[2] - 10.f;
		VectorCopy (SV_Move (eye, vec3_origin, vec3_origin, end, MOVE_NOMONSTERS, ent).endpos, end);
	}
	VectorCopy (end, up);
	up[2] -= 200.f;
	trace = SV_Move (end, vec3_origin, vec3_origin, up, MOVE_NOMONSTERS, ent);
	z = trace.endpos[2];
	if (FPA_OnLand (trace.endpos))
	{
		int		x = (int) ((end[0] - fpa_land.org[0]) / FPA_LAND_CELL), y = (int) ((end[1] - fpa_land.org[1]) / FPA_LAND_CELL);
		FPA_SnowTake (end[0], end[1], ball * 1.5f, 100.f);
		FPA_LandHeap (end[0], end[1], q_max (9.f, ball * 1.5f), fpa_dig.got, fpa_dig.mat);
		FPA_RainMark (x - 6, y - 6, x + 6, y + 6);
		z = FPA_LandZ (end[0], end[1]) - 0.5f;
		fpa_dig.got = 0.f;
	}
	else
		FPA_DigToss (ent, false);
	FPA_PlantSet (fpa_dig.plant - 1, end[0], end[1], z);
	fpa_dig.plant = 0;
}

void FPA_DigFrame (edict_t *ent)
{
	qboolean	press, tap = fpa_tosskey && !fpa_tosswas;

	if (!fpa_land.on)
	{
		memset (&fpa_dig, 0, sizeof (fpa_dig));
		fpa_shovel = false;
		fpa_shovelswing = -1.f;
		return;
	}
	// it soaks in seconds and dries slowly, as the straw does (gl_rlight.c)
	fpa_soaked += CLAMP (-1.f, r_framedata.fpaskyhorizon[3] - fpa_soaked, 1.f) * q_min ((float) host_frametime * (r_framedata.fpaskyhorizon[3] > 0.f ? 0.2f : 0.005f), 1.f);
	FPA_ClodsFrame (ent);
	fpa_tosswas = fpa_tosskey;
	if (fpa_dig.loaded && fpa_dig.plant && !FPA_PlantUp (fpa_dig.plant - 1))
		fpa_dig.plant = 0;		// another map
	if (fpa_digkey)
		fpa_digheld += host_frametime;
	if (ent->v.health <= 0.f && fpa_dig.got > 0.f)
	{	// a dead hand lets it fall
		if (fpa_dig.plant && FPA_PlantUp (fpa_dig.plant - 1))
			FPA_PlantDown (ent);
		else
			FPA_DigToss (ent, false);
		fpa_dig.on = fpa_dig.loaded = false;
		fpa_dig.drop = 0.f;
	}
	// one press, one deed: dig, let the load fall, or throw it (user, 2026-12-26: "left click should drop it down")
	fpa_dig.tosses = fpa_dig.loaded && fpa_tosskey;
	press = fpa_dig.tosses || ((fpa_shovel || fpa_dig.loaded) && ent->v.button0) || (fpa_digkey && (fpa_dig.loaded || fpa_digheld >= DIG_TAP));
	if (!press && !fpa_digkey)
		fpa_dig.spent = false;
	// a click while the last deed is finishing isn't lost
	if (fpa_dig.on && !fpa_dig.loaded && ent->v.button0 && !fpa_dig.spent)
	{
		fpa_dig.again = sv.qcvm.time;
		fpa_dig.spent = true;
	}
	if (fpa_dig.pry > 0.f)
	{	// the blade among a plant's roots, rocked to and fro, and the plant with it
		int		i = fpa_dig.plant - 1;
		float	u = CLAMP (0.f, (fpa_dig.pry - 0.30f) / 0.46f, 1.f), was = fpa_dig.pry;
		if (ent->v.button0 && !fpa_dig.spent)
		{
			fpa_dig.again = sv.qcvm.time;
			fpa_dig.spent = true;
		}
		FPA_PlantSway (i, ent->v.origin, u > 0.f && u < 1.f ? 7.f * sinf (u * 5.f * (float) M_PI) * (1.f - 0.4f * u) : 0.f);
		fpa_dig.pry += host_frametime / DIG_PRY * q_max (1.f, fpa_digspeed.value);
		if (was < 0.7f && fpa_dig.pry >= 0.7f)
			FPA_PlantLoosen (i, ent->v.origin);
		if (fpa_dig.pry >= 1.f || ent->v.health <= 0.f)
		{
			FPA_PlantSway (i, ent->v.origin, 0.f);
			fpa_dig.pry = 0.f;
			fpa_dig.plant = 0;
		}
		return;
	}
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
		FPA_SnowOver (ent->v.origin[0], ent->v.origin[1]);		// asks for how it stands here, so it is known by the first stroke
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
		if (tap)
		{	// the other button loosens the roots of the plant he looks at (user, 2026-12-27)
			vec3_t	eye, fwd, right, up;
			float	ball;
			VectorAdd (ent->v.origin, ent->v.view_ofs, eye);
			AngleVectors (ent->v.v_angle, fwd, right, up);
			fpa_dig.plant = FPA_PlantAt (eye, fwd, DIG_REACH) + 1;
			if (fpa_dig.plant)
			{
				ball = FPA_PlantBall (fpa_dig.plant - 1, up);
				VectorSubtract (up, eye, up);
				fpa_dig.dist = q_max (VectorLength (up) - ball, 0.f);
				fpa_dig.pry = 0.001f;
				return;
			}
		}
		if (sv.qcvm.time - fpa_dig.again < 0.5 && sv.qcvm.time >= fpa_dig.again && fpa_dig.again > 0.0)
			fpa_dig.spent = !(press = true);
		fpa_dig.again = 0.0;
		if (!press || fpa_dig.spent)
			return;
		if (!FPA_DigAim (ent))
			return;
		fpa_dig.much *= 0.75f + 0.6f * RND ();		// no two strokes bring up the same (user, 2026-12-27: "a bit of randomness when digging up any plants or anything")
		Con_DPrintf ("FPA: a stroke of %.1f\n", fpa_dig.much);
		fpa_dig.on = fpa_dig.spent = true;
		fpa_dig.cut = fpa_dig.thrown = false;
		fpa_dig.got = fpa_dig.t = 0.f;
	}
	if (fpa_dig.loaded)
	{
		if (!press || fpa_dig.spent)
			return;
		fpa_dig.spent = true;
		fpa_dig.loaded = false;
		if (!fpa_dig.tosses || fpa_dig.plant)		// (a plant isn't thrown)
		{
			vec3_t	eye, fwd, right, up, end;
			VectorAdd (ent->v.origin, ent->v.view_ofs, eye);
			AngleVectors (ent->v.v_angle, fwd, right, up);
			VectorMA (eye, DIG_FAR, fwd, end);
			fpa_dig.dist = q_min (DIG_REACH, SV_Move (eye, vec3_origin, vec3_origin, end, MOVE_NOMONSTERS, ent).fraction * DIG_FAR);
			fpa_dig.drop = 0.001f;
			fpa_dig.load = fpa_dig.got;
		}
	}
	if (fpa_dig.drop > 0.f)
	{
		fpa_dig.drop += host_frametime / DIG_DROP;
		if (fpa_dig.drop >= DIG_DROPS && fpa_dig.plant)
			FPA_PlantDown (ent);
		else if (fpa_dig.drop >= DIG_DROPS && fpa_dig.got > 0.f)
			FPA_DigPour (ent, CLAMP (0.f, (fpa_dig.drop - DIG_DROPS) / (DIG_DROPPED - DIG_DROPS), 1.f));
		if (fpa_dig.drop >= 1.f)
		{
			fpa_dig.drop = 0.f;
			fpa_dig.on = false;
		}
		return;
	}
	if (fpa_dig.t < DIG_CARRY)
	{	// the harder the ground the longer till the blade is in; up it comes as fast from any
		fpa_dig.t += host_frametime * (fpa_dig.cut ? (DIG_CARRY - DIG_CUT) / DIG_LIFT * q_max (1.f, fpa_digspeed.value) : 1.f / fpa_dig.takes);
		if (!fpa_dig.cut && fpa_dig.t >= DIG_CUT)
		{
			fpa_dig.cut = true;
			if (fpa_dig.pile)
				fpa_dig.got = FPA_TakeClods ();
			else if (fpa_dig.snow)
			{
				fpa_dig.wet = fpa_temp.value > -1.f ? 0.5f : 0.15f;		// it packs near thawing, else it is powder
				fpa_dig.got = FPA_TakeClods ();		// earth that lies on it is on top
				if (!fpa_dig.got)
					fpa_dig.got = FPA_SnowTake (fpa_dig.at[0], fpa_dig.at[1], 9.f * cbrtf (fpa_dig.much), DIG_SNOW * fpa_dig.much / DIG_STROKE);
			}
			else
			{
				float	r = 9.f * cbrtf (fpa_dig.much), vol = DIG_LITERS * fpa_dig.much;
				fpa_dig.wet = FPA_DugWet ();
				if (fpa_dig.plant && fpa_dig.side == 100)
				{	// out it comes, the ball of its roots with it
					vec3_t	at;
					r = FPA_PlantBall (fpa_dig.plant - 1, at);
					vol = 1.6f * r * r * r;
					r += 5.f;
					FPA_PlantTake (fpa_dig.plant - 1);
				}
				else if (fpa_dig.plant)
				{
					FPA_PlantCut (fpa_dig.plant - 1, fpa_dig.side);
					fpa_dig.plant = 0;
				}
				FPA_SnowTake (fpa_dig.at[0], fpa_dig.at[1], r, 100.f);		// the last of it goes along
				fpa_dig.got = FPA_LandHeap (fpa_dig.at[0], fpa_dig.at[1], r, -vol, fpa_dig.mat);
			}
		}
		if (fpa_dig.t >= DIG_CARRY)
		{
			fpa_dig.t = DIG_CARRY;
			fpa_dig.loaded = fpa_dig.got > 0.f || fpa_dig.plant;		// nothing came: the shovel goes back
		}
		return;
	}
	fpa_dig.t = q_min (fpa_dig.t + host_frametime * (1.f - DIG_CARRY) / DIG_TOSS, 1.f);
	if (!fpa_dig.thrown && fpa_dig.t >= DIG_THROW)
	{
		fpa_dig.thrown = true;
		if (fpa_dig.got > 0.f)
			FPA_DigToss (ent, true);
	}
	if (fpa_dig.t >= 1.f)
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

/*
=============
FPA_LandDugLight

A light grid that comes into use was made from the land as it was then, and it keeps what was dug
meanwhile by the corners' numbers, which are others once the window has moved: so all that was dug
since that grid's land was read is taken in again. The first grid is kept as long as the player
is away from it.
=============
*/
static void FPA_LandDugLight (void)
{
	static char		map[MAX_QPATH];
	static vec3_t	was, first;
	static double	left;			// the first grid, last time
	vec3_t			lo, hi;
	double			now = Sys_DoubleTime (), since = now - 20.0;
	int				i, k, ox = FPA_LandCorner (0), oy = FPA_LandCorner (1);

	FPA_LightBox (lo, hi);
	if (strcmp (map, fpa_land.name))
	{
		q_strlcpy (map, fpa_land.name, sizeof (map));
		VectorCopy (lo, was);
		VectorCopy (lo, first);
	}
	if (VectorCompare (lo, was))
		return;
	if (VectorCompare (was, first))
		left = now;
	if (VectorCompare (lo, first))
		since = q_min (since, left - 20.0);
	VectorCopy (lo, was);
	for (i = 0; i < land_strokes.n; i++)
	{
		int		b[4];
		if (land_strokes.at[i].when < since)
			continue;
		for (k = 0; k < 4; k++)
			b[k] = CLAMP (0, land_strokes.at[i].box[k] - (k & 1 ? oy : ox), LAND_SIDE);
		if (b[2] > b[0] && b[3] > b[1])
			FPA_LandRelight (b[0], b[1], b[2], b[3]);
	}
}

void FPA_LandFrame (void)
{
	int		x, y, i, k, *u = fpa_land.dirty, w = fpa_land.w + 1, pw = (fpa_land.w + FPA_LAND_PATCH - 1) / FPA_LAND_PATCH;

	r_framedata.fpaland[2] = r_framedata.fpaland[3] = 0.f;
	if (!fpa_land.on)
		return;
	if (fpa_land.follows && cls.signon == SIGNONS)
	{
		float	off = 0.f;
		for (k = 0; k < 2; k++)
			off = q_max (off, fabsf (r_refdef.vieworg[k] - fpa_land.org[k] - LAND_SIDE / 2 * FPA_LAND_CELL));
		if (off > LAND_OFF && (u[2] < u[0] || off > 4.f * LAND_OFF))	// (what was just dug goes into the light first)
			FPA_LandFollow (r_refdef.vieworg);
		FPA_LandDugLight ();
	}
	if (fpa_land.follows)
		r_framedata.fpaland[3] = FPA_LAND_REACH;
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
	if (pass == 1 || (pass == 2 && fpa_land.follows && fpa_light_trace.value))	// (its depth is there already; and the light by the spot tests that before it leaves any of it out)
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
