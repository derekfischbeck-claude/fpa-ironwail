/*
fpa_far.c: First-Person Angband: the wide land round the fine land of fpa_land.c, to the horizon
(DESIGN.md "A wider world"). Its height is a rule of the place alone, so nothing is stored and
coming back finds the same hills. Drawn and walked on as rings of squares round the player, each
ring's twice as wide as those of the ring inside it.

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
#include "fpa_water.h"

#define FAR_N		160			// corners a ring keeps each way (gl_shaders.h too)
#define FAR_HALF	72			// squares drawn each way from its middle: whole patches of 8
#define FAR_LEVELS	9			// the last ring's edge is 10.5 km off
#define FAR_FAINT	0.1f		// a river that fills less than this of a square isn't seen
#define FAR_JOIN	2600.f		// how far from the fine land its edge still tells

typedef struct
{
	int		at[2];				// its middle, in its own squares; even
	qboolean	on;
	float	z[FAR_N * FAR_N];	// by the corner's number modulo FAR_N
	float	water[FAR_N * FAR_N][2];	// how high it stands there (FPA_NO_LAND: none), and how much of it is seen: a river narrower than the squares is drawn as wide as one
} farring_t;

static farring_t	far_rings[FAR_LEVELS];
static float		*far_edge[2];		// the fine land's edge, counterclockwise from its first corner: its heights, and those smoothed
static int			far_edges;
static float		far_box[4];			// the fine land: x0, y0, x1, y1; none where that follows the player
static float		far_start[2];		// where one begins
typedef struct
{	// as in the file
	float		z, water;		// how high the land is, and the water there (FPA_NO_LAND: none)
	short		rise[2];		// how much the small hills and the rock rise and fall, quarters of a unit
	short		road[2];		// the way to the nearest, 32767 being 3200 units
	byte		share[8];		// forest, fields, swamp, stone, hills, desert, less grass, more (the editor's brush)
} farcorner_t;
typedef struct { float at[2], level, half; } farpoint_t;	// a river's middle there, its water's height, half its width
typedef struct { const farpoint_t *p; float depth, run[2][3]; } farreach_t;	// from one point to the next; which way the water runs at each and how steeply it falls
typedef struct { float at[3], c, s, box[4]; } farlevel_t;	// level ground for a house: its middle, which way it is turned, how far it goes from there: x0 y0 x1 y1
#define FAR_BANK	0.45f	// how steeply the land goes up or down from it
static farlevel_t	*far_levels;
static int			far_numlevels;
#define FAR_BUCKET	2048.f
static struct
{
	farreach_t	*all;
	int			many;
	int			*first, *in;	// each bucket's reaches: in[first[i]] up to in[first[i + 1]]
	int			w, h;
} far_rivers;
static struct
{
	int			w, h;			// corners each way
	float		org[2], cell, low, high;
	farcorner_t	*c;
	byte		(*look)[4];		// worked out of those (FarLooks): how dry it is, how near open water, less grass, more
	const byte	*bare;			// where no trees are to stand, 0-255; NULL: not told
	qboolean	wild;			// trees grow by themselves
	byte		*file;
	char		name[MAX_QPATH];
	qboolean	sent;
} far_map;
typedef struct { float share, level, more, swamp; } farsoak_t;	// how near open water is, 0-1, and its level times that; how much deeper than in a meadow ground water lies; how much of it is swamp
static struct { int x, y; farsoak_t s; qboolean made; } far_soak[1024];	// (FPA_FarSoak)
static GLuint		far_mapped, far_waters;
static GLuint		far_heights, far_shades;	// each ring's heights; how high the hills' shadow stands over each corner
static int			far_shaded;
qboolean			fpa_far;

static qboolean FarSeen (float x, float y, float *s);
static void FarLooks (void);
static float FarNoise (float x, float y, float size, unsigned seed)
{
	float		fx, fy, c[4];
	int			ix, iy, k;

	x /= size; y /= size;
	ix = (int) floorf (x); iy = (int) floorf (y);
	fx = x - ix; fy = y - iy;
	for (k = 0; k < 4; k++)
	{
		unsigned	h = (unsigned) (ix + (k & 1)) * 374761393u + (unsigned) (iy + (k >> 1)) * 668265263u + seed * 974634777u;
		h = (h ^ h >> 13) * 1274126177u;
		h ^= h >> 16;
		c[k] = (h & 0xffffff) / 16777216.f;
	}
	fx *= fx * (3.f - 2.f * fx); fy *= fy * (3.f - 2.f * fy);
	return (c[0] * (1.f - fx) + c[1] * fx) * (1.f - fy) + (c[2] * (1.f - fx) + c[3] * fx) * fy;
}

static float FarSmooth (float a, float b, float x)
{
	x = CLAMP (0.f, (x - a) / (b - a), 1.f);	// (a above b: it falls)
	return x * x * (3.f - 2.f * x);
}

// the map's own height there and how much the small hills and the rock rise and fall round it,
// smoothly between its corners (a cubic B-spline)
static void FarMap (float x, float y, float *out)
{
	float	u[2] = {(x - far_map.org[0]) / far_map.cell, (y - far_map.org[1]) / far_map.cell}, w[2][4];
	int		i, j, k, at[2];

	for (k = 0; k < 2; k++)
	{
		float	f;
		u[k] = CLAMP (1.f, u[k], (k ? far_map.h : far_map.w) - 2.01f);
		at[k] = (int) u[k];
		f = u[k] - at[k];
		w[k][0] = (1.f - f) * (1.f - f) * (1.f - f) / 6.f;
		w[k][1] = (4.f - 6.f * f * f + 3.f * f * f * f) / 6.f;
		w[k][3] = f * f * f / 6.f;
		w[k][2] = 1.f - w[k][0] - w[k][1] - w[k][3];
	}
	out[0] = out[1] = out[2] = 0.f;
	for (j = 0; j < 4; j++)
	{
		const farcorner_t	*c = &far_map.c[(at[1] + j - 1) * far_map.w + at[0] - 1];
		for (i = 0; i < 4; i++, c++)
		{
			float	t = w[0][i] * w[1][j];
			out[0] += t * c->z;
			out[1] += t * 0.25f * c->rise[0];
			out[2] += t * 0.25f * c->rise[1];
		}
	}
}

// the land by itself: the map's, with the hills and crags too small for it
static float FarHills (float x, float y)
{
	float	m[3], u, v, z;

	FarMap (x, y, m);
	u = x + 900.f * (FarNoise (x, y, 3100.f, 1) - 0.5f);
	v = y + 900.f * (FarNoise (x, y, 3100.f, 2) - 0.5f);
	z = m[0] + m[1] * (1.3f * FarNoise (u, v, 8300.f, 3) + 0.7f * FarNoise (u, v, 2900.f, 4) - 1.f);
	if (m[2] > 1.f)
	{	// ridges, and gullies between them
		float	a = 1.f - fabsf (2.f * FarNoise (u * 0.8f + v * 0.6f, v * 0.8f - u * 0.6f, 9000.f, 5) - 1.f);
		float	b = 1.f - fabsf (2.f * FarNoise (u * 0.6f - v * 0.8f, v * 0.6f + u * 0.8f, 3700.f, 6) - 1.f);
		float	e = 1.f - fabsf (2.f * FarNoise (u, v, 1300.f, 7) - 1.f);
		z += m[2] * (1.1f * (a * a - 0.33f) + 0.55f * a * (b - 0.5f) + 0.2f * b * (e - 0.5f));
	}
	return z;
}

// the lakes' and the sea's height there, dry or not. The nearest corner's: two waters never mix
static float FarStill (float x, float y)
{
	int		ix = (int) (CLAMP (0.f, (x - far_map.org[0]) / far_map.cell, far_map.w - 1.f) + 0.5f), iy = (int) (CLAMP (0.f, (y - far_map.org[1]) / far_map.cell, far_map.h - 1.f) + 0.5f);
	return far_map.c[iy * far_map.w + ix].water;
}

typedef struct { float off, half, share, level, depth, t; const farreach_t *r; } farbank_t;

// the nearest river there, and how far its bank is (less than 0 in it), as squares of that size can show it
static qboolean FarRiver (float x, float y, float cell, farbank_t *b)
{
	int		ix = (int) floorf ((x - far_map.org[0]) / FAR_BUCKET), iy = (int) floorf ((y - far_map.org[1]) / FAR_BUCKET), i;
	float	uneven = 0.f;

	b->off = 1e6f;
	if (!far_rivers.all || ix < 0 || iy < 0 || ix >= far_rivers.w || iy >= far_rivers.h)
		return false;
	for (i = far_rivers.first[iy * far_rivers.w + ix]; i < far_rivers.first[iy * far_rivers.w + ix + 1]; i++)
	{
		const farreach_t	*r = &far_rivers.all[far_rivers.in[i]];
		const farpoint_t	*p = r->p, *q = p + 1;
		float	dx = q->at[0] - p->at[0], dy = q->at[1] - p->at[1], t = ((x - p->at[0]) * dx + (y - p->at[1]) * dy) / q_max (dx * dx + dy * dy, 1e-3f), half, wide, off;

		if (uneven == 0.f)
			uneven = 0.84f + 0.32f * FarNoise (x, y, 230.f, 41);
		t = CLAMP (0.f, t, 1.f);
		dx = x - p->at[0] - dx * t; dy = y - p->at[1] - dy * t;
		half = (p->half + (q->half - p->half) * t) * uneven;
		wide = q_max (half, 0.75f * cell);
		off = sqrtf (dx * dx + dy * dy) - wide;
		if (off >= b->off || half < FAR_FAINT * wide)
			continue;
		b->off = off; b->half = wide; b->share = half / wide;
		b->level = p->level + (q->level - p->level) * t;
		b->depth = r->depth;
		b->r = r; b->t = t;
	}
	return b->off < 1e5f;
}

// a river's bed and its banks cut into the land, where the corners of the map are too far apart for it
static float FarBed (const farbank_t *b, float z, float still)
{
	float	off = q_max (b->off, 0.f), up = b->level + 5.f + 0.55f * off;

	if (b->off < 0.f)
	{
		float	t = (b->off + b->half) / b->half;
		up = b->level - b->depth * (1.f - t * t);
	}
	if (z < still)
		return q_min (z, up);		// (in a lake no banks are built)
	if (b->off < 0.f || z > up)
		return up;
	return q_max (z, b->level + q_min (5.f + 0.55f * off, 18.f) - 0.3f * q_max (off - 170.f, 0.f));
}

// how far a place lies from a house's level ground, 0 on it
static float FarOff (const farlevel_t *l, float x, float y)
{
	float	dx = x - l->at[0], dy = y - l->at[1], a = dx * l->c + dy * l->s, b = dy * l->c - dx * l->s;
	a = q_max (0.f, q_max (l->box[0] - a, a - l->box[2]));
	b = q_max (0.f, q_max (l->box[1] - b, b - l->box[3]));
	return sqrtf (a * a + b * b);
}

// how high the land is at a corner of squares of that size; water: see farring_t
static float FarMake (float x, float y, float cell, float *water)
{
	float	px = CLAMP (far_box[0], x, far_box[2]), py = CLAMP (far_box[1], y, far_box[3]), dx = x - px, dy = y - py, d = sqrtf (dx * dx + dy * dy), z, e, t;
	int		w = fpa_land.w, h = fpa_land.h, i;
	float	inside = 0.f;

	if (water)
		water[1] = 1.f;
	if (fpa_land.follows)
	{
		z = FarHills (x, y);
		d = 1e6f;
		goto hills;
	}
	if (d == 0.f)
	{	// under the fine land: down from its nearest edge
		float	s[4] = {x - far_box[0], y - far_box[1], far_box[2] - x, far_box[3] - y};
		int		k, best = 0;
		for (k = 1; k < 4; k++)
			if (s[k] < s[best])
				best = k;
		inside = s[best];
		if (best & 1)
			py = far_box[best];
		else
			px = far_box[best];
	}
	// the edge's own place along the way round
	px = (px - far_box[0]) / FPA_LAND_CELL; py = (py - far_box[1]) / FPA_LAND_CELL;
	if (py <= 0.f)
		t = px;
	else if (px >= w)
		t = w + py;
	else if (py >= h)
		t = w + h + (w - px);
	else
		t = 2 * w + h + (h - py);
	i = (int) t;
	t -= i;
	i %= far_edges;
	e = far_edge[0][i] * (1.f - t) + far_edge[0][(i + 1) % far_edges] * t;
	if (water)
		water[0] = FPA_NO_LAND;
	if (inside > 0.f)
		return e - q_min (inside * 0.6f, 60.f);
	z = FarSmooth (0.f, 420.f, d);
	e = e * (1.f - z) + (far_edge[1][i] * (1.f - t) + far_edge[1][(i + 1) % far_edges] * t) * z;
	t = FarSmooth (0.f, FAR_JOIN, d);
	z = e * (1.f - t) + t * FarHills (x, y);
hills:
	z += FarSmooth (0.f, 260.f, d) * (26.f * (FarNoise (x, y, 420.f, 9) - 0.5f) + 9.f * (FarNoise (x, y, 130.f, 10) - 0.5f) + 2.4f * (FarNoise (x, y, 45.f, 11) - 0.5f));
	{
		farbank_t	b;
		float		still = FarStill (x, y);
		qboolean	by = FarRiver (x, y, cell, &b);
		if (water)
			water[0] = still;
		if (by)
		{
			if (water && b.off < cell && (z >= still || still < b.level - 1.f))
			{	// (one corner past its bank too, where the ground is higher)
				water[0] = b.level;
				water[1] = b.share;
			}
			z = FarBed (&b, z, still);
		}
	}
	for (i = 0; i < far_numlevels; i++)
	{	// a house's ground: level, but for its small bumps, and round it cut into the slope and heaped out over it
		const farlevel_t	*l = &far_levels[i];
		float	up = l->at[2] + 2.4f * (FarNoise (x, y, 45.f, 11) - 0.5f), most = fabsf (z - up) / FAR_BANK;
		if (fabsf (x - l->at[0]) > most + 800.f || fabsf (y - l->at[1]) > most + 800.f)
			continue;
		most = FAR_BANK * FarOff (l, x, y);
		z = CLAMP (up - most, z, up + most);
	}
	return z;
}

#define FAR_MOD(i)	(((i) % FAR_N + FAR_N) % FAR_N)

static THREAD_LOCAL struct { int at[2], w, h; float *z; } far_held;

void FPA_FarHold (const float *mins, const float *maxs)
{
	int		x, y;
	float	*z;

	free (far_held.z);
	far_held.z = NULL;
	if (!mins || !fpa_far)
		return;
	for (x = 0; x < 2; x++)
		far_held.at[x] = (int) floorf (mins[x] / FPA_FAR_CELL) - 2;
	far_held.w = (int) floorf (maxs[0] / FPA_FAR_CELL) + 4 - far_held.at[0];
	far_held.h = (int) floorf (maxs[1] / FPA_FAR_CELL) + 4 - far_held.at[1];
	z = (float *) malloc (far_held.w * far_held.h * sizeof (float));
	for (y = 0; y < far_held.h; y++)
		for (x = 0; x < far_held.w; x++)
			z[y * far_held.w + x] = FarMake ((far_held.at[0] + x) * (float) FPA_FAR_CELL, (far_held.at[1] + y) * (float) FPA_FAR_CELL, FPA_FAR_CELL, NULL);
	far_held.z = z;
}

const void *FPA_FarHeld (void)
{
	return &far_held;
}

void FPA_FarUse (const void *held)	// another thread's, which keeps it meanwhile
{
	memcpy (&far_held, held, sizeof (far_held));
}

qboolean FPA_FarApart (void)	// the land's heights are kept for this thread, which asks nothing else for them
{
	return far_held.z != NULL;
}

static float FarCorner (int x, int y)	// of the finest ring's squares
{
	farring_t	*r = &far_rings[0];

	if (far_held.z)
	{
		int		ix = x - far_held.at[0], iy = y - far_held.at[1];
		if (ix >= 0 && iy >= 0 && ix < far_held.w && iy < far_held.h)
			return far_held.z[iy * far_held.w + ix];
	}
	else if (r->on && abs (x - r->at[0]) < FAR_N / 2 && abs (y - r->at[1]) < FAR_N / 2)
		return r->z[FAR_MOD (y) * FAR_N + FAR_MOD (x)];
	return FarMake (x * (float) FPA_FAR_CELL, y * (float) FPA_FAR_CELL, FPA_FAR_CELL, NULL);
}

float FPA_FarZ (float x, float y)
{
	int		ix, iy;
	float	a, b, s;

	x /= FPA_FAR_CELL; y /= FPA_FAR_CELL;
	ix = (int) floorf (x); iy = (int) floorf (y);
	x -= ix; y -= iy;
	a = FarCorner (ix, iy);
	b = FarCorner (ix + 1, iy + 1);
	if (x > y)
	{
		s = FarCorner (ix + 1, iy);
		return a + x * (s - a) + y * (b - s);
	}
	s = FarCorner (ix, iy + 1);
	return a + y * (s - a) + x * (b - s);
}

// the water's surface, FPA_NO_LAND where it is dry
float FPA_FarWater (float x, float y)
{
	farbank_t	b;
	float		z = FPA_FarZ (x, y), still = FarStill (x, y);

	if (z < still)
		return still;
	return FarRiver (x, y, FPA_FAR_CELL, &b) && b.off < FPA_FAR_CELL && z < b.level ? b.level : FPA_NO_LAND;
}

/*
=============
FPA_FarSoak

Ground water stands level with the lake or river beside it, and goes over to what the land has by
itself SOAK_REACH from it. It follows the land, but flatter (USGS Circular 1186): deeper under a
hill than in a valley. A swamp has it at the surface, a desert tens of meters down, and there a
river wets only a strip along it. Nowhere is it lower than the sea. Worked out at points SOAK_CELL
apart and kept, for what is dug asks a few times a second.
=============
*/
#define SOAK_REACH	1000.f		// 36 m
#define SOAK_CELL	64
#define SOAK_HILL	0.35f		// this much of a hill's height is dry
#define SOAK_DESERT	1100.f		// 40 m

static const farsoak_t *FarSoakAt (int ix, int iy)
{
	unsigned int	k = ((unsigned int) ix * 73856093u ^ (unsigned int) iy * 19349663u) & (countof (far_soak) - 1);
	float			x = ix * (float) SOAK_CELL, y = iy * (float) SOAK_CELL, best, reach, l = 0.f, r, z, low, dry = 0.f, s[8];
	int				i;

	if (!far_soak[k].made || far_soak[k].x != ix || far_soak[k].y != iy)
	{
		far_soak[k].s.swamp = 0.f;
		if (FarSeen (x, y, s))
		{
			dry = FarSmooth (0.3f, 0.7f, s[7]);
			far_soak[k].s.swamp = FarSmooth (0.2f, 0.6f, s[4]);
		}
		best = reach = SOAK_REACH * (1.f - 0.65f * dry);
		z = low = FPA_FarZ (x, y);
		for (i = 0; i < 16; i++)
		{
			r = i & 1 ? 1400.f : 4200.f;
			low = q_min (low, FPA_FarZ (x + r * cosf (i * (float) M_PI / 8.f), y + r * sinf (i * (float) M_PI / 8.f)));
		}
		far_soak[k].s.more = SOAK_HILL * (z - low) + SOAK_DESERT * dry;
		for (i = 0; i < far_rivers.many; i++)
		{
			const farpoint_t	*p = far_rivers.all[i].p, *q = p + 1;
			float	dx = q->at[0] - p->at[0], dy = q->at[1] - p->at[1], t = ((x - p->at[0]) * dx + (y - p->at[1]) * dy) / q_max (dx * dx + dy * dy, 1e-3f), off;
			t = CLAMP (0.f, t, 1.f);
			dx = x - p->at[0] - dx * t; dy = y - p->at[1] - dy * t;
			off = q_max (sqrtf (dx * dx + dy * dy) - p->half - (q->half - p->half) * t, 0.f);
			if (off < best)
			{
				best = off;
				l = p->level + (q->level - p->level) * t;
			}
		}
		for (r = 0.f; r < best; r += 24.f + 0.08f * r)
			for (i = 0; i < 16; i++)
			{
				float	u = x + r * cosf (i * (float) M_PI / 8.f), v = y + r * sinf (i * (float) M_PI / 8.f), still = FarStill (u, v);
				if (FPA_FarZ (u, v) < still)
				{
					best = r;
					l = still;
					break;
				}
			}
		far_soak[k].x = ix; far_soak[k].y = iy;
		far_soak[k].made = true;
		far_soak[k].s.share = FarSmooth (reach, 0.f, best);
		far_soak[k].s.level = l * far_soak[k].s.share;
		Con_DPrintf2 ("FPA: water %.0f from %.0f %.0f, level %.1f, the land %.1f; else %.0f deeper than a meadow's, swamp %.1f\n", best, x, y, l, z, far_soak[k].s.more, far_soak[k].s.swamp);
	}
	return &far_soak[k].s;
}

float FPA_FarSoak (float x, float y, float top, float deep, float *near_)
{
	float	u = x / SOAK_CELL, v = y / SOAK_CELL, share = 0.f, level = 0.f, more = 0.f, swamp = 0.f;
	int		ix = (int) floorf (u), iy = (int) floorf (v), i;

	u -= ix; v -= iy;
	for (i = 0; i < 4; i++)
	{
		float	k = (i & 1 ? u : 1.f - u) * (i & 2 ? v : 1.f - v);
		const farsoak_t	*s = FarSoakAt (ix + (i & 1), iy + (i >> 1));
		share += k * s->share; level += k * s->level; more += k * s->more; swamp += k * s->swamp;
	}
	*near_ = q_max (share, swamp);
	deep += more;
	level = q_min (q_max ((top - deep) * (1.f - share) + level, FarStill (x, y)), top - 3.f);
	return level + (top - 3.f - level) * swamp;
}

/*
=============
FPA_FarRun

The same where the land is that high; and how it runs there, units a second east and north. A river
goes as fast as its fall and its depth let it over its bed: Manning's rule, as fpa_water.c has it.
=============
*/
#define RUN_LEAST	0.0004f		// even a slow river falls 40 cm in a kilometer
float FPA_FarRun (float x, float y, float z, float *run)
{
	farbank_t	b;
	float		still = FarStill (x, y), level = z < still ? still : FPA_NO_LAND, way[3], l;
	int			k;

	run[0] = run[1] = 0.f;
	if (!FarRiver (x, y, FPA_FAR_CELL, &b) || b.off >= FPA_FAR_CELL)
		return level;
	if (level == FPA_NO_LAND && z < b.level)
		level = b.level;
	if (level == FPA_NO_LAND)
		return level;
	for (k = 0; k < 3; k++)
		way[k] = b.r->run[0][k] + (b.r->run[1][k] - b.r->run[0][k]) * b.t;
	l = sqrtf (way[0] * way[0] + way[1] * way[1]);
	if (l < 0.01f)
		return level;
	l = 60.7f * sqrtf (q_max (way[2], RUN_LEAST)) * powf (q_min (level - z, b.depth), 0.6667f) / l;
	if (level == still)
		l *= FarSmooth (0.f, -0.8f * b.half, b.off);	// into a lake: it loses itself
	run[0] = way[0] * l;
	run[1] = way[1] * l;
	return level;
}

float FPA_FarHigh (void)	// nothing of the land or its water is higher
{
	return far_map.high;
}

/*
=============
FPA_FarAir

The land as the weather over it takes it (the server's LAND): how much of each square is water, of
100, and how high it stands over the map's lowest, in meters; rows from the south. The air is 256 km
across, far more than a map, so the map is stretched to fill it, with mid in the middle and nothing
of it left out (user, 2026-12-26: "just stretch the radar map for now"); its edge carries on outward.
Rivers are too narrow to tell. False: no wide land.
=============
*/
#define AIR_SAMPLES	8		// a square's, each way
qboolean FPA_FarAir (const float *mid, int water[FPA_AIR_N][FPA_AIR_N], int high[FPA_AIR_N][FPA_AIR_N])
{
	static float	z[FPA_AIR_N][FPA_AIR_N];
	float			reach = 0.f, low = 1e6f, step;
	int				i, j, k, wet;

	if (!fpa_far)
		return false;
	for (k = 0; k < 2; k++)
	{
		float	far_end = far_map.org[k] + ((k ? far_map.h : far_map.w) - 1) * far_map.cell;
		reach = q_max (reach, q_max (mid[k] - far_map.org[k], far_end - mid[k]));
	}
	step = 2.f * reach / (FPA_AIR_N * AIR_SAMPLES);
	for (j = 0; j < FPA_AIR_N; j++)
		for (i = 0; i < FPA_AIR_N; i++)
		{
			for (z[j][i] = 0.f, wet = k = 0; k < AIR_SAMPLES * AIR_SAMPLES; k++)
			{
				float	x = mid[0] - reach + (i * AIR_SAMPLES + k % AIR_SAMPLES + 0.5f) * step, y = mid[1] - reach + (j * AIR_SAMPLES + k / AIR_SAMPLES + 0.5f) * step;
				int		ix = (int) (CLAMP (0.f, (x - far_map.org[0]) / far_map.cell, far_map.w - 1.f) + 0.5f), iy = (int) (CLAMP (0.f, (y - far_map.org[1]) / far_map.cell, far_map.h - 1.f) + 0.5f);
				const farcorner_t	*c = &far_map.c[iy * far_map.w + ix];
				wet += c->water > c->z;
				z[j][i] += q_max (c->water, c->z) / (AIR_SAMPLES * AIR_SAMPLES);
			}
			water[j][i] = (wet * 100 + AIR_SAMPLES * AIR_SAMPLES / 2) / (AIR_SAMPLES * AIR_SAMPLES);
			low = q_min (low, z[j][i]);
		}
	for (j = 0; j < FPA_AIR_N; j++)
		for (i = 0; i < FPA_AIR_N; i++)
			high[j][i] = CLAMP (0, (int) ((z[j][i] - low) / 28.f + 0.5f), 4095);
	return true;
}

// the map's rivers, and which of them tell in each bucket
static void FarRivers (const byte *f, const byte *end)
{
	int			lines, i, k, n = 0, x, y, pass;
	const byte	*start = f;
	float		cell;

	for (pass = 0; pass < 2; pass++)
	{
		f = start;
		memcpy (&lines, f, 4);
		f += 4;
		for (n = i = 0; i < lines && f + 8 <= end; i++)
		{
			int		many;
			memcpy (&many, f, 4);
			if (many < 2 || many > (end - f - 8) / (int) sizeof (farpoint_t))
				break;
			for (k = 0; k + 1 < many; k++, n++)
				if (pass)
				{
					const farpoint_t	*p = (const farpoint_t *) (f + 8);
					float	down = p[0].level < p[many - 1].level ? -1.f : 1.f;		// drawn from its mouth up
					int		e, m;
					for (e = 0; e < 2; e++)
					{	// at a point, from the one before it to the one after
						const farpoint_t	*a = &p[q_max (k + e - 1, 0)], *c = &p[q_min (k + e + 1, many - 1)];
						float	d[2] = {c->at[0] - a->at[0], c->at[1] - a->at[1]}, l = q_max (sqrtf (d[0] * d[0] + d[1] * d[1]), 1.f);
						for (m = 0; m < 2; m++)
							far_rivers.all[n].run[e][m] = down * d[m] / l;
						far_rivers.all[n].run[e][2] = q_max (down * (a->level - c->level) / l, 0.f);
					}
					far_rivers.all[n].p = (const farpoint_t *) (f + 8) + k;
					memcpy (&far_rivers.all[n].depth, f + 4, 4);
					far_map.low = q_min (far_map.low, far_rivers.all[n].p->level - far_rivers.all[n].depth);
				}
			f += 8 + many * sizeof (farpoint_t);
		}
		if (!n)
			return;
		if (!pass)
			far_rivers.all = (farreach_t *) malloc (n * sizeof (farreach_t));
	}
	far_rivers.many = n;
	far_rivers.w = (int) ceilf (far_map.w * far_map.cell / FAR_BUCKET);
	far_rivers.h = (int) ceilf (far_map.h * far_map.cell / FAR_BUCKET);
	far_rivers.first = (int *) calloc (far_rivers.w * far_rivers.h + 2, sizeof (int));
	for (pass = 0; pass < 2; pass++)
	{	// counted, then filled in from each bucket's end
		for (i = 0; i < n; i++)
		{
			const farpoint_t	*p = far_rivers.all[i].p;
			float	half = q_max (p[0].half, p[1].half) * 1.2f, reach;
			int		box[4];
			for (cell = FPA_FAR_CELL; half >= FAR_FAINT * 0.75f * cell * 2.f && cell < FPA_FAR_CELL << (FAR_LEVELS - 1); )
				cell *= 2.f;		// the widest squares it is seen in
			reach = q_max (half, 0.75f * cell) + q_max (cell, 260.f);
			for (k = 0; k < 2; k++)
			{
				int		most = (k ? far_rivers.h : far_rivers.w) - 1;
				box[k] = CLAMP (0, (int) floorf ((q_min (p[0].at[k], p[1].at[k]) - reach - far_map.org[k]) / FAR_BUCKET), most);
				box[k + 2] = CLAMP (0, (int) floorf ((q_max (p[0].at[k], p[1].at[k]) + reach - far_map.org[k]) / FAR_BUCKET), most);
			}
			for (y = box[1]; y <= box[3]; y++)
				for (x = box[0]; x <= box[2]; x++)
					if (pass)
						far_rivers.in[--far_rivers.first[y * far_rivers.w + x]] = i;
					else
						far_rivers.first[y * far_rivers.w + x]++;
		}
		if (!pass)
		{
			for (i = 1; i <= far_rivers.w * far_rivers.h; i++)
				far_rivers.first[i] += far_rivers.first[i - 1];
			far_rivers.in = (int *) malloc (q_max (1, far_rivers.first[far_rivers.w * far_rivers.h]) * sizeof (int));
		}
	}
}

// where the map says one begins, else its middle
static void FarBegins (const qmodel_t *world)
{
	const char	*data = world->entities;
	char		key[64];
	qboolean	is = false, begun = false, level = false;
	vec3_t		at;
	float		angle = 0.f, box[4] = {0.f, 0.f, 0.f, 0.f};
	int			k;

	free (far_levels);
	far_levels = NULL;
	far_numlevels = 0;
	for (k = 0; k < 2; k++)
		far_start[k] = far_map.org[k] + 0.5f * far_map.cell * ((k ? far_map.h : far_map.w) - 1);
	at[0] = at[1] = 0.f;
	while (data && (data = COM_Parse (data)) != NULL)
	{
		if (com_token[0] == '{')
		{
			is = level = false;
			angle = 0.f;
		}
		else if (com_token[0] == '}')
		{
			if (is && !begun)
			{
				far_start[0] = at[0];
				far_start[1] = at[1];
				begun = true;
			}
			if (level)
			{
				farlevel_t	*l;
				far_levels = (farlevel_t *) realloc (far_levels, (far_numlevels + 1) * sizeof (*far_levels));
				l = &far_levels[far_numlevels++];
				VectorCopy (at, l->at);
				l->c = cosf (DEG2RAD (angle));
				l->s = sinf (DEG2RAD (angle));
				memcpy (l->box, box, sizeof (box));
			}
		}
		else
		{
			q_strlcpy (key, com_token, sizeof (key));
			data = COM_Parse (data);
			if (!strcmp (key, "origin"))
				sscanf (com_token, "%f %f %f", &at[0], &at[1], &at[2]);
			else if (!strcmp (key, "angle"))
				angle = (float) atof (com_token);
			else if (!strcmp (key, "box"))
				sscanf (com_token, "%f %f %f %f", &box[0], &box[1], &box[2], &box[3]);
			else if (!strcmp (key, "classname"))
			{
				is = !strcmp (com_token, "info_player_start");
				level = !strcmp (com_token, "fpa_level");
			}
		}
	}
}

/*
=============
FPA_FarStart

After the fine land is loaded; the land is wide when the map has a .far file. A map with no fine
land of its own gets one that follows the player (fpa_land.c FPA_LandFollow)
=============
*/
void FPA_FarStart (const qmodel_t *world)
{
	int		i, k, w = fpa_land.w, h = fpa_land.h;

	if (world && strcmp (far_map.name, world->name))
	{	// "FPF2", corners along x and y, units between them, where the first lies, then all of them (farcorner_t);
		// and the rivers: how many, then each one's points, its depth, and the points (farpoint_t); game/tools/worldedit and worldmap.py
		char	name[MAX_QPATH];
		byte	*file;
		free (far_map.file);
		free (far_map.look);
		free (far_rivers.all);
		free (far_rivers.first);
		free (far_rivers.in);
		memset (&far_rivers, 0, sizeof (far_rivers));
		memset (&far_map, 0, sizeof (far_map));
		memset (far_soak, 0, sizeof (far_soak));
		q_strlcpy (far_map.name, world->name, sizeof (far_map.name));
		COM_StripExtension (world->name, name, sizeof (name));
		COM_AddExtension (name, ".far", sizeof (name));
		file = COM_LoadMallocFile (name, NULL);
		if (file)
		{
			int		n[2], size = (int) com_filesize;
			memcpy (n, file + 4, 8);
			if (!memcmp (file, "FPF2", 4) && n[0] > 3 && n[1] > 3 && n[0] <= 4096 && n[1] <= 4096 && size >= 28 + (long long) n[0] * n[1] * (int) sizeof (farcorner_t))
			{
				far_map.w = n[0];
				far_map.h = n[1];
				memcpy (&far_map.cell, file + 12, 4);
				memcpy (far_map.org, file + 16, 8);
				far_map.file = file;
				far_map.c = (farcorner_t *) (file + 24);
				far_map.low = 1e6f; far_map.high = -1e6f;
				for (i = 0; i < n[0] * n[1]; i++)
				{	// (FarHills: the most the hills and the rock can add, and the small ups and downs of FarMake)
					const farcorner_t	*c = &far_map.c[i];
					float	up = 0.25f * (abs (c->rise[0]) + 1.2f * abs (c->rise[1])) + 20.f;
					far_map.low = q_min (far_map.low, c->z - up);
					far_map.high = q_max (far_map.high, q_max (c->z + up, c->water));
				}
				// behind the rivers, at the very end: where no trees are to stand, "TREE", whether they grow by themselves
				far_map.wild = true;
				far_map.bare = NULL;
				if (size >= 36 + (long long) n[0] * n[1] * (int) (sizeof (farcorner_t) + 1) && !memcmp (file + size - 8, "TREE", 4))
				{
					int	wild;
					memcpy (&wild, file + size - 4, 4);
					far_map.wild = wild != 0;
					far_map.bare = file + size - 8 - n[0] * n[1];
				}
				FarRivers (file + 24 + n[0] * n[1] * sizeof (farcorner_t), file + size);
				FarLooks ();
				FarBegins (world);
			}
			else
			{
				Con_Warning ("%s is no wide land\n", name);
				free (file);
			}
		}
	}
	fpa_far = far_map.w != 0;
	for (i = 0; i < FAR_LEVELS; i++)
		far_rings[i].on = false;
	if (!fpa_far)
		return;
	if (!fpa_land.on)
		FPA_LandFollow (far_start);
	if (fpa_land.follows)
	{
		far_box[0] = far_box[1] = 1e9f;
		far_box[2] = far_box[3] = -1e9f;
		return;
	}
	far_box[0] = fpa_land.org[0]; far_box[1] = fpa_land.org[1];
	far_box[2] = far_box[0] + w * FPA_LAND_CELL; far_box[3] = far_box[1] + h * FPA_LAND_CELL;
	far_edges = 2 * (w + h);
	for (k = 0; k < 2; k++)
		far_edge[k] = (float *) realloc (far_edge[k], far_edges * sizeof (float));
	for (i = 0; i < far_edges; i++)
	{
		int		x = i < w ? i : i < w + h ? w : i < 2 * w + h ? 2 * w + h - i : 0;
		int		y = i < w ? 0 : i < w + h ? i - w : i < 2 * w + h ? h : 2 * w + 2 * h - i;
		far_edge[0][i] = fpa_land.v[y * (w + 1) + x][3];
	}
	for (i = 0; i < far_edges; i++)
	{
		float	sum = 0.f;
		for (k = -40; k <= 40; k++)
			sum += far_edge[0][(i + k + far_edges) % far_edges];
		far_edge[1][i] = sum / 81.f;
	}
}

/*
=============
FPA_FarFrame

The rings move with the player, a pair of their squares at a time: only the corners that come
into one are worked out. Then how high the hills' shadow stands over each, a ring a frame.
=============
*/
void FPA_FarFrame (void)
{
	int		i, k, n, x, y;
	double	t = Sys_DoubleTime ();
	qboolean	all = false;

	if (!fpa_far || !glprogs.fpa_farshade)
		return;
	if (!far_heights)
		for (i = 0; i < 3; i++)
		{
			GLuint	*tex = i == 2 ? &far_waters : i ? &far_shades : &far_heights;
			glGenTextures (1, tex);
			GL_BindNative (GL_TEXTURE0, GL_TEXTURE_2D_ARRAY, *tex);
			GL_ObjectLabelFunc (GL_TEXTURE, *tex, -1, i == 2 ? "fpa far waters" : i ? "fpa far shadows" : "fpa far land");
			GL_TexImage3DFunc (GL_TEXTURE_2D_ARRAY, 0, i == 2 ? GL_RG32F : GL_R32F, FAR_N, FAR_N, FAR_LEVELS, 0, i == 2 ? GL_RG : GL_RED, GL_FLOAT, NULL);
			glTexParameteri (GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAX_LEVEL, 0);
			glTexParameteri (GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, i == 2 ? GL_NEAREST : GL_LINEAR);
			glTexParameteri (GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, i == 2 ? GL_NEAREST : GL_LINEAR);
			glTexParameteri (GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_REPEAT);
			glTexParameteri (GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_REPEAT);
		}
	if (!far_map.sent)
	{
		int		all = far_map.w * far_map.h;
		short	*b = (short *) malloc (all * 8);
		if (!far_mapped)
			glGenTextures (1, &far_mapped);
		GL_BindNative (GL_TEXTURE0, GL_TEXTURE_2D_ARRAY, far_mapped);
		GL_TexImage3DFunc (GL_TEXTURE_2D_ARRAY, 0, GL_RGBA16_SNORM, far_map.w, far_map.h, 3, 0, GL_RGBA, GL_SHORT, NULL);
		for (k = 0; k < 3; k++)
		{
			for (i = 0; i < all; i++)
			{	// the way to the nearest road, forest, fields; swamp, stone, hills, desert; how dry, how near water, less grass, more
				const farcorner_t	*c = &far_map.c[i];
				for (x = 0; x < 4; x++)
					b[i * 4 + x] = k == 2 ? (short) (far_map.look[i][x] * 32767 / 255) : !k && x < 2 ? c->road[x] : (short) (c->share[k * 4 + x - 2] * 32767 / 255);
			}
			GL_TexSubImage3DFunc (GL_TEXTURE_2D_ARRAY, 0, 0, 0, k, far_map.w, far_map.h, 1, GL_RGBA, GL_SHORT, b);
		}
		glTexParameteri (GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAX_LEVEL, 0);
		glTexParameteri (GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glTexParameteri (GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTexParameteri (GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri (GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		free (b);
		far_map.sent = true;
	}
	for (i = 0; i < FAR_LEVELS; i++)
	{
		farring_t	*r = &far_rings[i];
		float		cell = (float) (FPA_FAR_CELL << i);
		int			to[2], from[2];

		for (k = 0; k < 2; k++)
		{
			to[k] = 2 * (int) floorf (r_refdef.vieworg[k] / (2.f * cell) + 0.5f);
			from[k] = r->at[k];
			if (!r->on || abs (to[k] - from[k]) >= FAR_N)
				from[k] = to[k] - FAR_N;
		}
		if (r->on && to[0] == r->at[0] && to[1] == r->at[1])
			continue;
		all = all || !r->on;
		for (y = to[1] - FAR_N / 2; y < to[1] + FAR_N / 2; y++)
			for (x = to[0] - FAR_N / 2; x < to[0] + FAR_N / 2; x++)
			{
				if (x >= from[0] - FAR_N / 2 && x < from[0] + FAR_N / 2 && y >= from[1] - FAR_N / 2 && y < from[1] + FAR_N / 2)
				{	// known already: on past the rest of what is
					x = q_min (from[0] + FAR_N / 2, to[0] + FAR_N / 2) - 1;
					continue;
				}
				n = FAR_MOD (y) * FAR_N + FAR_MOD (x);
				r->z[n] = FarMake (x * cell, y * cell, cell, r->water[n]);
			}
		// what changed, in whole columns and rows
		for (n = 0; n < 2; n++)
		{
			const float	*from_ = n ? r->water[0] : r->z;
			GLenum		kind = n ? GL_RG : GL_RED;
			int			step = n + 1, by;
			GL_BindNative (GL_TEXTURE0, GL_TEXTURE_2D_ARRAY, n ? far_waters : far_heights);
			if (!r->on || abs (to[0] - r->at[0]) + abs (to[1] - r->at[1]) > 16)
			{
				GL_TexSubImage3DFunc (GL_TEXTURE_2D_ARRAY, 0, 0, 0, i, FAR_N, FAR_N, 1, kind, GL_FLOAT, from_);
				continue;
			}
			by = to[0] - r->at[0];
			glPixelStorei (GL_UNPACK_ROW_LENGTH, FAR_N);
			for (k = 0; k < abs (by); k++)
			{
				x = FAR_MOD (by > 0 ? to[0] + FAR_N / 2 - 1 - k : to[0] - FAR_N / 2 + k);
				GL_TexSubImage3DFunc (GL_TEXTURE_2D_ARRAY, 0, x, 0, i, 1, FAR_N, 1, kind, GL_FLOAT, from_ + x * step);
			}
			glPixelStorei (GL_UNPACK_ROW_LENGTH, 0);
			by = to[1] - r->at[1];
			for (k = 0; k < abs (by); k++)
			{
				y = FAR_MOD (by > 0 ? to[1] + FAR_N / 2 - 1 - k : to[1] - FAR_N / 2 + k);
				GL_TexSubImage3DFunc (GL_TEXTURE_2D_ARRAY, 0, 0, y, i, FAR_N, 1, 1, kind, GL_FLOAT, from_ + y * FAR_N * step);
			}
		}
		r->at[0] = to[0];
		r->at[1] = to[1];
		r->on = true;
	}
	if (all)
		Con_DPrintf ("FPA: the wide land, %.0f ms\n", (Sys_DoubleTime () - t) * 1000.0);

	{
		int			at[FAR_LEVELS][4];
		const float	*sun = r_framedata.fpasun[2] > -0.02f ? r_framedata.fpasun : r_framedata.fpamoon;
		memset (at, 0, sizeof (at));
		for (i = 0; i < FAR_LEVELS; i++)
		{
			at[i][0] = far_rings[i].at[0];
			at[i][1] = far_rings[i].at[1];
		}
		GL_UseProgram (glprogs.fpa_farshade);
		GL_BindNative (GL_TEXTURE0, GL_TEXTURE_2D_ARRAY, far_heights);
		GL_BindImageTextureFunc (0, far_shades, 0, GL_TRUE, 0, GL_WRITE_ONLY, GL_R32F);
		GL_Uniform4fFunc (1, sun[0], sun[1], sun[2], far_map.high - far_map.low);
		for (i = 0; i < FAR_LEVELS; i++)
			GL_Uniform4fFunc (2 + i, (float) at[i][0], (float) at[i][1], (float) (FPA_FAR_CELL << i), 0.f);
		for (i = 0; i < (all ? FAR_LEVELS : 1); i++)
		{
			GL_Uniform1iFunc (0, all ? i : far_shaded++ % FAR_LEVELS);
			GL_DispatchComputeFunc (FAR_N / 8, FAR_N / 8, 1);
		}
		GL_MemoryBarrierFunc (GL_TEXTURE_FETCH_BARRIER_BIT);
	}
}

void FPA_FarGroundUse (int unit)
{
	GL_BindNative (GL_TEXTURE0 + unit, GL_TEXTURE_2D_ARRAY, far_heights);
}

// the hills' shadows, each ring's middle and squares, for the program in use (its texture 2, uniforms 20 on)
void FPA_FarShadeUse (void)
{
	int		i;

	GL_Uniform1iFunc (19, fpa_far && far_shades);
	if (!fpa_far || !far_shades)
		return;
	GL_BindNative (GL_TEXTURE2, GL_TEXTURE_2D_ARRAY, far_shades);
	for (i = 0; i < FAR_LEVELS; i++)
		GL_Uniform4fFunc (20 + i, (float) far_rings[i].at[0], (float) far_rings[i].at[1], (float) (FPA_FAR_CELL << i), 0.f);
}

// what the map says of a place
static qboolean FarSeen (float x, float y, float *s)
{
	float		u = (x - far_map.org[0]) / far_map.cell, v = (y - far_map.org[1]) / far_map.cell, share[4];
	int			i, k, ix = (int) u, iy = (int) v;

	if (ix < 1 || iy < 1 || ix > far_map.w - 3 || iy > far_map.h - 3)
		return false;
	u -= ix; v -= iy;
	share[0] = (1.f - u) * (1.f - v); share[1] = u * (1.f - v); share[2] = (1.f - u) * v; share[3] = u * v;
	for (k = 0; k < 8; k++)
		s[k] = 0.f;
	for (i = 0; i < 4; i++)
	{	// the way to the nearest road, forest, fields; swamp, stone, hills, desert
		const farcorner_t	*c = &far_map.c[(iy + (i >> 1)) * far_map.w + ix + (i & 1)];
		for (k = 0; k < 8; k++)
			s[k] += share[i] * (k < 2 ? c->road[k] / 32767.f : c->share[k - 2] / 255.f);
	}
	return true;
}

/*
=============
How grounds meet, and where grass grows (DESIGN.md, the user, 2026-12-28)

No strip between two grounds is used twice: the border is worked out from the place. First, once
for the map, how dry each of its corners is (FarLooks): the desert as painted, never narrower than
some 50 m, bent and broken into tongues and islands, drier on ridges and sunny slopes, greener in
hollows and by water. Then at any spot what shows there and how much grass (FarLook): green, straw,
short and thin, tufts on cracked earth, sand. One rule: the ground, the blades, what a dug sod is
and the land seen from afar (gl_shaders.h FPA_GROUNDS, the same sums) all follow it.
=============
*/
#define LOOK_WIDE		672.f	// units each way: how far a hard edge is spread
#define LOOK_WATER		1100.f	// 39 m: as far does open water keep it green

static void FarLooks (void)
{
	int			i, k, x, y, pass, w = far_map.w, h = far_map.h, n = w * h, r = CLAMP (1, (int) (LOOK_WIDE / far_map.cell + 0.5f), 12);
	float		cell = far_map.cell, *dry, *line;
	float		*dist, *level;
	qboolean	any = false;
	double		t = Sys_DoubleTime ();

	free (far_map.look);
	far_map.look = (byte (*)[4]) calloc (n, 4);
	dry = (float *) malloc (n * sizeof (float));
	dist = (float *) malloc (n * sizeof (float));
	level = (float *) malloc (n * sizeof (float));
	line = (float *) malloc ((q_max (w, h) + 1) * sizeof (float));
	for (i = 0; i < n; i++)
	{
		const farcorner_t	*c = &far_map.c[i];
		dry[i] = c->share[5] / 255.f;
		any |= c->share[5] != 0;
		dist[i] = c->water > c->z ? 0.f : 1e6f;
		level[i] = c->water;
		far_map.look[i][2] = c->share[6];
		far_map.look[i][3] = c->share[7];
	}
	for (i = 0; i < far_rivers.many; i++)
	{
		const farpoint_t	*p = far_rivers.all[i].p, *q = p + 1;
		int		steps = 1 + (int) (hypotf (q->at[0] - p->at[0], q->at[1] - p->at[1]) * 2.f / cell), s;
		for (s = 0; s <= steps; s++)
		{
			float	f = (float) s / steps, at[2] = {p->at[0] + (q->at[0] - p->at[0]) * f, p->at[1] + (q->at[1] - p->at[1]) * f};
			float	u = (at[0] - far_map.org[0]) / cell, v = (at[1] - far_map.org[1]) / cell;
			for (k = 0; k < 4; k++)
			{
				float	d;
				x = (int) floorf (u) + (k & 1);
				y = (int) floorf (v) + (k >> 1);
				if (x < 0 || y < 0 || x >= w || y >= h)
					continue;
				d = q_max (hypotf (x - u, y - v) * cell - p->half - (q->half - p->half) * f, 0.f);
				if (d < dist[y * w + x])
				{
					dist[y * w + x] = d;
					level[y * w + x] = p->level + (q->level - p->level) * f;
				}
			}
		}
	}
	// how far the nearest open water is, and how high it stands
	for (pass = 0; pass < 2; pass++)
		for (i = 0; i < n; i++)
		{
			static const signed char	to[4][2] = {{-1, 0}, {0, -1}, {-1, -1}, {1, -1}};
			int		j = pass ? n - 1 - i : i, d = pass ? -1 : 1;
			x = j % w; y = j / w;
			for (k = 0; k < 4; k++)
			{
				int		xx = x + to[k][0] * d, yy = y + to[k][1] * d, m = yy * w + xx;
				float	f;
				if (xx < 0 || yy < 0 || xx >= w || yy >= h)
					continue;
				f = dist[m] + cell * (k < 2 ? 1.f : 1.4142f);
				if (f < dist[j])
				{
					dist[j] = f;
					level[j] = level[m];
				}
			}
		}
	// the desert's edge spread, twice over a box
	for (pass = 0; any && pass < 4; pass++)
	{
		int		many = pass & 1 ? w : h, len = pass & 1 ? h : w, step = pass & 1 ? w : 1;
		for (i = 0; i < many; i++)
		{
			float	*p = dry + (pass & 1 ? i : i * w);
			line[0] = 0.f;
			for (k = 0; k < len; k++)
				line[k + 1] = line[k] + p[k * step];
			for (k = 0; k < len; k++)
			{
				int		a = q_max (k - r / 2 - 1, 0), b = q_min (k + r / 2 + 2, len);
				p[k * step] = (line[b] - line[a]) / (b - a);
			}
		}
	}
	for (y = 0, i = 0; y < h; y++)
		for (x = 0; x < w; x++, i++)
		{
			const farcorner_t	*c = &far_map.c[i];
			float	d = 0.f, lush = dist[i] < LOOK_WATER && dist[i] >= 0.f ? FarSmooth (LOOK_WATER, 0.f, dist[i]) * FarSmooth (170.f, 40.f, c->z - level[i]) : 0.f;
			far_map.look[i][1] = (byte) (lush * 255.f + 0.5f);
			if (!any)
				continue;
			{	// bent: no stretch of it runs as it was painted
				float	at[2] = {far_map.org[0] + x * cell, far_map.org[1] + y * cell}, u, v, much, by[2];
				int		ix, iy;
				much = 420.f + 900.f * FarNoise (at[0], at[1], 9000.f, 61);
				by[0] = much * (0.7f * FarNoise (at[0], at[1], 3100.f, 62) + 0.3f * FarNoise (at[0], at[1], 1100.f, 63) - 0.5f) * 2.f;
				by[1] = much * (0.7f * FarNoise (at[0], at[1], 3100.f, 64) + 0.3f * FarNoise (at[0], at[1], 1100.f, 65) - 0.5f) * 2.f;
				u = CLAMP (0.f, x + by[0] / cell, w - 1.001f);
				v = CLAMP (0.f, y + by[1] / cell, h - 1.001f);
				ix = (int) u; iy = (int) v;
				u -= ix; v -= iy;
				d = (dry[iy * w + ix] * (1.f - u) + dry[iy * w + ix + 1] * u) * (1.f - v) + (dry[(iy + 1) * w + ix] * (1.f - u) + dry[(iy + 1) * w + ix + 1] * u) * v;
				if (d > 0.004f && d < 0.996f)
				{
					int		a = 2, xl = q_max (x - a, 0), xr = q_min (x + a, w - 1), yl = q_max (y - a, 0), yr = q_min (y + a, h - 1);
					float	west = far_map.c[y * w + xl].z, east = far_map.c[y * w + xr].z, south = far_map.c[yl * w + x].z, north = far_map.c[yr * w + x].z;
					float	ridge = CLAMP (-1.f, (c->z - 0.25f * (west + east + south + north)) / (0.08f * a * cell), 1.f), sunny = CLAMP (-1.f, 3.f * (north - south) / (2.f * a * cell), 1.f);
					float	mixes = 4.f * d * (1.f - d);
					d += mixes * (0.9f * (FarNoise (at[0], at[1], 1500.f, 66) - 0.5f) + 0.7f * (FarNoise (at[0], at[1], 560.f, 67) - 0.5f) + 0.25f * ridge + 0.12f * sunny - 0.3f * lush);
				}
				if (dist[i] < 500.f && d > 0.f)		// even in a desert a strip along the water is green
					d -= 0.75f * FarSmooth (500.f, 60.f, dist[i]) * (lush > 0.f);
				far_map.look[i][0] = (byte) (CLAMP (0.f, d, 1.f) * 255.f + 0.5f);
			}
		}
	free (dry);
	free (dist);
	free (level);
	free (line);
	Con_DPrintf ("FPA: how the map's grounds meet: %.0f ms\n", (Sys_DoubleTime () - t) * 1000.0);
}

// as gl_shaders.h Hash and Noise, to the dot: near and far must agree
static float LookHash (int x, int y)
{
	unsigned	h = (unsigned) (x + 1048576) * 1597334677u ^ (unsigned) (y + 1048576) * 3812015801u;
	h = (h ^ h >> 15) * 2246822519u;
	return ((h ^ h >> 13) & 0xffffu) / 65535.f;
}

static float LookNoise (float x, float y)
{
	int		ix = (int) floorf (x), iy = (int) floorf (y);
	float	fx = x - ix, fy = y - iy, a, b;

	fx *= fx * (3.f - 2.f * fx); fy *= fy * (3.f - 2.f * fy);
	a = LookHash (ix, iy); a += (LookHash (ix + 1, iy) - a) * fx;
	b = LookHash (ix, iy + 1); b += (LookHash (ix + 1, iy + 1) - b) * fx;
	return a + (b - a) * fy;
}

// what a spot of the wide land that high is, all 0-1
typedef struct { float grass, straw, lush, earth, sand, stony, cracked, litter, road; } farlook_t;

static qboolean FarLook (float x, float y, float z, farlook_t *o)
{
	float		s[8], l[4] = {0.f, 0.f, 0.f, 0.f}, patch_, field, clump, tuft, q, give, some, rock, road, wood, wet, bare, free_ = 1.f;
	int			i, k, ix, iy;
	float		u, v;

	memset (o, 0, sizeof (*o));
	if (!far_map.look || !FarSeen (x, y, s))
		return false;
	u = (x - far_map.org[0]) / far_map.cell; v = (y - far_map.org[1]) / far_map.cell;
	ix = (int) u; iy = (int) v;
	u -= ix; v -= iy;
	for (i = 0; i < 4; i++)
		for (k = 0; k < 4; k++)
			l[k] += (i & 1 ? u : 1.f - u) * (i & 2 ? v : 1.f - v) * far_map.look[(iy + (i >> 1)) * far_map.w + ix + (i & 1)][k] / 255.f;
	patch_ = LookNoise (x / 34.f + 7.f, y / 34.f + 7.f);
	field = LookNoise (x / 190.f + 3.f, y / 190.f + 3.f);
	clump = LookNoise (x / 26.f + 17.f, y / 26.f + 17.f);
	tuft = LookNoise (x / 7.f, y / 7.f);

	// from meadow to desert (gl_shaders.h FPA_GROUNDS)
	some = FarSmooth (0.f, 0.1f, l[0]) * FarSmooth (1.f, 0.9f, l[0]);
	q = l[0] + some * (0.30f * (field - 0.5f) + 0.22f * (patch_ - 0.5f));
	o->straw = FarSmooth (0.10f, 0.42f, q);
	give = FarSmooth (0.70f, 0.30f, q);
	o->sand = FarSmooth (0.60f, 0.78f, q);
	bare = FarSmooth (0.40f, 0.58f, q) * (1.f - o->sand);
	o->cracked = FarSmooth (0.32f, 0.5f, q) * (1.f - o->sand);
	// stones: little grows between them
	rock = s[5] + FarSmooth (0.f, 0.15f, s[5]) * (0.5f * (field - 0.5f) + 0.4f * (patch_ - 0.5f));
	o->stony = q_max (FarSmooth (0.5f, 0.85f, rock), s[5] * FarSmooth (5500.f, 9500.f, z));
	give *= 1.f - 0.9f * FarSmooth (0.4f, 0.8f, rock);
	// a swamp's mud; under thick trees needles and leaves
	wet = s[4] + FarSmooth (0.f, 0.15f, s[4]) * (0.5f * (patch_ - 0.5f) + 0.3f * (field - 0.5f));
	give *= 1.f - 0.62f * FarSmooth (0.3f, 0.75f, wet);
	wood = s[2] + FarSmooth (0.f, 0.15f, s[2]) * (0.6f * (field - 0.5f) + 0.4f * (patch_ - 0.5f));
	o->litter = 0.9f * FarSmooth (0.45f, 0.85f, wood) * (1.f - o->sand) * (1.f - o->stony);
	give *= 1.f - 0.95f * o->litter;
	give *= FarSmooth (9800.f, 8200.f, z + 900.f * (field - 0.5f));
	// the user's hand over it: less grass, down to none, or more
	give += (1.f - give) * l[3];
	give *= 1.f - l[2];
	o->litter *= 1.f - l[3];
	bare *= 1.f - l[3];
	o->straw *= 1.f - 0.6f * l[3];
	bare = q_max (bare, l[2] * 0.85f * (1.f - q_max (o->sand, q_max (o->stony, o->litter))));
	// where it is thin it stands in tufts
	q = 0.12f + 0.68f * (0.75f * clump + 0.25f * tuft);
	o->grass = give > 0.98f ? 1.f : FarSmooth (q - 0.12f, q + 0.2f, give) * (0.35f + 0.65f * give);
	// a road's verge
	road = sqrtf (s[0] * s[0] + s[1] * s[1]) * 3200.f;
	if (road < 1600.f)
	{
		o->road = FarSmooth (76.f, 52.f, road + 34.f * (patch_ - 0.5f) + 14.f * (tuft - 0.5f));
		free_ = FarSmooth (58.f, 104.f, road + 34.f * (patch_ - 0.5f));
	}
	o->grass *= free_;
	o->earth = q_max (o->earth, q_max (bare, s[4] * FarSmooth (0.55f, 0.3f, 0.5f * patch_ + 0.5f * field)));
	o->lush = l[1];
	return true;
}

// what the ground there is, that high, to be dug: as fpa_far_fragment_shader draws it from afar
// (and in the fourth: 128, less where it is dry and cracks, more under needles and leaves)
void FPA_FarMats (float x, float y, float z, byte *m)
{
	float		patch_, earth, sand, stony, level = FarStill (x, y);
	farbank_t	b;
	farlook_t	o;
	float		s[8];

	m[0] = m[1] = m[2] = 0;
	m[3] = 128;
	if (!FarLook (x, y, z, &o) || !FarSeen (x, y, s))
		return;
	o.litter *= 1.f - o.road;
	m[3] = (byte) (128.f + 127.f * o.litter - 128.f * o.cracked * (1.f - o.litter));
	patch_ = LookNoise (x / 34.f + 7.f, y / 34.f + 7.f);
	earth = q_max (o.earth, FarSmooth (0.35f, 0.06f, o.grass) * (1.f - o.litter) * (1.f - o.sand) * (1.f - o.stony));		// (where nothing grows no turf shows)
	sand = o.sand;
	stony = o.stony;
	if (FarRiver (x, y, FPA_FAR_CELL, &b) && b.off < 2.f * FPA_FAR_CELL)
		level = q_max (level, b.level);
	stony = q_max (stony, FarSmooth (15.f, 3.f, z - level + 12.f * (patch_ - 0.5f)) * (1.f - s[4]));	// the shore's gravel, and the bed
	if (z < level - 30.f)
	{	// mud where it is deep and still
		float	mud = FarSmooth (30.f, 80.f, level - z);
		earth = q_max (earth, mud);
		stony *= 1.f - mud;
	}
	stony *= 1.f - earth;
	sand *= 1.f - q_max (earth, stony);
	// a road is the ground it goes over, trodden bare: earth, or both that and sand, which gl_shaders.h draws as sand trodden hard; among stones earth
	earth = q_max (earth, 0.98f * o.road);
	stony *= 1.f - 0.45f * o.road;
	m[FPA_EARTH] = (byte) (earth * 255.f);
	m[FPA_SAND] = (byte) (sand * 255.f);
	m[FPA_STONY] = (byte) (stony * 255.f);
}

float FPA_FarGrows (float x, float y, float *straw, float *lush)
{
	farlook_t	o;

	*straw = *lush = 0.f;
	if (!fpa_far || (x > far_box[0] && x < far_box[2] && y > far_box[1] && y < far_box[3]))
		return 1.f;
	if (!FarLook (x, y, FPA_FarZ (x, y), &o) || o.grass <= 0.f || FPA_FarWater (x, y) != FPA_NO_LAND || FPA_FarWater (x + 24.f, y) != FPA_NO_LAND || FPA_FarWater (x, y + 24.f) != FPA_NO_LAND)
		return 0.f;
	*straw = o.straw;
	*lush = o.lush;
	return o.grass;
}

qboolean FPA_FarKinds (float x, float y, float *s)
{
	return fpa_far && FarSeen (x, y, s);
}

// how far the map's maker wants no trees there, 0-1
static float FarNoTrees (float x, float y)
{
	float	u = CLAMP (0.f, (x - far_map.org[0]) / far_map.cell, far_map.w - 1.01f), v = CLAMP (0.f, (y - far_map.org[1]) / far_map.cell, far_map.h - 1.01f);
	int		ix = (int) u, iy = (int) v;
	const byte	*b = far_map.bare + iy * far_map.w + ix;

	u -= ix; v -= iy;
	return ((b[0] * (1.f - u) + b[1] * u) * (1.f - v) + (b[far_map.w] * (1.f - u) + b[far_map.w + 1] * u) * v) / 255.f;
}

qboolean FPA_FarWood (float x, float y, fpawood_t *w)
{
	float		m[3], z, slope[2], copse, s[8];
	int			i;

	if ((x > far_box[0] - 160.f && x < far_box[2] + 160.f && y > far_box[1] - 160.f && y < far_box[3] + 160.f) || !FarSeen (x, y, s))
		return false;
	if (fpa_land.follows && fabsf (x - far_start[0]) < 120.f && fabsf (y - far_start[1]) < 120.f)
		return false;		// room to begin
	for (i = 0; i < far_numlevels; i++)
		if (FarOff (&far_levels[i], x, y) < 60.f)
			return false;		// nor through a roof
	if (s[0] * s[0] + s[1] * s[1] < 0.045f * 0.045f || FPA_FarWater (x, y) != FPA_NO_LAND)
		return false;		// a road's verge, or water
	FarMap (x, y, m);
	z = FPA_FarZ (x, y);
	slope[0] = (FPA_FarZ (x + 60.f, y) - z) / 60.f;
	slope[1] = (FPA_FarZ (x, y + 60.f) - z) / 60.f;
	z += 1800.f * (FarNoise (x, y, 2200.f, 20) - 0.5f);
	copse = FarSmooth (0.66f, 0.76f, 0.7f * FarNoise (x, y, 2400.f, 21) + 0.3f * FarNoise (x, y, 700.f, 22));
	w->thick = 0.006f + 0.30f * copse * (1.f - s[3]);
	w->thick += 0.55f * FarSmooth (0.12f, 0.3f, s[5]) * FarSmooth (0.35f, 0.55f, FarNoise (x, y, 1900.f, 24)) * (1.f - s[3]);		// the mountains' feet, up to where trees stop
	w->thick = far_map.wild ? w->thick * (1.f - s[3] * 0.9f) * (1.f - s[4]) + 0.035f * s[4] : 0.f;
	w->thick += 0.92f * s[2] * (0.55f + 0.45f * FarSmooth (0.25f, 0.45f, FarNoise (x, y, 900.f, 23))) * (1.f - s[3] * 0.9f);		// a painted wood, in a swamp too
	if (far_map.bare)
		w->thick *= 1.f - FarNoTrees (x, y);
	w->thick *= 1.f - 0.97f * s[7];
	w->thick *= FarSmooth (9500.f, 6500.f, z) * FarSmooth (0.95f, 0.7f, sqrtf (slope[0] * slope[0] + slope[1] * slope[1]));
	w->spruce = CLAMP (0.04f, 0.12f + z / 9000.f + 0.5f * (FarNoise (x, y, 3000.f, 25) - 0.5f), 0.97f);
	w->wet = s[4];
	w->size = 1.f - 0.45f * FarSmooth (4500.f, 9000.f, z);
	return w->thick > 0.f;
}

/*
=============
FPA_DrawFar

After the fine land, which hides what it covers; the nearest ring first
=============
*/
void FPA_DrawFar (void)
{
	static float	sent[FAR_LEVELS * 2 * (2 * FAR_HALF / FPA_LAND_PATCH) * (2 * FAR_HALF / FPA_LAND_PATCH)][4];
	int				i, x, y, n = 0;
	float			in[4] = {0.f, 0.f, 0.f, 0.f}, under = q_max (r_framedata.fpaland[3] - FPA_LAND_FADES - 16.f, 0.f);

	if (!fpa_far || !far_heights || !glprogs.fpa_far)
		return;
	for (i = 0; i < FAR_LEVELS; i++)
	{
		farring_t	*r = &far_rings[i];
		float		cell = (float) (FPA_FAR_CELL << i), wide = cell * FPA_LAND_PATCH;
		for (y = -FAR_HALF; y < FAR_HALF; y += FPA_LAND_PATCH)
			for (x = -FAR_HALF; x < FAR_HALF; x += FPA_LAND_PATCH)
			{
				vec3_t	lo = {(r->at[0] + x) * cell, (r->at[1] + y) * cell, far_map.low}, hi = {lo[0] + wide, lo[1] + wide, far_map.high + 20.f};	// (and snow)
				if ((lo[0] >= in[0] && lo[1] >= in[1] && hi[0] <= in[2] && hi[1] <= in[3])
					|| (lo[0] >= far_box[0] + 64.f && lo[1] >= far_box[1] + 64.f && hi[0] <= far_box[2] - 64.f && hi[1] <= far_box[3] - 64.f)
					|| R_CullBox (lo, hi))
					continue;
				if (under > 0.f)
				{	// the fine land round the player hides it
					float	a = q_max (fabsf (lo[0] - r_refdef.vieworg[0]), fabsf (hi[0] - r_refdef.vieworg[0])), b = q_max (fabsf (lo[1] - r_refdef.vieworg[1]), fabsf (hi[1] - r_refdef.vieworg[1]));
					if (a * a + b * b < under * under && (r_framedata.fpagridsize[3] != 3 || FPA_GrassNear (lo, hi)))
						continue;
				}
				sent[n][0] = (float) (r->at[0] + x);
				sent[n][1] = (float) (r->at[1] + y);
				sent[n][2] = (float) i;
				sent[n][3] = 0.f;
				memcpy (sent[n + 1], in, sizeof (in));	// the ring inside it draws this
				n += 2;
			}
		in[0] = (r->at[0] - FAR_HALF) * cell; in[1] = (r->at[1] - FAR_HALF) * cell;
		in[2] = (r->at[0] + FAR_HALF) * cell; in[3] = (r->at[1] + FAR_HALF) * cell;
	}
	if (!n)
		return;
	GL_BeginGroup ("fpa far land");
	GL_UseProgram (glprogs.fpa_far);
	GL_SetState (GLS_CULL_BACK | GLS_ATTRIBS (0) | GLS_BLEND_OPAQUE);
	GL_Uniform4fFunc (0, far_box[0], far_box[1], far_box[2], far_box[3]);
	GL_BindNative (GL_TEXTURE0, GL_TEXTURE_2D_ARRAY, far_heights);
	GL_BindNative (GL_TEXTURE2, GL_TEXTURE_2D_ARRAY, far_shades);
	GL_BindNative (GL_TEXTURE1, GL_TEXTURE_2D_ARRAY, far_mapped);
	GL_BindNative (GL_TEXTURE3, GL_TEXTURE_2D_ARRAY, far_waters);
	GL_Uniform4fFunc (1, far_map.org[0], far_map.org[1], far_map.cell, 0.f);
	FPA_GrassLightUse (9);
	FPA_DrawPatches (sent, n, 2);
	GL_EndGroup ();
}
