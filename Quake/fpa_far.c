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
#include "fpa_water.h"

#define FAR_N		160			// corners a ring keeps each way (gl_shaders.h too)
#define FAR_HALF	72			// squares drawn each way from its middle: whole patches of 8
#define FAR_LEVELS	9			// the last ring's edge is 10.5 km off
#define FAR_JOIN	2600.f		// how far from the fine land its edge still tells

typedef struct
{
	int		at[2];				// its middle, in its own squares; even
	qboolean	on;
	float	z[FAR_N * FAR_N];	// by the corner's number modulo FAR_N
} farring_t;

static farring_t	far_rings[FAR_LEVELS];
static float		*far_edge[2];		// the fine land's edge, counterclockwise from its first corner: its heights, and those smoothed
static int			far_edges;
static float		far_box[4];			// the fine land: x0, y0, x1, y1
static struct
{
	int			n;				// corners each way
	float		org, cell, sea, lake, lakebox[4];
	float		(*v)[3];		// each corner's height, and how much the small hills and the rock rise and fall there
	short		(*seen)[8];		// for the shader: the way to the nearest road, forest, fields; swamp, stone, hills
	char		name[MAX_QPATH];
	qboolean	sent;
} far_map;
static GLuint		far_mapped;
static GLuint		far_heights, far_shades;	// each ring's heights; how high the hills' shadow stands over each corner
static int			far_shaded;
qboolean			fpa_far;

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
	float	u[2] = {(x - far_map.org) / far_map.cell, (y - far_map.org) / far_map.cell}, w[2][4];
	int		i, j, k, at[2];

	for (k = 0; k < 2; k++)
	{
		float	f;
		u[k] = CLAMP (1.f, u[k], far_map.n - 2.01f);
		at[k] = (int) u[k];
		f = u[k] - at[k];
		w[k][0] = (1.f - f) * (1.f - f) * (1.f - f) / 6.f;
		w[k][1] = (4.f - 6.f * f * f + 3.f * f * f * f) / 6.f;
		w[k][3] = f * f * f / 6.f;
		w[k][2] = 1.f - w[k][0] - w[k][1] - w[k][3];
	}
	out[0] = out[1] = out[2] = 0.f;
	for (j = 0; j < 4; j++)
		for (i = 0; i < 4; i++)
			VectorMA (out, w[0][i] * w[1][j], far_map.v[(at[1] + j - 1) * far_map.n + at[0] + i - 1], out);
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

// how high the land is at a corner
static float FarMake (float x, float y)
{
	float	px = CLAMP (far_box[0], x, far_box[2]), py = CLAMP (far_box[1], y, far_box[3]), dx = x - px, dy = y - py, d = sqrtf (dx * dx + dy * dy), z, e, t;
	int		w = fpa_land.w, h = fpa_land.h, i;
	float	inside = 0.f;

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
	if (inside > 0.f)
		return e - q_min (inside * 0.6f, 60.f);
	z = FarSmooth (0.f, 420.f, d);
	e = e * (1.f - z) + (far_edge[1][i] * (1.f - t) + far_edge[1][(i + 1) % far_edges] * t) * z;
	t = FarSmooth (0.f, FAR_JOIN, d);
	z = e * (1.f - t) + t * FarHills (x, y);
	return z + FarSmooth (0.f, 260.f, d) * (26.f * (FarNoise (x, y, 420.f, 9) - 0.5f) + 9.f * (FarNoise (x, y, 130.f, 10) - 0.5f) + 2.4f * (FarNoise (x, y, 45.f, 11) - 0.5f));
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
			z[y * far_held.w + x] = FarMake ((far_held.at[0] + x) * (float) FPA_FAR_CELL, (far_held.at[1] + y) * (float) FPA_FAR_CELL);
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
	return FarMake (x * (float) FPA_FAR_CELL, y * (float) FPA_FAR_CELL);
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

// the lake's or the sea's surface, FPA_NO_LAND where it is dry
float FPA_FarWater (float x, float y)
{
	const float	*b = far_map.lakebox;
	float		z = x > b[0] && y > b[1] && x < b[2] && y < b[3] ? far_map.lake : far_map.sea;
	return FPA_FarZ (x, y) < z ? z : FPA_NO_LAND;
}

/*
=============
FPA_FarStart

After the fine land is loaded; the land is wide when the map has a .far file
=============
*/
void FPA_FarStart (const qmodel_t *world)
{
	int		i, k, w = fpa_land.w, h = fpa_land.h;

	if (world && strcmp (far_map.name, world->name))
	{	// "FPF1", corners each way, units between them, the sea's height, the lake's, the lake's box; worldmap.py
		char	name[MAX_QPATH];
		byte	*file;
		free (far_map.v);
		free (far_map.seen);
		memset (&far_map, 0, sizeof (far_map));
		q_strlcpy (far_map.name, world->name, sizeof (far_map.name));
		COM_StripExtension (world->name, name, sizeof (name));
		COM_AddExtension (name, ".far", sizeof (name));
		file = COM_LoadMallocFile (name, NULL);
		if (file)
		{
			memcpy (&i, file + 4, 4);
			if (!memcmp (file, "FPF1", 4) && i > 3 && i <= 4096 && com_filesize >= 36 + i * i * 28)
			{
				far_map.n = i;
				memcpy (&far_map.cell, file + 8, 28);
				far_map.org = -0.5f * (i - 1) * far_map.cell;
				far_map.v = (float (*)[3]) malloc (i * i * 12);
				far_map.seen = (short (*)[8]) malloc (i * i * 16);
				memcpy (far_map.v, file + 36, i * i * 12);
				memcpy (far_map.seen, file + 36 + i * i * 12, i * i * 16);
			}
			else
				Con_Warning ("%s is no wide land\n", name);
			free (file);
		}
	}
	fpa_far = fpa_land.on && far_map.n;
	for (i = 0; i < FAR_LEVELS; i++)
		far_rings[i].on = false;
	if (!fpa_far)
		return;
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
		for (i = 0; i < 2; i++)
		{
			GLuint	*tex = i ? &far_shades : &far_heights;
			glGenTextures (1, tex);
			GL_BindNative (GL_TEXTURE0, GL_TEXTURE_2D_ARRAY, *tex);
			GL_ObjectLabelFunc (GL_TEXTURE, *tex, -1, i ? "fpa far shadows" : "fpa far land");
			GL_TexImage3DFunc (GL_TEXTURE_2D_ARRAY, 0, GL_R32F, FAR_N, FAR_N, FAR_LEVELS, 0, GL_RED, GL_FLOAT, NULL);
			glTexParameteri (GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAX_LEVEL, 0);
			glTexParameteri (GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
			glTexParameteri (GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
			glTexParameteri (GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_REPEAT);
			glTexParameteri (GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_REPEAT);
		}
	if (!far_map.sent)
	{
		short	*b = (short *) malloc (far_map.n * far_map.n * 8);
		if (!far_mapped)
			glGenTextures (1, &far_mapped);
		GL_BindNative (GL_TEXTURE0, GL_TEXTURE_2D_ARRAY, far_mapped);
		GL_TexImage3DFunc (GL_TEXTURE_2D_ARRAY, 0, GL_RGBA16_SNORM, far_map.n, far_map.n, 2, 0, GL_RGBA, GL_SHORT, NULL);
		for (k = 0; k < 2; k++)
		{
			for (i = 0; i < far_map.n * far_map.n; i++)
				memcpy (b + i * 4, &far_map.seen[i][k * 4], 8);
			GL_TexSubImage3DFunc (GL_TEXTURE_2D_ARRAY, 0, 0, 0, k, far_map.n, far_map.n, 1, GL_RGBA, GL_SHORT, b);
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
				r->z[FAR_MOD (y) * FAR_N + FAR_MOD (x)] = FarMake (x * cell, y * cell);
			}
		// what changed, in whole columns and rows
		GL_BindNative (GL_TEXTURE0, GL_TEXTURE_2D_ARRAY, far_heights);
		if (!r->on || abs (to[0] - r->at[0]) + abs (to[1] - r->at[1]) > 16)
			GL_TexSubImage3DFunc (GL_TEXTURE_2D_ARRAY, 0, 0, 0, i, FAR_N, FAR_N, 1, GL_RED, GL_FLOAT, r->z);
		else
		{
			n = to[0] - r->at[0];
			glPixelStorei (GL_UNPACK_ROW_LENGTH, FAR_N);
			for (k = 0; k < abs (n); k++)
			{
				x = FAR_MOD (n > 0 ? to[0] + FAR_N / 2 - 1 - k : to[0] - FAR_N / 2 + k);
				GL_TexSubImage3DFunc (GL_TEXTURE_2D_ARRAY, 0, x, 0, i, 1, FAR_N, 1, GL_RED, GL_FLOAT, r->z + x);
			}
			glPixelStorei (GL_UNPACK_ROW_LENGTH, 0);
			n = to[1] - r->at[1];
			for (k = 0; k < abs (n); k++)
			{
				y = FAR_MOD (n > 0 ? to[1] + FAR_N / 2 - 1 - k : to[1] - FAR_N / 2 + k);
				GL_TexSubImage3DFunc (GL_TEXTURE_2D_ARRAY, 0, 0, y, i, FAR_N, 1, 1, GL_RED, GL_FLOAT, r->z + y * FAR_N);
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
		GL_Uniform4fFunc (1, sun[0], sun[1], sun[2], 0.f);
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
	float		u = (x - far_map.org) / far_map.cell, v = (y - far_map.org) / far_map.cell, share[4];
	int			k, ix = (int) u, iy = (int) v;

	if (ix < 1 || iy < 1 || ix > far_map.n - 3 || iy > far_map.n - 3)
		return false;
	u -= ix; v -= iy;
	share[0] = (1.f - u) * (1.f - v); share[1] = u * (1.f - v); share[2] = (1.f - u) * v; share[3] = u * v;
	for (k = 0; k < 8; k++)
		s[k] = (share[0] * far_map.seen[iy * far_map.n + ix][k] + share[1] * far_map.seen[iy * far_map.n + ix + 1][k]
			+ share[2] * far_map.seen[(iy + 1) * far_map.n + ix][k] + share[3] * far_map.seen[(iy + 1) * far_map.n + ix + 1][k]) / 32767.f;
	return true;
}

qboolean FPA_FarGrows (float x, float y)
{
	float	s[8], z;

	if (!fpa_far || (x > far_box[0] && x < far_box[2] && y > far_box[1] && y < far_box[3]))
		return true;
	if (!FarSeen (x, y, s) || s[0] * s[0] + s[1] * s[1] < 0.019f * 0.019f)
		return false;		// a road: 60 units each side of its middle (gl_shaders.h fpa_far_fragment_shader)
	z = FPA_FarZ (x, y);
	return z < 9000.f && FPA_FarWater (x, y) == FPA_NO_LAND && FPA_FarWater (x + 24.f, y) == FPA_NO_LAND && FPA_FarWater (x, y + 24.f) == FPA_NO_LAND
		&& s[4] < 0.3f + 0.7f * FarNoise (x, y, 60.f, 31);
}

qboolean FPA_FarWood (float x, float y, fpawood_t *w)
{
	float		m[3], z, slope[2], copse, s[8];

	if ((x > far_box[0] - 160.f && x < far_box[2] + 160.f && y > far_box[1] - 160.f && y < far_box[3] + 160.f) || !FarSeen (x, y, s))
		return false;
	if (s[0] * s[0] + s[1] * s[1] < 0.045f * 0.045f || FPA_FarWater (x, y) != FPA_NO_LAND)
		return false;		// a road's verge, or water
	FarMap (x, y, m);
	z = FPA_FarZ (x, y);
	slope[0] = (FPA_FarZ (x + 60.f, y) - z) / 60.f;
	slope[1] = (FPA_FarZ (x, y + 60.f) - z) / 60.f;
	z += 1800.f * (FarNoise (x, y, 2200.f, 20) - 0.5f);
	copse = FarSmooth (0.66f, 0.76f, 0.7f * FarNoise (x, y, 2400.f, 21) + 0.3f * FarNoise (x, y, 700.f, 22));
	w->thick = 0.006f + 0.30f * copse * (1.f - s[3]) + 0.92f * s[2] * (0.55f + 0.45f * FarSmooth (0.25f, 0.45f, FarNoise (x, y, 900.f, 23)));
	w->thick += 0.55f * FarSmooth (0.12f, 0.3f, s[5]) * FarSmooth (0.35f, 0.55f, FarNoise (x, y, 1900.f, 24)) * (1.f - s[3]);		// the mountains' feet, up to where trees stop
	w->thick = w->thick * (1.f - s[3] * 0.9f) * (1.f - s[4]) + 0.035f * s[4];
	w->thick *= FarSmooth (9500.f, 6500.f, z) * FarSmooth (0.95f, 0.7f, sqrtf (slope[0] * slope[0] + slope[1] * slope[1]));
	w->spruce = CLAMP (0.04f, 0.12f + FarSmooth (20000.f, 75000.f, y) * 0.65f + z / 9000.f + 0.5f * (FarNoise (x, y, 3000.f, 25) - 0.5f), 0.97f);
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
	float			in[4] = {0.f, 0.f, 0.f, 0.f};

	if (!fpa_far || !far_heights || !glprogs.fpa_far)
		return;
	for (i = 0; i < FAR_LEVELS; i++)
	{
		farring_t	*r = &far_rings[i];
		float		cell = (float) (FPA_FAR_CELL << i), wide = cell * FPA_LAND_PATCH;
		for (y = -FAR_HALF; y < FAR_HALF; y += FPA_LAND_PATCH)
			for (x = -FAR_HALF; x < FAR_HALF; x += FPA_LAND_PATCH)
			{
				vec3_t	lo = {(r->at[0] + x) * cell, (r->at[1] + y) * cell, -3000.f}, hi = {lo[0] + wide, lo[1] + wide, 40000.f};
				if ((lo[0] >= in[0] && lo[1] >= in[1] && hi[0] <= in[2] && hi[1] <= in[3])
					|| (lo[0] >= far_box[0] + 64.f && lo[1] >= far_box[1] + 64.f && hi[0] <= far_box[2] - 64.f && hi[1] <= far_box[3] - 64.f)
					|| R_CullBox (lo, hi))
					continue;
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
	GL_Uniform4fvFunc (1, 1, far_map.lakebox);
	GL_Uniform4fFunc (2, far_map.sea, far_map.lake, far_map.org, far_map.cell * far_map.n);
	FPA_GrassLightUse (9);
	FPA_DrawPatches (sent, n, 2);
	GL_EndGroup ();
}
