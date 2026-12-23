// fpa_ground.c: First-Person Angband: the ground's water and what grows on it
// (DESIGN.md "Dry spells", "Living plants"; see fpa_ground.h)
//
// Each square of ground keeps its own water. Rain adds what truly lands there, sun and
// warmth take it, ground water feeds what lies low, and the grass browns, greens, grows,
// seeds and dies by it. Worked out a quarter-day at a time from the weather that was, so
// a map loaded anew comes to the same state. A quarter stands for about 3 real days.

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "fpa_ground.h"

#define G_MIN(a, b)	((a) < (b) ? (a) : (b))
#define G_MAX(a, b)	((a) > (b) ? (a) : (b))
#define G_CLAMP(a, x, b)	((x) < (a) ? (a) : (x) > (b) ? (b) : (x))

#define REALDAYS		(365.f / g->yearlong)	// a quarter's
#define SOAKING			5.f		// mm in a quarter: less only freshens
#define BROWNS_BELOW	0.13f	// of the water its ground holds
#define GREENS_ABOVE	0.28f
#define FADE_DAYS		13.f	// real days from green to brown, about one game day
#define DROUGHT			9.f		// quarters brown on end, about four game days without water: then some die
#define DROUGHT_DEAD	0.3f	// the share that does
#define ALL_DEAD		40.f	// quarters brown on end: none is left
#define NEAR_REACH		320.f	// units: how far off a wall can shade
#define RAIN_REACH		120.f	// or keep rain off
#define MAX_REACH		64		// squares

static unsigned int Hash (unsigned int a, unsigned int b)
{
	unsigned int h = a * 0x9E3779B1u ^ (b + 0x7F4A7C15u) * 0x85EBCA77u;
	h ^= h >> 16; h *= 0x7FEB352Du; h ^= h >> 15; h *= 0x846CA68Bu; h ^= h >> 16;
	return h;
}

static float Roll (unsigned int a, unsigned int b)
{
	return (Hash (a, b) >> 8) / 16777216.f;
}

// 0-1, in patches about one unit of x across (x and y 0 or more)
static float Patches (float x, float y, unsigned int salt)
{
	int		i = (int) x, j = (int) y;
	float	u = x - i, v = y - j, a, b;
	u = u * u * (3.f - 2.f * u);
	v = v * v * (3.f - 2.f * v);
#define AT(i, j) Roll ((unsigned int) (i) * 73856093u ^ (unsigned int) (j) * 19349663u, salt)
	a = AT (i, j) + (AT (i + 1, j) - AT (i, j)) * u;
	b = AT (i, j + 1) + (AT (i + 1, j + 1) - AT (i, j + 1)) * u;
#undef AT
	return a + (b - a) * v;
}

static float Smooth (float a, float b, float x)
{
	x = G_CLAMP (0.f, (x - a) / (b - a), 1.f);
	return x * x * (3.f - 2.f * x);
}

/*
=============
The place
=============
*/

// A straight way out from any square: the squares it passes and how high it is there
typedef struct
{
	int		n;							// squares until it is over everything
	int		x[MAX_REACH + 1], y[MAX_REACH + 1];
	float	z[MAX_REACH + 1], next[MAX_REACH + 1];
	float	weight;
} fpaway_t;

// The sun's ways through a day of declination dec, 12 at most; how many are above the ground
static int SunWays (const fpaplace_t *at, float dec, float highest, fpaway_t *ways)
{
	int		n, k, num = 0, reach = G_MIN ((int) (NEAR_REACH / at->cell), MAX_REACH);
	float	lat = 46.5f * 0.0174533f;

	for (n = 0; n < 12; n++)
	{
		float	hour = (n - 5.5f) / 12.f * 3.14159f * 1.25f;	// south at 0
		float	up = sinf (lat) * sinf (dec) + cosf (lat) * cosf (dec) * cosf (hour);
		float	east = -cosf (dec) * sinf (hour);
		float	south = cosf (dec) * cosf (hour) * sinf (lat) - sinf (dec) * cosf (lat);
		float	len = sqrtf (east * east + south * south);
		fpaway_t	*o = &ways[num];
		if (up < 0.05f)
			continue;
		num++;
		o->weight = powf (G_MAX (up, 0.f), 1.15f);
		for (k = 0; k <= reach; k++)
		{
			o->x[k] = (int) floorf (east / len * k + 0.5f);
			o->y[k] = -(int) floorf (south / len * k + 0.5f);
			o->z[k] = k * at->cell * up / len;
			o->next[k] = o->z[k] + at->cell * up / len;
			if (o->z[k] > highest)
				break;
		}
		o->n = k;
	}
	return num;
}

// How much of the sun square i sees on such a day: past walls, and under a roof only
// what comes in below its edge. Nothing stands nearer than clear squares
static float SunShare (const fpaplace_t *at, int i, const fpaway_t *ways, int num, int clear)
{
	int		n, k, x0 = i % at->w, y0 = i / at->w;
	float	seen = 0.f, all = 0.f;

	for (n = 0; n < num; n++, ways++)
	{
		all += ways->weight;
		for (k = clear; k < ways->n; k++)
		{
			int		x = x0 + ways->x[k], y = y0 + ways->y[k], j;
			if (x < 0 || y < 0 || x >= at->w || y >= at->h)
				k = ways->n;
			else if (at->over[j = y * at->w + x] >= FPA_G_ROOF && ways->z[k] <= at->top[j]
				&& (at->over[j] == FPA_G_SOLID || ways->next[k] >= at->under[j]))
				break;
		}
		if (k >= ways->n)
			seen += ways->weight;
	}
	return all > 0.f ? seen / all : 1.f;
}

// A drop's way back up the wind: it falls slant units sideways for each one down
static void RainWay (const fpaplace_t *at, float dx, float dy, float slant, fpaway_t *o)
{
	int		k;

	o->n = G_MIN ((int) (RAIN_REACH / at->cell), MAX_REACH) + 1;
	for (k = 0; k < o->n; k++)
	{
		o->x[k] = (int) floorf (dx * k + 0.5f);
		o->y[k] = (int) floorf (dy * k + 0.5f);
		o->z[k] = k * at->cell / G_MAX (slant, 0.01f);
	}
}

// The share of the rain that lands on square i when the wind is so: none well under a
// roof, some where the wind drives it in, less close behind a wall
static float RainShare (const fpaplace_t *at, int i, const fpaway_t *way, float slant, float highest, int clear)
{
	int		k, x0 = i % at->w, y0 = i / at->w;
	int		roofed = at->over[i] == FPA_G_ROOF;

	for (k = G_MAX (clear, 1); k < way->n; k++)
	{
		int		x = x0 + way->x[k], y = y0 + way->y[k], j;
		float	z = way->z[k];
		if (x < 0 || y < 0 || x >= at->w || y >= at->h || (!roofed && z > highest))
			return 1.f;
		j = y * at->w + x;
		if (at->over[j] == FPA_G_SOLID && z < at->top[j])
			return roofed ? 0.f : G_MIN ((k - 0.5f) * at->cell / (slant * at->top[j] + 0.01f), 1.f);
		if (roofed && at->over[j] == FPA_G_ROOF && z >= at->under[j])
			return 0.f;
		if (roofed && at->over[j] != FPA_G_ROOF)
			return G_CLAMP (0.f, 1.f - (k - 1) * at->cell / (at->under[i] * slant + 0.01f), 1.f);
	}
	return roofed ? 0.f : 1.f;
}

// How far each square is from a wall or a roof, corners counting as one
static void Clear (fpaground_t *g)
{
	int		w = g->at.w, h = g->at.h, x, y, i;
	fpasoil_t	*o = g->soil;

#define NEARER(dx, dy) if (x + (dx) >= 0 && x + (dx) < w && y + (dy) >= 0 && y + (dy) < h) o[i].clear = G_MIN (o[i].clear, o[i + (dy) * w + (dx)].clear + 1)
	for (i = 0; i < w * h; i++)
		o[i].clear = g->at.over[i] >= FPA_G_ROOF ? 0 : MAX_REACH + 1;
	for (y = i = 0; y < h; y++)
		for (x = 0; x < w; x++, i++)
		{
			NEARER (-1, 0); NEARER (-1, -1); NEARER (0, -1); NEARER (1, -1);
		}
	for (y = h - 1, i = w * h - 1; y >= 0; y--)
		for (x = w - 1; x >= 0; x--, i--)
		{
			NEARER (1, 0); NEARER (1, 1); NEARER (0, 1); NEARER (-1, 1);
		}
#undef NEARER
}

// Where each roof square's rain ends up: downhill over the roof to its edge
static void Shed (fpaground_t *g)
{
	const fpaplace_t *at = &g->at;
	int		n = at->w * at->h, i, k, x, y, dx, dy, pass, step;
	float	*a = (float *) malloc (n * sizeof (float)), *b = (float *) malloc (n * sizeof (float)), *t;

	// the squares make steps of a slope: smoothed, it runs the right way again
	for (i = 0; i < n; i++)
		a[i] = at->over[i] >= FPA_G_ROOF ? at->top[i] : 0.f;
	for (pass = 0; pass < 6; pass++, t = a, a = b, b = t)
		for (y = 0; y < at->h; y++)
			for (x = 0; x < at->w; x++)
			{
				float	sum = 0.f;
				int		m = 0;
				i = y * at->w + x;
				for (dy = -1; dy <= 1; dy++)
					for (dx = -1; dx <= 1; dx++)
						if (x + dx >= 0 && y + dy >= 0 && x + dx < at->w && y + dy < at->h && at->over[i + dy * at->w + dx] >= FPA_G_ROOF)
						{
							sum += a[i + dy * at->w + dx];
							m++;
						}
				b[i] = at->over[i] >= FPA_G_ROOF && m ? sum / m : 0.f;
			}
	for (i = 0; i < n; i++)
	{
		if (at->over[i] < FPA_G_ROOF || at->top[i] < 40.f)
			continue;
		for (k = i, step = 0; step < 200 && at->over[k] >= FPA_G_ROOF; step++)
		{
			int		to = -1;
			float	most = -1e9f;
			x = k % at->w;
			y = k / at->w;
			for (dy = -1; dy <= 1; dy++)
				for (dx = -1; dx <= 1; dx++)
					if ((dx || dy) && x + dx >= 0 && y + dy >= 0 && x + dx < at->w && y + dy < at->h)
					{
						int		j = k + dy * at->w + dx;
						float	fall = (a[k] - a[j]) / sqrtf ((float) (dx * dx + dy * dy));
						if (at->over[j] < FPA_G_ROOF)
							fall = at->top[k] / 100.f + 1.f;	// over the edge
						if (fall > most)
						{
							most = fall;
							to = j;
						}
					}
			if (to < 0 || most <= 0.f)
				break;
			k = to;
		}
		if (at->over[k] == FPA_G_OPEN)
			g->soil[k].shed += 1.f;
	}
	free (a);
	free (b);
}

// how well kind k does on a square, 0-1 (what each likes: DESIGN.md "Living plants")
static float Likes (int k, const fpasquare_t *s, float sun)
{
	switch (k)
	{
	case FPA_FESCUE:	return 0.95f - 0.80f * s->damp - 0.15f * s->rich;		// dry, thin ground
	case FPA_MEADOW:	return 0.62f - 0.60f * fabsf (s->damp - 0.6f);			// ordinary pasture
	case FPA_COCKSFOOT:	return 0.16f + 0.62f * s->rich - 0.50f * fabsf (s->damp - 0.65f) + 0.25f * (1.f - fabsf (sun - 0.5f) * 2.f);	// rich ground, half shade
	default:			return -0.25f + 1.05f * s->damp - 0.10f * (1.f - sun);	// damp
	}
}

static const float kind_height[FPA_GRASSES] = {0.48f, 0.72f, 1.3f, 1.0f};	// meters, at its best

void FPA_GroundFree (fpaground_t *g)
{
	free (g->sq);
	free (g->soil);
	free (g->was);
	memset (g, 0, sizeof (*g));
}

void FPA_GroundStart (fpaground_t *g, const fpaplace_t *at, unsigned int seed, int yearlong, int q)
{
	int		n = at->w * at->h, i, k, x, y, r = (int) (NEAR_REACH / at->cell), many[1024], sum = 0, num[3];
	fpaway_t	ways[3][12];
	float	highest = 0.f;

	FPA_GroundFree (g);
	g->at = *at;
	g->seed = seed;
	g->yearlong = yearlong;
	g->q = q - 1;
	g->table = 0.7f;
	g->dryroll = g->greenroll = 1.f;
	g->sq = (fpasquare_t *) calloc (n, sizeof (*g->sq));
	g->soil = (fpasoil_t *) calloc (n, sizeof (*g->soil));
	g->was = (float *) malloc ((at->w + 2) * (at->h + 2) * sizeof (float));
	for (i = 0; i < (at->w + 2) * (at->h + 2); i++)
		g->was[i] = -1.f;

	// what stands near: a coarse look, a block of squares at a time
	for (y = 0; y < at->h; y++)
		for (x = 0; x < at->w; x++)
			if (at->over[y * at->w + x] >= FPA_G_ROOF && at->top[y * at->w + x] > 12.f)
			{
				// its shadow at a low sun, no farther than the reach
				int		m = G_MIN ((int) (at->top[y * at->w + x] * 4.f / at->cell) + 1, r), j, y1 = G_MIN (y + m, at->h - 1), x0 = G_MAX (x - m, 0);
				for (j = G_MAX (y - m, 0); j <= y1; j++)
				{
					for (k = x0; k <= G_MIN (x + m, at->w - 1); k++)
						g->soil[j * at->w + k].near_ = G_MAX (g->soil[j * at->w + k].near_, at->top[y * at->w + x]);
				}
			}
	Shed (g);
	Clear (g);
	for (i = 0; i < n; i++)
		if (at->over[i] >= FPA_G_ROOF)
			highest = G_MAX (highest, at->top[i]);
	for (k = 0; k < 3; k++)
		num[k] = SunWays (at, (k - 1) * 0.40911f, highest, ways[k]);
	memset (many, 0, sizeof (many));
	for (i = 0; i < n; i++)
	{
		fpasoil_t	*o = &g->soil[i];
		fpasquare_t	*s = &g->sq[i];
		float		u = (i % at->w) * at->cell, v = (i / at->w) * at->cell, best = -9.f;

		if (!at->grass[i])
			continue;
		o->holds = 26.f + 66.f * Smooth (0.15f, 0.85f, Patches (u / 260.f, v / 260.f, seed + 1) * 0.65f + Patches (u / 70.f, v / 70.f, seed + 2) * 0.35f);
		// how deep the ground water lies here: a farm stands where it is near, and low places reach it
		o->deep = 0.35f + 1.1f * Patches (u / 420.f, v / 420.f, seed + 3) + 0.25f * (Patches (u / 90.f, v / 90.f, seed + 4) - 0.5f);
		o->luck = Patches (u / 45.f, v / 45.f, seed + 5) * 0.6f + Patches (u / 17.f, v / 17.f, seed + 6) * 0.4f;
		many[(int) (o->luck * 1023.f)]++;
		o->pretty = Patches (u / 75.f, v / 75.f, seed + 30);
		o->luck2 = Roll (i, seed + 7);
		o->crop = 0.45f + 0.55f * Smooth (0.3f, 0.68f, Patches (u / 190.f, v / 190.f, seed + 8) * 0.6f + Patches (u / 60.f, v / 60.f, seed + 9) * 0.4f);
		o->sun[0] = o->sun[1] = o->sun[2] = 1.f;
		if (o->near_ > 0.f)
			for (k = 0; k < 3; k++)
				o->sun[k] = SunShare (at, i, ways[k], num[k], o->clear);
		s->water = o->holds;
		s->damp = G_MIN (1.f, o->holds * G_MAX (0.68f, 0.68f + G_CLAMP (0.f, (0.7f - o->deep) * 5.f, 1.f) * 0.3f) / 72.f);
		s->rich = 0.25f + 0.6f * Patches (u / 330.f, v / 330.f, seed + 10);
		s->thick = 0.9f;
		s->tall = 0.15f;
		for (k = 0; k < FPA_GRASSES; k++)
		{
			float like = Likes (k, s, o->sun[2]) + 0.25f * Patches (u / 120.f, v / 120.f, seed + 20 + k);
			if (like > best)
			{
				best = like;
				s->kind = k;
			}
		}
	}
	// luck as evenly spread as a die's: its rank among all
	for (i = 0; i < 1024; i++)
		many[i] = sum += many[i];
	for (i = 0; i < n; i++)
		if (at->grass[i])
			g->soil[i].luck = (float) many[(int) (g->soil[i].luck * 1023.f)] / sum;
}

/*
=============
A quarter-day
=============
*/

// the flowers let go their seed, and the wind has it
static void Sow (fpaground_t *g, const fpaquarter_t *w, float dx, float dy)
{
	int		i, k, n = g->at.w * g->at.h;

	for (i = 0; i < n; i++)
	{
		fpasquare_t	*s = &g->sq[i], *t = NULL;
		unsigned int h = Hash (i, g->seed ^ w->q * 131u);
		float		far_, a, c, d, chance;
		int			x, y;
		if (!g->at.grass[i] || s->bloom <= 0.f || Roll (h, 1) > s->bloom * 0.5f)
			continue;
		// farther the taller it stands and the harder it blows; a wide spread, and never quite the same way
		far_ = (0.3f + s->tall) * (0.4f + w->wind / 9.f) * (0.3f + 1.4f * Roll (h, 2)) * 28.f / g->at.cell;
		a = (Roll (h, 3) - 0.5f) * 1.4f;
		c = cosf (a);
		d = sinf (a);
		for (k = 1; k <= (int) (far_ + 0.5f); k++)
		{
			x = i % g->at.w - (int) floorf ((dx * c - dy * d) * k + 0.5f);
			y = i / g->at.w - (int) floorf ((dx * d + dy * c) * k + 0.5f);
			if (x < 0 || y < 0 || x >= g->at.w || y >= g->at.h || g->at.over[y * g->at.w + x] == FPA_G_SOLID)
				break;	// a wall stops it
			t = &g->sq[y * g->at.w + x];
		}
		if (!t || !g->at.grass[t - g->sq] || t->thick > 0.15f)
			continue;	// thick grass leaves it no room
		// it takes on bare ground that is damp, sunny and rich
		k = (int) (t - g->sq);
		chance = Smooth (0.2f, 0.7f, t->water / g->soil[k].holds) * Smooth (0.1f, 0.5f, g->soil[k].sun[2]) * (0.3f + 0.7f * t->rich);
		if (Roll (h, 4) < chance * 0.35f)
		{
			t->thick = G_MAX (t->thick, 0.08f) + 0.06f;
			t->kind = s->kind;
			t->brown = 0.f;
			t->tall = 0.04f;
			t->thirst = 0.f;
		}
	}
}

// a thickly grown square beside square i, by the dice, or -1
static int Beside (const fpaground_t *g, int i, unsigned int dice)
{
	const float	*was = g->was + (i / g->at.w + 1) * (g->at.w + 2) + i % g->at.w + 1;
	int			k, from = -1, far_[4] = {1, -1, g->at.w + 2, -g->at.w - 2}, to[4] = {1, -1, g->at.w, -g->at.w};

	for (k = 0; k < 4; k++)
		if (was[far_[k]] >= 0.f && g->sq[i + to[k]].thick > 0.45f && (from < 0 || dice >> k & 1))
			from = i + to[k];
	return from;
}

void FPA_GroundStep (fpaground_t *g, const fpaquarter_t *w)
{
	int			i, x, y, wide = g->at.w, day = ((w->q % g->yearlong) + g->yearlong) % g->yearlong;
	float		year = (float) day / g->yearlong;		// 0 on the first of March
	float		dx = sinf (w->from * 0.0174533f), dy = cosf (w->from * 0.0174533f);	// toward where the wind comes from
	float		slant = 0.12f + w->wind / 100.f * 1.1f;
	float		lean = 0.5f + 0.5f * sinf ((year - 19.f / 365.f) * 6.28319f);	// midwinter 0, midsummer 1
	float		warm = G_CLAMP (0.f, (w->temp - 1.5f) / 9.f, 1.f) * (1.f - G_CLAMP (0.f, (w->temp - 24.f) / 10.f, 0.7f));
	int			spring = year < 0.25f, snowy = w->snow >= 1.f, soaking = w->rain >= SOAKING;
	int			falls = w->rain > 0.f || snowy;
	float		turning = REALDAYS / FADE_DAYS;
	fpaway_t	way;
	// flowers: some from the first warm days to high summer; many in the two seeding times, the second smaller
	float		seeding = Smooth (0.25f, 0.27f, year) * (1.f - Smooth (0.335f, 0.36f, year))
					+ 0.45f * Smooth (0.51f, 0.53f, year) * (1.f - Smooth (0.575f, 0.6f, year));
	float		wild = 0.16f * Smooth (0.12f, 0.2f, year) * (1.f - Smooth (0.45f, 0.52f, year));

	g->q = w->q;
	// the dice of a dry spell, and of a greening: usually near the middle
	if (soaking != g->wet)
	{
		float r = Roll (w->q, g->seed ^ 77u) + Roll (w->q, g->seed ^ 78u) - 1.f;
		if (soaking)
			g->greenroll = powf (2.f, r);				// half as long to twice
		else
			g->dryroll = powf (1.75f, r);
		g->wet = soaking;
	}
	// under snow the grass browns in two game days, then most of it falls over through a season;
	// with the first warm days it comes up green
	if (snowy)
	{
		g->fallen = G_MIN (1.f, g->fallen + (g->dead >= 1.f ? 4.f / g->yearlong : 0.f));
		g->dead = G_MIN (1.f, g->dead + 0.125f);
	}
	else
	{
		g->dead = G_MAX (0.f, g->dead - 0.2f * warm);
		g->fallen = G_MIN (g->fallen, g->dead);
	}
	// the ground water rises with rain and the melt and sinks when it is warm and dry
	g->table += w->rain * 0.0022f + (snowy && w->temp > 0.f ? 0.06f : 0.f) - G_MAX (w->temp, 0.f) * 0.0011f;
	g->table = G_CLAMP (0.15f, g->table, 1.f);

	if (falls)
		RainWay (&g->at, dx, dy, slant, &way);
	// the water creeps a hand or two sideways
	for (y = i = 0; y < g->at.h; y++)
		for (x = 0; x < wide; x++, i++)
			if (g->at.grass[i])
				g->was[(y + 1) * (wide + 2) + x + 1] = g->sq[i].water;
	for (y = i = 0; y < g->at.h; y++)
	for (x = 0; x < wide; x++, i++)
	{
		fpasoil_t	*o = &g->soil[i];
		fpasquare_t	*s = &g->sq[i];
		const float	*was = g->was + (y + 1) * (wide + 2) + x + 1;
		float		share = 1.f, sun, f, light, wet, rich, grow, like, room, best, roll;
		int			from = -1, m = 0, creeps;
		float		sum = 0.f;
		unsigned int	dice;

		if (!g->at.grass[i])
			continue;
#define CREEP(to) if (was[to] >= 0.f) { sum += was[to]; m++; }
		CREEP (1) CREEP (-1) CREEP (wide + 2) CREEP (-wide - 2)
#undef CREEP
		if (m)
			s->water += (sum / m - was[0]) * 0.12f;

		sun = lean < 0.5f ? o->sun[0] + (o->sun[1] - o->sun[0]) * lean * 2.f : o->sun[1] + (o->sun[2] - o->sun[1]) * (lean * 2.f - 1.f);
		if (falls && o->clear < way.n && o->near_ > 0.f)
			share = RainShare (&g->at, i, &way, slant, o->near_, o->clear);
		// rain, a roof's drip, the melt; what it can't hold runs off
		if (snowy)
		{
			if (w->temp > 0.f)
				s->water += o->holds * 0.5f * share;
		}
		else
		{
			s->water += w->rain * (share + 0.8f * o->shed);
			s->water -= w->dry * (0.45f + 0.55f * sun) * g->dryroll * (0.85f + 0.3f * o->luck) * G_MIN (1.f, s->water / (o->holds * 0.5f));
		}
		// ground water, where it is near enough
		if (g->at.over[i] != FPA_G_ROOF)
			s->water = G_MAX (s->water, o->holds * 0.6f * G_CLAMP (0.f, (g->table - o->deep) * 5.f, 1.f));
		s->water = G_CLAMP (0.f, s->water, o->holds);
		f = s->water / o->holds;
		s->damp += (G_MIN (s->water / 72.f, 1.f) - s->damp) * 0.04f;

		// brown and green again, each patch by its own luck
		if (!snowy)
		{
			if (f < BROWNS_BELOW + 0.1f * (o->luck - 0.5f))
				s->brown += turning * (0.7f + 0.6f * o->luck);
			else if (f > GREENS_ABOVE + 0.1f * (o->luck - 0.5f) && w->temp > 2.f)
				s->brown -= turning / g->greenroll * (0.7f + 0.6f * o->luck2);
			s->brown = G_CLAMP (0.f, s->brown, 1.f);
		}
		if (s->brown > 0.7f)
			s->thirst += w->temp > 2.f && !snowy;
		else
			s->thirst = G_MAX (0.f, s->thirst - 2.f);
		if (s->thick > 0.f && ((o->luck < DROUGHT_DEAD && s->thirst > DROUGHT + 8.f * o->luck2)
			|| s->thirst > ALL_DEAD + 24.f * o->luck2))
		{	// dead: it thins away to bare ground, and feeds it
			s->thick = G_MAX (0.f, s->thick - 0.3f);
			s->rich = G_MIN (1.f, s->rich + 0.03f);
			s->bloom = 0.f;
			continue;
		}

		// under snow it is slowly pressed down and rots; spring starts short
		if (snowy)
		{
			s->tall = G_MAX (G_MIN (s->tall, 0.06f), s->tall * 0.96f);
			s->bloom = 0.f;
			continue;
		}

		// growth: the scarcest of warmth, water, sun and richness sets the pace
		light = G_MIN (1.f, w->sun * sun * 1.7f);
		wet = Smooth (0.1f, 0.5f, f);
		rich = 0.45f + 0.55f * s->rich;
		grow = G_MIN (G_MIN (warm, wet), G_MIN (light, rich)) * (1.f - s->brown);
		like = G_CLAMP (0.f, Likes (s->kind, s, sun), 1.f);
		room = G_CLAMP (0.f, 0.45f + 0.9f * like, 1.f) * Smooth (0.02f, 0.3f, sun);	// deep shade thins it
		if (s->thick > 0.02f)
			s->thick += (room - s->thick) * (s->thick < room ? 0.16f * grow : 0.03f);
		// it creeps into bare ground beside it, most of all in spring
		dice = Hash (i, g->seed ^ (w->q * 7u + 3u));
		roll = (dice >> 8) / 16777216.f;
		creeps = s->thick < 0.3f && f > 0.25f;
		if (creeps || roll < 0.06f * grow)
			from = Beside (g, i, dice);
		if (from >= 0 && creeps)
		{
			if (s->thick < 0.02f)
			{
				s->kind = g->sq[from].kind;
				s->tall = 0.03f;
				s->brown = 0.f;
				s->thirst = 0.f;
			}
			s->thick += (spring ? 0.10f : 0.012f) * grow * room;
		}
		// or a kind that likes it better here takes over, slowly
		else if (from >= 0 && g->sq[from].kind != s->kind && roll < 0.06f * grow
			&& Likes (g->sq[from].kind, s, sun) > Likes (s->kind, s, sun) + 0.08f)
			s->kind = g->sq[from].kind;
		// and seed long in the ground comes up where it is much better placed
		else if (roll > 0.994f && Likes (dice >> 4 & 3, s, sun) > like + 0.12f)
			s->kind = dice >> 4 & 3;
		// up to what its kind, and the place, allow; fastest in spring, when it is shortest
		best = kind_height[s->kind] * (0.25f + 0.75f * G_MIN (1.f, 1.6f * s->damp) * (0.45f + 0.55f * s->rich) * (0.35f + 0.65f * sun)) * (0.6f + 0.4f * like) * o->crop;
		if (s->tall < best)
			s->tall += (best - s->tall) * (spring ? 0.3f : 0.2f) * grow;
		else
			s->tall += (best - s->tall) * 0.03f;
		// flowers where it is well
		s->bloom = s->thick > 0.4f && s->brown < 0.4f ? (seeding + wild) * Smooth (0.35f, 0.7f, o->pretty + 0.25f * seeding) * (0.4f + 0.6f * like) : 0.f;
	}
	if (seeding > 0.f)
		Sow (g, w, dx, dy);
}

// A thaw wets the snow, and the next frost makes a crust of it that bears a man; new snow
// buries it, the next thaw rots it
float FPA_SnowCrust (const fpaquarter_t *w, int n)
{
	float	crust = 0.f;
	int		i, wet = 0;

	for (i = 1; i < n; i++)
		if (w[i].snow < 5.f)
			crust = 0.f, wet = 0;
		else if (w[i].temp > 0.f || w[i].snow < w[i - 1].snow * 0.96f - 1.f)
			crust = 0.f, wet = 1;
		else if (wet && w[i].temp < -1.f)
			crust = 1.f, wet = 0;
		else if (w[i].snow > w[i - 1].snow)
			crust = G_MAX (0.f, crust - (w[i].snow - w[i - 1].snow) / 10.f);
	return crust;
}

void FPA_GroundLook (const fpaground_t *g, unsigned char *out)
{
	int		i, n = g->at.w * g->at.h;

	for (i = 0; i < n; i++, out += 4)
	{
		const fpasquare_t *s = &g->sq[i];
		if (!g->at.grass[i])
		{
			memset (out, 0, 4);
			continue;
		}
		out[0] = (unsigned char) (1.f + 254.f * s->thick);
		out[1] = (unsigned char) (255.f * G_MIN (s->tall, 1.f));
		out[2] = (unsigned char) (s->kind * 64 + (int) (63.f * G_MIN (s->bloom, 1.f)));
		out[3] = (unsigned char) (255.f * s->brown);
	}
}
