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
	free (file);
	fpa_land.highest = FPA_NO_LAND;
	fpa_land.on = true;
	FPA_LandChanged (0, 0, w, h);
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
		return FPA_NO_LAND;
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
		return;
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

void FPA_LandClip (vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end, trace_t *trace)
{
	float	r = q_min (FPA_FEET, -mins[0]), foot = mins[2], d[3], len, least, t0 = 0.f, t1 = 0.f, at[2], n[3], l;
	int		i, k, steps;

	if (!fpa_land.on || q_min (start[2], end[2]) + foot > fpa_land.highest + 1.f)
		return;
	VectorSubtract (end, start, d);
	len = sqrt (d[0] * d[0] + d[1] * d[1]);
	least = q_min (start[2] + foot - FPA_LandUnder (start[0], start[1], r), FPA_LAND_EPS) - 0.004f;
	steps = CLAMP (1, (int) ceil (len * trace->fraction / 3.f), 8192);
	for (i = 1; i <= steps; i++, t0 = t1)
	{
		t1 = trace->fraction * i / steps;
		if (start[2] + d[2] * t1 + foot - FPA_LandUnder (start[0] + d[0] * t1, start[1] + d[1] * t1, r) < least)
			break;
	}
	if (i > steps)
		return;
	for (k = 0; k < 14; k++)
	{
		float	t = (t0 + t1) * 0.5f;
		if (start[2] + d[2] * t + foot - FPA_LandUnder (start[0] + d[0] * t, start[1] + d[1] * t, r) < least)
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
	n[0] = FPA_LandUnder (at[0] - 0.5f, at[1], r) - FPA_LandUnder (at[0] + 0.5f, at[1], r);
	n[1] = FPA_LandUnder (at[0], at[1] - 0.5f, r) - FPA_LandUnder (at[0], at[1] + 0.5f, r);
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
	float	z = FPA_LandUnder (ent->v.origin[0], ent->v.origin[1], q_min (FPA_FEET, -ent->v.mins[0])) + FPA_LAND_EPS, foot = ent->v.origin[2] + ent->v.mins[2];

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
The land on the card: a texture of every corner's height and slopes, one of its ground, and
squares of FPA_LAND_PATCH to be drawn, each two triangles, their corners made from their
numbers (gl_shaders.h fpa_land_vertex_shader). Drawn in the world's own passes
(r_world.c R_DrawBrushModels) by the world's own fragment shader, so it is lit as the world is.
=============
*/
#define FPA_LAND_PATCH	8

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
	FPA_LandRelight (u[0], u[1], u[2], u[3]);
	u[0] = u[1] = 1 << 20;
	u[2] = u[3] = -1;
}

void FPA_DrawLand (int pass)
{
	static float	(*sent)[4];
	static int		room;
	int				x, y, i, n = 0, pw = (fpa_land.w + FPA_LAND_PATCH - 1) / FPA_LAND_PATCH, ph = (fpa_land.h + FPA_LAND_PATCH - 1) / FPA_LAND_PATCH;
	unsigned		state = GLS_CULL_BACK | GLS_ATTRIBS (0) | GLS_BLEND_OPAQUE;
	texture_t		*turf = NULL;
	GLuint			buf;
	GLbyte			*ofs;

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
	GL_BindNative (GL_TEXTURE24, GL_TEXTURE_2D, fpa_landtexture);
	GL_BindNative (GL_TEXTURE25, GL_TEXTURE_2D, fpa_landmats);
	GL_Upload (GL_SHADER_STORAGE_BUFFER, sent, n * sizeof (*sent), &buf, &ofs);
	GL_BindBufferRange (GL_SHADER_STORAGE_BUFFER, 2, buf, (GLintptr) ofs, n * sizeof (*sent));
	GL_BindBuffer (GL_ELEMENT_ARRAY_BUFFER, fpa_landindexes);
	GL_DrawElementsInstancedFunc (GL_TRIANGLES, FPA_LAND_PATCH * FPA_LAND_PATCH * 6, GL_UNSIGNED_SHORT, NULL, n);
	GL_EndGroup ();
}
