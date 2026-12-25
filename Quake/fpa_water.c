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
#define WATER_GRAVITY	275.f		// units a second a second
#define WATER_ROUGH		0.0746f		// Manning's friction, a weedy, stony bed (n 0.05), for units

typedef struct { float at[2], r, flow, level; } spring_t;	// flow cubic units a second; 0: a way out, down to level

static struct
{
	qboolean	on;
	int			w, h;				// corners
	float		*d, *qx, *qy;		// depth; what runs to the next corner east, north, square units a second
	float		(*show)[4];			// as drawn: surface, depth, speed east and north
	byte		*home;				// wet as the map was made: its bed holds water
	int			(*row)[2];			// each row's first and last wet corner
	spring_t	spring[8];
	int			springs;
	double		time;
	float		slow;				// seconds since the rain and the soaking were last counted
	float		rain, table;
} fpa_water;

GLuint			fpa_watertexture;
static GLuint	fpa_mirrortexture, fpa_mirrorlight;	// what stands in it and what light falls on it, for a quarter of the pixels
static int		fpa_wateronw, fpa_wateronh;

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

static void FPA_WaterStep (float dt)
{
	int		x, y, i, k, w = fpa_water.w, h = fpa_water.h;
	float	*d = fpa_water.d, *qx = fpa_water.qx, *qy = fpa_water.qy, (*v)[4] = fpa_land.v, k1 = dt / FPA_LAND_CELL;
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
				qx[i] = d[i] > 0.f || d[i + 1] > 0.f ? FPA_WaterFace (qx[i], v[i][0], d[i], v[i + 1][0], d[i + 1], dt) : 0.f;
			if (y < h - 1)
				qy[i] = d[i] > 0.f || d[i + w] > 0.f ? FPA_WaterFace (qy[i], v[i][0], d[i], v[i + w][0], d[i + w], dt) : 0.f;
		}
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
						d[i] = q_min (d[i], q_max (s->level - v[i][0], 0.f));
					else if (v[i][0] < s->level)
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
FPA_WaterSlow

What rain, the ground water and the ground do to it, a second at a time. Rain runs together in
what was dug; a hole deeper than the ground water stands fills from below; and what lies on
ground that was dry soaks away.
=============
*/
static void FPA_WaterSlow (float t)
{
	int		x, y, i;

	for (y = 1, i = fpa_water.w; y < fpa_water.h - 1; y++)
	{
		qboolean	any = fpa_water.row[y][1] >= 0;
		for (x = 0; x < fpa_water.w; x++, i++)
		{
			float	*v = fpa_land.v[i], *d = &fpa_water.d[i], deep = v[3] - v[0], under;
			if (*d > 0.f && !fpa_water.home[i])
				*d = q_max (*d - t * (*d < 0.25f ? 0.03f : 0.002f), 0.f);
			if (deep < 1.f || fpa_water.home[i])
				continue;
			*d += t * fpa_water.rain * 0.0056f * q_min (deep / 8.f, 1.f);
			under = v[3] - (75.f - 45.f * fpa_water.table) - v[0] - *d;		// 1.1 to 2.7 m down
			if (under > 0.f)
				*d += t * q_min (under * 0.02f, 0.06f);
			any = any || *d > 0.f;
		}
		if (any)
			FPA_WaterRow (y);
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
	free (fpa_water.qx);
	free (fpa_water.qy);
	free (fpa_water.show);
	free (fpa_water.home);
	free (fpa_water.row);
	memset (&fpa_water, 0, sizeof (fpa_water));
	if (!fpa_land.on)
		return;
	fpa_water.on = true;
	fpa_water.w = fpa_land.w + 1;
	fpa_water.h = fpa_land.h + 1;
	fpa_water.d = (float *) calloc (n, sizeof (float));
	fpa_water.qx = (float *) calloc (n, sizeof (float));
	fpa_water.qy = (float *) calloc (n, sizeof (float));
	fpa_water.home = (byte *) calloc (n, 1);
	fpa_water.show = (float (*)[4]) calloc (n, sizeof (*fpa_water.show));
	fpa_water.row = (int (*)[2]) malloc (fpa_water.h * sizeof (*fpa_water.row));
	fpa_water.time = -1.0;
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

/*
=============
FPA_WaterShow

As drawn: eased, so a wave a square wide isn't a jerk; and past its edge the surface goes on
level under the bank, so it meets the land where it should and not at a square's corner
=============
*/
static void FPA_WaterShow (void)
{
	int		x, y, i, j, k, w = fpa_water.w, h = fpa_water.h, x0 = w, x1 = -1, y0 = h, y1 = -1;

	for (y = 0, i = 0; y < h; y++)
		for (x = 0; x < w; x++, i++)
		{
			float	*s = fpa_water.show[i], d = fpa_water.d[i], hf = q_max (d, 1.f);	// speed is what runs over how deep
			if (d <= 0.f && s[1] <= 0.f)
				continue;
			s[1] += (d - s[1]) * 0.35f;
			if (s[1] < WATER_WET && d < WATER_WET)
				s[1] = 0.f;
			s[2] += (((x ? fpa_water.qx[i - 1] : 0.f) + fpa_water.qx[i]) * 0.5f / hf - s[2]) * 0.2f;
			s[3] += (((y ? fpa_water.qy[i - w] : 0.f) + fpa_water.qy[i]) * 0.5f / hf - s[3]) * 0.2f;
			x0 = q_min (x0, x); x1 = q_max (x1, x);
			y0 = q_min (y0, y); y1 = q_max (y1, y);
		}
	for (y = 0, i = 0; y < h; y++)
		for (x = 0; x < w; x++, i++)
		{
			float	*s = fpa_water.show[i], z = fpa_land.v[i][0], sum = 0.f;
			int		n = 0;
			if (s[1] > 0.f)
			{
				s[0] = z + s[1];
				continue;
			}
			s[0] = z - 3.f;
			if (x < x0 - 1 || x > x1 + 1 || y < y0 - 1 || y > y1 + 1)
				continue;
			for (k = 0; k < 9; k++)
			{
				int		xx = x + k % 3 - 1, yy = y + k / 3 - 1;
				if (xx < 0 || yy < 0 || xx >= w || yy >= h)
					continue;
				j = yy * w + xx;
				if (fpa_water.show[j][1] > 0.f)
				{
					sum += fpa_land.v[j][0] + fpa_water.show[j][1];
					n++;
				}
			}
			if (n)
				s[0] = q_min (sum / n, z - 0.02f);
		}
}

void FPA_WaterFrame (float rain, float table)
{
	int		n;

	if (!fpa_water.on)
		return;
	fpa_water.rain = rain;
	fpa_water.table = table;
	if (fpa_water.time < 0.0 || cl.time < fpa_water.time || cl.time > fpa_water.time + 0.5)
		fpa_water.time = cl.time - WATER_STEP;
	for (n = 0; n < 4 && cl.time >= fpa_water.time + WATER_STEP; n++, fpa_water.time += WATER_STEP)
	{
		FPA_WaterStep (WATER_STEP);
		if ((fpa_water.slow += WATER_STEP) >= 1.f)
		{
			FPA_WaterSlow (fpa_water.slow);
			fpa_water.slow = 0.f;
		}
	}
	if (n || !fpa_watertexture || fpa_wateronw != fpa_water.w || fpa_wateronh != fpa_water.h)
	{
		FPA_WaterShow ();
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
		else
			glTexSubImage2D (GL_TEXTURE_2D, 0, 0, 0, fpa_water.w, fpa_water.h, GL_RGBA, GL_FLOAT, fpa_water.show);
	}
	GL_BindNative (GL_TEXTURE26, GL_TEXTURE_2D, fpa_watertexture);
}

float FPA_WaterZ (float x, float y)
{
	int		ix, iy, k;
	float	sum = 0.f, all = 0.f;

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
		sum += share * (fpa_land.v[i][0] + fpa_water.d[i]);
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

A body floats: the eyes stay a hand above the water. Swimming ahead while looking well
down, one dives (sv_user.c).
=============
*/
qboolean FPA_Float (edict_t *ent, float *rise)
{
	float	z = FPA_WaterZ (ent->v.origin[0], ent->v.origin[1]);

	if (z == FPA_NO_LAND)
		return false;
	z += 5.f - ent->v.origin[2] - ent->v.view_ofs[2];
	*rise = CLAMP (-60.f, z * 4.f, 60.f);
	return true;
}

float FPA_WadeScale (edict_t *ent)
{
	float	z = FPA_WaterZ (ent->v.origin[0], ent->v.origin[1]);
	return z == FPA_NO_LAND ? 1.f : 1.f - 0.5f * CLAMP (0.f, (z - ent->v.origin[2] - ent->v.mins[2]) / 28.f, 1.f);
}

static GLuint FPA_MirrorBuffer (void)
{
	static GLuint	fbo;
	static int		w, h;
	static const GLenum	both[2] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT0 + 1};
	int				i;

	if (!fbo)
		GL_GenFramebuffersFunc (1, &fbo);
	if (w != (vid.width + 1) / 2 || h != (vid.height + 1) / 2)
	{
		w = (vid.width + 1) / 2;
		h = (vid.height + 1) / 2;
		GL_BindFramebufferFunc (GL_FRAMEBUFFER, fbo);
		for (i = 0; i < 2; i++)
		{
			GLuint	*tex = i ? &fpa_mirrorlight : &fpa_mirrortexture;
			if (!*tex)
				glGenTextures (1, tex);
			GL_BindNative (GL_TEXTURE27 + i, GL_TEXTURE_2D, *tex);
			glTexImage2D (GL_TEXTURE_2D, 0, GL_RGBA16F, w, h, 0, GL_RGBA, GL_FLOAT, NULL);
			glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
			glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
			glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
			GL_FramebufferTexture2DFunc (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + i, GL_TEXTURE_2D, *tex, 0);
		}
		GL_DrawBuffersFunc (2, both);
	}
	return fbo;
}

void FPA_DrawWater (void)
{
	static const GLfloat	none[4] = {0.f, 0.f, 0.f, 0.f};
	GLint			view[4], target;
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
			if (R_CullBox (lo, hi))
				continue;
			sent[n][0] = x * FPA_LAND_PATCH;
			sent[n][1] = y * FPA_LAND_PATCH;
			n++;
		}
	if (!n)
		return;
	GL_BeginGroup ("fpa water");
	FPA_LandBind ();
	GL_BindNative (GL_TEXTURE26, GL_TEXTURE_2D, fpa_watertexture);
	// first what stands in it, half as wide and high: a ray for each pixel is most of its cost
	glGetIntegerv (GL_VIEWPORT, view);
	glGetIntegerv (GL_DRAW_FRAMEBUFFER_BINDING, &target);
	GL_BindFramebufferFunc (GL_FRAMEBUFFER, FPA_MirrorBuffer ());
	glViewport (0, 0, (view[2] + 1) / 2, (view[3] + 1) / 2);
	GL_ClearBufferfvFunc (GL_COLOR, 0, none);
	GL_UseProgram (glprogs.fpa_mirror);
	GL_SetState (GLS_BLEND_OPAQUE | GLS_NO_ZTEST | GLS_NO_ZWRITE | GLS_CULL_NONE | GLS_ATTRIBS (0));
	FPA_DrawPatches (sent, n);
	GL_BindFramebufferFunc (GL_FRAMEBUFFER, target);
	glViewport (view[0], view[1], view[2], view[3]);

	GL_UseProgram (glprogs.fpa_water);
	GL_BindNative (GL_TEXTURE27, GL_TEXTURE_2D, fpa_mirrortexture);
	GL_BindNative (GL_TEXTURE28, GL_TEXTURE_2D, fpa_mirrorlight);
	GL_Uniform2fFunc (0, view[0], view[1]);
	GL_SetState (GLS_BLEND_ALPHA | GLS_CULL_NONE | GLS_ATTRIBS (0));
	FPA_DrawPatches (sent, n);
	GL_EndGroup ();
}
