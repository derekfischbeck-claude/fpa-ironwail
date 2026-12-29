/*
fpa_fell.c: First-Person Angband: trees under the axe (DESIGN.md "Felling with an axe").
Included at the end of fpa_link.c, whose props the trees are.

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

The user, 2026-12-27: "we need them to be 100% physics based, so anything can happen". So nothing
here says when or where a tree falls. A stroke takes a wedge of wood out of a block; what still
holds is counted from the block, thread by thread; the tree above is a weight that stands on those
threads, which stretch, crush and part; and once none hold it is a body among the land, the house,
the other trees and whoever stands there.

A tree is read from its own model: its stems, and what hangs on each and how high. A piece is a
length of one stem with what hangs on it: the whole tree, a stump, the fallen trunk, a log. All in
model units, 28 to the meter; weights in kilograms, forces in kilograms times units a second squared.
*/

#define FELL_ANG		32
#define FELL_STEMS		6
#define FELL_ZONES		10
#define FELL_PLACES		160			// places kept for them after the map's own props
#define FELL_PIECES		640			// and with those that need none, as they grow on another (fell_t mother)
#define FELL_GRAVITY	275.f		// 9.81 m/s2
#define FELL_MPA		(1e6f / 28.f)	// a megapascal on a square unit: 1e6 N/m2, a square unit (1/28 m)2, a newton 28 kg units/s2
#define FELL_REACH		74.f		// from the eye to what the axe can reach
#define FELL_GOES		120.f		// and to what he goes to, to strike it (FellStep)

typedef struct { float p[3][3], n[3][3], uv[3][2]; int part; } felltri_t;
typedef struct { int stem, on; float at, area, tip[3]; qboolean trunk, wood; } fellpart_t;	// what hangs together in the model: the stem it hangs on, by what, how high, where its far end is; a bough or twig, not leaves
typedef struct
{
	float	z0, dz, top;
	int		rows;
	float	(*mid)[2], (*r)[FELL_ANG], (*uv)[FELL_ANG][2];
	float	(*face)[FELL_ANG][3];	// which way the model has its bark face there: not quite straight out, and the cut's bark is lit as the rest
} fellstem_t;
typedef struct { const char *name; int skin; float weight, strong, hard, bark; } fellkind_t;
typedef struct
{
	char		name[32];
	int			size;				// the wide land's trees are of many (fpaprop_t)
	int			numtris, numparts, numstems;
	felltri_t	*tri;
	fellpart_t	*part;
	fellstem_t	stem[FELL_STEMS];
	const fellkind_t	*kind;
	float		high;
	byte		*file;						// its model, while it is read
	qboolean	ready;
} felltree_t;

// green wood: kg a cubic meter; what it bears in bending, MPa; how hard an axe finds it; how thick its bark is, of the trunk's radius. Estimates by kind, near the usual
// handbook values, not looked up one by one
static const fellkind_t fell_kinds[] = {
	{"limberpine", 0, 600.f, 36.f, 0.95f, 0.05f}, {"pine", 0, 580.f, 34.f, 0.9f, 0.07f}, {"spruce", 0, 560.f, 38.f, 0.9f, 0.04f}, {"tamarack", 0, 750.f, 50.f, 1.1f, 0.06f}, {"rockyjuniper", 0, 650.f, 46.f, 1.05f, 0.04f},
	{"birch", 1, 900.f, 46.f, 1.05f, 0.03f}, {"alder", 1, 740.f, 45.f, 0.95f, 0.035f}, {"willow", 1, 800.f, 33.f, 0.8f, 0.07f}, {"rowan", 1, 900.f, 50.f, 1.1f, 0.025f}, {"redmaple", 1, 800.f, 53.f, 1.1f, 0.05f},
	{"oak", 2, 1000.f, 57.f, 1.3f, 0.09f}, {"apple", 2, 880.f, 52.f, 1.25f, 0.05f}, {"", 1, 800.f, 45.f, 1.f, 0.05f}};

typedef struct
{
	float	h;					// between its points, which lie at whole numbers of it
	int		o[3], n[3];			// the first, how many
	float	*outer, *carve, *scar;	// how far outside the bark, how far from the nearest cut's edge (less than 0 in it), and from one that has closed
	byte	*torn;
	float	grow;				// how far the bark has closed over the cuts
} fellzone_t;

struct fellmesh_s				// never changed once made: the thread that makes the light's grid reads it
{
	qmodel_t	mod;
	int			num, numbark, numwhole;	// triangles, those that wear the tree's skin first, and of them those that aren't of a block
	const fellstem_t	*stem;
	float		(*tri)[3][5];
	double		done;			// no longer used, since
	struct fellmesh_s	*next;
};

typedef struct { float x, y, up, down, area, stretch, set, slip[2], bears; qboolean holds; float foot; } fellthread_t;
typedef struct { int n[2]; float o[2], h, *z; } fellfloor_t;	// how high a stump's top is

enum { FELL_NONE, FELL_STANDS, FELL_HANGS, FELL_FREE, FELL_LIES };
typedef struct
{
	int			state, prop, stem;
	const felltree_t	*tree;
	qboolean	rooted, cutlow, cuttop, squashed;
	float		torn;						// wood that tore and hasn't flown off yet (FellTears)
	float		from;						// how high its middle was when it last lay or stood still
	float		lo, hi;
	int			numzones;
	fellzone_t	zone[FELL_ZONES];
	float		org[3], turn[3][3];		// the model's place in the world: its axes in the columns
	// the body
	float		weight, mid[3], inv[3][3];	// its middle in the model's space; the inverse of its inertia there
	float		vel[3], spin[3];			// spin: angular momentum about its middle
	float		push[3], pushat[3], pushes;	// who chopped leans on it, for so long
	int			numthreads;
	fellthread_t	*thread;
	fellfloor_t	floor;
	int			stump;						// the piece it stood on, -1
	int			numpoints;
	struct { float p[3], r, bears, ring[3]; float last[3]; qboolean crown, was, spent; double hit; } point[110];	// what of it strikes things
	int			numnear, near_[24];			// props that may be in its way
	double		looked, calm, checked;
	float		ground, held;
	int			strokes, nudged;
	float		askew;						// the steepest cut across it, as units up a unit along
	float		shakes, shakeat[3];			// struck where it lies it shudders: how hard, degrees; from where
	double		shook;
	float		gust;						// one that had it go, and till when it blows
	double		blows;
	float		slope[2], hill[2];			// how the ground lies under it; how far its crown leans downhill, a unit of height
	double		born;
	byte		*gone;						// parts of its tree: 1 a piece of its own that still grows on it, 2 cut off
	int			mother;						// a bough grows on this piece (and one, 0 none), there:
	float		m_org[3], m_turn[3][3], m_at;
} fell_t;

static fell_t			fell[FELL_PIECES];
static struct fellmesh_s	*fell_old;
static float			fell_day;			// days gone by since the map was loaded (testing: fpa_fellage)
static cvar_t	fpa_axeskill = {"fpa_axeskill", "0", CVAR_NONE};	// 0-1, until the character's own skills are read
static cvar_t	fpa_axestrength = {"fpa_axestrength", "1", CVAR_NONE};

static void FellToWorld (const float org[3], float turn[3][3], const float *v, float *out)
{
	int		i;
	float	o[3];
	for (i = 0; i < 3; i++)
		o[i] = org[i] + turn[i][0] * v[0] + turn[i][1] * v[1] + turn[i][2] * v[2];
	VectorCopy (o, out);
}

static void FellTurn (float turn[3][3], const float *v, float *out)
{
	FellToWorld (vec3_origin, turn, v, out);
}

static void FellTurnBack (float turn[3][3], const float *v, float *out)
{
	int		i;
	float	o[3];
	for (i = 0; i < 3; i++)
		o[i] = turn[0][i] * v[0] + turn[1][i] * v[1] + turn[2][i] * v[2];
	VectorCopy (o, out);
}

static void FellToModel (const float org[3], float turn[3][3], const float *v, float *out)
{
	float	d[3];
	VectorSubtract (v, org, d);
	FellTurnBack (turn, d, out);
}

/*
=============
A tree read from its model
=============
*/
static int FellRoot (int *up, int i)
{
	while (up[i] != i)
		i = up[i] = up[up[i]];
	return i;
}

// how the stem is where a level cut would go through it: its middle, and round it the bark's distance and place on the skin
static void FellRow (const felltree_t *t, const byte *in, float z, float *mid, float *r, float (*uv)[2], float (*face)[3], const float *wasmid, const float *was, float (*wasuv)[2], float (*wasface)[3])
{
	static float	seg[2048][2][7];
	int				i, j, k, num = 0;
	float			all = 0.f;

	mid[0] = mid[1] = 0.f;
	for (i = 0; i < t->numtris && num < 2048; i++)
	{
		const felltri_t	*q = &t->tri[i];
		if (!in[q->part])
			continue;
		for (j = k = 0; j < 3 && k < 2; j++)
		{
			const float	*a = q->p[j], *b = q->p[(j + 1) % 3], *s = q->uv[j], *u = q->uv[(j + 1) % 3], *na = q->n[j], *nb = q->n[(j + 1) % 3];
			float		f;
			if ((a[2] > z) == (b[2] > z))
				continue;
			f = (z - a[2]) / (b[2] - a[2]);
			seg[num][k][0] = a[0] + (b[0] - a[0]) * f;
			seg[num][k][1] = a[1] + (b[1] - a[1]) * f;
			seg[num][k][2] = s[0] + (u[0] - s[0]) * f;
			seg[num][k][3] = s[1] + (u[1] - s[1]) * f;
			seg[num][k][4] = na[0] + (nb[0] - na[0]) * f;
			seg[num][k][5] = na[1] + (nb[1] - na[1]) * f;
			seg[num][k][6] = na[2] + (nb[2] - na[2]) * f;
			k++;
		}
		if (k == 2)
		{
			float	l = hypotf (seg[num][1][0] - seg[num][0][0], seg[num][1][1] - seg[num][0][1]);
			mid[0] += l * 0.5f * (seg[num][0][0] + seg[num][1][0]);
			mid[1] += l * 0.5f * (seg[num][0][1] + seg[num][1][1]);
			all += l;
			num++;
		}
	}
	if (all < 1e-4f)
	{
		mid[0] = wasmid ? wasmid[0] : 0.f;
		mid[1] = wasmid ? wasmid[1] : 0.f;
	}
	else
	{
		mid[0] /= all;
		mid[1] /= all;
	}
	for (j = 0; j < FELL_ANG; j++)
	{
		float	c = cosf (j * 2.f * (float) M_PI / FELL_ANG), s = sinf (j * 2.f * (float) M_PI / FELL_ANG);
		r[j] = 0.f;
		for (i = 0; i < num; i++)
		{
			float	ax = seg[i][0][0] - mid[0], ay = seg[i][0][1] - mid[1], bx = seg[i][1][0] - mid[0], by = seg[i][1][1] - mid[1];
			float	a = ay * c - ax * s, b = by * c - bx * s, f, d;		// how far either end lies to the left of the ray
			if ((a > 0.f) == (b > 0.f))
				continue;
			f = a / (a - b);
			d = (ax + (bx - ax) * f) * c + (ay + (by - ay) * f) * s;
			if (d <= r[j])
				continue;
			r[j] = d;
			uv[j][0] = seg[i][0][2] + (seg[i][1][2] - seg[i][0][2]) * f;
			uv[j][1] = seg[i][0][3] + (seg[i][1][3] - seg[i][0][3]) * f;
			for (k = 0; k < 3; k++)
				face[j][k] = seg[i][0][4 + k] + (seg[i][1][4 + k] - seg[i][0][4 + k]) * f;
		}
		if (r[j] <= 0.f && was)
		{
			r[j] = was[j];
			uv[j][0] = wasuv[j][0];
			uv[j][1] = wasuv[j][1];
			VectorCopy (wasface[j], face[j]);
		}
	}
}

#define FELL_WOOD		8			// triangles: a bough or twig has 9 to 50, leaves 3 to 6

static void FellTip (felltree_t *t, int i)		// a part's far end, which strikes things first
{
	float	far_ = -1.f, at[3];
	int		k, l;

	for (k = 0; k < t->numtris; k++)
		for (l = 0; l < 3 && t->tri[k].part == i; l++)
		{
			float	d;
			VectorCopy (t->tri[k].p[l], at);
			d = at[0] * at[0] + at[1] * at[1] + 0.2f * (at[2] - t->part[i].at) * (at[2] - t->part[i].at);
			if (d > far_)
			{
				far_ = d;
				VectorCopy (at, t->part[i].tip);
			}
		}
}

static void FellStems (felltree_t *t)		// each stem as rows, from the triangles of its parts
{
	byte	*in = (byte *) calloc (t->numparts, 1);
	int		i, j, l;

	for (l = 0; l < t->numstems; l++)
	{
		fellstem_t	*s = &t->stem[l];
		s->z0 = 1e6f;
		s->top = -1e6f;
		for (i = 0; i < t->numparts; i++)
			in[i] = t->part[i].trunk && t->part[i].stem == l;
		for (i = 0; i < t->numtris; i++)
			for (j = 0; j < 3 && in[t->tri[i].part]; j++)
			{
				s->z0 = q_min (s->z0, t->tri[i].p[j][2]);
				s->top = q_max (s->top, t->tri[i].p[j][2]);
			}
		s->rows = CLAMP (8, (int) ((s->top - s->z0) / 1.5f), 260);
		s->dz = (s->top - s->z0) / (s->rows - 1);
		s->mid = (float (*)[2]) calloc (s->rows, sizeof (*s->mid));
		s->r = (float (*)[FELL_ANG]) calloc (s->rows, sizeof (*s->r));
		s->uv = (float (*)[FELL_ANG][2]) calloc (s->rows, sizeof (*s->uv));
		s->face = (float (*)[FELL_ANG][3]) calloc (s->rows, sizeof (*s->face));
		for (i = 0; i < s->rows; i++)
			FellRow (t, in, q_min (s->z0 + i * s->dz + 0.01f, s->top - 0.02f), s->mid[i], s->r[i], s->uv[i], s->face[i], i ? s->mid[i - 1] : NULL, i ? s->r[i - 1] : NULL, i ? s->uv[i - 1] : NULL, i ? s->face[i - 1] : NULL);
	}
	free (in);
}

static int FellRead (void *data)		// (one at a time: FellRow)
{
	felltree_t	*t = (felltree_t *) data;
	const char	*name = t->name;
	mdl_t		*m;
	stvert_t	*st;
	dtriangle_t	*tri;
	trivertx_t	*v;
	byte		*buf = t->file, *in;
	int			i, j, k, l, *up, *of, *count, num, stems[FELL_STEMS], *hangs, *by, bucket[4096];
	float		(*lo)[3], (*hi)[3], *twig, *near_, big_ = t->size ? t->size / (float) ENTSCALE_DEFAULT : 1.f;

	for (t->kind = fell_kinds; strncmp (name, t->kind->name, strlen (t->kind->name)); t->kind++)
		;
	if (!strncmp (name, "stone_", 6) || !strncmp (name, "weed_", 5) || !strncmp (name, "fence", 5) || !strncmp (name, "boat_", 5) || !strncmp (name, "shed", 4) || !strncmp (name, "house", 5))
		return 0;
	m = (mdl_t *) buf;
	st = (stvert_t *) (buf + sizeof (*m) + m->numskins * (m->skinwidth * m->skinheight + 4));
	tri = (dtriangle_t *) (st + m->numverts);
	v = (trivertx_t *) ((byte *) (tri + m->numtris) + 4 + sizeof (daliasframe_t));
	// what hangs together: corners in one place are one
	up = (int *) malloc (m->numverts * sizeof (int));
	of = (int *) malloc (m->numverts * sizeof (int));		// (here the next in its bucket)
	memset (bucket, -1, sizeof (bucket));
	for (i = 0; i < m->numverts; i++)
	{
		int		*b = &bucket[(v[i].v[0] * 73 ^ v[i].v[1] * 151 ^ v[i].v[2] * 283) & (countof (bucket) - 1)];
		for (j = *b; j >= 0 && (v[j].v[0] != v[i].v[0] || v[j].v[1] != v[i].v[1] || v[j].v[2] != v[i].v[2]); j = of[j])
			;
		up[i] = j >= 0 ? j : i;
		if (j < 0)
		{
			of[i] = *b;
			*b = i;
		}
	}
	for (i = 0; i < m->numtris; i++)
		for (j = 1; j < 3; j++)
			up[FellRoot (up, tri[i].vertindex[0])] = FellRoot (up, tri[i].vertindex[j]);
	for (i = num = 0; i < m->numverts; i++)
		of[i] = FellRoot (up, i) == i ? num++ : -1;
	for (i = 0; i < m->numverts; i++)
		if (up[i] != i)
			of[i] = of[FellRoot (up, i)];
	t->numparts = num;
	t->part = (fellpart_t *) calloc (num, sizeof (*t->part));
	t->tri = (felltri_t *) calloc (m->numtris, sizeof (*t->tri));
	t->numtris = m->numtris;
	count = (int *) calloc (num, sizeof (int));
	hangs = (int *) malloc (num * sizeof (int));
	near_ = (float *) malloc (num * sizeof (float));
	by = (int *) malloc (num * sizeof (int));
	twig = (float *) malloc (num * sizeof (float));
	lo = (float (*)[3]) malloc (num * sizeof (*lo));
	hi = (float (*)[3]) malloc (num * sizeof (*hi));
	in = (byte *) calloc (num, 1);
	for (i = 0; i < num; i++)
	{
		t->part[i].stem = hangs[i] = -1;
		near_[i] = twig[i] = 1e9f;
		by[i] = -1;
		for (k = 0; k < 3; k++)
		{
			lo[i][k] = 1e6f;
			hi[i][k] = -1e6f;
		}
	}
	for (i = 0; i < m->numtris; i++)
	{
		felltri_t	*q = &t->tri[i];
		vec3_t		a, b, c;
		q->part = of[tri[i].vertindex[0]];
		count[q->part]++;
		for (j = 0; j < 3; j++)
		{
			l = tri[i].vertindex[j];
			for (k = 0; k < 3; k++)
			{
				q->p[j][k] = (v[l].v[k] * m->scale[k] + m->scale_origin[k]) * big_;
				lo[q->part][k] = q_min (lo[q->part][k], q->p[j][k]);
				hi[q->part][k] = q_max (hi[q->part][k], q->p[j][k]);
			}
			VectorCopy (r_avertexnormals[v[l].lightnormalindex], q->n[j]);
			q->uv[j][0] = st[l].s + (st[l].onseam && !tri[i].facesfront ? m->skinwidth / 2 : 0);
			q->uv[j][1] = st[l].t;
			t->high = q_max (t->high, q->p[j][2]);
		}
		VectorSubtract (q->p[1], q->p[0], a);
		VectorSubtract (q->p[2], q->p[0], b);
		CrossProduct (a, b, c);
		t->part[q->part].area += 0.5f * VectorLength (c);
	}
	// the stems: round pieces of wood that come out of the ground, the thickest first
	for (i = num = 0, k = 20; i < t->numparts || (!num && k > FELL_WOOD && (k = FELL_WOOD, i = 0, true)); i++)	// (a small shrub has only thin ones)
	{
		float	big = q_max (hi[i][0] - lo[i][0], hi[i][1] - lo[i][1]);
		if (count[i] < k || lo[i][2] > 6.f || hi[i][2] < 12.f || (i != 0 && big < 0.2f))
			continue;
		for (j = num; j > 0 && t->part[stems[j - 1]].area < t->part[i].area; j--)
			if (j < FELL_STEMS)
				stems[j] = stems[j - 1];
		if (j < FELL_STEMS)
			stems[j] = i;
		num = q_min (num + 1, FELL_STEMS);
	}
	t->numstems = num;
	for (l = 0; l < num; l++)
	{	// and what goes on from the end of each
		in[stems[l]] = 1;
		t->part[stems[l]].stem = l;
		t->part[stems[l]].trunk = true;
	}
	for (l = 0; l < num; l++)
	{
		int		last = stems[l];
		for (;;)
		{
			float	end[3] = {0.f, 0.f, 0.f}, wide = 0.f, bestarea = 0.f;
			int		n = 0, best = -1;
			for (i = 0; i < t->numtris; i++)
				for (j = 0; j < 3 && t->tri[i].part == last; j++)
					if (t->tri[i].p[j][2] > hi[last][2] - 0.15f * (hi[last][2] - lo[last][2]))
					{
						VectorAdd (end, t->tri[i].p[j], end);
						n++;
					}
			VectorScale (end, 1.f / q_max (n, 1), end);
			for (i = 0; i < t->numtris; i++)
				for (j = 0; j < 3 && t->tri[i].part == last; j++)
					if (t->tri[i].p[j][2] > hi[last][2] - 0.15f * (hi[last][2] - lo[last][2]))
						wide = q_max (wide, hypotf (t->tri[i].p[j][0] - end[0], t->tri[i].p[j][1] - end[1]));
			for (i = 0; i < t->numparts; i++)
				if (!in[i] && count[i] >= 20 && hi[i][2] > hi[last][2] + 10.f && lo[i][2] > lo[last][2] + 5.f && lo[i][2] < hi[last][2] + 4.f && t->part[i].area > bestarea)
				{
					float	d = 1e6f;
					for (k = 0; k < t->numtris; k++)
						for (j = 0; j < 3 && t->tri[k].part == i; j++)
							if (t->tri[k].p[j][2] < lo[i][2] + 0.1f * (hi[i][2] - lo[i][2]))
								d = q_min (d, hypotf (t->tri[k].p[j][0] - end[0], t->tri[k].p[j][1] - end[1]));
					if (d > wide * 1.6f + 1.f)
						continue;
					bestarea = t->part[i].area;
					best = i;
				}
			if (best < 0)
				break;
			in[best] = 1;
			t->part[best].stem = l;
			t->part[best].trunk = true;
			last = best;
		}
	}
	// the rest hang on the nearest wood, a leaf on its twig, that on its limb
	for (i = 0; i < t->numtris; i++)
		for (j = 0; j < 3; j++)
		{
			int			a = t->tri[i].part;
			const float	*p = t->tri[i].p[j];
			if (in[a])
				continue;
			for (k = 0; k < t->numtris; k++)
			{
				int		b = t->tri[k].part;
				vec3_t	d;
				float	far_, z;
				if (b == a || (!in[b] && (count[b] < 12 || t->part[b].area <= t->part[a].area || hangs[b] == a)))
					continue;
				far_ = 1e9f;
				z = 0.f;
				for (l = 0; l < 3; l++)
				{	// to its nearest edge: a twig is long and thin
					const float	*e = t->tri[k].p[l];
					vec3_t	u;
					float	s;
					VectorSubtract (t->tri[k].p[(l + 1) % 3], e, u);
					VectorSubtract (p, e, d);
					s = CLAMP (0.f, DotProduct (d, u) / q_max (DotProduct (u, u), 1e-4f), 1.f);
					VectorMA (d, -s, u, d);
					if (DotProduct (d, d) < far_)
					{
						far_ = DotProduct (d, d);
						z = e[2] + s * u[2];
					}
				}
				if (far_ < near_[a])
				{
					near_[a] = far_;
					hangs[a] = b;
					t->part[a].at = z;
				}
			}
		}
	for (i = 0; i < t->numtris; i++)
	{	// a spray that doesn't touch the trunk itself goes with the twig that does
		int		a = t->tri[i].part;
		if (in[a] || hangs[a] < 0 || !in[hangs[a]] || near_[a] < 0.5f)
			continue;
		for (k = 0; k < t->numtris; k++)
		{
			int		b = t->tri[k].part;
			if (in[b] || b == a || hangs[b] < 0 || !in[hangs[b]] || near_[b] >= 0.5f)
				continue;
			for (j = 0; j < 9; j++)
			{
				vec3_t	u, d;
				float	s, far_;
				const float	*e = t->tri[k].p[j / 3];
				VectorSubtract (t->tri[k].p[(j / 3 + 1) % 3], e, u);
				VectorSubtract (t->tri[i].p[j % 3], e, d);
				s = CLAMP (0.f, DotProduct (d, u) / q_max (DotProduct (u, u), 1e-4f), 1.f);
				VectorMA (d, -s, u, d);
				far_ = DotProduct (d, d);
				if (far_ < twig[a])
				{
					twig[a] = far_;
					by[a] = b;
				}
			}
		}
	}
	for (i = 0; i < t->numparts; i++)
		if (by[i] >= 0 && twig[i] < near_[i])
			hangs[i] = by[i];
	for (i = 0; i < t->numparts; i++)
	{
		for (j = i, k = 0; hangs[j] >= 0 && !in[j] && k < 12; k++)
		{
			t->part[i].at = t->part[j].at;
			j = hangs[j];
		}
		t->part[i].stem = in[j] ? t->part[j].stem : 0;
		t->part[i].on = in[i] ? -1 : hangs[i];
		t->part[i].wood = count[i] >= FELL_WOOD;
		FellTip (t, i);
	}
	FellStems (t);
	free (up);
	free (of);
	free (count);
	free (hangs);
	free (near_);
	free (by);
	free (twig);
	free (lo);
	free (hi);
	free (in);
	return 0;
}

static felltree_t	*fell_trees[1024], *fell_reading;
static int			fell_numtrees;
static SDL_Thread	*fell_reader;
static SDL_atomic_t	fell_wasread;

static void FellDone (void)		// what is being read on the other thread is ready, or waited for
{
	if (!fell_reader)
		return;
	SDL_WaitThread (fell_reader, NULL);
	fell_reader = NULL;
	fell_reading->ready = true;
}

static felltree_t *FellTreeNew (const char *name, int size)
{
	felltree_t	*t;
	byte		*file;

	if (fell_numtrees == (int) countof (fell_trees) || !(file = FPA_ModelFile (name)))
		return NULL;
	t = fell_trees[fell_numtrees++] = (felltree_t *) calloc (1, sizeof (*t));
	q_strlcpy (t->name, name, sizeof (t->name));
	t->size = size;
	t->file = file;
	return t;
}

static felltree_t *FellKnown (const char *name, int size)
{
	int		i;

	for (i = 0; i < fell_numtrees; i++)
		if (fell_trees[i]->size == size && !strcmp (fell_trees[i]->name, name))
			return fell_trees[i];
	return NULL;
}

static const felltree_t *FellTree (const char *name, int size)
{
	felltree_t	*t = FellKnown (name, size);

	if (!t || !t->ready)
		FellDone ();
	if (!t)
	{
		if (!(t = FellTreeNew (name, size)))
			return NULL;
		FellRead (t);
		t->ready = true;
	}
	return t->numstems ? t : NULL;
}

static int FellReader (void *data)
{
	FellRead (data);
	SDL_AtomicSet (&fell_wasread, 1);
	return 0;
}

// with the axe in his hands: the trees near him are read before he looks at them, one by one beside the game (each takes 14 to 48 ms)
static qboolean FellAhead (const float *eye)		// true: not done yet
{
	static double	looked;
	int				i;

	if (fell_reader && !SDL_AtomicGet (&fell_wasread))
		return true;
	FellDone ();
	if (realtime >= looked && realtime < looked + 0.1)
		return false;
	for (i = 0; i < fpa_numprops && fpa_planted; i++)
	{
		const fpaprop_t	*q = &fpa_props[i];
		if (!q->name[0] || q->up || q->fell || !strncmp (q->name, "stone_", 6) || !strncmp (q->name, "weed_", 5) || hypotf (q->origin[0] - eye[0], q->origin[1] - eye[1]) > 500.f || FellKnown (q->name, q->size))
			continue;
		if (!(fell_reading = FellTreeNew (q->name, q->size)))
			continue;
		SDL_AtomicSet (&fell_wasread, 0);
		if (!(fell_reader = SDL_CreateThread (FellReader, "FPA tree", fell_reading)))
		{
			FellRead (fell_reading);
			fell_reading->ready = true;
		}
		return true;
	}
	looked = realtime;
	return false;
}

static float FellMid (const fellstem_t *s, float z, float *mid)		// its middle there; how thick it is
{
	float	f = CLAMP (0.f, (z - s->z0) / s->dz, s->rows - 1.001f), r = 0.f;
	int		i = (int) f, k;

	f -= i;
	mid[0] = s->mid[i][0] + (s->mid[i + 1][0] - s->mid[i][0]) * f;
	mid[1] = s->mid[i][1] + (s->mid[i + 1][1] - s->mid[i][1]) * f;
	for (k = 0; k < FELL_ANG; k += 4)
		r += s->r[i][k] + (s->r[i + 1][k] - s->r[i][k]) * f;
	return r / (FELL_ANG / 4);
}

static float FellRadius (const fellstem_t *s, float z, float angle, float *uv, const float *like)
{
	float	f = CLAMP (0.f, (z - s->z0) / s->dz, s->rows - 1.001f), a = angle * FELL_ANG / (2.f * (float) M_PI), r = 0.f, all = 0.f;
	int		i = (int) f, j, k;

	f -= i;
	a -= floorf (a / FELL_ANG) * FELL_ANG;
	j = (int) a;
	a -= j;
	if (uv)
		uv[0] = uv[1] = 0.f;
	for (k = 0; k < 4; k++)
	{
		int			row = i + (k >> 1), col = (j + (k & 1)) % FELL_ANG;
		float		w = (k >> 1 ? f : 1.f - f) * (k & 1 ? a : 1.f - a);
		const float	*q = s->uv[row][col];
		r += w * s->r[row][col];
		if (uv && (!like || (fabsf (q[0] - like[0]) < 12.f && fabsf (q[1] - like[1]) < 40.f)))
		{	// (not across the skin's seam)
			uv[0] += (w + 1e-4f) * q[0];
			uv[1] += (w + 1e-4f) * q[1];
			all += w + 1e-4f;
		}
	}
	if (uv && all > 0.f)
	{
		uv[0] /= all;
		uv[1] /= all;
	}
	else if (uv && like)
	{
		uv[0] = like[0];
		uv[1] = like[1];
	}
	return r;
}

static void FellFace (const fellstem_t *s, float z, float angle, float *out)
{
	int		i = CLAMP (0, (int) ((z - s->z0) / s->dz + 0.5f), s->rows - 1), j, k;
	float	a = angle * FELL_ANG / (2.f * (float) M_PI);

	a -= floorf (a / FELL_ANG) * FELL_ANG;
	j = (int) a;
	a -= j;
	for (k = 0; k < 3; k++)
		out[k] = s->face[i][j % FELL_ANG][k] * (1.f - a) + s->face[i][(j + 1) % FELL_ANG][k] * a;
}

static float FellOuter (const fellstem_t *s, const float *p)
{
	float	mid[2], x, y;

	FellMid (s, p[2], mid);
	x = p[0] - mid[0];
	y = p[1] - mid[1];
	x = q_max (hypotf (x, y) - FellRadius (s, p[2], atan2f (y, x), NULL, NULL), p[2] - s->top);
	return x;
}

/*
=============
The block of wood round a cut
=============
*/
#define ZAT(q, i, j, k)	(((k) * (q)->n[1] + (j)) * (q)->n[0] + (i))

static void FellZoneFree (fellzone_t *q)
{
	free (q->outer);
	free (q->carve);
	free (q->scar);
	free (q->torn);
	memset (q, 0, sizeof (*q));
}

static fellzone_t FellZoneCopy (const fellzone_t *q)
{
	fellzone_t	c = *q;
	size_t		n = (size_t) q->n[0] * q->n[1] * q->n[2];

	c.outer = (float *) malloc (n * sizeof (float));
	c.carve = (float *) malloc (n * sizeof (float));
	c.scar = (float *) malloc (n * sizeof (float));
	c.torn = (byte *) malloc (n);
	memcpy (c.outer, q->outer, n * sizeof (float));
	memcpy (c.carve, q->carve, n * sizeof (float));
	memcpy (c.scar, q->scar, n * sizeof (float));
	memcpy (c.torn, q->torn, n);
	return c;
}

static float FellField (const fellzone_t *q, const float *f, const float *p, float none)
{
	float	u[3], r = 0.f;
	int		i[3], k;

	for (k = 0; k < 3; k++)
	{
		u[k] = p[k] / q->h - q->o[k];
		i[k] = (int) floorf (u[k]);
		if (i[k] < 0 || i[k] >= q->n[k] - 1)
			return none;
		u[k] -= i[k];
	}
	for (k = 0; k < 8; k++)
		r += f[ZAT (q, i[0] + (k & 1), i[1] + (k >> 1 & 1), i[2] + (k >> 2))] * (k & 1 ? u[0] : 1.f - u[0]) * (k & 2 ? u[1] : 1.f - u[1]) * (k & 4 ? u[2] : 1.f - u[2]);
	return r;
}

// the piece's block that holds these heights, made larger, joined with others or begun
static fellzone_t *FellZone (fell_t *p, float lo, float hi)
{
	const fellstem_t	*s = &p->tree->stem[p->stem];
	fellzone_t	z, had[FELL_ZONES];
	int			i, j, k, l, num = 0, n = 0;
	float		mid[2], r, box[4] = {1e6f, 1e6f, -1e6f, -1e6f}, x[3], low = -1e6f, top = 1e6f;

	if (p->numzones)
	{	// past where it was parted there is no wood
		const fellzone_t	*a = &p->zone[0], *b = &p->zone[p->numzones - 1];
		if (p->cutlow)
			low = (a->o[2] + 0.5f) * a->h;
		if (p->cuttop)
			top = (b->o[2] + b->n[2] - 1.5f) * b->h;
	}
	r = FellMid (s, 0.5f * (lo + hi), mid);
	memset (&z, 0, sizeof (z));
	z.h = 1.4f;
	while (z.h > 0.09f && z.h > r / 8.5f)
		z.h *= 0.70710678f;
	for (i = 0; i < p->numzones; i++)
	{
		fellzone_t	*q = &p->zone[i];
		float		a = q->o[2] * q->h, b = (q->o[2] + q->n[2] - 1) * q->h;
		if (lo > a + q->h && hi < b - q->h)
			return q;
		if (a > hi + 2.f * z.h || b < lo - 2.f * z.h)
			p->zone[n++] = *q;
		else
		{
			had[num++] = *q;
			lo = q_min (lo, a);
			hi = q_max (hi, b);
			z.h = q->h;
			z.grow = q->grow;
		}
	}
	p->numzones = n;
	if (n == FELL_ZONES)
	{	// no more of them: the nearest is made to reach here
		float	far_ = 1e6f;
		for (i = j = 0; i < n; i++)
		{
			r = q_max (p->zone[i].o[2] * p->zone[i].h - hi, lo - (p->zone[i].o[2] + p->zone[i].n[2] - 1) * p->zone[i].h);
			if (r < far_)
			{
				far_ = r;
				j = i;
			}
		}
		return FellZone (p, q_min (lo, p->zone[j].o[2] * p->zone[j].h), q_max (hi, (p->zone[j].o[2] + p->zone[j].n[2] - 1) * p->zone[j].h));
	}
	z.o[2] = (int) floorf (lo / z.h) - 1;
	z.n[2] = (int) ceilf (hi / z.h) + 2 - z.o[2];
	for (k = 0; k < z.n[2]; k++)
	{
		float	most = 0.f, at = (z.o[2] + k) * z.h;
		FellMid (s, at, mid);
		for (i = 0; i < FELL_ANG; i++)
			most = q_max (most, FellRadius (s, at, i * 2.f * (float) M_PI / FELL_ANG, NULL, NULL));
		for (i = 0; i < 2; i++)
		{
			box[i] = q_min (box[i], mid[i] - most);
			box[i + 2] = q_max (box[i + 2], mid[i] + most);
		}
	}
	for (i = 0; i < 2; i++)
	{
		z.o[i] = (int) floorf (box[i] / z.h) - 2;
		z.n[i] = (int) ceilf (box[i + 2] / z.h) + 3 - z.o[i];
	}
	l = z.n[0] * z.n[1] * z.n[2];
	z.outer = (float *) malloc (l * sizeof (float));
	z.carve = (float *) malloc (l * sizeof (float));
	z.scar = (float *) malloc (l * sizeof (float));
	z.torn = (byte *) calloc (l, 1);
	for (k = 0; k < z.n[2]; k++)
		for (j = 0; j < z.n[1]; j++)
			for (i = 0; i < z.n[0]; i++)
			{
				l = ZAT (&z, i, j, k);
				x[0] = (z.o[0] + i) * z.h;
				x[1] = (z.o[1] + j) * z.h;
				x[2] = (z.o[2] + k) * z.h;
				z.outer[l] = FellOuter (s, x);
				z.carve[l] = z.scar[l] = 1e3f;
				for (n = 0; n < num; n++)
				{
					const fellzone_t	*q = &had[n];
					float	a = FellField (q, q->carve, x, 1e4f), b;
					if (a > 1e3f)
						continue;		// (a little within its edge, or at it)
					b = FellField (q, q->scar, x, 1e3f);
					z.carve[l] = q_min (z.carve[l], a);
					z.scar[l] = q_min (z.scar[l], b);
					z.torn[l] |= q->torn[ZAT (q, CLAMP (0, z.o[0] + i - q->o[0], q->n[0] - 1), CLAMP (0, z.o[1] + j - q->o[1], q->n[1] - 1), CLAMP (0, z.o[2] + k - q->o[2], q->n[2] - 1))];
				}
				z.carve[l] = q_min (z.carve[l], q_min (top - x[2], x[2] - low));
			}
	for (n = 0; n < num; n++)
		FellZoneFree (&had[n]);
	for (i = p->numzones; i > 0 && p->zone[i - 1].o[2] * p->zone[i - 1].h > z.o[2] * z.h; i--)
		p->zone[i] = p->zone[i - 1];
	p->zone[i] = z;
	p->numzones++;
	return &p->zone[i];
}

static float FellSolid (const fell_t *p, const float *x)	// less than 0 in the wood
{
	float	d = FellOuter (&p->tree->stem[p->stem], x), c;
	int		i;

	for (i = 0; i < p->numzones; i++)
	{
		c = FellField (&p->zone[i], p->zone[i].carve, x, 1e4f);
		if (c < 1e3f)
			d = q_max (d, -(c + p->zone[i].grow));
	}
	if (p->cuttop && p->numzones)
		d = q_max (d, x[2] - (p->zone[p->numzones - 1].o[2] + p->zone[p->numzones - 1].n[2] - 1.5f) * p->zone[p->numzones - 1].h);
	if (p->cutlow && p->numzones)
		d = q_max (d, (p->zone[0].o[2] + 0.5f) * p->zone[0].h - x[2]);
	return d;
}

// one stroke: the edge comes to rest at `at` + `in` * deep; the wood goes as far as the blade is thick there
typedef struct { float at[3], in[3], edge[3], flat[3], deep, wide, thick, rough; } fellcut_t;

static float FellNoise (float x, float y, float z)
{
	int		i[3] = {(int) floorf (x), (int) floorf (y), (int) floorf (z)}, k;
	float	f[3] = {x - i[0], y - i[1], z - i[2]}, r = 0.f;

	for (k = 0; k < 3; k++)
		f[k] = f[k] * f[k] * (3.f - 2.f * f[k]);
	for (k = 0; k < 8; k++)
	{
		unsigned	h = (i[0] + (k & 1)) * 73856093u ^ (i[1] + (k >> 1 & 1)) * 19349663u ^ (i[2] + (k >> 2)) * 83492791u;
		h = (h ^ h >> 13) * 1274126177u;
		r += ((h ^ h >> 16) & 0xffff) / 65535.f * (k & 1 ? f[0] : 1.f - f[0]) * (k & 2 ? f[1] : 1.f - f[1]) * (k & 4 ? f[2] : 1.f - f[2]);
	}
	return r;
}

static void FellCarve (fell_t *p, const fellcut_t *c)
{
	const float	reach = c->deep + 3.f, up = fabsf (c->in[2]) * reach + fabsf (c->edge[2]) * (c->wide * 0.5f + 0.6f * c->deep) + fabsf (c->flat[2]) * (2.f * c->deep * tanf (c->thick) + 1.f);
	float		lo = c->at[2] - up - 1.f, hi = c->at[2] + up + 1.f, co = cosf (c->thick), ta = tanf (c->thick);
	fellzone_t	*q;
	int			i, j, k, l;

	if (!p->rooted || p->cutlow)
		lo = q_max (lo, p->lo - 4.f);
	q = FellZone (p, lo, hi);
	if (!q)
		return;
	if (q->grow > 0.f)
	{	// what had closed stays so
		for (l = q->n[0] * q->n[1] * q->n[2] - 1; l >= 0; l--)
		{
			q->scar[l] = q_min (q->scar[l], q->carve[l]);
			q->carve[l] += q->grow;
		}
		q->grow = 0.f;
	}
	for (k = 0; k < q->n[2]; k++)
		for (j = 0; j < q->n[1]; j++)
			for (i = 0; i < q->n[0]; i++)
			{
				float	d[3] = {(q->o[0] + i) * q->h - c->at[0], (q->o[1] + j) * q->h - c->at[1], (q->o[2] + k) * q->h - c->at[2]};
				float	in = DotProduct (d, c->in), e = DotProduct (d, c->edge), f = fabsf (DotProduct (d, c->flat)), w;
				w = (f - (c->deep - 0.5f * e * e / (c->wide * 1.3f) - in) * ta) * co;		// an axe's edge is curved
				w = q_max (w, fabsf (e) - c->wide * 0.5f - 0.3f * q_max (c->deep - in, 0.f));		// a chip breaks out wider than the edge
				w = q_max (w, -in - c->deep - 1.f);
				if (c->rough > 0.f && w < 3.f)
					w += c->rough * (FellNoise (d[0] * 1.1f + c->at[0] * 9.f, d[1] * 1.1f, d[2] * 0.35f) - 0.5f);
				l = ZAT (q, i, j, k);
				if (w < q->carve[l])
				{
					q->carve[l] = w;
					if (w < 1.5f * q->h)
						q->torn[l] = c->rough > 0.5f;
				}
			}
}

/*
=============
FellMesh

What is seen of a piece: the model's own triangles where the stem is whole, and round its cuts the
surface of the block (surface nets), its bark with the tree's own skin and its wood with fellwood's
(game/tools/plants/make_felling.py), whose places these are: closed-over bark, long grain, end grain, torn
=============
*/
static const float fell_isle[4][4] = {{0, 0, 48, 144}, {48, 0, 104, 128}, {152, 0, 104, 104}, {48, 128, 104, 128}};

static struct { int num[2]; float (*v[2])[8]; } fell_out;		// corners: place, normal, skin; three a triangle
#define FELL_CORNERS	64000

static const fell_t	*fell_in;		// whose they are

static void FellPut (int which, const float *p, const float *n, float s, float t)
{
	const fell_t	*in;
	float	*o;

	if (!fell_out.v[which])
		fell_out.v[which] = (float (*)[8]) malloc (FELL_CORNERS * sizeof (*fell_out.v[0]));
	if (fell_out.num[which] >= FELL_CORNERS)
		return;
	o = fell_out.v[which][fell_out.num[which]++];
	VectorCopy (p, o);
	VectorCopy (n, o + 3);
	for (in = fell_in; in && in->mother; in = &fell[in->mother - 1])
	{	// a bough is drawn with what it grows on
		FellToWorld (in->m_org, (float (*)[3]) in->m_turn, o, o);
		FellTurn ((float (*)[3]) in->m_turn, o + 3, o + 3);
	}
	if (which && o[5] < -0.3f)
		o[5] = -0.3f;			// (as the trees': the lowest light leaves it black)
	VectorNormalize (o + 3);
	o[6] = s;
	o[7] = t;
}

// a trunk's triangle between two heights. tuck: a strip that leans into the block of a cut, from the height edge on:
// the block's rim has other corners than the model's, and between them one saw through the tree
static void FellSlice (const felltri_t *q, float lo, float hi, const fellstem_t *tuck, float edge)
{
	float	a[2][8][8], z;
	int		i, k, n = 3, m, side;

	for (i = 0; i < 3; i++)
	{
		VectorCopy (q->p[i], a[0][i]);
		VectorCopy (q->n[i], a[0][i] + 3);
		a[0][i][6] = q->uv[i][0];
		a[0][i][7] = q->uv[i][1];
	}
	for (side = 0; side < 2; side++)
	{
		z = side ? hi : lo;
		for (i = m = 0; i < n; i++)
		{
			const float	*u = a[side][i], *w = a[side][(i + 1) % n];
			qboolean	in = side ? u[2] <= z : u[2] >= z, next = side ? w[2] <= z : w[2] >= z;
			if (in)
				memcpy (a[!side][m++], u, sizeof (a[0][0]));
			if (in != next)
			{
				float	f = (z - u[2]) / (w[2] - u[2]);
				for (k = 0; k < 8; k++)
					a[!side][m][k] = u[k] + (w[k] - u[k]) * f;
				m++;
			}
		}
		n = m;
		if (n < 3)
			return;
	}
	for (i = 0; i < n && tuck; i++)
	{
		float	mid[2], r;
		FellMid (tuck, a[0][i][2], mid);
		r = q_max (hypotf (a[0][i][0] - mid[0], a[0][i][1] - mid[1]), 1e-3f);
		r = q_max (1.f - 0.5f * fabsf (a[0][i][2] - edge) / r, 0.f);
		a[0][i][0] = mid[0] + (a[0][i][0] - mid[0]) * r;
		a[0][i][1] = mid[1] + (a[0][i][1] - mid[1]) * r;
	}
	for (i = 1; i < n - 1; i++)
	{
		FellPut (0, a[0][0], a[0][0] + 3, a[0][0][6], a[0][0][7]);
		FellPut (0, a[0][i], a[0][i] + 3, a[0][i][6], a[0][i][7]);
		FellPut (0, a[0][i + 1], a[0][i + 1] + 3, a[0][i + 1][6], a[0][i + 1][7]);
	}
}

static void FellNet (const fell_t *p, const fellzone_t *q, qboolean openlow, qboolean opentop)
{
	const fellstem_t	*s = &p->tree->stem[p->stem];
	int		i, j, k, l, a, num = q->n[0] * q->n[1] * q->n[2], step[3] = {1, q->n[0], q->n[0] * q->n[1]};
	float	*d = (float *) malloc (num * sizeof (float)), (*v)[3] = (float (*)[3]) malloc (num * sizeof (*v)), mid[2], r;

	r = FellMid (s, (q->o[2] + q->n[2] * 0.5f) * q->h, mid);
	for (l = 0; l < num; l++)
	{
		float	c = q->carve[l] + q->grow, lip = 0.f;
		if (q->grow > 0.f || q->scar[l] < 0.f)		// the bark that closes over a cut stands up round it, a rolled lip
			lip = 0.07f * r * expf (-fabsf (c) / (0.12f * r)) * CLAMP (0.f, q_min (q->scar[l], q->carve[l]) < 1.f * q->h ? 1.f : 0.f, 1.f);
		d[l] = q_max (q->outer[l] - lip, -c);
	}
	for (k = 0; k < q->n[2] - 1; k++)
		for (j = 0; j < q->n[1] - 1; j++)
			for (i = 0; i < q->n[0] - 1; i++)
			{
				float	sum[3] = {0.f, 0.f, 0.f};
				int		n = 0, b, e;
				l = ZAT (q, i, j, k);
				for (b = 0; b < 8; b++)
					for (e = 0; e < 3; e++)
						if (!(b >> e & 1))
						{
							float	f = d[l + (b & 1) * step[0] + (b >> 1 & 1) * step[1] + (b >> 2) * step[2]], g = d[l + (b & 1) * step[0] + (b >> 1 & 1) * step[1] + (b >> 2) * step[2] + step[e]];
							if ((f < 0.f) == (g < 0.f))
								continue;
							for (a = 0; a < 3; a++)
								sum[a] += (b >> a & 1) + (a == e ? f / (f - g) : 0.f);
							n++;
						}
				if (!n)
					continue;
				v[l][0] = (q->o[0] + i + sum[0] / n) * q->h;
				v[l][1] = (q->o[1] + j + sum[1] / n) * q->h;
				v[l][2] = (q->o[2] + k + sum[2] / n) * q->h;
				if ((k == 0 && openlow) || (k == q->n[2] - 2 && opentop))
				{	// it meets the model's own there
					float	x, y, rr;
					v[l][2] = (q->o[2] + (k ? q->n[2] - 1 : 0)) * q->h;
					FellMid (s, v[l][2], mid);
					x = v[l][0] - mid[0];
					y = v[l][1] - mid[1];
					rr = FellRadius (s, v[l][2], atan2f (y, x), NULL, NULL) / q_max (hypotf (x, y), 1e-3f);
					if (rr > 0.6f && rr < 1.7f)
					{
						v[l][0] = mid[0] + x * rr;
						v[l][1] = mid[1] + y * rr;
					}
				}
			}
	for (a = 0; a < 3; a++)
	{
		int		b = (a + 1) % 3, c = (a + 2) % 3, at[3];
		for (at[2] = a == 2 ? 0 : 1; at[2] < q->n[2] - 1; at[2]++)
			for (at[1] = a == 1 ? 0 : 1; at[1] < q->n[1] - 1; at[1]++)
				for (at[0] = a == 0 ? 0 : 1; at[0] < q->n[0] - 1; at[0]++)
				{
					int			in, out, n;
					qboolean	bark, scar;
					vec3_t		e1, e2, nn;
					float		*w[4], m[3], ang, uv[4][2], like[2], size;
					l = ZAT (q, at[0], at[1], at[2]);
					if ((d[l] < 0.f) == (d[l + step[a]] < 0.f))
						continue;
					in = d[l] < 0.f ? l : l + step[a];
					out = d[l] < 0.f ? l + step[a] : l;
					w[0] = v[l - step[b] - step[c]];
					w[1] = v[l - step[c]];
					w[2] = v[l];
					w[3] = v[l - step[b]];
					if (d[l] >= 0.f)
					{
						float	*t = w[1];
						w[1] = w[3];
						w[3] = t;
					}
					VectorSubtract (w[2], w[0], e1);
					VectorSubtract (w[3], w[1], e2);
					CrossProduct (e1, e2, nn);
					size = VectorNormalize (nn);
					if (size < 1e-4f * q->h * q->h)
						continue;
					bark = q->outer[out] >= -(q->carve[out] + q->grow);
					scar = bark && q_min (q->carve[in], q->scar[in]) < 0.3f * q->h && (q->grow > 0.f || q->scar[in] < 1e2f);
					for (i = 0; i < 3; i++)
						m[i] = 0.25f * (w[0][i] + w[1][i] + w[2][i] + w[3][i]);
					FellMid (s, m[2], mid);
					ang = atan2f (m[1] - mid[1], m[0] - mid[0]);
					FellRadius (s, m[2], floorf (ang * FELL_ANG / (2.f * (float) M_PI) + 0.5f) * 2.f * (float) M_PI / FELL_ANG, like, NULL);
					for (n = 0; n < 4; n++)
					{
						const float	*x = w[n], *box;
						if (bark && !scar)
						{
							FellRadius (s, x[2], atan2f (x[1] - mid[1], x[0] - mid[0]), uv[n], like);
							continue;
						}
						if (scar)
						{
							float	t = atan2f (x[1] - mid[1], x[0] - mid[0]) - ang;
							t -= floorf (t / (2.f * (float) M_PI) + 0.5f) * 2.f * (float) M_PI;
							box = fell_isle[0];
							uv[n][0] = fmodf (ang / (float) M_PI + 2.f, 1.f) * 0.7f + 0.15f + t / (float) M_PI;
							uv[n][1] = 1.f - fmodf (m[2] + 1000.f, 90.f) / 112.f - (x[2] - m[2]) / 112.f;
						}
						else if (fabsf (nn[2]) < 0.4f || q->torn[in] || q->torn[out])
						{
							float	t = -x[0] * nn[1] + x[1] * nn[0];
							box = fell_isle[q->torn[in] || q->torn[out] ? 3 : 1];
							uv[n][0] = 0.5f + t / 52.f;
							uv[n][1] = 0.05f + 0.85f * (1.f - fmodf (m[2] + 1000.f, 56.f) / 56.f) - (x[2] - m[2]) / 64.f;
						}
						else
						{
							box = fell_isle[2];
							uv[n][0] = 0.5f + (x[0] - mid[0]) / (2.12f * r);
							uv[n][1] = 0.5f + (x[1] - mid[1]) / (2.12f * r);
						}
						uv[n][0] = box[0] + CLAMP (0.f, uv[n][0], 1.f) * (box[2] - 1.f);
						uv[n][1] = box[1] + CLAMP (0.f, uv[n][1], 1.f) * (box[3] - 1.f);
					}
					for (n = 0; n < 6; n++)
					{
						static const int	order[6] = {0, 2, 1, 0, 3, 2};		// clockwise, as Quake's
						const float	*x = w[order[n]];
						vec3_t		round;
						VectorCopy (nn, round);
						if (bark)		// round, not in facets
							FellFace (s, x[2], atan2f (x[1] - mid[1], x[0] - mid[0]), round);
						FellPut (!bark || scar, x, round, uv[order[n]][0], uv[order[n]][1]);
					}
				}
	}
	free (d);
	free (v);
}

static void FellMeshDrop (struct fellmesh_s *m)
{
	if (!m)
		return;
	m->done = realtime;
	m->next = fell_old;
	fell_old = m;
}

static void FellMeshesFree (void)		// some time after their last use: the light's thread may be reading them
{
	struct fellmesh_s	**at = &fell_old, *m;

	while ((m = *at) != NULL)
	{
		if (realtime - m->done < 60.0)
		{
			at = &m->next;
			continue;
		}
		*at = m->next;
		GL_DeleteBuffer (m->mod.meshvbo);
		GL_DeleteBuffer (m->mod.meshindexesvbo);
		free (m->mod.fpa_made);
		free (m->tri);
		free (m);
	}
}

static float	fell_tilt[4];		// testing (fpa_felltilt): all ground as if it sloped by this much more, turned about a place

static float FellGround (float x, float y)
{
	float	z = FPA_LandZ (x, y);
	return (z > -1e5f ? z : fpa_far ? FPA_FarZ (x, y) : z) + fell_tilt[0] * (x - fell_tilt[2]) + fell_tilt[1] * (y - fell_tilt[3]);
}

static void FellSlope (float x, float y, float *out)
{
	out[0] = out[1] = 0.f;
	if (FPA_LandZ (x, y) > -1e5f)
		FPA_LandSlope (x, y, out);
	else if (fpa_far)
	{
		float	z = FPA_FarZ (x, y);
		out[0] = (FPA_FarZ (x + 30.f, y) - z) / 30.f;
		out[1] = (FPA_FarZ (x, y + 30.f) - z) / 30.f;
	}
	out[0] += fell_tilt[0];
	out[1] += fell_tilt[1];
}

static qboolean FellHas (const fell_t *p, int part, int gone)		// does it hang on this piece still; gone 2: also what has become a bough of its own
{
	const fellpart_t	*q = &p->tree->part[part];
	return q->stem == p->stem && !q->trunk && q->at >= p->lo && q->at <= p->hi && (!p->gone || p->gone[part] < gone);
}

static void FellBent (const fell_t *p, float *x)		// what would be in the ground, where it lies, is bent flat on it
{
	vec3_t	w;
	float	g;

	if (!p->squashed)
		return;
	FellToWorld (p->org, (float (*)[3]) p->turn, x, w);
	g = FellGround (w[0], w[1]) + 0.6f + 1.8f * FellNoise (w[0] * 0.3f, w[1] * 0.3f, 0.f);
	if (w[2] < g)
	{
		w[2] = g;
		FellToModel (p->org, (float (*)[3]) p->turn, w, x);
	}
}

static qboolean FellGrowsOn (const fell_t *c, const fell_t *p)
{
	while (c->state && c->mother)
		if ((c = &fell[c->mother - 1]) == p)
			return true;
	return false;
}

static void FellMeshWhole (const fell_t *p)		// what of the model is as it was
{
	const felltree_t	*t = p->tree;
	int		i, j;

	fell_in = p;
	for (i = 0; i < t->numtris; i++)
	{
		const felltri_t		*q = &t->tri[i];
		if (FellHas (p, q->part, 1))
			for (j = 0; j < 3; j++)
			{
				vec3_t	x;
				VectorCopy (q->p[j], x);
				FellBent (p, x);
				FellPut (0, x, q->n[j], q->uv[j][0], q->uv[j][1]);
			}
		if (!t->part[q->part].trunk || t->part[q->part].stem != p->stem)
			continue;
		for (j = p->cutlow ? 1 : 0; j <= p->numzones - (p->cuttop ? 1 : 0); j++)
		{
			float	lo = j ? (p->zone[j - 1].o[2] + p->zone[j - 1].n[2] - 1) * p->zone[j - 1].h : -1e5f, hi = j < p->numzones ? p->zone[j].o[2] * p->zone[j].h : 1e5f;
			if (lo >= hi)
				continue;
			FellSlice (q, lo, hi, NULL, 0.f);
			if (j)
				FellSlice (q, lo - p->zone[j - 1].h, lo, &t->stem[p->stem], lo);
			if (j < p->numzones)
				FellSlice (q, hi, hi + p->zone[j].h, &t->stem[p->stem], hi);
		}
	}
	fell_in = NULL;
}

static void FellMeshCut (const fell_t *p)		// and round its cuts
{
	int		i;

	fell_in = p;
	for (i = 0; i < p->numzones; i++)
		FellNet (p, &p->zone[i], i > 0 || !p->cutlow, i < p->numzones - 1 || !p->cuttop);
	fell_in = NULL;
}

static void FellMesh (fell_t *p)
{
	static int	serial;
	fpaprop_t			*prop = &fpa_props[p->prop];
	const felltree_t	*t = p->tree;
	struct fellmesh_s	*m;
	const aliashdr_t	*was, *wood;
	aliashdr_t			*hdr;
	qmodel_t			*woods = Mod_ForName ("progs/fellwood.mdl", false), *plain;
	char				path[64];
	byte				*block, *at;
	size_t				size;
	float				far_ = 0.f, scale;
	int					i, j, k, n, which, whole;

	if (p->mother)
	{
		FellMesh (&fell[p->mother - 1]);
		return;
	}
	q_snprintf (path, sizeof (path), "progs/%s.mdl", t->name);
	plain = Mod_ForName (path, false);
	if (!plain || !woods)
		return;
	fell_out.num[0] = fell_out.num[1] = 0;
	FellMeshWhole (p);
	for (i = 0; i < FELL_PIECES; i++)
		if (FellGrowsOn (&fell[i], p))
		{
			fell[i].squashed = p->squashed;
			FellMeshWhole (&fell[i]);
		}
	whole = fell_out.num[0] / 3;
	FellMeshCut (p);
	for (i = 0; i < FELL_PIECES; i++)
		if (FellGrowsOn (&fell[i], p))
			FellMeshCut (&fell[i]);
	for (which = 0; which < 2; which++)
	{
		if (!fell_out.num[which])
			for (i = 0; i < 3; i++)
				FellPut (which, vec3_origin, vec3_origin, 0.f, 0.f);
		fell_out.num[which] -= fell_out.num[which] % 3;
		for (i = 0; i < fell_out.num[which]; i++)
			far_ = q_max (far_, VectorLength (fell_out.v[which][i]));
	}
	m = (struct fellmesh_s *) calloc (1, sizeof (*m));
	size = 2 * sizeof (aliashdr_t);
	for (which = 0; which < 2; which++)
		size += fell_out.num[which] * (sizeof (md3pose_t) + sizeof (aliasmesh_t) + sizeof (unsigned short)) + 32;
	block = (byte *) calloc (1, size);
	at = block + 2 * sizeof (aliashdr_t);
	was = (const aliashdr_t *) Mod_Extradata (plain);
	scale = q_max (far_, 1.f) / 32000.f;
	for (which = 0; which < 2; which++)
	{	// corners alike are shared
		static int		table[1 << 17];
		md3pose_t		*pose;
		aliasmesh_t		*mesh;
		unsigned short	*index;
		hdr = (aliashdr_t *) (block + which * sizeof (*hdr));
		n = fell_out.num[which];
		pose = (md3pose_t *) at;
		at += n * sizeof (*pose);
		mesh = (aliasmesh_t *) at;
		at += n * sizeof (*mesh);
		index = (unsigned short *) at;
		at += (n * sizeof (*index) + 15) & ~7;
		memset (table, -1, sizeof (table));
		for (i = k = 0; i < n; i++)
		{
			const float		*v = fell_out.v[which][i];
			md3pose_t		o;
			aliasmesh_t		s;
			unsigned		h;
			float			lat = acosf (CLAMP (-1.f, v[5], 1.f)), lng = atan2f (v[4], v[3]);
			for (j = 0; j < 3; j++)
				o.xyz[j] = (unsigned short) CLAMP (0, (int) floorf (v[j] / scale + 32768.5f), 65535);
			o.normal[0] = (byte) ((int) (lat * 255.f / (2.f * (float) M_PI) + 0.5f) & 255);
			o.normal[1] = (byte) ((int) ((lng < 0.f ? lng + 2.f * (float) M_PI : lng) * 255.f / (2.f * (float) M_PI) + 0.5f) & 255);
			s.st[0] = (short) floorf (v[6] + 0.5f);
			s.st[1] = (short) floorf (v[7] + 0.5f);
			h = (o.xyz[0] * 73856093u ^ o.xyz[1] * 19349663u ^ o.xyz[2] * 83492791u ^ o.normal[0] * 7919u ^ o.normal[1] * 104729u ^ s.st[0] * 31u ^ s.st[1] * 1009u) * 2654435761u >> 15;
			for (; (j = table[h]) >= 0; h = (h + 1) & (countof (table) - 1))
				if (!memcmp (&pose[j], &o, sizeof (o)) && mesh[j].st[0] == s.st[0] && mesh[j].st[1] == s.st[1])
					break;
			if (j < 0)
			{
				j = table[h] = k++;
				pose[j] = o;
				s.vertindex = (unsigned short) j;
				mesh[j] = s;
			}
			index[i] = (unsigned short) j;
		}
		wood = which ? (const aliashdr_t *) Mod_Extradata (woods) : was;
		hdr->ident = IDPOLYHEADER;
		hdr->version = ALIAS_VERSION;
		hdr->poseverttype = PV_MD3;
		hdr->numframes = hdr->numposes = 1;
		hdr->frames[0].numposes = 1;
		hdr->frames[0].interval = 0.1f;
		hdr->numverts = hdr->numverts_vbo = k;
		hdr->numindexes = n;
		hdr->numtris = n / 3;
		VectorSet (hdr->scale, scale, scale, scale);
		hdr->skinwidth = wood->skinwidth;
		hdr->skinheight = wood->skinheight;
		hdr->vertexes = (byte *) pose - (byte *) hdr;
		hdr->meshdesc = (byte *) mesh - (byte *) hdr;
		hdr->indexes = (byte *) index - (byte *) hdr;
		hdr->nextsurface = which ? 0 : sizeof (*hdr);
		hdr->numskins = MAX_SKINS;
		for (i = 0; i < MAX_SKINS; i++)
		{
			j = which ? CLAMP (0, t->kind->skin, wood->numskins - 1) : i < wood->numskins ? i : 0;
			memcpy (hdr->gltextures[i], wood->gltextures[j], sizeof (hdr->gltextures[i]));
			memcpy (hdr->fbtextures[i], wood->fbtextures[j], sizeof (hdr->fbtextures[i]));
		}
	}
	if (((aliashdr_t *) block)->numverts_vbo + ((aliashdr_t *) block)[1].numverts_vbo >= 65535)
	{
		Con_DPrintf ("FPA: %s has too many corners\n", t->name);
		free (block);
		free (m);
		return;
	}
	q_snprintf (m->mod.name, sizeof (m->mod.name), "progs/%s*%d", t->name, ++serial);
	m->mod.type = mod_alias;
	m->mod.numframes = 1;
	m->mod.flags = plain->flags;
	m->mod.sortkey = plain->sortkey;
	m->mod.fpa_made = block;
	for (i = 0; i < 3; i++)
	{
		m->mod.rmins[i] = m->mod.ymins[i] = m->mod.mins[i] = -far_;
		m->mod.rmaxs[i] = m->mod.ymaxs[i] = m->mod.maxs[i] = far_;
	}
	GLMesh_LoadVertexBuffer (&m->mod, (aliashdr_t *) block);
	m->numbark = fell_out.num[0] / 3;
	m->numwhole = whole;
	m->stem = &t->stem[p->stem];
	m->num = m->numbark + fell_out.num[1] / 3;
	m->tri = (float (*)[3][5]) malloc (m->num * sizeof (*m->tri));
	for (i = 0; i < m->num * 3; i++)
	{
		const float	*v = i < fell_out.num[0] ? fell_out.v[0][i] : fell_out.v[1][i - fell_out.num[0]];
		float		*o = m->tri[i / 3][i % 3];
		VectorCopy (v, o);
		o[3] = v[6];
		o[4] = v[7];
	}
	FellMeshDrop (prop->mesh);
	prop->mesh = m;
	prop->ent.model = &m->mod;
	Con_DPrintf ("FPA: %s piece %d: %d triangles, %d of them bark and leaves, %d + %d corners\n", t->name, (int) (p - fell), m->num, m->numbark, ((aliashdr_t *) block)->numverts_vbo, ((aliashdr_t *) block)[1].numverts_vbo);
}

/*
=============
A piece's weight, where its middle is, how it resists being turned, and what of it strikes things
=============
*/
static void FellBody (fell_t *p)
{
	const felltree_t	*t = p->tree;
	const fellstem_t	*s = &t->stem[p->stem];
	float	bot = q_max (p->lo, s->z0), top = q_min (p->hi, s->top), step = q_max ((top - bot) / 48.f, 0.5f), z, mid[2], r, m, in[6] = {0.f}, crown = 0.f, area = 0.f, wood, det;
	double	sum[3] = {0.0, 0.0, 0.0};
	int		i, j, k, n;

	p->weight = 0.f;
	for (n = 0; n < 2; n++)
	{
		if (n)
			for (i = 0; i < 3; i++)
				p->mid[i] = (float) (sum[i] / p->weight);
		for (z = bot + step * 0.5f; z < top; z += step)
		{
			r = q_max (FellMid (s, z, mid), 0.05f);
			m = (float) M_PI * r * r * step / (28.f * 28.f * 28.f) * t->kind->weight;
			if (!n)
			{
				p->weight += m;
				sum[0] += m * mid[0];
				sum[1] += m * mid[1];
				sum[2] += m * z;
			}
			else
			{
				float	x = mid[0] - p->mid[0], y = mid[1] - p->mid[1], u = z - p->mid[2];
				in[0] += m * (y * y + u * u + r * r * 0.25f + step * step / 12.f);
				in[1] += m * (x * x + u * u + r * r * 0.25f + step * step / 12.f);
				in[2] += m * (x * x + y * y + r * r * 0.5f);
				in[3] -= m * x * y;
				in[4] -= m * x * u;
				in[5] -= m * y * u;
			}
		}
		wood = n ? wood : p->weight;
		for (i = 0, area = 0.f; i < t->numparts; i++)
			if (FellHas (p, i, 2))
				area += t->part[i].area;
		crown = q_min (area * 0.0022f, 0.35f * wood);		// boughs and leaves: some kilograms a square meter, so a lopsided crown pulls its way
		for (i = 0; i < t->numparts; i++)
		{
			const fellpart_t	*q = &t->part[i];
			float	c[3];
			if (!FellHas (p, i, 2))
				continue;
			FellMid (s, q->at, c);
			c[0] = c[0] * 0.55f + q->tip[0] * 0.45f;
			c[1] = c[1] * 0.55f + q->tip[1] * 0.45f;
			c[2] = q->at * 0.55f + q->tip[2] * 0.45f;
			c[0] += p->hill[0] * c[2];		// (on a hill a crown grows out over the lower side)
			c[1] += p->hill[1] * c[2];
			m = crown * q->area / q_max (area, 1.f);
			if (!n)
			{
				p->weight += m;
				for (j = 0; j < 3; j++)
					sum[j] += m * c[j];
			}
			else
			{
				VectorSubtract (c, p->mid, c);
				in[0] += m * (c[1] * c[1] + c[2] * c[2]);
				in[1] += m * (c[0] * c[0] + c[2] * c[2]);
				in[2] += m * (c[0] * c[0] + c[1] * c[1]);
				in[3] -= m * c[0] * c[1];
				in[4] -= m * c[0] * c[2];
				in[5] -= m * c[1] * c[2];
			}
		}
	}
	det = in[0] * (in[1] * in[2] - in[5] * in[5]) - in[3] * (in[3] * in[2] - in[5] * in[4]) + in[4] * (in[3] * in[5] - in[1] * in[4]);
	p->inv[0][0] = (in[1] * in[2] - in[5] * in[5]) / det;
	p->inv[1][1] = (in[0] * in[2] - in[4] * in[4]) / det;
	p->inv[2][2] = (in[0] * in[1] - in[3] * in[3]) / det;
	p->inv[0][1] = p->inv[1][0] = (in[4] * in[5] - in[3] * in[2]) / det;
	p->inv[0][2] = p->inv[2][0] = (in[3] * in[5] - in[4] * in[1]) / det;
	p->inv[1][2] = p->inv[2][1] = (in[3] * in[4] - in[0] * in[5]) / det;
	// the points that strike: rings round the trunk, and the tips of the boughs, which give
	p->numpoints = 0;
	n = CLAMP (2, (int) ((top - bot) / 9.f) + 1, 14);
	for (i = 0; i < n; i++)
	{
		z = bot + (top - bot) * (0.01f + 0.98f * i / (n - 1));
		r = FellMid (s, z, mid);
		for (j = 0; j < (r > 1.f ? 5 : 3); j++)
		{
			float	a = j * 2.f * (float) M_PI / (r > 1.f ? 5 : 3);
			k = p->numpoints++;
			memset (&p->point[k], 0, sizeof (p->point[k]));
			p->point[k].p[0] = mid[0] + cosf (a) * FellRadius (s, z, a, NULL, NULL);
			p->point[k].p[1] = mid[1] + sinf (a) * FellRadius (s, z, a, NULL, NULL);
			p->point[k].p[2] = z;
			p->point[k].r = r;
			p->point[k].ring[0] = mid[0];
			p->point[k].ring[1] = mid[1];
			p->point[k].ring[2] = a;
		}
	}
	for (i = n = 0; i < t->numparts; i++)
		n += FellHas (p, i, 2);
	for (i = k = 0; i < t->numparts; i++)
	{
		const fellpart_t	*q = &t->part[i];
		if (!FellHas (p, i, 2) || (k++ * 36) % n >= 36 || p->numpoints >= (int) countof (p->point))
			continue;
		memset (&p->point[p->numpoints], 0, sizeof (p->point[0]));
		FellMid (s, q->at, mid);
		for (j = 0; j < 2; j++)		// (the outer half of a bough is only twigs)
			p->point[p->numpoints].p[j] = mid[j] + (q->tip[j] - mid[j]) * 0.75f;
		p->point[p->numpoints].p[2] = q->at + (q->tip[2] - q->at) * 0.75f;
		p->point[p->numpoints].crown = true;
		r = FellMid (s, q->at, mid) * 0.3f;		// how thick the bough is there, and what breaks it
		p->point[p->numpoints].bears = q_max (r * r * r * 0.785f * t->kind->strong * FELL_MPA / q_max (hypotf (q->tip[0] - mid[0], q->tip[1] - mid[1]), 4.f), 1.f);
		p->numpoints++;
	}
}

/*
=============
What still holds

Wood is strong along its threads and weak across them, so a thread holds only if no cut goes through
it anywhere near: two cuts one above the other from two sides leave but the strip between them.
=============
*/
static int FellReach (const fell_t *p, const fellzone_t *q, float *r)		// so many squares up and down a cut parts it: a slanting one goes farther
{
	float	mid[2];
	*r = FellMid (&p->tree->stem[p->stem], (q->o[2] + q->n[2] * 0.5f) * q->h, mid);
	return CLAMP (2, (int) (q_max (0.75f, 1.05f * p->askew + 0.1f) * *r / q->h), 24);
}

static float FellStrong (const fell_t *p)		// what a square unit of it bears. A tenth of the clear wood's strength: a trunk hacked half through is split and torn beyond its cut. At a third a pine cut three quarters through still stood (user, 2026-12-27: "should've fallen by now")
{
	return 0.10f * p->tree->kind->strong * FELL_MPA;
}

// the weakest place no farther than that from the height *at: its height; what share of the wood holds there
static float FellWeakest (const fell_t *p, float *at, float within)
{
	const fellstem_t	*s = &p->tree->stem[p->stem];
	float	best = 1e9f, share = 1.f, thick, from = *at;
	int		i, j, k, l, c;

	for (l = 0; l < p->numzones; l++)
	{
		const fellzone_t	*q = &p->zone[l];
		int		w = FellReach (p, q, &thick), first = p->cutlow && !l ? w + 2 : 1, last = q->n[2] - (p->cuttop && l == p->numzones - 1 ? w + 3 : 2);
		for (c = first; c <= last; c++)
		{
			float	area = 0.f, all = 0.f, z = (q->o[2] + c) * q->h, sx = 0.f, sy = 0.f, sxx = 0.f, syy = 0.f, sxy = 0.f, bears, least;
			if (z <= p->lo + 1.f || z >= p->hi - 1.f || fabsf (z - from) > within || (p->cutlow && z < p->lo + 1.2f * w * q->h) || (p->cuttop && z > p->hi - 1.2f * w * q->h))
				continue;		// (its ragged ends are not a cut)
			for (j = 0; j < q->n[1]; j++)
				for (i = 0; i < q->n[0]; i++)
				{
					float	x = (q->o[0] + i) * q->h, y = (q->o[1] + j) * q->h;
					if (q->outer[ZAT (q, i, j, c)] >= 0.f)
						continue;
					all += 1.f;
					for (k = q_max (c - w, 0); k <= q_min (c + w, q->n[2] - 1); k++)
						if (q->carve[ZAT (q, i, j, k)] + q->grow * 0.5f < 0.f)
							break;
					if (k <= q_min (c + w, q->n[2] - 1))
						continue;
					area += 1.f;
					sx += x;
					sy += y;
					sxx += x * x;
					syy += y * y;
					sxy += x * y;
				}
			if (all < 1.f)
				continue;
			least = 0.f;
			if (area > 0.f)
			{	// how wide it is the narrow way
				float	a = sxx / area - sx * sx / (area * area), b = syy / area - sy * sy / (area * area), d = sxy / area - sx * sy / (area * area);
				least = q_max (0.5f * (a + b) - sqrtf (0.25f * (a - b) * (a - b) + d * d), 0.f);
			}
			bears = area * q->h * q->h * (sqrtf (least) + 0.3f * q->h);
			bears /= powf (CLAMP (0.02f, (q_min (p->hi, s->top) - z) / s->top, 1.f), 2.5f);		// what is above it weighs on it, and by how far it reaches
			if (bears < best)
			{
				best = bears;
				share = area / all;
				*at = z;
			}
		}
	}
	for (l = 0; l < p->numzones && best < 1e9f && p->askew > 0.f; l++)
	{	// a slanting cut is found from well over it to well under it alike: its middle
		const fellzone_t	*q = &p->zone[l];
		float	sum = 0.f, n = 0.f;
		int		w = FellReach (p, q, &thick);
		c = (int) floorf (*at / q->h + 0.5f) - q->o[2];
		if (c < 0 || c >= q->n[2])
			continue;
		for (j = 0; j < q->n[1]; j++)
			for (i = 0; i < q->n[0]; i++)
				for (k = q_max (c - w, 0); k <= q_min (c + w, q->n[2] - 1); k++)
					if (q->outer[ZAT (q, i, j, k)] < 0.f && q->carve[ZAT (q, i, j, k)] + q->grow * 0.5f < 0.f)
					{
						sum += (q->o[2] + k) * q->h;
						n += 1.f;
					}
		if (n > 0.f)
			*at = CLAMP (p->lo + 1.f, sum / n, p->hi - 1.f);
		break;
	}
	return share;
}

// the threads through the trunk at that height, and how the wood would part: columns of the block, each way as many as each
static int FellThreads (const fell_t *p, const fellzone_t *q, float at, fellthread_t *out, int most, int each, float *share)
{
	float	thick, held = 0.f;
	int		c = (int) (at / q->h + 0.5f) - q->o[2], w = FellReach (p, q, &thick), i, j, k, num = 0;

	c = CLAMP (1, c, q->n[2] - 2);
	for (j = each / 2; j < q->n[1]; j += each)
		for (i = each / 2; i < q->n[0]; i += each)
		{
			fellthread_t	*o = &out[num];
			int		a = -1, b = -1;
			if (q->outer[ZAT (q, i, j, c)] >= 0.f || num == most)
				continue;
			memset (o, 0, sizeof (*o));
			o->x = (q->o[0] + i) * q->h;
			o->y = (q->o[1] + j) * q->h;
			o->area = q->h * q->h * each * each;
			for (k = q_max (c - w, 0); k <= q_min (c + w, q->n[2] - 1); k++)
				if (q->carve[ZAT (q, i, j, k)] + q->grow * 0.5f < 0.f)
				{
					if (a < 0)
						a = k;
					b = k;
				}
			o->holds = a < 0;
			o->down = o->holds ? at : (q->o[2] + a - 0.5f) * q->h;
			o->up = o->holds ? at : (q->o[2] + b + 0.5f) * q->h;
			o->bears = 0.75f + 0.5f * FellNoise (o->x * 2.3f + 7.f, o->y * 2.3f, at);
			held += o->holds;
			num++;
		}
	if (share)
		*share = held / q_max (num, 1);
	return num;
}

/*
=============
How a body moves for one small step of time
=============
*/
typedef struct { float f[3], t[3], mid[3], w[3]; } fellpush_t;

static void FellPush (fellpush_t *b, const float *at, const float *f)
{
	vec3_t	d, t;

	VectorSubtract (at, b->mid, d);
	CrossProduct (d, f, t);
	VectorAdd (b->f, f, b->f);
	VectorAdd (b->t, t, b->t);
}

static void FellSpeed (const fell_t *p, const fellpush_t *b, const float *at, float *out)
{
	vec3_t	d, v;

	VectorSubtract (at, b->mid, d);
	CrossProduct (b->w, d, v);
	VectorAdd (p->vel, v, out);
}

static void FellBegin (fell_t *p, fellpush_t *b)		// where its middle is, how it turns now
{
	vec3_t	l;
	int		i;

	memset (b, 0, sizeof (*b));
	FellToWorld (p->org, p->turn, p->mid, b->mid);
	FellTurnBack (p->turn, p->spin, l);
	for (i = 0; i < 3; i++)
		b->w[i] = DotProduct (p->inv[i], l);
	FellTurn (p->turn, b->w, b->w);
	b->f[2] = -FELL_GRAVITY * p->weight;
}

static void FellEnd (fell_t *p, fellpush_t *b, float dt)
{
	float	a, c, s, x[3][3], m[3];
	vec3_t	n, l;
	int		i, j;

	VectorMA (p->vel, dt / p->weight, b->f, p->vel);
	a = DotProduct (p->vel, p->vel);
	c = 110.f * 110.f + 2.f * FELL_GRAVITY * q_max (p->from - b->mid[2], 0.f);		// what its fall and one knock can give it, no more, however it is wedged
	if (a > c)
		VectorScale (p->vel, sqrtf (c / a), p->vel);
	VectorMA (p->spin, dt, b->t, p->spin);
	FellTurnBack (p->turn, p->spin, l);
	for (i = 0; i < 3; i++)
		m[i] = DotProduct (p->inv[i], l);
	FellTurn (p->turn, m, n);
	a = VectorNormalize (n);
	if (a > 15.f)
	{	// two turns a second: no splinter spins faster
		VectorScale (p->spin, 15.f / a, p->spin);
		a = 15.f;
	}
	a *= dt;
	c = cosf (a);
	s = sinf (a);
	for (j = 0; j < 3; j++)
	{
		vec3_t	v = {p->turn[0][j], p->turn[1][j], p->turn[2][j]}, k;
		float	d = DotProduct (n, v) * (1.f - c);
		CrossProduct (n, v, k);
		for (i = 0; i < 3; i++)
			x[i][j] = v[i] * c + k[i] * s + n[i] * d;
	}
	memcpy (p->turn, x, sizeof (x));
	VectorMA (b->mid, dt, p->vel, b->mid);
	FellTurn (p->turn, p->mid, l);
	VectorSubtract (b->mid, l, p->org);
}

static void FellSquare (fell_t *p)		// its axes at right angles again
{
	vec3_t	x = {p->turn[0][0], p->turn[1][0], p->turn[2][0]}, z = {p->turn[0][2], p->turn[1][2], p->turn[2][2]}, y;
	int		i;

	VectorNormalize (z);
	VectorMA (x, -DotProduct (x, z), z, x);
	VectorNormalize (x);
	CrossProduct (z, x, y);
	for (i = 0; i < 3; i++)
	{
		p->turn[i][0] = x[i];
		p->turn[i][1] = y[i];
		p->turn[i][2] = z[i];
	}
}

static float FellFloorAt (const fellfloor_t *f, float x, float y)
{
	int		i = (int) floorf ((x - f->o[0]) / f->h + 0.5f), j = (int) floorf ((y - f->o[1]) / f->h + 0.5f);
	return f->z && i >= 0 && j >= 0 && i < f->n[0] && j < f->n[1] ? f->z[j * f->n[0] + i] : -1e6f;
}

// the threads between it and its stump, which stands at org, turn; how many still hold
// what it weighs to a push there along n: far from its middle it turns, and gives sooner
static float FellWeighs (const fell_t *p, const fellpush_t *b, const float *at, const float *n)
{
	vec3_t	d, c, l;
	float	m[3];
	int		i;

	VectorSubtract (at, b->mid, d);
	CrossProduct (d, n, c);
	FellTurnBack ((float (*)[3]) p->turn, c, l);
	for (i = 0; i < 3; i++)
		m[i] = DotProduct (p->inv[i], l);
	return 1.f / (1.f / p->weight + q_max (DotProduct (m, l), 0.f));
}

static int FellHold (fell_t *p, fellpush_t *b, const float *org, float turn[3][3], float stiff, float dt)
{
	float	strong = FellStrong (p), all = 0.f, give, breaks, heft, bent;
	int		i, k, left = 0;

	for (i = 0; i < p->numthreads; i++)
		all += p->thread[i].area;
	give = p->weight;
	for (i = 0; i < p->numthreads; i += p->numthreads / 8 + 1)
		for (k = 0; k < 3; k++)
		{	// (a slab gives way at its rim long before its whole weight does)
			float	top[3] = {p->thread[i].x, p->thread[i].y, p->thread[i].up}, w[3], n[3] = {k == 0, k == 1, k == 2};
			FellToWorld (p->org, p->turn, top, w);
			give = q_min (give, 3.f * FellWeighs (p, b, w, n));
		}
	heft = give / 3.f;
	bent = acosf (CLAMP (-1.f, p->turn[0][2] * turn[0][2] + p->turn[1][2] * turn[1][2] + p->turn[2][2] * turn[2][2], 1.f));
	give = q_max (0.12f, strong * all / (give * stiff * stiff));		// how far they stretch before they yield: as stiff as the steps of time allow
	breaks = 0.7f + 0.06f * sqrtf (all);
	for (i = 0; i < p->numthreads; i++)
	{
		fellthread_t	*t = &p->thread[i];
		float	top[3] = {t->x, t->y, t->up}, q[3], v[3], f[3] = {0.f, 0.f, 0.f}, most = strong * t->area * t->bears, k0 = most / give, damp = k0 * 0.7f / stiff, w[3], d;
		FellToWorld (p->org, p->turn, top, w);
		FellToModel (org, turn, w, q);
		FellSpeed (p, b, w, v);
		FellTurnBack (turn, v, v);
		if (t->holds && bent > 0.7f * t->bears)
			t->holds = false;		// (bent so far, some 40 degrees, it breaks whatever pulls)
		if (t->holds)
		{
			float	e = q[2] - t->down - t->set, side[2] = {q[0] - t->x - t->slip[0], q[1] - t->y - t->slip[1]};
			d = hypotf (side[0], side[1]);
			if (e > give)
			{	// it draws out, and at last it parts
				t->stretch += e - give;
				t->set += e - give;
				e = give;
				if (t->stretch > breaks * t->bears)
				{
					t->holds = false;
					continue;
				}
			}
			else if (e < -0.5f * give)
			{	// crushed
				t->set += e + 0.5f * give;
				e = -0.5f * give;
			}
			if (d > 0.4f * give)
			{
				for (k = 0; k < 2; k++)
					t->slip[k] += side[k] * (1.f - 0.4f * give / d);
				t->stretch += (d - 0.4f * give) * 0.5f;
				side[0] *= 0.4f * give / d;
				side[1] *= 0.4f * give / d;
			}
			f[2] = -k0 * e - damp * v[2];
			f[0] = -k0 * side[0] - damp * v[0];
			f[1] = -k0 * side[1] - damp * v[1];
			left++;
		}
		else
		{	// the two sides of a cut, or of what has parted, when they meet
			float	deep = FellFloorAt (&p->floor, q[0], q[1]) - q[2];
			if (deep <= 0.f || deep > 1.6f * p->floor.h || v[2] > 50.f)
				continue;		// (deeper is another thread's, beside it)
			f[2] = CLAMP (0.f, k0 * deep - damp * v[2], 0.5f * most);
			d = q_min ((p->nudged ? 0.15f : 0.45f) * f[2] / q_max (hypotf (v[0], v[1]), 8.f), 0.5f * heft / dt * t->area / all);
			f[0] = -d * v[0];
			f[1] = -d * v[1];
		}
		FellTurn (turn, f, f);
		FellPush (b, w, f);
	}
	return left;
}

static float FellLong (const fell_t *p);
static void FellWind (fell_t *p, fellpush_t *b, float gust)
{
	float	blows[3] = {0.f, 0.f, 0.f}, area, v, *w = r_framedata.fpaweather + 1;		// (units a second)
	vec3_t	at, d, f;
	int		i;

	// the crown's face to it, a third of it holes
	area = 0.f;
	at[0] = at[1] = at[2] = 0.f;
	for (i = 0; i < p->numpoints; i++)
		if (p->point[i].crown)
		{
			VectorAdd (at, p->point[i].p, at);
			area += 1.f;
		}
	if (area > 0.f)
	{
		VectorScale (at, 1.f / area, at);
		area = 0.10f * (q_min (p->hi, p->tree->high) - q_max (p->lo, 0.f)) * p->tree->high;
	}
	else
	{
		VectorCopy (p->mid, at);
		area = 2.f * FellMid (&p->tree->stem[p->stem], p->mid[2], d) * FellLong (p);		// bare wood: as broad as it is thick
	}
	FellToWorld (p->org, p->turn, at, at);
	FellSpeed (p, b, at, d);
	blows[0] = w[0] * gust;
	blows[1] = w[1] * gust;
	VectorSubtract (blows, d, d);
	v = VectorLength (d);
	if (v > 0.f)
	{	// (no more than stops it in a tenth of a second: a twig in a gale)
		VectorScale (d, 1.f / v, f);
		VectorScale (d, q_min (0.5f * 1.2f / (28.f * 28.f * 28.f) * 0.5f * area * v, 10.f * FellWeighs (p, b, at, f)), f);
	}
	else
		VectorCopy (vec3_origin, f);
	FellPush (b, at, f);
	if (p->pushes > 0.f)
		FellPush (b, p->pushat, p->push);
}

/*
=============
FellBreaks

Tries it in thought first: would it move? The threads are fewer there, one for four. If it would, the
trunk parts, on the screen too.
=============
*/
static qboolean FellBreaks (const fell_t *p, const fellzone_t *q, float at, float gust)
{
	static fellthread_t	threads[900];
	fell_t		*c = (fell_t *) malloc (sizeof (*c));
	float		lean, most = 1.f;
	int			still = 0;
	fellpush_t	b;
	double		began = Sys_DoubleTime ();
	int			i, fine = p->weight < 200.f ? 2 : 1, n = 2200 * fine, held, left;		// (light trees in finer steps: their wood must be stiffer for its size)
	float		dt = 0.001f / fine;
	qboolean	goes = false;

	*c = *p;
	c->lo = at;
	c->thread = threads;
	c->numthreads = FellThreads (p, q, at, threads, countof (threads), 2, NULL);
	c->floor.h = q->h * 2.f;
	c->floor.n[0] = q->n[0] / 2;
	c->floor.n[1] = q->n[1] / 2;
	c->floor.o[0] = (q->o[0] + 1) * q->h;
	c->floor.o[1] = (q->o[1] + 1) * q->h;
	c->floor.z = (float *) malloc (c->floor.n[0] * c->floor.n[1] * sizeof (float));
	for (i = 0; i < c->floor.n[0] * c->floor.n[1]; i++)
		c->floor.z[i] = -1e6f;
	for (i = 0; i < c->numthreads; i++)
	{
		int		x = (int) floorf ((threads[i].x - c->floor.o[0]) / c->floor.h + 0.5f), y = (int) floorf ((threads[i].y - c->floor.o[1]) / c->floor.h + 0.5f);
		if (x >= 0 && y >= 0 && x < c->floor.n[0] && y < c->floor.n[1])
			c->floor.z[y * c->floor.n[0] + x] = threads[i].down;
	}
	for (i = held = 0; i < c->numthreads; i++)
		held += threads[i].holds;
	left = held;
	FellBody (c);
	{	// the crown's points as one, at their middle: all the wind asks of them (FellWind)
		vec3_t	mid = {0.f, 0.f, 0.f};
		int		num = 0;
		for (i = 0; i < c->numpoints; i++)
			if (c->point[i].crown)
			{
				VectorAdd (mid, c->point[i].p, mid);
				num++;
			}
		if (num)
		{
			VectorScale (mid, 1.f / num, c->point[0].p);
			c->point[0].crown = true;
		}
		c->numpoints = num ? 1 : 0;
	}
	VectorCopy (vec3_origin, c->vel);
	VectorCopy (vec3_origin, c->spin);
	for (i = 0; i < n && !goes; i++)
	{
		FellBegin (c, &b);
		FellWind (c, &b, gust);
		left = FellHold (c, &b, p->org, (float (*)[3]) p->turn, 280.f * fine, dt);
		if (left * 4 < held * 3 || !left)		// (that it gives a little is only the wood's spring, softer here than in life)
			goes = true;
		FellEnd (c, &b, dt);
		c->pushes -= dt;
		lean = c->turn[0][2] * p->turn[0][2] + c->turn[1][2] * p->turn[1][2] + c->turn[2][2] * p->turn[2][2];
		if (lean < most - 1e-7f)
		{
			most = lean;
			still = i;
		}
		else if (c->pushes <= 0.f && (i - still) * dt > 0.25f)
			break;		// the blow is spent and it leans no further: it stands
		if (lean < 0.9986f)
		{	// past 3 degrees it goes if its wood is giving way; a thin stem bends that far and springs back
			int		k, giving = 0;
			for (k = 0; k < c->numthreads; k++)
				giving += threads[k].holds && threads[k].stretch > 0.05f;
			if (giving * 4 > held || lean < 0.94f)
				goes = true;
		}
	}
	if (i == n && i - still < n / 10 && lean < 0.9986f)
		goes = true;		// it still leans on, slowly
	Con_DPrintf ("FPA: in thought: %d of %d threads hold, %.1f s, lean %.2f, %.0f kg, %.1f ms\n", left, held, i * dt, RAD2DEG (acosf (CLAMP (-1.f, lean, 1.f))), c->weight, 1000.0 * (Sys_DoubleTime () - began));
	free (c->floor.z);
	free (c);
	return goes;
}

static fell_t *FellNew (int prop, const felltree_t *t, int stem)
{
	int		i;

	for (i = 0; i < FELL_PIECES; i++)
		if (!fell[i].state)
		{
			memset (&fell[i], 0, sizeof (fell[i]));
			fell[i].prop = prop;
			fell[i].tree = t;
			fell[i].stem = stem;
			fell[i].lo = -1e5f;
			fell[i].hi = 1e5f;
			fell[i].state = FELL_STANDS;
			fell[i].stump = -1;
			fell[i].born = sv.qcvm.time;
			fell[i].gone = (byte *) calloc (t->numparts, 1);
			fpa_props[prop].fell = i + 1;
			return &fell[i];
		}
	return NULL;
}

static void FellGone (fell_t *p, qboolean chips);
static int	fell_busy = -1;		// being struck now

static int FellPlace (const fpaprop_t *like)		// a place among the props for a new piece
{
	int		i, least = -1;

	for (i = 0; i < FELL_PLACES && fpa_props[fpa_numown - FELL_PLACES + i].name[0]; i++)
		;
	if (i == FELL_PLACES)
	{	// none left: the lightest that lies anywhere is given up
		for (i = 0; i < FELL_PIECES; i++)
			if (fell[i].state == FELL_LIES && i != fell_busy && (least < 0 || fell[i].weight < fell[least].weight) && fell[i].prop >= fpa_numown - FELL_PLACES
				&& (fell_busy < 0 || !FellGrowsOn (&fell[fell_busy], &fell[i])))
				least = i;
		if (least < 0)
			return -1;
		FellGone (&fell[least], false);
	}
	for (i = fpa_numown - FELL_PLACES; i < fpa_numown; i++)
		if (!fpa_props[i].name[0])
		{
			fpa_props[i] = *like;
			fpa_props[i].mesh = NULL;
			fpa_props[i].size = 0;
			fpa_props[i].ent.model = NULL;
			fpa_props[i].trunk = fpa_props[i].trunkhigh = 0.f;
			fpa_props[i].sides = fpa_props[i].loose = 0;
			return i;
		}
	return -1;
}

static void FellFollow (const fell_t *p)		// the boughs that grow on it are where it is
{
	int		i, j, k;

	for (i = 0; i < FELL_PIECES; i++)
	{
		fell_t	*c = &fell[i];
		if (!c->state || c->mother != (int) (p - fell) + 1)
			continue;
		FellToWorld (p->org, (float (*)[3]) p->turn, c->m_org, c->org);
		for (j = 0; j < 3; j++)
			for (k = 0; k < 3; k++)
				c->turn[j][k] = p->turn[j][0] * c->m_turn[0][k] + p->turn[j][1] * c->m_turn[1][k] + p->turn[j][2] * c->m_turn[2][k];
		FellFollow (c);
	}
}

static void FellShow (fell_t *p)		// its prop is where it is
{
	fpaprop_t	*q = &fpa_props[p->prop];

	if (p->mother)
		return;
	FellFollow (p);
	q->origin[0] = p->org[0];
	q->origin[1] = p->org[1];
	q->z = p->org[2];
	memcpy (q->turn, p->turn, sizeof (q->turn));
}

static void FellMoves (fell_t *p, qboolean moves)
{
	fpaprop_t	*q = &fpa_props[p->prop];

	if (p->mother)
		return;
	q->bare = !p->rooted || p->cuttop;
	if (q->moves == moves)
		return;
	q->moves = moves;
	FPA_PlantMoved ();
}

// struck where it lies, it shudders: a light one more, all of it about where the blow fell, so its boughs whip and its
// leaves shake and the wood he cuts hardly stirs (user, 2026-12-28)
#define FELL_SHAKES		0.8f		// seconds
static void FellShakes (fell_t *p, const float *at, float power)
{
	fell_t	*q = p;

	while (q->mother)		// (a bough: the tree it grows on)
		q = &fell[q->mother - 1];
	if (q->rooted)
		return;
	q->shakes = CLAMP (0.25f, 14.f * power / sqrtf (q_max (q->weight, 1.f)), 2.6f);
	VectorCopy (at, q->shakeat);
	q->shook = sv.qcvm.time;
	Con_DPrintf ("FPA: %s shudders, %.2f degrees, %.0f kg\n", q->tree->name, q->shakes, q->weight);
	FellMoves (q, true);
}

static void FellShudder (fell_t *p)
{
	fpaprop_t	*q = &fpa_props[p->prop];
	float		t = sv.qcvm.time - p->shook, k, a[2], at[3], m[3][3];
	int			i, j;

	if (t < 0.f || t >= FELL_SHAKES)
	{
		p->shakes = 0.f;
		if (p->state == FELL_LIES)
		{
			FellShow (p);
			FellMoves (p, false);
		}
		return;
	}
	k = DEG2RAD (p->shakes) * expf (-5.5f * t) * q_min (1.f, t * 30.f);
	a[0] = k * 0.45f * sinf (t * 41.f);		// it dips and springs along its length,
	a[1] = k * sinf (t * 53.f + 0.7f);		// and rolls about it
	FellToModel (p->org, p->turn, p->shakeat, at);
	for (i = 0; i < 3; i++)
	{	// (small enough for this)
		m[i][0] = p->turn[i][0] - a[0] * p->turn[i][2] + a[1] * p->turn[i][1];
		m[i][1] = p->turn[i][1] - a[1] * p->turn[i][0];
		m[i][2] = p->turn[i][2] + a[0] * p->turn[i][0];
	}
	for (i = 0; i < 3; i++)
	{
		float	o = p->shakeat[i];
		for (j = 0; j < 3; j++)
		{
			q->turn[i][j] = m[i][j];
			o -= m[i][j] * at[j];
		}
		*(i < 2 ? &q->origin[i] : &q->z) = o;
	}
}

static void FellTrunk (fell_t *p)		// how a body meets a standing one
{
	fpaprop_t	*q = &fpa_props[p->prop];
	float		mid[2];

	if (p->mother)
		return;
	q->trunk = p->rooted ? 0.75f * FellMid (&p->tree->stem[p->stem], 8.f, mid) : 0.f;
	if (q->trunk < 0.7f)
		q->trunk = 0.f;
	q->trunkhigh = p->cuttop ? p->hi : q_min (p->tree->stem[p->stem].top, 150.f);
	fpa_numposts = -1;
}

// the trunk parts there. How it tears: the wood that still held ends in splinters, longer the more of it
// there was; and where much of it held as the tree went, a slab of the back stands up from the stump
static qboolean FellStemLine (int i, float *a, float *b, float *ra, float *rb);
static fell_t *FellPart (fell_t *p, float at, qboolean falls)
{
	const fellstem_t	*s = &p->tree->stem[p->stem];
	static fellthread_t	threads[3600];
	fellzone_t	*q, other;
	fell_t		*u;
	float		share, mid[2], r = FellMid (s, at, mid), *z, lo = 1e6f, hi = -1e6f, way[2] = {0.f, 0.f}, tall, front = 0.f, back = 0.f, gap[2] = {0.f, 0.f};
	int			i, j, k, l, num, w, h, place, pass;
	fpaprop_t	*prop = &fpa_props[p->prop];

	q = FellZone (p, at - 1.f, at + 1.f);
	if (!q || (place = FellPlace (prop)) < 0)
		return NULL;
	u = FellNew (place, p->tree, p->stem);
	if (!u)
	{
		fpa_props[place].name[0] = 0;
		return NULL;
	}
	num = FellThreads (p, q, at, threads, countof (threads), 1, &share);
	// which way it goes: from the wood that holds toward the deepest cut
	for (i = 0; i < num; i++)
		for (k = 0; k < 2; k++)
		{
			way[k] += threads[i].holds ? -(k ? threads[i].y : threads[i].x) : 0.f;
			gap[k] += threads[i].holds ? 1.f : 0.f;
		}
	for (k = 0; k < 2; k++)
		way[k] = way[k] / q_max (gap[k], 1.f) + mid[k];
	tall = hypotf (way[0], way[1]);
	if (tall > 0.05f)
	{
		way[0] /= tall;
		way[1] /= tall;
	}
	for (i = 0; i < num; i++)
		if (threads[i].holds)
		{
			float	d = (threads[i].x - mid[0]) * way[0] + (threads[i].y - mid[1]) * way[1];
			front += d;
			back += d * d;
		}
	front /= q_max (gap[0], 1.f);
	front = sqrtf (12.f * q_max (back / q_max (gap[0], 1.f) - front * front, 0.f)) / (2.f * r);		// how thick the strip that holds is that way, of the trunk's width
	for (i = 0; i < num; i++)
	{
		fellthread_t	*t = &threads[i];
		float	n = FellNoise (t->x * 1.9f / q_max (r * 0.15f, 0.5f), t->y * 1.9f / q_max (r * 0.15f, 0.5f), at), d = (t->x - mid[0]) * way[0] + (t->y - mid[1]) * way[1];
		if (!t->holds)
			t->down = t->up = 0.5f * (t->down + t->up);
		else
		{
			tall = r * (0.10f + 0.55f * front) * (n * n * 2.f - 0.35f);
			if (falls && front > 0.34f && d < (0.1f - front * 0.6f) * r)
				tall += r * 7.f * (front - 0.3f) * (0.75f + 0.5f * n);
			t->down = t->up = at + tall;
		}
		lo = q_min (lo, t->down);
		hi = q_max (hi, t->down);
	}
	q = FellZone (p, lo - 2.5f * q->h, hi + 2.5f * q->h);
	w = q->n[0];
	h = q->n[1];
	z = (float *) malloc (w * h * sizeof (float));
	for (i = 0; i < w * h; i++)
		z[i] = 1e6f;
	for (i = 0; i < num; i++)
		z[CLAMP (0, (int) floorf (threads[i].y / q->h + 0.5f) - q->o[1], h - 1) * w + CLAMP (0, (int) floorf (threads[i].x / q->h + 0.5f) - q->o[0], w - 1)] = threads[i].down;
	for (pass = 0; pass < q_max (w, h); pass++)
	{	// past the bark: as its neighbor
		static const int	to[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
		float	*was = (float *) malloc (w * h * sizeof (float));
		memcpy (was, z, w * h * sizeof (float));
		for (j = 0; j < h; j++)
			for (i = 0; i < w; i++)
				for (k = 0; k < 4 && z[j * w + i] > 1e5f; k++)
				{
					int		a = i + to[k][0], b = j + to[k][1];
					if (a >= 0 && b >= 0 && a < w && b < h)
						z[j * w + i] = was[b * w + a];
				}
		free (was);
	}
	other = FellZoneCopy (q);
	for (k = 0; k < q->n[2]; k++)
		for (j = 0; j < h; j++)
			for (i = 0; i < w; i++)
			{
				float	d = (z[j * w + i] > 1e5f ? at : z[j * w + i]) - (q->o[2] + k) * q->h;
				l = ZAT (q, i, j, k);
				if (fabsf (d) < 1.6f * q->h && q->carve[l] > 0.4f * q->h)
					q->torn[l] = other.torn[l] = 1;
				q->carve[l] = q_min (q->carve[l], 0.8f * d - q->grow);
				other.carve[l] = q_min (other.carve[l], -0.8f * d - q->grow);
			}
	// the upper takes what is above
	u->cutlow = true;
	p->askew = 0.f;
	u->cuttop = p->cuttop;
	u->hi = p->hi;
	u->lo = p->hi = at;
	p->cuttop = true;
	u->zone[u->numzones++] = other;
	memcpy (u->gone, p->gone, p->tree->numparts);
	VectorCopy (p->slope, u->slope);
	u->hill[0] = p->hill[0];
	u->hill[1] = p->hill[1];
	for (i = 0; i < FELL_PIECES; i++)		// the boughs above go with it
		if (fell[i].state && fell[i].mother == (int) (p - fell) + 1 && fell[i].m_at > at)
			fell[i].mother = (int) (u - fell) + 1;
	k = (int) (q - p->zone);
	for (i = k + 1; i < p->numzones; i++)
		u->zone[u->numzones++] = p->zone[i];
	p->numzones = k + 1;
	VectorCopy (p->org, u->org);
	memcpy (u->turn, p->turn, sizeof (u->turn));
	VectorCopy (p->vel, u->vel);
	VectorCopy (p->spin, u->spin);
	// what they stand on each other with
	u->thread = (fellthread_t *) malloc (num * sizeof (*threads));
	u->numthreads = num;
	memcpy (u->thread, threads, num * sizeof (*threads));
	free (u->floor.z);
	u->floor.h = q->h;
	u->floor.o[0] = q->o[0] * q->h;
	u->floor.o[1] = q->o[1] * q->h;
	u->floor.n[0] = w;
	u->floor.n[1] = h;
	u->floor.z = (float *) malloc (w * h * sizeof (float));
	for (i = 0; i < w * h; i++)
		u->floor.z[i] = -1e6f;
	for (i = 0; i < num; i++)
	{	// (its splinters don't lift it: as high as the wood round them on the average)
		fellthread_t	*t = &u->thread[i];
		t->foot = t->down;
		if (t->holds)
			t->up = t->down = at;
		u->floor.z[CLAMP (0, (int) floorf (t->y / q->h + 0.5f) - q->o[1], h - 1) * w + CLAMP (0, (int) floorf (t->x / q->h + 0.5f) - q->o[0], w - 1)] = t->down;
	}
	free (z);
	u->stump = (int) (p - fell);
	u->held = share;
	FellBody (p);
	FellBody (u);
	FellTrunk (p);
	FellTrunk (u);
	FellMesh (p);
	FellMesh (u);
	FellShow (p);
	FellShow (u);
	Con_DPrintf ("FPA: %s parts at %.1f, %.0f%% of it held, a strip %.0f%% thick; above %.0f kg, below %.0f; they part from %.1f to %.1f\n", p->tree->name, at, 100.f * share, 100.f * front, u->weight, p->weight, lo, hi);
	return u;
}

static void FellClear (fell_t *p)
{
	int		i;

	for (i = 0; i < FELL_PIECES; i++)		// what stood on it, falls
		if (fell[i].state >= FELL_HANGS && fell[i].stump == (int) (p - fell))
		{
			fell[i].stump = -1;
			fell[i].state = FELL_FREE;
			fell[i].calm = 0.0;
		}
	for (i = 0; i < p->numzones; i++)
		FellZoneFree (&p->zone[i]);
	free (p->thread);
	free (p->floor.z);
	free (p->gone);
	memset (p, 0, sizeof (*p));
}

static void FellBits (const fell_t *p, const vec3_t at, const vec3_t way, float speed, float spread, int chips, int fine, int dust, float bark, float ring);
static void FellGone (fell_t *p, qboolean chips)		// nothing is left of it, but chips
{
	fpaprop_t	*q = &fpa_props[p->prop];
	const float	up[3] = {0.f, 0.f, 1.f};
	float		at[3];
	int			i;

	if (chips)
	{
		FellToWorld (p->org, p->turn, p->mid, at);
		at[2] = q_max (at[2], FellGround (at[0], at[1]) + 1.5f);
		FellBits (p, at, up, 60.f, 45.f, CLAMP (3, (int) (p->weight * 5.f), 40), CLAMP (6, (int) (p->weight * 8.f), 60), 2, 0.35f, 0.f);
	}
	for (i = 0; i < FELL_PIECES; i++)
		if (fell[i].state && FellGrowsOn (&fell[i], p))
			fell[i].checked = -1.0;		// (all found before the first is cleared)
	for (i = 0; i < FELL_PIECES; i++)
		if (fell[i].state && fell[i].checked < 0.0)
			FellClear (&fell[i]);
	if (!p->mother)
	{
		FellMeshDrop (q->mesh);
		q->mesh = NULL;
		q->ent.model = NULL;
		q->name[0] = 0;
		q->fell = 0;
		q->trunk = q->trunkhigh = 0.f;
		q->moves = false;
		fpa_numposts = -1;
		FPA_PlantMoved ();
	}
	FellClear (p);
}

static float FellLong (const fell_t *p)
{
	const fellstem_t	*s = &p->tree->stem[p->stem];
	return q_min (p->hi, s->top) - q_max (p->lo, s->z0);
}

static float FellLeft (const fell_t *p)		// how much of its wood is still there
{
	const fellstem_t	*s = &p->tree->stem[p->stem];
	float	mid[2], z, r, all = 0.f, off = 0.f;
	int		i, l;

	for (z = q_max (p->lo, s->z0) + 0.5f; z < q_min (p->hi, s->top); z += 1.f)
	{
		r = FellMid (s, z, mid);
		all += (float) M_PI * r * r;
	}
	for (i = 0; i < p->numzones; i++)
	{
		const fellzone_t	*q = &p->zone[i];
		for (l = 0; l < q->n[0] * q->n[1] * q->n[2]; l++)
		{
			z = (q->o[2] + l / (q->n[0] * q->n[1])) * q->h;
			off += z > p->lo && z < p->hi && q->outer[l] < 0.f && q->carve[l] + q->grow < 0.f ? q->h * q->h * q->h : 0.f;
		}
	}
	return 1.f - off / q_max (all, 0.1f);
}

// what rests on it or leans on it, or it on them, may move now
static void FellWake (const fell_t *p)
{
	float	a[3], b[3], c[3], d[3], ra, rb, rc, rd;
	int		i, j, k;

	if (p->mother || !FellStemLine (p->prop, a, b, &ra, &rb))
		return;
	for (i = 0; i < FELL_PIECES; i++)
	{
		fell_t	*o = &fell[i];
		if (o == p || o->state != FELL_LIES || !FellStemLine (o->prop, c, d, &rc, &rd))
			continue;
		for (j = 0; j <= 10; j++)
		{	// the nearest of its line to each of ten places on this one's
			float	x[3], u[3], w[3], s;
			for (k = 0; k < 3; k++)
			{
				x[k] = a[k] + (b[k] - a[k]) * j * 0.1f;
				u[k] = d[k] - c[k];
				w[k] = x[k] - c[k];
			}
			s = CLAMP (0.f, DotProduct (w, u) / q_max (DotProduct (u, u), 1e-3f), 1.f);
			VectorMA (w, -s, u, w);
			if (VectorLength (w) > ra + (rb - ra) * j * 0.1f + rc + (rd - rc) * s + 6.f)
				continue;
			o->state = FELL_FREE;
			o->calm = 0.0;
			o->squashed = false;
			FellMoves (o, true);
			break;
		}
	}
}

/*
=============
What it strikes
=============
*/
static qboolean FellStemLine (int i, float *a, float *b, float *ra, float *rb)	// a prop's trunk as a line, and how thick at its ends
{
	const fpaprop_t	*q = &fpa_props[i];
	float			mid[3];

	if (q->up || !q->name[0])
		return false;
	if (q->fell)
	{
		const fell_t		*p = &fell[q->fell - 1];
		const fellstem_t	*s = &p->tree->stem[p->stem];
		mid[2] = q_max (p->lo, s->z0);
		*ra = FellMid (s, mid[2] + 1.f, mid);
		if (p->cutlow)			// (its ends are round, so two that lie end to end don't push)
			mid[2] = q_min (mid[2] + *ra, 0.5f * (mid[2] + q_min (p->hi, s->top)));
		FellMid (s, mid[2], mid);
		FellToWorld (p->org, (float (*)[3]) p->turn, mid, a);
		mid[2] = q_min (p->hi, s->top);
		*rb = FellMid (s, mid[2] - 1.f, mid);
		if (p->cuttop)
			mid[2] = q_max (mid[2] - *rb, 0.5f * (mid[2] + q_max (p->lo, s->z0)));
		FellMid (s, mid[2], mid);
		FellToWorld (p->org, (float (*)[3]) p->turn, mid, b);
		return true;
	}
	if (!q->ent.model || !q->trunk)
		return false;
	a[0] = b[0] = q->origin[0];
	a[1] = b[1] = q->origin[1];
	a[2] = q->z;
	*rb = q->ent.model->maxs[2] * (q->size ? q->size / (float) ENTSCALE_DEFAULT : 1.f);
	b[2] = q->z + *rb * 0.9f;
	*ra = i < fpa_numown ? q->trunk / 0.75f : CLAMP (3.f, *rb * 0.022f, 11.f);
	*rb = *ra * 0.2f;
	return true;
}

static fell_t *FellBegun (int prop, int stem)		// a tree as pieces: one for each of its stems
{
	fpaprop_t			*q = &fpa_props[prop];
	const felltree_t	*t;
	fell_t				*p, *first = NULL;
	int					i, place;
	float				c = cosf (DEG2RAD (q->yaw)), s = sinf (DEG2RAD (q->yaw));
	vec3_t				hill;

	if (q->fell)
		return &fell[q->fell - 1];
	if (!(t = FellTree (q->name, q->size)))
		return NULL;
	if (prop >= fpa_numown)
	{	// one of the wide land's: from now on it is the map's own
		if ((prop = FellPlace (q)) < 0)
			return NULL;
		FPA_WoodTake (q->origin[0], q->origin[1]);
		q->name[0] = 0;
		q->ent.model = NULL;
		q = &fpa_props[prop];
		FPA_PlantMoved ();
	}
	for (i = 0; i < t->numstems; i++)
	{
		place = i ? FellPlace (q) : prop;
		if (place < 0 || !(p = FellNew (place, t, i)))
			break;
		p->rooted = true;
		VectorSet (p->org, q->origin[0], q->origin[1], q->z);
		p->turn[0][0] = p->turn[1][1] = c;
		p->turn[1][0] = s;
		p->turn[0][1] = -s;
		p->turn[2][2] = 1.f;
		if (q->lean[0] || q->lean[1])
		{	// as it settled when it was dug round
			vec3_t	a = {-q->lean[1], q->lean[0], 0.f};
			float	l = VectorNormalize (a), k;
			int		j;
			for (j = 0; j < 3; j++)
			{
				vec3_t	v = {p->turn[0][j], p->turn[1][j], p->turn[2][j]}, x;
				k = DotProduct (a, v) * (1.f - cosf (DEG2RAD (l)));
				CrossProduct (a, v, x);
				p->turn[0][j] = v[0] * cosf (DEG2RAD (l)) + x[0] * sinf (DEG2RAD (l)) + a[0] * k;
				p->turn[1][j] = v[1] * cosf (DEG2RAD (l)) + x[1] * sinf (DEG2RAD (l)) + a[1] * k;
				p->turn[2][j] = v[2] * cosf (DEG2RAD (l)) + x[2] * sinf (DEG2RAD (l)) + a[2] * k;
			}
		}
		FellSlope (p->org[0], p->org[1], p->slope);
		VectorSet (hill, -0.15f * CLAMP (-0.7f, p->slope[0], 0.7f), -0.15f * CLAMP (-0.7f, p->slope[1], 0.7f), 0.f);
		FellTurnBack (p->turn, hill, hill);
		p->hill[0] = hill[0];
		p->hill[1] = hill[1];
		FellBody (p);
		FellTrunk (p);
		FellMesh (p);
		FellShow (p);
		if (i == stem)
			first = p;
	}
	q->size = 0;		// (its own mesh is as large as it is)
	return first;
}

static float FellNearRay (const float *o, const float *d, const float *a, const float *b, float *t)		// how near a look passes to an edge, and where along it
{
	vec3_t	u, w;
	float	bb, cc, s, den;

	VectorSubtract (b, a, u);
	VectorSubtract (a, o, w);
	bb = DotProduct (d, u);
	cc = DotProduct (u, u);
	den = cc - bb * bb;
	s = den > 1e-5f ? CLAMP (0.f, (bb * DotProduct (d, w) - DotProduct (u, w)) / den, 1.f) : 0.f;
	VectorMA (w, s, u, w);
	*t = DotProduct (w, d);
	VectorMA (w, -*t, d, w);
	return VectorLength (w);
}

/*
=============
FellLimb

A bough that is struck becomes a piece that grows on the one it grew on: a small tree of its own, read from the
same triangles turned so that it stands upright, so all that goes for a trunk goes for it. It is drawn with the
piece it grows on, and moves with it, till it is cut through. NULL: too small for that.
=============
*/
static fell_t *FellLimb (fell_t *p, int part)
{
	const felltree_t	*t = p->tree;
	felltree_t	*l;
	fell_t		*c;
	int			i, j, k, n, m, *map, was = fpa_props[p->prop].fell;
	float		(*at)[3], best = 1e9f, len = 0.f, d, tip[3] = {0.f, 0.f, 0.f}, from[3] = {0.f, 0.f, 0.f}, mid[4] = {0.f}, turn[3][3];
	vec3_t		x, y, z;

	map = (int *) malloc (t->numparts * sizeof (int));
	for (i = n = 0; i < t->numparts; i++)
	{	// all that hangs on it
		map[i] = -1;
		if (p->gone[i] || t->part[i].trunk)
			continue;
		for (j = i, k = 0; j >= 0 && j != part && k < 16; k++)
			j = t->part[j].on;
		if (j == part)
			map[i] = n++;
	}
	at = (float (*)[3]) malloc (t->numtris * 3 * sizeof (*at));
	for (i = m = 0; i < t->numtris; i++)
		for (j = 0; j < 3; j++)
		{
			VectorCopy (t->tri[i].p[j], at[i * 3 + j]);
			if (map[t->tri[i].part] >= 0)
			{
				FellBent (p, at[i * 3 + j]);
				m += !j;
			}
		}
	// where it grows
	for (i = 0; i < t->numtris * 3; i++)
	{
		if (t->tri[i / 3].part != part)
			continue;
		for (k = 0; k < t->numtris; k++)
			for (j = 0; j < 3 && t->tri[k].part == t->part[part].on; j++)
			{
				float	s;
				VectorSubtract (t->tri[k].p[(j + 1) % 3], t->tri[k].p[j], x);
				VectorSubtract (t->tri[i / 3].p[i % 3], t->tri[k].p[j], y);
				s = CLAMP (0.f, DotProduct (x, y) / q_max (DotProduct (x, x), 1e-4f), 1.f);
				VectorMA (y, -s, x, y);
				if ((d = DotProduct (y, y)) < best)
				{
					best = d;
					VectorCopy (at[i], from);
				}
			}
	}
	for (i = 0; i < t->numtris * 3 && best < 1e9f; i++)
		if (t->tri[i / 3].part == part)
		{
			VectorSubtract (at[i], from, x);
			if ((d = VectorLength (x)) > len)
			{
				len = d;
				VectorCopy (at[i], tip);
			}
		}
	VectorSubtract (tip, from, z);
	VectorNormalize (z);
	for (i = 0; i < t->numtris * 3; i++)
	{	// its foot's middle
		if (t->tri[i / 3].part != part)
			continue;
		VectorSubtract (at[i], from, x);
		if (DotProduct (x, z) > 0.12f * len)
			continue;
		VectorAdd (mid, at[i], mid);
		mid[3] += 1.f;
	}
	if (len < 4.f || mid[3] < 1.f || !(l = (felltree_t *) calloc (1, sizeof (*l))))
	{
		free (map);
		free (at);
		return NULL;
	}
	VectorScale (mid, 1.f / mid[3], mid);
	VectorSubtract (mid, from, x);
	VectorMA (mid, -DotProduct (x, z), z, from);
	VectorSet (x, fabsf (z[0]) < 0.7f, fabsf (z[0]) >= 0.7f, 0.f);
	CrossProduct (z, x, y);
	VectorNormalize (y);
	CrossProduct (y, z, x);
	for (i = 0; i < 3; i++)
	{
		turn[i][0] = x[i];
		turn[i][1] = y[i];
		turn[i][2] = z[i];
	}
	q_strlcpy (l->name, t->name, sizeof (l->name));
	l->size = t->size;
	l->kind = t->kind;
	l->numstems = 1;
	l->numparts = n;
	l->numtris = m;
	l->part = (fellpart_t *) calloc (n, sizeof (*l->part));		// (kept till the game ends: the light's thread may read it, and it is small)
	l->tri = (felltri_t *) malloc (m * sizeof (*l->tri));
	for (i = m = 0; i < t->numtris; i++)
	{
		felltri_t	*q = &l->tri[m];
		if (map[t->tri[i].part] < 0)
			continue;
		m++;
		*q = t->tri[i];
		q->part = map[q->part];
		for (j = 0; j < 3; j++)
		{
			FellToModel (from, turn, at[i * 3 + j], q->p[j]);
			FellTurnBack (turn, q->n[j], q->n[j]);
			l->high = q_max (l->high, q->p[j][2]);
		}
	}
	for (i = 0; i < t->numparts; i++)
	{
		fellpart_t	*q = &l->part[q_max (map[i], 0)];
		if (map[i] < 0)
			continue;
		*q = t->part[i];
		q->stem = 0;
		q->on = i == part ? -1 : map[q->on];
		q->trunk = i == part;
		FellTip (l, map[i]);
	}
	for (i = 0; i < n; i++)
	{	// how far out on it: the nearest of its triangles
		if (l->part[i].on != map[part])
			continue;
		for (best = 1e9f, j = 0; j < l->numtris * 3; j++)
			for (k = 0; k < l->numtris * 3 && l->tri[j / 3].part == i; k++)
			{
				if (l->tri[k / 3].part != map[part])
					continue;
				VectorSubtract (l->tri[j / 3].p[j % 3], l->tri[k / 3].p[k % 3], x);
				if ((d = DotProduct (x, x)) < best)
				{
					best = d;
					l->part[i].at = l->tri[k / 3].p[k % 3][2];
				}
			}
	}
	for (i = 0; i < n; i++)
	{
		for (j = i, k = 0; l->part[j].on >= 0 && l->part[j].on != map[part] && k < 16; k++)
			j = l->part[j].on;
		l->part[i].at = l->part[j].at;
	}
	free (at);
	FellStems (l);
	c = FellNew (p->prop, l, 0);
	fpa_props[p->prop].fell = was;
	if (c)
	{
		for (i = 0; i < t->numparts; i++)
			if (map[i] >= 0)
				p->gone[i] = 1;
		c->rooted = true;
		c->mother = (int) (p - fell) + 1;
		VectorCopy (from, c->m_org);
		memcpy (c->m_turn, turn, sizeof (turn));
		c->m_at = t->part[part].at;
		c->squashed = p->squashed;
		FellFollow (p);
		FellBody (c);
		Con_DPrintf ("FPA: a bough of %s: %d parts, %.0f long, %.1f kg\n", t->name, n, len, c->weight);
	}
	free (map);
	return c;
}

static void FellTears (fell_t *p, float area, const vec3_t at);
static void FellGo (fell_t *p, float at)		// the trunk gives way there
{
	fell_t	*u;

	fell_busy = (int) (p - fell);
	u = FellPart (p, at, p->rooted);
	fell_busy = -1;
	if (!u)
		return;
	if (p->mother)
	{	// cut off, it no longer weighs on what it grew on
		fell_t	*m = &fell[p->mother - 1];
		int		i;
		for (i = 0; i < m->tree->numparts; i++)
			if (m->gone[i] == 1 && m->tree->part[i].at == p->m_at)
				m->gone[i] = 2;
		FellBody (m);
	}
	if (p->rooted)
	{
		u->state = FELL_HANGS;
		u->gust = p->gust;
		u->blows = p->gust > 0.f ? sv.qcvm.time + 4.0 : 0.0;
		VectorCopy (p->push, u->push);
		VectorCopy (p->pushat, u->pushat);
		u->pushes = p->pushes;
	}
	else
	{	// a log off a trunk that lies, or hangs yet
		u->state = FELL_FREE;
		if (p->state != FELL_HANGS)
			p->state = FELL_FREE;
		u->stump = -1;
		u->numthreads = 0;
		u->calm = p->calm = 0.0;
		p->squashed = u->squashed = false;
		p->looked = u->looked = 0.0;
		FellMoves (p, true);
		FellMoves (u, true);
	}
	p->pushes = 0.f;
	FellWake (p);
	FellWake (u);
	if (FellLong (u) < 2.5f || u->weight < 0.1f)
		FellGone (u, true);
	if (!p->rooted && (FellLong (p) < 2.5f || p->weight < 0.1f))
		FellGone (p, true);
}

// a trunk is struck from the side: it bends, and if that is more than it bears it snaps, where that is most
static void FellStruck (int prop, const float *at, const float *f)
{
	fpaprop_t			*q = &fpa_props[prop];
	fell_t				*p = q->fell ? &fell[q->fell - 1] : NULL;
	const felltree_t	*t = p ? p->tree : q->name[0] ? FellTree (q->name, q->size) : NULL;
	float				h = at[2] - q->z, side = hypotf (f[0], f[1]), z, r, mid[2], worst = 0.f, where = 0.f, bears;

	if (!t || prop >= fpa_numown || (p && p->state != FELL_STANDS))
		return;
	for (z = 4.f; z < h; z += 3.f)
	{
		if (p && z > p->hi - 2.f)
			break;
		r = q_max (FellMid (&t->stem[p ? p->stem : 0], z, mid), 0.1f);
		bears = 0.7854f * r * r * r * t->kind->strong * FELL_MPA * 0.6f;
		if (side * (h - z) / bears > worst)
		{
			worst = side * (h - z) / bears;
			where = z;
		}
	}
	if (worst < 1.f || !(p = FellBegun (prop, 0)))
		return;
	Con_DPrintf ("FPA: %s is struck %.0f up and snaps at %.0f\n", t->name, h, where);
	FellGo (p, where);
}

static void FellStrikes (fell_t *p, fellpush_t *b, float dt, qboolean often)
{
	const float	stiff = 230.f;
	float		k0 = p->weight * stiff * stiff * 0.12f, damp = p->weight * stiff * 0.10f, a[3], c[3], ra, rb;
	int			i, k;
	vec3_t		down = {p->slope[0], p->slope[1], -1.f};
	float		low;

	FellTurnBack (p->turn, down, down);
	low = hypotf (down[0], down[1]) > 0.3f ? atan2f (down[1], down[0]) : 0.f;
	for (i = 0; i < p->numpoints; i++)
	{
		float	w[3], v[3], n[3], f[3], deep = 0.f, fn, vn, speed, z, k1, damp1;
		if (p->point[i].spent)
			continue;
		if (!p->point[i].crown)
		{	// it is round: one of a ring's is always undermost, so it rolls
			p->point[i].p[0] = p->point[i].ring[0] + cosf (low + p->point[i].ring[2]) * p->point[i].r;
			p->point[i].p[1] = p->point[i].ring[1] + sinf (low + p->point[i].ring[2]) * p->point[i].r;
		}
		FellToWorld (p->org, p->turn, p->point[i].p, w);
		z = FellGround (w[0], w[1]);
		if (z > -1e5f && w[2] < z)
		{
			float	s[2] = {0.f, 0.f};
			if (FPA_LandZ (w[0], w[1]) > -1e5f)
				FellSlope (w[0], w[1], s);
			else
				memcpy (s, p->slope, sizeof (s));
			VectorSet (n, -s[0], -s[1], 1.f);
			VectorNormalize (n);
			deep = (z - w[2]) * n[2];
		}
		if (sv.worldmodel)
		{	// the house and what else the map is built of
			mleaf_t	*leaf = p->point[i].was ? Mod_PointInLeaf (w, sv.worldmodel) : NULL;
			if (!p->point[i].was)
			{
				if (Mod_PointInLeaf (w, sv.worldmodel)->contents != CONTENTS_SOLID)
				{
					VectorCopy (w, p->point[i].last);
					p->point[i].was = true;
				}
			}
			else if (leaf->contents != CONTENTS_SOLID)
				VectorCopy (w, p->point[i].last);
			else
			{
				trace_t	trace;
				memset (&trace, 0, sizeof (trace));
				trace.fraction = 1.f;
				trace.allsolid = true;
				VectorCopy (w, trace.endpos);
				SV_RecursiveHullCheck (&sv.worldmodel->hulls[0], sv.worldmodel->hulls[0].firstclipnode, 0.f, 1.f, p->point[i].last, w, &trace);
				if (trace.fraction < 1.f && !trace.startsolid)
				{
					vec3_t	d;
					float	by;
					VectorSubtract (trace.endpos, w, d);
					by = DotProduct (d, trace.plane.normal);
					if (by > deep)
					{
						deep = q_min (by, 12.f);
						VectorCopy (trace.plane.normal, n);
					}
				}
			}
		}
		if (deep <= 0.f)
			continue;
		FellSpeed (p, b, w, v);
		vn = DotProduct (v, n);
		fn = FellWeighs (p, b, w, n) / p->weight;
		k1 = k0 * fn;
		damp1 = damp * fn;
		if (vn < -45.f)
		{
			if (z > -1e5f && w[2] < z && sv.qcvm.time - p->point[i].hit > 0.4)
				FPA_GroundDust (w, q_min (1.f, -vn / 260.f) * q_min (1.f, sqrtf (p->weight / 150.f)) * (p->point[i].crown ? 0.4f : 1.f), p->point[i].crown ? 6.f : p->point[i].r);
			p->point[i].hit = sv.qcvm.time;
		}
		if (p->point[i].crown)
		{	// a bough bends, then it breaks
			fn = q_min (0.02f * k1, p->point[i].bears * 0.12f) * deep - 0.25f * damp1 * q_min (vn, 0.f) * 0.3f;
			if (fn > p->point[i].bears || deep > 26.f)
			{
				p->point[i].spent = true;
				continue;
			}
		}
		else
			fn = vn > 50.f ? 0.f : k1 * q_min (deep, 5.f) - damp1 * vn;		// (pushed out, not shot out)
		if (fn <= 0.f)
			continue;
		VectorMA (v, -vn, n, v);
		speed = VectorLength (v);
		for (k = 0; k < 3; k++)
			f[k] = n[k] * fn - v[k] * q_min (0.55f * fn / q_max (speed, 5.f), 0.1f * k1 / k0 * p->weight / dt);		// (rubbing stops it, never throws it back)
		FellPush (b, w, f);
	}
	if (!often || !FellStemLine (p->prop, a, c, &ra, &rb))
		return;
	for (i = 0; i < p->numnear; i++)
	{	// the other trees, trunk against trunk, each a line with a thickness
		float	e[3], g[3], u[3], v[3], w[3], n[3], f[3], sa, sb, t, d11, d12, d22, r1, r2, d, fn, den;
		int		o = p->near_[i];
		fell_t	*other;
		if (!FellStemLine (o, e, g, &sa, &sb) || (fpa_props[o].fell && (fpa_props[o].fell - 1 == p->stump || fell[fpa_props[o].fell - 1].stump == (int) (p - fell)
			|| (p->stump >= 0 && fell[fpa_props[o].fell - 1].rooted && !memcmp (fell[fpa_props[o].fell - 1].org, fell[p->stump].org, sizeof (p->org))))))	// (its own, which it stands on, or which stands on it; other stems of the same root)
			continue;
		VectorSubtract (c, a, u);
		VectorSubtract (g, e, v);
		VectorSubtract (a, e, w);
		d11 = DotProduct (u, u);
		d12 = DotProduct (u, v);
		d22 = DotProduct (v, v);
		den = d11 * d22 - d12 * d12;
		t = den > 1e-3f * d11 * d22 ? CLAMP (0.f, (d12 * DotProduct (v, w) - d22 * DotProduct (u, w)) / den, 1.f) : 0.5f;
		d = CLAMP (0.f, (d12 * t + DotProduct (v, w)) / q_max (d22, 1e-3f), 1.f);
		t = CLAMP (0.f, (d12 * d - DotProduct (u, w)) / q_max (d11, 1e-3f), 1.f);
		for (k = 0; k < 3; k++)
		{
			w[k] = a[k] + u[k] * t;
			n[k] = w[k] - (e[k] + v[k] * d);
		}
		r1 = ra + (rb - ra) * t;
		r2 = sa + (sb - sa) * d;
		other = fpa_props[o].fell ? &fell[fpa_props[o].fell - 1] : NULL;
		{	// through its crown it goes as through brush
			float	s = VectorLength (n), reach = 0.13f * sqrtf (d22);
			if (s > r1 + r2 && s < reach && (!other || !other->cuttop) && d > 0.25f)
			{
				FellSpeed (p, b, w, f);
				VectorScale (f, -0.8f * p->weight * q_min (1.f, sa * sa / (ra * ra)), f);
				FellPush (b, w, f);
			}
			if (s >= r1 + r2)
				continue;
		}
		d = r1 + r2 - VectorNormalize (n);
		FellSpeed (p, b, w, v);
		if (other && (other->state == FELL_FREE || other->state == FELL_HANGS))
		{
			fellpush_t	x;
			FellBegin (other, &x);
			FellSpeed (other, &x, w, f);
			VectorSubtract (v, f, v);
		}
		if (DotProduct (v, n) > 50.f)
			continue;
		fn = FellWeighs (p, b, w, n);
		if (other && !other->rooted)
			fn = fn * other->weight * 0.3f / (fn + other->weight * 0.3f);		// (what is light gives way, whatever lands on it)
		fn = fn / p->weight * 3.f * (k0 * q_min (d, 5.f) - damp * DotProduct (v, n));
		if (fn <= 0.f)
			continue;
		VectorMA (v, -DotProduct (v, n), n, v);
		for (k = 0; k < 3; k++)
			f[k] = n[k] * fn - v[k] * 0.4f * fn / q_max (VectorLength (v), 5.f);
		FellPush (b, w, f);
		VectorInverse (f);
		if (other && (other->state == FELL_FREE || other->state == FELL_HANGS))
		{	// it goes too: the blow on it for the same time
			fellpush_t	x;
			FellBegin (other, &x);
			VectorSubtract (w, x.mid, v);
			CrossProduct (v, f, g);
			VectorMA (other->vel, dt / other->weight, f, other->vel);
			VectorMA (other->spin, dt, g, other->spin);
		}
		else if (other && other->state == FELL_LIES)
		{
			if (fn > 3.f * other->weight * FELL_GRAVITY)
			{
				other->state = FELL_FREE;
				other->calm = 0.0;
				other->squashed = false;
				FellMoves (other, true);
			}
		}
		else
			FellStruck (o, w, f);
	}
}

static void FellNear (fell_t *p)
{
	float	a[3], b[3], ra, rb, reach;
	int		i;

	p->numnear = 0;
	p->looked = sv.qcvm.time;
	reach = q_min (p->hi, p->tree->high) + 60.f;
	for (i = 0; i < fpa_numprops && p->numnear < (int) countof (p->near_); i++)
	{
		if (i == p->prop || fabsf (fpa_props[i].origin[0] - p->org[0]) + fabsf (fpa_props[i].origin[1] - p->org[1]) > 1.42f * (reach + 420.f) || !FellStemLine (i, a, b, &ra, &rb))
			continue;
		if (hypotf (a[0] - p->org[0], a[1] - p->org[1]) < reach || hypotf (b[0] - p->org[0], b[1] - p->org[1]) < reach)
			p->near_[p->numnear++] = i;
	}
}

// whoever stands in its way is thrown aside. (Being hurt by it comes with the damage: the user, 2026-12-27)
static void FellMeets (fell_t *p, edict_t *ent)
{
	const fellstem_t	*s = &p->tree->stem[p->stem];
	float		x[3], mid[2], r, a, d[3], v[3], at[3];
	fellpush_t	b;
	int			i;

	for (i = 0; i < 3; i++)
	{	// his feet, his middle, his head
		VectorCopy (ent->v.origin, at);
		at[2] += -20.f + 24.f * i;
		FellToModel (p->org, p->turn, at, x);
		if (x[2] < q_max (p->lo, s->z0) || x[2] > q_min (p->hi, s->top))
			continue;
		r = FellMid (s, x[2], mid) + 12.f;
		a = hypotf (x[0] - mid[0], x[1] - mid[1]);
		if (a > r)
			continue;
		FellBegin (p, &b);
		FellSpeed (p, &b, at, v);
		d[0] = (x[0] - mid[0]) / q_max (a, 0.1f);
		d[1] = (x[1] - mid[1]) / q_max (a, 0.1f);
		d[2] = 0.f;
		FellTurn (p->turn, d, d);
		if (VectorLength (v) < 25.f)
			continue;
		Con_DPrintf ("FPA: %s strikes the player at %.1f m/s, %.0f kg\n", p->tree->name, VectorLength (v) / 28.f, p->weight);
		for (a = 0.f, i = 0; i < 2; i++)
			ent->v.velocity[i] += CLAMP (-260.f, d[i] * 180.f + v[i] * 0.6f, 260.f);
		return;
	}
}

static void FellMove (fell_t *p, float frame, edict_t *ent)
{
	qboolean	hangs = p->state == FELL_HANGS;
	float		dt = hangs ? 1.f / 2400.f : 1.f / 1200.f, gust = 1.f, lean;
	fellpush_t	b;
	int			i, k, n;
	float		held = 0.f, thick, steep;

	frame = q_min (frame, 0.05f);
	n = q_max (1, (int) ceilf (frame / dt));
	dt = frame / n;
	if (sv.qcvm.time - p->looked > 0.5 || p->looked > sv.qcvm.time)
		FellNear (p);
	gust = 0.7f + 0.9f * FellNoise ((float) sv.qcvm.time * 0.6f, 3.f, 1.f);
	if (sv.qcvm.time < p->blows)
		gust = q_max (gust, p->gust);
	{
		float	at[3], mid[2];
		FellToWorld (p->org, p->turn, p->mid, at);
		FellSlope (at[0], at[1], p->slope);
		steep = hypotf (p->slope[0], p->slope[1]);
		thick = FellMid (&p->tree->stem[p->stem], p->mid[2], mid);
	}
	if (hangs || p->calm > 0.f)
	{
		FellBegin (p, &b);
		p->from = b.mid[2];
	}
	for (i = 0; i < p->numthreads; i++)
		if (p->thread[i].holds)
			held += p->thread[i].area;
	for (i = 0; i < n; i++)
	{
		FellBegin (p, &b);
		FellWind (p, &b, gust);
		p->pushes -= dt;
		if (p->stump >= 0)
		{
			fell_t	*q = &fell[p->stump];
			int		left = FellHold (p, &b, q->org, q->turn, 600.f, dt);
			if (hangs && !left)
			{
				Con_DPrintf ("FPA: %s is off its stump, leaning %.0f degrees\n", p->tree->name, RAD2DEG (acosf (CLAMP (-1.f, p->turn[2][2], 1.f))));
				p->state = FELL_FREE;
				hangs = false;
			}
			if (!hangs && !(i & 31))
			{	// clear of it: from now on it is a thing like others
				float	mid[3], r;
				vec3_t	w;
				mid[2] = p->lo;
				r = FellMid (&p->tree->stem[p->stem], p->lo, mid);
				FellToWorld (p->org, p->turn, mid, w);
				FellToModel (q->org, q->turn, w, w);
				if (hypotf (w[0] - mid[0], w[1] - mid[1]) > 2.4f * r || w[2] > q->hi + 2.f * r)
					p->stump = -1;
			}
		}
		FellStrikes (p, &b, dt, !(i & 1));
		if (p->numpoints && b.f[2] > -FELL_GRAVITY * p->weight * 0.5f)
		{	// what rolls comes to rest: the turf gives under it, about a tenth of its weight. On a slope steeper than that it goes on
			float	l = VectorLength (p->spin), lose = 0.10f * p->weight * FELL_GRAVITY * thick * dt;
			VectorScale (p->spin, 1.f - (VectorLength (p->vel) < 10.f && !hangs && p->stump < 0 ? 0.6f + 4.4f * CLAMP (0.f, 1.5f - steep / 0.10f, 1.f) : 0.6f) * dt, p->spin);
			if (!hangs && p->stump < 0)
				VectorScale (p->spin, q_max (0.f, 1.f - lose / q_max (l, 1e-3f)), p->spin);
		}
		FellEnd (p, &b, dt);
	}
	for (i = 0; i < p->numthreads; i++)
		if (p->thread[i].holds)
			held -= p->thread[i].area;
	if (held > 0.f)
	{
		float	x[3] = {0.f, 0.f, 0.f};
		vec3_t	at;
		for (i = 0, k = rand () % q_max (p->numthreads, 1); i < p->numthreads && p->thread[(k + i) % p->numthreads].holds; i++)
			;
		k = (k + i) % q_max (p->numthreads, 1);
		FellMid (&p->tree->stem[p->stem], p->thread[k].up, x);
		x[2] = p->thread[k].up;
		FellToWorld (p->org, p->turn, x, at);
		FellTears (p, held, at);
	}
	FellSquare (p);
	FellBegin (p, &b);
	FellShow (p);
	lean = p->turn[2][2];
	FellMoves (p, p->state != FELL_HANGS || lean < 0.9995f);
	FellMeets (p, ent);
	if (VectorLength (p->vel) > 5.f || VectorLength (b.w) * 28.f > 2.f || p->org[2] < -4000.f)
		p->calm = 0.0;
	else
		p->calm += frame;
	if (p->calm > 0.4 && p->nudged < 30 && (p->stump >= 0 ? p->turn[2][2] > 0.6f && !fell[p->stump].cutlow : p->turn[2][2] > 0.96f && FellLong (p) > 8.f * thick))
	{	// cut through, or all but, it doesn't stand on its stump like a post: what still holds parts, and it goes the way it is heaviest
		float	all = 0.f, still = 0.f, mid[3], w[3], c[3], l;
		for (i = 0; i < p->numthreads; i++)
		{
			all += p->thread[i].area;
			still += p->thread[i].holds ? p->thread[i].area : 0.f;
		}
		mid[2] = p->lo;
		l = FellMid (&p->tree->stem[p->stem], p->lo, mid);
		if (still < 0.12f * all && p->mid[2] - p->lo > 3.f * l)
		{
			for (i = 0; i < p->numthreads; i++)
				p->thread[i].holds = false;
			FellToWorld (p->org, p->turn, mid, w);
			FellToWorld (p->org, p->turn, p->mid, c);
			w[0] = c[0] - w[0] + FPA_Rand (-1.f, 1.f);
			w[1] = c[1] - w[1] + FPA_Rand (-1.f, 1.f);
			w[2] = 0.f;
			VectorNormalize (w);
			p->nudged++;
			VectorScale (w, (0.06f + 0.02f * p->nudged) * FELL_GRAVITY * p->weight, p->push);
			VectorCopy (c, p->pushat);
			p->pushes = 0.6f;
			p->calm = 0.0;
			return;
		}
	}
	if (p->calm > 0.7)
	{
		VectorCopy (vec3_origin, p->vel);
		VectorCopy (vec3_origin, p->spin);
		if (p->state == FELL_HANGS)
		{	// it holds after all, till the next stroke or gust
			if (p->calm > 0.7 + frame * 1.5f)
				return;
			Con_DPrintf ("FPA: %s hangs on, leaning %.1f degrees\n", p->tree->name, RAD2DEG (acosf (CLAMP (-1.f, lean, 1.f))));
			return;
		}
		p->state = FELL_LIES;
		p->squashed = true;
		p->stump = -1;
		p->numthreads = 0;
		free (p->thread);
		p->thread = NULL;
		p->ground = 0.f;
		FellMesh (p);
		FellMoves (p, false);
		Con_DPrintf ("FPA: %s lies at %.0f %.0f %.0f, leaning %.0f degrees toward %.0f\n", p->tree->name, p->org[0], p->org[1], p->org[2], RAD2DEG (acosf (CLAMP (-1.f, lean, 1.f))), RAD2DEG (atan2f (p->turn[1][2], p->turn[0][2])));
	}
}

// how high the lying trunks near a place are, for feet (FPA_StoneZ)
float FPA_FellZ (float x, float y)
{
	float	best = FPA_NOSTONE;
	int		i;

	for (i = 0; i < FELL_PIECES; i++)
	{
		const fell_t	*p = &fell[i];
		float	a[3], b[3], ra, rb, t, d, r, z;
		if (p->state != FELL_LIES || fabsf (p->org[0] - x) + fabsf (p->org[1] - y) > 700.f || !FellStemLine (p->prop, a, b, &ra, &rb))
			continue;
		r = (b[0] - a[0]) * (b[0] - a[0]) + (b[1] - a[1]) * (b[1] - a[1]);
		t = CLAMP (0.f, ((x - a[0]) * (b[0] - a[0]) + (y - a[1]) * (b[1] - a[1])) / q_max (r, 1e-3f), 1.f);
		r = ra + (rb - ra) * t;
		d = hypotf (x - a[0] - (b[0] - a[0]) * t, y - a[1] - (b[1] - a[1]) * t);
		if (d >= r || r < 0.8f)
			continue;
		z = a[2] + (b[2] - a[2]) * t;
		if (z - r - FellGround (x, y) > 34.f)
			continue;		// one goes under it
		best = q_max (best, z + sqrtf (r * r - d * d));
	}
	return best;
}

/*
=============
Chips, sawdust and dust

Green wood under an axe comes off in chips, with a little fine stuff and hardly any dust; dust is a saw's.
Fibers that tear throw splinters and fine wood, more the more wood tears at once. They fly, strike and lie as thrown
earth does, and lie long.
=============
*/
#define RND()	(rand () / (float) RAND_MAX)
static void FellBits (const fell_t *p, const vec3_t at, const vec3_t way, float speed, float spread, int chips, int fine, int dust, float bark, float ring)		// from at, or from anywhere round a trunk so wide
{
	static const byte	dry[4] = {255, 0, 0, 0}, pale[3][2] = {{43, 59}, {44, 60}, {41, 57}};
	const byte	*c = pale[p->tree->kind->skin];
	float		open = FPA_SkyOver (at);
	int			i, k;

	for (i = 0; i < chips + fine + dust; i++)
	{
		vec3_t		vel, from;
		particle_t	*b;
		float		turn = 2.f * (float) M_PI * RND ();
		float		s = speed * (i < chips ? 0.6f + 0.8f * RND () : i < chips + fine ? 0.3f + 0.9f * RND () : 0.25f + 0.3f * RND ());
		for (k = 0; k < 3; k++)
			vel[k] = way[k] * s + (RND () + RND () - 1.f) * spread * (i < chips + fine ? 1.f : 0.4f);
		VectorMA (at, ring > 0.f ? 0.f : 2.5f, way, from);		// (clear of the trunk, or it is taken for shut in)
		if (ring > 0.f)
		{
			from[0] += cosf (turn) * (ring + 2.f);
			from[1] += sinf (turn) * (ring + 2.f);
			vel[0] += cosf (turn) * 0.7f * spread;
			vel[1] += sinf (turn) * 0.7f * spread;
		}
		if (!(b = R_FPAEarth (from, vel, 0.f, i < chips + fine ? pt_grain : pt_dust, dry, open)))
			return;
		b->color = i < chips && RND () < bark ? 16 + 3 + (rand () & 3) : c[rand () & 1] + (rand () % 3);
		if (i < chips)
			b->size = 0.6f + 1.3f * RND () * RND ();		// (2 to 7 cm)
		else if (i < chips + fine)
			b->size = 0.15f + 0.25f * RND ();
		else
		{
			b->size = 0.6f + 0.5f * RND ();
		}
	}
}

// wood that tore since last time, so much of it (square units), there
static void FellTears (fell_t *p, float area, const vec3_t at)
{
	vec3_t	up = {0.f, 0.f, 1.f};
	float	mid[2];

	area += p->torn;
	p->torn = area < 1.f ? area : 0.f;
	if (area < 1.f)
		return;
	area = q_min (area, 60.f);
	Con_DPrintf ("FPA: %s tears, %.1f square units\n", p->tree->name, area);
	FellBits (p, at, up, 35.f, 45.f + area, (int) (2.f + area * 1.2f), (int) (10.f + area * 4.f), (int) (2.f + area * 0.8f), 0.1f, FellMid (&p->tree->stem[p->stem], p->lo, mid));
}

/*
=============
The stroke
=============
*/
typedef struct { const char *name; float deep, wide, thick, rough, slope, roll, chunk; } felltool_t;
static const felltool_t fell_tools[] = {	// how deep in units, how long its edge, half its angle, how ragged; how steep it is swung, how askew, how often it takes a chunk out
	{"felling axe", 4.3f, 6.5f, 25.f, 0.f, 24.f, 4.f, 0.f},
	{"battle axe", 2.7f, 8.f, 12.f, 0.6f, 30.f, 16.f, 0.35f},		// thin and wide, made to cut what is soft
	{"sword", 1.0f, 13.f, 7.f, 0.15f, 28.f, 30.f, 0.06f},
	{"shovel", 0.7f, 5.f, 16.f, 0.9f, 10.f, 20.f, 0.2f}};
static int	fell_tool;
typedef struct { int prop, piece, stem, part; float at[3], world[3], dist; } fellaim_t;
static fellaim_t	fell_hollow;			// where a look goes through what has been cut out of a stem, nearest to what is left of it
static float	fell_hollowoff;
static fellaim_t	fell_aim = {-1};		// piece: and one, 0 not cut yet; part: a bough, -1 the stem

// How the next stroke goes: from which side, down into the wood or level, and where its edge lies on
// the bark: worked out before it falls, for the crosshair to show, and the stroke keeps to it (user, 2026-12-27:
// "in real life you would be chopping the side of the tree, not directly in front of you")
#define FELL_MARKS	9
typedef struct
{
	int		side, slant;				// 1 from his right, -1 from his left, 0 as it comes; 1 down, -1 from under: level at a trunk that stands
	qboolean	wood, above;
	float	dist;
	vec3_t	look;						// at the wood, though he looks a little beside it
	vec3_t	mark[FELL_MARKS], from;		// along the edge, in the world; the way it comes in
	byte	seen[FELL_MARKS];			// 0 the edge doesn't reach the wood there, 1 behind wood, 2 seen
} fellplan_t;
static fellplan_t	fell_plan;
static qboolean		fell_under;			// into the same place: one stroke down, the next under it, so a chip comes out between

static float FellGauss (void)
{
	return (FPA_Rand (-1.f, 1.f) + FPA_Rand (-1.f, 1.f) + FPA_Rand (-1.f, 1.f)) * 0.8f;
}

// the first wood a look meets of one piece, or of a tree that is whole (piece 0)
static void FellLookAt (const fell_t *p, int prop, int piece, const float *eye, const float *fwd, float *best)
{
	const felltree_t	*t = p->tree;
	fell_t	c = {0};
	vec3_t	o, d, x;
	int		i, j;

	if (!piece)
	{
		c = *p;
		p = &c;
	}
	FellToModel (p->org, (float (*)[3]) p->turn, eye, o);
	FellTurnBack ((float (*)[3]) p->turn, fwd, d);
	for (j = piece ? p->stem : 0; j < (piece ? p->stem + 1 : t->numstems); j++)
	{
		const fellstem_t	*s = &t->stem[j];
		float	step, far_ = 4.f, end = *best;
		c.stem = j;
		if (fabsf (d[2]) > 1e-4f)
		{	// from where it comes in between its ends
			float	a = (s->z0 - o[2]) / d[2], b = (s->top - o[2]) / d[2];
			far_ = q_max (far_, q_min (a, b) - 0.2f);
			end = q_min (end, q_max (a, b) + 0.2f);
		}
		else if (o[2] < s->z0 || o[2] > s->top)
			continue;
		for (; far_ < end; far_ += step)
		{
			float	mid[2], r, near_, away, off;
			VectorMA (o, far_, d, x);
			r = FellMid (s, x[2], mid);
			away = hypotf (x[0] - mid[0], x[1] - mid[1]);
			near_ = CLAMP (0.f, 3.5f - 0.5f * r, 3.5f);		// the edge is a hand long: a thin stem it passes close to is struck too
			step = away - 2.f * r - near_;
			if (step > 1.f)
			{
				step = q_max (0.5f, step * 0.6f);
				continue;
			}
			step = 0.35f;
			if (x[2] < s->z0 || x[2] > s->top || x[2] < p->lo || x[2] > p->hi)
				continue;
			if ((off = FellSolid (p, x)) >= near_)
			{
				if (piece && away < r && off < fell_hollowoff)
				{
					fell_hollowoff = off;
					fell_hollow.prop = prop;
					fell_hollow.piece = piece;
					fell_hollow.stem = j;
					fell_hollow.part = -1;
					fell_hollow.dist = far_;
					VectorCopy (x, fell_hollow.at);
				}
				continue;
			}
			if (away > r && near_ > 0.f)
			{
				x[0] = mid[0] + (x[0] - mid[0]) * 0.9f * r / away;
				x[1] = mid[1] + (x[1] - mid[1]) * 0.9f * r / away;
			}
			*best = far_;
			fell_aim.prop = prop;
			fell_aim.piece = piece;
			fell_aim.stem = j;
			fell_aim.part = -1;
			VectorCopy (x, fell_aim.at);
			break;
		}
	}
	// its boughs and twigs, not its leaves
	for (i = 0; i < t->numtris; i++)
	{
		const fellpart_t	*q = &t->part[t->tri[i].part];
		vec3_t	a[3];
		float	f;
		if (!q->wood || q->trunk || (piece && !FellHas (p, t->tri[i].part, 1)))
			continue;
		VectorSubtract (t->tri[i].p[0], o, x);
		f = DotProduct (x, d);
		if (f > *best + 40.f || f < -40.f || DotProduct (x, x) - f * f > 40.f * 40.f)
			continue;
		for (j = 0; j < 3; j++)
		{
			VectorCopy (t->tri[i].p[j], a[j]);
			FellBent (p, a[j]);
		}
		for (j = 0; j < 3; j++)
			if (FellNearRay (o, d, a[j], a[(j + 1) % 3], &f) < 1.6f && f > 4.f && f < *best)
			{
				*best = f;
				fell_aim.prop = prop;
				fell_aim.piece = piece;
				fell_aim.stem = q->stem;
				fell_aim.part = t->tri[i].part;
			}
	}
}

// the first wood a look meets within reach
static qboolean FellLook (const float *eye, const float *fwd, float reach)
{
	int		i;
	float	best = reach;

	fell_aim.prop = -1;
	fell_hollowoff = 8.f;
	for (i = 0; i < fpa_numprops && fpa_planted; i++)
	{
		const fpaprop_t		*q = &fpa_props[i];
		fell_t				plain;
		if (!q->name[0] || q->up || q->fell || !strncmp (q->name, "stone_", 6) || !strncmp (q->name, "weed_", 5) || hypotf (q->origin[0] - eye[0], q->origin[1] - eye[1]) > reach + 160.f)
			continue;
		memset (&plain, 0, sizeof (plain));
		if (!(plain.tree = FellTree (q->name, q->size)))
			continue;
		VectorSet (plain.org, q->origin[0], q->origin[1], q->z);
		plain.turn[0][0] = plain.turn[1][1] = cosf (DEG2RAD (q->yaw));
		plain.turn[1][0] = sinf (DEG2RAD (q->yaw));
		plain.turn[0][1] = -plain.turn[1][0];
		plain.turn[2][2] = 1.f;
		plain.lo = -1e5f;
		plain.hi = 1e5f;
		FellLookAt (&plain, i, 0, eye, fwd, &best);
	}
	for (i = 0; i < FELL_PIECES; i++)
	{
		const fell_t	*p = &fell[i];
		vec3_t			d;
		if (!p->state || VectorLength (p->vel) > 60.f || (p->state != FELL_STANDS && sv.qcvm.time - p->born < 0.15))		// (not what this very stroke has cut off)
			continue;
		VectorSubtract (p->org, eye, d);
		if (VectorLength (d) < p->tree->high + reach + 60.f)
			FellLookAt (p, p->prop, i + 1, eye, fwd, &best);
	}
	fell_aim.dist = best;
	if (fell_aim.prop < 0 && fell_hollowoff < 8.f)
		fell_aim = fell_hollow;		// into the open cut: what still holds there is what it strikes
	VectorMA (eye, fell_aim.dist, fwd, fell_aim.world);
	return fell_aim.prop >= 0;
}

// is there wood anywhere along the edge, its middle being there
static qboolean FellEdge (const fell_t *p, const fellcut_t *c, const float *x)
{
	vec3_t	o;
	int		i;

	for (i = -2; i <= 2; i++)
	{
		float	e = i * 0.24f * c->wide;
		VectorMA (x, e, c->edge, o);
		VectorMA (o, -0.5f * e * e / (c->wide * 1.3f), c->in, o);
		if (FellSolid (p, o) < 0.f)
			return true;
	}
	return false;
}

// from beside the wood into it: the edge is long, and what is left may be a strip off to one side
static qboolean FellToWood (const fell_t *p, float *x)
{
	int		i, k;

	for (i = 0; i < 24; i++)
	{
		float	d = FellSolid (p, x), g[3], l;
		if (d < -0.1f)
			return true;
		for (k = 0; k < 3; k++)
		{
			vec3_t	y;
			VectorCopy (x, y);
			y[k] += 0.35f;
			g[k] = FellSolid (p, y);
			y[k] -= 0.7f;
			g[k] -= FellSolid (p, y);
		}
		l = VectorNormalize (g);
		if (l < 1e-4f || fabsf (d) > 50.f)
			return false;
		VectorMA (x, -0.7f * (d + 0.25f), g, x);
	}
	return false;
}

// where the blade meets wood. He strikes for the bottom of the cut at the height he looks at, down into
// it or up; so by the way it comes the blade may meet the cut's side first, and opens it there
static void FellLands (const fell_t *p, const float *eye, const float *fwd, fellcut_t *c)
{
	const fellstem_t	*s = &p->tree->stem[p->stem];
	vec3_t	o, d, x, level;
	float	t, r, mid[2];

	FellToModel (p->org, (float (*)[3]) p->turn, eye, o);
	FellTurnBack ((float (*)[3]) p->turn, fwd, d);
	for (t = 4.f; t < FELL_REACH; t += 0.4f)
	{	// the bark, or where it was
		VectorMA (o, t, d, x);
		if (x[2] > s->z0 && x[2] < s->top && x[2] > p->lo && x[2] < p->hi && FellOuter (s, x) < 0.f)
			break;
	}
	if (t >= FELL_REACH)
		return;
	r = FellMid (s, x[2], mid);
	VectorSet (level, c->in[0], c->in[1], 0.f);
	if (VectorNormalize (level) < 0.05f)
		return;
	for (t = 0.f; t < 2.2f * r && !FellEdge (p, c, x); t += 0.3f)
		VectorMA (x, 0.3f, level, x);
	if (t >= 2.2f * r)
		return;
	VectorMA (x, -4.f * r, c->in, x);
	for (t = 0.f; t < 4.5f * r; t += 0.3f)
	{
		VectorMA (x, 0.3f, c->in, x);
		if (FellEdge (p, c, x))
		{
			VectorCopy (x, c->at);
			return;
		}
	}
}

// wood was cut from a stump, or it gave way: does it still carry what stands on it
static void FellUnder (void)
{
	int		i, j;

	for (i = 0; i < FELL_PIECES; i++)
	{
		fell_t			*p = &fell[i];
		const fell_t	*q;
		if ((p->state != FELL_HANGS && p->state != FELL_FREE) || p->stump < 0)
			continue;
		q = &fell[p->stump];
		for (j = 0; j < p->numthreads; j++)
			if (p->thread[j].holds && FellSolid (q, (float[3]) {p->thread[j].x, p->thread[j].y, p->thread[j].foot - 0.8f}) >= 0.f)		// (just under where it tears, which isn't level)
				p->thread[j].holds = false;
		for (j = 0; p->floor.z && j < p->floor.n[0] * p->floor.n[1]; j++)
		{
			float	x[3] = {p->floor.o[0] + (j % p->floor.n[0]) * p->floor.h, p->floor.o[1] + (j / p->floor.n[0]) * p->floor.h, p->floor.z[j] - 0.8f};
			if (p->floor.z[j] < -1e5f)
				continue;
			while (x[2] > q->tree->stem[q->stem].z0 && (x[2] > q->hi || FellSolid (q, x) >= 0.f))
				x[2] -= 0.7f;
			p->floor.z[j] = q_min (p->floor.z[j], x[2] + 0.8f);
		}
		p->calm = 0.0;
	}
}

static qboolean FellUpright (const fell_t *p)
{
	return fabsf (p->turn[2][2]) >= 0.7f;
}

// the way the blade goes, level, in the model's space: across, into the side of a trunk that stands; into what lies, from above
static void FellWay (const fell_t *p, const float *at, const float *look, int side, float *in)
{
	float	mid[2], r = FellMid (&p->tree->stem[p->stem], at[2], mid), x = mid[0] - at[0], y = mid[1] - at[1], l;

	FellTurnBack ((float (*)[3]) p->turn, look, in);
	in[2] = 0.f;
	if (VectorLength (in) < 0.2f)		// (at its end)
		VectorSet (in, 1.f, 0.f, 0.f);
	VectorNormalize (in);
	if (FellUpright (p))
	{	// straight before him he turns it 30 degrees; the farther round the trunk, the more
		float	s = p->turn[2][2] > 0.f ? side : -side, a, u = in[0], v = in[1];
		a = s * (DEG2RAD (30.f) + 0.5f * asinf (CLAMP (0.f, s * (y * u - x * v) / q_max (r, 0.5f), 0.95f)));
		in[0] = u * cosf (a) - v * sinf (a);
		in[1] = v * cosf (a) + u * sinf (a);
		return;
	}
	// into the trunk's middle more than along the look
	l = q_max (hypotf (x, y), 0.5f);
	in[0] = in[0] * 0.75f + 0.25f * x / l;
	in[1] = in[1] * 0.75f + 0.25f * y / l;
	VectorNormalize (in);
}

// a cut across that axis: its edge turned by roll about the way in, level, and that tipped by slope across the edge
static void FellAcross (const float *axis, const float *level, float slope, float roll, fellcut_t *c)
{
	vec3_t	dir;
	int		i;

	CrossProduct (axis, level, dir);
	for (i = 0; i < 3; i++)
	{
		c->edge[i] = dir[i] * cosf (roll) + axis[i] * sinf (roll);
		c->in[i] = level[i] * cosf (slope) - (axis[i] * cosf (roll) - dir[i] * sinf (roll)) * sinf (slope);
	}
	VectorMA (c->edge, -DotProduct (c->edge, c->in), c->in, c->edge);
	VectorNormalize (c->edge);
	CrossProduct (c->in, c->edge, c->flat);
}

// its edge, askew by roll, and the way tipped by slope: down, less than 0 up
static void FellTip2 (const fell_t *p, const float *level, float slope, float roll, fellcut_t *c)
{
	const vec3_t	axis = {0.f, 0.f, 1.f};

	if (FellUpright (p) && p->turn[2][2] < 0.f)
		slope = -slope;
	FellAcross (axis, level, slope, roll, c);
}

// which side of the trunk he looks at; near its middle, was
static int FellSide (const fell_t *p, const float *at, const float *look, int was)
{
	float	mid[2], r = FellMid (&p->tree->stem[p->stem], at[2], mid), d[3], off;

	FellTurnBack ((float (*)[3]) p->turn, look, d);
	off = ((mid[1] - at[1]) * d[0] - (mid[0] - at[0]) * d[1]) / (q_max (hypotf (d[0], d[1]), 0.05f) * q_max (r, 0.5f));		// how far the middle is to the left
	if (p->turn[2][2] < 0.f)
		off = -off;
	return fabsf (off) < 0.25f ? was : off > 0.f ? 1 : -1;
}

// how steep that is, degrees: at a trunk that stands nothing is swung upward, he cuts a notch with a level floor
// (user, 2026-12-28: "cutting a tree shouldn't use the upwards chopping motion")
static float FellSteep (int slant, qboolean stands)
{
	return fell_tools[fell_tool].slope * (slant >= 0 ? 1.f : stands ? 0.f : -0.7f);
}

// down into a cut that is there from over it, at its floor from under it; at its bottom, or where there is none, by turns
static int FellSlant (const fell_t *p, const float *at, const float *level)
{
	const fellstem_t	*s = &p->tree->stem[p->stem];
	float	deep[21], most = 0.f, z = 0.f, all = 0.f, mid[2], r = FellMid (s, at[2], mid), dz;
	int		k;

	if (!p->numzones)
		return 1;
	for (k = 0; k < 21; k++)
	{
		vec3_t	x = {at[0], at[1], at[2] + (k - 10) * 0.6f};
		float	t, bark = -1.f;
		deep[k] = 0.f;
		if (x[2] < s->z0 || x[2] > s->top || x[2] < p->lo || x[2] > p->hi)
			continue;
		VectorMA (x, -2.2f * r, level, x);
		for (t = 0.f; t < 4.4f * r; t += 0.35f)
		{
			VectorMA (x, 0.35f, level, x);
			if (bark < 0.f && FellOuter (s, x) < 0.f)
				bark = t;
			if (bark >= 0.f && FellSolid (p, x) < 0.f)
				break;
		}
		if (bark >= 0.f)
			deep[k] = t - bark;
		most = q_max (most, deep[k]);
	}
	for (k = 0; k < 21; k++)
		if (deep[k] > 0.75f * most)
		{
			z += deep[k] * (k - 10) * 0.6f;
			all += deep[k];
		}
	dz = most < 1.f ? 0.f : -z / all;		// how far he looks over its bottom
	if (FellUpright (p) && p->turn[2][2] < 0.f)
		dz = -dz;
	return fabsf (dz) < 0.9f ? (fell_under ? -1 : 1) : dz > 0.f ? 1 : -1;
}

static float FellSwing (const fell_t *p, float z)		// short chops at a thin trunk, a full swing at a thick one
{
	float	mid[2];
	return CLAMP (0.6f, powf (FellMid (&p->tree->stem[p->stem], z, mid) / 8.f, 1.5f), 2.3f);
}

static qboolean	fell_level;		// (in a fight it isn't turned)
static float	fell_turned;		// the mouse wheel turns the cut so far, degrees, as a clock's hands go (user, 2026-12-28)
#define FELL_TILT		15.f
#define FELL_TILTS		60.f		// steeper would run along the wood

// what a stroke would do where he looks, or a few degrees beside a trunk; keep: from the side it was to come from
static void FellPlan (const float *eye, const float *fwd, qboolean keep)
{
	static const float	beside[] = {0.f, 1.2f, -1.2f, 2.4f, -2.4f, 3.8f, -3.8f, 5.5f, -5.5f};
	const felltool_t	*tool = &fell_tools[fell_tool];
	fellplan_t	*q = &fell_plan;
	fell_t		plain, *p;
	fellcut_t	c;
	vec3_t		level, x, to;
	float		mid[2], r, t, wide, deep[FELL_MARKS], first = 1e6f;
	int			i, k, side = q->side ? q->side : 1;

	q->wood = q->above = false;
	q->dist = 0.f;
	VectorCopy (fwd, q->look);
	for (i = 0; i < (int) countof (beside); i++)
	{
		float	a = DEG2RAD (beside[i]);
		vec3_t	d = {fwd[0] * cosf (a) - fwd[1] * sinf (a), fwd[1] * cosf (a) + fwd[0] * sinf (a), fwd[2]};
		if (FellLook (eye, d, FELL_GOES) && (!i || (fell_aim.part < 0 && fell_aim.dist * tanf (fabsf (a)) < 7.f)))
		{
			VectorCopy (d, q->look);
			break;
		}
	}
	if (i == (int) countof (beside))
		return;
	q->wood = true;
	q->dist = fell_aim.dist;
	if (fell_aim.piece)
		p = &fell[fell_aim.piece - 1];
	else
	{
		const fpaprop_t	*f = &fpa_props[fell_aim.prop];
		p = &plain;
		memset (p, 0, sizeof (*p));
		p->tree = FellTree (f->name, f->size);
		p->stem = fell_aim.stem;
		VectorSet (p->org, f->origin[0], f->origin[1], f->z);
		p->turn[0][0] = p->turn[1][1] = cosf (DEG2RAD (f->yaw));
		p->turn[1][0] = sinf (DEG2RAD (f->yaw));
		p->turn[0][1] = -p->turn[1][0];
		p->turn[2][2] = 1.f;
		p->lo = -1e5f;
		p->hi = 1e5f;
	}
	wide = tool->wide * 0.65f;
	if (fell_aim.part >= 0)
	{	// a bough: across it where he looks
		q->above = true;
		q->slant = fell_under ? -1 : 1;
		FellToWorld (p->org, p->turn, p->tree->part[fell_aim.part].tip, x);
		VectorSubtract (x, fell_aim.world, x);
		if (VectorNormalize (x) < 0.1f || fabsf (DotProduct (x, q->look)) > 0.97f)
			VectorSet (x, 0.f, 0.f, 1.f);
		VectorMA (q->look, -DotProduct (q->look, x), x, level);
		VectorNormalize (level);
		FellAcross (x, level, DEG2RAD (tool->slope * (q->slant < 0 ? -0.7f : 1.f)), DEG2RAD (fell_turned), &c);
		VectorCopy (c.in, q->from);
		for (k = 0; k < FELL_MARKS; k++)
		{
			VectorMA (fell_aim.world, wide * (k / (FELL_MARKS - 1.f) - 0.5f), c.edge, q->mark[k]);
			q->seen[k] = 2;
		}
		return;
	}
	q->above = !FellUpright (p);
	if (!keep)
		q->side = q->above ? side : FellSide (p, fell_aim.at, q->look, side);
	FellWay (p, fell_aim.at, q->look, q->side ? q->side : 1, level);
	q->slant = FellSlant (p, fell_aim.at, level);
	memset (&c, 0, sizeof (c));
	VectorCopy (fell_aim.at, c.at);
	FellTip2 (p, level, DEG2RAD (FellSteep (q->slant, !q->above)), DEG2RAD (fell_turned), &c);
	wide = c.wide = tool->wide * q_max (FellSwing (p, c.at[2]), 0.65f);
	FellToWood (p, c.at);
	FellLands (p, eye, q->look, &c);
	r = FellMid (&p->tree->stem[p->stem], c.at[2], mid);
	FellTurn (p->turn, c.in, q->from);
	FellToModel (p->org, p->turn, eye, to);
	for (k = 0; k < FELL_MARKS; k++)
	{
		vec3_t	o;
		VectorMA (c.at, wide * (k / (FELL_MARKS - 1.f) - 0.5f), c.edge, x);
		VectorMA (x, -4.f * r, c.in, x);
		q->seen[k] = 0;
		for (t = 0.f; t < 6.f * r; t += 0.35f)
		{
			VectorMA (x, 0.35f, c.in, x);
			if (x[2] > p->lo && x[2] < p->hi && FellSolid (p, x) < 0.f)
			{
				q->seen[k] = 2;
				deep[k] = t;
				first = q_min (first, t);
				break;
			}
		}
		FellToWorld (p->org, p->turn, x, q->mark[k]);
		VectorSubtract (to, x, o);
		VectorNormalize (o);
		for (t = 0.9f; t < 2.f * r + 2.f && q->seen[k] == 2; t += 0.7f)
		{	// is the trunk itself between
			vec3_t	y;
			VectorMA (x, t, o, y);
			if (FellSolid (p, y) < -0.15f)
				q->seen[k] = 1;
		}
	}
	for (k = 0; k < FELL_MARKS; k++)
		if (q->seen[k] && deep[k] > first + tool->deep)
			q->seen[k] = 0;
}

static int	fell_through;		// twigs this stroke has gone through

static fell_t *FellAimed (void)		// what he strikes, as a piece; NULL: a twig, and it is off
{
	fell_t		*p = fell_aim.piece ? &fell[fell_aim.piece - 1] : FellBegun (fell_aim.prop, fell_aim.stem), *c;
	float		mid[2], r, l;

	if (!p || fell_aim.part < 0)
		return p;
	c = FellLimb (p, fell_aim.part);
	if (!c)
	{
		const float	up[3] = {0.f, 0.f, 1.f};
		int		i, j, k;
		for (i = 0; i < p->tree->numparts; i++)
		{
			for (j = i, k = 0; j >= 0 && j != fell_aim.part && k < 16; k++)
				j = p->tree->part[j].on;
			if (j == fell_aim.part)
				p->gone[i] = 2;
		}
		FellBits (p, fell_aim.world, up, 40.f, 40.f, 3, 5, 0, 0.5f, 0.f);
		FellMesh (p);
		FPA_PlantMoved ();
		return NULL;
	}
	FellToModel (c->org, c->turn, fell_aim.world, fell_aim.at);
	fell_aim.at[2] = CLAMP (c->tree->stem[0].z0 + 0.3f, fell_aim.at[2], c->tree->stem[0].top - 0.3f);
	r = FellMid (&c->tree->stem[0], fell_aim.at[2], mid);
	l = hypotf (fell_aim.at[0] - mid[0], fell_aim.at[1] - mid[1]);
	if (l > 0.9f * r)
	{
		fell_aim.at[0] = mid[0] + (fell_aim.at[0] - mid[0]) * 0.9f * r / l;
		fell_aim.at[1] = mid[1] + (fell_aim.at[1] - mid[1]) * 0.9f * r / l;
	}
	return c;
}

static qboolean FellStroke (const float *eye, const float *look, qboolean aimed, float power, int side, int slant)		// true: it met wood
{
	const felltool_t	*tool = &fell_tools[fell_tool];
	float		dealt;
	fell_t		*p;
	fellcut_t	c;
	vec3_t		from, fwd, in, dir;
	float		skill = CLAMP (0.f, fpa_axeskill.value, 1.f), off, share, at, a;
	int			i;

	// he doesn't hit where he looks: the less he aims and the less he has practiced, the farther off
	off = (aimed ? 0.018f : 0.045f) * (1.f - 0.85f * skill);
	for (i = 0; i < 3; i++)
		fwd[i] = look[i] + off * FellGauss ();
	VectorNormalize (fwd);
	if (side && !FellLook (eye, fwd, FELL_REACH))		// (it was to land near the trunk's edge: at worst it grazes it)
		VectorCopy (look, fwd);
	if (!FellLook (eye, fwd, FELL_REACH))
	{
		Con_DPrintf ("FPA: a stroke at nothing: %d, from %.0f %.0f %.0f toward %.2f %.2f %.2f\n", fell_aim.prop, eye[0], eye[1], eye[2], fwd[0], fwd[1], fwd[2]);
		return false;
	}
	if (!(p = FellAimed ()))
		return fell_through++ < 3 ? FellStroke (eye, fwd, true, 0.9f * power, side, slant) : true;
	memset (&c, 0, sizeof (c));
	VectorCopy (fell_aim.at, c.at);
	if (!side)
		side = FellSide (p, c.at, fwd, 1);
	FellWay (p, c.at, fwd, side, in);
	if (!slant)
		slant = FellSlant (p, c.at, in);
	fell_under = slant > 0;
	at = fell_level ? 0.f : fell_turned;
	p->askew = q_max (p->askew, tanf (DEG2RAD (fabsf (at))));
	FellTip2 (p, in, DEG2RAD (FellSteep (slant, FellUpright (p)) + FellGauss () * 5.f * (1.f - 0.7f * skill)), DEG2RAD (at + tool->roll * FellGauss () * (1.f - 0.5f * skill)), &c);
	c.wide = tool->wide;
	dealt = power;
	power *= CLAMP (0.4f, fpa_axestrength.value, 2.5f) * (0.8f + 0.2f * skill) * FPA_Rand (0.8f, 1.2f) / p->tree->kind->hard;	// the blow against how hard the wood is
	c.deep = tool->deep * power;
	{
		float	swing = FellSwing (p, c.at[2]);
		c.deep *= swing;
		c.wide *= q_max (swing, 0.65f);
	}
	c.thick = DEG2RAD (tool->thick);
	c.rough = tool->rough;
	FellToWood (p, c.at);
	FellLands (p, eye, fwd, &c);
	{	// bark is tough and has to be got through first; in the open cut a blow that is harder than the wood splits a chunk off beside it, larger the more it is so
		float	mid[2], r = FellMid (&p->tree->stem[p->stem], c.at[2], mid), bark = p->tree->kind->bark * r, over = 0.f;
		if (FellOuter (&p->tree->stem[p->stem], c.at) > -bark - 0.4f)
			c.deep = q_max (0.3f * c.deep, c.deep - 1.6f * bark);
		else
			over = CLAMP (0.f, (power - 0.6f) * 1.4f, 1.5f);
		FellCarve (p, &c);
		if (FPA_Rand (0.f, 1.f) < q_max (tool->chunk, fell_tool ? 0.f : over))
		{
			fellcut_t	k = c;
			k.thick = DEG2RAD (32.f + 10.f * over);
			k.wide = fell_tool ? FPA_Rand (2.f, 4.f) : c.wide * FPA_Rand (0.45f, 0.75f);
			k.deep *= 0.9f;
			k.rough = 1.2f;
			for (i = 0; i < 3; i++)
				k.at[i] += c.edge[i] * FPA_Rand (-0.2f, 0.2f) * c.wide;
			FellCarve (p, &k);
			c.thick = k.thick;		// (so much more flies off)
		}
	}
	p->strokes++;
	// chips
	FellTurn (p->turn, c.in, dir);
	VectorScale (dir, -2.f, dir);
	dir[2] += 1.f;
	VectorNormalize (dir);
	a = c.deep * c.deep * c.wide * tanf (c.thick);		// how much wood comes out, about (cubic units: a third of a cubic inch each)
	{	// from outside the bark, or the trunk as it was shuts them in
		float	mid[2], r = FellMid (&p->tree->stem[p->stem], c.at[2], mid);
		VectorMA (fell_aim.world, q_max (0.f, 1.1f * r - hypotf (c.at[0] - mid[0], c.at[1] - mid[1])) / q_max (0.5f, hypotf (dir[0], dir[1])), dir, from);
	}
	FellBits (p, from, dir, 75.f, 40.f, (int) (CLAMP (2.f, 0.6f * a, 26.f) + RND ()), (int) (8.f + q_min (1.2f * a, 50.f)), (int) (CLAMP (1.f, 0.12f * a, 4.f) + RND ()), 0.35f, 0.f);
	if (p->state == FELL_HANGS)
	{	// the threads he struck through hold no more
		for (i = 0; i < p->numthreads; i++)
			if (p->thread[i].holds && FellSolid (p, (float[3]) {p->thread[i].x, p->thread[i].y, p->thread[i].up}) >= 0.f)
				p->thread[i].holds = false;
		p->calm = 0.0;
	}
	at = c.at[2];
	share = FellWeakest (p, &at, p->rooted ? 1e6f : 6.f + 2.f * FellMid (&p->tree->stem[p->stem], at, dir));		// (a lying one doesn't bend at its other cuts)
	// his weight is behind it: some 400 newtons, for most of a second
	FellTurn (p->turn, in, dir);
	VectorScale (dir, 28.f * q_min (400.f, (p->rooted ? 4.f : 1.5f) * p->weight), p->push);		// (a light piece jumps aside, it isn't thrown)
	VectorCopy (fell_aim.world, p->pushat);
	p->pushat[2] += 14.f;
	p->pushes = 0.7f;
	FellShakes (p, fell_aim.world, power);
	if (!p->rooted)
	{
		float	mid[2], r = FellMid (&p->tree->stem[p->stem], c.at[2], mid), left = FellLeft (p);
		if (left < 0.25f || (FellLong (p) < 2.4f * r + 4.f && left < 0.65f))
		{	// too short to be cut across, it flies to pieces
			Con_DPrintf ("FPA: %s: a short piece goes to chips\n", p->tree->name);
			FellGone (p, true);
			FPA_PlantMoved ();
			return true;
		}
		if (p->state == FELL_LIES)
		{	// what lies hollow moves under a blow
			float	x[3];
			FellToWorld (p->org, p->turn, p->mid, x);
			if (x[2] - FellGround (x[0], x[1]) > 1.8f * r)
			{
				p->state = FELL_FREE;
				p->calm = 0.0;
				p->squashed = false;
				FellMoves (p, true);
			}
		}
	}
	Con_DPrintf ("FPA: %s stroke %d of the %s from the %s, %s, %.1f up, %.1f deep: %.0f%% still holds at %.1f\n", p->tree->name, p->strokes, tool->name, side < 0 ? "left" : "right", slant < 0 ? FellUpright (p) ? "level" : "up" : "down", c.at[2], c.deep, 100.f * share, at);
	a = p->hi - at;
	if (share < 0.999f && (p->rooted ? share < 0.01f || FellBreaks (p, FellZone (p, at - 0.1f, at + 0.1f), at, 1.f) : share < 0.15f) && a > 0.f)
	{
		float	mid[2], r = FellMid (&p->tree->stem[p->stem], at, mid);
		FellGo (p, at);
		FellUnder ();
		if (r < 1.3f && share < 0.01f && fell_through++ < 3)
			FellStroke (eye, fwd, true, 0.8f * dealt, side, slant);		// (a twig doesn't stop it)
		return true;
	}
	FellMesh (p);
	FellUnder ();
	FPA_PlantMoved ();
	return true;
}

/*
=============
The axe in the hands

A click of the attack button is a stroke at once. Held, the axe stays raised and a mark on the wood
shows where it will land; let go, it falls there, truer than a quick one (user, 2026-12-27).
progs/v_axe (game/tools/axe_blend.py): 33 frames for a stroke down into a trunk that stands, as many for what lies,
17 of each past the mark, 33 of a swing in a fight, 33 and 17 of a stroke level and up, 13 to change hands.
From his left the same is drawn mirrored (r_alias.c), once his hands have changed places on the haft.
=============
*/
#define AXE_STROKE		1.15f		// seconds
#define AXE_RAISE		0.375f		// where in it the axe waits, and lands (axe_blend.py RAISE, HIT)
#define AXE_HIT			0.5f
#define AXE_AIMS		0.22f		// held so long he takes aim
#define AXE_SWING		0.85f		// seconds, in a fight; where in it the blade lands (F_HIT)
#define AXE_LANDS		0.42f
#define AXE_ARMS		29.f		// from the eye to the edge as it lands; for the rest he steps in
#define AXE_CHANGE		0.42f		// seconds, to change hands
static struct { qboolean out, on, pressed, aims, struck, met, fight, left; int kind, kindwas; float t, held, dist, change, fade, aside[2]; double planned; string_t was;
	qboolean steps; float stepped, way[2]; vec3_t stepat, stepeye; } fell_axe;	// kind 0 into what stands, 1 from above (2, level and up, isn't used any more)
static qboolean	fell_fights;		// the attack button swings it as in a fight instead of chopping (user, 2026-12-27: X, as with the shovel)

/*
He steps to where the cut is within his arms' reach, nearer or back, before the blow falls (user, 2026-12-28:
"the player should auto-move to the correct place to line up with the cut position"). What he looked at stays
in the middle of his view meanwhile. A key to walk by, and he goes where he is told.
*/
#define AXE_NEAR		26.f		// from the eye to the cut, level: for one low down he bends
#define AXE_STEPS		1.6f		// seconds: then something is in his way, and he strikes from there

static void FellStepTurn (edict_t *ent, const vec3_t eye)		// he has moved: the look with him
{
	float	*from = fell_axe.stepeye, *at = fell_axe.stepat, turn[2];
	int		i;

	turn[YAW] = RAD2DEG (atan2f (at[1] - eye[1], at[0] - eye[0]) - atan2f (at[1] - from[1], at[0] - from[0]));
	turn[YAW] -= 360.f * floorf (turn[YAW] / 360.f + 0.5f);
	turn[PITCH] = RAD2DEG (atan2f (eye[2] - at[2], hypotf (at[0] - eye[0], at[1] - eye[1])) - atan2f (from[2] - at[2], hypotf (at[0] - from[0], at[1] - from[1])));
	for (i = 0; i < 2; i++)
	{
		cl.viewangles[i] += turn[i];
		ent->v.v_angle[i] += turn[i];
	}
}

static void FellStep (edict_t *ent, const vec3_t eye)
{
	const usercmd_t	*cmd = &svs.clients[0].cmd;
	float	*at = fell_aim.world, x = at[0] - eye[0], y = at[1] - eye[1], h = q_max (hypotf (x, y), 0.1f), z = at[2] - eye[2], off;

	off = h - q_max (AXE_NEAR, sqrtf (q_max (0.f, AXE_ARMS * AXE_ARMS - z * z)));
	fell_axe.steps = fell_plan.wood && fabsf (off) > (fell_axe.steps ? 1.f : 3.f) && fell_axe.stepped < AXE_STEPS && ent->v.movetype == MOVETYPE_WALK
		&& ((int) ent->v.flags & FL_ONGROUND) && !cmd->forwardmove && !cmd->sidemove;
	if (!fell_axe.steps)
		return;
	fell_axe.stepped += host_frametime;
	off = CLAMP (-120.f, off * 7.f, 120.f);
	fell_axe.way[0] = x / h * off;
	fell_axe.way[1] = y / h * off;
	VectorCopy (at, fell_axe.stepat);
	VectorCopy (eye, fell_axe.stepeye);
}

void FPA_AxeSteps (float *velocity)
{
	if (!fell_axe.steps)
		return;
	velocity[0] = fell_axe.way[0];
	velocity[1] = fell_axe.way[1];
}

static qboolean FellEyes (vec3_t eye, vec3_t fwd)
{
	edict_t	*ent = svs.clients[0].edict;
	vec3_t	right, up;

	if (!sv.active || !ent || ent->free)
		return false;
	VectorAdd (ent->v.origin, ent->v.view_ofs, eye);
	AngleVectors (ent->v.v_angle, fwd, right, up);
	return true;
}

// what but wood the blade would meet: a wall, a stone, the ground; how far, 0 nothing
static float FellBlocked (const vec3_t eye, const vec3_t look)
{
	vec3_t	end;
	trace_t	trace;

	VectorMA (eye, AXE_ARMS + 8.f, look, end);
	trace = SV_Move ((float *) eye, vec3_origin, vec3_origin, end, MOVE_NORMAL, svs.clients[0].edict);
	return trace.fraction < 1.f ? q_max (trace.fraction * (AXE_ARMS + 8.f), 1.f) : 0.f;
}

// the blade gets there: true if something stops it
static qboolean FellLand (const vec3_t eye, const vec3_t look, qboolean aimed, float power, int side, int slant)
{
	float	d;
	vec3_t	at;

	if (FellStroke (eye, look, aimed, power, side, slant))
		return true;
	if ((d = FellBlocked (eye, look)) <= 0.f)
		return false;
	VectorMA (eye, d, look, at);
	if (fabsf (at[2] - FellGround (at[0], at[1])) < 4.f)
		FPA_GroundDust (at, 0.4f, 3.f);
	return true;
}

qboolean FPA_AxeMode (void)		// false: it isn't in the hands
{
	if (fell_axe.out && !fell_axe.on)
		fell_fights = !fell_fights;
	return fell_axe.out;
}

void FPA_AxeAway (void)
{
	if (fell_axe.out && sv.active)
		svs.clients[0].edict->v.weaponmodel = fell_axe.was;
	memset (&fell_axe, 0, sizeof (fell_axe));
}

static void FPA_Axe_f (void)
{
	qcvm_t	*was;

	if (!sv.active || !fpa_planted)
		return;
	if (fell_axe.out)
	{
		FPA_AxeAway ();
		return;
	}
	if (!FPA_ShovelAway ())
		return;		// (his hands are full)
	fell_turned = 0.f;
	PR_PushQCVM (&sv.qcvm, &was);
	fell_axe.out = true;
	fell_axe.was = svs.clients[0].edict->v.weaponmodel;
	svs.clients[0].edict->v.weaponmodel = PR_SetEngineString ("progs/v_axe.mdl");		// precached by our QuakeC
	PR_PopQCVM (was);
}

static void FellAxeFrame (edict_t *ent)
{
	vec3_t	eye, fwd;
	float	was = fell_axe.t;
	int		kind;

	if (!fell_axe.out)
		return;
	if (ent->v.health <= 0.f)
	{
		FPA_AxeAway ();
		return;
	}
	ent->v.weaponmodel = PR_SetEngineString ("progs/v_axe.mdl");
	if (!FellEyes (eye, fwd))
		return;
	if (!fell_axe.on)
	{
		qboolean	waits = FellAhead (eye) && !ent->v.button0;
		if (!fell_fights && !waits && (realtime - fell_axe.planned > 1.0 / 30.0 || realtime < fell_axe.planned || ent->v.button0))
		{
			fell_plan.side = fell_axe.left ? -1 : 1;
			FellPlan (eye, fwd, false);
			fell_axe.planned = realtime;
		}
		if (!ent->v.button0)
		{
			fell_axe.pressed = false;
			return;
		}
		if (fell_axe.pressed && fell_axe.struck && fell_axe.held >= AXE_AIMS)
			return;		// (a held button aims once)
		fell_axe.on = fell_axe.pressed = true;
		fell_axe.fight = fell_fights;
		fell_axe.aims = fell_axe.struck = fell_axe.met = false;
		fell_axe.t = fell_axe.held = fell_axe.fade = fell_axe.change = fell_axe.stepped = 0.f;
		fell_axe.dist = 0.f;
		fell_axe.kind = -1;
		if (!fell_axe.fight && fell_plan.wood && !fell_plan.above && (fell_plan.side < 0) != fell_axe.left)
			fell_axe.change = 1e-3f;
	}
	if (fell_axe.fight)
	{
		fell_axe.t += host_frametime / AXE_SWING;
		if (fell_axe.t >= AXE_LANDS && !fell_axe.struck)
		{
			fell_axe.struck = true;
			fell_through = 0;
			fell_level = true;
			fell_axe.met = FellLand (eye, fwd, false, 0.6f, fell_axe.left ? -1 : 1, 0);
			fell_level = false;
		}
		if (fell_axe.t >= 1.f)
		{
			fell_axe.on = false;
			fell_axe.t = 0.f;
		}
		return;
	}
	if (!fell_axe.struck && fell_axe.t <= AXE_RAISE)
	{	// where to, still
		if (ent->v.button0 && fell_axe.pressed)
			fell_axe.held += host_frametime;
		else
			fell_axe.pressed = false;
		fell_axe.aims = fell_axe.held >= AXE_AIMS;
		if (fell_axe.steps)
		{
			FellStepTurn (ent, eye);
			FellEyes (eye, fwd);
		}
		FellPlan (eye, fwd, true);
		FellStep (ent, eye);
		kind = fell_plan.wood ? fell_plan.above : fwd[2] < -0.5f;
		if (kind != fell_axe.kind)
		{	// (raised, he goes over from one to the other)
			fell_axe.kindwas = fell_axe.kind;
			fell_axe.fade = fell_axe.kind < 0 || fell_axe.t <= 0.f ? 0.f : 1.f;
			fell_axe.kind = kind;
		}
		fell_axe.dist = fell_plan.wood ? fell_plan.dist : FellBlocked (eye, fwd);
		fell_axe.aside[0] = fell_axe.aside[1] = 0.f;
		if (fell_plan.wood)
		{	// the edge comes down where the mark is
			vec3_t	f, right, up, d;
			AngleVectors (ent->v.v_angle, f, right, up);
			VectorSubtract (fell_plan.mark[FELL_MARKS / 2], eye, d);
			fell_axe.aside[0] = CLAMP (-7.f, DotProduct (d, right), 7.f);
			fell_axe.aside[1] = CLAMP (-7.f, DotProduct (d, up), 7.f);
		}
	}
	else
		fell_axe.steps = false;
	fell_axe.fade = q_max (0.f, fell_axe.fade - host_frametime / 0.25f);
	if (fell_axe.change > 0.f)
	{
		fell_axe.change += host_frametime / AXE_CHANGE;
		if (fell_axe.change < 1.f)
			return;
		fell_axe.change = 0.f;
		fell_axe.left = !fell_axe.left;
	}
	fell_axe.t += host_frametime / AXE_STROKE;
	if (was <= AXE_RAISE && fell_axe.t > AXE_RAISE && (fell_axe.steps || (fell_axe.pressed && ent->v.button0)))
		fell_axe.t = AXE_RAISE;		// raised till he stands right and lets go
	if (fell_axe.t >= AXE_HIT && !fell_axe.struck)
	{
		fell_axe.struck = true;
		fell_through = 0;
		fell_axe.met = FellLand (eye, fell_plan.look, fell_axe.aims, 1.f, fell_axe.left ? -1 : 1, fell_plan.slant);
	}
	if (fell_axe.t >= 1.f)
	{
		fell_axe.on = false;
		fell_axe.t = 0.f;
	}
}

static const float	first[] = {0.f, 33.f, 133.f}, past[] = {66.f, 83.f, 166.f};		// where in the model each kind of stroke is

float FPA_AxeFrame (void)		// of its model; -1 not in the hands
{
	float	t = q_min (fell_axe.t, 1.f);

	if (!fell_axe.out)
		return -1.f;
	if (!fell_axe.on)
		return 0.f;
	if (fell_axe.fight)
	{	// struck, it springs back the way it came
		if (fell_axe.met)
			t = t < 0.62f ? AXE_LANDS - (t - AXE_LANDS) * 0.6f : 0.30f * (1.f - (t - 0.62f) / 0.38f);
		return 100.f + t * 32.f;
	}
	if (fell_axe.change > 0.f)
		return 183.f + q_min (fell_axe.change, 1.f) * 11.99f;
	if (fell_axe.struck && !fell_axe.met)
		return past[q_max (fell_axe.kind, 0)] + (q_max (t, AXE_HIT) - AXE_HIT) * 32.f;		// on past the mark
	return t * 32.f + first[q_max (fell_axe.kind, 0)];
}

qboolean FPA_AxeLeft (void)		// drawn mirrored
{
	return fell_axe.out && fell_axe.left;
}

// while he goes over from one way of raising it to another: the frame he comes from, and how much of it is left
float FPA_AxeFade (float *was)
{
	*was = fell_axe.t * 32.f + first[q_max (fell_axe.kindwas, 0)];
	return fell_axe.out && fell_axe.on && !fell_axe.fight && !fell_axe.struck && fell_axe.change <= 0.f ? fell_axe.fade * fell_axe.fade * (3.f - 2.f * fell_axe.fade) : 0.f;
}

static float FellHome (void)		// 0-1: how near the edge is to where it lands
{
	float	u, d;

	if (!fell_axe.on || fell_axe.fight || fell_axe.dist <= 0.f)
		return 0.f;
	u = CLAMP (0.f, (fell_axe.t - 0.2f) / (AXE_HIT - 0.2f), 1.f);
	d = CLAMP (0.f, (0.95f - fell_axe.t) / 0.3f, 1.f);
	return u * u * (3.f - 2.f * u) * d * d * (3.f - 2.f * d);
}

float FPA_AxeLean (void)
{
	return FellHome () * CLAMP (-6.f, fell_axe.dist - AXE_ARMS, 40.f);
}

qboolean FPA_AxeTurn (int way)		// the mouse wheel
{
	if (!fell_axe.out || fell_fights)
		return false;
	if (!fell_axe.on || !fell_axe.struck)
		fell_turned = CLAMP (-FELL_TILTS, fell_turned + way * FELL_TILT, FELL_TILTS);
	return true;
}

float FPA_AxeRoll (void)		// the axe turns with the cut as it comes down
{
	return fell_axe.out && !fell_axe.fight ? FellHome () * fell_turned : 0.f;
}

void FPA_AxeAside (float *right, float *up)		// and how far to the side of where he looks
{
	*right = FellHome () * fell_axe.aside[0];
	*up = FellHome () * fell_axe.aside[1];
}

// the stroke to come, for the crosshair: points along its edge as it will lie on the bark, those that are seen, and the way it comes; how bright, 0 the usual ring, less nothing at all
float FPA_AxeMark (const vec3_t **mark, const byte **seen, const float **from, int *num)
{
	if (!fell_axe.out || fell_fights || (fell_axe.on && fell_axe.fight))
		return 0.f;
	if (fell_axe.on && fell_axe.struck)		// (until he is ready for the next, nothing)
		return -1.f;
	if (!fell_plan.wood)
		return 0.f;
	*mark = (const vec3_t *) fell_plan.mark;
	*seen = fell_plan.seen;
	*from = fell_plan.from;
	*num = FELL_MARKS;
	return fell_axe.on && fell_axe.aims ? 1.f : 0.65f;
}

/*
=============
Every frame
=============
*/
#define FELL_CLOSES		0.03f		// units a day the bark closes over a cut from its edges: a millimeter, some twenty times as fast as in life

static void FellAges (float days)
{
	int		i, k;

	fell_day += days;
	if (fell_day < 1.f)
		return;
	for (i = 0; i < FELL_PIECES; i++)
	{
		fell_t	*p = &fell[i];
		if (p->state != FELL_STANDS || !p->rooted || p->cuttop)
			continue;		// only what lives heals
		for (k = 0; k < p->numzones; k++)
			p->zone[k].grow += FELL_CLOSES * fell_day;
		if (p->numzones)
			FellMesh (p);
	}
	fell_day = 0.f;
}

static void FPA_FellClear (void)		// another map
{
	int		i;

	for (i = 0; i < FELL_PIECES; i++)
		FellClear (&fell[i]);
	for (i = 0; i < fpa_numprops; i++)
	{
		FellMeshDrop (fpa_props[i].mesh);
		fpa_props[i].mesh = NULL;
	}
	fell_aim.prop = -1;
	memset (&fell_axe, 0, sizeof (fell_axe));
	memset (&fell_plan, 0, sizeof (fell_plan));
}

static void FPA_FellFrame (edict_t *ent)
{
	extern double	fpa_dayturns;
	static float	turn;
	static double	second;
	int				i, k;

	if (fpa_turn.value > turn && fpa_turn.value - turn < (float) fpa_dayturns)
		FellAges ((fpa_turn.value - turn) / (float) fpa_dayturns);
	turn = fpa_turn.value;
	if (fell_old)
		FellMeshesFree ();
	FellAxeFrame (ent);
	for (i = 0; i < FELL_PIECES; i++)
		if (fell[i].state == FELL_HANGS || fell[i].state == FELL_FREE)
			FellMove (&fell[i], (float) host_frametime, ent);
	for (i = 0; i < FELL_PIECES; i++)
		if (fell[i].shakes > 0.f)
			FellShudder (&fell[i]);
	if (fabs (sv.qcvm.time - second) < 2.0)
		return;
	second = sv.qcvm.time;
	for (i = 0; i < FELL_PIECES; i++)
	{
		fell_t	*p = &fell[i];
		float	at, sum = 0.f, w[3];
		if (p->state == FELL_STANDS && p->rooted && !p->cuttop && p->numzones && (at = 0.f, FellWeakest (p, &at, 1e6f) < 0.5f))
		{	// a gust may do the rest
			p->pushes = 0.f;
			p->gust = FPA_Rand (0.8f, 1.7f);
			if (FellBreaks (p, FellZone (p, at - 0.1f, at + 0.1f), at, p->gust))
				FellGo (p, at);
			p->gust = 0.f;
			return;		// (one at a time)
		}
		if (p->state != FELL_LIES)
			continue;
		for (k = 0; k < p->numpoints; k++)
			if (!p->point[k].crown)
			{
				FellToWorld (p->org, p->turn, p->point[k].p, w);
				sum += FellGround (w[0], w[1]);
			}
		if (p->ground && fabsf (sum - p->ground) > 3.f)
		{	// dug from under it, or heaped
			p->state = FELL_FREE;
			p->calm = 0.0;
			p->squashed = false;
			FellMoves (p, true);
		}
		p->ground = sum;
	}
}

static int FPA_FellPlaces (void)
{
	return FELL_PLACES;
}

static qboolean FPA_FellDigs (const fpaprop_t *p)		// a small stump comes out as a small tree does
{
	const fell_t	*q = &fell[p->fell - 1];
	return q->rooted && q->state == FELL_STANDS && q->tree->numstems == 1 && q->tree->high <= PLANT_MOST;
}

static void FPA_FellSet (const fpaprop_t *p)
{
	VectorSet (fell[p->fell - 1].org, p->origin[0], p->origin[1], p->z);
	FellFollow (&fell[p->fell - 1]);
}

// each unit a cut piece's surface passes through, for the light's grid (FPA_PlantBits)
static void FPA_FellBits (const fpaprop_t *p, const byte *skin, const mdl_t *m, void (*put) (const vec3_t at, const byte *color))
{
	static const byte	wood[4] = {120, 98, 70, 255};
	const struct fellmesh_s	*s = p->mesh;
	const float			org[3] = {p->origin[0], p->origin[1], p->z};
	const fellstem_t	*stem = s->stem;
	int					i, j, k, g, n, l;

	for (i = 0; i < s->num; i++)
	{
		float	q[3][5];
		vec3_t	e;
		for (j = 0; j < 3; j++)
		{
			float	x[3], mid[2];
			VectorCopy (s->tri[i][j], x);
			if (i >= s->numwhole)
			{	// round a cut only the trunk's core: the grid is too coarse for a notch, and would leave it black
				float	r = FellMid (stem, x[2], mid);
				if (hypotf (x[0] - mid[0], x[1] - mid[1]) < 1.6f * r)		// (a bough's cuts are as they are)
				{
					x[0] = mid[0] + (x[0] - mid[0]) * 0.35f;
					x[1] = mid[1] + (x[1] - mid[1]) * 0.35f;
				}
			}
			FellToWorld (org, (float (*)[3]) p->turn, x, q[j]);
			q[j][3] = s->tri[i][j][3];
			q[j][4] = s->tri[i][j][4];
		}
		VectorSubtract (q[1], q[0], e);
		n = CLAMP (1, (int) (VectorLength (e) * 1.3f), 600);
		VectorSubtract (q[2], q[0], e);
		l = CLAMP (1, (int) (VectorLength (e) * 1.3f), 600);
		for (j = 0; j < n; j++)
			for (k = 0; k < l; k++)
			{
				float	a = (j + 0.33f) / n, b = (k + 0.33f) / l, o[5];
				if (a + b > 1.f)
					break;
				for (g = 0; g < 5; g++)
					o[g] = q[0][g] + (q[1][g] - q[0][g]) * a + (q[2][g] - q[0][g]) * b;
				if (i >= s->numbark)
				{
					put (o, wood);
					continue;
				}
				g = skin[CLAMP (0, (int) o[4], m->skinheight - 1) * m->skinwidth + CLAMP (0, (int) o[3], m->skinwidth - 1)];
				if (!(m->flags & MF_HOLEY) || g != 255)
					put (o, (const byte *) &d_8to24table[g]);
			}
	}
}

// testing: fpa_chop [tool]: a stroke now where one looks. fpa_choptool n. fpa_fellage days
static void FPA_Chop_f (void)
{
	edict_t	*ent;
	vec3_t	eye, fwd, right, up;
	qcvm_t	*was;

	if (!sv.active || !fpa_planted)
		return;
	ent = svs.clients[0].edict;
	VectorAdd (ent->v.origin, ent->v.view_ofs, eye);
	AngleVectors (ent->v.v_angle, fwd, right, up);
	PR_PushQCVM (&sv.qcvm, &was);
	fell_through = 0;
	FellPlan (eye, fwd, false);
	FellStroke (eye, fell_plan.look, Cmd_Argc () > 1, 1.f, fell_plan.side, fell_plan.slant);
	PR_PopQCVM (was);
}

// testing: stands beside the longest trunk that lies near, looking at its middle; fpa_logtest short: the shortest; a number: so far off, all of it in view
static void FPA_LogTest_f (void)
{
	int		i, best = -1;
	float	a[3], b[3], ra, rb, l, off = atof (Cmd_Argv (1)), most, x, y;
	qboolean	small = Cmd_Argc () > 1 && off <= 0.f;

	most = small ? 1e6f : 0.f;

	for (i = 0; i < FELL_PIECES; i++)
		if (fell[i].state >= FELL_FREE && FellStemLine (fell[i].prop, a, b, &ra, &rb) && ((l = FellLong (&fell[i])) > most) == !small)
		{
			most = l;
			best = i;
		}
	if (best < 0 || !FellStemLine (fell[best].prop, a, b, &ra, &rb))
	{
		Con_Printf ("no log\n");
		return;
	}
	x = off > 0.f ? 0.5f : 0.3f;
	most = a[2] + (b[2] - a[2]) * x;
	y = a[1] + (b[1] - a[1]) * x;
	x = a[0] + (b[0] - a[0]) * x;
	off = q_max (off, 30.f);
	if (hypotf (a[0] - b[0], a[1] - b[1]) < 0.5f)
		b[1] = a[1] + 0.5f;		// (as good as round)
	l = off / hypotf (a[0] - b[0], a[1] - b[1]);
	Cbuf_InsertText (va ("setpos %.1f %.1f %.1f %.1f %.1f 0\n", x + (b[1] - a[1]) * l, y - (b[0] - a[0]) * l, most + (off > 30.f ? 0.5f * off - 22.f : 24.f), RAD2DEG (off > 30.f ? 0.4636f : atan2f (46.f, 30.f)), RAD2DEG (atan2f (b[0] - a[0], -(b[1] - a[1])))));
}

// testing: beside the longest piece again, looking at one of its boughs, another each time; and what pieces there are
static void FPA_LimbTest_f (void)
{
	static int	n;
	int			i, k, best = -1, num = 0;
	float		most = 0.f;
	vec3_t		at, eye;

	for (i = 0; i < FELL_PIECES; i++)
		if (fell[i].state >= FELL_FREE && FellLong (&fell[i]) > most)
		{
			most = FellLong (&fell[i]);
			best = i;
		}
	for (i = 0; best >= 0 && i < 200; i++)
	{
		const fell_t	*p = &fell[best];
		k = (n + i) % p->tree->numparts;
		if (!FellHas (p, k, 1) || !p->tree->part[k].wood)
			continue;
		n = k + 7;
		for (num = 0; p->tree->tri[num].part != k; num++)
			;
		VectorCopy (p->tree->tri[num].p[0], at);
		FellBent (p, at);
		FellToWorld (p->org, (float (*)[3]) p->turn, at, at);
		VectorSet (eye, at[0] - 30.f, at[1], at[2] + 34.f);
		Cbuf_InsertText (va ("setpos %.1f %.1f %.1f %.1f 0 0\n", eye[0], eye[1], eye[2] - 22.f, RAD2DEG (atan2f (eye[2] - at[2], 30.f))));
		return;
	}
	Con_Printf ("no bough\n");
}

// testing: beside a tree of the wide land, one on the steepest ground, looking at its foot; fpa_woodtest again: the same one, from the side
static float	fell_steepest[4];
static void FellSteeper (const char *name, float x, float y, float z, float yaw, float size, qboolean tree)
{
	float	s[2], l;

	(void) yaw;
	FellSlope (x, y, s);
	l = hypotf (s[0], s[1]);
	if (l <= fell_steepest[3] || l > 0.6f || size < 0.8f || strstr (name, "_1") || strstr (name, "_2") || strstr (name, "_3"))
		return;
	VectorSet (fell_steepest, x, y, z);
	fell_steepest[3] = l;
}

static void FPA_WoodTest_f (void)
{
	static float	at[4];
	int				i;
	float			steep = -1.f, s[2];

	for (i = fpa_numown; i < fpa_numprops && Cmd_Argc () < 2; i++)
	{
		const fpaprop_t	*q = &fpa_props[i];
		const felltree_t	*t;
		if (!q->name[0] || hypotf (q->origin[0] - svs.clients[0].edict->v.origin[0], q->origin[1] - svs.clients[0].edict->v.origin[1]) > 3000.f || !(t = FellTree (q->name, q->size)) || t->high < 120.f)
			continue;
		FellSlope (q->origin[0], q->origin[1], s);
		if (hypotf (s[0], s[1]) <= steep)
			continue;
		steep = hypotf (s[0], s[1]);
		VectorSet (at, q->origin[0], q->origin[1], q->z);
		at[3] = RAD2DEG (atan2f (s[1], s[0]));
	}
	if (steep < 0.f && Cmd_Argc () < 2)
	{	// none so near: off to where one stands
		vec3_t	lo = {-6000.f, -6000.f, -4096.f}, hi = {6000.f, 6000.f, 4096.f};
		fell_steepest[3] = 0.f;
		FPA_WoodIn (lo, hi, FellSteeper);
		Con_Printf ("the steepest wood, %.2f, at %.0f %.0f %.0f\n", fell_steepest[3], fell_steepest[0], fell_steepest[1], fell_steepest[2]);
		Cbuf_InsertText (va ("setpos %.0f %.0f %.0f 0 0 0\n", fell_steepest[0] + 60.f, fell_steepest[1], fell_steepest[2] + 60.f));
		return;
	}
	if (steep >= 0.f)
		Con_Printf ("a tree on a slope of %.2f at %.0f %.0f %.0f, uphill %.0f\n", steep, at[0], at[1], at[2], at[3]);
	s[0] = DEG2RAD (at[3] + 90.f);
	s[1] = Cmd_Argc () > 1 ? (float) atof (Cmd_Argv (1)) : 52.f;
	i = (int) RAD2DEG (atan2f (24.f, s[1]));
	Cbuf_InsertText (va ("setpos %.1f %.1f %.1f %d %.1f 0\n", at[0] + cosf (s[0]) * s[1], at[1] + sinf (s[0]) * s[1], q_max (at[2], FellGround (at[0] + cosf (s[0]) * s[1], at[1] + sinf (s[0]) * s[1])) + 24.f, i, at[3] - 90.f));
}

static void FPA_FellTilt_f (void)		// fpa_felltilt <rise east> <rise north> <x> <y>
{
	int		i;

	for (i = 0; i < 4; i++)
		fell_tilt[i] = (float) atof (Cmd_Argv (1 + i));
}

static void FPA_Pieces_f (void)
{
	int		i;

	for (i = 0; i < FELL_PIECES; i++)
		if (fell[i].state)
			Con_Printf ("piece %d of %s: state %d, on %d, %.1f long, %.2f kg, %.0f%% of it left, at %.0f %.0f %.0f, up %.2f, speed %.1f\n", i, fell[i].tree->name, fell[i].state, fell[i].mother - 1, FellLong (&fell[i]), fell[i].weight, 100.f * FellLeft (&fell[i]),
				fell[i].org[0], fell[i].org[1], fell[i].org[2], fell[i].turn[2][2], VectorLength (fell[i].vel));
}

static void FPA_ChopTool_f (void)
{
	fell_tool = CLAMP (0, atoi (Cmd_Argv (1)), (int) countof (fell_tools) - 1);
}

static void FPA_FellAge_f (void)
{
	FellAges ((float) atof (Cmd_Argv (1)));
}

static void FPA_CutTurn_f (void)		// testing: as the wheel does
{
	fell_turned = CLAMP (-FELL_TILTS, atof (Cmd_Argv (1)), FELL_TILTS);
}

static void FPA_FellInit (void)
{
	Cmd_AddCommand ("fpa_cutturn", FPA_CutTurn_f);
	Cmd_AddCommand ("fpa_chop", FPA_Chop_f);
	Cmd_AddCommand ("fpa_axe", FPA_Axe_f);
	Cmd_AddCommand ("fpa_logtest", FPA_LogTest_f);
	Cmd_AddCommand ("fpa_choptool", FPA_ChopTool_f);
	Cmd_AddCommand ("fpa_limbtest", FPA_LimbTest_f);
	Cmd_AddCommand ("fpa_pieces", FPA_Pieces_f);
	Cmd_AddCommand ("fpa_woodtest", FPA_WoodTest_f);
	Cmd_AddCommand ("fpa_felltilt", FPA_FellTilt_f);
	Cmd_AddCommand ("fpa_fellage", FPA_FellAge_f);
	Cvar_RegisterVariable (&fpa_axeskill);
	Cvar_RegisterVariable (&fpa_axestrength);
}
