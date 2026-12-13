/*
Copyright (C) 1996-2001 Id Software, Inc.
Copyright (C) 2002-2009 John Fitzgibbons and others
Copyright (C) 2010-2014 QuakeSpasm developers

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.

See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.

*/
// r_light.c

#include "quakedef.h"

extern cvar_t r_flatlightstyles; //johnfitz
extern cvar_t r_lerplightstyles;
extern cvar_t r_dynamic;

gpulightbuffer_t r_lightbuffer;

/*
==================
R_AnimateLight
==================
*/
void R_AnimateLight (void)
{
	int			i,j,k,n;
	double		f,base;

//
// light animations
// 'm' is normal light, 'a' is no light, 'z' is double bright
	f = cl.time * 10.0;
	base = floor(f);
	i = (int)base;
	f -= base;
	if (!r_lerplightstyles.value)
		f = 0.0;

	for (j=0 ; j<MAX_LIGHTSTYLES ; j++)
	{
		if (!cl_lightstyle[j].length)
		{
			d_lightstylevalue[j] = 256;
			r_lightbuffer.lightstyles[j] = 1.f;
			continue;
		}
		//johnfitz -- r_flatlightstyles
		if (r_flatlightstyles.value == 2)
			k = n = cl_lightstyle[j].peak - 'a';
		else if (r_flatlightstyles.value == 1 || !r_dynamic.value)
			k = n = cl_lightstyle[j].average - 'a';
		else
		{
			k = i % cl_lightstyle[j].length;
			n = k + 1;
			if (n == cl_lightstyle[j].length)
				n = 0;
			k = cl_lightstyle[j].map[k] - 'a';
			n = cl_lightstyle[j].map[n] - 'a';
		}
		// only interpolate abrupt changes (e.g. flickering light in e1m1) if r_lerplightstyles >= 2
		if (r_lerplightstyles.value < 2.f && abs(n - k) >= ('m' - 'a') / 2)
			n = k;
		d_lightstylevalue[j] = (int)(k*22 + (n-k)*22*f);
		r_lightbuffer.lightstyles[j] = (k + (n-k)*f) * (22.f/256.f);
		//johnfitz
	}

	if (r_fullbright_cheatsafe)
		r_lightbuffer.lightstyles[0] = 1.f;
}

/*
=============================================================================

DYNAMIC LIGHTS

=============================================================================
*/

static GLuint gl_lightclustertexture;

typedef struct gpu_cluster_inputs_s {
	float		transposed_proj[16];
	float		view_matrix[16];
} gpu_cluster_inputs_t;

/*
=============
GLLight_CreateResources
=============
*/
void GLLight_CreateResources (void)
{
	glGenTextures (1, &gl_lightclustertexture);
	GL_BindNative (GL_TEXTURE0, GL_TEXTURE_3D, gl_lightclustertexture);
	GL_ObjectLabelFunc (GL_TEXTURE, gl_lightclustertexture, -1, "light clusters");
	GL_TexImage3DFunc (GL_TEXTURE_3D, 0, GL_RG32UI, LIGHT_TILES_X, LIGHT_TILES_Y, LIGHT_TILES_Z, 0, GL_RG_INTEGER, GL_UNSIGNED_INT, NULL);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_BASE_LEVEL, 0);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_MAX_LEVEL, 0);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
}

/*
=============
GLLight_DeleteResources
=============
*/
void GLLight_DeleteResources (void)
{
	glDeleteTextures (1, &gl_lightclustertexture);
	gl_lightclustertexture = 0;
}

/*
=============
fpa: the blocking grid

A 3D grid of 8-unit cells over the whole map, solid where the map is solid (or
sky), each solid cell holding the color of the surface on it (the average of its
texture), built when a map loads and kept on the graphics card for the shaders,
which step lights' rays through it so they stop at walls, and bounce light off
the surfaces they meet. In Angband's
generated levels the server's grid will fill it instead. fpa_light_trace 0 turns
tracing off, for comparison.
=============
*/
#define FPA_GRID_CELL	8
#define FPA_PLAIN_COLOR	77		// a solid cell with no surface on it: dull grey
#define FPA_GRID_MAX	512

cvar_t	fpa_light_trace = {"fpa_light_trace", "1", CVAR_NONE};
cvar_t	fpa_bounce = {"fpa_bounce", "2", CVAR_NONE};	// bounce light strength (0 off); 2: twice what Quake's light falloff gives (user's choice, DESIGN.md)
cvar_t	fpa_ao = {"fpa_ao", "1", CVAR_NONE};			// how much shut-in texels darken bounce (0 off)
static GLuint	fpa_gridtexture;
static vec3_t	fpa_gridorigin;
static int		fpa_gridsize[3];
static byte		*fpa_mapcells;		// the map's own cells (rgba), without brush entities
static byte		*fpa_cells;			// what is on the card: the map plus the brush entities shown
static unsigned	fpa_entsig;			// which brush entities are shown, and where
static GLuint	fpa_occtexture;		// how solid the grid is around each cell (for ambient occlusion)

/*
=============
FPA_BuildOpenness

For every cell, the share of solid cells in the 5 x 5 x 5 box around it (40
units), as a smoothly filtered texture: the world shader reads it just in front
of a surface to darken bounce light in corners and nooks (ambient occlusion).
Box sums one axis at a time; redone when the grid changes.
=============
*/
#define FPA_OCC_REACH	2		// cells each side

static void FPA_BuildOpenness (const byte *cells)
{
	int		sx = fpa_gridsize[0], sy = fpa_gridsize[1], sz = fpa_gridsize[2];
	int		n = sx * sy * sz, x, y, z, k, axis, len, stride, i, j, sum;
	byte	*occ, *tmp, *src, *dst;
	int		size[3], step[3];

	occ = (byte *) malloc (n);
	tmp = (byte *) malloc (n);
	for (i = 0; i < n; i++)
		occ[i] = cells[i*4+3] ? 255 : 0;

	size[0] = sx; size[1] = sy; size[2] = sz;
	step[0] = 1; step[1] = sx; step[2] = sx * sy;
	src = occ; dst = tmp;
	for (axis = 0; axis < 3; axis++, src = (src == occ ? tmp : occ), dst = (dst == occ ? tmp : occ))
	{
		len = size[axis];
		stride = step[axis];
		for (z = 0; z < (axis == 2 ? 1 : sz); z++)
			for (y = 0; y < (axis == 1 ? 1 : sy); y++)
				for (x = 0; x < (axis == 0 ? 1 : sx); x++)
				{
					int start = x + y * sx + z * sx * sy;
					for (j = 0; j < len; j++)	// outside the grid counts as solid
					{
						sum = 0;
						for (k = -FPA_OCC_REACH; k <= FPA_OCC_REACH; k++)
						{
							i = j + k;
							sum += (i < 0 || i >= len) ? 255 : src[start + i * stride];
						}
						dst[start + j * stride] = sum / (2 * FPA_OCC_REACH + 1);
					}
				}
	}
	// after three passes the result is in tmp
	if (!fpa_occtexture)
		glGenTextures (1, &fpa_occtexture);
	GL_BindNative (GL_TEXTURE5, GL_TEXTURE_3D, fpa_occtexture);
	GL_ObjectLabelFunc (GL_TEXTURE, fpa_occtexture, -1, "fpa openness");
	glPixelStorei (GL_UNPACK_ALIGNMENT, 1);
	GL_TexImage3DFunc (GL_TEXTURE_3D, 0, GL_R8, sx, sy, sz, 0, GL_RED, GL_UNSIGNED_BYTE, tmp);
	glPixelStorei (GL_UNPACK_ALIGNMENT, 4);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_BASE_LEVEL, 0);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_MAX_LEVEL, 0);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
	free (occ);
	free (tmp);
}

// fpa: the map's fixed lights (classname fpa_light), traced every frame like
// the light the player carries, so they follow every change to the grid
#define FPA_MAX_FIXED	32
typedef struct {
	vec3_t	origin;
	float	radius;
	vec3_t	color;
	int		style;
} fpafixedlight_t;
static fpafixedlight_t	fpa_fixed[FPA_MAX_FIXED];
static int				fpa_numfixed;

/*
=============
FPA_LoadFixedLights

Reads the map's fpa_light entities: "origin", "light" (its reach in units,
as Quake's light entities: 300 if not given), "_color", "style".
=============
*/
static void FPA_LoadFixedLights (void)
{
	char		key[128], value[128];
	const char	*data;
	fpafixedlight_t	l;
	qboolean	isfixed;

	fpa_numfixed = 0;
	if (!cl.worldmodel || !cl.worldmodel->entities)
		return;
	data = cl.worldmodel->entities;
	while ((data = COM_Parse (data)) != NULL && com_token[0] == '{')
	{
		memset (&l, 0, sizeof (l));
		l.radius = 300;
		l.color[0] = l.color[1] = l.color[2] = 1;
		isfixed = false;
		while ((data = COM_Parse (data)) != NULL && com_token[0] != '}')
		{
			q_strlcpy (key, com_token, sizeof (key));
			if ((data = COM_Parse (data)) == NULL)
				return;
			q_strlcpy (value, com_token, sizeof (value));
			if (!strcmp (key, "classname"))
				isfixed = !strcmp (value, "fpa_light");
			else if (!strcmp (key, "origin"))
				sscanf (value, "%f %f %f", &l.origin[0], &l.origin[1], &l.origin[2]);
			else if (!strcmp (key, "light"))
				l.radius = atof (value);
			else if (!strcmp (key, "_color"))
				sscanf (value, "%f %f %f", &l.color[0], &l.color[1], &l.color[2]);
			else if (!strcmp (key, "style"))
				l.style = CLAMP (0, atoi (value), 255);
		}
		if (!data)
			return;
		if (isfixed && fpa_numfixed < FPA_MAX_FIXED)
			fpa_fixed[fpa_numfixed++] = l;
	}
}

/*
=============
FPA_UpdateGridEntities

Adds the brush entities being shown (a shutter, later doors) to the grid as
solid, and sends the grid again when one appears, goes or moves. Only what the
client knows of: an entity out of sight counts as gone (the Angband server
will own the grid in the game).
=============
*/
static void FPA_UpdateGridEntities (void)
{
	int			i, k, a, lo[3], hi[3], x, y, z;
	unsigned	sig = 2166136261u;
	entity_t	*ent;

	if (!fpa_mapcells)
		return;
	for (i = 1; i < cl.num_entities; i++)
	{
		ent = &cl_entities[i];
		if (!ent->model || ent->model->type != mod_brush || ent->model->name[0] != '*')
			continue;
		sig = (sig ^ (unsigned) i) * 16777619u;
		sig = (sig ^ (unsigned) (size_t) ent->model) * 16777619u;
		for (k = 0; k < 3; k++)
			sig = (sig ^ (unsigned) (int) ent->origin[k]) * 16777619u;
	}
	if (sig == fpa_entsig)
		return;
	fpa_entsig = sig;

	memcpy (fpa_cells, fpa_mapcells, fpa_gridsize[0] * fpa_gridsize[1] * fpa_gridsize[2] * 4);
	for (i = 1; i < cl.num_entities; i++)
	{
		ent = &cl_entities[i];
		if (!ent->model || ent->model->type != mod_brush || ent->model->name[0] != '*')
			continue;
		for (k = 0; k < 3; k++)	// every cell the brush overlaps
		{
			lo[k] = (int) floor ((ent->origin[k] + ent->model->mins[k] - fpa_gridorigin[k]) / FPA_GRID_CELL);
			hi[k] = (int) ceil ((ent->origin[k] + ent->model->maxs[k] - fpa_gridorigin[k]) / FPA_GRID_CELL) - 1;
			lo[k] = q_max (lo[k], 0);
			hi[k] = q_min (hi[k], fpa_gridsize[k] - 1);
		}
		for (z = lo[2]; z <= hi[2]; z++)
			for (y = lo[1]; y <= hi[1]; y++)
				for (x = lo[0]; x <= hi[0]; x++)
				{
					a = 4 * (x + fpa_gridsize[0] * (y + fpa_gridsize[1] * z));
					fpa_cells[a] = fpa_cells[a+1] = fpa_cells[a+2] = FPA_PLAIN_COLOR;
					fpa_cells[a+3] = 255;
				}
	}
	GL_BindNative (GL_TEXTURE3, GL_TEXTURE_3D, fpa_gridtexture);
	glPixelStorei (GL_UNPACK_ALIGNMENT, 1);
	GL_TexImage3DFunc (GL_TEXTURE_3D, 0, GL_RGBA8, fpa_gridsize[0], fpa_gridsize[1], fpa_gridsize[2], 0, GL_RGBA, GL_UNSIGNED_BYTE, fpa_cells);
	glPixelStorei (GL_UNPACK_ALIGNMENT, 4);
	FPA_BuildOpenness (fpa_cells);
}

/*
=============
FPA_TextureColor

A texture's average color, read back from the card.
=============
*/
static void FPA_TextureColor (texture_t *tx, byte out[3])
{
	gltexture_t	*glt;
	byte		*pixels;
	int			i, n, sum[3] = {0, 0, 0};

	out[0] = out[1] = out[2] = FPA_PLAIN_COLOR;
	if (!tx || !(glt = tx->gltexture) || !glt->width || !glt->height)
		return;
	n = glt->width * glt->height;
	pixels = (byte *) malloc (n * 4);
	GL_BindNative (GL_TEXTURE0, glt->target, glt->texnum);
	glGetTexImage (glt->target, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
	for (i = 0; i < n; i++)
	{
		sum[0] += pixels[i*4];
		sum[1] += pixels[i*4+1];
		sum[2] += pixels[i*4+2];
	}
	free (pixels);
	for (i = 0; i < 3; i++)
		out[i] = sum[i] / n;
}

/*
=============
FPA_PaintSurfaceColors

Gives every solid cell just behind one of the world's surfaces that surface's
color (sky: black, so it bounces nothing; daylight stays baked).
=============
*/
static void FPA_PaintSurfaceColors (byte *cells)
{
	qmodel_t	*m = cl.worldmodel;
	msurface_t	*s;
	byte		*colors, color[3];
	int			i, k, t, lo[3], hi[3], x, y, z, a;
	float		lof, hif, normal[3];

	colors = (byte *) malloc (m->numtextures * 3);
	for (t = 0; t < m->numtextures; t++)
		FPA_TextureColor (m->textures[t], colors + t*3);

	for (i = 0; i < m->nummodelsurfaces; i++)
	{
		s = &m->surfaces[m->firstmodelsurface + i];
		if (s->flags & SURF_DRAWTURB)
			continue;
		VectorCopy (s->plane->normal, normal);
		if (s->flags & SURF_PLANEBACK)
			VectorScale (normal, -1.f, normal);
		if (s->flags & SURF_DRAWSKY)
			color[0] = color[1] = color[2] = 0;
		else if (s->texinfo->texnum >= 0 && s->texinfo->texnum < m->numtextures)
			memcpy (color, colors + s->texinfo->texnum * 3, 3);
		else
			color[0] = color[1] = color[2] = FPA_PLAIN_COLOR;
		for (k = 0; k < 3; k++)	// the cells just behind the surface
		{
			lof = s->mins[k] + 0.01f;
			hif = s->maxs[k] - 0.01f;
			if (normal[k] > 0.5f)
				lof = s->mins[k] - 4.f, hif = s->mins[k] - 0.01f;
			else if (normal[k] < -0.5f)
				lof = s->maxs[k] + 0.01f, hif = s->maxs[k] + 4.f;
			lo[k] = q_max ((int) floor ((lof - fpa_gridorigin[k]) / FPA_GRID_CELL), 0);
			hi[k] = q_min ((int) floor ((hif - fpa_gridorigin[k]) / FPA_GRID_CELL), fpa_gridsize[k] - 1);
		}
		for (z = lo[2]; z <= hi[2]; z++)
			for (y = lo[1]; y <= hi[1]; y++)
				for (x = lo[0]; x <= hi[0]; x++)
				{
					a = 4 * (x + fpa_gridsize[0] * (y + fpa_gridsize[1] * z));
					if (cells[a+3])
						memcpy (cells + a, color, 3);
				}
	}
	free (colors);
}

/*
=============
fpa: light probes

Points every FPA_PROBE_SPACING units over the map, each keeping the bounce light
arriving from six directions (+x -x +y -y +z -z), on the card as a 3D texture
six texels wide per probe (alpha 1 where the probe is in open space). A compute
shader refreshes a share of them every frame by tracing rays through the grid
and lighting where they land with every light nearby (FPA_UpdateProbes).
=============
*/
#define FPA_PROBE_SPACING	32
#define FPA_PROBES_PER_FRAME	4096
#define FPA_PROBE_MAX		340		// x6 texels must fit the card's 2048 limit

static GLuint	fpa_probetexture;
static vec3_t	fpa_probeorigin;
static int		fpa_probesize[3];
static int		fpa_probecursor;
static int		fpa_probeframe;

static void FPA_BuildProbes (void)
{
	int		i, n;
	float	*zeros;

	fpa_probecursor = 0;
	for (i = 0; i < 3; i++)
	{
		fpa_probeorigin[i] = floor (cl.worldmodel->mins[i] / FPA_PROBE_SPACING) * FPA_PROBE_SPACING + FPA_PROBE_SPACING / 2;
		n = (int) ceil ((cl.worldmodel->maxs[i] - fpa_probeorigin[i]) / FPA_PROBE_SPACING) + 1;
		fpa_probesize[i] = CLAMP (1, n, FPA_PROBE_MAX);
	}
	n = fpa_probesize[0] * 6 * fpa_probesize[1] * fpa_probesize[2];
	zeros = (float *) calloc (n * 4, sizeof (float));
	if (!fpa_probetexture)
		glGenTextures (1, &fpa_probetexture);
	GL_BindNative (GL_TEXTURE4, GL_TEXTURE_3D, fpa_probetexture);
	GL_ObjectLabelFunc (GL_TEXTURE, fpa_probetexture, -1, "fpa light probes");
	GL_TexImage3DFunc (GL_TEXTURE_3D, 0, GL_RGBA16F, fpa_probesize[0] * 6, fpa_probesize[1], fpa_probesize[2], 0, GL_RGBA, GL_FLOAT, zeros);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_BASE_LEVEL, 0);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_MAX_LEVEL, 0);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	free (zeros);
}

/*
=============
FPA_UpdateProbes

Refreshes the next share of probes, lit by every light (not only those in
view: a torch behind the player still bounces off the wall in front).
=============
*/
void FPA_UpdateProbes (void)
{
	static gpulight_t	all[MAX_DLIGHTS];
	int			i, n = 0, job[4], total;
	dlight_t	*l;
	GLuint		buf;
	GLbyte		*ofs;

	if (!fpa_probetexture || !fpa_gridsize[0] || !glprogs.fpa_probes || !r_framedata.fpaprobesize[3])
		return;

	if (r_dynamic.value)
		for (i = 0, l = cl_dlights; i < MAX_DLIGHTS && n < MAX_DLIGHTS; i++, l++)
		{
			if (l->spawn > cl.time || l->die < cl.time || !l->radius)
				continue;
			VectorCopy (l->origin, all[n].pos);
			all[n].radius = l->radius;
			VectorCopy (l->color, all[n].color);
			all[n].minlight = 0.f;
			n++;
		}
	for (i = 0; i < fpa_numfixed && n < MAX_DLIGHTS; i++, n++)
	{
		float scale = d_lightstylevalue[fpa_fixed[i].style] / 256.f;
		VectorCopy (fpa_fixed[i].origin, all[n].pos);
		all[n].radius = fpa_fixed[i].radius;
		VectorScale (fpa_fixed[i].color, scale, all[n].color);
		all[n].minlight = 0.f;
	}

	total = fpa_probesize[0] * fpa_probesize[1] * fpa_probesize[2];
	job[0] = fpa_probecursor;
	job[1] = q_min (total, FPA_PROBES_PER_FRAME);
	job[2] = fpa_probeframe++;
	job[3] = n;
	fpa_probecursor = (fpa_probecursor + job[1]) % total;

	GL_BeginGroup ("fpa light probes");
	GL_UseProgram (glprogs.fpa_probes);
	GL_Upload (GL_SHADER_STORAGE_BUFFER, all, sizeof (all[0]) * q_max (n, 1), &buf, &ofs);
	GL_BindBufferRange (GL_SHADER_STORAGE_BUFFER, 4, buf, (GLintptr) ofs, sizeof (all[0]) * q_max (n, 1));
	GL_Upload (GL_UNIFORM_BUFFER, job, sizeof (job), &buf, &ofs);
	GL_BindBufferRange (GL_UNIFORM_BUFFER, 1, buf, (GLintptr) ofs, sizeof (job));
	GL_BindImageTextureFunc (1, fpa_probetexture, 0, GL_TRUE, 0, GL_READ_WRITE, GL_RGBA16F);
	GL_DispatchComputeFunc ((job[1] + 63) / 64, 1, 1);
	GL_MemoryBarrierFunc (GL_TEXTURE_FETCH_BARRIER_BIT | GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
	GL_BindNative (GL_TEXTURE4, GL_TEXTURE_3D, fpa_probetexture);
	GL_EndGroup ();
}

void FPA_BuildLightGrid (void)
{
	int		x, y, z, i, n;
	byte	*cells;
	vec3_t	p;
	mleaf_t	*leaf;

	FPA_LoadFixedLights ();
	free (fpa_mapcells);
	free (fpa_cells);
	fpa_mapcells = fpa_cells = NULL;
	fpa_entsig = 0;
	fpa_gridsize[0] = fpa_gridsize[1] = fpa_gridsize[2] = 0;
	if (!cl.worldmodel)
		return;
	for (i = 0; i < 3; i++)
	{
		fpa_gridorigin[i] = floor (cl.worldmodel->mins[i] / FPA_GRID_CELL) * FPA_GRID_CELL;
		n = (int) ceil ((cl.worldmodel->maxs[i] - fpa_gridorigin[i]) / FPA_GRID_CELL);
		fpa_gridsize[i] = CLAMP (1, n, FPA_GRID_MAX);
	}
	cells = (byte *) malloc (fpa_gridsize[0] * fpa_gridsize[1] * fpa_gridsize[2] * 4);
	for (z = 0, i = 0; z < fpa_gridsize[2]; z++)
		for (y = 0; y < fpa_gridsize[1]; y++)
			for (x = 0; x < fpa_gridsize[0]; x++, i += 4)
			{
				p[0] = fpa_gridorigin[0] + (x + 0.5f) * FPA_GRID_CELL;
				p[1] = fpa_gridorigin[1] + (y + 0.5f) * FPA_GRID_CELL;
				p[2] = fpa_gridorigin[2] + (z + 0.5f) * FPA_GRID_CELL;
				leaf = Mod_PointInLeaf (p, cl.worldmodel);
				if (leaf->contents == CONTENTS_SOLID || leaf->contents == CONTENTS_SKY)
				{
					cells[i] = cells[i+1] = cells[i+2] = FPA_PLAIN_COLOR;
					cells[i+3] = 255;
				}
				else
					cells[i] = cells[i+1] = cells[i+2] = cells[i+3] = 0;
			}
	FPA_PaintSurfaceColors (cells);
	FPA_BuildOpenness (cells);
	if (!fpa_gridtexture)
		glGenTextures (1, &fpa_gridtexture);
	GL_BindNative (GL_TEXTURE3, GL_TEXTURE_3D, fpa_gridtexture);
	GL_ObjectLabelFunc (GL_TEXTURE, fpa_gridtexture, -1, "fpa light grid");
	glPixelStorei (GL_UNPACK_ALIGNMENT, 1);
	GL_TexImage3DFunc (GL_TEXTURE_3D, 0, GL_RGBA8, fpa_gridsize[0], fpa_gridsize[1], fpa_gridsize[2], 0, GL_RGBA, GL_UNSIGNED_BYTE, cells);
	glPixelStorei (GL_UNPACK_ALIGNMENT, 4);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_BASE_LEVEL, 0);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_MAX_LEVEL, 0);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	fpa_mapcells = cells;
	fpa_cells = (byte *) malloc (fpa_gridsize[0] * fpa_gridsize[1] * fpa_gridsize[2] * 4);
	FPA_BuildProbes ();
	Con_DPrintf ("fpa light grid: %d x %d x %d cells, %d fixed lights\n", fpa_gridsize[0], fpa_gridsize[1], fpa_gridsize[2], fpa_numfixed);
}

void FPA_SetFrameLightGrid (void)
{
	r_framedata.fpagrid[0] = fpa_gridorigin[0];
	r_framedata.fpagrid[1] = fpa_gridorigin[1];
	r_framedata.fpagrid[2] = fpa_gridorigin[2];
	r_framedata.fpagrid[3] = FPA_GRID_CELL;
	r_framedata.fpagridsize[0] = fpa_gridsize[0];
	r_framedata.fpagridsize[1] = fpa_gridsize[1];
	r_framedata.fpagridsize[2] = fpa_gridsize[2];
	r_framedata.fpagridsize[3] = fpa_gridtexture && fpa_gridsize[0] && fpa_light_trace.value ? 1 : 0;
	r_framedata.fpaprobe[0] = fpa_probeorigin[0];
	r_framedata.fpaprobe[1] = fpa_probeorigin[1];
	r_framedata.fpaprobe[2] = fpa_probeorigin[2];
	r_framedata.fpaprobe[3] = FPA_PROBE_SPACING;
	r_framedata.fpaprobesize[0] = fpa_probesize[0];
	r_framedata.fpaprobesize[1] = fpa_probesize[1];
	r_framedata.fpaprobesize[2] = fpa_probesize[2];
	r_framedata.fpaprobesize[3] = r_framedata.fpagridsize[3] && fpa_probetexture && fpa_bounce.value > 0.f ? 1 : 0;
	r_framedata.fpabounce[0] = fpa_bounce.value;
	r_framedata.fpabounce[1] = CLAMP (0.f, fpa_ao.value, 1.f);
	if (fpa_gridtexture)
	{
		FPA_UpdateGridEntities ();
		GL_BindNative (GL_TEXTURE3, GL_TEXTURE_3D, fpa_gridtexture);
	}
	if (fpa_probetexture)
		GL_BindNative (GL_TEXTURE4, GL_TEXTURE_3D, fpa_probetexture);
	if (fpa_occtexture)
		GL_BindNative (GL_TEXTURE5, GL_TEXTURE_3D, fpa_occtexture);
}

/*
=============
R_PushDlights
=============
*/
void R_PushDlights (void)
{
	int				i, j;
	GLuint			buf;
	GLbyte			*ofs;
	gpu_cluster_inputs_t cluster_inputs;

	r_framedata.numlights = 0;

	if (r_dynamic.value)
	{
		dlight_t *l;
		for (i = 0, l = cl_dlights; i < MAX_DLIGHTS; i++, l++)
		{
			gpulight_t *out;
			qboolean cull = false;

			if (l->spawn > cl.time)
			{
				l->die = 0.f;
				continue;
			}

			if (l->die < cl.time || !l->radius)
				continue;

			for (j = 0; j < 4; j++)
			{
				mplane_t *p = &frustum[j];
				if (DotProduct (p->normal, l->origin) - p->dist + l->radius < 0.f)
				{
					cull = true;
					break;
				}
			}
			if (cull)
				continue;

			out = &r_lightbuffer.lights[r_framedata.numlights++];
			out->pos[0]   = l->origin[0];
			out->pos[1]   = l->origin[1];
			out->pos[2]   = l->origin[2];
			out->radius   = l->radius;
			out->color[0] = l->color[0];
			out->color[1] = l->color[1];
			out->color[2] = l->color[2];
			out->minlight = l->minlight;
		}
	}

	// fpa: the map's fixed lights, each with its light style (a torch's flicker)
	for (i = 0; i < fpa_numfixed && r_framedata.numlights < MAX_DLIGHTS; i++)
	{
		fpafixedlight_t *l = &fpa_fixed[i];
		gpulight_t *out;
		float scale = d_lightstylevalue[l->style] / 256.f;
		qboolean cull = false;

		for (j = 0; j < 4; j++)
			if (DotProduct (frustum[j].normal, l->origin) - frustum[j].dist + l->radius < 0.f)
			{
				cull = true;
				break;
			}
		if (cull)
			continue;
		out = &r_lightbuffer.lights[r_framedata.numlights++];
		VectorCopy (l->origin, out->pos);
		out->radius   = l->radius;
		out->color[0] = l->color[0] * scale;
		out->color[1] = l->color[1] * scale;
		out->color[2] = l->color[2] * scale;
		out->minlight = 0.f;
	}

	GL_BeginGroup ("Light clustering");

	R_UploadFrameData ();

	for (i = 0; i < 16; i++)
		cluster_inputs.transposed_proj[i] = r_matproj[((i & 3) << 2) | (i >> 2)];
	memcpy (cluster_inputs.view_matrix, r_matview, 16 * sizeof (float));

	GL_UseProgram (glprogs.cluster_lights);
	GL_Upload (GL_UNIFORM_BUFFER, &cluster_inputs, sizeof (cluster_inputs), &buf, &ofs);
	GL_BindBufferRange (GL_UNIFORM_BUFFER, 1, buf, (GLintptr) ofs, sizeof (cluster_inputs));
	GL_BindImageTextureFunc (0, gl_lightclustertexture, 0, GL_TRUE, 0, GL_WRITE_ONLY, GL_RG32UI);
	GL_DispatchComputeFunc ((LIGHT_TILES_X+7)/8, (LIGHT_TILES_Y+7)/8, LIGHT_TILES_Z);
	GL_MemoryBarrierFunc (GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);

	GL_BindImageTextureFunc (0, gl_lightclustertexture, 0, GL_TRUE, 0, GL_READ_ONLY, GL_RG32UI);

	GL_EndGroup ();

	FPA_UpdateProbes (); // fpa
}


/*
=============================================================================

LIGHT SAMPLING

=============================================================================
*/

vec3_t lightcolor; //johnfitz -- lit support via lordhavoc

static void InterpolateLightmap (vec3_t color, msurface_t *surf, int ds, int dt)
{
	byte *lightmap;
	int maps, line3, dsfrac = ds & 15, dtfrac = dt & 15, r00 = 0, g00 = 0, b00 = 0, r01 = 0, g01 = 0, b01 = 0, r10 = 0, g10 = 0, b10 = 0, r11 = 0, g11 = 0, b11 = 0;
	int scale;
	line3 = ((surf->extents[0]>>4)+1)*3;

	lightmap = surf->samples + ((dt>>4) * ((surf->extents[0]>>4)+1) + (ds>>4))*3; // LordHavoc: *3 for color

	for (maps = 0;maps < MAXLIGHTMAPS && surf->styles[maps] != 255;maps++)
	{
		scale = d_lightstylevalue[surf->styles[maps]];
		r00 += lightmap[      0] * scale; g00 += lightmap[      1] * scale; b00 += lightmap[      2] * scale;
		r01 += lightmap[      3] * scale; g01 += lightmap[      4] * scale; b01 += lightmap[      5] * scale;
		r10 += lightmap[line3+0] * scale; g10 += lightmap[line3+1] * scale; b10 += lightmap[line3+2] * scale;
		r11 += lightmap[line3+3] * scale; g11 += lightmap[line3+4] * scale; b11 += lightmap[line3+5] * scale;
		lightmap += ((surf->extents[0]>>4)+1) * ((surf->extents[1]>>4)+1)*3; // LordHavoc: *3 for colored lighting
	}

	color[0] = ((((((((r11-r10) * dsfrac) >> 4) + r10)-((((r01-r00) * dsfrac) >> 4) + r00)) * dtfrac) >> 4) + ((((r01-r00) * dsfrac) >> 4) + r00)) * (1.f/256.f);
	color[1] = ((((((((g11-g10) * dsfrac) >> 4) + g10)-((((g01-g00) * dsfrac) >> 4) + g00)) * dtfrac) >> 4) + ((((g01-g00) * dsfrac) >> 4) + g00)) * (1.f/256.f);
	color[2] = ((((((((b11-b10) * dsfrac) >> 4) + b10)-((((b01-b00) * dsfrac) >> 4) + b00)) * dtfrac) >> 4) + ((((b01-b00) * dsfrac) >> 4) + b00)) * (1.f/256.f);
}

/*
=============
RecursiveLightPoint -- johnfitz -- replaced entire function for lit support via lordhavoc
=============
*/
int RecursiveLightPoint (lightcache_t *cache, mnode_t *node, vec3_t rayorg, vec3_t start, vec3_t end, float *maxdist)
{
	float		front, back, frac;
	vec3_t		mid;

loc0:
	if (node->contents < 0)
		return false;		// didn't hit anything

// calculate mid point
	if (node->plane->type < 3)
	{
		front = start[node->plane->type] - node->plane->dist;
		back = end[node->plane->type] - node->plane->dist;
	}
	else
	{
		front = DotProduct(start, node->plane->normal) - node->plane->dist;
		back = DotProduct(end, node->plane->normal) - node->plane->dist;
	}

	// LordHavoc: optimized recursion
	if ((back < 0) == (front < 0))
//		return RecursiveLightPoint (cache, node->children[front < 0], rayorg, start, end, maxdist);
	{
		node = node->children[front < 0];
		goto loc0;
	}

	frac = front / (front-back);
	mid[0] = start[0] + (end[0] - start[0])*frac;
	mid[1] = start[1] + (end[1] - start[1])*frac;
	mid[2] = start[2] + (end[2] - start[2])*frac;

// go down front side
	if (RecursiveLightPoint (cache, node->children[front < 0], rayorg, start, mid, maxdist))
		return true;	// hit something
	else
	{
		unsigned int i;
		int ds, dt;
		msurface_t *surf;
	// check for impact on this node

		surf = cl.worldmodel->surfaces + node->firstsurface;
		for (i = 0;i < node->numsurfaces;i++, surf++)
		{
			float sfront, sback, dist;
			vec3_t raydelta;

			if (surf->flags & SURF_DRAWTILED)
				continue;	// no lightmaps

		// ericw -- added double casts to force 64-bit precision.
		// Without them the zombie at the start of jam3_ericw.bsp was
		// incorrectly being lit up in SSE builds.
			ds = (int) ((double) DoublePrecisionDotProduct (mid, surf->texinfo->vecs[0]) + surf->texinfo->vecs[0][3]);
			dt = (int) ((double) DoublePrecisionDotProduct (mid, surf->texinfo->vecs[1]) + surf->texinfo->vecs[1][3]);

			if (ds < surf->texturemins[0] || dt < surf->texturemins[1])
				continue;

			ds -= surf->texturemins[0];
			dt -= surf->texturemins[1];

			if (ds > surf->extents[0] || dt > surf->extents[1])
				continue;

			if (surf->plane->type < 3)
			{
				sfront = rayorg[surf->plane->type] - surf->plane->dist;
				sback = end[surf->plane->type] - surf->plane->dist;
			}
			else
			{
				sfront = DotProduct(rayorg, surf->plane->normal) - surf->plane->dist;
				sback = DotProduct(end, surf->plane->normal) - surf->plane->dist;
			}
			VectorSubtract(end, rayorg, raydelta);
			dist = sfront / (sfront - sback) * VectorLength(raydelta);

			if (!surf->samples)
			{
				// We hit a surface that is flagged as lightmapped, but doesn't have actual lightmap info.
				// Instead of just returning black, we'll keep looking for nearby surfaces that do have valid samples.
				// This fixes occasional pitch-black models in otherwise well-lit areas in DOTM (e.g. mge1m1, mge4m1)
				// caused by overlapping surfaces with mixed lighting data.
				const float nearby = 8.f;
				dist += nearby;
				*maxdist = q_min(*maxdist, dist);
				continue;
			}

			if (dist < *maxdist)
			{
				cache->surfidx = surf - cl.worldmodel->surfaces + 1;
				cache->ds = ds;
				cache->dt = dt;
			}
			else
			{
				cache->surfidx = -1;
			}

			return true; // success
		}

	// go down back side
		return RecursiveLightPoint (cache, node->children[front >= 0], rayorg, mid, end, maxdist);
	}
}

/*
=============
R_LightPoint -- johnfitz -- replaced entire function for lit support via lordhavoc
=============
*/
int R_LightPoint (vec3_t p, float ofs, lightcache_t *cache)
{
	vec3_t		start, end;
	float		maxdist = 8192.f; //johnfitz -- was 2048

	if (!cl.worldmodel->lightdata)
	{
		lightcolor[0] = lightcolor[1] = lightcolor[2] = 255;
		return 255;
	}

	start[0] = p[0];
	start[1] = p[1];
	start[2] = p[2] + ofs;
	end[0] = start[0];
	end[1] = start[1];
	end[2] = start[2] - maxdist;

	lightcolor[0] = lightcolor[1] = lightcolor[2] = 0;

	if (cache->surfidx <= 0 // no cache or pitch black
		|| cache->surfidx > cl.worldmodel->numsurfaces
		|| fabsf (cache->pos[0] - p[0]) >= 1.f
		|| fabsf (cache->pos[1] - p[1]) >= 1.f
		|| fabsf (cache->pos[2] - p[2]) >= 1.f)
	{
		cache->surfidx = 0;
		VectorCopy (p, cache->pos);
		RecursiveLightPoint (cache, cl.worldmodel->nodes, start, start, end, &maxdist);
	}

	if (cache->surfidx > 0)
		InterpolateLightmap (lightcolor, cl.worldmodel->surfaces + cache->surfidx - 1, cache->ds, cache->dt);

	return ((lightcolor[0] + lightcolor[1] + lightcolor[2]) * (1.0f / 3.0f));
}
