/*
fpa_level.c: First-Person Angband. Models made in memory: the level Angband
sent, as a BSP2 map handed to the engine's own loader (gl_model.c
Mod_LoadBrushModel), and the monsters' and objects' letters, as sprites.

The level: one square of the server's map is 128 units (FPA_SQUARE), floor
at 0, ceiling at 128 (sky in the town); walls are whole squares. Doors and
blocks (a secret door's stone, rubble) are pieces of their own (submodels,
entities "fpa_piece"), shown or hidden as the server changes their squares
(fpa_link.c). The tree is a k-d split of the grid: each leaf a rectangle of
open squares, solid or sky outside them. No visibility is compiled (every
leaf sees every other), no lightmap baked beyond each face's square: lit
(Angband's glow) or dark; the engine's traced lights go on top (gl_rlight.c).

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.
*/

#include "quakedef.h"
#include "fpa.h"

#define FPA_LIT			112		// lightmap value on a lit square (Angband's glow)
#define FPA_FAINT		8		// on an unlit one: walls and shapes just made out;
								// picture only, never light in the rules (DESIGN.md "Ambient light")
#define FPA_SKY_TOP		(FPA_HEIGHT + 64)	// the town's sky reaches this high
#define FPA_BELOW		(-32)	// the rock under the floor, so the light grid holds it
#define FPA_PANEL		8		// half a door panel's thickness
#define FPA_PLANE_OFS	4096
#define FPA_PLANE_RANGE	(FPA_MAX_W * FPA_SQUARE + 2 * FPA_PLANE_OFS)

enum
{
	TX_GRANITE, TX_PERM, TX_MAGMA, TX_QUARTZ, TX_SHOP, TX_FLOOR, TX_CEILING, TX_SKY,
	TX_DOOR, TX_RUBBLE, TX_STAIRUP, TX_STAIRDN, TX_LAVA, TX_COUNT
};
static const char *fpa_texnames[TX_COUNT] =
{
	"granite", "perm", "magma", "quartz", "shopdoor", "floor", "ceiling", "sky_grey",
	"door", "rubble", "stair_up", "stair_dn", "lava"
};

typedef struct
{
	byte	*p;
	int		n, cap;
} fpaarr_t;

static void *Arr_Add (fpaarr_t *a, int size)
{
	void *at;
	if (a->n + size > a->cap)
	{
		a->cap = q_max (a->cap * 2, a->n + size + 4096);
		a->p = (byte *) realloc (a->p, a->cap);
		if (!a->p)
			Sys_Error ("FPA: out of memory building the level");
	}
	at = a->p + a->n;
	memset (at, 0, size);
	a->n += size;
	return at;
}

#define ARR_N(a, T)		((a).n / (int) sizeof (T))
#define ARR_AT(a, T, i)	(((T *) (a).p) + (i))

static fpaarr_t	planes, vertexes, edges, surfedges, faces, texinfo, lighting;
static fpaarr_t	nodes, clipnodes, leafs, marksurfaces, models, entities;
static int		*planeindex;		// [3][FPA_PLANE_RANGE]: axial plane at a whole-unit distance, or -1

// the pieces: submodel k + 1 is piece k
typedef struct
{
	int		square;		// y * w + x, Angband's y
	int		kind;		// FPA_PIECE_PANEL or FPA_PIECE_BLOCK
	int		firstface;	// its four sides
} fpapiece_t;
int					fpa_builtserial;	// the level last built (fpa_level.serial)
static fpapiece_t	*fpa_pieces;
static int			fpa_numpieces;

int FPA_PieceSquare (int submodel, int *kind)
{
	if (submodel < 1 || submodel > fpa_numpieces)
		return -1;
	*kind = fpa_pieces[submodel - 1].kind;
	return fpa_pieces[submodel - 1].square;
}

/*
=============
The grid. ix runs east, iy north (iy 0 the southernmost row): Angband's y
runs south, so its row is h - 1 - iy. Off the map counts as rock.
=============
*/
static char Square (int ix, int iy)
{
	if (ix < 0 || iy < 0 || ix >= fpa_level.w || iy >= fpa_level.h)
		return 'P';
	return fpa_level.terrain[(fpa_level.h - 1 - iy) * fpa_level.w + ix];
}

static qboolean IsWall (char c)
{
	return c == '#' || c == 'P' || c == 'm' || c == 'q' || c == 'M' || c == 'Q' || (c >= '1' && c <= '8');
}

static qboolean Solid (int ix, int iy)
{
	return IsWall (Square (ix, iy));
}

qboolean FPA_HasFace (int ix, int iy, int face)
{
	static const int dir[4][2] = { {-1, 0}, {1, 0}, {0, -1}, {0, 1} };	// the wall stands behind its face
	char c;

	if (Solid (ix, iy))
		return false;
	if (face >= 4)
		return true;
	c = Square (ix + dir[face][0], iy + dir[face][1]);
	return IsWall (c) || c == 's' || c == ':';
}

static byte Light (int ix, int iy)
{
	// the town is lit by the real sky (gl_rlight.c), not baked
	if (!fpa_level.depth)
		return 0;
	if (ix < 0 || iy < 0 || ix >= fpa_level.w || iy >= fpa_level.h)
		return 0;
	return fpa_level.glow[(fpa_level.h - 1 - iy) * fpa_level.w + ix] ? FPA_LIT : FPA_FAINT;
}

static int WallTexture (char c)
{
	switch (c)
	{
	case 'P':	return TX_PERM;
	case 'm':
	case 'M':	return TX_MAGMA;
	case 'q':
	case 'Q':	return TX_QUARTZ;
	default:	return c >= '1' && c <= '8' ? TX_SHOP : TX_GRANITE;
	}
}

int FPA_ShopDoors (float (*out)[5], int max)
{
	static const int	side[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
	int					ix, iy, i, n = 0;

	for (iy = 0; iy < fpa_level.h && !fpa_level.depth; iy++)
		for (ix = 0; ix < fpa_level.w; ix++)
			for (i = 0; i < 4 && n < max; i++)
			{
				if (WallTexture (Square (ix, iy)) != TX_SHOP || Square (ix + side[i][0], iy + side[i][1]) != '.')
					continue;
				out[n][0] = (ix + 0.5f + 0.5f * side[i][0]) * FPA_SQUARE;
				out[n][1] = (iy + 0.5f + 0.5f * side[i][1]) * FPA_SQUARE;
				out[n][2] = side[i][0];
				out[n][3] = side[i][1];
				out[n++][4] = 48.f;
			}
	return n;
}

static int FloorTexture (char c)
{
	switch (c)
	{
	case '<':	return TX_STAIRUP;
	case '>':	return TX_STAIRDN;
	case ';':	return TX_RUBBLE;
	case 'L':	return TX_LAVA;
	default:	return TX_FLOOR;
	}
}

/*
=============
Planes, faces
=============
*/
static int Plane (int axis, int dist)
{
	int *slot = &planeindex[axis * FPA_PLANE_RANGE + dist + FPA_PLANE_OFS];
	dplane_t *p;

	if (*slot < 0)
	{
		*slot = ARR_N (planes, dplane_t);
		p = (dplane_t *) Arr_Add (&planes, sizeof (dplane_t));
		p->normal[axis] = 1.f;
		p->dist = (float) dist;
		p->type = axis;
	}
	return *slot;
}

// texinfo for texture t on a plane across axis: world-aligned, 128 texels a square
static int TexInfo (int t, int axis)
{
	return t * 3 + axis;
}

static void MakeTexInfo (void)
{
	int t, axis;
	texinfo_t *ti;

	for (t = 0; t < TX_COUNT; t++)
		for (axis = 0; axis < 3; axis++)
		{
			ti = (texinfo_t *) Arr_Add (&texinfo, sizeof (texinfo_t));
			if (axis == 2)	{ ti->vecs[0][0] = 1.f; ti->vecs[1][1] = -1.f; }
			else if (axis == 0) { ti->vecs[0][1] = 1.f; ti->vecs[1][2] = -1.f; }
			else			{ ti->vecs[0][0] = 1.f; ti->vecs[1][2] = -1.f; }
			ti->miptex = t;
			ti->flags = t == TX_SKY ? TEX_SPECIAL : 0;
		}
}

/*
A face on the plane across axis at lo[axis] (= hi[axis]), facing sign (+1 or
-1) along it, over the box lo..hi. Corners go clockwise seen from the front
(the engine draws clockwise faces, gl_vidsdl.c glFrontFace GL_CW).
*/
static int AddFace (int axis, int sign, const float lo[3], const float hi[3], int tex, byte light)
{
	// the face's own right (u) and up (v) axes seen from the front, u x v = normal
	static const int uv[3][2][2] = {	// [axis][sign > 0][u, v]
		{ {2, 1}, {1, 2} },
		{ {0, 2}, {2, 0} },
		{ {1, 0}, {0, 1} },
	};
	static const int corner[4][2] = { {0, 0}, {0, 1}, {1, 1}, {1, 0} };
	int			u = uv[axis][sign > 0][0], v = uv[axis][sign > 0][1], i, k, first;
	int			smin = 0, smax = 0, tmin = 0, tmax = 0, size;
	dlface_t	*f;
	dledge_t	*e;
	dvertex_t	*vx;
	texinfo_t	*ti = ARR_AT (texinfo, texinfo_t, TexInfo (tex, axis));

	first = ARR_N (vertexes, dvertex_t);
	for (i = 0; i < 4; i++)
	{
		float p[3], s, t;
		p[axis] = lo[axis];
		p[u] = corner[i][0] ? hi[u] : lo[u];
		p[v] = corner[i][1] ? hi[v] : lo[v];
		vx = (dvertex_t *) Arr_Add (&vertexes, sizeof (dvertex_t));
		for (k = 0; k < 3; k++)
			vx->point[k] = p[k];
		// the lightmap's size, as the engine works it out (gl_model.c CalcSurfaceExtents)
		s = DotProduct (p, ti->vecs[0]) + ti->vecs[0][3];
		t = DotProduct (p, ti->vecs[1]) + ti->vecs[1][3];
		if (i == 0 || floor (s / 16) < smin) smin = (int) floor (s / 16);
		if (i == 0 || ceil (s / 16) > smax) smax = (int) ceil (s / 16);
		if (i == 0 || floor (t / 16) < tmin) tmin = (int) floor (t / 16);
		if (i == 0 || ceil (t / 16) > tmax) tmax = (int) ceil (t / 16);
	}

	f = (dlface_t *) Arr_Add (&faces, sizeof (dlface_t));
	f->planenum = Plane (axis, (int) lo[axis]);
	f->side = sign < 0;
	f->firstedge = ARR_N (surfedges, int);
	f->numedges = 4;
	f->texinfo = TexInfo (tex, axis);
	f->styles[0] = 0;
	f->styles[1] = f->styles[2] = f->styles[3] = 255;
	for (i = 0; i < 4; i++)
	{
		*(int *) Arr_Add (&surfedges, sizeof (int)) = ARR_N (edges, dledge_t);
		e = (dledge_t *) Arr_Add (&edges, sizeof (dledge_t));
		e->v[0] = first + i;
		e->v[1] = first + (i + 1) % 4;
	}
	if (tex == TX_SKY)
		f->lightofs = -1;
	else
	{
		size = (smax - smin + 1) * (tmax - tmin + 1);
		f->lightofs = lighting.n;
		memset (Arr_Add (&lighting, size), light, size);
	}
	return ARR_N (faces, dlface_t) - 1;
}

/*
=============
The k-d split. The plane is cut into slabs along the lines where solid
starts or stops (for a clipping hull, the walls grown by the hull's size e);
a region of slabs all solid or all open is a leaf, any other is split in two
across its longer side.
=============
*/
typedef struct
{
	int		nx, ny;
	int		*x, *y;		// slab edges
	int		*sum;		// solid slabs before (i, j): (nx + 1) x (ny + 1)
	int		e;
} fpaslabs_t;

static int Edges (int n, int e, int *out)
{
	int i, k, m = 0;
	for (i = -1; i <= n + 1; i++)
		for (k = -1; k <= 1; k++)
		{
			int c = i * FPA_SQUARE + k * e;
			if ((e || !k) && c >= -FPA_SQUARE && c <= (n + 1) * FPA_SQUARE)
				out[m++] = c;
		}
	// sorted already but for duplicates when e is 0 or a whole square
	for (i = 1, k = 1; i < m; i++)
		if (out[i] > out[k - 1])
			out[k++] = out[i];
	return k;
}

static qboolean SlabSolid (const fpaslabs_t *s, int i, int j)
{
	float cx = 0.5f * (s->x[i] + s->x[i + 1]), cy = 0.5f * (s->y[j] + s->y[j + 1]);
	int ix, iy;
	for (ix = (int) floor ((cx - s->e) / FPA_SQUARE); ix <= (int) floor ((cx + s->e) / FPA_SQUARE); ix++)
		for (iy = (int) floor ((cy - s->e) / FPA_SQUARE); iy <= (int) floor ((cy + s->e) / FPA_SQUARE); iy++)
			if (Solid (ix, iy) && fabs (cx - (ix + 0.5f) * FPA_SQUARE) < FPA_SQUARE / 2 + s->e
				&& fabs (cy - (iy + 0.5f) * FPA_SQUARE) < FPA_SQUARE / 2 + s->e)
				return true;
	return false;
}

static void MakeSlabs (fpaslabs_t *s, int e)
{
	int i, j;
	s->e = e;
	s->x = (int *) malloc (sizeof (int) * 3 * (fpa_level.w + 3));
	s->y = (int *) malloc (sizeof (int) * 3 * (fpa_level.h + 3));
	s->nx = Edges (fpa_level.w, e, s->x) - 1;
	s->ny = Edges (fpa_level.h, e, s->y) - 1;
	s->sum = (int *) calloc ((s->nx + 1) * (s->ny + 1), sizeof (int));
	for (j = 0; j < s->ny; j++)
		for (i = 0; i < s->nx; i++)
			s->sum[(j + 1) * (s->nx + 1) + i + 1] = s->sum[j * (s->nx + 1) + i + 1]
				+ s->sum[(j + 1) * (s->nx + 1) + i] - s->sum[j * (s->nx + 1) + i] + SlabSolid (s, i, j);
}

static void FreeSlabs (fpaslabs_t *s)
{
	free (s->x);
	free (s->y);
	free (s->sum);
}

static int SolidCount (const fpaslabs_t *s, int i0, int i1, int j0, int j1)
{
	int w = s->nx + 1;
	return s->sum[j1 * w + i1] - s->sum[j0 * w + i1] - s->sum[j1 * w + i0] + s->sum[j0 * w + i0];
}

// the faces of each open square, found again for the leaves and when its glow changes
static int	*floorface, *ceilface, *firstwall, *numwalls;
static byte	*builtglow;		// fpa_level.glow as the faces have it

// Town floors have uniform baked light and world-aligned textures. Join matching
// squares in rectangles small enough for a 57 x 57 lightmap (7 x 128 units).
// Dungeons keep per-square glow. The sky can span different floor textures.
static void AddHorizontalFaces (int *indices, qboolean ceiling)
{
	int w = fpa_level.w, h = fpa_level.h, x, y, i, j;
	qboolean town = fpa_level.depth == 0;
	int limit = town ? 7 : 1;
	float z = ceiling ? FPA_HEIGHT : 0;

	memset (indices, 0xff, w * h * sizeof (*indices));
	for (y = 0; y < h; y++)
		for (x = 0; x < w; x++)
		{
			int tex, face, width = limit;
			float lo[3], hi[3];
			if (indices[y * w + x] >= 0 || Solid (x, y))
				continue;
			tex = ceiling ? (town ? TX_SKY : TX_CEILING) : FloorTexture (Square (x, y));
			for (j = y; j < h && j < y + limit; j++)
			{
				for (i = x; i < w && i < x + width; i++)
					if (indices[j * w + i] >= 0 || Solid (i, j) || (!ceiling && FloorTexture (Square (i, j)) != tex))
						break;
				if (j == y)
					width = i - x;
				else if (i < x + width)
					break;
			}
			VectorSet (lo, x * FPA_SQUARE, y * FPA_SQUARE, z);
			VectorSet (hi, (x + width) * FPA_SQUARE, j * FPA_SQUARE, z);
			face = AddFace (2, ceiling ? -1 : 1, lo, hi, tex, Light (x, y));
			for (; j > y; j--)
				for (i = x; i < x + width; i++)
					indices[(j - 1) * w + i] = face;
		}
}

static int NewLeaf (int contents, const float lo[3], const float hi[3])
{
	dl2leaf_t *l = (dl2leaf_t *) Arr_Add (&leafs, sizeof (dl2leaf_t));
	l->contents = contents;
	l->visofs = -1;
	VectorCopy (lo, l->mins);
	VectorCopy (hi, l->maxs);
	l->firstmarksurface = ARR_N (marksurfaces, int);
	return ARR_N (leafs, dl2leaf_t) - 1;
}

static void Mark (int face)
{
	dl2leaf_t *l = ARR_AT (leafs, dl2leaf_t, ARR_N (leafs, dl2leaf_t) - 1);
	*(int *) Arr_Add (&marksurfaces, sizeof (int)) = face;
	l->nummarksurfaces++;
}

/* hull 0 (rendering, and points): child references; hulls 1 and 2: contents */
static int Split (const fpaslabs_t *s, int hull, int i0, int i1, int j0, int j1, float top)
{
	int n = SolidCount (s, i0, i1, j0, j1), area = (i1 - i0) * (j1 - j0), axis, mid, node, front, back;

	if (n == area)
		return hull ? CONTENTS_SOLID : -1;
	if (n == 0)
	{
		float lo[3], hi[3];
		int ix, iy, k;
		if (hull)
			return CONTENTS_EMPTY;
		lo[0] = s->x[i0]; lo[1] = s->y[j0]; lo[2] = 0;
		hi[0] = s->x[i1]; hi[1] = s->y[j1]; hi[2] = FPA_HEIGHT;
		NewLeaf (CONTENTS_EMPTY, lo, hi);
		for (iy = s->y[j0] / FPA_SQUARE; iy < s->y[j1] / FPA_SQUARE; iy++)
			for (ix = s->x[i0] / FPA_SQUARE; ix < s->x[i1] / FPA_SQUARE; ix++)
			{
				int c = iy * fpa_level.w + ix;
				// Mark each rectangle once per leaf, at the first square they share.
				int left = ix > s->x[i0] / FPA_SQUARE, below = iy > s->y[j0] / FPA_SQUARE;
				if ((!left || floorface[c - 1] != floorface[c]) && (!below || floorface[c - fpa_level.w] != floorface[c]))
					Mark (floorface[c]);
				if ((!left || ceilface[c - 1] != ceilface[c]) && (!below || ceilface[c - fpa_level.w] != ceilface[c]))
					Mark (ceilface[c]);
				for (k = 0; k < numwalls[c]; k++)
					Mark (firstwall[c] + k);
			}
		return -ARR_N (leafs, dl2leaf_t);
	}

	axis = i1 - i0 >= j1 - j0 ? 0 : 1;
	mid = axis ? (j0 + j1) / 2 : (i0 + i1) / 2;
	if (hull)
	{
		node = ARR_N (clipnodes, dlclipnode_t);
		Arr_Add (&clipnodes, sizeof (dlclipnode_t));
	}
	else
	{
		node = ARR_N (nodes, dl2node_t);
		Arr_Add (&nodes, sizeof (dl2node_t));
	}
	if (axis)
	{
		front = Split (s, hull, i0, i1, mid, j1, top);
		back = Split (s, hull, i0, i1, j0, mid, top);
	}
	else
	{
		front = Split (s, hull, mid, i1, j0, j1, top);
		back = Split (s, hull, i0, mid, j0, j1, top);
	}
	if (hull)
	{
		dlclipnode_t *c = ARR_AT (clipnodes, dlclipnode_t, node);
		c->planenum = Plane (axis, axis ? s->y[mid] : s->x[mid]);
		c->children[0] = front;
		c->children[1] = back;
	}
	else
	{
		dl2node_t *d = ARR_AT (nodes, dl2node_t, node);
		d->planenum = Plane (axis, axis ? s->y[mid] : s->x[mid]);
		d->children[0] = front;
		d->children[1] = back;
		d->mins[0] = s->x[i0]; d->mins[1] = s->y[j0]; d->mins[2] = FPA_BELOW;
		d->maxs[0] = s->x[i1]; d->maxs[1] = s->y[j1]; d->maxs[2] = top;
	}
	return node;
}

/*
=============
A box's tree: six planes, in or out. For hull 0 the in is the solid leaf 0
and out the pieces' shared open leaf; for a clipping hull, contents.
=============
*/
static int BoxChain (int hull, const float lo[3], const float hi[3], int out, int step)
{
	int axis = step / 2, node, next;
	if (step == 6)
		return hull ? CONTENTS_SOLID : -1;
	if (hull)
	{
		node = ARR_N (clipnodes, dlclipnode_t);
		Arr_Add (&clipnodes, sizeof (dlclipnode_t));
	}
	else
	{
		node = ARR_N (nodes, dl2node_t);
		Arr_Add (&nodes, sizeof (dl2node_t));
	}
	next = BoxChain (hull, lo, hi, out, step + 1);
	if (hull)
	{
		dlclipnode_t *c = ARR_AT (clipnodes, dlclipnode_t, node);
		c->planenum = Plane (axis, (int) (step & 1 ? hi[axis] : lo[axis]));
		c->children[0] = step & 1 ? out : next;
		c->children[1] = step & 1 ? next : out;
	}
	else
	{
		dl2node_t *d = ARR_AT (nodes, dl2node_t, node);
		d->planenum = Plane (axis, (int) (step & 1 ? hi[axis] : lo[axis]));
		d->children[0] = step & 1 ? out : next;
		d->children[1] = step & 1 ? next : out;
		VectorCopy (lo, d->mins);
		VectorCopy (hi, d->maxs);
	}
	return node;
}

// the hulls' sizes (gl_model.c Mod_LoadBrushModel: hulls 1 and 2)
static const float hullmins[3][3] = { {0, 0, 0}, {-16, -16, -24}, {-32, -32, -24} };
static const float hullmaxs[3][3] = { {0, 0, 0}, {16, 16, 32}, {32, 32, 64} };

static void AddPiece (int ix, int iy, int kind, int sharedleaf)
{
	float		lo[3], hi[3], glo[3], ghi[3], flo[3], fhi[3];
	int			axis, hull, firstface = ARR_N (faces, dlface_t), tex, sign;
	char		c = Square (ix, iy);
	dmodel_t	*m;
	byte		light = Light (ix, iy);

	lo[0] = ix * FPA_SQUARE; hi[0] = lo[0] + FPA_SQUARE;
	lo[1] = iy * FPA_SQUARE; hi[1] = lo[1] + FPA_SQUARE;
	lo[2] = 0; hi[2] = FPA_HEIGHT;
	if (kind == FPA_PIECE_PANEL)
	{
		// across the passage: walls east and west, the passage runs north-south
		axis = Solid (ix - 1, iy) && Solid (ix + 1, iy) ? 1 : 0;
		lo[axis] += FPA_SQUARE / 2 - FPA_PANEL;
		hi[axis] = lo[axis] + 2 * FPA_PANEL;
		tex = TX_DOOR;
	}
	else
		tex = c == 's' ? TX_GRANITE : TX_RUBBLE;

	for (axis = 0; axis < 2; axis++)
		for (sign = -1; sign <= 1; sign += 2)
		{
			VectorCopy (lo, flo);
			VectorCopy (hi, fhi);
			flo[axis] = fhi[axis] = sign > 0 ? hi[axis] : lo[axis];
			AddFace (axis, sign, flo, fhi, tex, light);
		}

	m = (dmodel_t *) Arr_Add (&models, sizeof (dmodel_t));
	VectorCopy (lo, m->mins);
	VectorCopy (hi, m->maxs);
	m->firstface = firstface;
	m->numfaces = ARR_N (faces, dlface_t) - firstface;
	m->headnode[0] = BoxChain (0, lo, hi, -(sharedleaf + 1), 0);
	for (hull = 1; hull < 3; hull++)
	{
		VectorSubtract (lo, hullmaxs[hull], glo);
		VectorSubtract (hi, hullmins[hull], ghi);
		m = ARR_AT (models, dmodel_t, ARR_N (models, dmodel_t) - 1);
		m->headnode[hull] = BoxChain (hull, glo, ghi, CONTENTS_EMPTY, 0);
	}

	fpa_pieces = (fpapiece_t *) realloc (fpa_pieces, sizeof (fpapiece_t) * (fpa_numpieces + 1));
	fpa_pieces[fpa_numpieces].square = (fpa_level.h - 1 - iy) * fpa_level.w + ix;
	fpa_pieces[fpa_numpieces].kind = kind;
	fpa_pieces[fpa_numpieces].firstface = firstface;
	fpa_numpieces++;
	{
		char ent[96];
		int n = q_snprintf (ent, sizeof (ent), "{\n\"classname\" \"fpa_piece\"\n\"model\" \"*%d\"\n}\n", fpa_numpieces);
		memcpy (Arr_Add (&entities, n), ent, n);
	}
}

/*
=============
The textures, from our placeholder WAD2 (game/tools/make_textures.py)
=============
*/
static void AddTextures (fpaarr_t *out)
{
	byte	*wad = COM_LoadMallocFile ("gfx/fpa_level.wad", NULL);
	int		i, k, numlumps = 0, infoofs = 0;
	int		*head;

	if (wad && !memcmp (wad, "WAD2", 4))
	{
		numlumps = LittleLong (((int *) wad)[1]);
		infoofs = LittleLong (((int *) wad)[2]);
	}
	else
		Con_Printf ("FPA: gfx/fpa_level.wad missing, the level has no textures\n");
	Arr_Add (out, 4 + 4 * TX_COUNT);
	head = (int *) out->p;
	head[0] = TX_COUNT;
	for (i = 0; i < TX_COUNT; i++)
	{
		head = (int *) out->p;
		head[1 + i] = -1;
		for (k = 0; k < numlumps; k++)
		{
			byte *info = wad + infoofs + 32 * k;
			if (!q_strncasecmp ((char *) info + 16, fpa_texnames[i], 16))
			{
				int pos = LittleLong (((int *) info)[0]), len = LittleLong (((int *) info)[1]);
				int at = out->n;
				memcpy (Arr_Add (out, (len + 3) & ~3), wad + pos, len);
				head = (int *) out->p;
				head[1 + i] = at;
				break;
			}
		}
		if (head[1 + i] < 0)
			Con_Printf ("FPA: texture %s missing from gfx/fpa_level.wad\n", fpa_texnames[i]);
	}
	free (wad);
}

static void FreeArrays (void)
{
	fpaarr_t *all[] = { &planes, &vertexes, &edges, &surfedges, &faces, &texinfo, &lighting,
		&nodes, &clipnodes, &leafs, &marksurfaces, &models, &entities };
	int i;
	for (i = 0; i < (int) countof (all); i++)
	{
		free (all[i]->p);
		memset (all[i], 0, sizeof (fpaarr_t));
	}
}

static byte *BuildLevel (int *size)
{
	int			w = fpa_level.w, h = fpa_level.h, ix, iy, c, ceilcount, hull, i, sharedleaf, skyleaf = 0;
	qboolean	town = fpa_level.depth == 0;
	qboolean	open_edge = town;
	int		edge_faces = 0;
	float		top = town ? FPA_SKY_TOP : FPA_HEIGHT - FPA_BELOW, lo[3], hi[3];
	fpaslabs_t	slabs;
	dmodel_t	*world;
	dl2node_t	*n0, *n1;
	fpaarr_t	textures = {0};
	byte		*buf;
	dheader_t	*header;
	char		ent[256];
	double		start = Sys_DoubleTime ();

	FreeArrays ();
	planeindex = (int *) malloc (sizeof (int) * 3 * FPA_PLANE_RANGE);
	memset (planeindex, 0xff, sizeof (int) * 3 * FPA_PLANE_RANGE);
	free (fpa_pieces);
	fpa_pieces = NULL;
	fpa_numpieces = 0;
	free (floorface);
	free (ceilface);
	free (firstwall);
	free (numwalls);
	free (builtglow);
	builtglow = (byte *) malloc (w * h);
	memcpy (builtglow, fpa_level.glow, w * h);
	floorface = (int *) malloc (sizeof (int) * w * h);
	ceilface = (int *) malloc (sizeof (int) * w * h);
	firstwall = (int *) calloc (w * h, sizeof (int));
	numwalls = (int *) calloc (w * h, sizeof (int));

	fpa_builtserial = fpa_level.serial;
	MakeTexInfo ();
	Arr_Add (&edges, sizeof (dledge_t));		// edge 0 is never used

	// floors, then ceilings (or sky), then walls: floors and ceilings are kept
	// on the two level planes' nodes, where the engine looks for the light
	// under a point (gl_rlight.c RecursiveLightPoint)
	AddHorizontalFaces (floorface, false);
	c = ARR_N (faces, dlface_t);
	AddHorizontalFaces (ceilface, true);
	ceilcount = ARR_N (faces, dlface_t) - c;
	for (iy = 0; iy < h; iy++)
		for (ix = 0; ix < w; ix++)
		{
			static const int dir[4][2] = { {-1, 0}, {1, 0}, {0, -1}, {0, 1} };
			int d;
			if (Solid (ix, iy))
				continue;
			firstwall[iy * w + ix] = ARR_N (faces, dlface_t);
			for (d = 0; d < 4; d++)
			{
				int nx = ix + dir[d][0], ny = iy + dir[d][1], axis = dir[d][0] ? 0 : 1;
				int tex;
				if (!Solid (nx, ny))
					continue;
				lo[0] = ix * FPA_SQUARE; lo[1] = iy * FPA_SQUARE; lo[2] = 0;
				hi[0] = lo[0] + FPA_SQUARE; hi[1] = lo[1] + FPA_SQUARE; hi[2] = FPA_HEIGHT;
				if (dir[d][axis] < 0)
					hi[axis] = lo[axis];
				else
					lo[axis] = hi[axis];
				// the wall faces into this square, away from the wall
				tex = WallTexture (Square (nx, ny));
				// Keep the permanent collision boundary behind the town's sky: no wall is drawn at its edge (user, 2026-12-20).
				if (open_edge && tex == TX_PERM && (nx == 0 || ny == 0 || nx == w - 1 || ny == h - 1))
				{
					tex = TX_SKY;
					edge_faces++;
				}
				AddFace (axis, -dir[d][axis], lo, hi, tex, Light (ix, iy));
				numwalls[iy * w + ix]++;
			}
		}

	if (open_edge)
		Con_DPrintf ("FPA: town perimeter, %d faces replaced by sky\n", edge_faces);

	// the tree: under the floor solid, over the ceiling solid (or the town's
	// sky), between them the k-d split of the grid
	NewLeaf (CONTENTS_SOLID, vec3_origin, vec3_origin);	// leaf 0
	Arr_Add (&nodes, 2 * sizeof (dl2node_t));
	MakeSlabs (&slabs, 0);
	i = Split (&slabs, 0, 0, slabs.nx, 0, slabs.ny, top);
	n1 = ARR_AT (nodes, dl2node_t, 1);
	n1->children[1] = i;
	FreeSlabs (&slabs);
	if (town)
	{
		lo[0] = -FPA_SQUARE; lo[1] = -FPA_SQUARE; lo[2] = FPA_HEIGHT;
		hi[0] = (w + 1) * FPA_SQUARE; hi[1] = (h + 1) * FPA_SQUARE; hi[2] = FPA_SKY_TOP;
		skyleaf = NewLeaf (CONTENTS_SKY, lo, hi);
	}
	n0 = ARR_AT (nodes, dl2node_t, 0);
	n1 = ARR_AT (nodes, dl2node_t, 1);
	n0->planenum = Plane (2, 0);
	n0->children[0] = 1;
	n0->children[1] = -1;
	n0->firstface = 0;
	n0->numfaces = c;
	n1->planenum = Plane (2, FPA_HEIGHT);
	n1->children[0] = town ? -(skyleaf + 1) : -1;
	n1->firstface = c;
	n1->numfaces = ceilcount;
	for (i = 0; i < 2; i++)
	{
		dl2node_t *d = ARR_AT (nodes, dl2node_t, i);
		d->mins[0] = -FPA_SQUARE; d->mins[1] = -FPA_SQUARE; d->mins[2] = FPA_BELOW;
		d->maxs[0] = (w + 1) * FPA_SQUARE; d->maxs[1] = (h + 1) * FPA_SQUARE; d->maxs[2] = top;
	}

	world = (dmodel_t *) Arr_Add (&models, sizeof (dmodel_t));
	world->mins[0] = -FPA_SQUARE; world->mins[1] = -FPA_SQUARE; world->mins[2] = FPA_BELOW;
	world->maxs[0] = (w + 1) * FPA_SQUARE; world->maxs[1] = (h + 1) * FPA_SQUARE; world->maxs[2] = top;
	world->headnode[0] = 0;
	world->visleafs = ARR_N (leafs, dl2leaf_t) - 1;
	world->firstface = 0;
	world->numfaces = ARR_N (faces, dlface_t);

	// the clipping hulls: the floor and ceiling where the hull's feet and head
	// meet them, the walls grown by its width
	for (hull = 1; hull < 3; hull++)
	{
		int root = ARR_N (clipnodes, dlclipnode_t);
		dlclipnode_t *cn;
		Arr_Add (&clipnodes, 2 * sizeof (dlclipnode_t));
		MakeSlabs (&slabs, (int) hullmaxs[hull][0]);
		i = Split (&slabs, hull, 0, slabs.nx, 0, slabs.ny, top);
		FreeSlabs (&slabs);
		cn = ARR_AT (clipnodes, dlclipnode_t, root);
		cn->planenum = Plane (2, (int) -hullmins[hull][2]);
		cn->children[0] = root + 1;
		cn->children[1] = CONTENTS_SOLID;
		cn++;
		cn->planenum = Plane (2, FPA_HEIGHT - (int) hullmaxs[hull][2]);
		cn->children[0] = CONTENTS_SOLID;
		cn->children[1] = i;
		world = ARR_AT (models, dmodel_t, 0);
		world->headnode[hull] = root;
	}

	// the entities: the world, where the player starts, the pieces
	{
		int n = q_snprintf (ent, sizeof (ent),
			"{\n\"classname\" \"worldspawn\"\n}\n{\n\"classname\" \"info_player_start\"\n\"origin\" \"%d %d 24\"\n}\n",
			fpa_level.px * FPA_SQUARE + FPA_SQUARE / 2, (h - 1 - fpa_level.py) * FPA_SQUARE + FPA_SQUARE / 2);
		memcpy (Arr_Add (&entities, n), ent, n);
	}
	lo[0] = lo[1] = lo[2] = hi[0] = hi[1] = hi[2] = 0;
	sharedleaf = NewLeaf (CONTENTS_EMPTY, lo, hi);
	for (iy = 0; iy < h; iy++)
		for (ix = 0; ix < w; ix++)
		{
			char s = Square (ix, iy);
			if (s == '+' || s == '\'' || s == 'b' || s == 's')
				AddPiece (ix, iy, FPA_PIECE_PANEL, sharedleaf);
			if (s == 's' || s == ':')
				AddPiece (ix, iy, FPA_PIECE_BLOCK, sharedleaf);
		}
	*(char *) Arr_Add (&entities, 1) = 0;
	AddTextures (&textures);

	// the file
	{
		fpaarr_t *lumps[HEADER_LUMPS];
		fpaarr_t vis = {0};
		int at;
		lumps[LUMP_ENTITIES] = &entities;
		lumps[LUMP_PLANES] = &planes;
		lumps[LUMP_TEXTURES] = &textures;
		lumps[LUMP_VERTEXES] = &vertexes;
		lumps[LUMP_VISIBILITY] = &vis;
		lumps[LUMP_NODES] = &nodes;
		lumps[LUMP_TEXINFO] = &texinfo;
		lumps[LUMP_FACES] = &faces;
		lumps[LUMP_LIGHTING] = &lighting;
		lumps[LUMP_CLIPNODES] = &clipnodes;
		lumps[LUMP_LEAFS] = &leafs;
		lumps[LUMP_MARKSURFACES] = &marksurfaces;
		lumps[LUMP_EDGES] = &edges;
		lumps[LUMP_SURFEDGES] = &surfedges;
		lumps[LUMP_MODELS] = &models;
		*size = sizeof (dheader_t);
		for (i = 0; i < HEADER_LUMPS; i++)
			*size += (lumps[i]->n + 3) & ~3;
		buf = (byte *) calloc (1, *size);
		header = (dheader_t *) buf;
		header->version = BSP2VERSION_BSP2;
		at = sizeof (dheader_t);
		for (i = 0; i < HEADER_LUMPS; i++)
		{
			header->lumps[i].fileofs = at;
			header->lumps[i].filelen = lumps[i]->n;
			if (lumps[i]->n)
				memcpy (buf + at, lumps[i]->p, lumps[i]->n);
			at += (lumps[i]->n + 3) & ~3;
		}
	}

	Con_DPrintf ("FPA: level %d x %d built in %.0f ms: %d faces, %d leafs, %d nodes, %d pieces\n",
		w, h, (Sys_DoubleTime () - start) * 1000.0, ARR_N (faces, dlface_t), ARR_N (leafs, dl2leaf_t),
		ARR_N (nodes, dl2node_t), fpa_numpieces);
	free (textures.p);
	free (planeindex);
	planeindex = NULL;
	FreeArrays ();
	return buf;
}

// a lit room went dark with its last torch, or glows again: the even light of
// its faces with it (the town has none, its light is the sky's)
void FPA_Relight (void)
{
	msurface_t	*s = cl.worldmodel->surfaces;
	int			w = fpa_level.w, ix, iy, c, i, k;

	if (!fpa_level.depth || fpa_builtserial != fpa_level.serial)
		return;
	for (iy = 0; iy < fpa_level.h; iy++)
		for (ix = 0; ix < w; ix++)
		{
			int		square = (fpa_level.h - 1 - iy) * w + ix;
			byte	light = Light (ix, iy);
			if (builtglow[square] == fpa_level.glow[square])
				continue;
			builtglow[square] = fpa_level.glow[square];
			c = iy * w + ix;
			if (floorface[c] >= 0)
				GL_SetSurfaceLight (s + floorface[c], light);
			if (ceilface[c] >= 0)
				GL_SetSurfaceLight (s + ceilface[c], light);
			for (i = 0; i < numwalls[c]; i++)
				GL_SetSurfaceLight (s + firstwall[c] + i, light);
			for (k = 0; k < fpa_numpieces; k++)
				for (i = 0; i < 4 && fpa_pieces[k].square == square; i++)
					GL_SetSurfaceLight (s + fpa_pieces[k].firstface + i, light);
		}
}

/*
=============
A letter as a sprite standing upright, facing the eye: the console font's
glyph (gfx.wad conchars, 8 x 8) blown up to size units, its ink in the
palette color given, its shadow kept.
"fpa_glyph_<code hex>_<palette index>_<size>.spr"
=============
*/
static byte *BuildGlyph (const char *name, int *size)
{
	int				code, color, units, x, y, scale;
	byte			*chars, *buf, *pix, *rgb;
	dsprite_t		*spr;
	dspriteframe_t	*frame;
	lumpinfo_t		*info;

	if (sscanf (name, "fpa_glyph_%x_%d_%d", &code, &color, &units) != 3 || units < 8 || units > 256)
		return NULL;
	chars = (byte *) W_GetLumpName ("conchars", &info);
	if (!chars)
		return NULL;
	scale = units / 8;
	units = scale * 8;
	*size = sizeof (dsprite_t) + sizeof (dspriteframetype_t) + sizeof (dspriteframe_t) + units * units;
	buf = (byte *) calloc (1, *size);
	spr = (dsprite_t *) buf;
	spr->ident = IDSPRITEHEADER;
	spr->version = SPRITE_VERSION;
	spr->type = SPR_VP_PARALLEL_UPRIGHT;
	spr->boundingradius = units;
	spr->width = spr->height = units;
	spr->numframes = 1;
	spr->synctype = ST_SYNC;
	((dspriteframetype_t *) (spr + 1))->type = SPR_SINGLE;
	frame = (dspriteframe_t *) ((byte *) (spr + 1) + sizeof (dspriteframetype_t));
	frame->origin[0] = -units / 2;
	frame->origin[1] = units;
	frame->width = frame->height = units;
	pix = (byte *) (frame + 1);
	for (y = 0; y < units; y++)
		for (x = 0; x < units; x++)
		{
			byte p = chars[((code & 255) / 16 * 8 + y / scale) * 128 + (code & 255) % 16 * 8 + x / scale];
			rgb = (byte *) &d_8to24table[p];
			pix[y * units + x] = !p ? 255 : rgb[0] + rgb[1] + rgb[2] > 180 ? (byte) color : p;
		}
	return buf;
}

/*
=============
FPA_CheckLevel_f: testing aid. The built map against the level the server
sent, square by square: solid where Angband has rock and open elsewhere, in
the drawn hull (hull 0) and the clip hulls (1 the player, 2 the large), a
clip hull's wall grown by its half width, and the town's sky above.
=============
*/
int SV_HullPointContents (hull_t *hull, int num, vec3_t p);	// world.c

static int CheckPoint (int hull, float x, float y, float z, qboolean solid, int ix, int iy, const char *what)
{
	static int shown;
	vec3_t p;
	int c;
	p[0] = x; p[1] = y; p[2] = z;
	c = SV_HullPointContents (&sv.worldmodel->hulls[hull], sv.worldmodel->hulls[hull].firstclipnode, p);
	if ((c == CONTENTS_SOLID) == solid)
		return 0;
	if (shown++ < 10)
		Con_Printf ("  square %d,%d '%c': hull %d %s is %s\n", ix, fpa_level.h - 1 - iy,
			Square (ix, iy), hull, what, solid ? "open" : "solid");
	return 1;
}

void FPA_CheckLevel_f (void)
{
	static const int dx[4] = {1, -1, 0, 0}, dy[4] = {0, 0, 1, -1};
	int ix, iy, d, hull, bad = 0, n = 0;
	if (!sv.active || !sv.worldmodel || !FPA_IsLevel (sv.worldmodel->name) || fpa_builtserial != fpa_level.serial)
	{
		Con_Printf ("fpa_checklevel: no Angband level loaded\n");
		return;
	}
	for (iy = 0; iy < fpa_level.h; iy++)
		for (ix = 0; ix < fpa_level.w; ix++)
		{
			float cx = (ix + 0.5f) * FPA_SQUARE, cy = (iy + 0.5f) * FPA_SQUARE;
			qboolean wall = Solid (ix, iy);
			n++;
			bad += CheckPoint (0, cx, cy, FPA_HEIGHT / 2, wall, ix, iy, "centre");
			for (hull = 1; hull <= 2; hull++)
				bad += CheckPoint (hull, cx, cy, 24, wall, ix, iy, "centre");
			if (wall)
				continue;
			// the town's sky, the dungeon's rock above the ceiling
			bad += CheckPoint (0, cx, cy, FPA_HEIGHT + 32, fpa_level.depth > 0, ix, iy, "above");
			// a clip hull keeps its half width from a wall, no more
			for (d = 0; d < 4; d++)
			{
				if (!Solid (ix + dx[d], iy + dy[d]))
					continue;
				for (hull = 1; hull <= 2; hull++)
				{
					float e = hull == 1 ? 16 : 32, edge = FPA_SQUARE / 2;
					bad += CheckPoint (hull, cx + dx[d] * (edge - e - 1), cy + dy[d] * (edge - e - 1), 24, false, ix, iy, "near wall");
					bad += CheckPoint (hull, cx + dx[d] * (edge - e + 1), cy + dy[d] * (edge - e + 1), 24, true, ix, iy, "at wall");
				}
			}
		}
	Con_Printf ("fpa_checklevel: %d x %d, depth %d: %d squares, %d wrong\n", fpa_level.w, fpa_level.h, fpa_level.depth, n, bad);
}

byte *FPA_MakeModel (const char *name, int *size)
{
	if (!strcmp (name, "maps/" FPA_LEVEL_MAP ".bsp") && fpa_level.serial)
		return BuildLevel (size);
	if (!strncmp (name, "fpa_glyph_", 10))
		return BuildGlyph (name, size);
	return NULL;
}
