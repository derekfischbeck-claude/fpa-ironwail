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
#include "fpa.h"
#include "fpa_ground.h"
#include "fpa_land.h"
#include "fpa_meadow.h"
extern cvar_t	fpa_treepics, fpa_treefull, fpa_treeseen;	// fpa_trees.c
#include "fpa_water.h"
#include "fpa_stars.h"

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
static int fpa_gridcell = 8;	// units a cell: 8, or 32 in Angband's levels, whose walls are whole squares (fpa_level.c)
#define FPA_GRID_CELL	fpa_gridcell
#define FPA_PLAIN_COLOR	77		// a solid cell with no surface on it: dull grey
#define FPA_GRID_MAX	1024		// an Angband level, 200 squares of 128 units, is 800 cells of 32
#define FPA_MIXED_ALPHA	100		// a cell a wall only partly fills: the shaders look at its units (FPA_BuildFine)
#define FPA_LEAF_ALPHA	110		// the same, with nothing but leaves and branches in it: some of the sky's light finds a way (FPA_PlantPut)
#define FPA_SKY_ALPHA	200		// a sky cell: solid, but open to the sky (the shaders' FPA_IsSky)

cvar_t	fpa_light_trace = {"fpa_light_trace", "1", CVAR_NONE};
cvar_t	fpa_standgrass = {"fpa_standgrass", "1", CVAR_NONE};	// standing grass (FPA_DrawGrass; 0 off)
cvar_t	fpa_light_spots = {"fpa_light_spots", "1", CVAR_NONE};	// light worked out once a spot, not once a pixel (FPA_FindSpots)
cvar_t	fpa_light_rest = {"fpa_light_rest", "1", CVAR_NONE};	// where walls are thin, bounce light and haze worked out again only where something changed (FPA_FindStirs, FPA_KeepAir)
cvar_t	fpa_bounce = {"fpa_bounce", "2", CVAR_NONE};	// bounce light strength (0 off); 2: twice what Quake's light falloff gives (user's choice, DESIGN.md)
cvar_t	fpa_ao = {"fpa_ao", "1", CVAR_NONE};			// how much shut-in texels darken bounce (0 off)
cvar_t	fpa_haze = {"fpa_haze", "1", CVAR_NONE};		// how dusty the air under roofs is (0 off)
cvar_t	fpa_glow = {"fpa_glow", "1", CVAR_NONE};		// how much bright windows and doorways glow (0 off)
// What the light's grid is made of, and all that lies on it (snow, grass, tracks), is each thread's own
// (THREAD_LOCAL), so another thread can make a whole new one while this one is used (FPA_ApartFrame).
static int		fpa_kept[4];			// the columns of the grid being made that the one in use has too: first x, y, past the last
static vec3_t	fpa_homebox[2];			// the grid as the map is loaded: the farm's
static float	fpa_homeground;			// fpa_gridground there
static float	fpa_meadowgoal[2], fpa_meadow[4] = {0.f, 0.f, -1.f, 0.f};	// the grass on the whole: how brown, how much it covers, how dead
static THREAD_LOCAL qboolean	fpa_apart;	// this is that thread: nothing goes to the card from here
static THREAD_LOCAL GLuint	fpa_gridtexture;
static THREAD_LOCAL vec3_t	fpa_gridorigin;
static THREAD_LOCAL float	fpa_gridground;		// how high its ground lies, on the whole
static THREAD_LOCAL vec3_t	fpa_gridbox[2];		// what it was asked to hold: the map, or the fine land
static THREAD_LOCAL GLuint	fpa_snowtexture;
static THREAD_LOCAL int		fpa_gridsize[3];
static THREAD_LOCAL byte		*fpa_mapcells;		// the map's own cells (rgba), without brush entities
static THREAD_LOCAL byte		*fpa_cells;			// what is on the card: the map plus the brush entities shown
static THREAD_LOCAL unsigned	fpa_entsig;			// which brush entities are shown, and where
static THREAD_LOCAL unsigned	*fpa_words;			// the partly filled cells, a unit at a time (FPA_BuildFine)
static THREAD_LOCAL int		fpa_numwords, fpa_maxwords, fpa_numfine;
static THREAD_LOCAL int		fpa_finerows;		// the card's room for them, rows of 4096 words
static double	fpa_turnnow;
extern int		fpa_seasondays;
extern double	fpa_dayturns;
static THREAD_LOCAL int		*fpa_sparewords, fpa_numspare, fpa_roomspare;	// places of cells that are partly filled no longer (FPA_LandRelight)
static THREAD_LOCAL short	(*fpa_landcells)[2];	// each column's lowest and highest cell that the land's surface is in
static THREAD_LOCAL byte		*fpa_bare;			// each column: nothing of the map is in it, only land and plants
static THREAD_LOCAL byte		*fpa_filled;		// how full each of them is, 0-255
static THREAD_LOCAL GLuint	fpa_finetexture, fpa_leadtexture, fpa_seentexture;
static THREAD_LOCAL qboolean	fpa_seenold;		// a new map: FPA_FindSeen is to run
static THREAD_LOCAL byte		*fpa_occ;			// its bytes, till the card has them
static THREAD_LOCAL int		*fpa_rowwork;		// row by row, layer by layer: how much work its cells are for fpa_seen_compute_shader (FPA_RowWork)
static THREAD_LOCAL GLuint	fpa_occtexture;		// how solid the grid is around each cell (for ambient occlusion)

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
		occ[i] = cells[i*4+3] == FPA_MIXED_ALPHA ? fpa_filled[i] : cells[i*4+3] == FPA_LEAF_ALPHA || (fpa_far && cells[i*4+3] == FPA_SKY_ALPHA) ? 0 : cells[i*4+3] ? 255 : 0;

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
					for (j = 0; j < len; j++)	// outside the grid counts as solid; in a wide land it goes on as at its rim
					{
						sum = 0;
						for (k = -FPA_OCC_REACH; k <= FPA_OCC_REACH; k++)
						{
							i = j + k;
							sum += i >= 0 && i < len ? src[start + i * stride] : fpa_far ? src[start + (i < 0 ? 0 : len - 1) * stride] : 255;
						}
						dst[start + j * stride] = sum / (2 * FPA_OCC_REACH + 1);
					}
				}
	}
	// after three passes the result is in tmp
	free (occ);
	free (fpa_occ);
	fpa_occ = tmp;
}

// fpa: the map's fixed lights (classname fpa_light), traced every frame like
// the light the player carries, so they follow every change to the grid
#define FPA_MAX_FIXED	32
typedef struct {
	vec3_t	origin;
	float	radius;
	vec3_t	color;
	int		style;
	qboolean	out;		// put out
	int			night;		// lit at dusk and put out in the morning: 1, and 2 or 3 as it last was (2 day)
	float	burn;			// how high it burns, 1 full; out, its embers fade below FPA_EMBERS
	float	smoke;
	float	choke;			// how much of it lies under thrown earth, 0-1: it burns that much lower, and eats its way out
} fpafixedlight_t;
static fpafixedlight_t	fpa_fixed[FPA_MAX_FIXED];
static int				fpa_numfixed;
#define FPA_EMBERS		0.12f

float FPA_FireAt (const vec3_t at)
{
	int		i;
	for (i = 0; i < fpa_numfixed; i++)
	{
		vec3_t	d;
		VectorSubtract (at, fpa_fixed[i].origin, d);
		if (VectorLength (d) < 48.f)
			return fpa_fixed[i].burn;
	}
	return 1.f;
}

/*
Earth thrown on a fire (user, 2026-12-26: "one scoop partially puts out a normal sized fire, but
it grows back in a few mins, but 2-3 scoops of dirt extinguish the fire"): a scoop that falls on
it whole takes FPA_CHOKE of it, which it wins back in FPA_CHOKE_BACK seconds; past FPA_CHOKE_OUT
it is out, till it is lit again.
*/
#define FPA_CHOKE		0.45f
#define FPA_CHOKE_BACK	180.f
#define FPA_CHOKE_OUT	0.8f

qboolean FPA_FireEarth (const vec3_t at, float scoops)
{
	int		i;
	vec3_t	up = {0.f, 0.f, 30.f};
	for (i = 0; i < fpa_numfixed; i++)
	{
		fpafixedlight_t	*l = &fpa_fixed[i];
		vec3_t	d;
		VectorSubtract (at, l->origin, d);
		if (l->burn <= 0.f || d[0] * d[0] + d[1] * d[1] > 24.f * 24.f || d[2] < -26.f || d[2] > 14.f)
			continue;
		l->choke += FPA_CHOKE * scoops;
		if (l->choke >= FPA_CHOKE_OUT)
		{
			l->out = true;
			l->choke = FPA_CHOKE;		// lit again, it starts low
		}
		R_FPAParticles (at, up, 12.f, 2, pt_smoke);
		R_FPAParticles (at, up, 40.f, 2, pt_spark);
		return true;
	}
	return false;
}

void FPA_UseFire (void)
{
	int		i;
	vec3_t	d, forward, right, up, hit;

	AngleVectors (cl.viewangles, forward, right, up);
	for (i = 0; i < fpa_numfixed; i++)
	{
		float dist;
		VectorSubtract (fpa_fixed[i].origin, r_refdef.vieworg, d);
		dist = VectorLength (d);
		if (dist > 144.f || DotProduct (d, forward) < dist * 0.87f)	// 30 degrees
			continue;
		TraceLine (r_refdef.vieworg, fpa_fixed[i].origin, hit);
		if (hit[0] || hit[1] || hit[2])
			continue;
		fpa_fixed[i].out = !fpa_fixed[i].out;
		return;
	}
}

// a fire put out drops to its embers, smoking, and they fade; lit, it catches and grows
static void FPA_BurnFixed (void)
{
	static double	last;
	float			dt = CLAMP (0.f, (float) (cl.time - last), 0.1f);
	int				i;

	last = cl.time;
	for (i = 0; i < fpa_numfixed; i++)
	{
		fpafixedlight_t	*l = &fpa_fixed[i];
		vec3_t			at, up = {0.f, 0.f, 24.f};
		if (l->night)
		{	// lit as the sun nears the ground, out again when it is as high in the morning; one put out or lit by hand stays so till then
			int now = r_framedata.fpasun[2] > 0.06f ? 2 : 3;
			if (l->night == 1)
				l->burn = now == 3;		// as it is when you come
			if (l->night != now)
				l->out = now == 2;
			l->night = now;
		}
		l->choke = q_max (0.f, l->choke - dt * FPA_CHOKE / FPA_CHOKE_BACK);
		if (!l->out)
		{
			if (l->burn > 1.f - l->choke)
				l->burn = q_max (1.f - l->choke, l->burn - dt * 0.9f);
			else
				l->burn = q_min (1.f - l->choke, l->burn + dt * (l->burn < 0.3f ? 0.25f : 0.5f));
			continue;
		}
		if (l->burn <= 0.f)
			continue;
		l->burn = q_max (0.f, l->burn - dt * (l->burn > FPA_EMBERS ? 0.9f : FPA_EMBERS / 20.f));
		VectorCopy (l->origin, at);
		at[0] += (rand () % 25) - 12;
		at[2] -= 10.f;
		for (l->smoke += dt * (3.f + 60.f * l->burn); l->smoke > 1.f; l->smoke -= 1.f)
			R_FPAParticles (at, up, 6.f, 1, pt_smoke);
	}
}

/*
=============
FPA_LoadFixedLights

Reads the map's fpa_light entities: "origin", "light" (its reach in units,
as Quake's light entities: 300 if not given), "_color", "style",
"night" (1: lit from dusk to morning).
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
		l.burn = 1.f;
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
			else if (!strcmp (key, "night"))
				l.night = atoi (value) != 0;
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
static void FPA_KeepChanged (float x, float y);
static void FPA_KeepLevel (void);
static void FPA_SendPart (int part);
enum { FPA_PART_GRID, FPA_PART_FINE, FPA_PART_OCC, FPA_PART_PROBES, FPA_PART_SNOW, FPA_PART_TOPS, FPA_PART_ROOFS, FPA_PART_TREAD, FPA_PART_GRASS, FPA_PART_GRASSLIGHT, FPA_PART_GRASSKEPT, FPA_PARTS };

static void FPA_UpdateGridEntities (void)
{
	int			i, k, a, lo[3], hi[3], x, y, z, size;
	byte		*old;
	unsigned	sig = 2166136261u;
	entity_t	*ent;

	if (!fpa_mapcells || fpa_gridcell == 8)	// with 8-unit cells FPA_SetBoxes does it, to the unit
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

	size = fpa_gridsize[0] * fpa_gridsize[1] * fpa_gridsize[2] * 4;
	old = (byte *) malloc (size);
	memcpy (old, fpa_cells, size);
	memcpy (fpa_cells, fpa_mapcells, size);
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
	for (a = 3, z = 0; z < fpa_gridsize[2]; z++)	// the kept light near what changed
		for (y = 0; y < fpa_gridsize[1]; y++)
			for (x = 0; x < fpa_gridsize[0]; x++, a += 4)
				if (old[a] != fpa_cells[a])
					FPA_KeepChanged (fpa_gridorigin[0] + (x + 0.5f) * FPA_GRID_CELL, fpa_gridorigin[1] + (y + 0.5f) * FPA_GRID_CELL);
	free (old);
	GL_BindNative (GL_TEXTURE3, GL_TEXTURE_3D, fpa_gridtexture);
	glPixelStorei (GL_UNPACK_ALIGNMENT, 1);
	GL_TexImage3DFunc (GL_TEXTURE_3D, 0, GL_RGBA8, fpa_gridsize[0], fpa_gridsize[1], fpa_gridsize[2], 0, GL_RGBA, GL_UNSIGNED_BYTE, fpa_cells);
	glPixelStorei (GL_UNPACK_ALIGNMENT, 4);
	FPA_BuildOpenness (fpa_cells);
	FPA_SendPart (FPA_PART_OCC);
}

/*
=============
FPA_TextureColor

A texture's average color, read back from the card.
=============
*/
static void FPA_TextureColor (texture_t *tx, byte out[3])
{
	static struct { texture_t *tx; byte color[3]; } known[512];	// so another thread needn't ask the card
	static int	num;
	gltexture_t	*glt;
	byte		*pixels;
	int			i, n, sum[3] = {0, 0, 0};

	out[0] = out[1] = out[2] = FPA_PLAIN_COLOR;
	if (fpa_apart)
	{
		for (i = 0; i < num; i++)
			if (known[i].tx == tx)
				memcpy (out, known[i].color, 3);
		return;
	}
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
	for (i = 0; i < num && known[i].tx != tx; i++)
		;
	if (i < (int) countof (known))
	{
		known[i].tx = tx;
		memcpy (known[i].color, out, 3);
		num = q_max (num, i + 1);
	}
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
FPA_BuildFine

Light through walls as they are built: every cell a wall only partly fills is
kept a unit at a time (3.6 cm), a bit each, so a thin wall stops light and a
crack lets it through. On the card as one row of 32-bit words: for every cell of
the grid where its bits start, then the bits (16 words, and where its window is
kept, 0 for none), then the windows (5 vec4: the plane; the lead's texture along
s and t; the lowest and highest corner).

A window is a brush entity, fpa_window, whose see-through texture is its lead.
=============
*/
#define FPA_MAX_BOXES	16		// that the light can ask for at once: the nearest
#define FPA_ALL_BOXES	128		// in one light window

static THREAD_LOCAL struct
{
	char	model[16];
	vec3_t	mins, maxs, color, at;	// at: where it hangs when shut
	float	turn;					// how it is turned from square to the map, radians: mins and maxs are as if it weren't
	float	stood[2][4];			// where it was last frame
	int		moved;					// the frame it last moved in
	int		tick;					// and by the light's clock (FPA_LightClock)
} fpa_box[FPA_ALL_BOXES];			// the map's doors and shutters: every other brush entity
static THREAD_LOCAL int	fpa_numboxes;

static void FPA_AddWords (int n)
{
	if (fpa_numwords + n > fpa_maxwords)
	{
		fpa_maxwords = q_max (fpa_maxwords * 2, fpa_numwords + n);
		fpa_words = (unsigned *) realloc (fpa_words, fpa_maxwords * sizeof (unsigned));
	}
	memset (fpa_words + fpa_numwords, 0, n * sizeof (unsigned));
	fpa_numwords += n;
}

// what a box holds: 1 solid, 2 open (or sky)
static int FPA_BoxHolds (mnode_t *node, vec3_t mins, vec3_t maxs)
{
	int side, holds = 0;
	while (node->contents >= 0)
	{
		side = BOX_ON_PLANE_SIDE (mins, maxs, node->plane);
		if (side == 3)
		{
			holds |= FPA_BoxHolds (node->children[0], mins, maxs);
			if (holds == 3)
				return 3;
			node = node->children[1];
		}
		else
			node = node->children[side == 1 ? 0 : 1];
	}
	return holds | (node->contents == CONTENTS_SOLID ? 1 : 2);
}

// sets the bits of a cube of the cell's units, size a side, halving it where it is mixed
static int FPA_FillFine (unsigned *bits, const vec3_t corner, int x, int y, int z, int size)
{
	vec3_t	lo, hi;
	int		i, j, k, holds, count = 0;

	VectorSet (lo, corner[0] + x + 0.01f, corner[1] + y + 0.01f, corner[2] + z + 0.01f);
	VectorSet (hi, corner[0] + x + size - 0.01f, corner[1] + y + size - 0.01f, corner[2] + z + size - 0.01f);
	if (size == 1)
	{
		VectorSet (lo, corner[0] + x + 0.5f, corner[1] + y + 0.5f, corner[2] + z + 0.5f);
		holds = Mod_PointInLeaf (lo, cl.worldmodel)->contents == CONTENTS_SOLID ? 1 : 2;
	}
	else
		holds = FPA_BoxHolds (cl.worldmodel->nodes, lo, hi);
	if (holds == 2)
		return 0;
	if (holds == 3)
	{
		size /= 2;
		for (i = 0; i < 8; i++)
			count += FPA_FillFine (bits, corner, x + (i & 1) * size, y + (i >> 1 & 1) * size, z + (i >> 2) * size, size);
		return count;
	}
	for (k = z; k < z + size; k++)
		for (j = y; j < y + size; j++)
			for (i = x; i < x + size; i++)
				bits[(i + 8 * j + 64 * k) >> 5] |= 1u << (i & 31 | (j & 3) << 3);
	return size * size * size;
}

// the bits of a cell, made now if it had none
static unsigned FPA_FineCell (byte *cells, int cell)
{
	if (!fpa_words[cell])
	{
		int at = fpa_numwords;
		FPA_AddWords (17);
		fpa_words[cell] = at;
		cells[cell * 4 + 3] = FPA_MIXED_ALPHA;
		fpa_numfine++;
	}
	return fpa_words[cell];
}

// a window's lead, 255 where it is, from the see-through texture on it
static void FPA_LeadTexture (texture_t *tx)
{
	gltexture_t	*glt = tx->gltexture;
	byte		*px;
	int			i, n;

	if (fpa_leadtexture || !glt)
		return;
	n = glt->width * glt->height;
	px = (byte *) malloc (n * 4);
	GL_BindNative (GL_TEXTURE0, glt->target, glt->texnum);
	glGetTexImage (glt->target, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
	for (i = 0; i < n; i++)
		px[i] = px[i * 4 + 3];
	glGenTextures (1, &fpa_leadtexture);
	GL_BindNative (GL_TEXTURE14, GL_TEXTURE_2D, fpa_leadtexture);
	GL_ObjectLabelFunc (GL_TEXTURE, fpa_leadtexture, -1, "fpa window lead");
	glPixelStorei (GL_UNPACK_ALIGNMENT, 1);
	glTexImage2D (GL_TEXTURE_2D, 0, GL_R8, glt->width, glt->height, 0, GL_RED, GL_UNSIGNED_BYTE, px);
	glPixelStorei (GL_UNPACK_ALIGNMENT, 4);
	GL_GenerateMipmapFunc (GL_TEXTURE_2D);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
	free (px);
}

// the largest face of a pane or a door, and which way that looks
static mtexinfo_t *FPA_BroadFace (const dmodel_t *m, float *normal)
{
	const msurface_t	*best = &cl.worldmodel->surfaces[m->firstface];
	int					i;

	for (i = 1; i < m->numfaces; i++)
	{
		const msurface_t	*s = &cl.worldmodel->surfaces[m->firstface + i];
		if ((float) s->extents[0] * s->extents[1] > (float) best->extents[0] * best->extents[1])
			best = s;
	}
	VectorCopy (best->plane->normal, normal);
	return best->texinfo;
}

static void FPA_AddWindow (byte *cells, const dmodel_t *m)
{
	mtexinfo_t	*ti;
	texture_t	*tx;
	vec3_t		size;
	float		v[20], wide;
	int			i, k, thin, at, x, y, z, lo[3], hi[3];

	if (!m->numfaces)
		return;
	ti = FPA_BroadFace (m, v);
	tx = cl.worldmodel->textures[ti->texnum];
	FPA_LeadTexture (tx);
	for (thin = 2; thin >= 0 && fabsf (v[thin]) < 0.999f; thin--)
		;							// -1: it stands aslant to the map
	VectorAdd (m->mins, m->maxs, size);
	v[3] = 0.5f * DotProduct (v, size);
	v[7] = v[11] = v[15] = v[19] = 0.f;
	for (i = 0; i < 4; i++)
	{
		v[4 + i] = ti->vecs[0][i] / tx->width;
		v[8 + i] = ti->vecs[1][i] / tx->height;
	}
	for (i = 0; i < 3; i++)
	{
		v[12 + i] = m->mins[i];
		v[16 + i] = m->maxs[i];
		lo[i] = (int) floor ((m->mins[i] + 0.1f - fpa_gridorigin[i]) / FPA_GRID_CELL);
		hi[i] = (int) floor ((m->maxs[i] - 0.1f - fpa_gridorigin[i]) / FPA_GRID_CELL);
		if (lo[i] < 0 || hi[i] >= fpa_gridsize[i])
			return;
	}
	if (thin >= 0)
		lo[thin] = hi[thin] = (int) floor ((v[3] * v[thin] - fpa_gridorigin[thin]) / FPA_GRID_CELL);
	wide = FPA_GRID_CELL * 0.5f * (fabsf (v[0]) + fabsf (v[1]) + fabsf (v[2]));
	at = fpa_numwords;
	FPA_AddWords (20);
	memcpy (fpa_words + at, v, sizeof (v));
	for (z = lo[2]; z <= hi[2]; z++)
		for (y = lo[1]; y <= hi[1]; y++)
			for (x = lo[0]; x <= hi[0]; x++)
			{
				if (thin < 0 && fabsf ((fpa_gridorigin[0] + (x + 0.5f) * FPA_GRID_CELL) * v[0] + (fpa_gridorigin[1] + (y + 0.5f) * FPA_GRID_CELL) * v[1]
					+ (fpa_gridorigin[2] + (z + 0.5f) * FPA_GRID_CELL) * v[2] - v[3]) > wide)
					continue;		// it doesn't pass through this one
				k = x + fpa_gridsize[0] * (y + fpa_gridsize[1] * z);
				if (cells[k * 4 + 3] == 0 || cells[k * 4 + 3] == FPA_MIXED_ALPHA)
				{
					unsigned c = FPA_FineCell (cells, k);
					fpa_words[c + 16] = at;
				}
			}
}

// a door hung aslant to the map: how far its broad face is turned from square, and its size as if it weren't
static void FPA_BoxTurned (const dmodel_t *m, float turn, float *out, float *mins, float *maxs)
{
	int		i, j, k;
	float	c, s;

	turn -= floorf (turn / (0.5f * M_PI) + 0.5f) * 0.5f * M_PI;
	c = cosf (turn); s = sinf (turn);
	*out = turn;
	for (i = 0; i < m->numfaces; i++)
	{
		const msurface_t	*f = &cl.worldmodel->surfaces[m->firstface + i];
		for (j = 0; j < f->numedges; j++)
		{
			int		e = cl.worldmodel->surfedges[f->firstedge + j];
			const float	*v = cl.worldmodel->vertexes[cl.worldmodel->edges[abs (e)].v[e < 0]].position;
			float	p[3] = {v[0] * c + v[1] * s, v[1] * c - v[0] * s, v[2]};
			for (k = 0; k < 3; k++)
			{
				mins[k] = i || j ? q_min (mins[k], p[k]) : p[k];
				maxs[k] = i || j ? q_max (maxs[k], p[k]) : p[k];
			}
		}
	}
}

static void FPA_FreeWords (int cell)
{
	if (fpa_numspare == fpa_roomspare)
		fpa_sparewords = (int *) realloc (fpa_sparewords, (fpa_roomspare = fpa_roomspare * 2 + 256) * sizeof (int));
	fpa_sparewords[fpa_numspare++] = fpa_words[cell];
	fpa_words[cell] = 0;
	fpa_numfine--;
}

// the land's share of a cell: sets the bits of its units under the surface, none that stands out of it
static void FPA_FillLand (unsigned *bits, const vec3_t corner)
{
	int		i, j, k, n;

	for (j = 0; j < 8; j++)
		for (i = 0; i < 8; i++)
		{
			n = (int) floor (FPA_LandZ (corner[0] + i + 0.5f, corner[1] + j + 0.5f) - corner[2] + 0.01f);
			for (k = 0; k < q_min (n, 8); k++)
				bits[(i + 8 * j + 64 * k) >> 5] |= 1u << (i & 31 | (j & 3) << 3);
		}
}

// what a cell of 8 units holds, the map and the land in it: whole, empty or a unit at a time.
// before: the cell was made already, and its place among the words may be used again
static void FPA_MakeFine (byte *cells, int i, int x, int y, int z, qboolean before)
{
	int			k, count = 0, holds;
	unsigned	at, *w;
	vec3_t		corner, lo, hi;
	short		*land = fpa_landcells ? fpa_landcells[y * fpa_gridsize[0] + x] : NULL;
	qboolean	mixed = land && z >= land[0] && z <= land[1], under = land && z < land[0];

	VectorSet (corner, fpa_gridorigin[0] + x * 8, fpa_gridorigin[1] + y * 8, fpa_gridorigin[2] + z * 8);
	for (k = 0; k < 3; k++)
	{
		lo[k] = corner[k] + 0.01f;
		hi[k] = corner[k] + 7.99f;
	}
	holds = under ? 1 : fpa_bare && fpa_bare[y * fpa_gridsize[0] + x] ? 2 : FPA_BoxHolds (cl.worldmodel->nodes, lo, hi);
	if (before)
	{
		cells[i * 4] = cells[i * 4 + 1] = cells[i * 4 + 2] = holds == 1 ? FPA_PLAIN_COLOR : 0;
		cells[i * 4 + 3] = holds == 1 ? 255 : 0;
	}
	if (holds != 3 && (!mixed || holds == 1))
	{
		if (before && fpa_words[i])
			FPA_FreeWords (i);
		return;
	}
	at = fpa_words[i];
	if (!at && fpa_numspare)
		at = fpa_sparewords[--fpa_numspare];
	else if (!at)
	{
		at = fpa_numwords;
		FPA_AddWords (17);
	}
	if (!fpa_words[i])
		fpa_numfine++;
	w = fpa_words + at;
	memset (w, 0, 17 * sizeof (*w));
	if (holds == 3)
		FPA_FillFine (w, corner, 0, 0, 0, 8);
	if (mixed)
		FPA_FillLand (w, corner);
	for (k = 0; k < 512; k++)
		count += w[k >> 5] >> (k & 31) & 1;
	fpa_words[i] = at;
	if (count == 0 || count == 512)
	{
		FPA_FreeWords (i);		// it only seemed mixed
		if (cells[i * 4 + 3] != FPA_SKY_ALPHA)
			memset (cells + i * 4, count ? 255 : 0, 4);
		return;
	}
	fpa_filled[i] = count * 255 / 512;
	cells[i * 4] = cells[i * 4 + 1] = cells[i * 4 + 2] = FPA_PLAIN_COLOR;
	cells[i * 4 + 3] = FPA_MIXED_ALPHA;
}

static THREAD_LOCAL byte	*fpa_plantcells;	// the grid being built
#define FPA_SHARE_ROWS	8
static THREAD_LOCAL int		fpa_share[2] = {1, 0};	// of its strips of so many rows this thread does one of how many, which

static void FPA_PlantPut (const vec3_t at, const byte *color)
{
	int			i, k, c[3], u[3];
	unsigned	*w, bit;
	byte		*cell;

	for (k = 0; k < 3; k++)
	{
		u[k] = (int) floor (at[k] - fpa_gridorigin[k]);
		c[k] = u[k] >> 3;
		if (u[k] < 0 || c[k] >= fpa_gridsize[k])
			return;
	}
	if (c[1] / FPA_SHARE_ROWS % fpa_share[0] != fpa_share[1])
		return;
	i = c[0] + fpa_gridsize[0] * (c[1] + fpa_gridsize[1] * c[2]);
	cell = fpa_plantcells + i * 4;
	if (cell[3] && cell[3] != FPA_MIXED_ALPHA && cell[3] != FPA_LEAF_ALPHA)
		return;
	if (!cell[3])
	{
		FPA_FineCell (fpa_plantcells, i);
		cell[3] = FPA_LEAF_ALPHA;
	}
	w = fpa_words + fpa_words[i];
	k = (u[0] & 7) + 8 * (u[1] & 7) + 64 * (u[2] & 7);
	bit = 1u << (k & 31);
	if (w[k >> 5] & bit)
		return;
	w[k >> 5] |= bit;
	if (!fpa_filled[i])
		memcpy (cell, color, 3);
	fpa_filled[i] = q_min (fpa_filled[i] + ((u[0] ^ u[1] ^ u[2]) & 1), 255);	// 512 units a cell
	for (k = 0; k < 3; k++)		// the color of what is in it, on the whole
		cell[k] += ((int) color[k] - cell[k]) / 8;
}

/*
=============
FPA_PlantSeason

The year's first quarter is spring (FPA_SetupSky).
=============
*/
int FPA_PlantSeason (void)
{
	static const int	skins[4] = {5, 0, 1, 6};
	return skins[(int) floor (fpa_turnnow / (fpa_seasondays * fpa_dayturns)) & 3];
}

/*
=============
FPA_FineSlabs

What the partly filled cells hold took three quarters of the time a new grid takes, so several
threads share it, each some strips of the grid (narrow ones by turns, or one would have all the
wood) with the words it finds in them. What comes out is the same as from one: a cell is one
thread's, and they all go through the plants in the same order.
=============
*/
typedef struct { byte b[24576]; } fpastate_t;
static void FPA_StateCopy (fpastate_t *s, int way);
static SDL_atomic_t	fpa_drop;	// the one being made isn't wanted any more

typedef struct
{
	fpastate_t	*state;
	const void	*props, *far_;
	byte		*cells;
	qboolean	apart;
	int			share[2];
	SDL_Thread	*thread;
	unsigned	*words;		// what it found: its cells' places, then the bits
	int			numwords, numfine, *spare, numspare;
} fpaslab_t;

static int FPA_FineSlab (void *arg)
{
	fpaslab_t	*s = (fpaslab_t *) arg;
	int			n, x, y, z;
	float		share[4];

	if (s->apart)
		SDL_SetThreadPriority (SDL_THREAD_PRIORITY_LOW);
	FPA_StateCopy (s->state, 1);
	FPA_PropsUse (s->props);
	FPA_FarUse (s->far_);
	n = fpa_gridsize[0] * fpa_gridsize[1] * fpa_gridsize[2];
	fpa_sparewords = NULL;
	fpa_numspare = fpa_roomspare = fpa_numfine = 0;
	fpa_numwords = n;
	fpa_maxwords = n + n / 4;
	fpa_words = (unsigned *) calloc (fpa_maxwords, sizeof (unsigned));
	for (z = 0; z < fpa_gridsize[2]; z++)
		for (y = 0; y < fpa_gridsize[1]; y++)
			for (x = 0; x < fpa_gridsize[0] && y / FPA_SHARE_ROWS % s->share[0] == s->share[1]; x++)
				FPA_MakeFine (s->cells, x + fpa_gridsize[0] * (y + fpa_gridsize[1] * z), x, y, z, false);
	fpa_plantcells = s->cells;
	fpa_share[0] = s->share[0];
	fpa_share[1] = s->share[1];
	share[0] = fpa_gridorigin[1];
	share[1] = FPA_SHARE_ROWS * FPA_GRID_CELL;
	share[2] = s->share[0];
	share[3] = s->share[1];
	if (!s->apart || !SDL_AtomicGet (&fpa_drop))
		FPA_PlantBits (fpa_gridbox[0], fpa_gridbox[1], share, FPA_PlantPut);
	s->words = fpa_words; s->numwords = fpa_numwords; s->numfine = fpa_numfine;
	s->spare = fpa_sparewords; s->numspare = fpa_numspare;
	return 0;
}

static void FPA_FineSlabs (byte *cells)
{
	fpaslab_t	slabs[8];
	fpastate_t	state;
	int			i, k, x, y, z, base, num = CLAMP (1, SDL_GetCPUCount () - 4, (int) countof (slabs)), n = fpa_numwords;

	FPA_StateCopy (&state, 0);
	memset (slabs, 0, sizeof (slabs));
	for (i = 0; i < num; i++)
	{
		fpaslab_t	*s = &slabs[i];
		s->state = &state;
		s->props = FPA_PropsUsed ();
		s->far_ = FPA_FarHeld ();
		s->cells = cells;
		s->apart = fpa_apart;
		s->share[0] = num;
		s->share[1] = i;
		s->thread = SDL_CreateThread (FPA_FineSlab, "FPA grid slab", s);
		if (!s->thread)
			Sys_Error ("FPA_FineSlabs: no thread");
	}
	for (i = 0; i < num; i++)
	{
		fpaslab_t	*s = &slabs[i];
		SDL_WaitThread (s->thread, NULL);
		base = fpa_numwords - n;
		FPA_AddWords (s->numwords - n);
		memcpy (fpa_words + n + base, s->words + n, (s->numwords - n) * sizeof (unsigned));
		for (z = 0; z < fpa_gridsize[2]; z++)
			for (y = 0; y < fpa_gridsize[1]; y++)
				for (x = 0, k = fpa_gridsize[0] * (y + fpa_gridsize[1] * z); x < fpa_gridsize[0] && y / FPA_SHARE_ROWS % num == i; x++, k++)
					if (s->words[k])
						fpa_words[k] = s->words[k] + base;
		for (k = 0; k < s->numspare; k++)
		{
			if (fpa_numspare == fpa_roomspare)
				fpa_sparewords = (int *) realloc (fpa_sparewords, (fpa_roomspare = fpa_roomspare * 2 + 256) * sizeof (int));
			fpa_sparewords[fpa_numspare++] = s->spare[k] + base;
		}
		fpa_numfine += s->numfine;
		free (s->words);
		free (s->spare);
	}
}

static void FPA_BuildFine (byte *cells)
{
	int			i, k, n, rows;
	const char	*data;
	char		key[128], value[128], cls[64], model[16];
	vec3_t		hung;

	n = fpa_gridsize[0] * fpa_gridsize[1] * fpa_gridsize[2];
	free (fpa_filled);
	fpa_filled = (byte *) calloc (n, 1);
	fpa_numwords = fpa_numfine = fpa_numboxes = fpa_numspare = 0;
	fpa_seenold = true;
	if (!fpa_apart)		// (the same map's: it stays)
	{
		if (fpa_leadtexture)
			GL_DeleteNativeTexture (fpa_leadtexture);
		fpa_leadtexture = 0;
	}
	if (fpa_gridcell != 8)
		return;
	FPA_AddWords (n);
	FPA_FineSlabs (cells);

	data = cl.worldmodel->entities;
	while (data && (data = COM_Parse (data)) != NULL && com_token[0] == '{')
	{
		cls[0] = model[0] = 0;
		VectorCopy (vec3_origin, hung);
		while ((data = COM_Parse (data)) != NULL && com_token[0] != '}')
		{
			q_strlcpy (key, com_token, sizeof (key));
			if ((data = COM_Parse (data)) == NULL)
				break;
			q_strlcpy (value, com_token, sizeof (value));
			if (!strcmp (key, "classname"))
				q_strlcpy (cls, value, sizeof (cls));
			else if (!strcmp (key, "model"))
				q_strlcpy (model, value, sizeof (model));
			else if (!strcmp (key, "origin"))
				sscanf (value, "%f %f %f", &hung[0], &hung[1], &hung[2]);
		}
		k = model[0] == '*' ? atoi (model + 1) : 0;
		if (k <= 0 || k >= cl.worldmodel->numsubmodels || !strcmp (cls, "fpa_glass"))
			continue;
		if (!strcmp (cls, "fpa_window"))
			FPA_AddWindow (cells, &cl.worldmodel->submodels[k]);
		else if (fpa_far && (hung[0] < fpa_gridorigin[0] - 100.f || hung[1] < fpa_gridorigin[1] - 100.f
			|| hung[0] > fpa_gridorigin[0] + fpa_gridsize[0] * FPA_GRID_CELL + 100.f || hung[1] > fpa_gridorigin[1] + fpa_gridsize[1] * FPA_GRID_CELL + 100.f))
			;				// of a house beyond this light window
		else if (fpa_numboxes < FPA_ALL_BOXES)
		{
			const dmodel_t	*m = &cl.worldmodel->submodels[k];
			byte			color[3];
			vec3_t			n;
			FPA_TextureColor (m->numfaces ? cl.worldmodel->textures[cl.worldmodel->surfaces[m->firstface].texinfo->texnum] : NULL, color);
			q_strlcpy (fpa_box[fpa_numboxes].model, model, sizeof (fpa_box[0].model));
			for (i = 0; i < 3; i++)
			{
				fpa_box[fpa_numboxes].mins[i] = m->mins[i];
				fpa_box[fpa_numboxes].maxs[i] = m->maxs[i];
				fpa_box[fpa_numboxes].color[i] = color[i] / 255.f;
				fpa_box[fpa_numboxes].at[i] = hung[i];
			}
			fpa_box[fpa_numboxes].turn = 0.f;
			if (m->numfaces)
			{
				FPA_BroadFace (m, n);
				if (fabsf (n[2]) < 0.1f && q_min (fabsf (n[0]), fabsf (n[1])) > 1e-4f)
					FPA_BoxTurned (m, atan2f (n[1], n[0]), &fpa_box[fpa_numboxes].turn, fpa_box[fpa_numboxes].mins, fpa_box[fpa_numboxes].maxs);
			}
			fpa_numboxes++;
		}
		else
			Con_Warning ("fpa: more than %d doors and shutters\n", FPA_ALL_BOXES);
	}

	n = fpa_numwords;
	rows = (n + (fpa_land.on ? 17 * 16384 : 0) + 4095) / 4096;	// room for what digging leaves partly filled
	FPA_AddWords (rows * 4096 - fpa_numwords);
	fpa_numwords = n;
	fpa_finerows = rows;
}

/*
=============
FPA_BuildLeaps

In every empty cell's red, how many cells (straight or slantwise) to the nearest
that isn't, so a ray crosses open air in a few leaps (the shaders' FPA_Step). Two
sweeps, each cell one more than the least of its neighbors already done.
=============
*/
#define FPA_LAND_LEAP	24

static void FPA_BuildLeaps (byte *cells)
{
	int sx = fpa_gridsize[0], sy = fpa_gridsize[1], sz = fpa_gridsize[2], way, i, x, y, z, dx, dy, dz, n, k, to[13][3], step[13];

	for (i = 0; i < sx * sy * sz; i++)
		if (!cells[i * 4 + 3])
			cells[i * 4] = fpa_land.on ? FPA_LAND_LEAP : 255;
	n = 0;		// the neighbors already gone past
	for (dz = -1; dz <= 0; dz++)
		for (dy = -1; dy <= (dz ? 1 : 0); dy++)
			for (dx = -1; dx <= (dz || dy ? 1 : -1); dx++, n++)
			{
				to[n][0] = dx; to[n][1] = dy; to[n][2] = dz;
				step[n] = 4 * (dx + sx * (dy + sy * dz));
			}
	for (way = 1; way >= -1; way -= 2)
		for (i = way > 0 ? 0 : sx * sy * sz - 1; i >= 0 && i < sx * sy * sz; i += way)
		{
			byte	*c = cells + i * 4;
			int		best = c[0];
			if (c[3])
				continue;
			x = i % sx; y = i / sx % sy; z = i / (sx * sy);
			if (x && y && z && x < sx - 1 && y < sy - 1 && z < sz - 1)
				for (k = 0; k < n; k++)
				{
					const byte	*o = c + step[k] * way;
					int			b = o[3] ? 1 : o[0] + 1;
					best = q_min (best, b);
				}
			else
				for (k = 0; k < n; k++)
				{
					int		nx = x + to[k][0] * way, ny = y + to[k][1] * way, nz = z + to[k][2] * way;
					if (nx < 0 || ny < 0 || nz < 0 || nx >= sx || ny >= sy || nz >= sz)
						continue;
					best = q_min (best, c[step[k] * way + 3] ? 1 : c[step[k] * way] + 1);
				}
			if (fpa_land.on)
				best = q_min (best, FPA_LAND_LEAP);		// so earth thrown up changes few of them
			c[0] = best;
		}
}

static double	fpa_lightticks;		// FPA_LightClock

/*
=============
FPA_RememberLight

The world shader's remembered light (gl_shaders.h FPA_REMEMBER): somewhere to keep
it, the frame's number, and a number that changes when all of it is to be forgotten:
a new map, or the sun jumping (a test, a rest).
=============
*/
static void FPA_RememberLight (void)
{
	static GLuint	cache;
	static vec3_t	sun;
	static int		epoch;

	if (fpa_seenold || (DotProduct (r_framedata.fpasun, r_framedata.fpasun) > 0.5f && DotProduct (sun, r_framedata.fpasun) < 0.99996f))		// half a degree
		epoch++;
	VectorCopy (r_framedata.fpasun, sun);
	r_framedata.fpaboxcount[1] = (int) fmod (fpa_lightticks, 65536.0);
	r_framedata.fpaboxcount[2] = epoch & 255;
	r_framedata.fpaboxcount[3] = r_framecount;
	if (!fpa_numfine)
		return;
	if (!cache)
	{
		glGenTextures (1, &cache);
		GL_BindNative (GL_TEXTURE0, GL_TEXTURE_2D, cache);
		GL_ObjectLabelFunc (GL_TEXTURE, cache, -1, "fpa remembered light");
		GL_TexStorage2DFunc (GL_TEXTURE_2D, 1, GL_RGBA32UI, 2048, 2048);
	}
	GL_BindImageTextureFunc (3, cache, 0, GL_FALSE, 0, GL_READ_WRITE, GL_RGBA32UI);
}

/*
=============
Light by the spot (DESIGN.md "Modernizing the engine: what the measurements say")

On maps with thin walls the solid world's light is worked out once for each spot of
about a unit in view, not for every pixel of it (about 25 to a spot). The world is
drawn three times: its depth alone; then each pixel finds its spot in a table on the
card (FPA_FindSpots; gl_shaders.h FPA_SPOTS 2) and notes its place there, the first
pixel to reach one putting it on a list; a compute shader lights the listed spots
(FPA_LightSpots); and last the world, which only reads them. fpa_light_spots 0: every
pixel lit by itself, as before, to compare; so are glass, cut-out textures and
anti-aliased pictures.
=============
*/
#define FPA_SPOTS_MAX	1048576		// as gl_shaders.h FPA_SPOTS_BUFFER
#define FPA_SPOTS_BYTES	(16 + (GLsizeiptr) FPA_SPOTS_MAX * (8 + 4 + 4 + 32))

static GLuint	fpa_spotbuffer, fpa_spotpicture;
static int		fpa_spotpicw, fpa_spotpich;

qboolean FPA_SpotsOn (void)
{
	return fpa_light_spots.value && fpa_numfine && r_framedata.fpagridsize[3] && framebufs.scene.samples <= 1;
}

void FPA_BindSpots (void)
{
	GL_BindBufferRange (GL_SHADER_STORAGE_BUFFER, 4, fpa_spotbuffer, 0, FPA_SPOTS_BYTES);
	GL_BindImageTextureFunc (6, fpa_spotpicture, 0, GL_FALSE, 0, GL_READ_WRITE, GL_R32UI);
}

void FPA_FindSpots (void)
{
	static const GLuint none[4] = {0, 1, 1, 0};
	if (!fpa_spotbuffer)
	{
		GLuint zero = 0;
		fpa_spotbuffer = GL_CreateBuffer (GL_SHADER_STORAGE_BUFFER, GL_DYNAMIC_COPY, "fpa light by the spot", FPA_SPOTS_BYTES, NULL);
		GL_ClearBufferSubDataFunc (GL_SHADER_STORAGE_BUFFER, GL_R32UI, 0, FPA_SPOTS_BYTES, GL_RED_INTEGER, GL_UNSIGNED_INT, &zero);
	}
	if (!fpa_spotpicture || fpa_spotpicw != vid.width || fpa_spotpich != vid.height)
	{
		if (!fpa_spotpicture)
			glGenTextures (1, &fpa_spotpicture);
		fpa_spotpicw = vid.width;
		fpa_spotpich = vid.height;
		GL_BindNative (GL_TEXTURE0, GL_TEXTURE_2D, fpa_spotpicture);
		GL_ObjectLabelFunc (GL_TEXTURE, fpa_spotpicture, -1, "fpa each pixel's spot");
		glTexImage2D (GL_TEXTURE_2D, 0, GL_R32UI, fpa_spotpicw, fpa_spotpich, 0, GL_RED_INTEGER, GL_UNSIGNED_INT, NULL);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	}
	GL_BindBuffer (GL_SHADER_STORAGE_BUFFER, fpa_spotbuffer);
	GL_ClearBufferSubDataFunc (GL_SHADER_STORAGE_BUFFER, GL_RGBA32UI, 0, 16, GL_RGBA_INTEGER, GL_UNSIGNED_INT, none);
	FPA_BindSpots ();
}

void FPA_LightSpots (void)
{
	GL_BeginGroup ("fpa light spots");
	GL_MemoryBarrierFunc (GL_SHADER_STORAGE_BARRIER_BIT | GL_COMMAND_BARRIER_BIT | GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
	GL_UseProgram (glprogs.fpa_spots);
	FPA_BindSpots ();
	if (fpa_snowtexture)
		GL_BindNative (GL_TEXTURE8, GL_TEXTURE_2D, fpa_snowtexture);
	GL_BindBufferFunc (GL_DISPATCH_INDIRECT_BUFFER, fpa_spotbuffer);
	GL_DispatchComputeIndirectFunc (0);
	GL_MemoryBarrierFunc (GL_SHADER_STORAGE_BARRIER_BIT);
	GL_EndGroup ();
}

/*
=============
FPA_NearBoxes

Which of them the light asks for: all where there are few enough, else the nearest. Kept in order,
so that none changes its place while one walks between two
=============
*/
static void FPA_NearBoxes (qboolean *near_)
{
	int		i, j, k;

	for (i = 0; i < fpa_numboxes; i++)
		near_[i] = fpa_numboxes <= FPA_MAX_BOXES;
	for (k = 0; k < FPA_MAX_BOXES && fpa_numboxes > FPA_MAX_BOXES; k++)
	{
		float	best = 1e30f;
		for (i = 0, j = -1; i < fpa_numboxes; i++)
		{
			vec3_t	d;
			VectorSubtract (fpa_box[i].at, r_refdef.vieworg, d);
			if (!near_[i] && DotProduct (d, d) < best)
				best = DotProduct (d, d), j = i;
		}
		near_[j] = true;
	}
}

/*
=============
FPA_SetBoxes

The doors and shutters where they stand this frame, straight from our local
server: what the player can't see still stops light.
=============
*/
static qboolean	fpa_boxmoves[FPA_MAX_BOXES];	// those that move this frame

static void FPA_SetBoxes (void)
{
	int		i, j, n = 0;
	qcvm_t	*old = qcvm;
	qboolean	near_[FPA_ALL_BOXES];

	r_framedata.fpaboxcount[0] = 0;
	if (!fpa_numboxes || !sv.active)
		return;
	FPA_NearBoxes (near_);
	PR_SwitchQCVM (NULL);
	PR_SwitchQCVM (&sv.qcvm);
	for (i = 1; i < qcvm->num_edicts && n < FPA_MAX_BOXES; i++)
	{
		edict_t		*ed = EDICT_NUM (i);
		const char	*model;
		if (ed->free || !ed->v.modelindex || (model = PR_GetString (ed->v.model))[0] != '*')
			continue;
		for (j = 0; j < fpa_numboxes && strcmp (model, fpa_box[j].model); j++)
			;
		if (j < fpa_numboxes && near_[j])
		{
			float	yaw = DEG2RAD (ed->v.angles[1]) + fpa_box[j].turn, c = cosf (yaw), s = sinf (yaw), mid[3];
			float	(*out)[4] = &r_framedata.fpabox[n++ * 3];
			int		k;
			for (k = 0; k < 3; k++)
			{
				mid[k] = (fpa_box[j].mins[k] + fpa_box[j].maxs[k]) * 0.5f;
				out[1][k] = (fpa_box[j].maxs[k] - fpa_box[j].mins[k]) * 0.5f;
				out[2][k] = fpa_box[j].color[k];
			}
			out[0][0] = ed->v.origin[0] + mid[0] * c - mid[1] * s;
			out[0][1] = ed->v.origin[1] + mid[0] * s + mid[1] * c;
			out[0][2] = ed->v.origin[2] + mid[2];
			out[0][3] = c;
			out[1][3] = s;
			if (memcmp (fpa_box[j].stood, out, sizeof (fpa_box[j].stood)))
			{
				memcpy (fpa_box[j].stood, out, sizeof (fpa_box[j].stood));
				fpa_box[j].moved = r_framecount;
				fpa_box[j].tick = (int) fmod (fpa_lightticks, 65536.0);
			}
			out[2][3] = (float) fpa_box[j].tick;
			fpa_boxmoves[n - 1] = fpa_box[j].moved == r_framecount;
		}
	}
	PR_SwitchQCVM (NULL);
	PR_SwitchQCVM (old);
	r_framedata.fpaboxcount[0] = n;
}

/*
=============
FPA_LightClock

What stands still keeps its light, and that is looked at again a share at a time, only
because the sky moves on. The share goes by the clock and by how fast the sky changes, not
by the frame: the faster the game ran, the more often all of it was worked out for nothing.
A round is all of it once: eight seconds, less when the sky changes by more than two hundredths
meanwhile. What sees the sun is another matter: that changes only as the sun moves, however fast its
color goes at dusk, so the remembered rays have a clock of their own (user, 2026-12-27: by the house
"the fps jumps all over the place": at sunset every ray was walked again each second, not each eighth). Where something else has changed (land dug, the hour set) it hurries for a while.
While the game stands still (a menu is up) so does this, or shadows would creep on behind it.
=============
*/
#define FPA_ROUND_MOST	8.f		// seconds
#define FPA_ROUND_TICKS	160.0	// the world shader's remembered light is kept for up to 128 of these
#define FPA_RUSH		130		// frames

static float	fpa_lightstep;		// how much of a round this frame is
static int		fpa_dugrest;		// so many frames more the grass's light round what was dug is looked at again
static float	fpa_dugrestat[4];	// there: lowest x, y, highest
static double	fpa_dugtick[8];		// when each of r_framedata.fpadug was
static double	fpa_lightrounds;	// all of them so far
static int		fpa_lightrush;		// frames left

static void FPA_SkyNow (float now[12])
{
	int		i;

	for (i = 0; i < 3; i++)
	{
		now[i] = r_framedata.fpasun[i];
		now[3 + i] = r_framedata.fpasuncolor[i];
		now[6 + i] = r_framedata.fpamooncolor[i];
		now[9 + i] = r_framedata.fpaskylight[i];
	}
}

static void FPA_LightClock (void)
{
	static float	was[12], rate, moves;
	static double	time;
	float			now[12], dt = cl.time == time ? 1e-4f : CLAMP (1e-4f, (float) host_rawframetime, 0.1f), most = 0.f, moved = 0.f;
	int				i;

	time = cl.time;
	FPA_SkyNow (now);
	for (i = 0; i < 12; i++)
	{
		most = q_max (most, fabsf (now[i] - was[i]));
		if (i == 2)
			moved = most;
	}
	memcpy (was, now, sizeof (was));
	if (most > 0.01f)
	{	// all at once
		most = moved = 0.f;
		fpa_lightrush = FPA_RUSH;
	}
	rate += (most / dt - rate) * dt;	// (over a second or so: the hour comes in steps)
	moves += (moved / dt - moves) * dt;
	fpa_lightstep = dt / CLAMP (1.f, 0.02f / q_max (rate, 1e-6f), FPA_ROUND_MOST);
	fpa_lightticks += q_max (dt / CLAMP (1.f, 0.01f / q_max (moves, 1e-6f), FPA_ROUND_MOST) * FPA_ROUND_TICKS, fpa_lightrush ? 1.0 : 0.0);
	for (i = 0; i < 8 && r_framedata.fpadug[i][3]; i++)
		if (fpa_lightticks - fpa_dugtick[i] > 1000.0)		// all has been looked at since
		{
			memmove (&r_framedata.fpadug[i], &r_framedata.fpadug[i + 1], (7 - i) * sizeof (r_framedata.fpadug[0]));
			memmove (&fpa_dugtick[i], &fpa_dugtick[i + 1], (7 - i) * sizeof (fpa_dugtick[0]));
			r_framedata.fpadug[7][3] = 0.f;
			i--;
		}
	if (fpa_lightrush)	// one round at once, and one more for what has bounced about meanwhile
		fpa_lightstep = q_max (fpa_lightstep, fpa_lightrush > FPA_RUSH - 17 ? 1.f / 16.f : 1.f / (FPA_RUSH - 17));
	fpa_lightrounds += fpa_lightstep;
	fpa_lightrush = q_max (fpa_lightrush - 1, 0);
}

// The card stops for the longest ray of each job, however little of it there is, and the driver has
// the drawing wait for it, so the jobs normally take turns: 0 probes, 1 haze, 2 grass, 3 straw, 4 water.
// The part of a round that job has to do now: 0 when it isn't its turn
#define FPA_LIGHT_TURNS	12
float FPA_LightShare (int job)
{
	static double	at[FPA_LIGHT_TURNS];
	float			share;
	qboolean		due = r_framecount % FPA_LIGHT_TURNS == job * 2;

	// A fast-changing sky can queue over 10000 probes in twelve frames.
	// Give a large batch an earlier turn without adding work to a quiet sky.
	if (job == 0 && !fpa_lightrush && r_framecount % 3 == 0 && fpa_lightrounds - at[0] >= 1. / 48.)
		due = true;
	if (!due && fpa_lightrush <= FPA_RUSH - 17)
		return 0.f;
	share = q_min (fpa_lightrounds - at[job], 1.);
	if (fpa_lightrush && fpa_lightrush <= FPA_RUSH - 17 && job > 1)	// all of what the probes light, while they settle, or it would show how far it is
		share = 1.f;
	at[job] = fpa_lightrounds;
	return share;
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
static int fpa_probespacing = 32;	// units, or one probe a square in Angband's levels
#define FPA_PROBE_SPACING	fpa_probespacing
#define FPA_PROBE_MAX		340		// x6 texels must fit the card's 2048 limit

static THREAD_LOCAL GLuint	fpa_probetexture;
static THREAD_LOCAL vec3_t	fpa_probeorigin;
static THREAD_LOCAL int		fpa_probesize[3];
static int		fpa_probeframe;
static THREAD_LOCAL int		*fpa_probelist, fpa_numprobes;	// the probes in open space, by their number
static THREAD_LOCAL byte		*fpa_probeair;	// by fpa_probelist's number: nothing near enough to take its light (1: but deep snow would be)
static THREAD_LOCAL byte		*fpa_probelit;	// by the probe's own number: it has had light worked out. One that hasn't goes first, or deep snow, which stands up among those in the air, is black till their turn comes
#define FPA_LIT_AT_ONCE	2048	// so many of those a frame
#define FPA_AIR_AT_ONCE	512		// and of those in the open air, every eighth frame: their long rays cost as much for a few as for many
#define FPA_AIR_SLOWER	12		// how many times less often those are refreshed: only what flies or falls is lit by them

#define FPA_PROBE_FRAMES	10		// each probe is refreshed once in so many (at most 4096 a frame)

// whether number i of the probes, or of the faces that keep their light, is
// refreshed this frame: as many each frame as the next
static qboolean FPA_RefreshNow (int i)
{
	return (i + fpa_probeframe) % q_max (FPA_PROBE_FRAMES, fpa_numprobes / 4096) == 0;
}

#define FPA_STIR_FRAMES	150		// how long a probe is refreshed quickly once its light changes: fifteen times, by when all but a thirtieth of the change is in
#define FPA_REST_SLOTS	640		// one at rest follows the sun: refreshed twice a round (FPA_LightClock), in so many shares
static THREAD_LOCAL int	*fpa_stirred;		// by fpa_probelist's number: the frame it goes back to rest
static int	fpa_stirlast;		// the frame the last of them does
static qboolean	fpa_probesdark = true;	// some may have had no light yet
static int	fpa_airstirred;		// the haze's, the same (FPA_KeepAir)
static float	fpa_airbox[2][3];	// where

static void FPA_BuildProbes (void)
{
	int		i, n, air = 0;

	for (i = 0; i < 3; i++)
	{
		fpa_probeorigin[i] = floor (fpa_gridbox[0][i] / FPA_PROBE_SPACING) * FPA_PROBE_SPACING + FPA_PROBE_SPACING / 2;
		n = (int) ceil ((fpa_gridbox[1][i] - fpa_probeorigin[i]) / FPA_PROBE_SPACING) + 1;
		fpa_probesize[i] = CLAMP (1, n, FPA_PROBE_MAX);
	}

	// those in open space (a door may still stand in one: the shader looks)
	n = fpa_probesize[0] * fpa_probesize[1] * fpa_probesize[2];
	fpa_probelist = (int *) realloc (fpa_probelist, n * sizeof (int));
	fpa_probeair = (byte *) realloc (fpa_probeair, n);
	free (fpa_probelit);
	fpa_probelit = (byte *) calloc (n, 1);
	fpa_probesdark = true;
	for (i = fpa_numprobes = 0; i < n; i++)
	{
		int k, c[3], q[3] = {i % fpa_probesize[0], i / fpa_probesize[0] % fpa_probesize[1], i / (fpa_probesize[0] * fpa_probesize[1])};
		for (k = 0; k < 3; k++)
		{
			c[k] = (int) floor ((fpa_probeorigin[k] + q[k] * FPA_PROBE_SPACING - fpa_gridorigin[k]) / FPA_GRID_CELL);
			if (c[k] < 0 || c[k] >= fpa_gridsize[k])
				break;
		}
		if (k == 3 && (fpa_mapcells[4 * (c[0] + fpa_gridsize[0] * (c[1] + fpa_gridsize[1] * c[2])) + 3] & ~(FPA_MIXED_ALPHA | FPA_LEAF_ALPHA)) == 0)
		{
			int		x, y, z, reach = (int) ceil (FPA_PROBE_SPACING / FPA_GRID_CELL) + 1;
			fpa_probeair[fpa_numprobes] = fpa_numfine > 0 ? 2 : 0;
			for (z = q_max (c[2] - reach, 0); z <= q_min (c[2] + reach, fpa_gridsize[2] - 1) && fpa_probeair[fpa_numprobes]; z++)
				for (y = q_max (c[1] - reach, 0); y <= q_min (c[1] + reach, fpa_gridsize[1] - 1) && fpa_probeair[fpa_numprobes]; y++)
					for (x = q_max (c[0] - reach, 0); x <= q_min (c[0] + reach, fpa_gridsize[0] - 1); x++)
					{
						byte	a = fpa_mapcells[4 * (x + fpa_gridsize[0] * (y + fpa_gridsize[1] * z)) + 3];
						if (a && a != FPA_SKY_ALPHA)
						{
							fpa_probeair[fpa_numprobes] = false;
							break;
						}
					}
			for (z = q_max (c[2] - reach - 6, 0); z < c[2] - reach && fpa_far && fpa_probeair[fpa_numprobes]; z++)
				if (fpa_mapcells[4 * (c[0] + fpa_gridsize[0] * (c[1] + fpa_gridsize[1] * z)) + 3])
					fpa_probeair[fpa_numprobes] = 1;
			air += fpa_probeair[fpa_numprobes] > 0;
			fpa_probelist[fpa_numprobes++] = i;
		}
	}
	if (!fpa_apart)
		Con_DPrintf ("FPA: %d probes, %d of them in the open air\n", fpa_numprobes, air);
	fpa_stirred = (int *) realloc (fpa_stirred, n * sizeof (int));
	for (i = 0; i < fpa_numprobes; i++)
		fpa_stirred[i] = fpa_probeframe + FPA_STIR_FRAMES;
}

/*
=============
FPA_FindSeen

Where walls are thin, a surface must not take bounce light from a probe on the
wall's other side: for every cell, once a map, which of the eight probes round it
nothing stands between (a bit each). Doors move, so the shaders look at them.
=============
*/
static void FPA_SeenTexture (void)
{
	if (!fpa_seentexture)
		glGenTextures (1, &fpa_seentexture);
	GL_BindNative (GL_TEXTURE15, GL_TEXTURE_3D, fpa_seentexture);
	GL_ObjectLabelFunc (GL_TEXTURE, fpa_seentexture, -1, "fpa probes seen");
	GL_TexImage3DFunc (GL_TEXTURE_3D, 0, GL_RG8UI, fpa_gridsize[0], fpa_gridsize[1], fpa_gridsize[2], 0, GL_RG_INTEGER, GL_UNSIGNED_BYTE, NULL);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_MAX_LEVEL, 0);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
}

static void FPA_SeenAll (void)
{
	int		z;

	FPA_SeenTexture ();
	GL_UseProgram (glprogs.fpa_seen);
	GL_BindImageTextureFunc (2, fpa_seentexture, 0, GL_TRUE, 0, GL_WRITE_ONLY, GL_RG8UI);
	for (z = 0; z < fpa_gridsize[2]; z++)
	{
		GL_Uniform3iFunc (0, 0, 0, z);
		GL_DispatchComputeFunc ((fpa_gridsize[0] + 7) / 8, (fpa_gridsize[1] + 7) / 8, 1);
	}
	GL_MemoryBarrierFunc (GL_TEXTURE_FETCH_BARRIER_BIT);
}

static void FPA_FindSeen (void)
{
	int		door = r_framedata.fpaboxcount[0];

	fpa_seenold = false;
	if (door)
	{	// as if there were none
		GLuint	buf;
		GLbyte	*ofs;
		r_framedata.fpaboxcount[0] = 0;
		GL_Upload (GL_UNIFORM_BUFFER, &r_framedata, sizeof (r_framedata), &buf, &ofs);
		GL_BindBufferRange (GL_UNIFORM_BUFFER, 0, buf, (GLintptr) ofs, sizeof (r_framedata));
	}
	FPA_SeenAll ();
	if (door)
	{
		GLuint	buf;
		GLbyte	*ofs;
		r_framedata.fpaboxcount[0] = door;
		GL_Upload (GL_UNIFORM_BUFFER, &r_framedata, sizeof (r_framedata), &buf, &ofs);
		GL_BindBufferRange (GL_UNIFORM_BUFFER, 0, buf, (GLintptr) ofs, sizeof (r_framedata));
	}
}

/*
=============
FPA_FindStirs

Where walls are thin, what has changed since the last frame, and the probes near enough
for it to matter: a light that moved, changed or went, a door on the move, or the sky all
at once (a new map, a rest, a test). The sun's own slow way is left to the probes at rest.
=============
*/
static void FPA_Stir (const float *at, float reach)
{
	int		i, k;

	fpa_stirlast = fpa_probeframe + FPA_STIR_FRAMES;
	for (i = 0; i < fpa_numprobes; i++)
	{
		float	d = 0.f, v;
		int		q[3] = {fpa_probelist[i] % fpa_probesize[0], fpa_probelist[i] / fpa_probesize[0] % fpa_probesize[1], fpa_probelist[i] / (fpa_probesize[0] * fpa_probesize[1])};
		for (k = 0; at && k < 3; k++)
		{
			v = fpa_probeorigin[k] + q[k] * FPA_PROBE_SPACING - at[k];
			d += v * v;
		}
		if (d <= reach * reach)
			fpa_stirred[i] = fpa_probeframe + FPA_STIR_FRAMES;
	}
}

static void FPA_FindStirs (const gpulight_t *all, int n, qboolean newmap)
{
	static gpulight_t	was[MAX_DLIGHTS];
	static float		sky[12];
	static int			numwas;
	float				now[12];
	int					i, k;
	qboolean			jump = newmap;

	FPA_SkyNow (now);
	for (i = 0; i < 12; i++)
		jump |= fabs (now[i] - sky[i]) > 0.01f;		// a frame's own share of the day is far less
	memcpy (sky, now, sizeof (sky));
	if (jump)
	{
		FPA_Stir (NULL, 0.f);
		fpa_airstirred = fpa_probeframe + 9;	// all of it once: it keeps what is seen, not how bright
		for (i = 0; i < fpa_numprobes; i++)
			if (fpa_probeair[i])
				fpa_probelit[fpa_probelist[i]] = 0;		// their turn comes too seldom to follow it
		for (k = 0; k < 3; k++)
		{
			fpa_airbox[0][k] = -1e6f;
			fpa_airbox[1][k] = 1e6f;
		}
	}
	for (i = 0; i < q_max (n, numwas); i++)
	{
		static const gpulight_t	none;
		const gpulight_t		*a = i < numwas ? &was[i] : &none, *b = i < n ? &all[i] : &none;
		qboolean				changed = fabs (a->radius - b->radius) > 0.05f * b->radius;
		for (k = 0; k < 3; k++)
			changed |= fabs (a->pos[k] - b->pos[k]) > 6.f || fabs (a->color[k] - b->color[k]) > 0.05f;
		if (!changed)
			continue;
		if (a->radius)
			FPA_Stir (a->pos, a->radius + FPA_PROBE_SPACING);
		if (b->radius)
			FPA_Stir (b->pos, b->radius + FPA_PROBE_SPACING);
		was[i] = *b;
	}
	numwas = n;
	for (i = 0; i < r_framedata.fpaboxcount[0]; i++)
		if (fpa_boxmoves[i])
		{
			FPA_Stir (r_framedata.fpabox[i * 3], 400.f);	// a room's length
			for (k = 0; k < 3; k++)
			{
				float	at = r_framedata.fpabox[i * 3][k];
				if (fpa_airstirred <= fpa_probeframe)
				{
					fpa_airbox[0][k] = 1e6f;
					fpa_airbox[1][k] = -1e6f;
				}
				fpa_airbox[0][k] = q_min (fpa_airbox[0][k], at - 400.f);
				fpa_airbox[1][k] = q_max (fpa_airbox[1][k], at + 400.f);
			}
			fpa_airstirred = q_max (fpa_airstirred, fpa_probeframe + 20);
		}
}

/*
=============
FPA_KeepAir

The haze's share of light (DESIGN.md "Modernizing the engine: what the measurements
say", part 2): for every cell of still air, how much of it the sun and the first two
of the map's lights reach, kept on the card and worked out again a slice of the map a
frame: all of it in eight frames while a door swings, at rest once a round (FPA_LightClock).
=============
*/
#define FPA_AIR_LIGHTS	2
static GLuint	fpa_airtexture;

static int		fpa_airat, fpa_airfresh;	// the cell it is at; till which frame it is made faster, somewhere new

static void FPA_AirTexture (void)
{
	if (!fpa_airtexture)
		glGenTextures (1, &fpa_airtexture);
	GL_BindNative (GL_TEXTURE2, GL_TEXTURE_3D, fpa_airtexture);
	GL_ObjectLabelFunc (GL_TEXTURE, fpa_airtexture, -1, "fpa light in the air");
	GL_TexImage3DFunc (GL_TEXTURE_3D, 0, GL_RGBA8, fpa_gridsize[0], fpa_gridsize[1], fpa_gridsize[2], 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_MAX_LEVEL, 0);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
}

static void FPA_Carry (GLuint from, GLuint to, GLenum target, const int *old, const int *now, const int *oldsize, const int *size, int each, int rim);

// the grid has moved from old to org, in cells: what lies in both keeps its haze
static void FPA_AirCarry (const int *old, const int *org, const int *oldsize)
{
	GLuint	was = fpa_airtexture;

	if (!was)
		return;
	fpa_airtexture = 0;
	fpa_airat = 0;
	fpa_airfresh = fpa_probeframe + 128;
	FPA_AirTexture ();
	FPA_Carry (was, fpa_airtexture, GL_TEXTURE_3D, old, org, oldsize, fpa_gridsize, 1, 0);
	GL_DeleteNativeTexture (was);
}

static void FPA_KeepAir (qboolean newmap)
{
	static int	stirat;
	int			i, n = fpa_gridsize[0] * fpa_gridsize[1] * fpa_gridsize[2], share, lo[3] = {0, 0, 0}, size[3], *at = &fpa_airat;
	float		lights[FPA_AIR_LIGHTS][4];

	memcpy (size, fpa_gridsize, sizeof (size));

	if (newmap || !fpa_airtexture)
	{
		FPA_AirTexture ();
		fpa_airat = 0;
	}
	share = newmap ? n : (int) (n * q_max (FPA_LightShare (1), fpa_airfresh > fpa_probeframe ? 1.f / 128.f : 0.f));
	if (!newmap && fpa_airstirred > fpa_probeframe)
	{	// only what is near it
		for (i = 0; i < 3; i++)
		{
			lo[i] = (int) CLAMP (0.f, (fpa_airbox[0][i] - fpa_gridorigin[i]) / FPA_GRID_CELL, fpa_gridsize[i] - 1.f);
			size[i] = (int) CLAMP (1.f, (fpa_airbox[1][i] - fpa_gridorigin[i]) / FPA_GRID_CELL - lo[i] + 1.f, (float) (fpa_gridsize[i] - lo[i]));
		}
		n = size[0] * size[1] * size[2];
		share = (n + 511) / 8;
		at = &stirat;
	}
	if (!share)
		return;
	for (i = 0; i < FPA_AIR_LIGHTS; i++)
	{
		VectorCopy (fpa_fixed[i].origin, lights[i]);
		lights[i][3] = i < fpa_numfixed ? fpa_fixed[i].radius : 0.f;
	}
	GL_BeginGroup ("fpa light in the air");
	GL_UseProgram (glprogs.fpa_air);
	GL_Uniform4fvFunc (1, FPA_AIR_LIGHTS, lights[0]);
	GL_BindImageTextureFunc (2, fpa_airtexture, 0, GL_TRUE, 0, GL_WRITE_ONLY, GL_RGBA8);
	GL_Uniform3iFunc (3, lo[0], lo[1], lo[2]);
	GL_Uniform3iFunc (4, size[0], size[1], size[2]);
	if (*at >= n)
		*at = 0;
	for (share = q_min (share, n - *at); share > 0; share -= i, *at += i)
	{
		i = q_min ((share + 3) & ~3, 65532 * 4);	// four cells a group, as many groups as a card must take
		GL_Uniform1iFunc (0, *at);
		GL_DispatchComputeFunc (i / 4, 1, 1);
	}
	GL_EndGroup ();
	if (*at >= n)
		*at = 0;
}

/*
=============
FPA_UpdateProbes

Refreshes the next share of probes, lit by every light (not only those in
view: a torch behind the player still bounces off the wall in front).
=============
*/
static gpulight_t	fpa_probelights[MAX_DLIGHTS];
static int			fpa_numprobelights;

// lights the probes in the list, by the grid in use
static void FPA_LightProbes (const int *list, int count)
{
	int			job[4] = {0, count, fpa_probeframe, fpa_numprobelights};
	GLuint		buf;
	GLbyte		*ofs;

	GL_BeginGroup ("fpa light probes");
	GL_UseProgram (glprogs.fpa_probes);
	GL_Upload (GL_SHADER_STORAGE_BUFFER, fpa_probelights, sizeof (fpa_probelights[0]) * q_max (job[3], 1), &buf, &ofs);
	GL_BindBufferRange (GL_SHADER_STORAGE_BUFFER, 4, buf, (GLintptr) ofs, sizeof (fpa_probelights[0]) * q_max (job[3], 1));
	GL_Upload (GL_SHADER_STORAGE_BUFFER, list, sizeof (int) * count, &buf, &ofs);
	GL_BindBufferRange (GL_SHADER_STORAGE_BUFFER, 5, buf, (GLintptr) ofs, sizeof (int) * count);
	GL_Upload (GL_UNIFORM_BUFFER, job, sizeof (job), &buf, &ofs);
	GL_BindBufferRange (GL_UNIFORM_BUFFER, 1, buf, (GLintptr) ofs, sizeof (job));
	GL_BindImageTextureFunc (1, fpa_probetexture, 0, GL_TRUE, 0, GL_READ_WRITE, GL_RGBA16F);
	GL_DispatchComputeFunc ((count + 1) / 2, 1, 1);
	GL_EndGroup ();
}

static void FPA_UpdateProbes (void)
{
	gpulight_t	*all = fpa_probelights;
	static double	slot;
	static int	slotat;
	int			i, n = 0, count, first = 0, air = 0, *list, slots;
	dlight_t	*l, *lit;
	qboolean	rest = fpa_numfine && fpa_light_rest.value, newmap = fpa_numfine && fpa_seenold;

	if (!fpa_probetexture || !fpa_gridsize[0] || !glprogs.fpa_probes || !r_framedata.fpaprobesize[3])
		return;

	if (fpa_numfine && fpa_seenold)
		FPA_FindSeen ();
	if (fpa_seentexture)
		GL_BindNative (GL_TEXTURE15, GL_TEXTURE_3D, fpa_seentexture);

	if (r_dynamic.value)
		for (i = 0, l = cl_dlights; i < MAX_DLIGHTS && n < MAX_DLIGHTS; i++, l++)
		{
			if (l->spawn > cl.time || l->die < cl.time || !l->radius)
				continue;
			// the player's own without its flicker: the probes refresh a share at a time,
			// and each share would keep a different moment of it
			lit = l->minlight < 0.f ? &cl_carriedsteady : l;
			VectorCopy (lit->origin, all[n].pos);
			all[n].radius = lit->radius;
			VectorCopy (lit->color, all[n].color);
			all[n].minlight = 0.f;
			n++;
		}
	// the level's own, as the player's: without their flicker
	n += FPA_Lights ((float (*)[8]) (all + n), MAX_DLIGHTS - n, true);
	for (i = 0; i < fpa_numfixed && n < MAX_DLIGHTS; i++, n++)
	{
		float scale = d_lightstylevalue[fpa_fixed[i].style] / 256.f;
		if (fpa_fixed[i].burn <= FPA_EMBERS)
		{
			n--;
			continue;
		}
		if (rest && cl_lightstyle[fpa_fixed[i].style].length)
			scale = (cl_lightstyle[fpa_fixed[i].style].average - 'a') * 22 / 256.f;	// its flicker's average
		VectorCopy (fpa_fixed[i].origin, all[n].pos);
		all[n].radius = fpa_fixed[i].radius;
		VectorScale (fpa_fixed[i].color, scale * fpa_fixed[i].burn, all[n].color);
		all[n].minlight = 0.f;
	}

	fpa_probeframe++;
	slots = (int) (slot += FPA_LightShare (0) * 2.f * FPA_REST_SLOTS);
	slot -= slots;
	slotat = (slotat + slots) % (FPA_REST_SLOTS * FPA_AIR_SLOWER);
	if (rest)
		FPA_FindStirs (all, n, newmap);
	if (rest && FPA_HazeOn ())
		FPA_KeepAir (newmap);
	list = (int *) malloc (q_max (fpa_numprobes, 1) * sizeof (int));
	count = 0;
	if (rest && fpa_stirlast <= fpa_probeframe && !fpa_probesdark)
	{	// all of them at rest: only those whose turn it is
		int		all_ = FPA_REST_SLOTS * FPA_AIR_SLOWER, j;
		for (j = 0; j < q_min (slots, FPA_REST_SLOTS); j++)
			for (i = (j + all_ - slotat) % FPA_REST_SLOTS; i < fpa_numprobes; i += FPA_REST_SLOTS)
				if (fpa_probeair[i] <= (r_framedata.fpaclouds[3] >= 8.f) || (i + slotat) % all_ < slots)
					list[count++] = fpa_probelist[i];
	}
	else for (i = 0; i < fpa_numprobes; i++)
		if (!fpa_probelit[fpa_probelist[i]] ? (fpa_probeair[i] == 2 ? air++ < (fpa_probeframe & 7 ? 0 : FPA_AIR_AT_ONCE) : first++ < FPA_LIT_AT_ONCE) : fpa_probeair[i] > (r_framedata.fpaclouds[3] >= 8.f) ? (i + slotat) % (FPA_REST_SLOTS * FPA_AIR_SLOWER) < slots
			: rest && fpa_stirred[i] <= fpa_probeframe ? (i + slotat) % FPA_REST_SLOTS < slots : FPA_RefreshNow (i))
		{
			list[count++] = fpa_probelist[i] | (fpa_probelit[fpa_probelist[i]] ? 0 : 1 << 30);
			fpa_probelit[fpa_probelist[i]] = 1;
		}
	if (rest && fpa_stirlast <= fpa_probeframe)
		fpa_probesdark = first > FPA_LIT_AT_ONCE || air > (fpa_probeframe & 7 ? 0 : FPA_AIR_AT_ONCE);
	else
		fpa_probesdark = true;
	fpa_numprobelights = n;
	if (count)
	{
		FPA_LightProbes (list, count);
		GL_BindNative (GL_TEXTURE4, GL_TEXTURE_3D, fpa_probetexture);
	}
	free (list);
}

/*
=============
FPA_BuildSnowField

For the lying snow (FPA_DrawSnow), a column of the grid each: the ground (the
floor of the open space nearest the usual ground level), whether the sky is open over it, under a roof
or neither, what stands in the snow (solid a little above the usual ground
level), and, smoothly read in the shader, how far each column is from what
stands in the snow and from open sky: under a roof, the way the snow would
blow in, round walls and shut doors, not through them.
=============
*/
static THREAD_LOCAL GLuint	fpa_rooftexture;	// how high the roof over each column is (its underside; far down where there is none): no rain or snow falls below it; the layers of leaf and branch over it, and their height (fpa_link.c FPA_Crowns)
static THREAD_LOCAL float	*fpa_roofs;			// the same
static THREAD_LOCAL float	*fpa_columns;		// what fpa_snowtexture holds
static THREAD_LOCAL float	*fpa_tops;			// its numbers, till the card has them
static THREAD_LOCAL GLuint	fpa_toptexture;		// how high what stands on each column reaches (hail lands on it)
static THREAD_LOCAL float	fpa_usualground;	// over this height
static GLuint	fpa_calmtexture;	// how much of the wind is blocked (FPA_WindShelter)
static qboolean	fpa_calmdirty;		// what stands there has changed
#define FPA_SNOW_REACH	160.f	// units: the farthest a drift looks for what it lies behind
#define FPA_OPEN_REACH	64.f	// units: the farthest snow reaches in under a roof

// whether a wall or a shut door parts the middles of two columns, at height z; a
// gap must be a hand wide or so to let the snow through
static qboolean FPA_SnowStopped (int x, int y, int dx, int dy, float z)
{
	float	cell = FPA_GRID_CELL, len = sqrt (dx * dx + dy * dy);
	int		i, j, k, side;

	for (i = 1; i <= (int) cell; i++)
		for (side = -1; side <= 1; side++)
		{
			vec3_t p;
			p[0] = fpa_gridorigin[0] + (x + 0.5f) * cell + dx * (i - 0.5f) - dy / len * side * 2.5f;
			p[1] = fpa_gridorigin[1] + (y + 0.5f) * cell + dy * (i - 0.5f) + dx / len * side * 2.5f;
			p[2] = z;
			if (Mod_PointInLeaf (p, cl.worldmodel)->contents == CONTENTS_SOLID)
				return true;
			for (j = 0; j < fpa_numboxes; j++)
			{
				float	c = cosf (fpa_box[j].turn), s = sinf (fpa_box[j].turn), d[3], q[3];
				VectorSubtract (p, fpa_box[j].at, d);
				q[0] = d[0] * c + d[1] * s; q[1] = d[1] * c - d[0] * s; q[2] = d[2];
				for (k = 0; k < 3; k++)
					if (q[k] < fpa_box[j].mins[k] - 0.5f || q[k] > fpa_box[j].maxs[k] + 0.5f)
						break;
				if (k == 3)
					return true;
			}
		}
	return false;
}

/*
=============
fpa: trodden snow

How trodden the lying snow is everywhere on the map, a byte for each square unit: 0 as
it fell, 255 cleared. The snow stands that much lower there, and thin snow wears through
(gl_shaders.h, FPATreadTex). Each step leaves a print and packs the snow round it a
little, so a way often walked lies flat; new snow fills it all in again. In town people
keep the way to a door clear.
With no snow, grass is pressed down by a step and springs back in a few seconds; what
each step wears off it stays off, a trail in the end, until spring grows it back.
Two bytes a unit: how trodden the snow is, or while there is none how pressed the grass;
and how worn the grass.
=============
*/
#define FPA_TREAD_WALKED	230		// the most that feet do
static THREAD_LOCAL byte		*fpa_tread;
static THREAD_LOCAL int		fpa_treadw, fpa_treadh, fpa_treadunit;
static THREAD_LOCAL GLuint	fpa_treadtexture;
static THREAD_LOCAL int		fpa_treaddirty[4], fpa_treadused[4];	// lowest and highest x, y still to send; ever trodden
static THREAD_LOCAL float	fpa_treadground, fpa_treaddepth;
static THREAD_LOCAL qboolean	fpa_treadsnow;		// the first byte is snow's
static void FPA_StrawLoad (const char *mapname);
static THREAD_LOCAL byte		*fpa_grass;			// each column of the grid: how much grass grows underfoot, 0 none
static THREAD_LOCAL byte		*fpa_grasshow;		// two a column: how dry it is there, how near open water (fpa_far.c FarLook)
static THREAD_LOCAL qboolean	fpa_grassgone;		// some of it was dug up
static THREAD_LOCAL GLuint	fpa_grasstexture, fpa_grasslight, fpa_grasskept;	// that; the light on it, what it is known to see (FPA_DrawGrass)
static THREAD_LOCAL float	(*fpa_grasspatch)[4];	// the squares with any: their corner, their lowest and highest ground
static THREAD_LOCAL int		fpa_numgrasspatches;
static THREAD_LOCAL qboolean	fpa_grassdark;			// its light not worked out yet
static float	fpa_grassdead, fpa_grassfallen;	// 0-1
static float	fpa_groundwet;			// 0-1
static cvar_t	fpa_crust = {"fpa_crust", "-1", CVAR_NONE};	// testing aid: 0-1 how hard the snow's crust is, -1 by the weather
static float	fpa_snowcrust, fpa_snowrise;	// 0-1; units a crust holds you up
#define FPA_GRASS_PATCH	64
static double	fpa_turnnow;
extern double	fpa_dayturns;
extern int		fpa_seasondays;
static struct
{
	int		box[4];
	double	time;
} fpa_pressed[64];					// the last steps on grass


static void FPA_TreadGrow (int box[4], int x0, int y0, int x1, int y1)
{
	if (box[2] <= box[0])
	{
		box[0] = x0; box[1] = y0; box[2] = x1; box[3] = y1;
		return;
	}
	box[0] = q_min (box[0], x0); box[1] = q_min (box[1], y0);
	box[2] = q_max (box[2], x1); box[3] = q_max (box[3], y1);
}

// an oval at p, long by wide, lying along (c, s): much more trodden in its middle, none at its
// rim; at most most. hard: the share of it that is flat. clear: no less than much, not added. worn: 1 for the grass's wear
static void FPA_Tread (const float *p, float c, float s, float length, float wide, float much, float most, float hard, qboolean clear, int worn)
{
	float	unit = fpa_treadunit, r = q_max (length, wide) + unit;
	int		x, y, x0, x1, y0, y1;

	x0 = (int) floor ((p[0] - r - fpa_gridorigin[0]) / unit); x1 = (int) ceil ((p[0] + r - fpa_gridorigin[0]) / unit);
	y0 = (int) floor ((p[1] - r - fpa_gridorigin[1]) / unit); y1 = (int) ceil ((p[1] + r - fpa_gridorigin[1]) / unit);
	x0 = q_max (x0, 0); y0 = q_max (y0, 0); x1 = q_min (x1, fpa_treadw); y1 = q_min (y1, fpa_treadh);
	if (!fpa_tread || x0 >= x1 || y0 >= y1)
		return;
	for (y = y0; y < y1; y++)
		for (x = x0; x < x1; x++)
		{
			byte	*t = &fpa_tread[(y * fpa_treadw + x) * 2 + worn];
			float	dx = fpa_gridorigin[0] + (x + 0.5f) * unit - p[0], dy = fpa_gridorigin[1] + (y + 0.5f) * unit - p[1];
			float	a = (dx * c + dy * s) / length, b = (dy * c - dx * s) / wide, d = sqrt (a * a + b * b), v;
			if (d >= 1.f || *t >= most)
				continue;
			v = much * q_min (1.f, (1.f - d) / (1.f - hard));
			v = clear ? q_max (v, *t) : *t + v;
			*t = (byte) q_min (v, most);
		}
	FPA_TreadGrow (fpa_treaddirty, x0, y0, x1, y1);
	FPA_TreadGrow (fpa_treadused, x0, y0, x1, y1);
}

// a boot's print in snow at p, 32 cm long, lying along (c, s): the ball broad, the heel narrow
// and a little deeper; drag 0-1: the toe's scuff ahead of it, where the foot was pulled out
static void FPA_SnowPrint (const float *p, float c, float s, float much, float drag)
{
	float	ball[2] = {p[0] + c * 1.9f, p[1] + s * 1.9f}, heel[2] = {p[0] - c * 2.6f, p[1] - s * 2.6f}, toe[2] = {p[0] + c * 6.f, p[1] + s * 6.f};

	FPA_Tread (ball, c, s, 3.9f, 2.9f, much, FPA_TREAD_WALKED, 0.5f, false, 0);
	FPA_Tread (heel, c, s, 2.9f, 2.5f, much * 1.1f, FPA_TREAD_WALKED, 0.5f, false, 0);
	if (drag > 0.f)
		FPA_Tread (toe, c, s, 5.f, 1.6f, much * 0.4f * drag, FPA_TREAD_WALKED, 0.2f, false, 0);
}

// the way out from a door at p, wide across, the way (c, s): cleared at the door, only trodden farther out
static void FPA_TreadWay (const float *p, float c, float s, float wide)
{
	float	d, at[2];

	for (d = 0.f; d < 300.f; d += 2.f)
	{
		float	turn = 6.f * sin (d * 0.031f + p[0]) * q_min (d / 60.f, 1.f), far_ = CLAMP (0.f, (d - 110.f) / 190.f, 1.f);
		float	rag = far_ > 0.f ? sin (d * 0.37f + p[0]) * 5.f + sin (d * 0.91f + p[1]) * 3.f : 0.f;	// nobody shovels straight
		at[0] = p[0] + c * d - s * (turn + rag);
		at[1] = p[1] + s * d + c * (turn + rag);
		FPA_Tread (at, c, s, 16.f, (wide * 0.5f + 12.f) * (1.f - 0.45f * far_), far_ > 0.f ? 232.f - 160.f * far_ - fabs (rag) * 3.f : 255.f, 255.f, 0.6f, true, 0);
	}
}

static void FPA_TreadDoors (void)
{
	int		i, k, n;
	float	ways[64][5];

	if (!FPA_IsLevel (cl.worldmodel->name))
		return;		// at the farm nobody shovels: it lies up to the door till it is walked down (user, 2026-12-25)
	for (i = 0; i < fpa_numboxes; i++)
	{
		float	p[2], across[2];
		if (fpa_box[i].at[2] + fpa_box[i].mins[2] > fpa_treadground + 24.f)
			continue;		// a shutter
		for (k = 0; k < 2; k++)
		{
			p[k] = fpa_box[i].at[k] + (fpa_box[i].mins[k] + fpa_box[i].maxs[k]) * 0.5f;
			across[k] = fpa_box[i].maxs[k] - fpa_box[i].mins[k];
		}
		k = across[0] > across[1];		// both ways: indoors there is none to clear
		FPA_TreadWay (p, k ? 0.f : 1.f, k ? 1.f : 0.f, q_max (across[0], across[1]));
		FPA_TreadWay (p, k ? 0.f : -1.f, k ? -1.f : 0.f, q_max (across[0], across[1]));
	}
	n = FPA_ShopDoors (ways, 64);
	for (i = 0; i < n; i++)
		FPA_TreadWay (ways[i], ways[i][2], ways[i][3], ways[i][4]);
}

// smooth noise over the ground, 0-1
static float FPA_GrassNoise (float x, float y, unsigned salt)
{
	int		i, ix = (int) floor (x), iy = (int) floor (y);
	float	c[4], fx = x - ix, fy = y - iy;

	for (i = 0; i < 4; i++)
	{
		unsigned h = (unsigned) (ix + (i & 1)) * 0x9E3779B1u ^ (unsigned) (iy + (i >> 1)) * 0x85EBCA77u ^ salt * 0xC2B2AE3Du;
		h ^= h >> 16; h *= 0x7FEB352Du; h ^= h >> 15; h *= 0x846CA68Bu; h ^= h >> 16;
		c[i] = (h >> 16) / 65535.f;
	}
	fx = fx * fx * (3.f - 2.f * fx);
	fy = fy * fy * (3.f - 2.f * fy);
	return (c[0] + (c[1] - c[0]) * fx) * (1.f - fy) + (c[2] + (c[3] - c[2]) * fx) * fy;
}

/*
=============
The ground's water and what grows on it (fpa_ground.c; DESIGN.md "Dry spells", "Living
plants"), for the map's squares: the server's weather, a quarter-day at a time, worked out
from three years back when a map loads, then as each quarter begins. What the grass looks
like slides from one quarter's end to the next's in FPA_GROUND_STEPS.
=============
*/
#define FPA_GROUND_STEPS	64
static fpaquarter_t	fpa_quarters[FPA_MAX_QUARTERS];
static int			fpa_numquarters, fpa_yearlong = 112;
static unsigned		fpa_groundseed;
static int			fpa_groundtold = 1;	// one more for each new weather
static THREAD_LOCAL fpaground_t	fpa_ground;
static THREAD_LOCAL byte			*fpa_groundover, *fpa_groundlook;	// FPA_G_*; two quarters' looks
static THREAD_LOCAL float		*fpa_groundtop, *fpa_groundunder;
static THREAD_LOCAL qboolean		fpa_groundstale = true;
static THREAD_LOCAL byte			*fpa_groundmix, *fpa_groundwood;	// what the card has of the two looks; the leaves overhead
static THREAD_LOCAL struct { int shown, wide, high, blended; float winter[2][2]; } fpa_grounddone;	// the quarter it shows, the grid it is for, how far between the two; dead and fallen at the two quarters' ends
// the wildflowers: two quarters' looks (fpa_ground.c FPA_FlowerLook), and the squares with any now
typedef struct { float at[2]; unsigned what; float tall; } fpaflowered_t;
static THREAD_LOCAL byte			*fpa_flowerlook;
static THREAD_LOCAL fpaflowered_t	*fpa_flowered;
static THREAD_LOCAL int			fpa_numflowered;
cvar_t	fpa_garden = {"fpa_garden", "0", CVAR_NONE};	// testing: every wildflower in full flower north of you, in rows of nine by their numbers

static void FPA_HomeForget (void);

void FPA_GroundLine (const char *line)
{
	int				v[8];
	unsigned		seed;
	fpaquarter_t	*w;

	if (sscanf (line, "ground %u %d", &seed, &v[0]) == 2 && v[0] >= 16)
	{
		fpa_groundseed = seed;
		fpa_yearlong = v[0];
		fpa_numquarters = 0;
		fpa_groundstale = true;
		fpa_groundtold++;
		FPA_HomeForget ();
	}
	else if (sscanf (line, "quarter %d %d %d %d %d %d %d %d", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7]) == 8)
	{
		if (fpa_numquarters == FPA_MAX_QUARTERS)
			memmove (fpa_quarters, fpa_quarters + 1, --fpa_numquarters * sizeof (*w));
		w = &fpa_quarters[fpa_numquarters++];
		w->q = v[0];
		w->rain = v[1] / 10.f;
		w->dry = v[2] / 10.f;
		w->sun = v[3] / 100.f;
		w->temp = v[4] / 10.f;
		w->from = v[5];
		w->wind = v[6];
		w->snow = v[7];
	}
}

// Where trees keep off the light, for the flowers and grass under them: fpa_wood entities, "radius"
// units round their origin, "needles" 1 for conifers. For test maps, until trees are planted. And
// whether the map lies in the dry country: "_fpa_land" "dry"
static byte *FPA_GroundWood (int *dry)
{
	const char	*data = cl.worldmodel->entities;
	char		key[128], cls[64];
	byte		*wood = NULL;
	vec3_t		org;
	float		radius, needles;
	int			x, y;

	*dry = 0;
	while (data && (data = COM_Parse (data)) != NULL && com_token[0] == '{')
	{
		cls[0] = 0;
		org[0] = org[1] = radius = needles = 0.f;
		while ((data = COM_Parse (data)) != NULL && com_token[0] != '}')
		{
			q_strlcpy (key, com_token, sizeof (key));
			if ((data = COM_Parse (data)) == NULL)
				break;
			if (!strcmp (key, "classname"))
				q_strlcpy (cls, com_token, sizeof (cls));
			else if (!strcmp (key, "origin"))
				sscanf (com_token, "%f %f", &org[0], &org[1]);
			else if (!strcmp (key, "radius"))
				radius = atof (com_token);
			else if (!strcmp (key, "needles"))
				needles = atof (com_token);
			else if (!strcmp (key, "_fpa_land"))
				*dry = !strcmp (com_token, "dry");
		}
		if (strcmp (cls, "fpa_wood"))
			continue;
		if (!wood)
			wood = (byte *) calloc (fpa_gridsize[0], fpa_gridsize[1]);
		for (y = 0; y < fpa_gridsize[1]; y++)
			for (x = 0; x < fpa_gridsize[0]; x++)
			{
				float	dx = fpa_gridorigin[0] + (x + 0.5f) * FPA_GRID_CELL - org[0], dy = fpa_gridorigin[1] + (y + 0.5f) * FPA_GRID_CELL - org[1];
				float	leaf = CLAMP (0.f, (radius - sqrt (dx * dx + dy * dy)) / 60.f, 1.f) * 0.85f;
				if (leaf > 0.f)
					wood[y * fpa_gridsize[0] + x] = (byte) (leaf * 127.f) + (needles ? 128 : 0);
			}
	}
	return wood;
}

// each frame
static void FPA_GroundNow (void)
{
	double		now = fpa_turnnow / (fpa_dayturns / 4.0);
	int			q, i, n = fpa_gridsize[0] * fpa_gridsize[1], first;

	if (!fpa_numquarters)
	{	// no server: two years of plain weather
		for (i = 0; i < 2 * fpa_yearlong; i++)
		{
			fpaquarter_t	*w = &fpa_quarters[fpa_numquarters++];
			float			warm = -cos ((i % fpa_yearlong + fpa_yearlong / 8.f) * 2.f * M_PI / fpa_yearlong);
			memset (w, 0, sizeof (*w));
			w->q = i - 2 * fpa_yearlong + 1 + (int) floor (now);
			w->temp = 6.f + 13.f * warm;
			w->sun = 0.55f + 0.3f * warm;
			w->dry = q_max (w->temp, 0.f) * 0.55f;
			w->rain = i % 3 ? 0.f : 22.f;
			w->wind = 20.f;
		}
	}
	first = fpa_quarters[0].q;
	q = CLAMP (first + 1, (int) floor (now), fpa_quarters[fpa_numquarters - 1].q);
	if (fpa_groundstale || !fpa_ground.sq || q < fpa_ground.q || fpa_grounddone.wide != fpa_gridsize[0] || fpa_grounddone.high != fpa_gridsize[1])
	{
		fpaplace_t	at = {fpa_gridsize[0], fpa_gridsize[1], FPA_GRID_CELL, fpa_grass, fpa_groundover, fpa_groundtop, fpa_groundunder, NULL, 0,
			fpa_gridorigin[0] - fpa_homebox[0][0], fpa_gridorigin[1] - fpa_homebox[0][1], fpa_grasshow};
		unsigned	name = COM_HashString (cl.worldmodel->name);
		double		t = Sys_DoubleTime ();
		byte		*part = NULL;
		fpa_grounddone.wide = fpa_gridsize[0];
		fpa_grounddone.high = fpa_gridsize[1];
		free (fpa_groundwood);
		at.wood = fpa_groundwood = FPA_GroundWood (&at.dry);
		if (fpa_apart && fpa_kept[2] > fpa_kept[0] && fpa_kept[3] > fpa_kept[1])
		{	// what the grid before this one has too carries over as it stands (FPA_ApartTake)
			at.grass = part = (byte *) malloc (n);
			memcpy (part, fpa_grass, n);
			for (i = fpa_kept[1]; i < fpa_kept[3]; i++)
				memset (part + i * fpa_gridsize[0] + fpa_kept[0], 0, fpa_kept[2] - fpa_kept[0]);
		}
		FPA_GroundStart (&fpa_ground, &at, fpa_groundseed ^ name, fpa_yearlong, first);
		free (fpa_groundlook);
		free (fpa_groundmix);
		free (fpa_flowerlook);
		free (fpa_flowered);
		fpa_flowerlook = (byte *) malloc (n * 8);
		fpa_flowered = (fpaflowered_t *) malloc (n * sizeof (*fpa_flowered));
		fpa_groundlook = (byte *) malloc (n * 8);
		fpa_groundmix = (byte *) malloc (n * 4);
		for (i = 0; i < fpa_numquarters && fpa_quarters[i].q < q; i++)
			FPA_GroundStep (&fpa_ground, &fpa_quarters[i]);
		fpa_ground.at.grass = fpa_grass;
		free (part);
		if (!fpa_apart)
			Con_DPrintf ("FPA: the ground, %d by %d squares, %d quarter-days: %.0f ms\n", fpa_grounddone.wide, fpa_grounddone.high, i, (Sys_DoubleTime () - t) * 1000.0);
		fpa_grounddone.shown = q - 1;
		fpa_grounddone.blended = -1;
		fpa_groundstale = false;
	}
	for (; fpa_grounddone.shown < q; fpa_grounddone.shown++)
	{
		if (fpa_ground.q == fpa_grounddone.shown)
		{
			FPA_GroundLook (&fpa_ground, fpa_groundlook);
			FPA_FlowerLook (&fpa_ground, fpa_flowerlook);
			fpa_grounddone.winter[0][0] = fpa_ground.dead;
			fpa_grounddone.winter[0][1] = fpa_ground.fallen;
		}
		for (i = 0; i < fpa_numquarters; i++)
			if (fpa_quarters[i].q == fpa_grounddone.shown + 1)
				FPA_GroundStep (&fpa_ground, &fpa_quarters[i]);
		fpa_ground.q = fpa_grounddone.shown + 1;
		FPA_GroundLook (&fpa_ground, fpa_groundlook + n * 4);
		FPA_FlowerLook (&fpa_ground, fpa_flowerlook + n * 4);
		fpa_grounddone.winter[1][0] = fpa_ground.dead;
		fpa_grounddone.winter[1][1] = fpa_ground.fallen;
		fpa_grounddone.blended = -1;
	}
}

int FPA_GroundTold (fpatold_t *t, double *now)
{
	static int	num, told;
	static double	since;

	*now = fpa_turnnow / (fpa_dayturns / 4.0);
	if (num != fpa_numquarters || told != fpa_groundtold)
	{	// it comes a line at a time
		num = fpa_numquarters;
		told = fpa_groundtold;
		since = realtime;
	}
	if (!num || fpa_groundstale || realtime < since + 0.5)
		return 0;
	*now = CLAMP (fpa_quarters[0].q + 1, *now, fpa_quarters[num - 1].q);
	if (t)
	{
		memcpy (t->quarters, fpa_quarters, num * sizeof (fpa_quarters[0]));
		t->num = num;
		t->yearlong = fpa_yearlong;
		t->seed = fpa_groundseed ^ COM_HashString (cl.worldmodel->name);
		t->home[0] = fpa_homebox[0][0];
		t->home[1] = fpa_homebox[0][1];
	}
	return told;
}

static void FPA_GroundFrame (void)
{
	double		now = fpa_turnnow / (fpa_dayturns / 4.0);
	int			q, i, n = fpa_gridsize[0] * fpa_gridsize[1], s, sum[3] = {0, 0, 0};

	FPA_GroundNow ();
	q = CLAMP (fpa_quarters[0].q + 1, (int) floor (now), fpa_quarters[fpa_numquarters - 1].q);
	if (fpa_garden.value)
		fpa_grounddone.blended = -1;
	if (fpa_grassgone)
	{
		for (i = 0; i < n; i++)
			if (!fpa_grass[i])
				memset (fpa_groundlook + i * 4, 0, 4), memset (fpa_groundlook + (n + i) * 4, 0, 4), memset (fpa_flowerlook + i * 4, 0, 4), memset (fpa_flowerlook + (n + i) * 4, 0, 4);
		fpa_grassgone = false;
		fpa_grounddone.blended = -1;
	}
	s = (int) (CLAMP (0.0, now - q, 1.0) * FPA_GROUND_STEPS);
	if (s == fpa_grounddone.blended)
		return;
	fpa_grounddone.blended = s;
	fpa_grassdead = fpa_grounddone.winter[0][0] + (fpa_grounddone.winter[1][0] - fpa_grounddone.winter[0][0]) * s / FPA_GROUND_STEPS;
	fpa_grassfallen = fpa_grounddone.winter[0][1] + (fpa_grounddone.winter[1][1] - fpa_grounddone.winter[0][1]) * s / FPA_GROUND_STEPS;
	for (i = fpa_numflowered = 0; i < n; i++)
	{
		byte	*a = fpa_groundlook + i * 4, *b = a + n * 4, *t = fpa_groundmix + i * 4;
		t[0] = a[0] + (b[0] - a[0]) * s / FPA_GROUND_STEPS;
		t[1] = a[1] + (b[1] - a[1]) * s / FPA_GROUND_STEPS;
		t[2] = (i * 0x9E3779B1u >> 26) < (unsigned) s ? b[2] : a[2];		// its kind and flowers one square at a time
		t[3] = a[3] + (b[3] - a[3]) * s / FPA_GROUND_STEPS;
		if (t[0])
		{
			sum[0] += t[3];
			sum[1] += (int) (t[0] * q_min (t[1] * 3, 255) / 255);
			sum[2]++;
		}
		a = fpa_flowerlook + i * 4;
		b = a + n * 4;
		if (a[0] | b[0])
		{
			fpaflowered_t	*f = &fpa_flowered[fpa_numflowered];
			byte	c[4];
			int		k;
			memcpy (c, (i * 0x9E3779B1u >> 26) < (unsigned) s ? b : a, 4);
			if (a[0] == b[0])
				for (k = 1; k < 4; k++)
					c[k] = a[k] + (b[k] - a[k]) * s / FPA_GROUND_STEPS;
			if (!c[0] || !c[2])
				continue;
			f->at[0] = fpa_gridorigin[0] + (i % fpa_grounddone.wide + 0.5f) * FPA_GRID_CELL;
			f->at[1] = fpa_gridorigin[1] + (i / fpa_grounddone.wide + 0.5f) * FPA_GRID_CELL;
			f->what = c[0] | c[1] << 8 | c[2] << 16 | (unsigned) c[3] << 24;
			f->tall = t[1] / 255.f;
			fpa_numflowered++;
		}
	}
	if (sum[2] > n / 3)
	{	// (where little of it grows says nothing of the rest)
		fpa_meadowgoal[0] = sum[0] / 255.f / sum[2];
		fpa_meadowgoal[1] = sum[1] / 255.f / sum[2];
	}
	if (fpa_garden.value)
	{
		static float	at[2];
		if (fpa_garden.value > 1.f)		// 2: laid out anew where you stand
		{
			at[0] = r_refdef.vieworg[0];
			at[1] = r_refdef.vieworg[1];
			Cvar_SetValueQuick (&fpa_garden, 1.f);
		}
		for (i = fpa_numflowered = 0; i < (FPA_FLOWERS - 1) * 9; i++)
		{
			fpaflowered_t	*f = &fpa_flowered[fpa_numflowered++];
			f->at[0] = at[0] + (i / 9 % 9 - 4) * 44.f + (i % 3 - 1) * FPA_GRID_CELL;
			f->at[1] = at[1] + 60.f + i / 81 * 50.f + (i % 9 / 3 - 1) * FPA_GRID_CELL;
			f->what = (i / 9 + 1) | 0xffffff00u;
			f->tall = 0.f;
		}
	}
	GL_BindNative (GL_TEXTURE7, GL_TEXTURE_2D, fpa_grasstexture);
	glPixelStorei (GL_UNPACK_ALIGNMENT, 1);
	glTexSubImage2D (GL_TEXTURE_2D, 0, 0, 0, fpa_grounddone.wide, fpa_grounddone.high, GL_RGBA, GL_UNSIGNED_BYTE, fpa_groundmix);
	glPixelStorei (GL_UNPACK_ALIGNMENT, 4);
}

// how much grass the land lets stand, 0-255: where nothing was dug, not too steep; how: its two bytes of fpa_grasshow, or NULL
byte FPA_LandGrows (float x, float y, byte *how)
{
	float	s[2], much, straw, lush;
	int		mat = FPA_LandMat (x, y);
	byte	was[4] = {0, 0, 0, 0};

	if (mat >= 0)
	{	// tufts stand on bare earth too, but not on what was turned over
		if (!fpa_land.follows)
			return 0;
		FPA_FarMats (x, y, FPA_FarZ (x, y), was);
		if (was[mat] < 60 || FPA_LandTurned (x, y))
			return 0;
	}
	FPA_LandSlope (x, y, s);
	much = FPA_FarGrows (x, y, &straw, &lush);
	if (fpa_land.follows)
		much *= CLAMP (0.f, (0.9f - s[0] * s[0] - s[1] * s[1]) / 0.35f, 1.f);
	else if (s[0] * s[0] + s[1] * s[1] >= 0.8f)
		return 0;
	if (how)
	{
		how[0] = (byte) (straw * 255.f);
		how[1] = (byte) (lush * 255.f);
	}
	return much > 0.02f ? (byte) q_max (much * 255.f, 1.f) : 0;
}

static void FPA_PatchHeight (float *p)
{
	int		i, k;

	p[2] = p[3] = fpa_treadground;
	if (!fpa_land.on)
		return;
	p[2] = 1e6f;
	p[3] = -1e6f;
	for (i = 0; i <= FPA_GRASS_PATCH; i += FPA_LAND_CELL)
		for (k = 0; k <= FPA_GRASS_PATCH; k += FPA_LAND_CELL)
		{
			float	z = FPA_LandZ (p[0] + i, p[1] + k);
			if (z == FPA_NO_LAND)
				continue;
			p[2] = q_min (p[2], z);
			p[3] = q_max (p[3], z);
		}
}

// how far a body's feet are over the ground it walks on
static float FPA_FeetOver (const vec3_t org)
{
	return org[2] - 24.f - (fpa_land.on ? FPA_LandUnder (org[0], org[1], FPA_FEET) : fpa_treadground);
}

// where the ground is grass, by its texture's name
static void FPA_FindGrass (void)
{
	static const char *const	names[] = {"pasture", "grass", "heath", "meadow"};
	qmodel_t	*m = cl.worldmodel;
	int			i, j, k, x, y, lo[2], hi[2];

	fpa_groundstale = true;
	free (fpa_grass);
	fpa_grass = (byte *) calloc (fpa_gridsize[0], fpa_gridsize[1]);
	free (fpa_grasshow);
	fpa_grasshow = (byte *) calloc (fpa_gridsize[0], fpa_gridsize[1] * 2);
	for (i = 0; i < m->nummodelsurfaces; i++)
	{
		msurface_t	*s = &m->surfaces[m->firstmodelsurface + i];
		float		up = s->flags & SURF_PLANEBACK ? -s->plane->normal[2] : s->plane->normal[2];
		if (up < 0.9f || s->texinfo->texnum < 0 || s->texinfo->texnum >= m->numtextures || !m->textures[s->texinfo->texnum]
			|| fpa_land.on || fabs (s->mins[2] - fpa_treadground) > 24.f)
			continue;
		for (j = 0; j < (int) countof (names) && !strstr (m->textures[s->texinfo->texnum]->name, names[j]); j++)
			;
		if (j == countof (names))
			continue;
		for (k = 0; k < 2; k++)
		{
			lo[k] = q_max ((int) floor ((s->mins[k] + 0.5f - fpa_gridorigin[k]) / FPA_GRID_CELL), 0);
			hi[k] = q_min ((int) floor ((s->maxs[k] - 0.5f - fpa_gridorigin[k]) / FPA_GRID_CELL), fpa_gridsize[k] - 1);
		}
		for (y = lo[1]; y <= hi[1]; y++)
			for (x = lo[0]; x <= hi[0]; x++)
			{	// its middle inside the surface's edges
				float	at[2] = {fpa_gridorigin[0] + (x + 0.5f) * FPA_GRID_CELL, fpa_gridorigin[1] + (y + 0.5f) * FPA_GRID_CELL};
				int		left = 0, right = 0;
				for (k = 0; k < s->numedges; k++)
				{
					int		e = m->surfedges[s->firstedge + k];
					float	*a = m->vertexes[m->edges[abs (e)].v[e < 0]].position, *b = m->vertexes[m->edges[abs (e)].v[e >= 0]].position;
					float	d = (b[0] - a[0]) * (at[1] - a[1]) - (b[1] - a[1]) * (at[0] - a[0]);
					left += d > 0.01f;
					right += d < -0.01f;
				}
				for (k = 0; k < 9 && !(left && right); k++)
				{	// none under what lies on it
					vec3_t	p = {at[0] + (k % 3 - 1) * 3.f, at[1] + (k / 3 - 1) * 3.f, fpa_treadground + 3.4f};
					if (Mod_PointInLeaf (p, m)->contents == CONTENTS_SOLID)
						left = right = 1;
				}
				if (!left || !right)
					fpa_grass[y * fpa_gridsize[0] + x] = 255;
			}
	}

	if (fpa_land.on)
		for (y = 0; y < fpa_gridsize[1]; y++)
			for (x = 0; x < fpa_gridsize[0]; x++)
			{
				float	at[2] = {fpa_gridorigin[0] + (x + 0.5f) * FPA_GRID_CELL, fpa_gridorigin[1] + (y + 0.5f) * FPA_GRID_CELL}, z = FPA_LandZ (at[0], at[1]);
				byte	much;
				if (z == FPA_NO_LAND || !(much = FPA_LandGrows (at[0], at[1], &fpa_grasshow[(y * fpa_gridsize[0] + x) * 2])))
					continue;
				for (k = 0; k < 9; k++)
				{	// none under what lies on it
					vec3_t	p = {at[0] + (k % 3 - 1) * 3.f, at[1] + (k / 3 - 1) * 3.f, z + 3.4f};
					if (Mod_PointInLeaf (p, m)->contents == CONTENTS_SOLID)
						break;
				}
				if (k == 9)
					fpa_grass[y * fpa_gridsize[0] + x] = much;
			}
	if (fpa_land.on)
	{	// nor in a boat drawn up on it
		float	at[2], along[2], across[2], u, v;
		for (i = 0; (i = FPA_BoatNext (i, at, along, across)) != 0; )
			for (u = -1.f; u <= 1.f; u += 0.04f)
				for (v = -1.f; v <= 1.f; v += 0.1f)
				{
					if (fabs (v) > 1.05f - u * u * u * u)
						continue;
					x = (int) floor ((at[0] + along[0] * u + across[0] * v - fpa_gridorigin[0]) / FPA_GRID_CELL);
					y = (int) floor ((at[1] + along[1] * u + across[1] * v - fpa_gridorigin[1]) / FPA_GRID_CELL);
					if (x >= 0 && y >= 0 && x < fpa_gridsize[0] && y < fpa_gridsize[1])
						fpa_grass[y * fpa_gridsize[0] + x] = 0;
				}
	}

	// for the standing grass (FPA_DrawGrass)
	i = q_max (FPA_GRASS_PATCH / FPA_GRID_CELL, 1);
	free (fpa_grasspatch);
	fpa_grasspatch = (float (*)[4]) malloc ((fpa_gridsize[0] / i + 1) * (fpa_gridsize[1] / i + 1) * sizeof (*fpa_grasspatch));
	fpa_numgrasspatches = 0;
	for (y = 0; y < fpa_gridsize[1]; y += i)
		for (x = 0; x < fpa_gridsize[0]; x += i)
		{
			for (k = 0; k < i * i; k++)
				if (x + k % i < fpa_gridsize[0] && y + k / i < fpa_gridsize[1] && fpa_grass[(y + k / i) * fpa_gridsize[0] + x + k % i])
					break;
			if (k == i * i)
				continue;
			fpa_grasspatch[fpa_numgrasspatches][0] = fpa_gridorigin[0] + x * FPA_GRID_CELL;
			fpa_grasspatch[fpa_numgrasspatches][1] = fpa_gridorigin[1] + y * FPA_GRID_CELL;
			FPA_PatchHeight (fpa_grasspatch[fpa_numgrasspatches++]);
		}
	fpa_grassdark = true;
}

// whether boards lie on the ground at a square unit: its worn byte is then for wet footprints
static qboolean FPA_OnBoards (int x, int y)
{
	int i;
	for (i = -1; i <= 1; i++)		// not in the cracks between them
	{
		vec3_t	p = {fpa_gridorigin[0] + (x + 0.5f) * fpa_treadunit, fpa_gridorigin[1] + (y + 0.5f + i * 0.6f) * fpa_treadunit, fpa_treadground + 3.4f};
		if (Mod_PointInLeaf (p, cl.worldmodel)->contents == CONTENTS_SOLID)
			return true;
	}
	return false;
}

// a foot's print at p on boards, going (c, s); less: how much an old one dries
static void FPA_BoardPrint (const float *p, float c, float s, int less)
{
	int		x, y, x0 = (int) ((p[0] - fpa_gridorigin[0]) / fpa_treadunit) - 7, y0 = (int) ((p[1] - fpa_gridorigin[1]) / fpa_treadunit) - 7;

	for (y = q_max (y0, 0); y < q_min (y0 + 15, fpa_treadh); y++)
		for (x = q_max (x0, 0); x < q_min (x0 + 15, fpa_treadw); x++)
		{
			byte	*t = &fpa_tread[(y * fpa_treadw + x) * 2 + 1];
			float	dx = fpa_gridorigin[0] + (x + 0.5f) * fpa_treadunit - p[0], dy = fpa_gridorigin[1] + (y + 0.5f) * fpa_treadunit - p[1];
			float	a = dx * c + dy * s, b = dy * c - dx * s;
			qboolean	in = (a - 1.6f) * (a - 1.6f) / 12.f + b * b / 3.4f < 1.f || (a + 3.6f) * (a + 3.6f) / 3.2f + b * b / 2.4f < 1.f;	// the sole, the heel
			if ((less ? *t > 0 : in) && FPA_OnBoards (x, y))
				*t = less ? q_max (*t - less, 0) : 255;
		}
	FPA_TreadGrow (fpa_treaddirty, q_max (x0, 0), q_max (y0, 0), q_min (x0 + 15, fpa_treadw), q_min (y0 + 15, fpa_treadh));
}

// The ways people walk every day (DESIGN.md "Paths are worn, never drawn"): fpa_path entities,
// their "points" (x y x y ...) joined by a curve, "wide" units of bare earth down the middle.
// Never quite straight nor even: the earth frays out into thin, short grass
static void FPA_TreadPaths (void)
{
	const char	*data = cl.worldmodel->entities;
	char		key[128], cls[64], points[1024];
	float		wide, p[32][2];
	int			i, k, n, used;

	while (data && (data = COM_Parse (data)) != NULL && com_token[0] == '{')
	{
		cls[0] = points[0] = 0;
		wide = 16.f;
		while ((data = COM_Parse (data)) != NULL && com_token[0] != '}')
		{
			q_strlcpy (key, com_token, sizeof (key));
			if ((data = COM_Parse (data)) == NULL)
				break;
			if (!strcmp (key, "classname"))
				q_strlcpy (cls, com_token, sizeof (cls));
			else if (!strcmp (key, "points"))
				q_strlcpy (points, com_token, sizeof (points));
			else if (!strcmp (key, "wide"))
				wide = atof (com_token);
		}
		if (strcmp (cls, "fpa_path"))
			continue;
		for (n = i = 0; n < 32 && sscanf (points + i, "%f %f%n", &p[n][0], &p[n][1], &used) == 2; n++)
			i += used;
		for (i = 0; i + 1 < n; i++)
		{
			float	*a = p[q_max (i - 1, 0)], *b = p[i], *c = p[i + 1], *d = p[q_min (i + 2, n - 1)];
			float	len = sqrt ((c[0] - b[0]) * (c[0] - b[0]) + (c[1] - b[1]) * (c[1] - b[1])), t;
			for (t = 0.f; t < 1.f; t += 4.f / q_max (len, 4.f))
			{
				float	at[2], way[2], l, side, half;
				for (k = 0; k < 2; k++)
				{
					at[k] = 0.5f * (2.f * b[k] + (c[k] - a[k]) * t + (2.f * a[k] - 5.f * b[k] + 4.f * c[k] - d[k]) * t * t + (3.f * b[k] - a[k] - 3.f * c[k] + d[k]) * t * t * t);
					way[k] = 0.5f * (c[k] - a[k] + 2.f * (2.f * a[k] - 5.f * b[k] + 4.f * c[k] - d[k]) * t + 3.f * (3.f * b[k] - a[k] - 3.f * c[k] + d[k]) * t * t);
				}
				l = q_max (sqrt (way[0] * way[0] + way[1] * way[1]), 0.01f);
				side = (FPA_GrassNoise (at[0] / 37.f, at[1] / 37.f, 5) - 0.5f) * wide * 0.5f;
				half = wide * (0.35f + 0.4f * FPA_GrassNoise (at[0] / 23.f, at[1] / 23.f, 6));
				at[0] -= way[1] / l * side;
				at[1] += way[0] / l * side;
				// thin grass beside it, then the earth itself
				FPA_Tread (at, way[0] / l, way[1] / l, 14.f, half + wide * (0.7f + 0.8f * FPA_GrassNoise (at[0] / 31.f, at[1] / 31.f, 7)), 110.f, 255.f, 0.1f, true, 1);
				FPA_Tread (at, way[0] / l, way[1] / l, 9.f, half + 8.f, 225.f, 255.f, 0.2f, true, 1);
			}
		}
		// nothing worn into boards it comes to at either end
		for (i = 0; i < n; i += q_max (n - 1, 1))
		{
			int		x0 = (int) ((p[i][0] - fpa_gridorigin[0]) / fpa_treadunit), y0 = (int) ((p[i][1] - fpa_gridorigin[1]) / fpa_treadunit), x, y;
			for (y = q_max (y0 - 48, 0); y < q_min (y0 + 48, fpa_treadh); y++)
				for (x = q_max (x0 - 48, 0); x < q_min (x0 + 48, fpa_treadw); x++)
					if (fpa_tread[(y * fpa_treadw + x) * 2 + 1] && FPA_OnBoards (x, y))
						fpa_tread[(y * fpa_treadw + x) * 2 + 1] = 0;
		}
	}
}

// takes less off one of the two bytes over a box
static void FPA_TreadEase (const int box[4], int less, int worn)
{
	int		x, y;

	for (y = box[1]; y < box[3]; y++)
		for (x = box[0]; x < box[2]; x++)
		{
			byte *t = &fpa_tread[(y * fpa_treadw + x) * 2 + worn];
			*t = q_max (*t - less, 0);
		}
	if (box[2] > box[0])
		FPA_TreadGrow (fpa_treaddirty, box[0], box[1], box[2], box[3]);
}

// and sends what changed to the card
static void FPA_TreadSend (void)
{
	int		*u = fpa_treaddirty;

	if (u[2] <= u[0])
		return;
	GL_BindNative (GL_TEXTURE6, GL_TEXTURE_2D, fpa_treadtexture);
	glPixelStorei (GL_UNPACK_ALIGNMENT, 1);
	glPixelStorei (GL_UNPACK_ROW_LENGTH, fpa_treadw);
	glTexSubImage2D (GL_TEXTURE_2D, 0, u[0], u[1], u[2] - u[0], u[3] - u[1], GL_RG, GL_UNSIGNED_BYTE, fpa_tread + (u[1] * fpa_treadw + u[0]) * 2);
	glPixelStorei (GL_UNPACK_ROW_LENGTH, 0);
	glPixelStorei (GL_UNPACK_ALIGNMENT, 4);
	memset (fpa_treaddirty, 0, sizeof (fpa_treaddirty));
}

static qboolean	fpa_openair;

qboolean FPA_OpenAir (void)
{
	return fpa_openair;
}

static void FPA_TreadLevel (qboolean open, float ground)
{
	float	w = fpa_gridsize[0] * FPA_GRID_CELL, h = fpa_gridsize[1] * FPA_GRID_CELL;

	free (fpa_tread);
	fpa_tread = NULL;
	fpa_treadw = fpa_treadh = fpa_treadunit = 1;
	memset (fpa_treaddirty, 0, sizeof (fpa_treaddirty));
	memset (fpa_treadused, 0, sizeof (fpa_treadused));
	if (!fpa_apart)
		memset (fpa_pressed, 0, sizeof (fpa_pressed));
	fpa_openair = open;
	fpa_treadground = ground;
	fpa_treaddepth = 0.f;
	fpa_treadsnow = false;
	if (open)
	{
		while (w * h / (fpa_treadunit * fpa_treadunit) > 64e6f || q_max (w, h) / fpa_treadunit > 16384.f)
			fpa_treadunit *= 2;
		fpa_treadw = (int) w / fpa_treadunit;
		fpa_treadh = (int) h / fpa_treadunit;
	}
	fpa_tread = (byte *) calloc (fpa_treadw * 2, fpa_treadh);
	if (open)
	{
		FPA_FindGrass ();
		FPA_TreadPaths ();
	}
	else
	{	// the last map's goes, or it would be drawn by this one's grid, past the end of it
		free (fpa_grass);
		free (fpa_grasshow);
		fpa_grass = fpa_grasshow = NULL;
		fpa_numgrasspatches = 0;
	}
	memset (fpa_treaddirty, 0, sizeof (fpa_treaddirty));
}

// each frame: the player's steps, new snow filling the old ones in, grass springing back
#define FPA_SPRING_STEPS	50		// spring grows worn grass back a fiftieth at a time

float FPA_SnowRise (void)
{
	return fpa_snowrise;
}

// what was heaped up is less by that
static void FPA_SnowEven (float left)
{
	int		i;

	for (i = 0; fpa_land.snow && i < (fpa_land.w + 1) * (fpa_land.h + 1); i++)
		fpa_land.snow[i] = fpa_land.snow[i] * left < 0.05f ? 0.f : fpa_land.snow[i] * left;
}

static void FPA_TreadFrame (void)
{
	static vec3_t	last;
	static float	gone;		// units walked since the last step
	static int		steps, numpressed, grown;
	static qboolean	broke;		// the last step went through the crust
	float			under = 0.f;
	static double	eased, dried;
	static struct { float at[2], way[2]; double time; } prints[32];	// on boards
	static int		numprints;
	double			year;
	float			depth = r_framedata.fpaclouds[3], d;
	int				i;
	entity_t		*me = &cl_entities[cl.viewentity];

	if (!fpa_tread || fpa_treadw <= 1)
	{
		fpa_snowrise = 0.f;
		return;
	}
	if (cl.time < dried)
		memset (prints, 0, sizeof (prints));
	if (fpa_treadsnow != (depth >= 1.f))
	{
		fpa_treadsnow = !fpa_treadsnow;
		FPA_SnowEven (0.f);
		FPA_TreadEase (fpa_treadused, 255, 0);
		memset (fpa_pressed, 0, sizeof (fpa_pressed));
		if (fpa_treadsnow)
			FPA_TreadDoors ();
		fpa_treaddepth = depth;
	}
	else if (fpa_treadsnow && depth - fpa_treaddepth >= 1.f)
	{	// 12 cm hides everything
		FPA_SnowEven (1.f - q_min ((depth - fpa_treaddepth) / 12.f, 1.f));
		FPA_TreadEase (fpa_treadused, (int) (255.f * q_min ((depth - fpa_treaddepth) / 12.f, 1.f)), 0);
		FPA_TreadDoors ();
		fpa_treaddepth = depth;
	}
	else if (depth < fpa_treaddepth)
	{	// melting: the prints stay
		FPA_SnowEven (depth / fpa_treaddepth);
		fpa_treaddepth = depth;
	}

	// the first quarter of the year is spring (FPA_SetupSky)
	year = fpa_turnnow / (4.0 * fpa_seasondays * fpa_dayturns);
	i = (int) (floor (year) * FPA_SPRING_STEPS + q_min ((year - floor (year)) * 4.0, 1.0) * FPA_SPRING_STEPS);
	if (i > grown)
	{
		FPA_TreadEase (fpa_treadused, q_min (i - grown, FPA_SPRING_STEPS) * 256 / FPA_SPRING_STEPS, 1);
		FPA_TreadPaths ();
	}
	grown = i;
	FPA_TreadSend ();
	for (i = 0; i < fpa_numquarters && fpa_quarters[i].q < (int) floor (fpa_turnnow / (fpa_dayturns / 4.0)); i++)
		;
	fpa_snowcrust = fpa_crust.value >= 0.f ? fpa_crust.value : FPA_SnowCrust (fpa_quarters, i);

	{
		static double	then;
		float			days = (float) ((fpa_turnnow - then) / fpa_dayturns);
		then = fpa_turnnow;
		// wet while it rains or snows, and two hours after
		if (r_framedata.fpaskyhorizon[3] > 0.02f || r_framedata.fpaweather[0] > 0.02f || fpa_treadsnow)
			fpa_groundwet = 1.f;
		else if (days > 0.f)
			fpa_groundwet = q_max (fpa_groundwet - days * 12.f, 0.f);
	}

	{	// how trodden it is underfoot, and how high a crust holds you
		int		x = (int) ((me->origin[0] - fpa_gridorigin[0]) / fpa_treadunit), y = (int) ((me->origin[1] - fpa_gridorigin[1]) / fpa_treadunit);
		int		gx = (int) ((me->origin[0] - fpa_gridorigin[0]) / FPA_GRID_CELL), gy = (int) ((me->origin[1] - fpa_gridorigin[1]) / FPA_GRID_CELL);
		float	want = 0.f, step = (float) CLAMP (0.0, cl.time - cl.oldtime, 0.1);
		if (fpa_treadsnow && x >= 0 && y >= 0 && x < fpa_treadw && y < fpa_treadh)
		{
			under = fpa_tread[(y * fpa_treadw + x) * 2] / 255.f;
			if (fpa_snowcrust > 0.5f && !broke && cl.onground && depth * (1.f - under) > 15.f && FPA_FeetOver (me->origin) < 1.5f
				&& gx < fpa_gridsize[0] && gy < fpa_gridsize[1] && fpa_groundover[gy * fpa_gridsize[0] + gx] == FPA_G_OPEN)
				want = depth * 0.28f * (1.f - under);
		}
		if (fpa_snowrise < want)
			fpa_snowrise = q_min (want, fpa_snowrise + step * 50.f);
		else
			fpa_snowrise = q_max (want, fpa_snowrise - step * 130.f);
	}

	d = sqrt ((me->origin[0] - last[0]) * (me->origin[0] - last[0]) + (me->origin[1] - last[1]) * (me->origin[1] - last[1]));
	if (cl.onground && d > 0.01f && d < 64.f && FPA_FeetOver (me->origin) < 20.f && (gone += d) >= 20.f + 1.5f * sin (steps * 1.9f))	// 70 cm, a walking step
	{
		float	c = (me->origin[0] - last[0]) / d, s = (me->origin[1] - last[1]) / d, p[2];
		float	side = steps++ & 1 ? 1.f : -1.f, out = side * 3.f + 0.7f * sin (steps * 2.3f);	// no two alike
		int		x, y;
		gone = 0.f;
		p[0] = me->origin[0] - s * out;
		p[1] = me->origin[1] + c * out;
		if ((fpa_treadsnow || fpa_groundwet > 0.f) && FPA_FeetOver (me->origin) > 1.5f && FPA_FeetOver (me->origin) < 6.f)
		{	// wet or snowy feet on boards
			i = numprints++ & 31;
			prints[i].at[0] = p[0]; prints[i].at[1] = p[1];
			prints[i].way[0] = c; prints[i].way[1] = s;
			prints[i].time = cl.time;
			FPA_BoardPrint (p, c, s, 0);
		}
		x = (int) ((p[0] - fpa_gridorigin[0]) / FPA_GRID_CELL);
		y = (int) ((p[1] - fpa_gridorigin[1]) / FPA_GRID_CELL);
		broke = false;
		if (fpa_treadsnow && fpa_snowcrust > 0.5f && depth * (1.f - under) > 15.f)
		{	// a crust: it holds, all but scuffed, and now and then breaks
			broke = FPA_GrassNoise (p[0] / 9.f, p[1] / 9.f, 11) > 0.75f;
			if (broke)
			{
				FPA_Tread (p, c, s, 6.5f, 4.2f, 225.f, FPA_TREAD_WALKED, 0.7f, true, 0);
				FPA_Tread (p, c, s, 9.f, 7.f, 60.f, FPA_TREAD_WALKED, 0.4f, false, 0);
			}
			else
				FPA_Tread (p, c, s, 5.2f, 2.7f, 45.f, 90.f, 0.5f, false, 0);
		}
		else if (fpa_treadsnow)
		{	// one walk leaves prints, never a trench, however deep: a foot goes in about 16 cm before the
			// snow packed under it bears (a quarter of the way in deep snow, half in thin). The snow
			// round it settles a little, so only walking there again and again makes a path
			float	left = q_max (depth * (1.f - under), 1.f), in = 255.f * CLAMP (0.25f, 16.f / left, 0.53f) * (1.f - 0.7f * under);	// little in what is packed already
			float	turn = side * 0.12f + 0.06f * sin (steps * 3.1f);	// toes out
			FPA_SnowPrint (p, c * cos (turn) - s * sin (turn), s * cos (turn) + c * sin (turn), in, CLAMP (0.f, (left - 20.f) / 20.f, 1.f));
			FPA_Tread (p, c, s, 13.f, 9.f, 28.f * CLAMP (0.6f, 30.f / left, 1.f), 200.f, 0.2f, false, 0);
			if (under > 0.15f)	// walked before: the way itself packs, evenly
				FPA_Tread (me->origin, c, s, 24.f, 10.f + 1.5f * sin (steps * 1.7f), 40.f * q_min (under, 0.5f), 200.f, 0.3f, false, 0);
		}
		else if (fpa_grass && x >= 0 && y >= 0 && x < fpa_gridsize[0] && y < fpa_gridsize[1] && fpa_grass[y * fpa_gridsize[0] + x])
		{
			FPA_Tread (p, c, s, 6.f, 3.4f, 230.f, 255.f, 0.5f, true, 0);
			FPA_Tread (p, c, s, 13.f, 8.f, 14.f, 255.f, 0.3f, false, 1);
			i = numpressed++ & 63;
			memcpy (fpa_pressed[i].box, fpa_treaddirty, sizeof (fpa_treaddirty));
			fpa_pressed[i].time = cl.time;
		}
		FPA_TreadSend ();
	}
	VectorCopy (me->origin, last);

	// prints on boards dry, or melt, in a minute
	if (fabs (cl.time - dried) >= 1.0)
	{
		dried = cl.time;
		for (i = 0; i < 32; i++)
			if (prints[i].time > 0.0 && cl.time - prints[i].time > 25.0)
			{
				FPA_BoardPrint (prints[i].at, prints[i].way[0], prints[i].way[1], 7);
				if (cl.time - prints[i].time > 64.0)
					prints[i].time = 0.0;
			}
		FPA_TreadSend ();
	}

	// grass lies three seconds, and is up again in three more
	if (!fpa_treadsnow && fabs (cl.time - eased) >= 0.1)
	{
		eased = cl.time;
		for (i = 0; i < 64; i++)
			if (fpa_pressed[i].time > 0.0 && cl.time - fpa_pressed[i].time > 3.0)
			{
				FPA_TreadEase (fpa_pressed[i].box, 9, 0);
				FPA_TreadSend ();
				if (cl.time - fpa_pressed[i].time > 6.2)
					fpa_pressed[i].time = 0.0;
			}
	}
	if (fpa_numgrasspatches)
		FPA_GroundFrame ();
	GL_BindNative (GL_TEXTURE16, GL_TEXTURE_2D, fpa_numgrasspatches ? fpa_grasstexture : 0);	// for the ground under it
	GL_BindNative (GL_TEXTURE6, GL_TEXTURE_2D, fpa_treadtexture);
}

static qboolean FPA_Meets (vec3_t a, vec3_t b, vec3_t at)
{
	vec3_t	before;

	TraceLine (a, b, at);	// zeros if it meets nothing
	if (VectorLength (at) == 0.f)
		return false;
	VectorSubtract (a, b, before);
	VectorNormalize (before);
	VectorAdd (at, before, before);
	return Mod_PointInLeaf (before, cl.worldmodel)->contents != CONTENTS_SKY;	// not the sky's own lid
}

// A thin roof or a wall of boards can slip between the columns' cells, and rain and sun would
// reach the ground through it: beside what the cells did find, the map itself is asked
static void FPA_GroundShelter (const byte *kind, const float *grounds)
{
	int		nx = fpa_gridsize[0], ny = fpa_gridsize[1], x, y, i, k, dx, dy;
	float	cell = FPA_GRID_CELL;
	byte	*wall = (byte *) calloc (nx, ny);

	for (y = 1; y < ny - 1; y++)
		for (x = 1; x < nx - 1; x++)
		{
			float	ground = grounds[y * nx + x];
			vec3_t	a = {fpa_gridorigin[0] + (x + 0.5f) * cell, fpa_gridorigin[1] + (y + 0.5f) * cell, ground + 20.f}, b, at;
			i = y * nx + x;
			for (k = dy = -1; dy <= 1; dy++)
				for (dx = -1; dx <= 1; dx++)
					if (kind[i + dy * nx + dx] > 1)
						k = 1;
			if (k < 0 || kind[i] >= 3 || Mod_PointInLeaf (a, cl.worldmodel)->contents == CONTENTS_SOLID)
				continue;
			VectorCopy (a, b);
			b[2] = fpa_gridorigin[2] + fpa_gridsize[2] * cell;
			if (kind[i] == 1 && FPA_Meets (a, b, at))
			{
				fpa_groundover[i] = FPA_G_ROOF;
				fpa_groundunder[i] = at[2] - ground;
				fpa_groundtop[i] = fpa_groundunder[i] + cell;
			}
			for (k = 0; k < 2; k++)
			{	// to the next square east, and north
				VectorCopy (a, b);
				b[k] += cell;
				if (kind[i + (k ? nx : 1)] < 3 && FPA_Meets (a, b, at))
					wall[i + (at[k] + 0.5f - a[k] >= cell * 0.5f ? (k ? nx : 1) : 0)] = 1;
			}
		}
	for (i = 0; i < nx * ny; i++)
		if (wall[i] && fpa_groundover[i] != FPA_G_SOLID)
		{
			fpa_groundover[i] = FPA_G_SOLID;
			fpa_groundtop[i] = q_max (fpa_groundtop[i], 40.f);
		}
	free (wall);
}

static void FPA_BuildSnowField (const byte *cells)
{
	int		nx = fpa_gridsize[0], ny = fpa_gridsize[1], nz = fpa_gridsize[2];
	int		x, y, z, dx, dy, r, best, zref, pass, *count, *stands, *zrefs;		// zrefs: each column's usual ground, the land's where there is land
	float	cell = FPA_GRID_CELL, *field, *blown, *grounds, d, ex, ey;
	byte	*kind;

#define FPA_CELL(x, y, z) cells[((((z) * ny + (y)) * nx) + (x)) * 4 + 3]
	field = (float *) calloc (nx * ny * 4, sizeof (float));
	kind = (byte *) calloc (nx * ny, 1);
	count = (int *) calloc (nz + 1, sizeof (int));
	// the usual ground: the commonest height of ground open to the sky
	for (y = 0; y < ny; y++)
		for (x = 0; x < nx; x++)
			for (z = nz - 1; z >= 0; )
			{
				int top;
				for (; z >= 0 && FPA_CELL (x, y, z); z--)
					;
				top = z;
				for (; z >= 0 && !FPA_CELL (x, y, z); z--)
					;
				if (z >= 0 && top + 1 < nz && FPA_CELL (x, y, top + 1) == FPA_SKY_ALPHA)
					count[z + 1]++;
			}
	for (z = best = 0; z <= nz; z++)
		if (count[z] > count[best])
			best = z;
	if (fpa_land.on)
		best = (int) floor ((fpa_gridground - fpa_gridorigin[2]) / cell);	// a house's yard lies at 0
	zref = best;
	zrefs = (int *) malloc (nx * ny * sizeof (int));
	grounds = (float *) malloc (nx * ny * sizeof (float));
	for (y = 0; y < ny; y++)
		for (x = 0; x < nx; x++)
		{
			d = FPA_LandZ (fpa_gridorigin[0] + (x + 0.5f) * cell, fpa_gridorigin[1] + (y + 0.5f) * cell);
			zrefs[y * nx + x] = d == FPA_NO_LAND ? best : (int) floor ((d - fpa_gridorigin[2]) / cell + 0.5f);
			grounds[y * nx + x] = d == FPA_NO_LAND ? fpa_gridorigin[2] + best * cell : d;
		}
	// each column's ground: the floor of the open space nearest the usual
	// ground (under a roof, the floor below it; a roof's top keeps its snow
	// in the world shader), open to the sky or under a roof
	for (y = 0; y < ny; y++)
		for (x = 0; x < nx; x++)
		{
			int nearest = -1;
			byte open = 0;
			zref = zrefs[y * nx + x];
			for (z = nz - 1; z >= 0; )
			{
				int top;
				for (; z >= 0 && FPA_CELL (x, y, z); z--)
					;
				top = z;
				for (; z >= 0 && !FPA_CELL (x, y, z); z--)
					;
				if (top >= 0 && z >= 0 && abs (z + 1 - zref) * cell <= 24.f
					&& (nearest < 0 || abs (z + 1 - zref) < abs (nearest - zref)))
				{
					nearest = z + 1;
					if (z == zref && z > 0 && FPA_CELL (x, y, z) == FPA_MIXED_ALPHA)
						nearest = z;	// boards laid on the ground: the snow round them lies on it
					open = top + 1 < nz && FPA_CELL (x, y, top + 1) == FPA_SKY_ALPHA;
				}
			}
			if (nearest >= 0)
			{
				kind[y * nx + x] = open ? 1 : 2;
				field[(y * nx + x) * 4 + 2] = fpa_land.on && abs (nearest - zref) < 2 && grounds[y * nx + x] != 0.f ? grounds[y * nx + x] : fpa_gridorigin[2] + nearest * cell;
			}
		}
	// what is solid a little above the usual ground stands in the snow
	for (y = 0; y < ny; y++)
		for (x = 0; x < nx; x++)
			if (FPA_CELL (x, y, CLAMP (0, zrefs[y * nx + x] + (int) (12.f / cell), nz - 1)))
			{
				kind[y * nx + x] = 3;
				field[(y * nx + x) * 4 + 2] = grounds[y * nx + x];
			}
	// how far the snow has blown in under a roof to each column, from the
	// nearest open ground, column to column
	blown = (float *) malloc (nx * ny * sizeof (float));
	for (x = 0; x < nx * ny; x++)
		blown[x] = kind[x] == 1 ? -cell * 0.5f : FPA_OPEN_REACH;
	for (pass = 0; pass <= (int) (FPA_OPEN_REACH / cell) + 1; pass++)
		for (y = 1; y < ny - 1; y++)
			for (x = 1; x < nx - 1; x++)
				if (kind[y * nx + x] == 2)
					for (dy = -1; dy <= 1; dy++)
						for (dx = -1; dx <= 1; dx++)
						{
							int q = (y + dy) * nx + x + dx;
							d = blown[q] + sqrt (dx * dx + dy * dy) * cell;
							if (kind[q] != 3 && d < blown[y * nx + x] - 0.01f
								&& (cell > 8.f || !FPA_SnowStopped (x, y, dx, dy, grounds[y * nx + x] + 12.f)))
								blown[y * nx + x] = d;
						}
	// a wall with shelter behind it, or what stands in there: the snow against
	// its far side doesn't show through
	for (y = 0; y < ny; y++)
		for (x = 0; x < nx; x++)
			if (kind[y * nx + x] == 3)
			{
				qboolean out = false, in = false;
				for (dy = -1; dy <= 1; dy++)
					for (dx = -1; dx <= 1; dx++)
						if (x + dx >= 0 && y + dy >= 0 && x + dx < nx && y + dy < ny)
						{
							int q = (y + dy) * nx + x + dx;
							if (kind[q] == 1 || (kind[q] == 2 && blown[q] < FPA_OPEN_REACH))
								out = true;
							else if (kind[q] == 2)
								in = true;
						}
				if (in || !out)
					kind[y * nx + x] = 4;
			}
	// distances from each column's middle to the nearest edge of a column of
	// what stands in the snow (less than none inside it), and of open ground
	r = (int) ceil (FPA_SNOW_REACH / cell);
	stands = (int *) calloc ((nx + 1) * (ny + 1), sizeof (int));	// how many of them lie south and west of each
	for (y = 0; y < ny; y++)
		for (x = 0; x < nx; x++)
			stands[(y + 1) * (nx + 1) + x + 1] = stands[y * (nx + 1) + x + 1] + stands[(y + 1) * (nx + 1) + x] - stands[y * (nx + 1) + x] + (kind[y * nx + x] >= 3);
	for (y = 0; y < ny; y++)
		for (x = 0; x < nx; x++)
		{
			float *f = field + (y * nx + x) * 4, dobs = FPA_SNOW_REACH, dopen = FPA_OPEN_REACH;
			byte k = kind[y * nx + x];
			int x0 = q_max (x - r, 0), x1 = q_min (x + r + 1, nx), y0 = q_max (y - r, 0), y1 = q_min (y + r + 1, ny);
			if (k == 1 && stands[y1 * (nx + 1) + x1] - stands[y0 * (nx + 1) + x1] - stands[y1 * (nx + 1) + x0] + stands[y0 * (nx + 1) + x0] == 0)
			{	// open ground, and nothing stands near it
				f[0] = FPA_SNOW_REACH;
				f[1] = 0.f;
				f[3] = 1;
				continue;
			}
			for (dy = -r; dy <= r; dy++)
				for (dx = -r; dx <= r; dx++)
				{
					int qx = x + dx, qy = y + dy;
					if (qx < 0 || qy < 0 || qx >= nx || qy >= ny)
						continue;
					ex = q_max (abs (dx) * cell - cell * 0.5f, 0.f);
					ey = q_max (abs (dy) * cell - cell * 0.5f, 0.f);
					d = sqrt (ex * ex + ey * ey);
					if (kind[qy * nx + qx] >= 3 && d < dobs)
						dobs = d;
					if (kind[qy * nx + qx] == 1 && d < dopen)
						dopen = d;
				}
			f[0] = k >= 3 ? -cell * 0.5f : dobs;
			f[1] = k == 1 ? 0.f : k == 2 ? blown[y * nx + x] : dopen;
			f[3] = k;
		}
#undef FPA_CELL
	free (count);
	free (stands);
	free (blown);
	free (fpa_columns);
	fpa_columns = field;
	free (fpa_groundover);
	free (fpa_groundtop);
	free (fpa_groundunder);
	fpa_groundover = (byte *) calloc (nx, ny);
	fpa_groundtop = (float *) calloc (nx * ny, sizeof (float));
	fpa_groundunder = (float *) calloc (nx * ny, sizeof (float));
	for (y = 0; y < ny; y++)
		for (x = 0; x < nx; x++)
		{
			int i = y * nx + x;
			zref = zrefs[i];
			z = (((nz - 1) * ny + y) * nx + x) * 4 + 3;
			if (cells[z] && cells[z] != FPA_SKY_ALPHA && fpa_land.on)
				continue;	// no sky over it: outside the map, where there is nothing to shade the ground
			fpa_groundover[i] = kind[i] == 2 ? FPA_G_ROOF : kind[i] >= 3 ? FPA_G_SOLID : FPA_G_OPEN;
			for (z = q_max (zref + 1, 0); z < nz; z++)	// on a steep side the ground can lie under the grid
				if (cells[((z * ny + y) * nx + x) * 4 + 3] && cells[((z * ny + y) * nx + x) * 4 + 3] != FPA_SKY_ALPHA)
				{
					if (!fpa_groundunder[i])
						fpa_groundunder[i] = (z - zref) * cell;
					fpa_groundtop[i] = (z + 1 - zref) * cell;
				}
		}
	FPA_GroundShelter (kind, grounds);
	fpa_usualground = fpa_gridorigin[2] + best * cell;
	blown = (float *) malloc (nx * ny * sizeof (float));
	for (x = 0; x < nx * ny; x++)
		blown[x] = fpa_groundtop[x] + grounds[x] - fpa_usualground;
	free (fpa_tops);
	fpa_tops = blown;
	free (fpa_roofs);
	fpa_roofs = (float *) calloc (nx * ny * 3, sizeof (float));
	for (x = 0; x < nx * ny; x++)
	{
		d = fpa_groundunder[x];
		if (d > 0.f && fpa_groundover[x] != FPA_G_ROOF)
		{	// something stands here: the roof over it, by the map itself
			vec3_t	a = {fpa_gridorigin[0] + (x % nx + 0.5f) * cell, fpa_gridorigin[1] + (x / nx + 0.5f) * cell, grounds[x] + fpa_groundtop[x] + 1.f}, b, at;
			VectorCopy (a, b);
			b[2] = fpa_gridorigin[2] + fpa_gridsize[2] * cell;
			if (b[2] > a[2] && FPA_Meets (a, b, at))
				d = at[2] - grounds[x];
		}
		fpa_roofs[x * 3] = d > 0.f ? grounds[x] + d : -1e6f;
	}
	FPA_Crowns (fpa_roofs, nx, ny, fpa_gridorigin, cell, true);
	for (x = 0; x < nx * ny && kind[x] != 1; x++)
		;
	FPA_TreadLevel (x < nx * ny, fpa_usualground);
	free (kind);
	free (zrefs);
	free (grounds);
	if (!fpa_apart)
		fpa_calmdirty = true;
}

// The land's columns x0..x1, y0..y1 have moved: snow, grass and hail lie on them, and what grew
// where the turf is gone is gone too
static void FPA_LandLies (int x0, int y0, int x1, int y1)
{
	int		x, y, i, nx = fpa_gridsize[0];

	x0 = q_max (x0, 0); y0 = q_max (y0, 0);
	x1 = q_min (x1, nx - 1); y1 = q_min (y1, fpa_gridsize[1] - 1);
	if (!fpa_columns || x1 < x0 || y1 < y0)
		return;
	for (y = y0; y <= y1; y++)
		for (x = x0; x <= x1; x++)
		{
			float	at[2] = {fpa_gridorigin[0] + x * 8.f + 4.f, fpa_gridorigin[1] + y * 8.f + 4.f};
			i = y * nx + x;
			if (fpa_columns[i * 4 + 3] == 1.f)
				fpa_columns[i * 4 + 2] = FPA_LandZ (at[0], at[1]);
			if (fpa_grass && fpa_grass[i] && !FPA_LandGrows (at[0], at[1], NULL))
			{
				fpa_grass[i] = 0;
				fpa_grassgone = true;
			}
		}
	GL_BindNative (GL_TEXTURE6, GL_TEXTURE_2D, fpa_snowtexture);
	glPixelStorei (GL_UNPACK_ROW_LENGTH, nx);
	glTexSubImage2D (GL_TEXTURE_2D, 0, x0, y0, x1 - x0 + 1, y1 - y0 + 1, GL_RGBA, GL_FLOAT, fpa_columns + (y0 * nx + x0) * 4);
	glPixelStorei (GL_UNPACK_ROW_LENGTH, 0);
	for (i = 0; i < fpa_numgrasspatches; i++)
	{
		float	*p = fpa_grasspatch[i];
		if (p[0] <= fpa_gridorigin[0] + (x1 + 1) * 8.f && p[0] + FPA_GRASS_PATCH >= fpa_gridorigin[0] + x0 * 8.f
			&& p[1] <= fpa_gridorigin[1] + (y1 + 1) * 8.f && p[1] + FPA_GRASS_PATCH >= fpa_gridorigin[1] + y0 * 8.f)
			FPA_PatchHeight (p);
	}
}

// trees and other props come after the map, and may change
static void FPA_CrownsNow (void)
{
	if (!FPA_Crowns (fpa_roofs, fpa_gridsize[0], fpa_gridsize[1], fpa_gridorigin, FPA_GRID_CELL, false))
		return;
	GL_BindNative (GL_TEXTURE6, GL_TEXTURE_2D, fpa_rooftexture);
	glTexSubImage2D (GL_TEXTURE_2D, 0, 0, 0, fpa_gridsize[0], fpa_gridsize[1], GL_RGB, GL_FLOAT, fpa_roofs);
	fpa_calmdirty = true;
}

/*
=============
FPA_WindShelter

What is big enough blocks the wind (user, 2026-12-24): for each square of about a meter, how
much of it. Nearly all right behind a wall, less and less out to 12 times its height; some just
before it, where the wind piles up. Looked for up the wind in a fan, so behind what is narrow
the wind soon closes in again; leaves and branches let part of it through. Worked out again,
a few rows a frame, when the wind has turned.
=============
*/
#define FPA_CALM_RAYS	9
#define FPA_CALM_FAR	12.f	// times its height: how far behind it the wind is whole again

static void FPA_WindShelter (void)
{
	static float	*tall, *solid, from, now;	// each square: how high what stands there is, how much of the wind it stops
	static byte		*calm;
	static int		w, h, row;
	static float	highest;
	int				n = q_max (1, (int) (32.f / FPA_GRID_CELL + 0.5f)), nx = fpa_gridsize[0], ny = fpa_gridsize[1], i, k, x, y, rows, side;
	float			cell = n * FPA_GRID_CELL, dir = atan2 (r_framedata.fpaweather[2], r_framedata.fpaweather[1]);

	FPA_CrownsNow ();
	GL_BindNative (GL_TEXTURE22, GL_TEXTURE_2D, fpa_calmtexture);
	if (fpa_calmdirty)
	{
		fpa_calmdirty = false;
		if (!calm || w != (nx + n - 1) / n || h != (ny + n - 1) / n)
		{
			w = (nx + n - 1) / n;
			h = (ny + n - 1) / n;
			free (tall);
			free (solid);
			free (calm);
			tall = (float *) malloc (w * h * sizeof (*tall));
			solid = (float *) malloc (w * h * sizeof (*solid));
			calm = (byte *) calloc (w, h);
			if (!fpa_calmtexture)
				glGenTextures (1, &fpa_calmtexture);
			GL_BindNative (GL_TEXTURE22, GL_TEXTURE_2D, fpa_calmtexture);
			GL_ObjectLabelFunc (GL_TEXTURE, fpa_calmtexture, -1, "fpa wind shelter");
			glPixelStorei (GL_UNPACK_ALIGNMENT, 1);
			glTexImage2D (GL_TEXTURE_2D, 0, GL_R8, w, h, 0, GL_RED, GL_UNSIGNED_BYTE, calm);
			glPixelStorei (GL_UNPACK_ALIGNMENT, 4);
			glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
			glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
			glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
			glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
			glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		}
		memset (tall, 0, w * h * sizeof (*tall));
		memset (solid, 0, w * h * sizeof (*solid));
		highest = 0.f;
		for (y = 0; y < ny; y++)
			for (x = 0; x < nx; x++)
			{
				float	up = fpa_groundtop[y * nx + x], stops = 1.f, *crown = fpa_roofs + (y * nx + x) * 3;
				i = y / n * w + x / n;
				if (crown[1] > 0.f && crown[2] * 1.3f > up)		// their mean height is kept
				{
					up = crown[2] * 1.3f;
					stops = 0.8f * (1.f - exp (-0.6f * crown[1]));
				}
				if (up < 20.f || up * stops <= tall[i] * solid[i])
					continue;
				tall[i] = up;
				solid[i] = stops;
				highest = q_max (highest, up);
			}
		row = 0;
		from = 1e6f;
	}
	if (!row)
	{
		if (from < 1e5f && fabs (sin ((dir - from) * 0.5f)) < 0.026f)	// 3 degrees
			return;
		now = dir;
	}
	rows = q_min (h, row + q_max (1, 800 / w));
	for (; row < rows; row++)
		for (x = 0; x < w; x++)
		{
			float	sum[2] = {0.f, 0.f};
			for (side = 0; side < 2; side++)	// up the wind, then down it
				for (k = 0; k < FPA_CALM_RAYS; k++)
				{
					float	a = now + (k - FPA_CALM_RAYS / 2) * 0.105f, c = side ? cos (a) : -cos (a), s = side ? sin (a) : -sin (a);
					float	d, most = 0.f, far_ = highest * (side ? 1.5f : FPA_CALM_FAR);
					for (d = cell * 0.5f; d < far_; d += q_max (cell, d * 0.1f))
					{
						int		qx = (int) floor (x + 0.5f + c * d / cell), qy = (int) floor (row + 0.5f + s * d / cell);
						float	f;
						if (qx < 0 || qy < 0 || qx >= w || qy >= h)
							break;
						i = qy * w + qx;
						if (!tall[i])
							continue;
						f = 1.f - (d - cell * 0.5f) / (tall[i] * (side ? 1.5f : FPA_CALM_FAR));
						if (f > 0.f)
							most = q_max (most, solid[i] * (side ? 0.6f * f : 0.94f * f * sqrt (f)));
					}
					sum[side] += most / FPA_CALM_RAYS;
				}
			calm[row * w + x] = (byte) (255.f * q_max (sum[0], sum[1]) + 0.5f);
		}
	if (row < h)
		return;
	row = 0;
	from = now;
	glPixelStorei (GL_UNPACK_ALIGNMENT, 1);
	glTexSubImage2D (GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RED, GL_UNSIGNED_BYTE, calm);
	glPixelStorei (GL_UNPACK_ALIGNMENT, 4);
}

/*
=============
The land in the light grid (fpa_land.c): its cells and units filled at the start with the
map's, and again round what was dug or filled in (FPA_LandRelight)
=============
*/
static void FPA_LandColumn (int x, int y)
{
	float	at[2] = {fpa_gridorigin[0] + x * 8.f, fpa_gridorigin[1] + y * 8.f}, lo = 1e6f, hi = -1e6f;
	short	*c = fpa_landcells[y * fpa_gridsize[0] + x];
	int		k;

	if (FPA_LandZ (at[0] + 4.f, at[1] + 4.f) == FPA_NO_LAND)
	{
		c[0] = 0;
		c[1] = -1;
		return;
	}
	for (k = 0; k < 4; k++)
	{
		float	z = FPA_LandZ (at[0] + (k & 1) * 8.f, at[1] + (k >> 1) * 8.f) - fpa_gridorigin[2];
		lo = q_min (lo, z);
		hi = q_max (hi, z);
	}
	c[0] = q_max ((int) floor (lo / 8.f + 0.001f), 0);
	c[1] = q_min ((int) ceil (hi / 8.f - 0.001f) - 1, fpa_gridsize[2] - 1);		// less than the first where it is flat between two cells
}

static void FPA_LandColumns (void)
{
	int		x, y;

	free (fpa_landcells);
	fpa_landcells = NULL;
	if (!fpa_land.on || fpa_gridcell != 8)
		return;
	fpa_landcells = (short (*)[2]) malloc (fpa_gridsize[0] * fpa_gridsize[1] * sizeof (*fpa_landcells));
	for (y = 0; y < fpa_gridsize[1]; y++)
		for (x = 0; x < fpa_gridsize[0]; x++)
			FPA_LandColumn (x, y);
}

// the color of its ground in the cells its surface is in, and the one under them
static void FPA_PaintLand (byte *cells, int x, int y)
{
	static const byte	colors[1 + FPA_MATS][3] = {{58, 57, 33}, {56, 49, 39}, {78, 66, 47}, {76, 71, 62}};	// turf; as the shader draws the others
	short	*c = fpa_landcells[y * fpa_gridsize[0] + x];
	int		z, i;

	if (!c[0] && c[1] < 0)
		return;
	i = 1 + FPA_LandMat (fpa_gridorigin[0] + x * 8 + 4, fpa_gridorigin[1] + y * 8 + 4);
	for (z = q_max (c[0] - 1, 0); z <= c[1]; z++)
	{
		byte	*a = cells + 4 * (x + fpa_gridsize[0] * (y + fpa_gridsize[1] * z));
		if (a[3])
			memcpy (a, colors[i], 3);
	}
}

static void FPA_SendWords (int at, int n)
{
	while (n > 0)
	{
		int		x = at & 4095, much = q_min (n, 4096 - x);
		glTexSubImage2D (GL_TEXTURE_2D, 0, x, at >> 12, much, 1, GL_RED_INTEGER, GL_UNSIGNED_INT, fpa_words + at);
		at += much;
		n -= much;
	}
}

static void FPA_ApartDug (int x0, int y0, int x1, int y1);
static void FPA_GridUniforms (void);

// corners x0..x1, y0..y1 of the land have moved
void FPA_LandRelight (int x0, int y0, int x1, int y1)
{
	int		nx = fpa_gridsize[0], ny = fpa_gridsize[1], nz = fpa_gridsize[2], x, y, z, i, k, dx, dy, dz, box[6], ox, oy;
	int		*changed = NULL, numchanged = 0, room = 0, moved[4];
	byte	*part;
	vec3_t	mid;

	if (!fpa_landcells || !fpa_mapcells || (x0 == 0 && y0 == 0 && x1 >= fpa_land.w && y1 >= fpa_land.h))
		return;		// all of it: as the grid was made
	FPA_ApartDug (x0, y0, x1, y1);
	{	// what is lit past there looks again, and only that: once every stroke had all the light there is
		// worked out anew for two seconds, and the house in the distance cost twice as much (user, 2026-12-27)
		float		at[3] = {fpa_land.org[0] + (x0 + x1) * 4.f, fpa_land.org[1] + (y0 + y1) * 4.f, 0.f};
		int			r = CLAMP (3, (int) ceilf (sqrtf ((float) ((x1 - x0) * (x1 - x0) + (y1 - y0) * (y1 - y0))) * 0.4f), 31);
		at[2] = FPA_LandZ (at[0], at[1]);
		for (i = 0; i < 8; i++)
			if (r_framedata.fpadug[i][3] == 0.f || (fabsf (r_framedata.fpadug[i][0] - at[0]) + fabsf (r_framedata.fpadug[i][1] - at[1]) < 8.f && r_framedata.fpadug[i][3] < (r + 1) * 65536.f))
				break;
		if (i == 8)
		{	// the oldest goes
			i = 7;
			memmove (&r_framedata.fpadug[0], &r_framedata.fpadug[1], 7 * sizeof (r_framedata.fpadug[0]));
			memmove (&fpa_dugtick[0], &fpa_dugtick[1], 7 * sizeof (fpa_dugtick[0]));
		}
		fpa_dugtick[i] = fpa_lightticks;
		VectorCopy (at, r_framedata.fpadug[i]);
		r_framedata.fpadug[i][3] = r * 65536.f + (float) (int) fmod (fpa_lightticks, 65536.0);
		fpa_dugrest = 150;
		if (fpa_dugrestat[2] <= fpa_dugrestat[0])
			fpa_dugrestat[0] = fpa_dugrestat[1] = 1e6f, fpa_dugrestat[2] = fpa_dugrestat[3] = -1e6f;
		fpa_dugrestat[0] = q_min (fpa_dugrestat[0], at[0] - r * 8.f - 64.f); fpa_dugrestat[1] = q_min (fpa_dugrestat[1], at[1] - r * 8.f - 64.f);
		fpa_dugrestat[2] = q_max (fpa_dugrestat[2], at[0] + r * 8.f + 64.f); fpa_dugrestat[3] = q_max (fpa_dugrestat[3], at[1] + r * 8.f + 64.f);
	}
	ox = (int) ((fpa_land.org[0] - fpa_gridorigin[0]) / 8.f);
	oy = (int) ((fpa_land.org[1] - fpa_gridorigin[1]) / 8.f);
	x0 = q_max (x0 - 1 + ox, 0); y0 = q_max (y0 - 1 + oy, 0);
	x1 = q_min (x1 + ox, nx - 1); y1 = q_min (y1 + oy, ny - 1);
	if (x1 < x0 || y1 < y0)
		return;
	box[0] = moved[0] = x0; box[1] = moved[1] = y0; box[2] = nz; box[3] = moved[2] = x1; box[4] = moved[3] = y1; box[5] = 0;
	for (y = y0; y <= y1; y++)
		for (x = x0; x <= x1; x++)
		{
			short	*c = fpa_landcells[y * nx + x], was[2] = {c[0], c[1]};
			FPA_LandColumn (x, y);
			if (!c[0] && c[1] < 0)
				continue;
			for (z = q_max (q_min (was[0], c[0]) - 1, 0); z <= q_min (q_max (q_max (was[0], was[1]), q_max (c[0], c[1])), nz - 1); z++)
			{
				i = x + nx * (y + ny * z);
				if (numchanged == room)
					changed = (int *) realloc (changed, (room = room * 2 + 256) * sizeof (int));
				changed[numchanged++] = i;
				k = fpa_words[i] ? fpa_words[fpa_words[i] + 16] : 0;	// a window's cell stays as it is
				if (k)
					continue;
				FPA_MakeFine (fpa_mapcells, i, x, y, z, true);
				box[2] = q_min (box[2], z);
				box[5] = q_max (box[5], z);
			}
			FPA_PaintLand (fpa_mapcells, x, y);
		}
	if (box[5] < box[2])
	{
		free (changed);
		return;
	}

	// the leaps over empty cells round what is filled now
	for (k = 0; k < numchanged; k++)
	{
		i = changed[k];
		if (!fpa_mapcells[i * 4 + 3])
			fpa_mapcells[i * 4] = 1;
	}
	for (z = q_max (box[2] - FPA_LAND_LEAP, 0); z <= q_min (box[5] + FPA_LAND_LEAP, nz - 1); z++)
		for (y = q_max (box[1] - FPA_LAND_LEAP, 0); y <= q_min (box[4] + FPA_LAND_LEAP, ny - 1); y++)
			for (x = q_max (box[0] - FPA_LAND_LEAP, 0); x <= q_min (box[3] + FPA_LAND_LEAP, nx - 1); x++)
			{
				byte	*c = fpa_mapcells + 4 * (x + nx * (y + ny * z));
				if (c[3])
					continue;
				// as if the whole box were: never too far
				dx = q_max (q_max (box[0] - x, x - box[3]), 0);
				dy = q_max (q_max (box[1] - y, y - box[4]), 0);
				dz = q_max (q_max (box[2] - z, z - box[5]), 0);
				c[0] = q_min (c[0], q_max (q_max (q_max (dx, dy), dz), 1));
			}
	for (k = 0; k < 3; k++)
	{
		int		most = fpa_gridsize[k] - 1;
		mid[k] = fpa_gridorigin[k] + (box[k] + box[3 + k] + 1) * 4.f;
		dx = q_max (box[k] - FPA_LAND_LEAP, 0);
		dy = q_min (box[3 + k] + FPA_LAND_LEAP, most);
		if (k == 0) { x0 = dx; x1 = dy; }
		else if (k == 1) { y0 = dx; y1 = dy; }
		else { dz = dx; z = dy; }
	}
	GL_BindNative (GL_TEXTURE3, GL_TEXTURE_3D, fpa_gridtexture);
	glPixelStorei (GL_UNPACK_ALIGNMENT, 1);
	glPixelStorei (GL_UNPACK_ROW_LENGTH, nx);
	glPixelStorei (GL_UNPACK_IMAGE_HEIGHT, ny);
	GL_TexSubImage3DFunc (GL_TEXTURE_3D, 0, x0, y0, dz, x1 - x0 + 1, y1 - y0 + 1, z - dz + 1, GL_RGBA, GL_UNSIGNED_BYTE, fpa_mapcells + 4 * (x0 + nx * (y0 + ny * dz)));
	glPixelStorei (GL_UNPACK_ROW_LENGTH, 0);
	glPixelStorei (GL_UNPACK_IMAGE_HEIGHT, 0);

	GL_BindNative (GL_TEXTURE13, GL_TEXTURE_2D, fpa_finetexture);
	if (fpa_numwords > fpa_finerows * 4096)
	{
		k = fpa_numwords;
		fpa_finerows += 128;
		FPA_AddWords (fpa_finerows * 4096 - fpa_numwords);
		fpa_numwords = k;
		glTexImage2D (GL_TEXTURE_2D, 0, GL_R32UI, 4096, fpa_finerows, 0, GL_RED_INTEGER, GL_UNSIGNED_INT, fpa_words);
	}
	else
		for (k = 0; k < numchanged; k++)
		{
			FPA_SendWords (changed[k], 1);
			if (fpa_words[changed[k]])
				FPA_SendWords (fpa_words[changed[k]], 17);
		}
	free (changed);

	// how shut in it is round there (FPA_BuildOpenness)
	for (k = 0; k < 3; k++)
	{
		box[k] = q_max (box[k] - FPA_OCC_REACH, 0);
		box[3 + k] = q_min (box[3 + k] + FPA_OCC_REACH, fpa_gridsize[k] - 1);
	}
	part = (byte *) malloc ((box[3] - box[0] + 1) * (box[4] - box[1] + 1) * (box[5] - box[2] + 1));
	for (z = box[2], i = 0; z <= box[5]; z++)
		for (y = box[1]; y <= box[4]; y++)
			for (x = box[0]; x <= box[3]; x++, i++)
			{
				int		sum = 0;
				for (dz = -FPA_OCC_REACH; dz <= FPA_OCC_REACH; dz++)
					for (dy = -FPA_OCC_REACH; dy <= FPA_OCC_REACH; dy++)
						for (dx = -FPA_OCC_REACH; dx <= FPA_OCC_REACH; dx++)
						{
							int		qx = x + dx, qy = y + dy, qz = z + dz, a;
							if (qx < 0 || qy < 0 || qz < 0 || qx >= nx || qy >= ny || qz >= nz)
							{
								sum += 255;
								continue;
							}
							k = qx + nx * (qy + ny * qz);
							a = fpa_mapcells[k * 4 + 3];
							sum += a == FPA_MIXED_ALPHA ? fpa_filled[k] : a == FPA_LEAF_ALPHA ? 0 : a ? 255 : 0;
						}
				part[i] = sum / 125;
			}
	GL_BindNative (GL_TEXTURE5, GL_TEXTURE_3D, fpa_occtexture);
	GL_TexSubImage3DFunc (GL_TEXTURE_3D, 0, box[0], box[1], box[2], box[3] - box[0] + 1, box[4] - box[1] + 1, box[5] - box[2] + 1, GL_RED, GL_UNSIGNED_BYTE, part);
	free (part);
	glPixelStorei (GL_UNPACK_ALIGNMENT, 4);

	// which probes are seen from there (FPA_FindSeen)
	if (fpa_seentexture && !fpa_seenold)
	{
		GLuint	buf;
		GLbyte	*ofs;
		// by where the grid is now: this frame's own numbers aren't sent yet, and the last one's grid may have lain
		// elsewhere (open air was then taken for a room's, and hung full of haze)
		FPA_GridUniforms ();
		GL_Upload (GL_UNIFORM_BUFFER, &r_framedata, sizeof (r_framedata), &buf, &ofs);
		GL_BindBufferRange (GL_UNIFORM_BUFFER, 0, buf, (GLintptr) ofs, sizeof (r_framedata));
		GL_UseProgram (glprogs.fpa_seen);
		GL_BindImageTextureFunc (2, fpa_seentexture, 0, GL_TRUE, 0, GL_WRITE_ONLY, GL_RG8UI);
		for (z = q_max (box[2] - 2, 0); z <= q_min (box[5] + 2, nz - 1); z++)
		{
			GL_Uniform3iFunc (0, q_max (box[0] - 2, 0), q_max (box[1] - 2, 0), z);
			GL_DispatchComputeFunc ((box[3] - box[0] + 5 + 7) / 8, (box[4] - box[1] + 5 + 7) / 8, 1);
		}
		GL_MemoryBarrierFunc (GL_TEXTURE_FETCH_BARRIER_BIT);
	}

	// probes in the open now that were in the ground
	for (k = 0; k < 3; k++)
	{
		box[k] = q_max ((int) ceil ((fpa_gridorigin[k] + box[k] * 8.f - fpa_probeorigin[k]) / FPA_PROBE_SPACING), 0);
		box[3 + k] = q_min ((int) floor ((fpa_gridorigin[k] + (box[3 + k] + 1) * 8.f - fpa_probeorigin[k]) / FPA_PROBE_SPACING), fpa_probesize[k] - 1);
	}
	for (z = box[2]; z <= box[5]; z++)
		for (y = box[1]; y <= box[4]; y++)
			for (x = box[0]; x <= box[3]; x++)
			{
				int		c[3] = {(int) ((fpa_probeorigin[0] + x * FPA_PROBE_SPACING - fpa_gridorigin[0]) / 8.f), (int) ((fpa_probeorigin[1] + y * FPA_PROBE_SPACING - fpa_gridorigin[1]) / 8.f),
							(int) ((fpa_probeorigin[2] + z * FPA_PROBE_SPACING - fpa_gridorigin[2]) / 8.f)};
				if (c[0] >= nx || c[1] >= ny || c[2] >= nz || (fpa_mapcells[4 * (c[0] + nx * (c[1] + ny * c[2])) + 3] & ~(FPA_MIXED_ALPHA | FPA_LEAF_ALPHA)))
					continue;
				k = x + fpa_probesize[0] * (y + fpa_probesize[1] * z);
				for (i = 0; i < fpa_numprobes && fpa_probelist[i] != k; i++)
					;
				if (i == fpa_numprobes)
					fpa_probelist[fpa_numprobes++] = k;
			}
	FPA_Stir (mid, 128.f);
	FPA_LandLies (moved[0], moved[1], moved[2], moved[3]);
}

/*
=============
FPA_SendPart, FPA_SendSome

What the card has of the grid, texture by texture: all of one at once, or so many bytes of it
=============
*/
typedef struct { GLuint *tex; GLenum target; const char *name; GLint internal; int w, h, d; GLenum format, type; int size; const void *data; GLint filter; } fpapart_t;

static qboolean FPA_GridPart (int part, fpapart_t *p)
{
	int		nx = fpa_gridsize[0], ny = fpa_gridsize[1], nz = fpa_gridsize[2];
	fpapart_t	all[FPA_PARTS] =
	{
		{&fpa_gridtexture, GL_TEXTURE_3D, "fpa light grid", GL_RGBA8, nx, ny, nz, GL_RGBA, GL_UNSIGNED_BYTE, 4, fpa_cells, GL_NEAREST},
		{&fpa_finetexture, GL_TEXTURE_2D, "fpa partly filled cells", GL_R32UI, 4096, fpa_gridcell == 8 ? fpa_finerows : 0, 0, GL_RED_INTEGER, GL_UNSIGNED_INT, 4, fpa_words, GL_NEAREST},
		{&fpa_occtexture, GL_TEXTURE_3D, "fpa openness", GL_R8, nx, ny, nz, GL_RED, GL_UNSIGNED_BYTE, 1, fpa_occ, GL_LINEAR},
		{&fpa_probetexture, GL_TEXTURE_3D, "fpa light probes", GL_RGBA16F, fpa_probesize[0] * 6, fpa_probesize[1], fpa_probesize[2], GL_RGBA, GL_HALF_FLOAT, 8, NULL, GL_NEAREST},
		{&fpa_snowtexture, GL_TEXTURE_2D, "fpa snow field", GL_RGBA32F, nx, ny, 0, GL_RGBA, GL_FLOAT, 16, fpa_columns, GL_LINEAR},
		{&fpa_toptexture, GL_TEXTURE_2D, "fpa tops", GL_R32F, nx, ny, 0, GL_RED, GL_FLOAT, 4, fpa_tops, GL_NEAREST},
		{&fpa_rooftexture, GL_TEXTURE_2D, "fpa roofs", GL_RGB32F, nx, ny, 0, GL_RGB, GL_FLOAT, 12, fpa_roofs, GL_NEAREST},
		{&fpa_treadtexture, GL_TEXTURE_2D, "fpa trodden snow", GL_RG8, fpa_treadw, fpa_treadh, 0, GL_RG, GL_UNSIGNED_BYTE, 2, fpa_tread, GL_LINEAR},
		{&fpa_grasstexture, GL_TEXTURE_2D, "fpa grass", GL_RGBA8, nx, fpa_numgrasspatches ? ny : 0, 0, GL_RGBA, GL_UNSIGNED_BYTE, 4, NULL, GL_LINEAR},
		{&fpa_grasslight, GL_TEXTURE_2D, "fpa light on grass", GL_RGBA16F, nx, fpa_numgrasspatches ? ny : 0, 0, GL_RGBA, GL_HALF_FLOAT, 8, NULL, GL_LINEAR},
		{&fpa_grasskept, GL_TEXTURE_2D, "fpa what the grass sees", GL_RGBA32UI, nx, fpa_numgrasspatches ? ny : 0, 0, GL_RGBA_INTEGER, GL_UNSIGNED_INT, 16, NULL, GL_NEAREST},
	};
	*p = all[part];
	return p->w > 0 && p->h > 0;
}

// from *row on, a row of it or in 3D a layer at a time; true when it is all there
static qboolean FPA_SendSome (int part, int *row, int bytes)
{
	fpapart_t	p;
	int			i, n, all, one;
	void		*zeros = NULL;

	if (!FPA_GridPart (part, &p))
		return true;
	all = p.d ? p.d : p.h;
	one = p.w * p.size * (p.d ? p.h : 1);
	if (!*row && !*p.tex)
		glGenTextures (1, p.tex);
	GL_BindNative (GL_TEXTURE0, p.target, *p.tex);
	if (!*row)
	{
		GL_ObjectLabelFunc (GL_TEXTURE, *p.tex, -1, p.name);
		if (p.d)
			GL_TexImage3DFunc (p.target, 0, p.internal, p.w, p.h, p.d, 0, p.format, p.type, NULL);
		else
			glTexImage2D (p.target, 0, p.internal, p.w, p.h, 0, p.format, p.type, NULL);
		glTexParameteri (p.target, GL_TEXTURE_BASE_LEVEL, 0);
		glTexParameteri (p.target, GL_TEXTURE_MAX_LEVEL, 0);
		glTexParameteri (p.target, GL_TEXTURE_MAG_FILTER, p.filter);
		glTexParameteri (p.target, GL_TEXTURE_MIN_FILTER, p.filter);
		glTexParameteri (p.target, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri (p.target, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		glTexParameteri (p.target, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
	}
	n = CLAMP (1, bytes / one, all - *row);
	if (!p.data)
		p.data = zeros = calloc (n, one);
	else
		p.data = (const byte *) p.data + (size_t) one * *row;
	glPixelStorei (GL_UNPACK_ALIGNMENT, 1);
	if (p.d)
		GL_TexSubImage3DFunc (p.target, 0, 0, 0, *row, p.w, p.h, n, p.format, p.type, p.data);
	else
		glTexSubImage2D (p.target, 0, 0, *row, p.w, n, p.format, p.type, p.data);
	glPixelStorei (GL_UNPACK_ALIGNMENT, 4);
	free (zeros);
	i = *row += n;
	return i >= all;
}

static void FPA_SendPart (int part)
{
	int		row = 0;

	FPA_SendSome (part, &row, 0x7fffffff);
	if (part == FPA_PART_OCC)
	{
		free (fpa_occ);
		fpa_occ = NULL;
	}
}

// A roof thinner than a cell where it passes its middle, as thatch along a ridge, is one all the same,
// or it snows in: what is only partly filled counts as solid where nothing lies over it and air under it
static void FPA_ThinRoofs (const byte *cells, byte *whole)
{
	int		x, y, z, k, n = fpa_gridsize[0] * fpa_gridsize[1];

	for (y = 0; y < fpa_gridsize[1]; y++)
		for (x = 0; x < fpa_gridsize[0]; x++)
		{
			int		at = (y * fpa_gridsize[0] + x) * 4 + 3, top = -1, low = -1;
			for (z = fpa_gridsize[2] - 1; z >= 0; z--)
			{
				if (whole[z * n * 4 + at] == FPA_SKY_ALPHA)
					continue;
				if (whole[z * n * 4 + at])
					break;		// a roof already, or what stands on the ground
				if (cells[z * n * 4 + at] == FPA_MIXED_ALPHA)
				{
					top = top < 0 ? z : top;
					low = z;
				}
				else if (top >= 0 && low - z >= 4)
				{
					for (k = low; k <= top; k++)
						if (cells[k * n * 4 + at] == FPA_MIXED_ALPHA)
							whole[k * n * 4 + at] = 255;
					break;
				}
			}
		}
}

/*
=============
FPA_GridMake

The grid of fpa_gridbox and all that goes with it, but for what the card has
=============
*/
// what the snow has no need of, beside it
typedef struct { fpastate_t state; byte *cells, *occ; int *work; qboolean apart; } fpabeside_t;

// Which probes a cell sees, as measured (seen-bench.py), about two nanoseconds a point: 1 far from everything or
// deep in the ground, 10 near something, 120 where leaves or part of a wall are in it. Counted alike, the empty
// sky took seconds of frames that did nothing, and then all the rest came at once.
static int *FPA_RowWork (const byte *cells)
{
	int		*work = (int *) calloc (fpa_gridsize[1] * fpa_gridsize[2], sizeof (int)), x, y, z, layer = fpa_gridsize[0] * fpa_gridsize[1] * 4;

	for (z = 0; z < fpa_gridsize[2]; z++)
		for (y = 0; y < fpa_gridsize[1]; y++)
			for (x = 0; x < fpa_gridsize[0]; x++, cells += 4)
				work[z * fpa_gridsize[1] + y] += !cells[3] ? (cells[0] > 5 ? 1 : 10) : cells[3] == FPA_MIXED_ALPHA || cells[3] == FPA_LEAF_ALPHA ? 120
					: z && z < fpa_gridsize[2] - 1 && cells[3 - layer] == cells[3] && cells[3 + layer] == cells[3] ? 1 : 10;
	return work;
}

static int FPA_GridBeside (void *arg)
{
	fpabeside_t	*b = (fpabeside_t *) arg;
	int			x, y;

	if (b->apart)
		SDL_SetThreadPriority (SDL_THREAD_PRIORITY_LOW);
	FPA_StateCopy (&b->state, 1);
	fpa_occ = NULL;
	for (y = 0; y < fpa_gridsize[1] && fpa_landcells; y++)
		for (x = 0; x < fpa_gridsize[0]; x++)
			FPA_PaintLand (b->cells, x, y);
	FPA_BuildOpenness (b->cells);
	if (fpa_gridcell == 8)
		FPA_BuildLeaps (b->cells);
	b->occ = fpa_occ;
	b->work = FPA_RowWork (b->cells);
	return 0;
}

static void FPA_GridMake (void)
{
	fpabeside_t	beside;
	SDL_Thread	*thread;
	int		x, y, z, i, requested[3];
	qboolean	clamped = false;
	byte	*cells, *whole;
	vec3_t	p;

	for (i = 0; i < 3; i++)
	{
		fpa_gridorigin[i] = floor (fpa_gridbox[0][i] / FPA_GRID_CELL) * FPA_GRID_CELL;
		requested[i] = (int) ceil ((fpa_gridbox[1][i] - fpa_gridorigin[i]) / FPA_GRID_CELL);
		fpa_gridsize[i] = CLAMP (1, requested[i], FPA_GRID_MAX);
		if (requested[i] != fpa_gridsize[i])
			clamped = true;
	}
	free (fpa_bare);
	fpa_bare = (byte *) calloc (fpa_gridsize[0], fpa_gridsize[1]);
	cells = (byte *) calloc (fpa_gridsize[0] * fpa_gridsize[1] * fpa_gridsize[2], 4);
	for (y = 0; y < fpa_gridsize[1] && !(fpa_apart && SDL_AtomicGet (&fpa_drop)); y++)
		for (x = 0; x < fpa_gridsize[0]; x++)
		{
			vec3_t		lo = {fpa_gridorigin[0] + x * FPA_GRID_CELL, fpa_gridorigin[1] + y * FPA_GRID_CELL, fpa_gridorigin[2]};
			vec3_t		hi = {lo[0] + FPA_GRID_CELL, lo[1] + FPA_GRID_CELL, lo[2] + fpa_gridsize[2] * FPA_GRID_CELL};
			qboolean	bare = fpa_far && FPA_BoxHolds (cl.worldmodel->nodes, lo, hi) == 2;	// nothing of the map in this column
			float		land = fpa_land.on ? FPA_LandZ (lo[0] + 0.5f * FPA_GRID_CELL, lo[1] + 0.5f * FPA_GRID_CELL) : 0.f;
			fpa_bare[y * fpa_gridsize[0] + x] = bare;
			for (z = 0; z < fpa_gridsize[2]; z++)
			{
				int		what;
				i = 4 * (x + fpa_gridsize[0] * (y + fpa_gridsize[1] * z));
				p[0] = fpa_gridorigin[0] + (x + 0.5f) * FPA_GRID_CELL;
				p[1] = fpa_gridorigin[1] + (y + 0.5f) * FPA_GRID_CELL;
				p[2] = fpa_gridorigin[2] + (z + 0.5f) * FPA_GRID_CELL;
				if (fpa_land.on && (p[2] < fpa_land.highest || fpa_far) && p[2] < land)
					what = 255;
				else if (fpa_far && (z == fpa_gridsize[2] - 1 || x < 2 || y < 2 || x >= fpa_gridsize[0] - 2 || y >= fpa_gridsize[1] - 2))
					what = FPA_SKY_ALPHA;	// past the grid's edge there is only sky
				else if (bare)
					continue;
				else
				{
					what = Mod_PointInLeaf (p, cl.worldmodel)->contents;
					what = what == CONTENTS_SOLID ? 255 : what == CONTENTS_SKY ? FPA_SKY_ALPHA : 0;
				}
				if (!what)
					continue;
				cells[i] = cells[i+1] = cells[i+2] = FPA_PLAIN_COLOR;
				cells[i+3] = what;
			}
		}
	if (fpa_apart && SDL_AtomicGet (&fpa_drop))
	{
		free (cells);
		return;
	}
	i = fpa_gridsize[0] * fpa_gridsize[1] * fpa_gridsize[2] * 4;
	whole = (byte *) malloc (i);	// before the partly filled cells are marked
	memcpy (whole, cells, i);
	FPA_LandColumns ();
	FPA_BuildFine (cells);			// finds the doors, which stop the snow
	FPA_ThinRoofs (cells, whole);
	FPA_PaintSurfaceColors (cells);		// (it may ask the card for a texture's color)
	beside.cells = cells;
	beside.apart = fpa_apart;
	FPA_StateCopy (&beside.state, 0);
	thread = SDL_CreateThread (FPA_GridBeside, "FPA grid beside", &beside);
	if (!thread)
		Sys_Error ("FPA_GridMake: no thread");
	FPA_BuildSnowField (whole);
	free (whole);
	free (fpa_mapcells);
	fpa_mapcells = cells;
	FPA_BuildProbes ();
	SDL_WaitThread (thread, NULL);
	free (fpa_occ);
	fpa_occ = beside.occ;
	free (fpa_rowwork);
	fpa_rowwork = beside.work;
	free (fpa_cells);
	fpa_cells = (byte *) malloc (fpa_gridsize[0] * fpa_gridsize[1] * fpa_gridsize[2] * 4);
	memcpy (fpa_cells, cells, fpa_gridsize[0] * fpa_gridsize[1] * fpa_gridsize[2] * 4);
	if (!fpa_apart)
		(clamped ? Con_Warning : Con_DPrintf) ("fpa light grid: requested %d x %d x %d, %s %d x %d x %d cells, %d of them partly filled, %d fixed lights\n",
			requested[0], requested[1], requested[2], clamped ? "clamped to" : "built",
			fpa_gridsize[0], fpa_gridsize[1], fpa_gridsize[2], fpa_numfine, fpa_numfixed);
}

/*
=============
FPA_ApartFrame

The grid holds only the land round the player: in a wide land it is made anew, round where they
have got to, before they come to its edge; and so it is when the leaves come or go. That takes a
second or two, so another thread does it, with its own copy of everything the grid is made of
(FPA_STATE). When it is done the card gets it a few megabytes a frame, and it takes the old one's
place between two frames; the ground, the tracks and the light in what both hold carry over.

The one the map's buildings are in is set aside when the player goes from it, not thrown away, and
is there again in the frame they come back, by foot or by a leap (FPA_ApartHome): indoors one sees at
once that there is no light yet, and it took some six seconds to make anew.
=============
*/
#define FPA_OWNED(X) \
	X (fpa_mapcells) X (fpa_cells) X (fpa_words) X (fpa_sparewords) X (fpa_landcells) X (fpa_bare) X (fpa_filled) \
	X (fpa_occ) X (fpa_rowwork) X (fpa_probelist) X (fpa_probeair) X (fpa_probelit) X (fpa_stirred) X (fpa_roofs) X (fpa_columns) \
	X (fpa_tops) X (fpa_tread) X (fpa_grass) X (fpa_grasshow) X (fpa_grasspatch) X (fpa_groundover) X (fpa_groundtop) \
	X (fpa_groundunder) X (fpa_groundlook) X (fpa_flowerlook) X (fpa_flowered) X (fpa_groundmix) X (fpa_groundwood)
#define FPA_ON_CARD(X) \
	X (fpa_gridtexture) X (fpa_finetexture) X (fpa_seentexture) X (fpa_occtexture) X (fpa_probetexture) X (fpa_snowtexture) \
	X (fpa_rooftexture) X (fpa_toptexture) X (fpa_treadtexture) X (fpa_grasstexture) X (fpa_grasslight) X (fpa_grasskept)
#define FPA_NUMBERS(X) \
	X (fpa_gridorigin) X (fpa_gridbox) X (fpa_gridsize) X (fpa_entsig) X (fpa_numwords) X (fpa_maxwords) \
	X (fpa_numfine) X (fpa_finerows) X (fpa_numspare) X (fpa_roomspare) X (fpa_leadtexture) X (fpa_seenold) \
	X (fpa_box) X (fpa_numboxes) X (fpa_probeorigin) X (fpa_probesize) X (fpa_numprobes) X (fpa_usualground) \
	X (fpa_treadw) X (fpa_treadh) X (fpa_treadunit) X (fpa_treaddirty) X (fpa_treadused) X (fpa_treadground) \
	X (fpa_treaddepth) X (fpa_treadsnow) X (fpa_numgrasspatches) X (fpa_grassgone) X (fpa_grassdark) X (fpa_groundstale) \
	X (fpa_ground) X (fpa_numflowered) X (fpa_grounddone) X (fpa_gridground)
// of those, what the ground's past makes (FPA_GroundNow)
#define FPA_GROUNDS(X) \
	X (fpa_ground) X (fpa_grounddone) X (fpa_groundstale) X (fpa_groundlook) X (fpa_flowerlook) X (fpa_flowered) X (fpa_numflowered) \
	X (fpa_groundmix) X (fpa_groundwood)
#define FPA_STATE(X)	FPA_OWNED (X) FPA_ON_CARD (X) FPA_NUMBERS (X)

// each a frame, or twice that when the player nears the edge of the one in use
#define FPA_SEEN_AT_ONCE	450000		// work (FPA_RowWork)
#define FPA_SENT_AT_ONCE	(6 << 20)	// bytes
#define FPA_LIT_APART		512			// probes
#define FPA_GRASS_AT_ONCE	2048		// columns
#define FPA_NEW_RIM			7			// so many cells inside its edge the old one's own rim still tells in what they see
#define FPA_MOVE_AFTER	200.f		// units from its middle

static fpastate_t	fpa_other;			// the one being made, or sent
static struct
{
	SDL_Thread		*thread;
	SDL_atomic_t	done, ground_done;	// all but the ground's past; that too
	int				doing;				// 0 nothing, 1 it is being made, 2 sent, 3 all there
	int				part, sent, row, lit;	// which texture is being sent, how far; which step after that
	int				piece, at;			// what is seen, or lit: which of its new boxes, how far in it
	int				season, wore;		// its leaves', and those of the one in use
	qboolean		moveonly;		// a change of place alone, not a change to the plants
	qboolean		kept;				// it was set aside (FPA_ApartHome), not made
	vec3_t			box[2];
	float			ground;
	int				moved[32][4], nummoved;	// land dug meanwhile
	double			since, step[4];		// and when it was made, sent, seen and lit
	int				taken;				// the frame the last one was taken in (FPA_ApartTake)
	float			worst;				// the longest frame meanwhile, seconds
} fpa_new;

static fpastate_t	fpa_aside;			// the buildings' own, while the player is away from it
static struct
{
	qboolean		there;
	int				season;
	int				moved[32][4], nummoved;	// land dug since
} fpa_home;

static void FPA_ApartDug (int x0, int y0, int x1, int y1)
{
	int		*m, i;

	if (fpa_home.there)
	{	// a hole dug stroke by stroke is one place
		for (i = 0; i < fpa_home.nummoved; i++)
		{
			m = fpa_home.moved[i];
			if (x0 <= m[2] + 1 && x1 >= m[0] - 1 && y0 <= m[3] + 1 && y1 >= m[1] - 1)
				break;
		}
		if (i == (int) countof (fpa_home.moved))
			FPA_HomeForget ();
		else
		{
			m = fpa_home.moved[i];
			if (i == fpa_home.nummoved)
			{
				fpa_home.nummoved++;
				m[0] = x0; m[1] = y0; m[2] = x1; m[3] = y1;
			}
			m[0] = q_min (m[0], x0); m[1] = q_min (m[1], y0);
			m[2] = q_max (m[2], x1); m[3] = q_max (m[3], y1);
		}
	}
	if (!fpa_new.doing)
		return;
	if (fpa_new.nummoved == (int) countof (fpa_new.moved))
	{	// one for all of them
		fpa_new.nummoved = 0;
		x0 = y0 = 1;
		x1 = fpa_land.w; y1 = fpa_land.h;
	}
	m = fpa_new.moved[fpa_new.nummoved++];
	m[0] = x0; m[1] = y0; m[2] = x1; m[3] = y1;
}

static void FPA_StateCopy (fpastate_t *s, int way)	// 0 out of this thread's, 1 into it, 2 changed for one another
{
	byte	*b = s->b, was[sizeof (fpa_box)];

#define X(v) \
	if (way == 2) memcpy (was, &v, sizeof (v)); \
	if (way) memcpy (&v, b, sizeof (v)); else memcpy (b, &v, sizeof (v)); \
	if (way == 2) memcpy (b, was, sizeof (v)); \
	b += sizeof (v);
	FPA_STATE (X)
#undef X
	if (b > s->b + sizeof (s->b))
		Sys_Error ("FPA_StateCopy: %d bytes", (int) (b - s->b));
}

// Releasing the old grid's large allocations can take a frame. Only the CPU
// storage changes hands. The renderer still owns and deletes every texture.
static SDL_Thread *fpa_releasing;

static void FPA_ReleaseJoin (void)
{
	if (fpa_releasing)
	{
		SDL_WaitThread (fpa_releasing, NULL);
		fpa_releasing = NULL;
	}
}

static int FPA_ReleaseGrid (void *state)
{
	if (state)
	{
		SDL_SetThreadPriority (SDL_THREAD_PRIORITY_LOW);
		FPA_StateCopy ((fpastate_t *) state, 1);
	}
	FPA_GroundFree (&fpa_ground);
#define X(v) free (v); v = NULL;
	FPA_OWNED (X)
#undef X
	return 0;
}

static void FPA_StateFree (qboolean later)
{
	static fpastate_t retired;

#define X(v) if (v) GL_DeleteNativeTexture (v); v = 0;
	FPA_ON_CARD (X)
#undef X
	if (later)
	{
		FPA_ReleaseJoin ();
		FPA_StateCopy (&retired, 0);
		fpa_releasing = SDL_CreateThread (FPA_ReleaseGrid, "FPA release grid", &retired);
		if (fpa_releasing)
		{
			memset (&fpa_ground, 0, sizeof (fpa_ground));
#define X(v) v = NULL;
			FPA_OWNED (X)
#undef X
			return;
		}
	}
	FPA_ReleaseGrid (NULL);
}

// what is set aside is of no more use
static void FPA_HomeForget (void)
{
	if (!fpa_home.there)
		return;
	fpa_home.there = false;
	FPA_StateCopy (&fpa_aside, 2);
	FPA_StateFree (false);
	FPA_StateCopy (&fpa_aside, 2);
}

static qboolean	fpa_replant;		// a plant stands elsewhere than the grid has it

void FPA_PlantMoved (void)
{
	fpa_replant = true;
	FPA_HomeForget ();
}

static byte		fpa_handed[4096];	// the ground's past, from that thread

static void FPA_GroundHand (qboolean take)
{
	byte	*b = fpa_handed;

#define X(v) \
	if (take) memcpy (&v, b, sizeof (v)); else memcpy (b, &v, sizeof (v)); \
	b += sizeof (v);
	FPA_GROUNDS (X)
#undef X
	if (b > fpa_handed + sizeof (fpa_handed))
		Sys_Error ("FPA_GroundHand: %d bytes", (int) (b - fpa_handed));
}

static int FPA_ApartMake (void *unused)
{
	int		k;

	SDL_SetThreadPriority (SDL_THREAD_PRIORITY_LOW);	// the picture comes first
	FPA_StateCopy (&fpa_other, 1);
	memset (&fpa_ground, 0, sizeof (fpa_ground));	// all of that is the other thread's
#define X(v) v = NULL;
	FPA_OWNED (X)
#undef X
#define X(v) v = 0;
	FPA_ON_CARD (X)
#undef X
	fpa_numwords = fpa_maxwords = fpa_numfine = fpa_finerows = fpa_numspare = fpa_roomspare = fpa_numprobes = 0;
	fpa_entsig = 0;
	fpa_apart = true;
	memset (fpa_kept, 0, sizeof (fpa_kept));
	for (k = 0; k < 2 && fpa_numgrasspatches && !fpa_groundstale; k++)
	{
		int		lo = (int) floorf (fpa_new.box[0][k] / 8.f), hi = lo + (int) ceilf ((fpa_new.box[1][k] - lo * 8.f) / 8.f), was = (int) floorf (fpa_gridorigin[k] / 8.f + 0.5f);
		fpa_kept[k] = q_max (was, lo) - lo;
		fpa_kept[k + 2] = q_min (was + fpa_gridsize[k], hi) - lo;
	}
	VectorCopy (fpa_new.box[0], fpa_gridbox[0]);
	VectorCopy (fpa_new.box[1], fpa_gridbox[1]);
	fpa_gridground = fpa_new.ground;
	FPA_FarHold (fpa_gridbox[0], fpa_gridbox[1]);
	FPA_PropsNext ();
	FPA_GridMake ();
	FPA_StateCopy (&fpa_other, 0);
	SDL_AtomicSet (&fpa_new.done, 1);	// the card can begin with that
	if (fpa_numgrasspatches && !SDL_AtomicGet (&fpa_drop))
		FPA_GroundNow ();
	FPA_FarHold (NULL, NULL);
	FPA_GroundHand (false);
	SDL_AtomicSet (&fpa_new.ground_done, 1);
	return 0;
}

// the thread has ended, or is as good as: what it made last joins the rest
static void FPA_ApartJoin (void)
{
	if (!fpa_new.thread)
		return;
	SDL_WaitThread (fpa_new.thread, NULL);
	fpa_new.thread = NULL;
	FPA_StateCopy (&fpa_other, 2);
	FPA_GroundHand (true);
	FPA_StateCopy (&fpa_other, 2);
}

// whatever is being made goes
static void FPA_ApartDrop (void)
{
	if (!fpa_new.doing)
		return;
	SDL_AtomicSet (&fpa_drop, 1);
	FPA_ApartJoin ();
	FPA_StateCopy (&fpa_other, 2);
	FPA_StateFree (fpa_new.doing == 3);
	FPA_StateCopy (&fpa_other, 2);
	fpa_new.doing = 0;
}

// a map is going: what belongs to it goes too
void FPA_ApartStop (void)
{
	FPA_MeadowStop ();
	FPA_HomeForget ();
	FPA_ApartDrop ();
	FPA_ReleaseJoin ();
}

static void FPA_GridUniforms (void)
{
	if (fpa_columns)
		r_framedata.fpaground[0] = fpa_usualground + 24.f;
	r_framedata.fpagrid[0] = fpa_gridorigin[0];
	r_framedata.fpagrid[1] = fpa_gridorigin[1];
	r_framedata.fpagrid[2] = fpa_gridorigin[2];
	r_framedata.fpagrid[3] = FPA_GRID_CELL;
	r_framedata.fpagridsize[0] = fpa_gridsize[0];
	r_framedata.fpagridsize[1] = fpa_gridsize[1];
	r_framedata.fpagridsize[2] = fpa_gridsize[2];
	r_framedata.fpagridsize[3] = fpa_gridtexture && fpa_gridsize[0] && fpa_light_trace.value ? (fpa_numfine ? (fpa_far ? 3 : 2) : 1) : 0;
	r_framedata.fpaprobe[0] = fpa_probeorigin[0];
	r_framedata.fpaprobe[1] = fpa_probeorigin[1];
	r_framedata.fpaprobe[2] = fpa_probeorigin[2];
	r_framedata.fpaprobe[3] = FPA_PROBE_SPACING;
	r_framedata.fpaprobesize[0] = fpa_probesize[0];
	r_framedata.fpaprobesize[1] = fpa_probesize[1];
	r_framedata.fpaprobesize[2] = fpa_probesize[2];
	r_framedata.fpaprobesize[3] = r_framedata.fpagridsize[3] && fpa_probetexture && fpa_bounce.value > 0.f ? 1 : 0;
}

/*
=============
FPA_GrassGrows

Blades stand only on the light's grid, lower toward its edge, so when it moved a strip of them
stood up in one frame, and another was gone (user, 2026-12-25). Now what isn't on the next grid
too dies back while that one is made, and what wasn't on the last grows in after
(gl_shaders.h FPA_STANDS). It stops dying as soon as the player comes back to it: else they stood
on bare ground till the next was done (user, 2026-12-27; FPA_ApartTurned).
=============
*/
#define FPA_GROWS_IN	2.f		// seconds

static float	fpa_otherbox[4], fpa_grown = 1.f;	// the grid before or after; how far past it the grass has grown, 0-1
static qboolean	fpa_dying;

static qboolean FPA_GrassOther (float x0, float y0, float x1, float y1)
{	// (far from here, or the same: nothing to see)
	const float	*v = r_refdef.vieworg, in = 30 * FPA_GRID_CELL;

	if ((x0 == fpa_gridorigin[0] && y0 == fpa_gridorigin[1]) || v[0] < x0 + in || v[0] > x1 - in || v[1] < y0 + in || v[1] > y1 - in)
		return false;
	fpa_otherbox[0] = x0; fpa_otherbox[1] = y0; fpa_otherbox[2] = x1; fpa_otherbox[3] = y1;
	return true;
}

static void FPA_GrassGrows (void)
{
	float	step = (float) host_frametime / FPA_GROWS_IN;

	if (!fpa_new.doing)
		fpa_dying = false;
	else if (fpa_dying || fpa_grown >= 1.f)
		fpa_dying = FPA_GrassOther (floorf (fpa_new.box[0][0] / 8.f) * 8.f, floorf (fpa_new.box[0][1] / 8.f) * 8.f, fpa_new.box[1][0], fpa_new.box[1][1]);
	fpa_grown = CLAMP (0.f, fpa_grown + (fpa_dying ? -step : step), 1.f);
	r_framedata.fpaground[1] = fpa_grown;
	memcpy (r_framedata.fpaother, fpa_otherbox, sizeof (fpa_otherbox));
}

// no blade between lo and hi is lower for the window's edge, nor for the next one's (FPA_STANDS)
qboolean FPA_GrassNear (const float *lo, const float *hi)
{
	const float	in = 30 * FPA_GRID_CELL, *o = fpa_otherbox;
	int			k;

	if (r_framedata.fpagridsize[3] != 3 || !fpa_numgrasspatches)
		return false;
	for (k = 0; k < 2; k++)
		if (lo[k] < fpa_gridorigin[k] + in || hi[k] > fpa_gridorigin[k] + fpa_gridsize[k] * FPA_GRID_CELL - in
			|| (fpa_grown < 1.f && (lo[k] < o[k] + in || hi[k] > o[k + 2] - in)))
			return false;
	return true;
}

static float	fpa_goes[2], fpa_onward[2];	// how fast the player has gone this last second or so; and these last three

// walking on as they do, would they be off the one in use before the next is done?
static qboolean FPA_ApartLate (void)
{
	int		i;

	for (i = 0; i < 2; i++)
		if (fabsf (r_refdef.vieworg[i] + fpa_onward[i] * 6.f - (fpa_gridbox[0][i] + fpa_gridbox[1][i]) * 0.5f) > 900.f)
			return true;
	return false;
}

// do they walk to where the map's buildings are, and get there before two more could be done? Then the next
// one goes straight there: it takes some six seconds, and indoors one sees at once that there is no light yet
static qboolean FPA_ApartHomeward (const float to[2])
{
	float	*v = r_refdef.vieworg, t;

	if (fabsf (v[0] - to[0]) < 600.f && fabsf (v[1] - to[1]) < 600.f)
		return false;
	for (t = 1.f; t <= 13.f; t += 1.f)
		if (fabsf (v[0] + fpa_goes[0] * t - to[0]) < 600.f && fabsf (v[1] + fpa_goes[1] * t - to[1]) < 600.f)
			return true;
	return false;
}

// how low and how high a grid of the wide land reaches, where the player stands at x, y; and how high its ground lies
static float FPA_GridReach (vec3_t box[2], float px, float py)
{
	float	low = 1e6f, high = -1e6f, ground, x, y;

	for (y = box[0][1]; y <= box[1][1]; y += 32.f)
		for (x = box[0][0]; x <= box[1][0]; x += 32.f)
		{
			float	z = FPA_LandZ (x, y);
			if (z == FPA_NO_LAND)
				continue;
			low = q_min (low, z);
			high = q_max (high, z);
		}
	ground = floorf (FPA_LandZ (px, py) / 32.f) * 32.f;	// on a steep side, what is near the player's own height
	box[0][2] = floorf (q_max (low - 56.f, ground - 640.f) / 32.f) * 32.f;
	box[1][2] = q_min (high + 560.f, ground + 800.f);
	return ground;
}

// where it should lie: round the player, or as at first where that will do
static qboolean FPA_ApartWhere (void)
{
	float	at[2], to[2], p[2], *v = r_refdef.vieworg;
	int		i;
	qboolean	home = true, near_ = true;

	VectorCopy (fpa_gridbox[0], fpa_new.box[0]);
	VectorCopy (fpa_gridbox[1], fpa_new.box[1]);
	fpa_new.ground = fpa_gridground;
	if (!fpa_far)
		return false;
	for (i = 0; i < 2; i++)
	{
		at[i] = (fpa_gridbox[0][i] + fpa_gridbox[1][i]) * 0.5f;
		to[i] = (fpa_homebox[0][i] + fpa_homebox[1][i]) * 0.5f;
		// where they will be when it is done, as they go now; not so far that they'd be off it if they stopped
		p[i] = v[i] + CLAMP (-1000.f, fpa_goes[i] * 5.f, 1000.f);
		home = home && fabsf (p[i] - to[i]) < FPA_MOVE_AFTER;
		// only once they are that far off, and not on their way back: guessed from their speed alone,
		// each step indoors made one 23 m away, and then the old one again
		near_ = near_ && (fabsf (v[i] - at[i]) < FPA_MOVE_AFTER || fabsf (p[i] - at[i]) < FPA_MOVE_AFTER);
	}
	if (at[0] != to[0] || at[1] != to[1])
		home = home || FPA_ApartHomeward (to);
	if (near_ && !FPA_ApartLate ())
		return false;
	VectorCopy (fpa_homebox[0], fpa_new.box[0]);
	VectorCopy (fpa_homebox[1], fpa_new.box[1]);
	fpa_new.ground = fpa_homeground;
	if (home)
		return true;
	for (i = 0; i < 2; i++)
	{
		float	d = floorf ((p[i] - to[i]) / 128.f + 0.5f) * 128.f;
		fpa_new.box[0][i] += d;
		fpa_new.box[1][i] += d;
	}
	fpa_new.ground = FPA_GridReach (fpa_new.box, v[0], v[1]);
	return true;
}

// is this place so many units or more inside that box, seen from above?
static qboolean FPA_InBox (const float *v, vec3_t box[2], float in)
{
	return v[0] > box[0][0] + in && v[0] < box[1][0] - in && v[1] > box[0][1] + in && v[1] < box[1][1] - in;
}

// the player is back at the buildings, or on the way: their grid is there already
static void FPA_ApartHome (int season)
{
	const float	*v = r_refdef.vieworg;
	qboolean	leapt;

	if (!fpa_home.there || cls.signon != SIGNONS)
		return;
	if (season != fpa_home.season)
	{	// its leaves are last season's
		FPA_HomeForget ();
		return;
	}
	leapt = FPA_InBox (v, fpa_homebox, 256.f) && !FPA_InBox (v, fpa_gridbox, 256.f);
	if (fpa_new.doing)
	{
		if (!leapt)
			return;
		SDL_AtomicSet (&fpa_drop, 1);
		if (fpa_new.thread && !SDL_AtomicGet (&fpa_new.ground_done))
			return;		// in a moment
		FPA_ApartDrop ();
	}
	if (!leapt && !(FPA_ApartWhere () && VectorCompare (fpa_new.box[0], fpa_homebox[0]) && VectorCompare (fpa_new.box[1], fpa_homebox[1])))
		return;
	VectorCopy (fpa_homebox[0], fpa_new.box[0]);
	VectorCopy (fpa_homebox[1], fpa_new.box[1]);
	FPA_PropsMake (fpa_new.box[0], fpa_new.box[1], season);
	fpa_other = fpa_aside;
	fpa_home.there = false;
	memcpy (fpa_new.moved, fpa_home.moved, sizeof (fpa_new.moved));
	fpa_new.nummoved = fpa_home.nummoved;
	fpa_new.season = fpa_new.wore = season;
	fpa_new.kept = true;
	fpa_new.worst = 0.f;
	fpa_new.since = fpa_new.step[0] = fpa_new.step[1] = fpa_new.step[2] = fpa_new.step[3] = Sys_DoubleTime ();
	fpa_new.doing = 3;
}

void FPA_LightBox (vec3_t mins, vec3_t maxs)
{
	VectorCopy (fpa_gridbox[0], mins);
	VectorCopy (fpa_gridbox[1], maxs);
}

// for the wide land: the light on the ground round the player, and what the grass there is like
void FPA_GrassLightUse (int unit)
{
	int		k;

	for (k = 0; k < 2; k++)		// the next place's grass isn't quite this one's: no sudden change
		fpa_meadow[k] = fpa_meadow[2] < 0.f ? fpa_meadowgoal[k] : fpa_meadow[k] + (fpa_meadowgoal[k] - fpa_meadow[k]) * q_min (1.f, (float) host_frametime * 0.7f);
	fpa_meadow[2] = fpa_grassdead;
	GL_BindNative (GL_TEXTURE0 + unit, GL_TEXTURE_2D, fpa_grasslight);
	GL_Uniform4fvFunc (3, 1, fpa_meadow);
}

// the boxes of cells (first x, y, z, past the last) that the new grid has and the old one, of oldorg
// and oldsize, hasn't: six at most
static int FPA_NewBoxes (const int *org, const int *size, const int *oldorg, const int *oldsize, int box[6][6])
{
	int		k, j, n = 0, lo[3], hi[3], left[6] = {0, 0, 0, size[0], size[1], size[2]};

	for (k = 0; k < 3; k++)
	{
		lo[k] = q_max (0, oldorg[k] + FPA_NEW_RIM - org[k]);
		hi[k] = q_min (size[k], oldorg[k] + oldsize[k] - FPA_NEW_RIM - org[k]);
		if (hi[k] <= lo[k])
		{
			memcpy (box[0], left, sizeof (left));
			return 1;
		}
	}
	for (k = 2; k >= 0; k--)
	{	// a slab off each end, and what is between them goes on
		for (j = 0; j < 2; j++)
			if (j ? hi[k] < size[k] : lo[k] > 0)
			{
				memcpy (box[n], left, sizeof (left));
				box[n][j ? k : k + 3] = j ? hi[k] : lo[k];
				n++;
			}
		left[k] = lo[k];
		left[k + 3] = hi[k];
	}
	return n;
}

static void FPA_GridCorner (int org[3])
{
	int		k;

	for (k = 0; k < 3; k++)
		org[k] = (int) floorf (fpa_gridorigin[k] / 8.f + 0.5f);
}

static void FPA_LightGrassUse (void);
static void FPA_LightColumns (int x0, int y0, int x1, int y1, qboolean again);

// before the frame's lights a new one is begun; some more of it is sent with what is done beside the drawing (FPA_LightKept)
// have they turned back from where the one being made would be, to where the one in use serves them better?
static qboolean FPA_ApartTurned (void)
{
	float	p[2] = {r_refdef.vieworg[0] + CLAMP (-1000.f, fpa_goes[0] * 5.f, 1000.f), r_refdef.vieworg[1] + CLAMP (-1000.f, fpa_goes[1] * 5.f, 1000.f)};

	return !FPA_InBox (r_refdef.vieworg, fpa_new.box, 600.f) && !FPA_InBox (p, fpa_new.box, 600.f) && FPA_InBox (r_refdef.vieworg, fpa_gridbox, 600.f);
}

static void FPA_ApartFrame (int season, qboolean send)
{
	static int	worn = -1;
	int			i, was[3], much = 1, oldorg[3], oldsize[3], org[3];
	GLuint		oldseen;
	qboolean	move;

	if (fpa_gridcell != 8 || !fpa_mapcells || cls.signon != SIGNONS || !fpa_probetexture || !fpa_seentexture)
	{
		worn = season;
		return;
	}
	for (i = 0; i < 2 && !send; i++)
	{
		fpa_goes[i] += (cl.velocity[i] - fpa_goes[i]) * q_min ((float) host_frametime, 1.f);
		fpa_onward[i] += (cl.velocity[i] - fpa_onward[i]) * q_min ((float) host_frametime / 3.f, 1.f);
	}
	if (!send && fpa_new.doing && FPA_ApartTurned ())
	{
		SDL_AtomicSet (&fpa_drop, 1);
		if (fpa_new.doing == 2 && (!fpa_new.thread || SDL_AtomicGet (&fpa_new.ground_done)))
		{
			FPA_ApartDrop ();
			worn = fpa_new.wore;
		}
	}
	if (send != (fpa_new.doing == 2))
		return;
	if (!fpa_new.doing)
	{
		if (fpa_new.taken == r_framecount)
			return;		// this frame still draws the plants whose room the next ones take
		if (worn < 0)
			worn = season;
		move = FPA_ApartWhere ();
		if (!move && season == worn && !fpa_replant)
			return;
		fpa_new.moveonly = move && season == worn && !fpa_replant;
		fpa_replant = false;
		fpa_new.since = Sys_DoubleTime ();
		fpa_new.wore = worn;
		worn = fpa_new.season = season;
		fpa_new.kept = false;
		fpa_new.nummoved = 0;
		fpa_new.worst = 0.f;
		FPA_PropsMake (fpa_new.box[0], fpa_new.box[1], season);
		FPA_StateCopy (&fpa_other, 0);
		SDL_AtomicSet (&fpa_new.done, 0);
		SDL_AtomicSet (&fpa_new.ground_done, 0);
		SDL_AtomicSet (&fpa_drop, 0);
		fpa_new.thread = SDL_CreateThread (FPA_ApartMake, "FPA grid", NULL);
		fpa_new.doing = fpa_new.thread != NULL;
		return;
	}
	if (fpa_new.doing == 1 && SDL_AtomicGet (&fpa_new.done))
	{
		if (SDL_AtomicGet (&fpa_drop))
		{	// (FPA_ApartHome, or just above)
			if (!SDL_AtomicGet (&fpa_new.ground_done))
				return;
			FPA_ApartDrop ();
			worn = fpa_new.wore;
			return;
		}
		fpa_new.doing = 2;
		fpa_new.step[0] = Sys_DoubleTime ();
		fpa_new.part = fpa_new.sent = fpa_new.row = fpa_new.piece = fpa_new.at = fpa_new.lit = 0;
		Con_DPrintf ("FPA: a new light grid made in %.0f ms\n", (Sys_DoubleTime () - fpa_new.since) * 1000.0);
	}
	if (fpa_new.thread && SDL_AtomicGet (&fpa_new.ground_done))
		FPA_ApartJoin ();
	if (!send)
		return;
	fpa_new.worst = q_max (fpa_new.worst, (float) host_rawframetime);
	for (i = 0; i < 2; i++)		// it is needed soon
		if (r_refdef.vieworg[i] < fpa_gridbox[0][i] + 500.f || r_refdef.vieworg[i] > fpa_gridbox[1][i] - 500.f)
			much = 2;
	FPA_GridCorner (oldorg);
	memcpy (oldsize, fpa_gridsize, sizeof (oldsize));
	oldseen = fpa_seentexture;
	FPA_StateCopy (&fpa_other, 2);
	if (fpa_new.part < FPA_PARTS)
	{
		if (FPA_SendSome (fpa_new.part, &fpa_new.sent, FPA_SENT_AT_ONCE * much))
		{
			fpa_new.part++;
			fpa_new.sent = 0;
			if (fpa_new.part == FPA_PARTS)
				fpa_new.step[1] = Sys_DoubleTime ();
		}
	}
	if (fpa_new.part == FPA_PARTS || (fpa_new.part > FPA_PART_FINE && fpa_new.row < 2))
	{	// which probes each place sees, some of them a frame, as if it were the one in use
		GLuint	buf;
		GLbyte	*ofs;
		int		old[3], size[3], *list, box[6][6], num, flat_[3];
		FPA_StateCopy (&fpa_other, 2);
		for (i = 0; i < 3; i++)
		{
			old[i] = (int) floorf (fpa_probeorigin[i] / 32.f);
			size[i] = fpa_probesize[i];
		}
		FPA_StateCopy (&fpa_other, 2);
		was[0] = r_framedata.fpaboxcount[0];
		FPA_GridUniforms ();
		r_framedata.fpaboxcount[0] = 0;
		GL_Upload (GL_UNIFORM_BUFFER, &r_framedata, sizeof (r_framedata), &buf, &ofs);
		GL_BindBufferRange (GL_UNIFORM_BUFFER, 0, buf, (GLintptr) ofs, sizeof (r_framedata));
		GL_BindNative (GL_TEXTURE3, GL_TEXTURE_3D, fpa_gridtexture);
		GL_BindNative (GL_TEXTURE13, GL_TEXTURE_2D, fpa_finetexture);
		FPA_GridCorner (org);
		num = FPA_NewBoxes (org, fpa_gridsize, oldorg, oldsize, box);
		if (!fpa_new.row)
		{	// only what the one in use hasn't: the rest is carried over
			FPA_SeenTexture ();
			FPA_Carry (oldseen, fpa_seentexture, GL_TEXTURE_3D, oldorg, org, oldsize, fpa_gridsize, 1, FPA_NEW_RIM);
			fpa_new.row = 1;
		}
		else if (fpa_new.row == 1)
		{	// strips of eight cells across a box
			GL_UseProgram (glprogs.fpa_seen);
			GL_BindImageTextureFunc (2, fpa_seentexture, 0, GL_TRUE, 0, GL_WRITE_ONLY, GL_RG8UI);
			for (i = 0; i < FPA_SEEN_AT_ONCE * much && fpa_new.piece < num; )
			{
				int		*b = box[fpa_new.piece], strips = (b[4] - b[1] + 7) / 8, y, n, z = b[2] + fpa_new.at / strips, k;
				y = fpa_new.at % strips;
				for (n = 0; n < strips - y && i < FPA_SEEN_AT_ONCE * much; n++)
					for (k = b[1] + (y + n) * 8; k < q_min (b[1] + (y + n + 1) * 8, fpa_gridsize[1]); k++)
						i += (int) ((float) fpa_rowwork[z * fpa_gridsize[1] + k] * (b[3] - b[0]) / fpa_gridsize[0]);
				GL_Uniform3iFunc (0, b[0], b[1] + y * 8, z);
				GL_DispatchComputeFunc ((b[3] - b[0] + 7) / 8, n, 1);
				if ((fpa_new.at += n) >= strips * (b[5] - b[2]))
				{
					fpa_new.at = 0;
					fpa_new.piece++;
				}
			}
			if (fpa_new.piece >= num)
			{
				fpa_new.row = 2;
			}
		}
		else if (fpa_new.row == 2)
		{	// then the light of those that the one in use hasn't, or its ground would be black at first; twice,
			// so it has bounced. Those in the open air, most of them, light nothing that stands: they come after
			int		k, count = 0, most = FPA_LIT_APART * much;
			if (!fpa_new.lit)
				fpa_new.step[2] = Sys_DoubleTime ();
			list = (int *) malloc (most * sizeof (int));
			for (; fpa_new.lit < fpa_numprobes * 2 && count < most; fpa_new.lit++)
			{
				int		id = fpa_probelist[fpa_new.lit % fpa_numprobes], q[3] = {id % fpa_probesize[0], id / fpa_probesize[0] % fpa_probesize[1], id / (fpa_probesize[0] * fpa_probesize[1])};
				for (k = 0; k < 3; k++)
				{
					i = q[k] + (int) floorf (fpa_probeorigin[k] / 32.f);
					if (i < old[k] + 1 || i >= old[k] + size[k] - 1)
						break;
				}
				if (k < 3 && fpa_probeair[fpa_new.lit % fpa_numprobes] < 2)
				{
					fpa_probelit[id] = 1;
					list[count++] = id | 1 << 30;
				}
			}
			GL_BindNative (GL_TEXTURE15, GL_TEXTURE_3D, fpa_seentexture);
			if (count)
				FPA_LightProbes (list, count);
			free (list);
			if (fpa_new.lit >= fpa_numprobes * 2)
			{
				fpa_seenold = false;
				fpa_new.row = 3;
				fpa_new.step[3] = Sys_DoubleTime ();
				fpa_new.piece = fpa_new.at = 0;
			}
		}
		else if (fpa_new.row == 3 && fpa_new.thread)
			;		// the ground's past is still being made
		else if (fpa_new.row == 3 && fpa_numgrasspatches && glprogs.fpa_grasslight)
		{	// and the light on its ground and grass
			GL_BindNative (GL_TEXTURE4, GL_TEXTURE_3D, fpa_probetexture);
			GL_BindNative (GL_TEXTURE7, GL_TEXTURE_2D, fpa_grasstexture);
			GL_BindNative (GL_TEXTURE8, GL_TEXTURE_2D, fpa_snowtexture);
			GL_BindNative (GL_TEXTURE15, GL_TEXTURE_3D, fpa_seentexture);
			FPA_LightGrassUse ();
			org[2] = 0;		// flat
			oldorg[2] = -FPA_NEW_RIM;
			oldsize[2] = 2 * FPA_NEW_RIM + 1;
			VectorSet (flat_, fpa_gridsize[0], fpa_gridsize[1], 1);
			num = FPA_NewBoxes (org, flat_, oldorg, oldsize, box);
			if (fpa_new.piece < num)
			{
				int		*b = box[fpa_new.piece], n = q_max (8, FPA_GRASS_AT_ONCE * much / (b[3] - b[0]));
				FPA_LightColumns (b[0], b[1] + fpa_new.at, b[3] - 1, q_min (b[1] + fpa_new.at + n, b[4]) - 1, true);
				if ((fpa_new.at += n) >= b[4] - b[1])
				{
					fpa_new.at = 0;
					fpa_new.piece++;
				}
			}
			else
				fpa_new.doing = 3;
			fpa_grassdark = false;
		}
		else
			fpa_new.doing = 3;
		FPA_StateCopy (&fpa_other, 2);
		FPA_GridUniforms ();
		r_framedata.fpaboxcount[0] = was[0];
		GL_Upload (GL_UNIFORM_BUFFER, &r_framedata, sizeof (r_framedata), &buf, &ofs);
		GL_BindBufferRange (GL_UNIFORM_BUFFER, 0, buf, (GLintptr) ofs, sizeof (r_framedata));
		GL_BindNative (GL_TEXTURE3, GL_TEXTURE_3D, fpa_gridtexture);
		GL_BindNative (GL_TEXTURE13, GL_TEXTURE_2D, fpa_finetexture);
		GL_BindNative (GL_TEXTURE15, GL_TEXTURE_3D, fpa_seentexture);
		GL_BindNative (GL_TEXTURE4, GL_TEXTURE_3D, fpa_probetexture);
		return;
	}
	FPA_StateCopy (&fpa_other, 2);
}

// the part of a texture that lies in both grids, from the old one's: org and size in texels; rim: so many round the old one's edge left out
static qboolean FPA_Overlap (const int *old, const int *now, const int *oldsize, const int *size, int rim, int *a, int *b, int *n)
{
	int		k;

	for (k = 0; k < 3; k++)
	{
		int		lo = q_max (old[k] + rim, now[k]), hi = q_min (old[k] + oldsize[k] - rim, now[k] + size[k]);
		if (hi <= lo)
			return false;
		a[k] = lo - old[k];
		b[k] = lo - now[k];
		n[k] = hi - lo;
	}
	return true;
}

static void FPA_Carry (GLuint from, GLuint to, GLenum target, const int *old, const int *now, const int *oldsize, const int *size, int each, int rim)
{
	int		a[3], b[3], n[3];

	if (!from || !to || !FPA_Overlap (old, now, oldsize, size, rim, a, b, n))
		return;
	GL_CopyImageSubDataFunc (from, target, 0, a[0] * each, a[1], a[2], to, target, 0, b[0] * each, b[1], b[2], n[0] * each, n[1], n[2]);
}

// between two frames: the new one is all there
static void FPA_SeenForget (void);

static qboolean FPA_GridIsHome (void)
{
	return fpa_far && fpa_gridorigin[0] == fpa_homebox[0][0] && fpa_gridorigin[1] == fpa_homebox[0][1];
}

// A grid started on the way out can finish after the player has come back.
// Keep the current one only if it is nearer both now and on the projected course.
static qboolean FPA_ApartReturned (qboolean home)
{
	int		i;
	float	here = 0.f, next = 0.f, ahead = 0.f, there = 0.f;

	if (!fpa_new.moveonly || fpa_new.kept || fpa_replant || fpa_new.season != FPA_PlantSeason ())
		return false;
	// After a leap FPA_ApartHome would put this grid straight back.
	if (home && FPA_InBox (r_refdef.vieworg, fpa_homebox, 256.f) && !FPA_InBox (r_refdef.vieworg, fpa_new.box, 256.f))
		return true;
	if (FPA_ApartLate () || !FPA_InBox (r_refdef.vieworg, fpa_gridbox, 600.f))
		return false;
	for (i = 0; i < 2; i++)
	{
		float	v = r_refdef.vieworg[i], p = v + CLAMP (-1000.f, fpa_goes[i] * 5.f, 1000.f);
		float	a = (fpa_gridbox[0][i] + fpa_gridbox[1][i]) * 0.5f;
		float	b = (fpa_new.box[0][i] + fpa_new.box[1][i]) * 0.5f;

		here = q_max (here, fabsf (v - a));
		next = q_max (next, fabsf (v - b));
		ahead = q_max (ahead, fabsf (p - a));
		there = q_max (there, fabsf (p - b));
	}
	return here < next && ahead < there;
}

static void FPA_ApartTake (void)
{
	struct { int org[3], size[3], porg[3], psize[3], w, h, unit; GLuint probes, tread, light, kept; byte *tracks, *looks, *flowers, *lit; fpaground_t ground; int shown; qboolean snow; float depth; } old;
	int		i, k, y, org[3], porg[3], x0, x1, y0, y1, n, m;
	double	t = Sys_DoubleTime ();
	qboolean	washome = FPA_GridIsHome (), ishome;

	if (fpa_new.doing != 3)
		return;
	if (FPA_ApartReturned (washome))
	{
		FPA_ApartDrop ();
		fpa_new.taken = r_framecount;	// let FPA_ApartHome check the saved grid before starting another
		return;
	}
	FPA_TreadSend ();
	for (k = 0; k < 3; k++)
	{
		old.org[k] = (int) floorf (fpa_gridorigin[k] / 8.f + 0.5f);
		old.porg[k] = (int) floorf (fpa_probeorigin[k] / 32.f);
		old.size[k] = fpa_gridsize[k];
		old.psize[k] = fpa_probesize[k];
	}
	old.w = fpa_treadw; old.h = fpa_treadh; old.unit = fpa_treadunit;
	old.probes = fpa_probetexture; old.tread = fpa_treadtexture; old.light = fpa_grasslight; old.kept = fpa_grasskept;
	old.tracks = fpa_tread; old.looks = fpa_groundlook; old.flowers = fpa_flowerlook; old.lit = fpa_probelit;
	old.ground = fpa_ground; old.shown = fpa_grounddone.shown;
	old.snow = fpa_treadsnow; old.depth = fpa_treaddepth;
	FPA_StateCopy (&fpa_other, 2);
	ishome = FPA_GridIsHome ();

	for (k = 0; k < 3; k++)
	{
		org[k] = (int) floorf (fpa_gridorigin[k] / 8.f + 0.5f);
		porg[k] = (int) floorf (fpa_probeorigin[k] / 32.f);
	}
	if (fpa_numgrasspatches && old.ground.q > fpa_ground.q)
		FPA_GroundNow ();	// a quarter of a day has gone by meanwhile
	FPA_Carry (old.probes, fpa_probetexture, GL_TEXTURE_3D, old.porg, porg, old.psize, fpa_probesize, 6, 1);	// (those on its rim stood in what it took for sky: no light)
	if (fpa_numprobes)
	{	// Carry the flags in the same rows as the texture, without unpacking each probe number.
		int		a[3], b[3], span[3], z;

		if (fpa_new.kept)
			memset (fpa_probelit, 0, (size_t) fpa_probesize[0] * fpa_probesize[1] * fpa_probesize[2]);
		if (old.lit && FPA_Overlap (old.porg, porg, old.psize, fpa_probesize, 1, a, b, span))
			for (z = 0; z < span[2]; z++)
				for (y = 0; y < span[1]; y++)
					memcpy (fpa_probelit + b[0] + fpa_probesize[0] * (b[1] + y + fpa_probesize[1] * (b[2] + z)),
						old.lit + a[0] + old.psize[0] * (a[1] + y + old.psize[1] * (a[2] + z)), span[0]);
		for (i = 0; i < fpa_numprobes; i++)
			fpa_stirred[i] = fpa_probeframe;
	}
	x0 = q_max (old.org[0], org[0]); x1 = q_min (old.org[0] + old.size[0], org[0] + fpa_gridsize[0]);
	y0 = q_max (old.org[1], org[1]); y1 = q_min (old.org[1] + old.size[1], org[1] + fpa_gridsize[1]);
	if (x1 > x0 && y1 > y0)
	{
		int		a[3] = {old.org[0], old.org[1], 0}, b[3] = {org[0], org[1], 0}, sa[3] = {old.size[0], old.size[1], 1}, sb[3] = {fpa_gridsize[0], fpa_gridsize[1], 1};
		if (fpa_numgrasspatches)
		{
			FPA_Carry (old.light, fpa_grasslight, GL_TEXTURE_2D, a, b, sa, sb, 1, 0);
			FPA_Carry (old.kept, fpa_grasskept, GL_TEXTURE_2D, a, b, sa, sb, 1, 0);
		}
		if (old.unit == fpa_treadunit && old.tracks && fpa_tread && old.w > 1 && fpa_treadw > 1)
		{
			m = 8 / fpa_treadunit;
			for (k = 0; k < 2; k++)
			{
				a[k] *= m; b[k] *= m; sa[k] *= m; sb[k] *= m;
			}
			FPA_Carry (old.tread, fpa_treadtexture, GL_TEXTURE_2D, a, b, sa, sb, 1, 0);
			for (y = y0 * m; y < y1 * m; y++)
				memcpy (fpa_tread + ((size_t) (y - b[1]) * fpa_treadw + x0 * m - b[0]) * 2, old.tracks + ((size_t) (y - a[1]) * old.w + x0 * m - a[0]) * 2, (x1 - x0) * m * 2);
			fpa_treadused[0] = fpa_treadused[1] = 0;
			fpa_treadused[2] = fpa_treadw; fpa_treadused[3] = fpa_treadh;
			fpa_treadsnow = old.snow; fpa_treaddepth = old.depth;	// or the prints would be taken for old and wiped
		}
		if (old.ground.sq && fpa_ground.sq && old.ground.q == fpa_ground.q && old.shown == fpa_grounddone.shown)
		{	// what grows there, just as it stands
			fpaground_t	*g = &fpa_ground;
			g->table = old.ground.table; g->dryroll = old.ground.dryroll; g->greenroll = old.ground.greenroll; g->wet = old.ground.wet;
			g->dead = old.ground.dead; g->fallen = old.ground.fallen; g->mild = old.ground.mild; g->melt = old.ground.melt;
			n = x1 - x0;
			for (y = y0; y < y1; y++)
			{
				size_t	from = (size_t) (y - old.org[1]) * old.size[0] + x0 - old.org[0], to = (size_t) (y - org[1]) * fpa_gridsize[0] + x0 - org[0];
				size_t	of = (size_t) old.size[0] * old.size[1], on = (size_t) fpa_gridsize[0] * fpa_gridsize[1];
				memcpy (g->sq + to, old.ground.sq + from, n * sizeof (*g->sq));
				memcpy (g->soil + to, old.ground.soil + from, n * sizeof (*g->soil));
				memcpy (g->bank + to * FPA_FLOWERS, old.ground.bank + from * FPA_FLOWERS, n * FPA_FLOWERS);
				for (k = 0; k < 2; k++)
				{
					memcpy (fpa_groundlook + (to + k * on) * 4, old.looks + (from + k * of) * 4, n * 4);
					memcpy (fpa_flowerlook + (to + k * on) * 4, old.flowers + (from + k * of) * 4, n * 4);
				}
			}
		}
		else if (fpa_kept[2] > fpa_kept[0] && fpa_kept[3] > fpa_kept[1])
			fpa_groundstale = true;		// (the clock was set meanwhile) that part wasn't made
	}
	else if (fpa_new.kept)
		fpa_grassdark = true;
	FPA_AirCarry (old.org, org, old.size);
	if (ishome)
		FPA_HomeForget ();
	if (washome && !ishome)
	{
		fpa_aside = fpa_other;
		fpa_home.there = true;
		fpa_home.season = fpa_new.wore;
		fpa_home.nummoved = 0;
	}
	else
	{
		FPA_StateCopy (&fpa_other, 2);
		FPA_StateFree (true);
		FPA_StateCopy (&fpa_other, 2);
	}
	FPA_PropsTake (fpa_new.season);
	fpa_calmdirty = true;
	FPA_SeenForget ();
	if (FPA_GrassOther (old.org[0] * 8.f, old.org[1] * 8.f, (old.org[0] + old.size[0]) * 8.f, (old.org[1] + old.size[1]) * 8.f))
		fpa_grown = fpa_dying ? fpa_grown : 0.f;
	else
		fpa_grown = 1.f;
	fpa_dying = false;
	fpa_new.doing = 0;
	fpa_new.taken = r_framecount;
	fpa_probesdark = true;
	for (i = 0; i < fpa_new.nummoved; i++)
		FPA_LandRelight (fpa_new.moved[i][0], fpa_new.moved[i][1], fpa_new.moved[i][2], fpa_new.moved[i][3]);
	Con_DPrintf ("FPA: the light moved to %.0f %.0f%s, %.1f s after it was begun (made %.1f, sent %.1f, seen %.1f, lit %.1f), %.1f ms; the longest frame meanwhile %.1f ms; they are %.0f %.0f from its middle\n", (fpa_gridbox[0][0] + fpa_gridbox[1][0]) * 0.5f, (fpa_gridbox[0][1] + fpa_gridbox[1][1]) * 0.5f, fpa_new.kept ? " (set aside before)" : "", Sys_DoubleTime () - fpa_new.since, fpa_new.step[0] - fpa_new.since, fpa_new.step[1] - fpa_new.step[0], fpa_new.step[2] - fpa_new.step[1], fpa_new.step[3] - fpa_new.step[2], (Sys_DoubleTime () - t) * 1000.0, fpa_new.worst * 1000.f, r_refdef.vieworg[0] - (fpa_gridbox[0][0] + fpa_gridbox[1][0]) * 0.5f, r_refdef.vieworg[1] - (fpa_gridbox[0][1] + fpa_gridbox[1][1]) * 0.5f);
}

void FPA_BuildLightGrid (void)
{
	int		i;

	FPA_ApartStop ();
	FPA_LoadFixedLights ();
	free (fpa_mapcells);
	free (fpa_cells);
	fpa_mapcells = fpa_cells = NULL;
	fpa_entsig = 0;
	fpa_gridsize[0] = fpa_gridsize[1] = fpa_gridsize[2] = 0;
	if (!cl.worldmodel)
		return;
	fpa_gridcell = FPA_IsLevel (cl.worldmodel->name) ? 32 : 8;
	fpa_probespacing = FPA_IsLevel (cl.worldmodel->name) ? FPA_SQUARE : 32;
	FPA_LandLoad (cl.worldmodel->name, false);
	FPA_FarStart (cl.worldmodel);
	fpa_homeground = 0.f;
	FPA_BodyStart ();
	FPA_PlantsLoad (cl.worldmodel->name);
	FPA_StrawLoad (cl.worldmodel->name);
	if (fpa_far)
	{	// only the fine land, with a cell or two of sky and wide land round it
		float	low = 1e6f;
		for (i = 0; i < (fpa_land.w + 1) * (fpa_land.h + 1); i++)
			low = q_min (low, fpa_land.v[i][0]);
		VectorSet (fpa_gridbox[0], fpa_land.org[0] - 16.f, fpa_land.org[1] - 16.f, low - 56.f);
		VectorSet (fpa_gridbox[1], fpa_land.org[0] + fpa_land.w * 8 + 16.f, fpa_land.org[1] + fpa_land.h * 8 + 16.f, 656.f);
		if (fpa_land.follows)	// (a farm's yard lies at 0, any other start as high as it likes)
			fpa_homeground = FPA_GridReach (fpa_gridbox, fpa_land.org[0] + fpa_land.w * 4, fpa_land.org[1] + fpa_land.h * 4);
	}
	else
	{
		VectorCopy (cl.worldmodel->mins, fpa_gridbox[0]);
		VectorCopy (cl.worldmodel->maxs, fpa_gridbox[1]);
	}
	for (i = 0; i < 3; i++)
	{
		fpa_homebox[0][i] = floorf (fpa_gridbox[0][i] / fpa_gridcell) * fpa_gridcell;
		fpa_homebox[1][i] = fpa_gridbox[1][i];
	}
	fpa_gridground = fpa_homeground;
	FPA_GridMake ();
	for (i = 0; i < FPA_PARTS; i++)
		FPA_SendPart (i);
	FPA_KeepLevel ();
}

/*
=============
fpa: kept light (DESIGN.md "Cheaper light, made our own way")

In the dungeon's levels every wall, floor and ceiling is a face of a square, 128 by
128 texels, and light need be no finer than the picture's grit. So each face a
wall torch reaches keeps a small tile: how strongly each of up to four torches
falls on each chunk of fpa_light_chunk by fpa_light_chunk texels, traced once
(FPA_FlameFall, FPA_Blocked). A flicker only changes the color a tile is
multiplied by. A tile is worked out again when a door or a wall near its torches
changes. The carried light moves, so the faces in view near it are worked out
every frame, by the chunk and not by the screen's pixel; so are up to four small
moving lights (a smashed torch's burning pieces), each in its own channel. The bounce light, soft
already, is kept at 9 by 9 points on every face, a share of the faces refreshed
each frame as the probes are. What isn't a square's own face (doors, models) is
traced as before, as is a face more than four torches reach.
=============
*/
#define FPA_KEEP_ACROSS	8192	// the atlas's width, texels
#define FPA_KEEP_TORCHES	256

cvar_t	fpa_light_keep = {"fpa_light_keep", "3", CVAR_NONE};	// 1 the torches' and the carried light, 2 bounce, 3 both, 0 all traced by the pixel
cvar_t	fpa_light_chunk = {"fpa_light_chunk", "4", CVAR_NONE};	// texels a side: 1, 2, 4, 8 or 16

typedef struct
{
	GLuint	tile, square, face, lights;
} fpaface_t;

static GLuint		fpa_keepindex, fpa_keepatlas, fpa_keepbounce;
static fpaface_t	*fpa_keepfaces;		// every face of the level
static int			fpa_numkeepfaces;
static fpaface_t	*fpa_keeptiles;		// the faces with a tile
static int			fpa_numkeeptiles;
static int			fpa_keepw, fpa_keeph, fpa_keepchunk, fpa_keeprows;
#define FPA_KEEP_SMALL	4		// small moving lights kept

static float		fpa_keeppos[FPA_KEEP_TORCHES + 1 + FPA_KEEP_SMALL][4];	// as the tiles were worked out; then the carried light and the small moving ones
static float		fpa_keepcolor[FPA_KEEP_TORCHES][4];
static byte			fpa_keepdirty[FPA_KEEP_TORCHES];		// torches whose tiles are to be worked out again
static qboolean		fpa_keepany;
static int			fpa_carriedslot, fpa_torchslot, fpa_torchslots, fpa_pieceslots;	// where they are in r_lightbuffer.lights (R_PushDlights)

static GLuint FPA_KeepTexture (GLuint old, GLenum unit, const char *name, GLint format, int w, int h, GLenum fmt, GLenum type, const void *data, GLenum filter)
{
	if (!old)
		glGenTextures (1, &old);
	GL_BindNative (unit, GL_TEXTURE_2D, old);
	GL_ObjectLabelFunc (GL_TEXTURE, old, -1, name);
	glPixelStorei (GL_UNPACK_ALIGNMENT, 1);
	glTexImage2D (GL_TEXTURE_2D, 0, format, w, h, 0, fmt, type, data);
	glPixelStorei (GL_UNPACK_ALIGNMENT, 4);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
	return old;
}

// the level's faces, found when it is built
static void FPA_KeepLevel (void)
{
	int x, y, f;

	free (fpa_keepfaces);
	fpa_keepfaces = NULL;
	fpa_numkeepfaces = 0;
	fpa_keepw = fpa_keeph = 0;
	fpa_keepchunk = 0;		// the tiles are made anew
	// not the town: it has no wall torches, and its many faces cost more to refresh
	// than reading the probes does (measured, 0.4 ms)
	if (!FPA_IsLevel (cl.worldmodel->name) || !fpa_level.depth)
		return;
	fpa_keepw = fpa_level.w;
	fpa_keeph = fpa_level.h;
	fpa_keepfaces = (fpaface_t *) malloc (fpa_keepw * fpa_keeph * 6 * sizeof (fpaface_t));
	for (y = 0; y < fpa_keeph; y++)
		for (x = 0; x < fpa_keepw; x++)
			for (f = 0; f < 6; f++)
				if (FPA_HasFace (x, y, f))
				{
					fpaface_t *k = &fpa_keepfaces[fpa_numkeepfaces++];
					k->tile = k->lights = 0;
					k->square = x | y << 16;
					k->face = f;
				}
	fpa_keepbounce = FPA_KeepTexture (fpa_keepbounce, GL_TEXTURE12, "fpa kept bounce", GL_RGBA16F,
		fpa_keepw * 9, fpa_keeph * 6 * 9, GL_RGBA, GL_FLOAT, NULL, GL_LINEAR);
}

// a face's box in the world (flat along its own axis), and how far a point is in front of it
static float FPA_KeepBox (const fpaface_t *k, const float *p, vec3_t lo, vec3_t hi)
{
	int axis = k->face >> 1;
	lo[0] = (k->square & 65535) * 128.f;
	lo[1] = (k->square >> 16) * 128.f;
	lo[2] = 0.f;
	hi[0] = lo[0] + 128.f; hi[1] = lo[1] + 128.f; hi[2] = 128.f;
	if (k->face & 1)
		lo[axis] = hi[axis];
	else
		hi[axis] = lo[axis];
	return k->face & 1 ? lo[axis] - p[axis] : p[axis] - lo[axis];
}

static qboolean FPA_KeepReaches (const fpaface_t *k, const float *torch)
{
	vec3_t	lo, hi;
	float	d, sum = 0.f;
	int		i;

	if (!torch[3] || FPA_KeepBox (k, torch, lo, hi) <= 0.f)
		return false;
	for (i = 0; i < 3; i++)
	{
		d = q_max (q_max (lo[i] - torch[i], torch[i] - hi[i]), 0.f);
		sum += d * d;
	}
	return sum < torch[3] * torch[3];
}

// gives a tile to each face a torch reaches; all are then worked out
static void FPA_KeepTiles (void)
{
	unsigned short	*index = (unsigned short *) calloc (fpa_keepw * fpa_keeph * 6, 4 * sizeof (unsigned short)), *at;
	int			i, j, n, across = FPA_KEEP_ACROSS / (128 / fpa_keepchunk), side = 2 * FPA_KEEP_REACH + 1, rows;

	fpa_keeptiles = (fpaface_t *) realloc (fpa_keeptiles, q_max (fpa_numkeepfaces, 1) * sizeof (fpaface_t));
	fpa_numkeeptiles = 0;
	for (i = 0; i < fpa_numkeepfaces; i++)
	{
		fpaface_t k = fpa_keepfaces[i];
		for (j = n = 0; j < FPA_KEEP_TORCHES; j++)
			if (FPA_KeepReaches (&k, fpa_keeppos[j]))
			{
				if (n < 4)
					k.lights |= (GLuint) j << (8 * n);
				n++;
			}
		at = index + 4 * (((k.square >> 16) * 6 + k.face) * fpa_keepw + (k.square & 65535));
		at[3] = n > 4 ? 1 : 3;
		if (!n || n > 4)
			continue;
		k.tile = fpa_numkeeptiles;
		k.face |= n << 8;
		at[0] = fpa_numkeeptiles + 1;
		at[1] = k.lights & 65535;
		at[2] = k.lights >> 16;
		fpa_keeptiles[fpa_numkeeptiles++] = k;
	}
	fpa_keepindex = FPA_KeepTexture (fpa_keepindex, GL_TEXTURE10, "fpa kept light index", GL_RGBA16UI,
		fpa_keepw, fpa_keeph * 6, GL_RGBA_INTEGER, GL_UNSIGNED_SHORT, index, GL_NEAREST);
	free (index);

	// the torches' tiles, then the carried light's, then the small moving lights'
	rows = (fpa_numkeeptiles + 2 * side * side * 6 + across - 1) / across;
	if (rows * (128 / fpa_keepchunk) > gl_max_texture_size)
	{
		Con_DPrintf ("fpa kept light: %d tiles don't fit\n", fpa_numkeeptiles);
		fpa_keepany = false;
		return;
	}
	fpa_keeprows = rows;
	fpa_keepatlas = FPA_KeepTexture (fpa_keepatlas, GL_TEXTURE11, "fpa kept light", GL_RGBA8,
		FPA_KEEP_ACROSS, rows * (128 / fpa_keepchunk), GL_RGBA, GL_UNSIGNED_BYTE, NULL, GL_NEAREST);
	fpa_keepany = true;
	memset (fpa_keepdirty, 1, sizeof (fpa_keepdirty));
	Con_DPrintf ("fpa kept light: %d faces, %d tiles, %d x %d texels\n", fpa_numkeepfaces, fpa_numkeeptiles,
		FPA_KEEP_ACROSS, rows * (128 / fpa_keepchunk));
}

// a cell of the grid changed: the torches that reach it shine differently
static void FPA_KeepChanged (float x, float y)
{
	int i;
	for (i = 0; i < FPA_KEEP_TORCHES; i++)
	{
		float dx = fpa_keeppos[i][0] - x, dy = fpa_keeppos[i][1] - y, r = fpa_keeppos[i][3] + FPA_GRID_CELL;
		if (fpa_keeppos[i][3] && dx * dx + dy * dy < r * r)
			fpa_keepdirty[i] = 1;
	}
}

// takes the first four small moving lights that fit in one box of squares; the rest are traced
static void FPA_KeepSmall (void)
{
	int	i, j, n = 0, box[4] = {0}, now[4], slot = fpa_torchslot + fpa_torchslots;

	for (i = slot; i < slot + fpa_pieceslots && n < FPA_KEEP_SMALL; i++)
	{
		const gpulight_t *l = &r_lightbuffer.lights[i];
		for (j = 0; j < 2; j++)
		{
			now[j] = (int) floor ((l->pos[j] - l->radius) / 128.f);
			now[2 + j] = (int) floor ((l->pos[j] + l->radius) / 128.f);
			if (n)
			{
				now[j] = q_min (now[j], box[j]);
				now[2 + j] = q_max (now[2 + j], box[2 + j]);
			}
		}
		if (q_max (now[2] - now[0], now[3] - now[1]) > 2 * FPA_KEEP_REACH)
			continue;
		memcpy (box, now, sizeof (box));
		VectorCopy (l->pos, fpa_keeppos[FPA_KEEP_TORCHES + 1 + n]);
		fpa_keeppos[FPA_KEEP_TORCHES + 1 + n][3] = l->radius;
		VectorScale (l->color, l->radius / 256.f, r_framedata.fpakeepsmall[n]);
		r_framedata.fpakeepmask[2 + (i >> 5)] |= 1u << (i & 31);
		n++;
	}
	if (n)
		memcpy (r_framedata.fpakeepbox, box, sizeof (box));
}

// what the shaders are told this frame (before the frame data goes up)
static void FPA_KeepFrame (void)
{
	static float	pos[FPA_KEEP_TORCHES][4];
	int			i, chunk = 1, what = (int) fpa_light_keep.value, reach;

	memset (r_framedata.fpakeep, 0, sizeof (int) * 4 * 4);
	r_framedata.fpakeep[3] = -1;
	r_framedata.fpakeepbox[0] = 1;		// none: an empty box
	r_framedata.fpakeepbox[2] = 0;
	memset (r_framedata.fpakeepsmall, 0, sizeof (r_framedata.fpakeepsmall));
	memset (fpa_keeppos[FPA_KEEP_TORCHES + 1], 0, sizeof (fpa_keeppos[0]) * FPA_KEEP_SMALL);
	if (!fpa_keepw || !what || !r_framedata.fpagridsize[3])
		return;
	while (chunk < 16 && chunk < (int) fpa_light_chunk.value)
		chunk *= 2;
	FPA_LightTable (pos, fpa_keepcolor, FPA_KEEP_TORCHES);
	if (chunk != fpa_keepchunk || memcmp (pos, fpa_keeppos, sizeof (pos)))
	{
		fpa_keepchunk = chunk;
		memcpy (fpa_keeppos, pos, sizeof (pos));
		FPA_KeepTiles ();
	}
	if (!fpa_keepany)
		return;
	r_framedata.fpakeep[0] = chunk;
	r_framedata.fpakeep[1] = FPA_KEEP_ACROSS / (128 / chunk);
	r_framedata.fpakeep[2] = fpa_numkeeptiles;
	r_framedata.fpakeepat[2] = fpa_keepw;
	r_framedata.fpakeepat[3] = fpa_keeph;
	r_framedata.fpakeepcarried[3] = (what & 2) && r_framedata.fpaprobesize[3] ? 1.f : 0.f;
	if (what & 1)
	{
		for (i = fpa_torchslot; i < fpa_torchslot + fpa_torchslots; i++)
			r_framedata.fpakeepmask[i >> 5] |= 1u << (i & 31);
		if (fpa_carriedslot >= 0)
		{
			gpulight_t *l = &r_lightbuffer.lights[fpa_carriedslot];
			reach = (int) ceil (l->radius / 128.f);
			if (reach <= FPA_KEEP_REACH)
			{
				r_framedata.fpakeep[3] = reach;
				r_framedata.fpakeepat[0] = (int) floor (l->pos[0] / 128.f);
				r_framedata.fpakeepat[1] = (int) floor (l->pos[1] / 128.f);
				r_framedata.fpakeepmask[2 + (fpa_carriedslot >> 5)] |= 1u << (fpa_carriedslot & 31);
				for (i = 0; i < 3; i++)
					r_framedata.fpakeepcarried[i] = l->color[i] * l->radius / 256.f;
				VectorCopy (l->pos, fpa_keeppos[FPA_KEEP_TORCHES]);
				fpa_keeppos[FPA_KEEP_TORCHES][3] = l->minlight < -1.5f ? l->radius : -l->radius;	// a torch, or a lantern
			}
		}
		FPA_KeepSmall ();
	}
	else	// for comparison: the torches as they were, by the pixel
		memset (fpa_keepcolor, 0, sizeof (fpa_keepcolor));
}

static void FPA_KeepDispatch (const fpaface_t *faces, int count, int texels)
{
	GLuint	buf;
	GLbyte	*ofs;
	int		groups = (count * texels + 63) / 64;

	GL_Upload (GL_SHADER_STORAGE_BUFFER, faces, sizeof (faces[0]) * count, &buf, &ofs);
	GL_BindBufferRange (GL_SHADER_STORAGE_BUFFER, 4, buf, (GLintptr) ofs, sizeof (faces[0]) * count);
	GL_DispatchComputeFunc (q_min (groups, 64), (groups + 63) / 64, 1);	// rows of 4096
}

// works out this frame's tiles: torches with something changed near them, the
// faces in view round the carried light, the next share of the bounce
static void FPA_KeepUpdate (void)
{
	static fpaface_t	jobs[4096];
	struct { int job[4]; float torch[FPA_KEEP_TORCHES + 1 + FPA_KEEP_SMALL][4]; } u;
	const int	*box = r_framedata.fpakeepbox;
	int			i, j, n, side = 128 / q_max (r_framedata.fpakeep[0], 1), reach = r_framedata.fpakeep[3], x, y, f, max;
	GLuint		buf;
	GLbyte		*ofs;
	qboolean	dirty = false;
	vec3_t		lo, hi;

	if (!r_framedata.fpakeep[0])
		return;
	GL_BeginGroup ("fpa kept light");
	u.job[1] = r_framedata.fpakeep[0];
	u.job[2] = r_framedata.fpakeep[1];
	memcpy (u.torch, fpa_keeppos, sizeof (u.torch));
	GL_UseProgram (glprogs.fpa_keep);
	GL_BindImageTextureFunc (2, fpa_keepatlas, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA8);
	max = q_min ((int) countof (jobs), 4096 * 4096 / (side * side));

	for (i = 0; i < FPA_KEEP_TORCHES; i++)
		dirty |= fpa_keepdirty[i] != 0;
	for (i = n = 0; dirty && i <= fpa_numkeeptiles; i++)
	{
		if (i < fpa_numkeeptiles)
			for (j = 0; j < (int) (fpa_keeptiles[i].face >> 8); j++)
				if (fpa_keepdirty[(fpa_keeptiles[i].lights >> (8 * j)) & 255])
				{
					jobs[n++] = fpa_keeptiles[i];
					break;
				}
		if (n && (n == max || i == fpa_numkeeptiles))
		{
			u.job[0] = n;
			u.job[3] = 0;
			GL_Upload (GL_UNIFORM_BUFFER, &u, sizeof (u), &buf, &ofs);
			GL_BindBufferRange (GL_UNIFORM_BUFFER, 1, buf, (GLintptr) ofs, sizeof (u));
			FPA_KeepDispatch (jobs, n, side * side);
			n = 0;
		}
	}
	memset (fpa_keepdirty, 0, sizeof (fpa_keepdirty));

	if (reach >= 0)
	{
		int N = 2 * reach + 1, cx = r_framedata.fpakeepat[0], cy = r_framedata.fpakeepat[1];
		for (y = q_max (cy - reach, 0), n = 0; y <= cy + reach && y < fpa_keeph; y++)
			for (x = q_max (cx - reach, 0); x <= cx + reach && x < fpa_keepw; x++)
				for (f = 0; f < 6; f++)
				{
					fpaface_t *k = &jobs[n];
					k->square = x | y << 16;
					k->face = f;
					if (!FPA_HasFace (x, y, f))
						continue;
					// in front of the light, and of the eye, and in view
					if (FPA_KeepBox (k, r_refdef.vieworg, lo, hi) <= 0.f || R_CullBox (lo, hi))
						continue;
					k->tile = r_framedata.fpakeep[2] + ((y % N) * N + x % N) * 6 + f;
					k->face |= 1 << 8;
					k->lights = 0;
					n++;
				}
		if (n)
		{
			u.job[0] = n;
			u.job[3] = 1;
			GL_Upload (GL_UNIFORM_BUFFER, &u, sizeof (u), &buf, &ofs);
			GL_BindBufferRange (GL_UNIFORM_BUFFER, 1, buf, (GLintptr) ofs, sizeof (u));
			FPA_KeepDispatch (jobs, n, side * side);
		}
	}

	// the same for the small moving lights
	for (y = q_max (box[1], 0), n = 0; box[2] >= box[0] && y <= box[3] && y < fpa_keeph; y++)
		for (x = q_max (box[0], 0); x <= box[2] && x < fpa_keepw; x++)
			for (f = 0; f < 6; f++)
			{
				const int N = 2 * FPA_KEEP_REACH + 1;
				fpaface_t *k = &jobs[n];
				k->square = x | y << 16;
				k->face = f;
				if (!FPA_HasFace (x, y, f) || FPA_KeepBox (k, r_refdef.vieworg, lo, hi) <= 0.f || R_CullBox (lo, hi))
					continue;
				k->tile = r_framedata.fpakeep[2] + (N * N + (y % N) * N + x % N) * 6 + f;
				k->face |= FPA_KEEP_SMALL << 8;
				k->lights = 0x03020100;		// a face none reaches is worked out too: its tile may hold another's
				n++;
			}
	if (n)
	{
		u.job[0] = n;
		u.job[3] = 2;
		GL_Upload (GL_UNIFORM_BUFFER, &u, sizeof (u), &buf, &ofs);
		GL_BindBufferRange (GL_UNIFORM_BUFFER, 1, buf, (GLintptr) ofs, sizeof (u));
		FPA_KeepDispatch (jobs, n, side * side);
	}

	if (r_framedata.fpakeepcarried[3] && fpa_numkeepfaces)
	{
		// refreshed as the probes are
		static fpaface_t *faces;
		static int max;
		if (max < fpa_numkeepfaces)
			faces = (fpaface_t *) realloc (faces, (max = fpa_numkeepfaces) * sizeof (fpaface_t));
		for (i = n = 0; i < fpa_numkeepfaces; i++)
			if (FPA_RefreshNow (i))
				faces[n++] = fpa_keepfaces[i];
		memset (u.job, 0, sizeof (u.job));
		u.job[0] = n;
		GL_UseProgram (glprogs.fpa_keepbounce);
		GL_BindImageTextureFunc (2, fpa_keepbounce, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA16F);
		GL_Upload (GL_UNIFORM_BUFFER, u.job, sizeof (u.job), &buf, &ofs);
		GL_BindBufferRange (GL_UNIFORM_BUFFER, 1, buf, (GLintptr) ofs, sizeof (u.job));
		if (n)
			FPA_KeepDispatch (faces, n, 81);
	}
	GL_MemoryBarrierFunc (GL_TEXTURE_FETCH_BARRIER_BIT);

	GL_Upload (GL_UNIFORM_BUFFER, fpa_keepcolor, sizeof (fpa_keepcolor), &buf, &ofs);
	GL_BindBufferRange (GL_UNIFORM_BUFFER, 2, buf, (GLintptr) ofs, sizeof (fpa_keepcolor));
	GL_BindNative (GL_TEXTURE10, GL_TEXTURE_2D, fpa_keepindex);
	GL_BindNative (GL_TEXTURE11, GL_TEXTURE_2D, fpa_keepatlas);
	GL_BindNative (GL_TEXTURE12, GL_TEXTURE_2D, fpa_keepbounce);
	GL_EndGroup ();
}

static void FPA_SkyViewport (int *x, int *y, int *w, int *h);
#define FPA_SKY_PIXEL	4		// screen pixels a side of one of the sky's

// The low sun's rays near you, worked out once a frame instead of by every pixel (Codex, branch
// codex/low-sun; carried over 2026-12-22). They are parallel, so all that cross the ground
// between two lines half a cell apart meet the same cells. For each of 64 such strips either side
// of you: how many cells along the sun's way is the first that may stop a ray (x), and the first
// that surely does (y). [0]: the column of cells you are in, the first strip's edge there, the
// strips' slope, and which way along x the sun is (0: none made). The shaders decide a ray only
// when it is clearly one or the other; at a shadow's edge they trace it as before.
static void FPA_BuildSunStrips (void)
{
	float (*strips)[4] = r_framedata.fpasunstrips;
	const float *sun = r_framedata.fpasun;
	int nx = fpa_gridsize[0], ny = fpa_gridsize[1], step = sun[0] > 0 ? 1 : -1;
	int i, d, x0, z0;
	float slope, y0, pad;

	strips[0][3] = 0.f;
	if (!r_framedata.fpaskyview[2] || fabsf (sun[0]) < 0.75f || sun[2] < 0.006f || sun[2] > 0.08f || FPA_GRID_CELL * 4 != FPA_HEIGHT)
		return;
	z0 = (int) (-fpa_gridorigin[2] / FPA_GRID_CELL);
	if (z0 < 0 || z0 + 4 >= fpa_gridsize[2])
		return;
	x0 = (int) floor ((r_refdef.vieworg[0] - fpa_gridorigin[0]) / FPA_GRID_CELL);
	y0 = (r_refdef.vieworg[1] - fpa_gridorigin[1]) / FPA_GRID_CELL - 16;
	slope = sun[1] / fabsf (sun[0]);
	pad = 0.5f * fabsf (slope) + 0.125f;		// every row a ray may touch in a column, and rounding
	strips[0][0] = x0 + 0.5f;
	strips[0][1] = y0;
	strips[0][2] = slope;
	strips[0][3] = (float) step;
	for (i = 0; i < 64; i++)
	{
		float *range = strips[i + 1];
		range[0] = range[1] = 650.f;
		for (d = -8; d <= 640; d++)
		{
			int x = x0 + d * step, y, z;
			float low = y0 + 0.5f * i + slope * d;
			int first = (int) floorf (low - pad), last = (int) floorf (low + 0.5f + pad);
			qboolean clear = true, wall = true;
			if (x < 0 || x >= nx || first < 0 || last >= ny)
			{
				range[0] = q_min (range[0], (float) d);
				break;
			}
			for (y = first; y <= last; y++)
			{
				const byte *cell = fpa_cells + 4 * (x + nx * (y + ny * z0)) + 3;
				for (z = 0; z < 4; z++, cell += 4 * nx * ny)
				{
					clear &= *cell == 0;
					wall &= *cell == 255;
				}
				clear &= *cell == FPA_SKY_ALPHA;
			}
			if (!clear && range[0] == 650.f)
				range[0] = (float) d;
			if (wall)
			{
				range[1] = (float) d;
				break;
			}
		}
	}
}

void FPA_SetFrameLightGrid (void)
{
	int vx, vy, vw, vh;

	FPA_SetupSky ();
	FPA_ApartHome (FPA_PlantSeason ());
	FPA_ApartTake ();
	FPA_LandFrame ();
	FPA_FarFrame ();
	FPA_TreesFrame ();
	FPA_WaterFrame (r_framedata.fpaskyhorizon[3], fpa_ground.table);
	FPA_SkyViewport (&vx, &vy, &vw, &vh);
	r_framedata.fpaskyview[0] = (float) vx;
	r_framedata.fpaskyview[1] = (float) vy;
	r_framedata.fpaskyview[2] = fpa_light_keep.value && fpa_cells && !fpa_level.depth && cl.worldmodel
		&& FPA_IsLevel (cl.worldmodel->name) ? FPA_HEIGHT : 0.f;
	r_framedata.fpaskyview[3] = (float) FPA_SKY_PIXEL;
	FPA_GridUniforms ();
	FPA_GrassGrows ();
	r_framedata.fpabounce[0] = fpa_bounce.value;
	r_framedata.fpabounce[1] = CLAMP (0.f, fpa_ao.value, 1.f);
	if (fpa_gridtexture)
	{
		FPA_UpdateGridEntities ();
		FPA_LightClock ();
		FPA_SetBoxes ();
		FPA_RememberLight ();
		if (fpa_finetexture)
			GL_BindNative (GL_TEXTURE13, GL_TEXTURE_2D, fpa_finetexture);
		if (fpa_leadtexture)
			GL_BindNative (GL_TEXTURE14, GL_TEXTURE_2D, fpa_leadtexture);
		GL_BindNative (GL_TEXTURE3, GL_TEXTURE_3D, fpa_gridtexture);
	}
	FPA_TreadFrame ();
	FPA_BuildSunStrips ();
	if (fpa_probetexture)
		GL_BindNative (GL_TEXTURE4, GL_TEXTURE_3D, fpa_probetexture);
	if (fpa_occtexture)
		GL_BindNative (GL_TEXTURE5, GL_TEXTURE_3D, fpa_occtexture);
	FPA_KeepFrame ();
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
	fpa_carriedslot = -1;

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

			if (l->minlight < 0.f)
				fpa_carriedslot = r_framedata.numlights;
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
	FPA_BurnFixed ();
	for (i = 0; i < fpa_numfixed && r_framedata.numlights < MAX_DLIGHTS; i++)
	{
		fpafixedlight_t *l = &fpa_fixed[i];
		gpulight_t *out;
		float scale = d_lightstylevalue[l->style] / 256.f;
		qboolean cull = l->burn <= 0.f;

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
		out->color[0] = l->color[0] * scale * l->burn;	// lower is redder
		out->color[1] = l->color[1] * scale * pow (l->burn, 1.25f);
		out->color[2] = l->color[2] * scale * pow (l->burn, 1.6f);
		out->minlight = (i + 1) * 0.001f;	// its number, for the world shader's remembered light; too small to see
	}

	// fpa: the lights standing in the level (wall torches)
	{
		float	lights[MAX_DLIGHTS][8];
		int		count = FPA_Lights (lights, MAX_DLIGHTS - r_framedata.numlights, false);
		fpa_torchslot = r_framedata.numlights;
		for (i = 0; i < count; i++)
		{
			for (j = 0; j < 4; j++)
				if (DotProduct (frustum[j].normal, lights[i]) - frustum[j].dist + lights[i][3] < 0.f)
					break;
			if (j == 4)
				memcpy (&r_lightbuffer.lights[r_framedata.numlights++], lights[i], sizeof (lights[i]));
		}
		fpa_torchslots = r_framedata.numlights - fpa_torchslot;
		fpa_pieceslots = FPA_PieceLights ((float (*)[8]) &r_lightbuffer.lights[r_framedata.numlights], MAX_DLIGHTS - r_framedata.numlights);
		r_framedata.numlights += fpa_pieceslots;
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

	GL_MemoryBarrierFunc (GL_TEXTURE_FETCH_BARRIER_BIT | GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_SHADER_STORAGE_BARRIER_BIT); // fpa: what FPA_LightKept did last frame
	FPA_ApartFrame (FPA_PlantSeason (), false);
	FPA_KeepUpdate (); // fpa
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

/*
=============
fpa: day, night and weather in the picture

The sun and the moon are lights from one direction, traced through the grid to
the sky (the world shader and the probes); the open sky lights the probes; the
sky is drawn by time of day and weather; rain and snow fall where the sky is
open (FPA_DrawWeather). The Angband server works out the time and the weather
(its "sky" line, DESIGN.md "Day and night, with skies to match"); until the
engine talks to it, fpa_turn (Angband's game turns, run on at its pace: 0.06 s
each, fpa_timespeed times), fpa_weather (0 clear, 1 overcast, 2 rain,
3 storm, 4 snow, 5 fog) and fpa_strength (how strong it is, 1-100: light to
monsoon) stand in for it. The calendar is the server's (its sky line): a day
of 120,000 game turns, 2 hours (fpa_dayturns), seasons of 7 days from spring
(fpa_seasondays), a moon of 7 days (fpa_moondays). The sun keeps an uneven pace
through the day (FPA_SkyWarp) and the stars their own (DESIGN.md "Longer dawn
and dusk, a shorter night").
=============
*/
double	fpa_dayturns = 120000.0;	// the server's calendar (fpa_link.c FPA_Sky)
int		fpa_seasondays = 7, fpa_moondays = 7;
#define FPA_GAME_TURN		0.06		// seconds (0.6 s an Angband turn of 10 game turns)
#define FPA_WEATHER_KINDS	6
#define FPA_WEATHER_CHANGE	3000.0		// game turns a change takes (the server's weather-blend)

cvar_t	fpa_sky = {"fpa_sky", "1", CVAR_NONE};				// 0: the map's own sky and baked light
cvar_t	fpa_turn = {"fpa_turn", "37500", CVAR_NONE};		// game turns (37500: noon of the first day)
cvar_t	fpa_timespeed = {"fpa_timespeed", "1", CVAR_NONE};	// how fast time runs, for testing
cvar_t	fpa_weather = {"fpa_weather", "0", CVAR_NONE};
cvar_t	fpa_strength = {"fpa_strength", "50", CVAR_NONE};
// the server's wind (DESIGN.md "Wind, and snow that drifts with it"): the
// degrees it blows from (0 from the north, +y, clockwise) and how strong, 0-100
// (-1: none sent, the engine's own by the weather); the temperature (degrees
// C), how much snow lies and how thick the lake's ice is (cm), kept for the
// picture
cvar_t	fpa_windfrom = {"fpa_windfrom", "247", CVAR_NONE};
cvar_t	fpa_windspeed = {"fpa_windspeed", "-1", CVAR_NONE};
cvar_t	fpa_temp = {"fpa_temp", "10", CVAR_NONE};
// hail (DESIGN.md "Hail"): the largest stones falling, mm across, 0 none; and by
// hand, how thick they lie (0-1; -1: as they have fallen)
cvar_t	fpa_hail = {"fpa_hail", "0", CVAR_NONE};
cvar_t	fpa_haillying = {"fpa_haillying", "-1", CVAR_NONE};
cvar_t	fpa_snowdepth = {"fpa_snowdepth", "0", CVAR_NONE};
cvar_t	fpa_ice = {"fpa_ice", "0", CVAR_NONE};
// from where the wind that drifted the lying snow came (degrees) and how
// strongly (0-100)
cvar_t	fpa_driftfrom = {"fpa_driftfrom", "247", CVAR_NONE};
cvar_t	fpa_driftstrength = {"fpa_driftstrength", "50", CVAR_NONE};
// the upper wind (DESIGN.md "Upper and lower winds"): from (degrees) and how
// strong (0-100; -1: none sent, the engine's own westerly), steering the high clouds
cvar_t	fpa_upwindfrom = {"fpa_upwindfrom", "260", CVAR_NONE};
cvar_t	fpa_upwindspeed = {"fpa_upwindspeed", "-1", CVAR_NONE};
// testing aid: how much sky each kind of cloud covers, 0-1, in the order
// cumulus, stratocumulus, stratus, nimbostratus, cumulonimbus, altocumulus,
// altostratus, cirrus, cirrostratus, cirrocumulus (e.g. "0 0 0 0 0 0.8" a
// mackerel sky); empty: the clouds of the weather
cvar_t	fpa_starnames = {"fpa_starnames", "0", CVAR_NONE};	// testing: the constellations' names over the sky (Esc menu)
cvar_t	fpa_cloudtest = {"fpa_cloudtest", "", CVAR_NONE};
// the server's clouds (its `clouds` line): each kind's cover, 0-100, in the
// same order; empty: none sent, the clouds of the weather
cvar_t	fpa_clouds = {"fpa_clouds", "", CVAR_NONE};

static double	fpa_skyclock;		// cl.time last frame
#define FPA_CIRCLES	4
static qboolean	fpa_skysettled;	// a new game or a load: the sky as it is told, nothing eased from the one before
static double	fpa_turnnow;		// game turns, with fractions
static float	fpa_weathermix[FPA_WEATHER_KINDS] = {1, 0, 0, 0, 0, 0};
float			fpa_steady = -1.f;		// how strong the rain or snow is without the storms drawn (0-100, the server's; -1 not told: all of it)
static float	fpa_steadynow = 0.5f;
static float	fpa_strengthnow = 0.5f;	// how strong the weather is (0-1), changing as the kind does
static float	fpa_cloudpos[4];	// how far the low clouds have drifted, units (x, y), and the high ones (z, w)
static struct
{
	float	seed;						// the pattern inside every circle
	int		n;							// circles, oldest first
	float	circle[FPA_CIRCLES][3];		// the drift at that load (x, y), the pattern outside it
} fpa_pattern[3];						// low, middle and high clouds
static double	fpa_turnease;		// a correction to the clock still to ease in, game turns
static float	fpa_flash, fpa_flashtime;	// the lightning flash now (0-1), and when the next starts
static qboolean	fpa_flashheard = true;	// its thunder is on its way
static float	fpa_flashfar;		// how far off that one strikes, meters

/*
Thunder comes after its lightning by the distance, a kilometer in 3 seconds: near,
a crack; far, a low rumble; from past 15 km none. The sounds are made for six
distances (game/tools/make_thunder.py)
*/
#define FPA_THUNDERS	8
static struct
{
	double	when;		// 0: none
	float	away;
	vec3_t	way;
} fpa_thunders[FPA_THUNDERS];

static void FPA_Thunder (float east, float north)
{
	float	away = (float) hypot (east, north);
	int		i;
	if (away > 15000.f)
		return;
	for (i = 0; i < FPA_THUNDERS; i++)
		if (!fpa_thunders[i].when)
		{
			fpa_thunders[i].when = cl.time + away / 340.0;
			fpa_thunders[i].away = away;
			fpa_thunders[i].way[0] = east / q_max (away, 1.f);
			fpa_thunders[i].way[1] = north / q_max (away, 1.f);
			fpa_thunders[i].way[2] = 0.f;
			return;
		}
}

static void FPA_PlayThunder (void)
{
	static const int	fars[6] = {3, 10, 25, 50, 80, 120};	// hundreds of meters
	int		i, k, best;
	for (i = 0; i < FPA_THUNDERS; i++)
	{
		float	away = fpa_thunders[i].away;
		vec3_t	at;
		if (!fpa_thunders[i].when || cl.time < fpa_thunders[i].when)
			continue;
		if (cl.time < fpa_thunders[i].when + 1.0)		// not one left from before a jump
		{
			for (k = 1, best = 0; k < 6; k++)
				if (fabs (log (away / 100.f / fars[k])) < fabs (log (away / 100.f / fars[best])))
					best = k;
			VectorMA (r_refdef.vieworg, 1000.f, fpa_thunders[i].way, at);
			S_StartSound (-1, 0, S_PrecacheSound (va ("weather/thunder_%d_%c.wav", fars[best], 'a' + rand () % 2)), at,
				CLAMP (0.12f, 1.f - 0.28f * (float) log (q_max (away, 300.f) / 300.f), 1.f), 0.f);
			Con_DPrintf ("FPA: thunder from %.1f km\n", away / 1000.f);
		}
		fpa_thunders[i].when = 0.0;
	}
}

/*
=============
FPA_Hail

How the hail goes: as thick as the storm makes it, lying where it fell and melting
by the warmth, by the game's clock; and its noise, the ground all round and any
roof over the player or near (game/tools/make_hail.py)
=============
*/
static float	fpa_hailnow, fpa_haillie, fpa_hailbig;	// mm; how thick it lies, 0-1; its largest, mm

// a roof (or a thick crown of leaves) keeps the sky's stones off this point
qboolean FPA_UnderRoof (const vec3_t p)
{
	int		x = (int) floor ((p[0] - fpa_gridorigin[0]) / FPA_GRID_CELL), y = (int) floor ((p[1] - fpa_gridorigin[1]) / FPA_GRID_CELL);
	float	*r;
	if (!fpa_roofs || x < 0 || y < 0 || x >= fpa_gridsize[0] || y >= fpa_gridsize[1])
		return false;
	r = fpa_roofs + (y * fpa_gridsize[0] + x) * 3;
	return r[0] > p[2] || (r[1] > 1.5f && r[2] > p[2]);
}

static void FPA_HailSound (float loud)
{
	static double	next;
	static int		turn;
	qboolean		under = FPA_UnderRoof (r_refdef.vieworg);
	vec3_t			at, best;
	float			nearest = 700.f;
	int				i, far_;

	if (next > cl.time + 2.0)	// the clock went back: another game
		next = 0.0;
	if (loud <= 0.f || cl.time < next)
		return;
	next = cl.time + 2.0;		// each runs 2.4 seconds and swells in and out over 0.4
	turn++;
	S_StartSound (-1, 0, S_PrecacheSound (va ("weather/hail_ground_%c.wav", 'a' + turn % 2)), r_refdef.vieworg, loud * (under ? 0.25f : 0.7f), 0.f);
	if (under)
		S_StartSound (-1, 0, S_PrecacheSound (va ("weather/hail_roof_%c.wav", 'a' + turn % 2)), r_refdef.vieworg, loud, 0.f);
	else
	{	// the nearest roof's, from there
		for (far_ = 60; far_ < 700 && nearest == 700.f; far_ += 60)
			for (i = 0; i < 16; i++)
			{
				int	x, y;
				VectorCopy (r_refdef.vieworg, at);
				at[0] += far_ * (float) cos (i * M_PI / 8);
				at[1] += far_ * (float) sin (i * M_PI / 8);
				x = (int) floor ((at[0] - fpa_gridorigin[0]) / FPA_GRID_CELL);
				y = (int) floor ((at[1] - fpa_gridorigin[1]) / FPA_GRID_CELL);
				if (!fpa_groundover || x < 0 || y < 0 || x >= fpa_gridsize[0] || y >= fpa_gridsize[1]
					|| fpa_groundover[y * fpa_gridsize[0] + x] != FPA_G_ROOF)
					continue;
				at[2] = fpa_usualground + fpa_groundtop[y * fpa_gridsize[0] + x];
				VectorCopy (at, best);
				nearest = far_;
				break;
			}
		if (nearest < 700.f)
			S_StartSound (-1, 0, S_PrecacheSound (va ("weather/hail_roof_%c.wav", 'a' + turn % 2)), best, loud * (1.f - nearest / 800.f), 0.3f);
	}
}

static void FPA_Hail (double turns, qboolean jumped)
{
	float	secs = (float) CLAMP (0.0, turns * 0.06, 60.0), want = CLAMP (0.f, fpa_hail.value, 50.f), much;

	fpa_hailnow = jumped ? want : fpa_hailnow + (want - fpa_hailnow) * (1.f - (float) exp (-secs / 3.f));
	if (fpa_hailnow < 0.3f)
		fpa_hailnow = 0.f;
	much = q_min (fpa_hailnow / 6.f, 1.f);
	if (jumped)
		fpa_haillie = 0.f;
	if (much > 0.f)
	{
		float	full = 0.35f + 0.55f * q_min (fpa_hailnow / 20.f, 1.f);		// how thick it can come to lie
		if (fpa_haillie <= 0.f)
			fpa_hailbig = 0.f;
		fpa_hailbig = q_max (fpa_hailbig, fpa_hailnow);
		if (fpa_haillie < full)
			fpa_haillie = q_min (full, fpa_haillie + secs * much / 60.f);
	}
	else	// gone in some four minutes on a warm day, slowly near freezing
		fpa_haillie = q_max (0.f, fpa_haillie - secs * q_max (0.f, fpa_temp.value + 2.f) / 22.f / 240.f);
	if (fpa_haillying.value >= 0.f)
	{
		fpa_haillie = q_min (fpa_haillying.value, 1.f);
		fpa_hailbig = q_max (fpa_hailnow, 12.f);
	}
	FPA_HailSound (r_framedata.fpasun[3] ? much * (0.45f + 0.55f * q_min (fpa_hailnow / 25.f, 1.f)) : 0.f);
}

// per weather kind at full strength (clear, overcast, rain, storm, snow, fog);
// weaker weather is that much nearer a clear day's
static const float fpa_cover[FPA_WEATHER_KINDS]		= {0.f, 1.f, 1.f, 1.f, 1.f, 0.85f};	// cloud cover
static const float fpa_diffuse[FPA_WEATHER_KINDS]	= {0.35f, 0.56f, 0.38f, 0.19f, 0.44f, 0.36f};	// sky light on open ground at noon: with the sun, the server's light shares at full strength (clear 100%, overcast 45% ...)
static const float fpa_wind[FPA_WEATHER_KINDS]		= {20.f, 50.f, 90.f, 320.f, 60.f, 4.f};	// units a second
static const float fpa_fogsight = 3.f;		// squares seen in the thickest fog (the server's fog-sight)
// the sun on the Earth's tilt (DESIGN.md "The sun follows the Earth's tilt"),
// as the server's (game-world.c): the town at Marquette's latitude, the axis
// tilted 23.44 degrees, the year starting on 1 March with the equinox 19 days in
#define FPA_LATITUDE	46.5
#define FPA_TILT		23.44
#define FPA_EQUINOX		(19.0 / 365.0)

// toward a body at declination dec (radians) and hour h (a fraction of the
// real day, 0.5 noon): x east, y north, z up
static void FPA_SkyBody (double dec, double h, vec3_t out)
{
	double lat = DEG2RAD (FPA_LATITUDE), a = 2.0 * M_PI * (h - 0.5);
	out[0] = (float) (-cos (dec) * sin (a));
	out[1] = (float) (cos (lat) * sin (dec) - sin (lat) * cos (dec) * cos (a));
	out[2] = (float) (sin (lat) * sin (dec) + cos (lat) * cos (dec) * cos (a));
}

// a body seen through the air: its light bent down to us, lifting it 34
// arcminutes on the horizon, 5 at 10 degrees up, nearly none overhead
// (Saemundsson's formula, from the true height), easing off below the horizon
// and gone 3 degrees down; as the server's fpa_refract (game-world.c). The sky
// shader undoes it per pixel (FPA_Unrefract), so a low sun shows squashed.
static void FPA_Refract (vec3_t v)
{
	double h = RAD2DEG (asin (CLAMP (-1.0, (double) v[2], 1.0)));
	double k = q_max (h, -1.0), lift, a, c;
	lift = 1.02 / tan (DEG2RAD (k + 10.3 / (k + 5.11))) / 60.0;
	if (h < -1.0)
		lift *= q_max (0.0, (h + 3.0) / 2.0);
	a = DEG2RAD (q_min (90.0, h + lift));
	c = sqrt (v[0] * v[0] + v[1] * v[1]);
	if (c > 1e-6)
	{
		v[0] = (float) (v[0] / c * cos (a));
		v[1] = (float) (v[1] / c * cos (a));
	}
	v[2] = (float) sin (a);
}

// how far the sky has turned through its day at a fraction p of the day's
// clock (0 sunrise): dawn the clock's first and last sixteenth, the day dp of
// it, dusk an eighth, the night the rest; the sky's speed in each (vt in dawn
// and dusk, vd by day, vn by night; 1 the day's average) eased from one to the
// next over 5 minutes; as the server's fpa_sky_warp (game-world.c)
static double FPA_SkyWarp (double p, double dp, double vt, double vd, double vn)
{
	static const double h = 1.0 / 48.0;
	const double b = 1.0 / 16.0 + dp;
	const double x[10] = {0, 1 / 16.0 - h, 1 / 16.0 + h, b - h, b + h, b + 1 / 8.0 - h, b + 1 / 8.0 + h,
		15 / 16.0 - h, 15 / 16.0 + h, 1};
	const double v[10] = {vt, vt, vd, vd, vt, vt, vn, vn, vt, vt};
	double s = 0.0;
	int i;

	p -= floor (p);
	for (i = 0; i < 9 && p > x[i]; i++)
	{
		double b = q_min (p, x[i + 1]), w = b - x[i];
		double vb = v[i] + (v[i + 1] - v[i]) * w / (x[i + 1] - x[i]);
		s += (v[i] + vb) * 0.5 * w;
	}
	return s;
}

static float FPA_Smoothstep (float lo, float hi, float x)
{
	float t = CLAMP (0.f, (x - lo) / (hi - lo), 1.f);
	return t * t * (3.f - 2.f * t);
}

/*
=============
FPA_SetNight

How bright the night sky is, and so which stars can be seen in it (DESIGN.md "Real
stars"), in nanolamberts, all measured on real skies:
- no moon, far from any city: 21.9 magnitudes a square arcsecond
- twilight by the sun's depth (Patat, Ugolnikov and Postylyakov 2006, table 1, V)
- the moon by its phase and height (Krisciunas and Schaefer 1991)
The faintest star seen in it is Crumey's (2014), for an ordinary eye. Past what he
tried, a sky brighter than 18, it runs straight on to Venus seen by day (ours).
=============
*/
#define FPA_NANOLAMBERTS(v)	(34.08 * exp (20.7233 - 0.92104 * (v)))
#define FPA_EXTINCTION		0.25	// magnitudes lost straight up through clear air near the sea

static void FPA_SetNight (const vec3_t sun, const vec3_t moon, float phase)
{
	double down = RAD2DEG (asin (CLAMP (-1.0, (double) -sun[2], 1.0))), x = CLAMP (-6.0, down - 5.0, 13.0);
	double turned = fabs (0.5 - phase) * 360.0, light, airmass, sky, v, vh = r_refdef.vrect.height;

	sky = FPA_NANOLAMBERTS (21.9) + (down < 18.0 ? FPA_NANOLAMBERTS (11.84 + 1.518 * x - 0.057 * x * x) - FPA_NANOLAMBERTS (21.941) : 0.0);
	r_framedata.fpanight[3] = (float) sky;
	light = pow (10.0, -0.4 * (0.026 * turned + 4e-9 * turned * turned * turned * turned));	// of a full moon's
	airmass = 1.0 / sqrt (1.0 - 0.96 * (1.0 - (double) moon[2] * moon[2]));
	light *= pow (10.0, -0.4 * FPA_EXTINCTION * airmass) * FPA_Smoothstep (-0.03f, 0.05f, moon[2]);
	r_framedata.fpanightb[0] = (float) (light * pow (10.0, -0.4 * 3.84) * (1.0 - pow (10.0, -0.4 * FPA_EXTINCTION)));
	v = 1.0 - (double) moon[2] * moon[2];	// overhead: as far from the moon as it is from there
	sky += r_framedata.fpanightb[0] * (pow (10.0, 5.36) * (2.06 - v) + pow (10.0, 6.15 - RAD2DEG (acos (CLAMP (0.0, (double) moon[2], 1.0))) / 40.0));
	v = 20.7233 - log (sky / 34.08) / 0.92104;
	r_framedata.fpanightb[1] = (float) (v > 18.0 ? 0.426 * v - 2.875 : 4.793 - 0.6 * (18.0 - v));
	r_framedata.fpanightb[2] = q_max (1.f, (float) floor (vh / 1440.0 + 0.5));
	r_framedata.fpanightb[3] = (float) light;
}

static void FPA_Mix (const float *a, const float *b, float t, float *out)
{
	int i;
	for (i = 0; i < 3; i++)
		out[i] = a[i] + (b[i] - a[i]) * t;
}

/*
The clouds' patterns (DESIGN.md "Skies through a playthrough"). A new game has a
pattern of its own, and a load shows the same clouds in the same places. Only what
was still below the horizon at the load comes with a new pattern: outside a circle
round you that drifts off with the clouds, so new ones blow in from upwind whichever
way the wind turns. Low, middle and high clouds each have their circles, as they
drift apart. A circle that has drifted out of sight is dropped.
*/
static const float fpa_patternreach[3] = {385000.f, 580000.f, 1700000.f};	// units to about 5 degrees over the horizon

static void FPA_CloudDrift (int g, float out[2])
{
	int i;
	for (i = 0; i < 2; i++)
		out[i] = g == 0 ? fpa_cloudpos[i] : g == 2 ? fpa_cloudpos[2 + i] : (fpa_cloudpos[i] + fpa_cloudpos[2 + i]) * 0.5f;
}

static void FPA_CloudPatterns (void)
{
	int g, i, k;
	for (g = 0; g < 3; g++)
	{
		float at[2], (*out)[4] = &r_framedata.fpapattern[g * 5];
		FPA_CloudDrift (g, at);
		for (i = fpa_pattern[g].n - 1; i >= 0; i--)
		{
			float *c = fpa_pattern[g].circle[i];
			if (hypot (at[0] - c[0], at[1] - c[1]) < 2.2f * fpa_patternreach[g])
				continue;
			fpa_pattern[g].seed = c[2];
			fpa_pattern[g].n -= i + 1;
			memmove (fpa_pattern[g].circle[0], fpa_pattern[g].circle[i + 1], fpa_pattern[g].n * sizeof (fpa_pattern[g].circle[0]));
			break;
		}
		out[0][0] = fpa_pattern[g].seed;
		out[0][1] = (float) fpa_pattern[g].n;
		out[0][2] = fpa_patternreach[g];
		for (i = 0; i < fpa_pattern[g].n; i++)
		{
			for (k = 0; k < 2; k++)
				out[i + 1][k] = at[k] - fpa_pattern[g].circle[i][k];
			out[i + 1][2] = fpa_pattern[g].circle[i][2];
		}
	}
}

// a new game's clouds; fpa_holdsky 1, set before, keeps one pattern for tests
void FPA_CloudsNew (float seed)
{
	int g;
	memset (fpa_cloudpos, 0, sizeof (fpa_cloudpos));
	memset (fpa_pattern, 0, sizeof (fpa_pattern));
	fpa_skysettled = true;
	for (g = 0; g < 3; g++)
		fpa_pattern[g].seed = Cvar_VariableValue ("fpa_holdsky") ? 0.f : seed;
}

// where the clouds are, for the save: the drift, then each height's pattern and circles
void FPA_CloudsText (char *out, int size)
{
	int g, i;
	q_snprintf (out, size, "%.0f %.0f %.0f %.0f", fpa_cloudpos[0], fpa_cloudpos[1], fpa_cloudpos[2], fpa_cloudpos[3]);
	for (g = 0; g < 3; g++)
	{
		q_strlcat (out, va (" %.0f %d", fpa_pattern[g].seed, fpa_pattern[g].n), size);
		for (i = 0; i < fpa_pattern[g].n; i++)
			q_strlcat (out, va (" %.0f %.0f %.0f", fpa_pattern[g].circle[i][0], fpa_pattern[g].circle[i][1], fpa_pattern[g].circle[i][2]), size);
	}
}

// a load: "<seed> <the save's text>", the new pattern beyond the horizon
void FPA_CloudsAt (const char *s)
{
	float	v[64], at[2];
	int		n = 0, i = 5, g, k;
	char	*end;
	for (; n < 64; n++, s = end)
	{
		v[n] = (float) strtod (s, &end);
		if (end == s)
			break;
	}
	if (n < 11)
	{
		Con_Printf ("FPA: the save doesn't say where the clouds are\n");
		return;
	}
	fpa_skysettled = true;
	for (k = 0; k < 4; k++)
		fpa_cloudpos[k] = v[1 + k];
	for (g = 0; g < 3 && i + 2 <= n; g++)
	{
		fpa_pattern[g].seed = v[i++];
		fpa_pattern[g].n = CLAMP (0, (int) v[i], FPA_CIRCLES);
		i++;
		for (k = 0; k < fpa_pattern[g].n * 3 && i < n; k++)
			fpa_pattern[g].circle[k / 3][k % 3] = v[i++];
	}
	FPA_CloudPatterns ();	// drops those out of sight, for room
	for (g = 0; g < 3; g++)
		if (fpa_pattern[g].n < FPA_CIRCLES)	// else the last load's goes on: four loads in one sky's time
		{
			FPA_CloudDrift (g, at);
			fpa_pattern[g].circle[fpa_pattern[g].n][0] = at[0];
			fpa_pattern[g].circle[fpa_pattern[g].n][1] = at[1];
			fpa_pattern[g].circle[fpa_pattern[g].n++][2] = v[0];
		}
}

/*
=============
Where the clouds are

The game code's map of them (fpa_link.c "skymap"): 64 x 64 squares of 4 km round the
town, how much of each kind covers each, as they will be step turns after the map
before. FPA_PlaceClouds slides from the one to the next and gives the sky's shader the
map as it is now; without one (weather set by hand) the sky is the same all over.
=============
*/
#define FPA_AIR_PACE	3.f		// clouds, rain and storms move this many times real speed (the game code's, fpa-air.h)
#define FPA_MAP_SIDE	64
#define FPA_MAP_CELL	4000.f
#define FPA_MAP_SIZE	(FPA_MAP_SIDE * FPA_MAP_SIDE)
static const int	fpa_mapkinds[8] = {0, 1, 3, 5, 6, 7, 8, 9};	// the line's: all but stratus (fog) and cumulonimbus (a storm by hand)
static float	fpa_mapwas[8][FPA_MAP_SIZE], fpa_mapnext[8][FPA_MAP_SIZE], fpa_mapnow[8][FPA_MAP_SIZE];
static double	fpa_mapuntil, fpa_mapstep;
static qboolean	fpa_mapon;
static GLuint	fpa_cloudmap;
// The cumulus and stratocumulus ride the low wind, and what they are thinned by must ride
// it with them: a map standing still or going another way (the air's own does either) wears
// clouds away and grows them all along the edges of their groups as they pass through it.
// So each cell of this one goes with the clouds, following the air's map slowly as it goes;
// only how much there is in all follows at once, or a morning's clouds would come late
#define FPA_LOW_FOLLOW	360.f		// seconds of play it takes to follow the air's map
#define FPA_MOST_FOLLOW	600.f		// and the most there is of each kind, which all of them grow and shrink by
static float	fpa_lowmap[2][FPA_MAP_SIZE], fpa_lowmost[2];
static double	fpa_lowbase[2];		// the cells it has gone, whole ones
static float	fpa_lowquick = 10.f;	// seconds left of following at once: a map set by hand, or the first

void FPA_SkyMapLine (const char *s)
{
	int		until = 0, step = 0, at = 0, i, k;

	if (sscanf (s, "%d %d %n", &until, &step, &at) < 2 || until <= 0 || step <= 0 || strcspn (s + at, "\n") < 10 * FPA_MAP_SIZE)
	{
		fpa_mapon = false;
		return;
	}
	for (k = 0; k < 8; k++)
		for (i = 0; i < FPA_MAP_SIZE; i++)
		{
			float	v = (s[at + fpa_mapkinds[k] * FPA_MAP_SIZE + i] - '0') / 63.f;
			if (!k && !i && !(fpa_mapon && until - step == (int) fpa_mapuntil))
				fpa_lowquick = 10.f;
			fpa_mapwas[k][i] = fpa_mapon && until - step == (int) fpa_mapuntil ? fpa_mapnext[k][i] : v;
			fpa_mapnext[k][i] = v;
		}
	fpa_mapon = true;
	fpa_mapuntil = until;
	fpa_mapstep = step;
}

// how much of kind k covers the place x, y meters east and north of the town
static float FPA_MapAt (int k, float x, float y)
{
	float	u = CLAMP (0.f, x / FPA_MAP_CELL + FPA_MAP_SIDE / 2 - 0.5f, FPA_MAP_SIDE - 1.001f), v = CLAMP (0.f, y / FPA_MAP_CELL + FPA_MAP_SIDE / 2 - 0.5f, FPA_MAP_SIDE - 1.001f);
	int		i = (int) u, j = (int) v;
	const float	*m = fpa_mapnow[k] + j * FPA_MAP_SIDE + i;
	u -= i;
	v -= j;
	return (m[0] * (1.f - u) + m[1] * u) * (1.f - v) + (m[FPA_MAP_SIDE] * (1.f - u) + m[FPA_MAP_SIDE + 1] * u) * v;
}

// how much of the light from the direction d the sheets of cloud let by, each at its
// height, 0-1 (as the game code's fpa_moment_read has the gray)
static float FPA_SheetsLet (const vec3_t d)
{
	const float	R = 6371000.f;
	float		z = q_max (d[2], 0.f), lo = R * (sqrt (z * z + 2.f * 1500.f / R) - z), hi = R * (sqrt (z * z + 2.f * 4000.f / R) - z);
	return (1.f - 0.9f * FPA_MapAt (1, d[0] * lo, d[1] * lo)) * (1.f - 0.95f * FPA_MapAt (2, d[0] * lo, d[1] * lo)) * (1.f - 0.8f * FPA_MapAt (4, d[0] * hi, d[1] * hi));
}

// the low clouds' own map (fpa_lowmap) at x, y cells, or the air's now
static float FPA_LowCell (int k, int i, int j, float x, float y)
{
	return FPA_MapAt (k, (i + 0.5f - FPA_MAP_SIDE / 2 + x) * FPA_MAP_CELL, (j + 0.5f - FPA_MAP_SIDE / 2 + y) * FPA_MAP_CELL);
}

// carries it on with the clouds; secs of play since the last time
static void FPA_CarryLowClouds (float secs, qboolean jumped)
{
	static float	old[FPA_MAP_SIZE];
	double			at[2] = {fpa_cloudpos[0] / (28.0 * FPA_MAP_CELL), fpa_cloudpos[1] / (28.0 * FPA_MAP_CELL)};
	int				dx = (int) CLAMP (-FPA_MAP_SIDE, floor (at[0]) - fpa_lowbase[0], FPA_MAP_SIDE);
	int				dy = (int) CLAMP (-FPA_MAP_SIDE, floor (at[1]) - fpa_lowbase[1], FPA_MAP_SIDE);
	float			x, y, quick = q_min (1.f, secs / 3.f), most, sum, wants;
	int				i, j, k;

	fpa_lowbase[0] = floor (at[0]);
	fpa_lowbase[1] = floor (at[1]);
	x = (float) (at[0] - fpa_lowbase[0]);
	y = (float) (at[1] - fpa_lowbase[1]);
	for (k = 0; k < 2; k++)
	{
		most = sum = wants = 0.f;
		memcpy (old, fpa_lowmap[k], sizeof (old));
		for (j = 0; j < FPA_MAP_SIDE; j++)
			for (i = 0; i < FPA_MAP_SIDE; i++)
			{
				float		*m = &fpa_lowmap[k][j * FPA_MAP_SIDE + i], want = FPA_LowCell (k, i, j, x, y);
				int			a = i - dx, b = j - dy, r = i - FPA_MAP_SIDE / 2, s = j - FPA_MAP_SIDE / 2;
				if (jumped || a < 0 || b < 0 || a >= FPA_MAP_SIDE || b >= FPA_MAP_SIDE)
					*m = want;		// new at the map's edge, far out of sight
				else
				{
					*m = old[b * FPA_MAP_SIDE + a];
					*m += (want - *m) * (fpa_lowquick > 0.f ? quick : 1.f - (float) exp (-secs / FPA_LOW_FOLLOW));
				}
				if (r * r + s * s < 11 * 11)	// as far off as they are drawn
				{
					sum += *m;
					wants += want;
				}
			}
		for (i = 0; i < FPA_MAP_SIZE; i++)
		{
			int	r = i % FPA_MAP_SIDE - FPA_MAP_SIDE / 2, s = i / FPA_MAP_SIDE - FPA_MAP_SIDE / 2;
			if (sum > 1e-6f)
				fpa_lowmap[k][i] = q_min (1.f, fpa_lowmap[k][i] * wants / sum);
			if (r * r + s * s < 11 * 11)
				most = q_max (most, fpa_lowmap[k][i]);
		}
		fpa_lowmost[k] += (most - fpa_lowmost[k]) * (jumped ? 1.f : fpa_lowquick > 0.f ? quick : 1.f - (float) exp (-secs / FPA_MOST_FOLLOW));
	}
	fpa_lowquick = q_max (0.f, fpa_lowquick - secs);
}

// the map as it is now: k the clouds over the town, each kind 0-1 (the server's ten)
static void FPA_PlaceClouds (const float *k, double dt, qboolean jumped)
{
	static double	then;
	static byte		out[3][FPA_MAP_SIZE][4];
	float			f = (float) CLAMP (0.0, 1.0 - (fpa_mapuntil - fpa_turnnow) / q_max (fpa_mapstep, 1.0), 1.0), ease;
	qboolean		by = fpa_mapon && !fpa_cloudtest.string[0] && fpa_clouds.string[0];
	int				i, j;

	jumped = jumped || fpa_cloudtest.string[0];
	then += dt;
	if (fpa_cloudmap && !jumped && then < 0.1)
		return;
	// a change by hand is eased in over a few seconds, as the town's clouds are
	ease = jumped || !fpa_cloudmap ? 1.f : q_min (1.f, (float) then / 3.f);
	if (!by)
		fpa_lowquick = 10.f;
	for (j = 0; j < 8; j++)
		for (i = 0; i < FPA_MAP_SIZE; i++)
		{
			float	want = by ? fpa_mapwas[j][i] + (fpa_mapnext[j][i] - fpa_mapwas[j][i]) * f : k[fpa_mapkinds[j]];
			fpa_mapnow[j][i] += (want - fpa_mapnow[j][i]) * ease;
			out[j >> 2][i][j & 3] = (byte) (fpa_mapnow[j][i] * 255.f + 0.5f);
		}
	FPA_CarryLowClouds ((float) then, jumped || !fpa_cloudmap);
	then = 0.0;
	for (j = 0; j < 2; j++)
		for (i = 0; i < FPA_MAP_SIZE; i++)
			out[2][i][j] = (byte) (fpa_lowmap[j][i] * 255.f + 0.5f);
	if (!fpa_cloudmap)
		glGenTextures (1, &fpa_cloudmap);
	GL_BindNative (GL_TEXTURE21, GL_TEXTURE_2D_ARRAY, fpa_cloudmap);
	GL_ObjectLabelFunc (GL_TEXTURE, fpa_cloudmap, -1, "fpa cloud map");
	GL_TexImage3DFunc (GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, FPA_MAP_SIDE, FPA_MAP_SIDE, 3, 0, GL_RGBA, GL_UNSIGNED_BYTE, out);
	glTexParameteri (GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAX_LEVEL, 0);
	glTexParameteri (GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri (GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri (GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri (GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

// the most of each kind anywhere on the map (what isn't there costs nothing); of the
// cumulus and stratocumulus, FPA_CarryLowClouds' own
static void FPA_MostClouds (float *most)
{
	int		i, j;
	most[0] = fpa_lowmost[0];
	most[1] = fpa_lowmost[1];
	for (j = 2; j < 8; j++)
	{
		most[j] = 0.f;
		for (i = 0; i < FPA_MAP_SIZE; i++)
			most[j] = q_max (most[j], fpa_mapnow[j][i]);
	}
}

static float FPA_SetRain (void);

static void FPA_Now_f (void)	// for tests: the sky's clock
{
	Con_Printf ("turn %.1f\n", fpa_turnnow);
}

void FPA_SetupSky (void)
{
	static const float nightzen[3] = {0.012f, 0.016f, 0.04f}, nighthor[3] = {0.03f, 0.04f, 0.07f};
	static const float dayzen[3] = {0.24f, 0.4f, 0.72f}, dayhor[3] = {0.6f, 0.7f, 0.84f};
	static const float duskzen[3] = {0.26f, 0.3f, 0.55f}, duskhor[3] = {0.95f, 0.52f, 0.28f};
	static const float clearsky[3] = {0.75f, 0.85f, 1.f}, greysky[3] = {0.9f, 0.92f, 0.95f};
	static const float moonsky[3] = {0.55f, 0.65f, 1.f};
	static const vec3_t overhead = {0.f, 0.f, 1.f};
	double dt, turns, clock;
	float moonlit, rays, phase, cover = 0.f, diffuse = 0.f, wind = 0.f, rain, snow, storm, fog, day, dusk, full, lum, t, st, sight, steady;
	float zen[3], hor[3], c[3], sunc[3], skyc[3], let;
	vec3_t sun, moon;
	int i, kind;
	qboolean jumped;

	memset (r_framedata.fpasun, 0, sizeof (float) * 4 * 15);	// fpasun .. fpaclearhorizon
	memset (r_framedata.fpanight, 0, sizeof (float) * 4 * 2);
	memset (r_framedata.fparain, 0, sizeof (r_framedata.fparain));
	if (!fpa_sky.value || !cl.worldmodel)
		return;

	// time runs on at Angband's pace; fpa_turn set by hand jumps to it, with the
	// weather already settled. The server's small corrections (fpa_link.c
	// FPA_Sky: when the clocks are 300 turns apart) are eased in over a few
	// seconds instead, so the sun, moon, stars and clouds never skip
	dt = CLAMP (0.0, cl.time - fpa_skyclock, 0.25);
	fpa_skyclock = cl.time;
	turns = dt * fpa_timespeed.value / FPA_GAME_TURN;
	jumped = fpa_skysettled;
	if (jumped)
	{
		fpa_turnnow = fpa_turn.value;
		fpa_turnease = 0.0;
	}
	else if (fabs (fpa_turnnow - fpa_turn.value) > 2.0)
	{
		double off = fpa_turn.value - fpa_turnnow;
		if (fabs (off) <= 2000.0)
			fpa_turnease += off;
		else
		{
			fpa_turnnow = fpa_turn.value;
			fpa_turnease = 0.0;
			jumped = true;
		}
	}
	{
		double ease = fpa_turnease * q_min (1.0, dt / 2.0);
		fpa_turnnow += ease;
		fpa_turnease -= ease;
	}
	fpa_turnnow += turns;
	fpa_turn.value = fpa_turnnow;	// shown, not set: the cvar follows the clock

	// the sun on its path for the day of the year (its declination); the
	// day's clock starts at sunrise, dawn and dusk (1.5 real hours each) take
	// 15 minutes, the other 90 shared so an hour of real day counts twice an
	// hour of night (the server's fpa_sun_time). The stars turn slowly
	// through dawn, dusk and the night (6 times real) and make up the rest by
	// day, when they can't be seen; at the middle of the night they stand just
	// where they do on that night of the real year, so each constellation has
	// its season. The moon keeps its true place, rising and setting on time.
	{
		double year = 4.0 * fpa_seasondays * fpa_dayturns;
		double dec = DEG2RAD (FPA_TILT) * sin (2.0 * M_PI * (fpa_turnnow / year - FPA_EQUINOX));
		double lat = DEG2RAD (FPA_LATITUDE);	// sunrise and sunset: the sun's top edge on the horizon (its middle 0.833 degrees below)
		double light = acos (CLAMP (-1.0, (sin (DEG2RAD (-0.833)) - sin (lat) * sin (dec)) / (cos (lat) * cos (dec)), 1.0)) * 48.0 / (2.0 * M_PI);
		double dd = q_max (0.0, light - 1.5) / 24.0, nn = q_max (0.0, 22.5 - light) / 24.0;
		double dp = 0.75 * 2.0 * dd / (2.0 * dd + nn), np = 0.75 - dp;
		double s, g, hour, mdec, mid, along, ra;
		clock = fmod (fpa_turnnow, fpa_dayturns) / fpa_dayturns;
		s = FPA_SkyWarp (clock, dp, 0.5, dd / q_max (dp, 1e-6), nn / q_max (np, 1e-6));
		g = FPA_SkyWarp (clock, dp, 0.5, (1.0 - 0.5 * (0.25 + np)) / q_max (dp, 1e-6), 0.5);
		mid = (1.125 + dp) * 0.5;	// midnight, halfway from sunset to sunrise
		mid = FPA_SkyWarp (mid, dp, 0.5, (1.0 - 0.5 * (0.25 + np)) / q_max (dp, 1e-6), 0.5)
			- FPA_SkyWarp (mid, dp, 0.5, dd / q_max (dp, 1e-6), nn / q_max (np, 1e-6));
		hour = 0.5 - light / 48.0 + s;
		phase = (float) (fmod (fpa_turnnow, fpa_moondays * fpa_dayturns) / (fpa_moondays * fpa_dayturns));
		mdec = DEG2RAD (FPA_TILT) * sin (2.0 * M_PI * (fpa_turnnow / year - FPA_EQUINOX + phase));
		FPA_SkyBody (dec, hour, sun);
		FPA_SkyBody (mdec, hour - phase, moon);
		// the stars' zero hour from the sun's: the sun has gone this far round
		// them since the equinox (its right ascension)
		along = 2.0 * M_PI * (fpa_turnnow / year - FPA_EQUINOX);
		ra = atan2 (cos (DEG2RAD (FPA_TILT)) * sin (along), cos (along));
		FPA_SkyBody (0.0, hour + ra / (2.0 * M_PI) + g - s - mid, r_framedata.fpanight);
		FPA_Refract (sun);
		FPA_Refract (moon);
		FPA_SetNight (sun, moon, phase);
	}

	// the weather changes over FPA_WEATHER_CHANGE game turns
	kind = CLAMP (0, (int) fpa_weather.value, FPA_WEATHER_KINDS - 1);
	for (i = 0; i < FPA_WEATHER_KINDS; i++)
	{
		float want = i == kind ? 1.f : 0.f, step = jumped ? 1.f : (float) (turns / FPA_WEATHER_CHANGE);
		if (fabs (fpa_weathermix[i] - want) <= step)
			fpa_weathermix[i] = want;
		else
			fpa_weathermix[i] += fpa_weathermix[i] < want ? step : -step;
	}
	t = CLAMP (1.f, fpa_strength.value, 100.f) / 100.f;
	if (jumped || fabs (fpa_strengthnow - t) <= turns / FPA_WEATHER_CHANGE)
		fpa_strengthnow = t;
	else
		fpa_strengthnow += fpa_strengthnow < t ? (float) (turns / FPA_WEATHER_CHANGE) : (float) (-turns / FPA_WEATHER_CHANGE);
	st = fpa_strengthnow;
	t = fpa_steady < 0.f ? t : q_min (fpa_steady, 100.f) / 100.f;
	if (jumped || fabs (fpa_steadynow - t) <= turns / FPA_WEATHER_CHANGE)
		fpa_steadynow = t;
	else
		fpa_steadynow += fpa_steadynow < t ? (float) (turns / FPA_WEATHER_CHANGE) : (float) (-turns / FPA_WEATHER_CHANGE);
	for (i = 0; i < FPA_WEATHER_KINDS; i++)
	{
		float k = i ? st : 1.f;
		cover += fpa_weathermix[i] * (fpa_cover[0] + (fpa_cover[i] - fpa_cover[0]) * q_max (k, i >= 2 && i <= 4 ? 0.6f : 0.f));
		diffuse += fpa_weathermix[i] * (fpa_diffuse[0] + (fpa_diffuse[i] - fpa_diffuse[0]) * k);
		wind += fpa_weathermix[i] * (fpa_wind[0] + (fpa_wind[i] - fpa_wind[0]) * k);
	}
	// the rain of the storms drawn falls where they stand and comes and goes with them; the
	// rest (from gray sheets and showers) is the same all over
	steady = (fpa_weathermix[2] * 0.7f + fpa_weathermix[3]) * (0.12f * q_min (1.f, fpa_steadynow * 20.f) + 0.88f * fpa_steadynow);
	rain = q_max (steady, FPA_SetRain ());
	storm = fpa_weathermix[3];
	snow = fpa_weathermix[4] * (0.1f + 0.9f * st);
	fog = fpa_weathermix[5] * st;
	FPA_Hail (turns, jumped);

	// the clouds to see: how much sky each kind covers (the shader's
	// FPA_Clouds). Until the server sends its weather situation (DESIGN.md
	// "Every kind of cloud comes from the weather of the moment"), by the
	// weather: a clear day's fair-weather cumulus and a little cirrus, overcast's
	// stratocumulus under altostratus, rain's and snow's nimbostratus, a storm's
	// cumulonimbus, fog's stratus; fpa_cloudtest sets them by hand
	{
		// cumulus, stratocumulus, stratus, nimbostratus, cumulonimbus,
		// altocumulus, altostratus, cirrus, cirrostratus, cirrocumulus
		float k[10] = {0}, want[FPA_WEATHER_KINDS][10] = {
			{0.55f * st, 0, 0, 0, 0, 0, 0, 0.25f, 0, 0},
			{0, 0.6f + 0.4f * st, 0, 0, 0, 0.3f * (1.f - st), 0.5f * st, 0, 0, 0},
			{0, 0, 0, 1.f, 0, 0, 0.6f, 0, 0, 0},
			{0, 0, 0, 0, 1.f, 0, 0, 0, 0, 0},
			{0, 0, 0.2f, 0.85f, 0, 0, 0.5f, 0, 0, 0},
			{0, 0, 0.9f, 0, 0, 0, 0, 0, 0, 0}};
		static float eased[10];
		float most[8];
		static qboolean easing;
		if (fpa_cloudtest.string[0])
		{
			sscanf (fpa_cloudtest.string, "%f %f %f %f %f %f %f %f %f %f",
				&k[0], &k[1], &k[2], &k[3], &k[4], &k[5], &k[6], &k[7], &k[8], &k[9]);
			easing = false;
		}
		else if (fpa_clouds.string[0])
		{
			// the server's, eased in over a few seconds so a step never shows
			sscanf (fpa_clouds.string, "%f %f %f %f %f %f %f %f %f %f",
				&k[0], &k[1], &k[2], &k[3], &k[4], &k[5], &k[6], &k[7], &k[8], &k[9]);
			for (i = 0; i < 10; i++)
			{
				k[i] *= 0.01f;
				eased[i] = easing && !jumped ? eased[i] + (k[i] - eased[i]) * q_min (1.f, (float) (dt * fpa_timespeed.value) / 3.f) : k[i];
				k[i] = eased[i];
			}
			easing = true;
		}
		else
			for (i = 0; i < FPA_WEATHER_KINDS; i++)
			{
				int j;
				for (j = 0; j < 10; j++)
					k[j] += fpa_weathermix[i] * want[i][j];
			}
		for (i = 0; i < 10; i++)
			k[i] = CLAMP (0.f, k[i], 1.f);
		FPA_PlaceClouds (k, dt * q_max (1.f, fpa_timespeed.value), jumped);
		FPA_MostClouds (most);
		r_framedata.fpacloudsa[0] = most[0];
		r_framedata.fpacloudsa[1] = most[1];
		r_framedata.fpacloudsa[2] = k[2];
		r_framedata.fpacloudsa[3] = most[2];
		r_framedata.fpacloudsb[0] = k[4];
		r_framedata.fpacloudsb[1] = most[3];
		r_framedata.fpacloudsb[2] = most[4];
		r_framedata.fpacloudsb[3] = most[5];
		r_framedata.fpacloudsc[0] = most[6];
		r_framedata.fpacloudsc[1] = most[7];
		r_framedata.fpaclouds[3] = q_max (fpa_snowdepth.value, 0.f);	// lying snow, cm (the world shader)
	}

	// the sun and the moon (the moon later each day by its phase, full at midnight)
	full = (1.f - cos (phase * 2.f * M_PI)) * 0.5f;
	VectorCopy (sun, r_framedata.fpasun);
	r_framedata.fpasun[3] = 1.f;
	VectorCopy (moon, r_framedata.fpamoon);
	r_framedata.fpamoon[3] = phase;

	// the sun's direct light: warm when low, a clear noon's sun 0.9; through cloud, by
	// what stands before the sun, which a low one can shine in under the edge of
	let = CLAMP (0.f, (1.f - cover) * FPA_SheetsLet (sun) / q_max (FPA_SheetsLet (overhead), 0.05f), 1.f);
	t = FPA_Smoothstep (0.f, 0.45f, sun[2]);
	sunc[0] = 1.f; sunc[1] = 0.6f + 0.33f * t; sunc[2] = 0.35f + 0.5f * t;
	VectorScale (sunc, 0.9f * FPA_Smoothstep (-0.01f, 0.1f, sun[2]) * let, r_framedata.fpasuncolor);
	// the moon's: a full moon overhead a tenth of a clear noon (the server's
	// moon-light); none while the sun is up, when it would not show (and cost a trace).
	// Only a full moon throws rays and shadows, one night of the seven (user, 2026-12-28); on the
	// others its light comes from all the sky, with none
	moonlit = 0.08f * full * FPA_Smoothstep (-0.01f, 0.1f, moon[2]) * (1.f - cover) * (1.f - FPA_Smoothstep (-0.05f, 0.f, sun[2]));
	rays = 1.f - FPA_Smoothstep (0.35f, 0.5f, fabsf (phase - 0.5f) * fpa_moondays);
	for (i = 0; i < 3; i++)
		r_framedata.fpamooncolor[i] = moonsky[i] * moonlit * rays;

	// the sky's light on the ground: day by the sun's height with twilight (the
	// server's curve), and moonlight and starlight at night
	day = FPA_Smoothstep (-0.2f, 0.6f, sun[2]);
	dusk = exp (-(sun[2] / 0.18f) * (sun[2] / 0.18f));
	FPA_Mix (clearsky, greysky, CLAMP (0.f, cover, 1.f), skyc);
	FPA_Mix (skyc, duskhor, dusk * 0.5f * (1.f - cover), skyc);
	for (i = 0; i < 3; i++)
		r_framedata.fpaskylight[i] = skyc[i] * diffuse * day
			+ moonsky[i] * (0.02f * full * q_max (moon[2], 0.f) * (1.f - 0.8f * cover) + 0.004f + moonlit * (1.f - rays) * 0.5f * q_max (moon[2], 0.f));
	if (fpa_bounce.value > 0.f)	// the probes' light is scaled by fpa_bounce: the sky's isn't
		VectorScale (r_framedata.fpaskylight, 1.f / fpa_bounce.value, r_framedata.fpaskylight);
	r_framedata.fpaskylight[3] = cover;

	// the sky's colors: night, day and the glow round sunrise and sunset; greyer
	// and darker under cloud, darkest in a storm
	t = FPA_Smoothstep (-0.25f, 0.3f, sun[2]);
	FPA_Mix (nightzen, dayzen, t, zen);
	FPA_Mix (nighthor, dayhor, t, hor);
	FPA_Mix (zen, duskzen, dusk * 0.6f, zen);
	FPA_Mix (hor, duskhor, dusk * 0.8f, hor);
	// the moon lights the air blue as the sun does, much fainter (by how the eye sees it)
	{
		static const float moonzen[3] = {0.045f, 0.07f, 0.135f}, moonhor[3] = {0.06f, 0.08f, 0.135f};
		float lit = powf (r_framedata.fpanightb[3], 0.45f) * (1.f - t);
		for (i = 0; i < 3; i++)
		{
			zen[i] += moonzen[i] * lit;
			hor[i] += moonhor[i] * lit;
		}
	}
	VectorCopy (zen, r_framedata.fpaclearzenith);
	VectorCopy (hor, r_framedata.fpaclearhorizon);
	// how far the low clouds' map stands from its cells, meters
	r_framedata.fpaclearzenith[3] = (float) (fpa_cloudpos[0] / 28.0 - fpa_lowbase[0] * FPA_MAP_CELL);
	r_framedata.fpaclearhorizon[3] = (float) (fpa_cloudpos[1] / 28.0 - fpa_lowbase[1] * FPA_MAP_CELL);
	for (i = 0; i < 2; i++)
	{
		float *col = i ? hor : zen;
		lum = (col[0] + col[1] + col[2]) / 3.f * (1.f - 0.6f * storm) * (1.f - 0.25f * rain);
		c[0] = c[1] = c[2] = lum;
		c[2] *= 1.04f;
		FPA_Mix (col, c, cover * 0.95f, col);
	}
	VectorCopy (zen, r_framedata.fpaskyzenith);
	VectorCopy (hor, r_framedata.fpaskyhorizon);
	r_framedata.fpaskyhorizon[3] = rain;

	// lightning in a storm: 1 in 40 Angband turns (the server's flash-chance), a
	// flicker of a third of a second
	fpa_flashtime -= (float) (turns * FPA_GAME_TURN);
	if (storm > 0.95f && fpa_flashtime <= 0.f)
	{
		float r = (rand () % 1000) / 1000.f;
		fpa_flashtime = 0.6f * (1 + rand () % (int) (120.f - 80.f * st));
		fpa_flashfar = 300.f + 6500.f * r * sqrtf (r);
		fpa_flashheard = false;
	}
	if (storm > 0.95f && fpa_flashtime < 0.35f && !fpa_flashheard)
	{
		float a = (rand () % 628) / 100.f;
		fpa_flashheard = true;
		FPA_Thunder (fpa_flashfar * (float) cos (a), fpa_flashfar * (float) sin (a));
	}
	if (storm > 0.95f && fpa_flashtime < 0.35f)
	{
		float x = 0.35f - fpa_flashtime;
		fpa_flash = (x < 0.06f ? 1.f : x < 0.12f ? 0.2f : x < 0.18f ? 0.75f : 0.f) * (1.f - x / 0.35f)
			* CLAMP (0.45f, 1.1f - fpa_flashfar / 9000.f, 1.f);
	}
	else
		fpa_flash = 0.f;
	r_framedata.fpasuncolor[3] = fpa_flash;

	// the wind: the server's (toward where it blows, units a second: a
	// storm's 90 about 310, a breeze's 10 about 40), else the engine's own by
	// the weather, turning slowly round
	r_framedata.fpaweather[0] = snow;
	if (fpa_windspeed.value >= 0.f)
	{
		float a = DEG2RAD (fpa_windfrom.value), v = 4.f + 3.4f * CLAMP (0.f, fpa_windspeed.value, 100.f);
		r_framedata.fpaweather[1] = -v * sin (a);
		r_framedata.fpaweather[2] = -v * cos (a);
		wind = v;
	}
	else
	{
		t = (float) (cl.time * 0.01);
		r_framedata.fpaweather[1] = wind * cos (t + 0.6f);
		r_framedata.fpaweather[2] = wind * sin (t + 0.6f) * 0.5f;
	}
	r_framedata.fpaweather[3] = storm;
	// the clouds drift with the wind at their height; their place runs on from
	// wherever they are, so a turning wind turns them without a jump. Low
	// clouds ride the wind a few hundred meters up: a third stronger than the
	// surface's and turned 20 degrees clockwise (the ground's friction slows
	// and turns the wind below); high clouds the upper wind
	{
		double run = dt * fpa_timespeed.value;	// resting passes time faster
		float len = sqrt (r_framedata.fpaweather[1] * r_framedata.fpaweather[1] + r_framedata.fpaweather[2] * r_framedata.fpaweather[2]);
		float a = DEG2RAD (fpa_upwindfrom.value), up = 28.f * (5.f + 0.45f * (fpa_upwindspeed.value >= 0.f ? CLAMP (0.f, fpa_upwindspeed.value, 100.f) : 50.f));	// 5-50 m/s, the jet stream's top
		if (len > 1e-3f)
		{
			float c = cos (DEG2RAD (20.f)), s = sin (DEG2RAD (20.f));
			float x = r_framedata.fpaweather[1] / len, y = r_framedata.fpaweather[2] / len;
			fpa_cloudpos[0] += (float) run * FPA_AIR_PACE * wind * 1.33f * (x * c + y * s);
			fpa_cloudpos[1] += (float) run * FPA_AIR_PACE * wind * 1.33f * (y * c - x * s);
		}
		fpa_cloudpos[2] += (float) run * FPA_AIR_PACE * up * -sin (a);
		fpa_cloudpos[3] += (float) run * FPA_AIR_PACE * up * -cos (a);
		r_framedata.fpaclouds[0] = -sin (a);
		r_framedata.fpaclouds[1] = -cos (a);
	}
	for (i = 0; i < 4; i++)
		r_framedata.fpacloudpos[i] = fpa_cloudpos[i];
	FPA_CloudPatterns ();
	fpa_skysettled = false;

	// fog, and the haze of heavy rain and snow: Quake's fog, a tenth of the way
	// through at the edge of sight (the server's: thick fog 3 squares, Angband's 20
	// on a clear day; rain and snow shorten it only in the picture, past 20)
	sight = 20.f - (20.f - fpa_fogsight) * fog;
	t = q_min (sight, 120.f - 95.f * rain - 100.f * snow);			// how far into the sky, from here
	sight = q_min (sight, 120.f - 95.f * steady - 100.f * snow);	// the storms' rain thickens the air only where it falls (FPA_SetRain)
	r_framedata.skyfogdata[3] = CLAMP (0.f, (100.f - t) / 90.f, 1.f);
	if (fpa_far)
	{	// open country: a clear day shows it for kilometers (the far land pales it by itself), weather closes it in by degrees
		sight = 4000.f * powf (fpa_fogsight / 4000.f, fog) * powf (25.f / 4000.f, steady) * powf (20.f / 4000.f, snow);
		if (fog <= 0.f)
			r_framedata.skyfogdata[3] = CLAMP (0.f, (100.f - q_min (100.f, 120.f - 95.f * rain - 100.f * snow)) / 90.f, 1.f);
	}
	if (t < 100.f || r_framedata.fparain[0][3] > 0.f)
	{
		float c = (r_framedata.fpaskylight[0] + r_framedata.fpaskylight[1] + r_framedata.fpaskylight[2])
			/ 3.f * q_max (fpa_bounce.value, 1.f) * 1.3f + 0.015f + fpa_flash * 0.4f;
		t = sight < (fpa_far ? 3900.f : 100.f) ? 3.32f / (sight * FPA_SQUARE * sight * FPA_SQUARE) : 0.f;
		for (i = 0; i < 3; i++)
			r_framedata.fogdata[i] = r_framedata.skyfogdata[i] = q_min (c * (i == 2 ? 1.03f : 1.f), 1.f);
		r_framedata.fogdata[3] = t;
	}
	if (FPA_InWater (r_refdef.vieworg))
	{	// under a pond: half as clear at every 2.5 m, brown-green
		static const float	murk[3] = {0.62f, 0.66f, 0.38f};
		for (i = 0; i < 3; i++)
			r_framedata.fogdata[i] = r_framedata.skyfogdata[i] = r_framedata.fpaskylight[i] * murk[i] * 0.8f;
		r_framedata.fogdata[3] = 1.f / (70.f * 70.f);
		r_framedata.skyfogdata[3] = 1.f;
	}
}

/*
=============
FPA_DrawHail

Hailstones falling round the eye, bouncing off the ground and the roofs, and those that
lie (the shader places every one; gl_shaders.h fpa_weather_vertex_shader, FPA_HAIL)
=============
*/
#define FPA_HAIL_FALLING	6000
#define FPA_HAIL_SQUARES	110		// lying stones' places to a side, in each of two rings

static void FPA_DrawHail (void)
{
	float	w = r_refdef.vrect.width / r_refdef.scale, h = r_refdef.vrect.height / r_refdef.scale;
	float	light = 0.02f + r_framedata.fpasuncolor[3];
	int		falling = (int) (q_min (fpa_hailnow / 6.f, 1.f) * FPA_HAIL_FALLING);
	int		lying = fpa_haillie > 0.f ? 2 * FPA_HAIL_SQUARES * FPA_HAIL_SQUARES : 0;

	if (!r_framedata.fpasun[3] || falling + lying <= 0 || !glprogs.fpa_hail || !r_framedata.fpagridsize[3] || !fpa_snowtexture || !fpa_toptexture)
		return;
	GL_BeginGroup ("fpa hail");
	GL_UseProgram (glprogs.fpa_hail);
	if (fpa_probetexture)
		GL_BindNative (GL_TEXTURE4, GL_TEXTURE_3D, fpa_probetexture);
	FPA_CrownsNow ();
	GL_BindNative (GL_TEXTURE6, GL_TEXTURE_2D, fpa_rooftexture);
	GL_BindNative (GL_TEXTURE8, GL_TEXTURE_2D, fpa_snowtexture);
	GL_BindNative (GL_TEXTURE9, GL_TEXTURE_2D, fpa_toptexture);
	GL_SetState (GLS_BLEND_ALPHA | GLS_NO_ZWRITE | GLS_CULL_NONE | GLS_ATTRIBS (0));
	GL_Uniform4fFunc (0, 2.f / w, 2.f / h, (float) falling, fpa_haillie);
	GL_Uniform4fFunc (1, light, light, light, fabs (r_matproj[2*4 + 1]) * h * 0.5f);
	GL_Uniform4fFunc (2, fpa_hailnow, fpa_hailbig, fpa_usualground, (float) FPA_HAIL_SQUARES);
	GL_DrawArraysInstancedFunc (GL_TRIANGLE_STRIP, 0, 4, falling + lying);
	GL_EndGroup ();
}

/*
=============
FPA_DrawWeather

Rain and snow round the eye (the shader places every drop), only where the
grid is open to the sky above it, each lit by the light round it and the flash.
=============
*/
void FPA_DrawWeather (void)
{
	float	rain = r_framedata.fpaskyhorizon[3], snow = r_framedata.fpaweather[0], light;
	float	w = r_refdef.vrect.width / r_refdef.scale, h = r_refdef.vrect.height / r_refdef.scale;
	int		drops = (int) (rain * 9000.f), flakes = (int) (snow * 16000.f);

	FPA_DrawHail ();
	if (!r_framedata.fpasun[3] || drops + flakes <= 0 || !glprogs.fpa_weather || !r_framedata.fpagridsize[3])
		return;
	// the least light a drop shows (the eye catches drops even in the dark) and
	// the flash; the shader adds the light round each drop
	light = 0.02f + r_framedata.fpasuncolor[3];

	GL_BeginGroup ("fpa weather");
	GL_UseProgram (glprogs.fpa_weather);
	GL_BindNative (GL_TEXTURE3, GL_TEXTURE_3D, fpa_gridtexture);
	if (fpa_probetexture)
		GL_BindNative (GL_TEXTURE4, GL_TEXTURE_3D, fpa_probetexture);
	FPA_CrownsNow ();
	GL_BindNative (GL_TEXTURE6, GL_TEXTURE_2D, fpa_rooftexture);
	GL_SetState (GLS_BLEND_ALPHA | GLS_NO_ZWRITE | GLS_CULL_NONE | GLS_ATTRIBS (0));
	GL_Uniform4fFunc (0, 2.f / w, 2.f / h, (float) drops, (float) flakes);
	GL_Uniform4fFunc (1, light, light, light, fabs (r_matproj[2*4 + 1]) * h * 0.5f);	// 1 / tan (fovy/2) (r_part.c)
	GL_DrawArraysInstancedFunc (GL_TRIANGLE_STRIP, 0, 4, drops + flakes);
	GL_EndGroup ();
}

/*
=============
FPA_DrawSnow

The lying snow raised where it is deep enough to show, and banked into drifts
by the wind it fell in (the shader reads the ground, what stands in the snow
and the open sky from FPA_BuildSnowField): rings of quads round the eye, fixed to the world,
each twice as coarse and as wide as the one inside it; past the last, 8192 units off, the snow
lies flat. How it stands is worked out once and kept (FPA_ShapeSnow). Its light is worked out by the
spot, as the world's (FPA_FindSpots), so its depth is drawn first (0), and its spots found (1),
before it is (2).
=============
*/
#define FPA_SNOW_QUADS	128		// a side of each ring
#define FPA_SNOW_QUAD	8.f		// units a quad of the nearest
#define FPA_SNOW_RINGS	5
#define FPA_SNOW_POINTS	((FPA_SNOW_QUADS + 1) * (FPA_SNOW_QUADS + 1))

static float	fpa_snowrings[FPA_SNOW_RINGS][4];	// each one's corner (xy), units a quad
static GLuint	fpa_snowshape;

// how many rings there is snow in: what lies wholly off the light's grid is the land's own
static int FPA_SnowRings (void)
{
	int		i, k;

	for (i = 1; i < FPA_SNOW_RINGS; i++)
	{
		const float	*in = fpa_snowrings[i - 1];
		for (k = 0; k < 2 && in[k] <= fpa_gridorigin[k] && in[k] + FPA_SNOW_QUADS * in[2] >= fpa_gridorigin[k] + fpa_gridsize[k] * FPA_GRID_CELL; k++)
			;
		if (k == 2)
			break;
	}
	return i;
}

static float	fpa_snowheld[FPA_SNOW_POINTS];	// how high it stood on the nearest ring a few frames ago, untrodden
static float	fpa_snowground[FPA_SNOW_POINTS];	// and what it lay on
static float	fpa_snowheldat[3];				// that ring; 0 units a quad while nothing is known
static double	fpa_snowasked = -10.0;			// when anyone last wanted to know

static void FPA_SnowTold (void)
{
	static GLuint	back;
	static float	(*answers)[4], at[GL_FRAMES_IN_FLIGHT][3];
	const GLsizeiptr	size = FPA_SNOW_POINTS * 16;
	const GLbitfield	flags = GL_MAP_READ_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
	int				i, slot = gl_frameserial % GL_FRAMES_IN_FLIGHT;

	if (realtime - fpa_snowasked > 1.0 || !gl_buffer_storage_able)
	{
		memset (at, 0, sizeof (at));
		fpa_snowheldat[2] = 0.f;
		return;
	}
	if (!back)
	{
		GL_GenBuffersFunc (1, &back);
		GL_BindBufferFunc (GL_COPY_WRITE_BUFFER, back);
		GL_BufferStorageFunc (GL_COPY_WRITE_BUFFER, size * GL_FRAMES_IN_FLIGHT, NULL, flags | GL_CLIENT_STORAGE_BIT);
		answers = (float (*)[4]) GL_MapBufferRangeFunc (GL_COPY_WRITE_BUFFER, 0, size * GL_FRAMES_IN_FLIGHT, flags);
		if (!answers)
			Sys_Error ("FPA_SnowTold: no room for the answers");
	}
	if (at[slot][2] > 0.f)
	{
		for (i = 0; i < FPA_SNOW_POINTS; i++)
		{
			fpa_snowground[i] = answers[slot * FPA_SNOW_POINTS + i][0];
			fpa_snowheld[i] = answers[slot * FPA_SNOW_POINTS + i][1];
		}
		VectorCopy (at[slot], fpa_snowheldat);
	}
	GL_MemoryBarrierFunc (GL_BUFFER_UPDATE_BARRIER_BIT);
	GL_BindBufferFunc (GL_COPY_READ_BUFFER, fpa_snowshape);
	GL_BindBufferFunc (GL_COPY_WRITE_BUFFER, back);
	GL_CopyBufferSubDataFunc (GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, 0, slot * size, size);
	VectorCopy (fpa_snowrings[0], at[slot]);
}

// A ring is worked out anew when the eye has moved it on, and one each frame by turns, for what
// changes slowly: the snow's depth, the wind, the ground dug, the grid (at once when that moves on)
static void FPA_ShapeSnow (float depth)
{
	static int		drawn = -2;
	static GLuint	field;
	float			posts[64 * 4];	// the props' posts, for their drifts
	float			a = DEG2RAD (fpa_driftfrom.value);
	int				i, k, n, rings;
	qboolean		all = drawn < r_framecount - 1 || field != fpa_snowtexture, moved[FPA_SNOW_RINGS];

	drawn = r_framecount;
	field = fpa_snowtexture;
	if (!fpa_snowshape)
		fpa_snowshape = GL_CreateBuffer (GL_SHADER_STORAGE_BUFFER, GL_DYNAMIC_COPY, "fpa snow shape", FPA_SNOW_RINGS * FPA_SNOW_POINTS * 16, NULL);
	for (i = 0; i < FPA_SNOW_RINGS; i++)
	{
		float	s = FPA_SNOW_QUAD * (1 << i);
		moved[i] = all || i == r_framecount % FPA_SNOW_RINGS;
		for (k = 0; k < 2; k++)
		{
			float	at = floorf (r_refdef.vieworg[k] / (s * 2.f)) * s * 2.f - FPA_SNOW_QUADS / 2 * s;
			moved[i] |= at != fpa_snowrings[i][k];
			fpa_snowrings[i][k] = at;
		}
		fpa_snowrings[i][2] = s;
	}
	rings = FPA_SnowRings ();
	GL_BeginGroup ("fpa snow shape");
	GL_UseProgram (glprogs.fpa_snowshape);
	GL_BindNative (GL_TEXTURE8, GL_TEXTURE_2D, fpa_snowtexture);
	GL_BindBufferRange (GL_SHADER_STORAGE_BUFFER, 3, fpa_snowshape, 0, FPA_SNOW_RINGS * FPA_SNOW_POINTS * 16);
	GL_Uniform4fFunc (0, sin (a), cos (a), CLAMP (0.f, fpa_driftstrength.value, 100.f) / 100.f, depth);
	n = FPA_SnowPosts (r_refdef.vieworg, 640.f, posts, 64);
	if (n)
		GL_Uniform4fvFunc (2, n, posts);
	for (i = 0; i < rings; i++)
		if (moved[i])
		{
			GL_Uniform4fFunc (1, (float) FPA_SNOW_QUADS, (float) i, (float) n, (float) FPA_SNOW_RINGS);
			GL_Uniform4fvFunc (66, 1, fpa_snowrings[i]);
			GL_DispatchComputeFunc (FPA_SNOW_QUADS / 8 + 1, FPA_SNOW_QUADS / 8 + 1, 1);
		}
	GL_MemoryBarrierFunc (GL_SHADER_STORAGE_BARRIER_BIT);
	FPA_SnowTold ();
	GL_EndGroup ();
}

/*
=============
FPA_SnowOver, FPA_SnowTake, FPA_SnowLay

The snow as a layer one can dig. How high it stands is worked out on the card; while anyone here
asks, the nearest ring is copied back each frame, to be read once the card is done with it. What
is taken goes into how trodden the snow is there, cell by cell, down to the bare ground; what is laid fills
that again, and what is over raises the snow itself (fpa_land.snow, which the shape takes in).
=============
*/
static float FPA_SnowFell (float x, float y)	// untrodden
{
	float	s = fpa_snowrings[0][2], u = 0.f, w = 0.f, h = 0.f;
	int		i, a, b;

	fpa_snowasked = realtime;
	if (fpa_snowheldat[2] > 0.f)
	{
		u = (x - fpa_snowheldat[0]) / s;
		w = (y - fpa_snowheldat[1]) / s;
	}
	a = (int) floorf (u);
	b = (int) floorf (w);
	if (fpa_snowheldat[2] <= 0.f || a < 0 || b < 0 || a >= FPA_SNOW_QUADS || b >= FPA_SNOW_QUADS)
		return fpa_snowdepth.value >= 8.f ? fpa_snowdepth.value * 0.28f : 0.f;		// not known yet: as it lies in the open
	u -= a;
	w -= b;
	for (i = 0; i < 4; i++)
		h += q_max (fpa_snowheld[(b + (i >> 1)) * (FPA_SNOW_QUADS + 1) + a + (i & 1)], 0.f) * (i & 1 ? u : 1.f - u) * (i >> 1 ? w : 1.f - w);
	return h;
}

// what the snow lies on there: the land, or a bridge over it
float FPA_SnowBase (float x, float y)
{
	int		a, b;
	float	z = FPA_LandZ (x, y);

	if (z == FPA_NO_LAND || fpa_snowheldat[2] <= 0.f || !fpa_treadsnow)
		return z;
	a = (int) floorf ((x - fpa_snowheldat[0]) / fpa_snowheldat[2] + 0.5f);
	b = (int) floorf ((y - fpa_snowheldat[1]) / fpa_snowheldat[2] + 0.5f);
	if (a < 0 || b < 0 || a > FPA_SNOW_QUADS || b > FPA_SNOW_QUADS || fpa_snowheld[b * (FPA_SNOW_QUADS + 1) + a] <= 0.f || fpa_snowground[b * (FPA_SNOW_QUADS + 1) + a] < z + 3.f)
		return z;
	return fpa_snowground[b * (FPA_SNOW_QUADS + 1) + a];
}

static byte *FPA_TreadAt (float x, float y)
{
	int		i = (int) floorf ((x - fpa_gridorigin[0]) / fpa_treadunit), k = (int) floorf ((y - fpa_gridorigin[1]) / fpa_treadunit);
	return fpa_tread && fpa_treadsnow && i >= 0 && k >= 0 && i < fpa_treadw && k < fpa_treadh ? &fpa_tread[(k * fpa_treadw + i) * 2] : NULL;
}

float FPA_SnowOver (float x, float y)
{
	float	t = 0.f;
	int		i;

	if (!fpa_land.on || !fpa_treadsnow || !r_framedata.fpasun[3])
		return 0.f;
	for (i = 0; i < 4; i++)		// as fpa_snow_vertex_shader
	{
		const byte	*b = FPA_TreadAt (x + (i & 1) * 6.f - 3.f, y + (i >> 1) * 6.f - 3.f);
		t += b ? *b / 1020.f : 0.f;
	}
	return FPA_SnowFell (x, y) * (1.f - t);
}

static void FPA_SnowTouched (float x, float y, float r)
{
	int		box[4], k;

	for (k = 0; k < 4; k++)
		box[k] = CLAMP (0, (int) (((k & 1 ? y : x) + (k < 2 ? -r : r) - fpa_gridorigin[k & 1]) / fpa_treadunit) + (k < 2 ? 0 : 1), k & 1 ? fpa_treadh : fpa_treadw);
	if (box[2] <= box[0] || box[3] <= box[1])
		return;
	FPA_TreadGrow (fpa_treaddirty, box[0], box[1], box[2], box[3]);
	FPA_TreadGrow (fpa_treadused, box[0], box[1], box[2], box[3]);
}

float FPA_SnowTake (float x, float y, float r, float deep)
{
	float	dx, dy, vol = 0.f, unit = fpa_treadunit;

	if (!fpa_land.on || !fpa_treadsnow)
		return 0.f;
	for (dy = -r; dy <= r; dy += unit)
		for (dx = -r; dx <= r; dx += unit)
		{
			byte	*t = FPA_TreadAt (x + dx, y + dy);
			float	d = 1.f - sqrtf (dx * dx + dy * dy) / r, h, fell;
			if (!t || d <= 0.f)
				continue;
			fell = FPA_SnowFell (x + dx, y + dy);
			h = fell * (1.f - *t / 255.f);
			d = q_min (h, deep * q_min (1.f, 1.7f * d));
			if (h - d < 0.5f)
				d = h;
			vol += d * unit * unit;
			*t = fell > 0.1f ? (byte) CLAMP (*t, (int) (255.f * (1.f - (h - d) / fell) + 0.5f), 255) : 255;
		}
	FPA_SnowTouched (x, y, r);
	return vol;
}

void FPA_SnowLay (float x, float y, float vol)
{
	float	r = q_max (14.f, 1.57f * cbrtf (vol)), deep = 3.f * vol / ((float) M_PI * r * r), dx, dy, unit = fpa_treadunit;
	int		i, k, m, pass, x0, x1, y0, y1;

	if (!fpa_land.on || !fpa_treadsnow)
		return;
	for (dy = -r; dy <= r; dy += unit)
		for (dx = -r; dx <= r; dx += unit)
		{
			byte	*t = FPA_TreadAt (x + dx, y + dy);
			float	d = deep * (1.f - sqrtf (dx * dx + dy * dy) / r), h, fell, u, w;
			if (!t || d <= 0.f)
				continue;
			fell = FPA_SnowFell (x + dx, y + dy);
			h = fell * (1.f - *t / 255.f) + d;
			*t = fell > 0.3f ? (byte) CLAMP (0, (int) (255.f * (1.f - h / fell) + 0.5f), 255) : 0;
			if ((h -= fell) <= 0.f)
				continue;
			u = (x + dx - fpa_land.org[0]) / FPA_LAND_CELL;
			w = (y + dy - fpa_land.org[1]) / FPA_LAND_CELL;
			if (u < 0.f || w < 0.f || u >= fpa_land.w || w >= fpa_land.h)
				continue;
			for (i = 0; i < 4; i++)
				fpa_land.snow[((int) w + (i >> 1)) * (fpa_land.w + 1) + (int) u + (i & 1)] += h * unit * unit / (FPA_LAND_CELL * FPA_LAND_CELL)
					* (i & 1 ? u - floorf (u) : 1.f - u + floorf (u)) * (i >> 1 ? w - floorf (w) : 1.f - w + floorf (w));
		}
	// what stands too steep slides, as much coming down as goes
	x0 = q_max ((int) ((x - fpa_land.org[0]) / FPA_LAND_CELL) - 6, 0); x1 = q_min (x0 + 12, fpa_land.w);
	y0 = q_max ((int) ((y - fpa_land.org[1]) / FPA_LAND_CELL) - 6, 0); y1 = q_min (y0 + 12, fpa_land.h);
	for (pass = 0; pass < 16; pass++)
		for (k = y0; k <= y1; k++)
			for (i = x0; i <= x1; i++)
				for (m = 0; m < 4; m++)
				{
					static const signed char	to[4][2] = {{1, 0}, {0, 1}, {1, 1}, {-1, 1}};
					float	*a = &fpa_land.snow[k * (fpa_land.w + 1) + i], *b, over;
					if (i + to[m][0] > x1 || i + to[m][0] < x0 || k + to[m][1] > y1)
						continue;
					b = a + to[m][1] * (fpa_land.w + 1) + to[m][0];
					over = fabsf (*a - *b) - (m > 1 ? 1.414f : 1.f) * 5.f;		// 32 degrees
					if (over <= 0.05f)
						continue;
					over *= *a > *b ? 0.4f : -0.4f;
					*a -= over;
					*b += over;
				}
	FPA_SnowTouched (x, y, r);
}

void FPA_DrawSnow (int pass)
{
	static int		found, shaped;	// the frames its spots were, and its shape
	static GLuint	indexes[2];	// a whole ring; one without what the ring inside it covers
	static int		count[2];
	float	depth = r_framedata.fpaclouds[3];
	int		i, k, x, y, b, rings;

	if (!r_framedata.fpasun[3] || depth < 1.f || !glprogs.fpa_snow[0] || !r_framedata.fpagridsize[3] || !fpa_snowtexture)
		return;
	if (!indexes[0])
	{
		unsigned short	*ix = (unsigned short *) malloc (FPA_SNOW_QUADS * FPA_SNOW_QUADS * 6 * sizeof (*ix));
		for (k = 0; k < 2; k++)
		{	// in strips 16 wide, so the card still has the row before at hand
			for (b = 0, i = 0; b < FPA_SNOW_QUADS; b += 16)
				for (y = 0; y < FPA_SNOW_QUADS; y++)
					for (x = b; x < b + 16; x++)
					{
						int		v = y * (FPA_SNOW_QUADS + 1) + x, w = v + FPA_SNOW_QUADS + 1;
						if (k && q_min (x, y) > FPA_SNOW_QUADS / 4 && q_max (x, y) < FPA_SNOW_QUADS * 3 / 4)
							continue;	// (the ring inside may lie a quad farther on)
						ix[i++] = v; ix[i++] = w; ix[i++] = v + 1;
						ix[i++] = w; ix[i++] = w + 1; ix[i++] = v + 1;
					}
			count[k] = i;
			indexes[k] = GL_CreateBuffer (GL_ELEMENT_ARRAY_BUFFER, GL_STATIC_DRAW, "fpa snow", i * sizeof (*ix), ix);
		}
		free (ix);
	}
	if (shaped != r_framecount)
		FPA_ShapeSnow (depth);
	shaped = r_framecount;
	if (pass == 1)
		found = r_framecount;
	GL_BeginGroup (pass == 0 ? "fpa snow depth" : pass == 1 ? "fpa snow finds spots" : "fpa snow");
	GL_UseProgram (glprogs.fpa_snow[pass == 0 ? 3 : pass == 1 ? 2 : found == r_framecount ? 1 : 0]);
	if (pass > 0 && found == r_framecount)
		FPA_BindSpots ();
	GL_BindNative (GL_TEXTURE3, GL_TEXTURE_3D, fpa_gridtexture);
	GL_BindNative (GL_TEXTURE6, GL_TEXTURE_2D, fpa_treadtexture);
	GL_BindNative (GL_TEXTURE8, GL_TEXTURE_2D, fpa_snowtexture);
	if (fpa_probetexture)
		GL_BindNative (GL_TEXTURE4, GL_TEXTURE_3D, fpa_probetexture);
	GL_SetState (GLS_BLEND_OPAQUE | GLS_CULL_NONE | GLS_ATTRIBS (0) | (pass ? GLS_NO_ZWRITE : 0));
	GL_BindBufferRange (GL_SHADER_STORAGE_BUFFER, 3, fpa_snowshape, 0, FPA_SNOW_RINGS * FPA_SNOW_POINTS * 16);
	GL_Uniform4fvFunc (1, FPA_SNOW_RINGS, fpa_snowrings[0]);
	for (i = 0, rings = FPA_SnowRings (); i < rings; i++)
	{
		GL_Uniform4fFunc (0, (float) FPA_SNOW_QUADS, (float) i, 0.f, 0.f);
		GL_BindBuffer (GL_ELEMENT_ARRAY_BUFFER, indexes[i > 0]);
		glDrawElements (GL_TRIANGLES, count[i > 0], GL_UNSIGNED_SHORT, NULL);
	}
	GL_EndGroup ();
}

/*
=============
FPA_DrawGrass

Standing grass (DESIGN.md "Standing grass"): every blade is made on the card from its number
(gl_shaders.h fpa_grass_vertex_shader). Here only the squares of ground in view are picked,
nearest first, each with fewer blades the farther off it is. Its light is kept by the
column of the grid (FPA_LightClock); where a lamp or a torch reaches it is added up every frame.
=============
*/
#define FPA_GRASS_BLADES	1400	// a square, at its fullest
#define FPA_GRASS_BLOCK		4		// so many squares each way are asked for together (FPA_Seen)
#define FPA_GRASS_FULL		200.f	// units: how near
#define FPA_GRASS_REACH		2400.f
#define FPA_MEADOW_REACH	5600.f	// 200 m, with what stands past the light's window (fpa_meadow.c)
#define FPA_GRASS_COARSE	500.f	// past here a blade is one triangle

typedef struct { float at[2], dist; } fpa_grasssquare_t;

static int FPA_GrassNearer (const void *a, const void *b)
{
	float d = ((const fpa_grasssquare_t *) a)->dist - ((const fpa_grasssquare_t *) b)->dist;
	return d < 0.f ? -1 : d > 0.f;
}

// the columns x0..x1, y0..y1: all looked at again, or only the lights they are known to see added up
static void FPA_LightColumns (int x0, int y0, int x1, int y1, qboolean again)
{
	x0 = q_max (x0, 0); y0 = q_max (y0, 0);
	x1 = q_min (x1, fpa_gridsize[0] - 1); y1 = q_min (y1, fpa_gridsize[1] - 1);
	if (x1 < x0 || y1 < y0)
		return;
	GL_Uniform4fFunc (0, (float) x0, (float) y0, 1.f, again ? 1.f : 0.f);
	GL_DispatchComputeFunc ((x1 - x0 + 8) / 8, (y1 - y0 + 8) / 8, 1);
}

static void FPA_LightGrassUse (void)
{
	GL_UseProgram (glprogs.fpa_grasslight);
	GL_BindImageTextureFunc (6, fpa_grasslight, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA16F);
	GL_BindImageTextureFunc (5, fpa_grasskept, 0, GL_FALSE, 0, GL_READ_WRITE, GL_RGBA32UI);
}

static void FPA_LightGrass (void)
{
	static double	due;
	static int		at, numwas;
	static float	was[MAX_DLIGHTS][3];	// where last frame's lights reached: one gone or moved on leaves no light behind
	float			now[MAX_DLIGHTS][3];
	int				i, k, n, rows = (fpa_gridsize[1] + 31) / 32;

	FPA_LightGrassUse ();
	if (fpa_grassdark)
		FPA_LightColumns (0, 0, fpa_gridsize[0] - 1, fpa_gridsize[1] - 1, true);
	else
	{	// a sixteenth of the columns in a strip across the map, and the next
		due += FPA_LightShare (2) * 16 * rows;
		n = (int) due;
		due -= n;
		if (n)
		{	// One layer per strip. Smaller groups let more of the long sky rays run together.
			GL_UseProgram (glprogs.fpa_grassstrips);
			GL_Uniform4fFunc (0, (float) (at % (16 * rows)), (float) (32 * rows), 4.f, 1.f);
			GL_DispatchComputeFunc ((fpa_gridsize[0] + 31) / 32, 4, n);
			GL_UseProgram (glprogs.fpa_grasslight);
			at += n;
		}
	}
	fpa_grassdark = false;
	if (fpa_dugrest > 0 && --fpa_dugrest % 15 == 0)
	{
		FPA_LightColumns ((int) floorf ((fpa_dugrestat[0] - fpa_gridorigin[0]) / FPA_GRID_CELL), (int) floorf ((fpa_dugrestat[1] - fpa_gridorigin[1]) / FPA_GRID_CELL),
			(int) floorf ((fpa_dugrestat[2] - fpa_gridorigin[0]) / FPA_GRID_CELL), (int) floorf ((fpa_dugrestat[3] - fpa_gridorigin[1]) / FPA_GRID_CELL), true);
		if (!fpa_dugrest)
			memset (fpa_dugrestat, 0, sizeof (fpa_dugrestat));
	}
	// what flickers or moves, every frame, by what each column is known to see
	n = q_min ((int) r_framedata.numlights, MAX_DLIGHTS);
	for (i = 0; i < n; i++)
	{
		now[i][0] = r_lightbuffer.lights[i].pos[0];
		now[i][1] = r_lightbuffer.lights[i].pos[1];
		now[i][2] = r_lightbuffer.lights[i].radius;
	}
	if (n + numwas)
		GL_MemoryBarrierFunc (GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
	for (i = 0; i < n + numwas; i++)
	{
		const float	*l = i < n ? now[i] : was[i - n], *g = fpa_gridorigin;
		if (i >= n)
		{
			for (k = 0; k < n && (fabsf (l[0] - now[k][0]) + l[2] > now[k][2] || fabsf (l[1] - now[k][1]) + l[2] > now[k][2]); k++)
				;
			if (k < n)
				continue;
		}
		FPA_LightColumns ((int) floorf ((l[0] - l[2] - g[0]) / FPA_GRID_CELL), (int) floorf ((l[1] - l[2] - g[1]) / FPA_GRID_CELL),
			(int) floorf ((l[0] + l[2] - g[0]) / FPA_GRID_CELL), (int) floorf ((l[1] + l[2] - g[1]) / FPA_GRID_CELL), false);
	}
	memcpy (was, now, sizeof (was));
	numwas = n;
}

// the gusts that sway it (FPA_DrawGrass): how far they have gone, how hard it blows 0-1
static float	fpa_blown[2], fpa_blows;

static void FPA_Gusts (void)
{
	static double	then;
	int				i;

	// they travel with the wind; their place runs on, so a turning wind makes no jump
	if (cl.time > then && cl.time - then < 1.0)
		for (i = 0; i < 2; i++)
			fpa_blown[i] += (float) (cl.time - then) * r_framedata.fpaweather[1 + i];
	then = cl.time;
	fpa_blows = q_min (sqrt (r_framedata.fpaweather[1] * r_framedata.fpaweather[1] + r_framedata.fpaweather[2] * r_framedata.fpaweather[2]) / 260.f, 1.f);
}

/*
=============
FPA_Seen

What is hidden isn't drawn (user, 2026-12-25: "if it's not seen at the sec, it's not rendered or
something like that"). Each thing in view has its box tried against what is already drawn (walls,
land, trees, grass), and the card's answer, a few frames old, says whether to draw it now. What
wasn't in view a moment ago is drawn till the answer comes, and the boxes are a little large, more
so as you move, so what comes out from behind a wall is there in time.

The boxes write what is seen into a buffer of our own, copied out and read once its frame is done
(GL_AcquireFrameResources waits for that anyway). Not occlusion queries: AMD's driver at times
never answered one, and the game hung there (chat 79).
=============
*/
#define FPA_SEEN_ROOM	16.f	// units: how much larger the box is
#define FPA_SEEN_MOST	8192	// asked of in one frame

typedef struct
{
	vec3_t		lo, hi;
	int			frame, since;		// last in view; without a break from
	qboolean	hidden, draw, ask;
} fpaseen_t;

static struct { fpaseen_t *at; int n; } fpa_seen[FPA_SEEN_SETS];
static struct { int n, frame; struct { int set, i; } of[FPA_SEEN_MOST]; } fpa_asked[GL_FRAMES_IN_FLIGHT];
static cvar_t	fpa_hide = {"fpa_hide", "1", CVAR_NONE};	// leave out what is hidden (0 for comparing)

// the numbers they are asked by mean other things now
static void FPA_SeenForget (void)
{
	int		set;

	for (set = 0; set < FPA_SEEN_SETS; set++)
		memset (fpa_seen[set].at, 0, fpa_seen[set].n * sizeof (fpaseen_t));
	for (set = 0; set < GL_FRAMES_IN_FLIGHT; set++)
		fpa_asked[set].n = 0;
}

qboolean FPA_Seen (int set, int i, const vec3_t lo, const vec3_t hi)
{
	static vec3_t	was;
	static float	moved;		// while an answer is on its way
	static int		frame;
	fpaseen_t	*s;
	int			k;
	float		room, dist = 0.f;
	qboolean	in = true;

	if (!fpa_hide.value || !glprogs.fpa_box || !gl_buffer_storage_able || !FPA_SpotsOn ())
		return true;
	if (frame != r_framecount)
	{
		vec3_t	d;
		VectorSubtract (r_refdef.vieworg, was, d);
		VectorCopy (r_refdef.vieworg, was);
		moved = (GL_FRAMES_IN_FLIGHT + 1) * VectorLength (d);
		frame = r_framecount;
		if (VectorLength (d) > 128.f)	// a leap (Phase Door): what was hidden from there says nothing here
			FPA_SeenForget ();
	}
	if (i >= fpa_seen[set].n)
	{
		k = q_max (i + 1, fpa_seen[set].n * 2);
		fpa_seen[set].at = (fpaseen_t *) realloc (fpa_seen[set].at, k * sizeof (fpaseen_t));
		memset (fpa_seen[set].at + fpa_seen[set].n, 0, (k - fpa_seen[set].n) * sizeof (fpaseen_t));
		fpa_seen[set].n = k;
	}
	s = &fpa_seen[set].at[i];
	if (s->frame == r_framecount)
		return s->draw;		// the same all through the frame
	// the farther behind what hides it, the faster it comes out as you walk
	for (k = 0; k < 3; k++)
		dist = q_max (dist, fabsf ((lo[k] + hi[k]) * 0.5f - r_refdef.vieworg[k]));
	room = FPA_SEEN_ROOM + q_min (moved * dist / 128.f, 512.f);
	for (k = 0; k < 3; k++)
	{
		s->lo[k] = lo[k] - room;
		s->hi[k] = hi[k] + room;
		in &= r_refdef.vieworg[k] > s->lo[k] - 8.f && r_refdef.vieworg[k] < s->hi[k] + 8.f;
	}
	if (in || r_framecount - s->frame > 1)
	{
		s->hidden = false;
		s->since = r_framecount;
	}
	// what is seen is asked about again now and then, what is hidden each frame
	s->ask = !in && (s->hidden || (r_framecount + i) % 4 == 0 || s->since == r_framecount);
	s->frame = r_framecount;
	return s->draw = !s->hidden;
}

void FPA_AskSeen (void)
{
	static float	(*box)[2][4];
	static GLuint	seen, back;
	static GLuint	*answers;
	static unsigned	serial = ~0u;
	const GLsizeiptr	size = FPA_SEEN_MOST * sizeof (GLuint);
	const GLuint	none = 0;
	int				set, i, k, n = 0, slot = gl_frameserial % GL_FRAMES_IN_FLIGHT;
	GLuint			buf;
	GLbyte			*ofs;

	if (!gl_buffer_storage_able || !glprogs.fpa_box || serial == gl_frameserial)
		return;		// (a second view in one frame asks nothing)
	serial = gl_frameserial;
	if (!seen)
	{
		const GLbitfield	flags = GL_MAP_READ_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
		box = (float (*)[2][4]) malloc (FPA_SEEN_MOST * sizeof (*box));
		seen = GL_CreateBuffer (GL_SHADER_STORAGE_BUFFER, GL_DYNAMIC_COPY, "fpa what is seen", size, NULL);
		GL_GenBuffersFunc (1, &back);
		GL_BindBufferFunc (GL_COPY_WRITE_BUFFER, back);
		GL_BufferStorageFunc (GL_COPY_WRITE_BUFFER, size * GL_FRAMES_IN_FLIGHT, NULL, flags | GL_CLIENT_STORAGE_BIT);
		answers = (GLuint *) GL_MapBufferRangeFunc (GL_COPY_WRITE_BUFFER, 0, size * GL_FRAMES_IN_FLIGHT, flags);
		if (!answers)
			Sys_Error ("FPA_AskSeen: no room for the answers");
	}

	// what the frame that last had this place saw
	for (k = 0; k < fpa_asked[slot].n; k++)
	{
		fpaseen_t	*s = &fpa_seen[fpa_asked[slot].of[k].set].at[fpa_asked[slot].of[k].i];
		if (s->since <= fpa_asked[slot].frame)
			s->hidden = !answers[slot * FPA_SEEN_MOST + k];
	}

	for (set = 0; set < FPA_SEEN_SETS; set++)
		for (i = 0; i < fpa_seen[set].n; i++)
		{
			fpaseen_t	*s = &fpa_seen[set].at[i];
			if (s->frame != r_framecount || !s->ask || R_CullBox (s->lo, s->hi))
				continue;
			s->ask = false;
			if (n == FPA_SEEN_MOST)
			{
				s->hidden = false;
				continue;
			}
			VectorCopy (s->lo, box[n][0]);
			VectorCopy (s->hi, box[n][1]);
			fpa_asked[slot].of[n].set = set;
			fpa_asked[slot].of[n++].i = i;
		}
	fpa_asked[slot].n = n;
	fpa_asked[slot].frame = r_framecount;
	if (!n)
		return;

	GL_BeginGroup ("fpa what is hidden");
	GL_BindBuffer (GL_SHADER_STORAGE_BUFFER, seen);
	GL_ClearBufferSubDataFunc (GL_SHADER_STORAGE_BUFFER, GL_R32UI, 0, n * sizeof (GLuint), GL_RED_INTEGER, GL_UNSIGNED_INT, &none);
	GL_UseProgram (glprogs.fpa_box);
	GL_SetState (GLS_BLEND_OPAQUE | GLS_NO_ZWRITE | GLS_CULL_NONE | GLS_ATTRIBS (0));
	GL_Upload (GL_SHADER_STORAGE_BUFFER, box, n * sizeof (*box), &buf, &ofs);
	GL_BindBufferRange (GL_SHADER_STORAGE_BUFFER, 2, buf, (GLintptr) ofs, n * sizeof (*box));
	GL_BindBufferRange (GL_SHADER_STORAGE_BUFFER, 3, seen, 0, size);
	GL_DrawArraysInstancedFunc (GL_TRIANGLES, 0, 36, n);
	GL_MemoryBarrierFunc (GL_BUFFER_UPDATE_BARRIER_BIT);
	GL_BindBufferFunc (GL_COPY_READ_BUFFER, seen);
	GL_BindBufferFunc (GL_COPY_WRITE_BUFFER, back);
	GL_CopyBufferSubDataFunc (GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, 0, slot * size, n * sizeof (GLuint));
	GL_EndGroup ();
}

/*
=============
FPA_DrawStraw

A roof of our own grass, dried to straw (DESIGN.md "The straw roof, as built"): the map's
script lays squares over the thatch (game/tools/make_farmhouse.py lay_straw, maps/<name>.straw)
and every straw is made on the card from its square and its number (gl_shaders.h
fpa_straw_vertex_shader). Each corner of a square keeps how much straw is there still.
=============
*/
#define FPA_STRAW_THICK		2.0f	// straws to a square unit
#define FPA_STRAW_FULL		150.f	// units: how near they are all drawn
#define FPA_STRAW_COARSE	350.f	// past here a straw is two triangles
#define FPA_STRAW_MOST		512		// a square

static struct
{
	int		corners, squares;
	float	(*corner)[8];			// where, how much straw 0-1; which way it faces, how loose an edge 0-1
	int		(*square)[4];
	float	(*mid)[8];				// a square's middle and how far it reaches, which way it faces, how large
	GLuint	cornerbuf, lightbuf, keptbuf;	// keptbuf: what each corner is known to see (gl_shaders.h FPA_KEPT_FUNCS)
	vec3_t	lo, hi;
	int			drawn;				// the frame
	qboolean	lit, flickers;
	double	due;					// groups of 64 corners to be looked at again; the next
	int		at;
} fpa_straw;

static void FPA_StrawLoad (const char *mapname)
{
	char	name[MAX_QPATH];
	byte	*file;
	int		i, j, k, n[2];

	free (fpa_straw.corner);
	free (fpa_straw.square);
	free (fpa_straw.mid);
	if (fpa_straw.cornerbuf)
	{
		GL_DeleteBuffer (fpa_straw.cornerbuf);
		GL_DeleteBuffer (fpa_straw.lightbuf);
		GL_DeleteBuffer (fpa_straw.keptbuf);
	}
	memset (&fpa_straw, 0, sizeof (fpa_straw));
	COM_StripExtension (mapname, name, sizeof (name));
	COM_AddExtension (name, ".straw", sizeof (name));
	file = COM_LoadMallocFile (name, NULL);
	if (!file)
		return;
	memcpy (n, file + 4, 8);
	if (memcmp (file, "FPS1", 4) || n[0] < 4 || n[1] < 1 || n[0] > 65536 || n[1] > 65536 || com_filesize < 12 + n[0] * 32 + n[1] * 16)
	{
		Con_Warning ("%s is no straw\n", name);
		free (file);
		return;
	}
	fpa_straw.corners = n[0];
	fpa_straw.squares = n[1];
	fpa_straw.corner = (float (*)[8]) malloc (n[0] * sizeof (*fpa_straw.corner));
	fpa_straw.square = (int (*)[4]) malloc (n[1] * sizeof (*fpa_straw.square));
	fpa_straw.mid = (float (*)[8]) malloc (n[1] * sizeof (*fpa_straw.mid));
	memcpy (fpa_straw.corner, file + 12, n[0] * 32);
	memcpy (fpa_straw.square, file + 12 + n[0] * 32, n[1] * 16);
	free (file);
	for (i = 0; i < n[0]; i++)
		for (k = 0; k < 3; k++)
		{
			fpa_straw.lo[k] = q_min (i ? fpa_straw.lo[k] : 1e6f, fpa_straw.corner[i][k]);
			fpa_straw.hi[k] = q_max (i ? fpa_straw.hi[k] : -1e6f, fpa_straw.corner[i][k]);
		}
	for (i = 0; i < n[1]; i++)
	{
		float	*m = fpa_straw.mid[i], *c[4];
		vec3_t	a, b, x;
		for (j = 0; j < 4; j++)
			c[j] = fpa_straw.corner[CLAMP (0, fpa_straw.square[i][j], n[0] - 1)];
		for (k = 0; k < 3; k++)
		{
			m[k] = (c[0][k] + c[1][k] + c[2][k] + c[3][k]) / 4.f;
			m[4 + k] = c[0][4 + k] + c[1][4 + k] + c[2][4 + k] + c[3][4 + k];
			a[k] = c[3][k] - c[0][k];
			b[k] = c[2][k] - c[1][k];
		}
		VectorNormalize (&m[4]);
		CrossProduct (a, b, x);
		m[7] = VectorLength (x) / 2.f;
		m[3] = q_max (VectorLength (a), VectorLength (b)) / 2.f + 12.f;
	}
	fpa_straw.cornerbuf = GL_CreateBuffer (GL_SHADER_STORAGE_BUFFER, GL_STATIC_DRAW, "fpa straw corners", n[0] * sizeof (*fpa_straw.corner), fpa_straw.corner);
	fpa_straw.lightbuf = GL_CreateBuffer (GL_SHADER_STORAGE_BUFFER, GL_DYNAMIC_COPY, "fpa straw light", n[0] * 16, NULL);
	fpa_straw.keptbuf = GL_CreateBuffer (GL_SHADER_STORAGE_BUFFER, GL_DYNAMIC_COPY, "fpa what the straw sees", n[0] * 16, NULL);
	Con_DPrintf ("FPA: straw, %d squares\n", n[1]);
}

static float FPA_StrawFull (float d)
{	// what share of them is drawn that far off
	d = q_max (d, 1.f);
	return q_min (1.f, FPA_STRAW_FULL / d) * q_min (1.f, sqrtf (350.f / d));
}

static void FPA_LightStraw (void)
{
	int			i, j, k;
	qboolean	near_;

	GL_BindBufferRange (GL_SHADER_STORAGE_BUFFER, 2, fpa_straw.cornerbuf, 0, fpa_straw.corners * sizeof (*fpa_straw.corner));
	GL_BindBufferRange (GL_SHADER_STORAGE_BUFFER, 3, fpa_straw.lightbuf, 0, fpa_straw.corners * 16);
	GL_BindBufferRange (GL_SHADER_STORAGE_BUFFER, 4, fpa_straw.keptbuf, 0, fpa_straw.corners * 16);
	GL_UseProgram (glprogs.fpa_strawlight);
	// a share of it looked at again (FPA_LightClock); all of it added up where a torch flickers, or did last frame
	k = (fpa_straw.corners + 63) / 64;
	fpa_straw.due += fpa_straw.lit ? FPA_LightShare (3) * k : k;
	for (i = (int) fpa_straw.due, fpa_straw.due -= i; i > 0; i -= j)
	{
		fpa_straw.at %= k;
		j = q_min (i, k - fpa_straw.at);
		GL_Uniform3iFunc (0, fpa_straw.at * 64, 1, 0);
		GL_DispatchComputeFunc (j, 1, 1);
		fpa_straw.at += j;
	}
	fpa_straw.lit = true;
	near_ = r_framedata.fpasuncolor[3] > 0.f;	// a flash
	for (i = 0; i < (int) r_framedata.numlights && !near_; i++)
	{
		const gpulight_t	*l = &r_lightbuffer.lights[i];
		for (j = 0; j < 3 && l->pos[j] + l->radius > fpa_straw.lo[j] && l->pos[j] - l->radius < fpa_straw.hi[j]; j++)
			;
		near_ = j == 3;
	}
	if ((near_ || fpa_straw.flickers) && fpa_straw.drawn == r_framecount)
	{
		GL_MemoryBarrierFunc (GL_SHADER_STORAGE_BARRIER_BIT);
		GL_Uniform3iFunc (0, 0, 0, 0);
		GL_DispatchComputeFunc (k, 1, 1);
	}
	fpa_straw.flickers = near_;
}

void FPA_DrawStraw (void)
{
	static GLuint	indexes[2];
	static int		(*sent)[4], room;
	static float	wet;
	int				i, j, k, n = 0, first[5];
	float			rain = r_framedata.fpaskyhorizon[3] > 0.f, most[4] = {0.f, 0.f, 0.f, 0.f};
	GLuint			buf;
	GLbyte			*ofs;
	static byte		*sort;

	if (!fpa_standgrass.value || !fpa_straw.squares || !r_framedata.fpagridsize[3] || !glprogs.fpa_straw)
		return;
	if (room < fpa_straw.squares)
	{
		room = fpa_straw.squares;
		sent = (int (*)[4]) realloc (sent, room * sizeof (*sent));
		sort = (byte *) realloc (sort, room);
	}
	if (!indexes[0])
		for (k = 0; k < 2; k++)
		{	// four triangles a straw, or two
			static const byte	tri[2][12] = {{0, 1, 2, 2, 1, 3, 2, 3, 4, 4, 3, 5}, {0, 1, 4, 4, 1, 5}};
			int				m = k ? 6 : 12;
			unsigned short	*ix = (unsigned short *) malloc (FPA_STRAW_MOST * m * sizeof (*ix));
			for (i = 0; i < FPA_STRAW_MOST * m; i++)
				ix[i] = (unsigned short) (i / m * 6 + tri[k][i % m]);
			indexes[k] = GL_CreateBuffer (GL_ELEMENT_ARRAY_BUFFER, GL_STATIC_DRAW, "fpa straw", FPA_STRAW_MOST * m * sizeof (*ix), ix);
			free (ix);
		}

	// those in view that face you, near, middling, far and very far together: each group has as
	// many straws a square as the one that needs most
	for (i = 0; i < fpa_straw.squares; i++)
	{
		const float	*m = fpa_straw.mid[i];
		vec3_t		to, lo, hi;
		float		d;
		sort[i] = 255;
		VectorSubtract (r_refdef.vieworg, m, to);
		d = VectorLength (to);
		if (DotProduct (to, &m[4]) < -0.2f * d - m[3])
			continue;
		for (k = 0; k < 3; k++)
		{
			lo[k] = m[k] - m[3];
			hi[k] = m[k] + m[3];
		}
		if (R_CullBox (lo, hi))
			continue;
		j = d < FPA_STRAW_FULL ? 0 : d < FPA_STRAW_COARSE ? 1 : d < 800.f ? 2 : 3;
		sort[i] = (byte) j;
		most[j] = q_max (most[j], m[7] * FPA_StrawFull (d - m[3]));
	}
	for (j = 0; j < 4; j++)
	{
		first[j] = n;
		for (i = 0; i < fpa_straw.squares; i++)
			if (sort[i] == j)
				memcpy (sent[n++], fpa_straw.square[i], sizeof (*sent));
	}
	first[4] = n;
	if (!n)
		return;

	GL_BeginGroup ("fpa straw");
	if (!fpa_straw.lit)
	{	// else FPA_LightKept
		FPA_LightStraw ();
		GL_MemoryBarrierFunc (GL_SHADER_STORAGE_BARRIER_BIT);
	}
	fpa_straw.drawn = r_framecount;
	GL_BindBufferRange (GL_SHADER_STORAGE_BUFFER, 2, fpa_straw.cornerbuf, 0, fpa_straw.corners * sizeof (*fpa_straw.corner));
	GL_BindBufferRange (GL_SHADER_STORAGE_BUFFER, 3, fpa_straw.lightbuf, 0, fpa_straw.corners * 16);
	FPA_WindShelter ();
	wet += CLAMP (-1.f, rain - wet, 1.f) * q_min ((float) host_frametime * (rain ? 0.2f : 0.02f), 1.f);
	GL_UseProgram (glprogs.fpa_straw);
	GL_SetState (GLS_BLEND_OPAQUE | GLS_CULL_NONE | GLS_ATTRIBS (0));
	GL_Upload (GL_SHADER_STORAGE_BUFFER, sent, n * sizeof (*sent), &buf, &ofs);
	GL_BindBufferRange (GL_SHADER_STORAGE_BUFFER, 5, buf, (GLintptr) ofs, n * sizeof (*sent));
	GL_Uniform4fFunc (1, FPA_STRAW_THICK, FPA_STRAW_FULL, 2.f / (r_refdef.vrect.height / r_refdef.scale * fabs (r_matproj[2*4 + 1])), wet);
	for (j = 0; j < 4; j++)
		if (first[j + 1] > first[j])
		{
			GL_BindBuffer (GL_ELEMENT_ARRAY_BUFFER, indexes[j > 1]);
			GL_Uniform4fFunc (0, fpa_blown[0], fpa_blown[1], fpa_blows, (float) first[j]);
			GL_DrawElementsInstancedFunc (GL_TRIANGLES, CLAMP (1, (int) ceil (most[j] * FPA_STRAW_THICK * 1.6f), FPA_STRAW_MOST) * (j > 1 ? 6 : 12), GL_UNSIGNED_SHORT, NULL, first[j + 1] - first[j]);
		}
	GL_EndGroup ();
}

#define FPA_FLOWER_PLANTS	4		// a square, at most (as in the shader)
#define FPA_FLOWER_PIECES	14		// a plant
#define FPA_FLOWER_HEADS	6		// of them, drawn far off: the heads come first
static cvar_t	fpa_flowernear = {"fpa_flowernear", "100000", CVAR_NONE};	// testing: 420 as before, whole plants no farther than this
#define FPA_FLOWER_REACH	2400.f	// units

// The wildflowers' pictures and what each kind is put together from (game/tools/make_flowers.py)
static GLuint	fpa_flowersheet, fpa_flowerkinds;
static float	fpa_flowertable[FPA_FLOWERS][2 + FPA_FLOWER_PIECES * 2][4];
static int		fpa_flowerpieces[2][FPA_FLOWERS];	// near, far

// how many plants stand in a square (as in the shader)
static int FPA_FlowerPlants (unsigned what)
{
	return CLAMP (0, (int) ceil (fpa_flowertable[what & 63][0][1] * (0.35f + 0.65f * (what >> 24) / 255.f)), FPA_FLOWER_PLANTS);
}

static qboolean FPA_LoadFlowers (void)
{
	static qboolean	tried;
	float			*kinds = &fpa_flowertable[0][0][0];
	int				w, h, i, k, used, mark = Hunk_LowMark ();
	enum srcformat	fmt;
	byte			*pic;
	char			*text, *s;

	if (tried)
		return fpa_flowersheet != 0;
	tried = true;
	pic = Image_LoadImage ("gfx/flowers", &w, &h, &fmt);
	text = (char *) COM_LoadMallocFile ("gfx/flowers.txt", NULL);
	if (pic && text)
	{
		for (i = 0, s = text; i < (int) (sizeof (fpa_flowertable) / 4) && sscanf (s, "%f%n", &kinds[i], &used) == 1; i++)
			s += used;
		if (i < (int) (sizeof (fpa_flowertable) / 4))
			Con_Warning ("gfx/flowers.txt: %d numbers, %d expected\n", i, (int) (sizeof (fpa_flowertable) / 4));
		else
		{
			for (i = 0; i < FPA_FLOWERS; i++)
				for (k = 0; k < FPA_FLOWER_PIECES && fpa_flowertable[i][2 + k * 2][0]; k++)
				{
					fpa_flowerpieces[0][i] = k + 1;
					fpa_flowerpieces[1][i] = q_min (k + 1, FPA_FLOWER_HEADS);
				}
			fpa_flowerkinds = GL_CreateBuffer (GL_SHADER_STORAGE_BUFFER, GL_STATIC_DRAW, "fpa flower kinds", sizeof (fpa_flowertable), kinds);
			glGenTextures (1, &fpa_flowersheet);
			GL_BindNative (GL_TEXTURE7, GL_TEXTURE_2D, fpa_flowersheet);
			GL_ObjectLabelFunc (GL_TEXTURE, fpa_flowersheet, -1, "fpa flowers");
			glTexImage2D (GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, pic);
			glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 4);
			GL_GenerateMipmapFunc (GL_TEXTURE_2D);
			glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
			glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
		}
	}
	free (text);
	Hunk_FreeToLowMark (mark);
	return fpa_flowersheet != 0;
}

// after the grass, whose light, snow, tread and gusts they share. Sorted by kind, near and far, and
// one for each plant that is there, so the graphics card works on no empty places
static void FPA_DrawFlowers (float px)
{
	static fpaflowered_t	*sent;
	static byte		*sort;
	static int		room;
	static GLuint	indexes;
	int				i, b, n = 0, first[2 * FPA_FLOWERS + 1], at[2 * FPA_FLOWERS];
	GLuint			buf;
	GLbyte			*ofs;

	if (!fpa_numflowered || !FPA_LoadFlowers ())
		return;
	if (room < fpa_numflowered)
	{
		room = fpa_numflowered;
		sent = (fpaflowered_t *) realloc (sent, room * FPA_FLOWER_PLANTS * sizeof (*sent));
		sort = (byte *) realloc (sort, room);
	}
	if (!indexes)
	{
		unsigned short	ix[FPA_FLOWER_PIECES * 6];
		for (i = 0; i < (int) countof (ix); i++)
			ix[i] = (unsigned short) (i / 6 * 4 + "\0\1\2\2\1\3"[i % 6]);
		indexes = GL_CreateBuffer (GL_ELEMENT_ARRAY_BUFFER, GL_STATIC_DRAW, "fpa flowers", sizeof (ix), ix);
	}
	memset (at, 0, sizeof (at));
	for (i = 0; i < fpa_numflowered; i++)
	{	// far ones only in flower
		const fpaflowered_t	*f = &fpa_flowered[i];
		float	dx = f->at[0] - r_refdef.vieworg[0], dy = f->at[1] - r_refdef.vieworg[1], d = dx * dx + dy * dy;
		int		far_ = d > fpa_flowernear.value * fpa_flowernear.value, kind = f->what & 63;
		vec3_t	lo, hi;
		sort[i] = 255;
		if (d > FPA_FLOWER_REACH * FPA_FLOWER_REACH || (far_ && !(f->what >> 8 & 255)))
			continue;
		lo[0] = f->at[0] - 24.f; lo[1] = f->at[1] - 24.f; lo[2] = (fpa_land.on ? FPA_LandZ (f->at[0], f->at[1]) : fpa_treadground) - 8.f;
		hi[0] = f->at[0] + 24.f; hi[1] = f->at[1] + 24.f; hi[2] = lo[2] + 72.f;
		if (R_CullBox (lo, hi))
			continue;
		sort[i] = (byte) (kind + far_ * FPA_FLOWERS);
		at[sort[i]] += FPA_FlowerPlants (f->what);
	}
	for (i = 0; i < 2 * FPA_FLOWERS; i++)
	{
		first[i] = n;
		n += at[i];
		at[i] = first[i];
	}
	first[i] = n;
	if (!n)
		return;
	if (developer.value > 1.f && r_framecount % 100 == 0)
		Con_Printf ("flowers: %d squares, %d plants drawn\n", fpa_numflowered, n);
	for (i = 0; i < fpa_numflowered; i++)
		if (sort[i] != 255)
			for (b = FPA_FlowerPlants (fpa_flowered[i].what) - 1; b >= 0; b--)
			{
				fpaflowered_t	*f = &sent[at[sort[i]]++];
				*f = fpa_flowered[i];
				f->what |= b << 6;
			}
	GL_BeginGroup ("fpa flowers");
	GL_UseProgram (glprogs.fpa_flowers);
	GL_BindNative (GL_TEXTURE7, GL_TEXTURE_2D, fpa_flowersheet);
	GL_Upload (GL_SHADER_STORAGE_BUFFER, sent, n * sizeof (*sent), &buf, &ofs);
	GL_BindBufferRange (GL_SHADER_STORAGE_BUFFER, 2, buf, (GLintptr) ofs, n * sizeof (*sent));
	GL_BindBufferRange (GL_SHADER_STORAGE_BUFFER, 3, fpa_flowerkinds, 0, sizeof (fpa_flowertable));
	GL_BindBuffer (GL_ELEMENT_ARRAY_BUFFER, indexes);
	GL_Uniform4fFunc (1, px, FPA_FLOWER_REACH, 0.f, 0.f);
	for (i = 0; i < 2 * FPA_FLOWERS; i++)
		if (first[i + 1] > first[i])
		{
			GL_Uniform4fFunc (0, fpa_blown[0], fpa_blown[1], fpa_blows, (float) first[i]);
			GL_DrawElementsInstancedFunc (GL_TRIANGLES, fpa_flowerpieces[i / FPA_FLOWERS][i % FPA_FLOWERS] * 6, GL_UNSIGNED_SHORT, NULL, first[i + 1] - first[i]);
		}
	GL_EndGroup ();
}

static int FPA_GrassBlock (const float *at, int wide)
{
	return (int) ((at[1] - fpa_gridorigin[1]) / (FPA_GRASS_PATCH * FPA_GRASS_BLOCK)) * wide + (int) ((at[0] - fpa_gridorigin[0]) / (FPA_GRASS_PATCH * FPA_GRASS_BLOCK));
}

GLuint FPA_GrassIndexes (int far_)
{	// five triangles a blade, or one
	static GLuint	indexes[2];
	static const byte	tri[2][15] = {{0, 1, 2, 2, 1, 3, 2, 3, 4, 4, 3, 5, 4, 5, 6}, {0, 1, 6}};
	int				i, k;

	for (k = 0; k < 2 && !indexes[1]; k++)
	{
		int				m = k ? 3 : 15;
		unsigned short	*ix = (unsigned short *) malloc (FPA_GRASS_BLADES * m * sizeof (*ix));
		for (i = 0; i < FPA_GRASS_BLADES * m; i++)
			ix[i] = (unsigned short) (i / m * 7 + tri[k][i % m]);
		indexes[k] = GL_CreateBuffer (GL_ELEMENT_ARRAY_BUFFER, GL_STATIC_DRAW, "fpa grass", FPA_GRASS_BLADES * m * sizeof (*ix), ix);
		free (ix);
	}
	return indexes[far_ != 0];
}

static void FPA_DrawWindowGrass (const fpablades_t *g, qboolean meadow)
{
	static fpa_grasssquare_t	*sq;
	static float	(*sent)[2];
	static int		room;
	static float	(*block)[2];
	int			i, n = 0, first, bw, bh;
	GLuint		buf;
	GLbyte		*ofs;

	if (room < fpa_numgrasspatches)
	{
		room = fpa_numgrasspatches;
		sq = (fpa_grasssquare_t *) realloc (sq, room * sizeof (*sq));
		sent = (float (*)[2]) realloc (sent, room * sizeof (*sent));
	}
	// blocks of squares behind a wall, a hill or a roof are left out
	bw = (int) (fpa_gridsize[0] * FPA_GRID_CELL / (FPA_GRASS_PATCH * FPA_GRASS_BLOCK)) + 1;
	bh = (int) (fpa_gridsize[1] * FPA_GRID_CELL / (FPA_GRASS_PATCH * FPA_GRASS_BLOCK)) + 1;
	block = (float (*)[2]) realloc (block, bw * bh * sizeof (*block));
	for (i = 0; i < bw * bh; i++)
	{
		block[i][0] = 1e6f;
		block[i][1] = -1e6f;
	}
	for (i = 0; i < fpa_numgrasspatches; i++)
	{
		float	*b = block[FPA_GrassBlock (fpa_grasspatch[i], bw)];
		b[0] = q_min (b[0], fpa_grasspatch[i][2] - 8.f);
		b[1] = q_max (b[1], fpa_grasspatch[i][3] + 60.f);
	}
	for (i = 0; i < bw * bh; i++)
	{
		vec3_t	lo = {fpa_gridorigin[0] + (i % bw) * FPA_GRASS_PATCH * FPA_GRASS_BLOCK - 20.f, fpa_gridorigin[1] + (i / bw) * FPA_GRASS_PATCH * FPA_GRASS_BLOCK - 20.f, block[i][0]};
		vec3_t	hi = {lo[0] + FPA_GRASS_PATCH * FPA_GRASS_BLOCK + 40.f, lo[1] + FPA_GRASS_PATCH * FPA_GRASS_BLOCK + 40.f, block[i][1]};
		if (hi[2] < lo[2] || R_CullBox (lo, hi) || !FPA_Seen (FPA_SEEN_GRASS, i, lo, hi))
			block[i][1] = -1e6f;
	}
	for (i = 0; i < fpa_numgrasspatches; i++)
	{
		float	*p = fpa_grasspatch[i], dx, dy, d;
		vec3_t	lo, hi;
		dx = q_max (q_max (p[0] - r_refdef.vieworg[0], r_refdef.vieworg[0] - p[0] - FPA_GRASS_PATCH), 0.f);
		dy = q_max (q_max (p[1] - r_refdef.vieworg[1], r_refdef.vieworg[1] - p[1] - FPA_GRASS_PATCH), 0.f);
		d = sqrt (dx * dx + dy * dy);
		if (d > g->reach || block[FPA_GrassBlock (p, bw)][1] == -1e6f)
			continue;
		lo[0] = p[0] - 20.f; lo[1] = p[1] - 20.f; lo[2] = p[2] - 8.f;
		hi[0] = p[0] + FPA_GRASS_PATCH + 20.f; hi[1] = p[1] + FPA_GRASS_PATCH + 20.f; hi[2] = p[3] + 60.f;
		if (R_CullBox (lo, hi))
			continue;
		sq[n].at[0] = p[0]; sq[n].at[1] = p[1];
		sq[n++].dist = d;
	}
	if (!n)
		return;
	qsort (sq, n, sizeof (*sq), FPA_GrassNearer);
	for (i = 0; i < n; i++)
	{
		sent[i][0] = sq[i].at[0];
		sent[i][1] = sq[i].at[1];
	}

	GL_BeginGroup ("fpa grass");
	GL_BindNative (GL_TEXTURE7, GL_TEXTURE_2D, fpa_grasstexture);
	GL_BindNative (GL_TEXTURE8, GL_TEXTURE_2D, fpa_snowtexture);
	if (fpa_grassdark)
	{	// else FPA_LightKept
		FPA_LightGrass ();
		GL_MemoryBarrierFunc (GL_TEXTURE_FETCH_BARRIER_BIT);
	}
	GL_BindNative (GL_TEXTURE9, GL_TEXTURE_2D, fpa_grasslight);
	FPA_WindShelter ();

	GL_UseProgram (glprogs.fpa_grass);
	GL_SetState (GLS_BLEND_OPAQUE | GLS_CULL_NONE | GLS_ATTRIBS (0));
	GL_Upload (GL_SHADER_STORAGE_BUFFER, sent, n * sizeof (*sent), &buf, &ofs);
	GL_BindBufferRange (GL_SHADER_STORAGE_BUFFER, 2, buf, (GLintptr) ofs, n * sizeof (*sent));
	GL_Uniform4fFunc (1, FPA_GRASS_BLADES, FPA_GRASS_PATCH, FPA_GRASS_FULL, g->reach);
	GL_Uniform4fFunc (2, g->px, fpa_grassdead, fpa_grassfallen, meadow);
	for (first = fpa_garden.value ? n : 0; first < n; first = i)
	{	// as many together as have as many blades
		int		far_ = sq[first].dist > FPA_GRASS_COARSE, blades;
		float	full = q_min (1.f, pow (FPA_GRASS_FULL / q_max (sq[first].dist, 1.f), 1.5f));
		float	least = full * 0.7071f;
		for (i = first + 1; i < n && (sq[i].dist > FPA_GRASS_COARSE) == far_ && pow (FPA_GRASS_FULL / q_max (sq[i].dist, 1.f), 1.5f) > least; i++)
			;
		blades = q_min ((int) ceil (full * 1.3f * FPA_GRASS_BLADES), FPA_GRASS_BLADES);
		GL_BindBuffer (GL_ELEMENT_ARRAY_BUFFER, FPA_GrassIndexes (far_));
		GL_Uniform4fFunc (0, fpa_blown[0], fpa_blown[1], fpa_blows, (float) first);
		GL_DrawElementsInstancedFunc (GL_TRIANGLES, blades * (far_ ? 3 : 15), GL_UNSIGNED_SHORT, NULL, i - first);
	}
	GL_EndGroup ();
}

void FPA_DrawGrass (void)
{
	fpablades_t	g = {FPA_GRASS_BLADES, FPA_GRASS_FULL, FPA_GRASS_REACH, FPA_GRASS_COARSE};
	qboolean	meadow;

	if (!fpa_standgrass.value || !r_framedata.fpagridsize[3] || !glprogs.fpa_grass)
		return;
	meadow = fpa_standgrass.value < 2.f && !fpa_garden.value && FPA_MeadowReady ();		// (2, testing: the window's alone)
	FPA_Gusts ();
	if (meadow)
		g.reach = FPA_MEADOW_REACH;
	g.px = 2.f / (r_refdef.vrect.height / r_refdef.scale * fabs (r_matproj[2*4 + 1]));
	g.dead = fpa_grassdead;
	g.fallen = fpa_grassfallen;
	g.blown[0] = fpa_blown[0];
	g.blown[1] = fpa_blown[1];
	g.blows = fpa_blows;
	if (fpa_numgrasspatches && fpa_grass && fpa_snowtexture)
	{
		FPA_DrawWindowGrass (&g, meadow);
		FPA_DrawFlowers (g.px);
	}
	if (meadow)
		FPA_DrawMeadow (&g);
}

/*
=============
The sky picture (DESIGN.md "3D cumulus, in the pixel look")

The whole sky but the stars (its colors, the sun, the moon, the flat cloud layers
and the cumulus as volumes) drawn by a compute shader into a picture a quarter
of the view each way, cut to an even grid of colors in OKLab, dithered,
with no smoothing; the sky's surfaces show it square
pixel by pixel, and the stars over it at the screen's own (its alpha: how much of
their light the clouds let through). The cumulus read two tiling noise textures made here.
=============
*/
extern float	r_fovx, r_fovy;	// gl_rmain.c

static GLuint	fpa_cloudshape, fpa_clouddetail, fpa_skypicture, fpa_sunbuffer, fpa_startexture;
static int		fpa_skypicw, fpa_skypich;
static unsigned	fpa_noiseseed;

static float FPA_NoiseRand (void)
{
	fpa_noiseseed = fpa_noiseseed * 1664525u + 1013904223u;
	return (fpa_noiseseed >> 8) / 16777216.f;
}

// tiling 3D Worley noise over n^3 voxels, cells a side, inverted (1 at the points)
static void FPA_Worley (float *out, int n, int cells, float weight)
{
	float	*pts = (float *) malloc (cells * cells * cells * 3 * sizeof (float));
	int		x, y, z, i, j, k;

	for (i = 0; i < cells * cells * cells * 3; i++)
		pts[i] = FPA_NoiseRand ();
	for (z = 0; z < n; z++)
		for (y = 0; y < n; y++)
			for (x = 0; x < n; x++)
			{
				float px = (x + 0.5f) / n * cells, py = (y + 0.5f) / n * cells, pz = (z + 0.5f) / n * cells, best = 9.f;
				int cx = (int) px, cy = (int) py, cz = (int) pz;
				for (k = -1; k <= 1; k++)
					for (j = -1; j <= 1; j++)
						for (i = -1; i <= 1; i++)
						{
							int a = cx + i, b = cy + j, c = cz + k;
							float *p = pts + ((((c + cells) % cells) * cells + (b + cells) % cells) * cells + (a + cells) % cells) * 3;
							float dx = a + p[0] - px, dy = b + p[1] - py, dz = c + p[2] - pz;
							best = q_min (best, dx * dx + dy * dy + dz * dz);
						}
				out[(z * n + y) * n + x] += weight * (1.f - q_min (1.f, sqrtf (best)));
			}
	free (pts);
}

// tiling 3D value noise over n^3 voxels, cells a side, smoothly between
static void FPA_ValueNoise (float *out, int n, int cells, float weight)
{
	float	*v = (float *) malloc (cells * cells * cells * sizeof (float));
	int		x, y, z, i;

	for (i = 0; i < cells * cells * cells; i++)
		v[i] = FPA_NoiseRand ();
	for (z = 0; z < n; z++)
		for (y = 0; y < n; y++)
			for (x = 0; x < n; x++)
			{
				float g[3] = {(float) x / n * cells, (float) y / n * cells, (float) z / n * cells}, f[3], s = 0.f;
				int c[3], a, b, d;
				for (i = 0; i < 3; i++)
				{
					c[i] = (int) g[i];
					f[i] = g[i] - c[i];
					f[i] = f[i] * f[i] * (3.f - 2.f * f[i]);
				}
				for (d = 0; d < 2; d++)
					for (b = 0; b < 2; b++)
						for (a = 0; a < 2; a++)
							s += (a ? f[0] : 1.f - f[0]) * (b ? f[1] : 1.f - f[1]) * (d ? f[2] : 1.f - f[2])
								* v[(((c[2] + d) % cells) * cells + (c[1] + b) % cells) * cells + (c[0] + a) % cells];
				out[(z * n + y) * n + x] += weight * s;
			}
	free (v);
}

// with its smaller copies, for clouds far off; contrast: the copies as uneven as
// the whole, so far clouds are as many, not smoothed away
static GLuint FPA_NoiseTexture (float *v, int n, qboolean contrast, const char *name)
{
	byte	*b = (byte *) malloc (n * n * n);
	GLuint	tex;
	int		i, level = 0;
	float	mean = 0.f, spread = 0.f;

	glGenTextures (1, &tex);
	GL_BindNative (GL_TEXTURE7, GL_TEXTURE_3D, tex);
	GL_ObjectLabelFunc (GL_TEXTURE, tex, -1, name);
	glPixelStorei (GL_UNPACK_ALIGNMENT, 1);
	for (;; level++, n /= 2)
	{
		float m = 0.f, s = 0.f;
		for (i = 0; i < n * n * n; i++)
			m += v[i];
		m /= n * n * n;
		for (i = 0; i < n * n * n; i++)
			s += (v[i] - m) * (v[i] - m);
		s = sqrtf (s / (n * n * n));
		if (!level)
			mean = m, spread = s;
		for (i = 0; i < n * n * n; i++)
			b[i] = (byte) (CLAMP (0.f, contrast ? mean + (v[i] - m) * spread / s : v[i], 1.f) * 255.f + 0.5f);
		GL_TexImage3DFunc (GL_TEXTURE_3D, level, GL_R8, n, n, n, 0, GL_RED, GL_UNSIGNED_BYTE, b);
		if (n <= 4)
			break;
		for (i = 0; i < n * n * n / 8; i++)	// each eight to one, in place
		{
			int h = n / 2, x = i % h * 2, y = i / h % h * 2, z = i / (h * h) * 2, k;
			float t = 0.f;
			for (k = 0; k < 8; k++)
				t += v[((z + (k >> 2)) * n + y + (k >> 1 & 1)) * n + x + (k & 1)];
			v[i] = t / 8.f;
		}
	}
	glPixelStorei (GL_UNPACK_ALIGNMENT, 4);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_BASE_LEVEL, 0);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_MAX_LEVEL, level);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_REPEAT);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_REPEAT);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_REPEAT);
	free (b);
	return tex;
}

// the clouds' noise: the shapes from smooth noise carved by billows (64 a
// side), the edges' finer billows (32 a side); the same every run
static void FPA_MakeCloudNoise (void)
{
	const int	n = 64, m = 32;
	float		*pw = (float *) calloc (n * n * n, sizeof (float));
	float		*wf = (float *) calloc (n * n * n, sizeof (float));
	float		*det = (float *) calloc (m * m * m, sizeof (float));
	int			i;

	fpa_noiseseed = 7u;
	FPA_ValueNoise (pw, n, 4, 0.55f);
	FPA_ValueNoise (pw, n, 8, 0.25f);
	FPA_ValueNoise (pw, n, 16, 0.2f);
	FPA_Worley (wf, n, 4, 0.625f);
	FPA_Worley (wf, n, 8, 0.25f);
	FPA_Worley (wf, n, 16, 0.125f);
	for (i = 0; i < n * n * n; i++)
		pw[i] = 0.15f + (pw[i] - (1.f - wf[i]) * 0.55f) / 0.85f * 1.1f;
	FPA_Worley (det, m, 4, 0.625f);
	FPA_Worley (det, m, 8, 0.25f);
	FPA_Worley (det, m, 16, 0.125f);
	fpa_cloudshape = FPA_NoiseTexture (pw, n, true, "fpa cloud shapes");
	fpa_clouddetail = FPA_NoiseTexture (det, m, false, "fpa cloud detail");
	free (pw);
	free (wf);
	free (det);
}

// where the view is in its framebuffer, as R_SetupGL sets the viewport
static void FPA_SkyViewport (int *x, int *y, int *w, int *h)
{
	if (!GL_NeedsSceneEffects ())
	{
		*x = glx + r_refdef.vrect.x;
		*y = gly + glheight - r_refdef.vrect.y - r_refdef.vrect.height;
		*w = r_refdef.vrect.width;
		*h = r_refdef.vrect.height;
	}
	else
	{
		*x = *y = 0;
		*w = (int) (r_refdef.vrect.width / r_refdef.scale);
		*h = (int) (r_refdef.vrect.height / r_refdef.scale);
	}
}

/*
=============
Storm clouds

The game code's list of the storms in the sky (DESIGN.md "Storm clouds"), up to
FPA_STORMS of them: where each is, how big, how grown, how it rains. The engine
moves them on between the lines it gets. Each has a block in two textures, worked
out by fpa_storm_compute_shader: its shape, and the light on it.
=============
*/
#define FPA_STORMS		8
#define FPA_STORM_SIDE	96
#define FPA_STORM_TALL	56
#define FPA_STORM_NUMS	15
typedef struct
{
	int		seed;			// 0: none here
	float	at[2], v[2];	// meters east and north of the town; meters a second
	float	top, size, skirt, grow, old, rain, reach, head, turrets, frayed;
	qboolean	fresh;		// to be worked out whole, now
	qboolean	seen;		// in the last line
	float	flash, flashtime, flashat[3];	// lightning in it: how bright, when next, where from its middle
	float	growto, oldto, rainto;	// what the last line said, eased to
	float	burn, bolt, boltseed;	// how long it still burns, and whether to the ground
} fpastorm_t;
static fpastorm_t	fpa_storms[FPA_STORMS];
static GLuint		fpa_stormshape, fpa_stormlight;
static int			fpa_stormslice;		// the next to work out
static double		fpa_stormclock, fpa_stormturn;
#define FPA_FAST_TURNS	30.0		// time running this many turns a picture: the blocks are worked out whole, not a slice at a time, so no part of a cloud is older than the rest
cvar_t	fpa_strike = {"fpa_strike", "0", CVAR_NONE};		// for testing: their lightning held, 1 to the ground, 2 inside
cvar_t	fpa_stormtest = {"fpa_stormtest", "", CVAR_NONE};	// storms set by hand, as the "storms" line after its count
static char			fpa_stormtested[1024];

/*
storms <count> then for each: seed (1-65535), x, y (meters east and north), its
speed east and north (tenths of a meter a second), top, size (% of a full storm),
skirt (meters), grown, old, rain (%), how much of the base rains (%), crown (%),
side turrets, frayed (%)
*/
void FPA_StormsLine (const char *s)
{
	int		n = atoi (s), i, j, k;

	Con_DPrintf ("FPA: storms %.120s\n", s);
	for (j = 0; j < FPA_STORMS; j++)
		fpa_storms[j].seen = false;
	while (*s && *s != ' ')
		s++;
	for (i = 0; i < n; i++)
	{
		float		f[FPA_STORM_NUMS];
		fpastorm_t	*o = NULL;
		for (k = 0; k < FPA_STORM_NUMS; k++)
		{
			while (*s == ' ')
				s++;
			if (!*s)
				break;
			f[k] = (float) atof (s);
			while (*s && *s != ' ')
				s++;
		}
		if (k < FPA_STORM_NUMS)
			break;
		for (j = 0; j < FPA_STORMS && !o; j++)
			if (fpa_storms[j].seed == (int) f[0])
				o = &fpa_storms[j];
		for (j = 0; j < FPA_STORMS && !o; j++)
			if (!fpa_storms[j].seed)
			{
				o = &fpa_storms[j];
				memset (o, 0, sizeof (*o));
				o->seed = (int) f[0];
				o->fresh = true;
				o->flashtime = 2.f + rand () % 8;
			}
		if (!o)
			break;
		// a small correction is eased in, a jump taken at once
		if (o->fresh || hypot (o->at[0] - f[1], o->at[1] - f[2]) > 1500.0)
		{
			o->at[0] = f[1];
			o->at[1] = f[2];
			o->fresh = true;
		}
		o->v[0] = f[3] * 0.1f + (f[1] - o->at[0]) * 0.1f;
		o->v[1] = f[4] * 0.1f + (f[2] - o->at[1]) * 0.1f;
		o->top = f[5] * 0.01f;
		o->size = f[6] * 0.01f;
		o->skirt = f[7];
		o->growto = f[8] * 0.01f;
		o->oldto = f[9] * 0.01f;
		o->rainto = f[10] * 0.01f;
		if (o->fresh || fabs (o->grow - o->growto) > 0.1f || fabs (o->old - o->oldto) > 0.1f)
		{
			o->fresh = true;
			o->grow = o->growto;
			o->old = o->oldto;
			o->rain = o->rainto;
		}
		o->reach = f[11] * 0.01f;
		o->head = f[12] * 0.01f;
		o->turrets = f[13];
		o->frayed = f[14] * 0.01f;
		o->seen = true;
	}
	for (j = 0; j < FPA_STORMS; j++)
		if (!fpa_storms[j].seen)
			fpa_storms[j].seed = 0;
}

// how big a storm's skirt is as it grows, and half the width of its block
static float FPA_StormSkirt (const fpastorm_t *o)
{
	return o->skirt * (0.22f + 0.78f * FPA_Smoothstep (0.f, 0.75f, o->grow));
}
// how far from its middle a storm rains, and how far the wind carries its drops for
// each meter they fall: big ones fall faster and so straighter (4 to 7 meters a
// second), at most 0.6 across for 1 down (the server's fpa-weather.c fpa_storm_over)
static float FPA_StormRainReach (const fpastorm_t *o)
{
	return FPA_StormSkirt (o) * CLAMP (0.2f, o->reach, 0.95f);
}
static void FPA_StormLean (const fpastorm_t *o, float *lean)
{
	static float	east, north;	// kept: FPA_SetupSky asks before it has the picture's wind
	float	fall = 4.f + 3.f * CLAMP (0.f, (o->rain - 0.7f) / 0.6f, 1.f), wind, k;

	if (r_framedata.fpaweather[1] || r_framedata.fpaweather[2])
	{
		east = r_framedata.fpaweather[1] / 28.f;
		north = r_framedata.fpaweather[2] / 28.f;
	}
	wind = (float) hypot (east, north);
	k = wind > 0.01f ? q_min (wind / fall, 0.6f) / wind : 0.f;
	lean[0] = east * k;
	lean[1] = north * k;
}
static float FPA_StormHalf (const fpastorm_t *o)
{
	return q_max (o->skirt * 1.17f, 3600.f * o->size * 1.9f) + 900.f;
}

/*
=============
FPA_SetRain

The storms' rain on the land near by: a shaft under each, its edge as in the sky
(gl_shaders.h FPA_RainEdge, FPA_RainPath). The nearest two go to the shaders, which
gray the land by how much of it lies between; returns how hard it falls at the eye,
0-1, so the drops start as the edge comes by (user, 2026-12-25)
=============
*/
#define FPA_RAIN_FAR	2500.f	// meters: past this no edge is on the land seen

static float FPA_RainEdge (float x, float y, float reach, float seed)
{
	reach += 120.f * sin (x / 310.f + seed) + 120.f * sin (y / 270.f + seed * 1.7f) + 60.f * sin ((x + y) / 130.f);
	return FPA_Smoothstep (-50.f, 50.f, reach - (float) hypot (x, y));
}

static float FPA_SetRain (void)
{
	float	here = 0.f, gap[2] = {FPA_RAIN_FAR, FPA_RAIN_FAR};
	int		j;

	for (j = 0; j < FPA_STORMS; j++)
	{
		const fpastorm_t	*o = &fpa_storms[j];
		float	lean[2], x, y, off, reach, seed, hard, v[8];
		int		k;
		if (!o->seed || o->rain < 0.01f)
			continue;
		FPA_StormLean (o, lean);
		x = o->at[0] + lean[0] * 2300.f;	// from its base (gl_shaders.h FPA_STORMBASE)
		y = o->at[1] + lean[1] * 2300.f;
		off = (float) hypot (x, y);
		reach = FPA_StormRainReach (o);
		seed = (float) (o->seed % 97) + 1.f;
		// as strong as the server has it there: mm an hour (fpa-air.c fpa_storm_rain), then its 1 - exp (-mm / 10)
		hard = 40.f * o->rain * 1.73f * (1.f - 0.3f * q_min (1.f, off / reach));
		hard = 0.12f + 0.88f * (1.f - exp (-hard / 10.f));
		here = q_max (here, hard * FPA_RainEdge (-x, -y, reach, seed));
		k = off - reach < gap[0] ? 0 : off - reach < gap[1] ? 1 : 2;
		if (k == 2)
			continue;
		v[0] = x;
		v[1] = y;
		v[2] = reach;
		v[3] = sqrt (3.32f) * 28.f / ((120.f - 95.f * hard) * FPA_SQUARE);	// a meter of it, as FPA_SetupSky's fog at that strength
		v[4] = seed;
		v[5] = v[6] = v[7] = 0.f;
		if (k == 0)
		{
			memcpy (r_framedata.fparain[2], r_framedata.fparain[0], sizeof (v));
			gap[1] = gap[0];
		}
		gap[k] = off - reach;
		memcpy (r_framedata.fparain[k * 2], v, sizeof (v));
	}
	return here;
}

static GLuint FPA_StormTexture (const char *name, int side, int tall, int wrap)
{
	GLuint tex;
	glGenTextures (1, &tex);
	GL_BindNative (GL_TEXTURE17, GL_TEXTURE_3D, tex);
	GL_ObjectLabelFunc (GL_TEXTURE, tex, -1, name);
	GL_TexImage3DFunc (GL_TEXTURE_3D, 0, GL_RG8, side, side, tall, 0, GL_RG, GL_UNSIGNED_BYTE, NULL);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_MAX_LEVEL, 0);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, wrap);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, wrap);
	glTexParameteri (GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
	return tex;
}

// how far the storms' billows have risen: 16 meters a second (their clock runs about
// three times real time; a tower climbs 5 to 10); a common multiple of the noises' sizes
static float FPA_StormRise (void)
{
	return (float) fmod (fpa_turnnow * FPA_GAME_TURN * 16.0, 2016000.0);
}

static void FPA_BakeStormSlices (int j, int first, int count)
{
	const fpastorm_t	*o = &fpa_storms[j];
	float	v[16], g = FPA_Smoothstep (0.f, 0.6f, o->grow), go = (float) hypot (o->v[0], o->v[1]);
	int		pass;

	memset (v, 0, sizeof (v));
	v[0] = FPA_StormSkirt (o);
	v[1] = 3600.f * o->size * (0.4f + 0.6f * g);
	v[2] = 10500.f * o->top;
	v[3] = FPA_StormHalf (o);
	v[4] = o->head;
	v[5] = o->turrets;
	v[6] = o->frayed;
	v[7] = (float) (o->seed % 97) + 1.f;
	v[8] = o->old;
	v[9] = o->grow;
	v[10] = FPA_StormRise ();
	v[11] = 0.2f + 0.8f * g;
	if (go > 0.1f)		// the wind is stronger higher up, so it leans the way it goes
	{
		v[12] = o->v[0] / go * 0.14f;
		v[13] = o->v[1] / go * 0.14f;
	}
	for (pass = 0; pass < 2; pass++)
	{
		GL_UseProgram (glprogs.fpa_stormbake[pass]);
		GL_Uniform4fFunc (0, (float) (j * FPA_STORM_TALL + first), (float) first, 0.f, 0.f);
		GL_Uniform4fvFunc (1, 4, v);
		GL_BindImageTextureFunc (2, pass ? fpa_stormlight : fpa_stormshape, 0, GL_TRUE, 0, GL_WRITE_ONLY, GL_RG8);
		if (pass)
			GL_BindNative (GL_TEXTURE17, GL_TEXTURE_3D, fpa_stormshape);
		GL_DispatchComputeFunc (FPA_STORM_SIDE / 8, FPA_STORM_SIDE / 8, count);
		GL_MemoryBarrierFunc (GL_TEXTURE_FETCH_BARRIER_BIT | GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
	}
}

/*
The low clouds, cumulus and stratocumulus, in a block that repeats: worked out again
a slice a frame as they grow and the sun moves, whole after a jump of the clock or
when how much there is of them has changed much
*/
#define FPA_FIELD_SIDE	192
#define FPA_FIELD_TALL	40
static GLuint	fpa_fieldshape, fpa_fieldlight;

static void FPA_BakeLowClouds (void)
{
	static int		slice, pass;
	static float	was[2] = {-9.f, -9.f};
	static double	turn;
	float	v[4] = {r_framedata.fpacloudsa[0], r_framedata.fpacloudsa[1], (float) fmod (fpa_turnnow / 1000.0, 1e5), 0.f};
	qboolean	whole;
	int		p;

	if (v[0] + v[1] <= 0.01f)
		return;
	if (!fpa_fieldshape)
	{
		fpa_fieldshape = FPA_StormTexture ("fpa low cloud shapes", FPA_FIELD_SIDE, FPA_FIELD_TALL, GL_REPEAT);
		fpa_fieldlight = FPA_StormTexture ("fpa low cloud light", FPA_FIELD_SIDE, FPA_FIELD_TALL, GL_REPEAT);
	}
	whole = fabs (v[0] - was[0]) > 0.1f || fabs (v[1] - was[1]) > 0.1f || fabs (fpa_turnnow - turn) > FPA_FAST_TURNS;
	turn = fpa_turnnow;
	if (whole)
		slice = pass = 0;
	GL_BeginGroup ("fpa low clouds ahead");
	for (p = whole ? 0 : pass; p < (whole ? 2 : pass + 1); p++)
	{
		GL_UseProgram (glprogs.fpa_stormbake[2 + p]);
		GL_Uniform4fFunc (0, whole ? 0.f : (float) slice, 0.f, 0.f, 0.f);
		GL_Uniform4fvFunc (1, 1, v);
		GL_BindImageTextureFunc (2, p ? fpa_fieldlight : fpa_fieldshape, 0, GL_TRUE, 0, GL_WRITE_ONLY, GL_RG8);
		if (p)
			GL_BindNative (GL_TEXTURE17, GL_TEXTURE_3D, fpa_fieldshape);
		GL_DispatchComputeFunc (FPA_FIELD_SIDE / 8, FPA_FIELD_SIDE / 8, whole ? FPA_FIELD_TALL : 1);
		GL_MemoryBarrierFunc (GL_TEXTURE_FETCH_BARRIER_BIT | GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
	}
	GL_EndGroup ();
	if (whole)
		memcpy (was, v, sizeof (was));
	else if (++slice >= FPA_FIELD_TALL)
	{
		slice = 0;
		pass = !pass;
		if (!pass)
			memcpy (was, v, sizeof (was));
	}
}

// moves the storms on, works out some more of their blocks (all of a new one's), and
// gives the program in use their places; the cloud noise is bound at 7 and 8
// a grown storm's lightning: now and then a flash inside it, one in three to the
// ground, its thunder after. Under its rain the town's own flashes do (FPA_SetupSky)
static void FPA_StormLightning (fpastorm_t *o, float dt)
{
	float x, a, r;

	o->flashtime -= dt;
	if (o->flashtime <= 0.f)
	{
		o->flashtime = (3.f + rand () % 9) / CLAMP (0.6f, o->rain, 1.2f);
		if (o->grow > 0.5f && o->old < 0.8f && hypot (o->at[0], o->at[1]) > o->skirt * o->reach)
		{
			a = (rand () % 628) / 100.f;
			r = 300.f + rand () % 2200;
			o->boltseed = (float) (1 + rand () % 97);
			o->bolt = o->rain > 0.1f && rand () % 3 == 0 ? 1.f : 0.f;
			o->flashat[0] = r * (float) cos (a);
			o->flashat[1] = r * (float) sin (a);
			o->flashat[2] = o->bolt ? 2700.f : 3200.f + rand () % 5000;
			o->burn = 0.4f;
			FPA_Thunder (o->at[0] + o->flashat[0], o->at[1] + o->flashat[1]);
		}
	}
	// it flickers, as one stroke follows another
	o->burn = q_max (0.f, o->burn - dt);
	x = 0.4f - o->burn;
	o->flash = !o->burn ? 0.f : (x < 0.07f ? 1.f : x < 0.13f ? 0.25f : x < 0.2f ? 0.85f : x < 0.26f ? 0.2f : 0.5f * o->burn / 0.14f);
	if (fpa_strike.value)		// for a picture of it
	{
		o->flash = 1.f;
		o->bolt = fpa_strike.value > 1.f ? 0.f : 1.f;
		o->flashat[0] = 700.f;
		o->flashat[1] = -600.f;
		o->flashat[2] = 3700.f;
		if (!o->boltseed)
			o->boltseed = (float) (o->seed % 97);
	}
}

static void FPA_BakeStorms (void)
{
	int		j, n = 0, left;
	double	moved, dt = CLAMP (0.0, cl.time - fpa_stormclock, 0.25);

	fpa_stormclock = cl.time;
	// they drift by the game's clock, 0.06 seconds a turn
	moved = CLAMP (0.0, (fpa_turnnow - fpa_stormturn) * 0.06, 5.0);
	for (j = 0; j < FPA_STORMS && fabs (fpa_turnnow - fpa_stormturn) > FPA_FAST_TURNS; j++)
		fpa_storms[j].fresh = true;
	fpa_stormturn = fpa_turnnow;
	FPA_PlayThunder ();
	if (strcmp (fpa_stormtest.string, fpa_stormtested))
	{
		q_strlcpy (fpa_stormtested, fpa_stormtest.string, sizeof (fpa_stormtested));
		FPA_StormsLine (fpa_stormtested);
	}
	for (j = 0; j < FPA_STORMS; j++)
	{
		fpa_storms[j].at[0] += fpa_storms[j].v[0] * (float) moved;
		fpa_storms[j].at[1] += fpa_storms[j].v[1] * (float) moved;
		// between lines (2.4 seconds apart) it grows and fades smoothly
		fpa_storms[j].grow += (fpa_storms[j].growto - fpa_storms[j].grow) * q_min (1.f, (float) moved / 2.4f);
		fpa_storms[j].old += (fpa_storms[j].oldto - fpa_storms[j].old) * q_min (1.f, (float) moved / 2.4f);
		fpa_storms[j].rain += (fpa_storms[j].rainto - fpa_storms[j].rain) * q_min (1.f, (float) moved / 2.4f);
		if (fpa_storms[j].seed)
			FPA_StormLightning (&fpa_storms[j], (float) dt);
		n += fpa_storms[j].seed != 0;
	}
	if (!n)
		return;
	if (!fpa_stormshape)
	{
		fpa_stormshape = FPA_StormTexture ("fpa storm shapes", FPA_STORM_SIDE, FPA_STORM_TALL * FPA_STORMS, GL_CLAMP_TO_EDGE);
		fpa_stormlight = FPA_StormTexture ("fpa storm light", FPA_STORM_SIDE, FPA_STORM_TALL * FPA_STORMS, GL_CLAMP_TO_EDGE);
	}
	GL_BeginGroup ("fpa storms ahead");
	for (j = 0; j < FPA_STORMS; j++)
		if (fpa_storms[j].seed && fpa_storms[j].fresh)
		{
			FPA_BakeStormSlices (j, 0, FPA_STORM_TALL);
			fpa_storms[j].fresh = false;
		}
	for (left = 4; left > 0; )
	{
		j = fpa_stormslice / FPA_STORM_TALL;
		if (!fpa_storms[j].seed)
			fpa_stormslice = (j + 1) % FPA_STORMS * FPA_STORM_TALL;
		else
		{
			FPA_BakeStormSlices (j, fpa_stormslice % FPA_STORM_TALL, 4);
			fpa_stormslice = (fpa_stormslice + 4) % (FPA_STORM_TALL * FPA_STORMS);
			left -= 4;
		}
	}
	GL_EndGroup ();
}

static void FPA_SetStorms (void)
{
	float	v[FPA_STORMS * 16];
	int		j, n = 0;

	memset (v, 0, sizeof (v));
	for (j = 0; j < FPA_STORMS; j++)
	{
		const fpastorm_t	*o = &fpa_storms[j];
		float	*s = v + n * 16;
		if (!o->seed)
			continue;
		s[0] = o->at[0];
		s[1] = o->at[1];
		s[2] = FPA_StormHalf (o);
		s[3] = (float) j;
		s[4] = CLAMP (0.f, o->frayed + 0.8f * o->old, 1.f);
		s[5] = FPA_StormRainReach (o);
		s[6] = o->rain;
		s[7] = (float) (o->seed % 97) + 1.f;
		FPA_StormLean (o, s + 8);
		s[10] = o->flash * o->bolt;
		s[11] = o->boltseed;
		s[12] = o->at[0] + o->flashat[0];
		s[13] = o->at[1] + o->flashat[1];
		s[14] = o->flashat[2];
		s[15] = o->flash;
		n++;
	}
	if (n)
	{
		GL_Uniform4fvFunc (4, n * 4, v);
		GL_BindNative (GL_TEXTURE17, GL_TEXTURE_3D, fpa_stormshape);
		GL_BindNative (GL_TEXTURE18, GL_TEXTURE_3D, fpa_stormlight);
	}
	GL_Uniform1iFunc (36, n);
	GL_Uniform1fFunc (37, FPA_StormRise ());
	GL_BindNative (GL_TEXTURE21, GL_TEXTURE_2D_ARRAY, fpa_cloudmap);
	if (fpa_fieldshape)
	{
		GL_BindNative (GL_TEXTURE19, GL_TEXTURE_3D, fpa_fieldshape);
		GL_BindNative (GL_TEXTURE20, GL_TEXTURE_3D, fpa_fieldlight);
	}
}

/*
=============
FPA_DrawStarNames

For testing (user, 2026-12-25), from the Esc menu, off at every start: the names
of the constellations and the brightest stars, on those now over the horizon that
the ground and houses don't hide. Not part of the game
=============
*/
void FPA_DrawStarNames (void)
{
	const double lat = DEG2RAD (FPA_LATITUDE);
	const float *X = r_framedata.fpanight;
	vec3_t	pole = {0.f, (float) cos (lat), (float) sin (lat)}, Y, d, p, hit;
	float	dim = 8.f * q_max (1.f, floor (glheight / 720.f));
	char	line[32];
	int		i, j;

	if (!fpa_starnames.value || key_dest == key_menu || !cl.worldmodel || !X[3] || r_framedata.fpanightb[1] < 1.f)
		return;		// none with the sun up
	GL_SetCanvas (CANVAS_DEFAULT);
	CrossProduct (pole, X, Y);
	for (i = 0; i < (int) countof (fpa_skynames); i++)
	{
		double	ra = fpa_skynames[i].ra * 2.0 * M_PI / 65536.0, dec = fpa_skynames[i].dec * M_PI / 2.0 / 32767.0;
		float	c[4], x, y;
		mleaf_t	*leaf;

		for (j = 0; j < 3; j++)
			d[j] = (float) (cos (dec) * cos (ra) * X[j] + cos (dec) * sin (ra) * Y[j] + sin (dec) * pole[j]);
		FPA_Refract (d);
		if (d[2] < 0.03f)
			continue;
		VectorMA (r_refdef.vieworg, 16384.f, d, p);
		TraceLine (r_refdef.vieworg, p, hit);
		VectorMA (hit, -2.f, d, hit);
		leaf = Mod_PointInLeaf (hit, cl.worldmodel);
		if (leaf->contents != CONTENTS_SKY)
			continue;
		for (j = 0; j < 4; j++)
			c[j] = r_matviewproj[j] * p[0] + r_matviewproj[4 + j] * p[1] + r_matviewproj[8 + j] * p[2] + r_matviewproj[12 + j];
		if (c[3] <= 0.f || fabs (c[0]) > c[3] || fabs (c[1]) > c[3])
			continue;
		x = r_refdef.vrect.x + (0.5f + 0.5f * c[0] / c[3]) * r_refdef.vrect.width;
		y = r_refdef.vrect.y + (0.5f - 0.5f * c[1] / c[3]) * r_refdef.vrect.height;
		q_strlcpy (line, fpa_skynames[i].name, sizeof (line));
		if (!fpa_skynames[i].star)		// a constellation: gold, over its middle
		{
			x -= strlen (line) * dim * 0.5f;
			for (j = 0; line[j]; j++)
				line[j] |= 128;
		}
		else
			x += dim;
		Draw_StringEx (x, y - dim * 0.5f, dim, line);
	}
}

/*
=============
FPA_MakeStars

The real stars (fpa_stars.h) in one texture for the sky's shader: the sky as six
faces of a cube cut in squares, each the place and number of the stars in it, or so
near that their light reaches in; then the stars, which way each is and
its magnitude and color
=============
*/
#define FPA_STARSIDE	64		// squares along a face
#define FPA_STARWIDE	256		// the texture's width

static int FPA_StarSquare (const double *d)
{
	int		axis = fabs (d[0]) > fabs (d[1]) ? (fabs (d[0]) > fabs (d[2]) ? 0 : 2) : fabs (d[1]) > fabs (d[2]) ? 1 : 2;
	double	a = fabs (d[axis]);
	int		u = CLAMP (0, (int) ((d[(axis + 1) % 3] / a * 0.5 + 0.5) * FPA_STARSIDE), FPA_STARSIDE - 1);
	int		v = CLAMP (0, (int) ((d[(axis + 2) % 3] / a * 0.5 + 0.5) * FPA_STARSIDE), FPA_STARSIDE - 1);
	return ((axis * 2 + (d[axis] < 0.0)) * FPA_STARSIDE + v) * FPA_STARSIDE + u;
}

static void FPA_MakeStars (void)
{
	const int	squares = 6 * FPA_STARSIDE * FPA_STARSIDE;
	int			total = 0, pass, i, j, k, n, h;
	float		*tex = (float *) calloc (squares, 4 * sizeof (float));

	for (pass = 0; pass < 2; pass++)
	{
		if (pass)	// counted: now each square's place
		{
			for (i = 0, n = squares; i < squares; i++)
			{
				tex[i * 4] = (float) n;
				n += (int) tex[i * 4 + 1];
				tex[i * 4 + 1] = 0.f;
			}
			total = n;
			h = (total + FPA_STARWIDE - 1) / FPA_STARWIDE;
			tex = (float *) realloc (tex, h * FPA_STARWIDE * 4 * sizeof (float));
		}
		for (i = 0; i < FPA_NUMSTARS; i++)
		{
			double	a = fpa_stars[i][0] * 2.0 * M_PI / 65536.0, b = fpa_stars[i][1] * 0.5 * M_PI / 32767.0;
			double	d[3] = {cos (a) * cos (b), sin (a) * cos (b), sin (b)}, e[3];
			int		in[9];
			for (j = 0; j < 9; j++)	// 0.3 degrees round it
			{
				double x = (j % 3 - 1) * 0.0053, y = (j / 3 - 1) * 0.0053;
				e[0] = d[0] - sin (a) * x - cos (a) * sin (b) * y;
				e[1] = d[1] + cos (a) * x - sin (a) * sin (b) * y;
				e[2] = d[2] + cos (b) * y;
				in[j] = FPA_StarSquare (e);
				for (k = 0; k < j && in[k] != in[j]; k++)
					;
				if (k < j)
					continue;
				if (pass)
				{
					float *o = tex + 4 * ((int) tex[in[j] * 4] + (int) tex[in[j] * 4 + 1]);
					o[0] = (float) d[0];
					o[1] = (float) d[1];
					o[2] = (float) d[2];
					o[3] = (float) ((fpa_stars[i][2] + 200) * 512 + CLAMP (0, fpa_stars[i][3] + 100, 511));
				}
				tex[in[j] * 4 + 1] += 1.f;
			}
		}
	}
	glGenTextures (1, &fpa_startexture);
	GL_BindNative (GL_TEXTURE23, GL_TEXTURE_2D, fpa_startexture);
	GL_ObjectLabelFunc (GL_TEXTURE, fpa_startexture, -1, "fpa stars");
	glTexImage2D (GL_TEXTURE_2D, 0, GL_RGBA32F, FPA_STARWIDE, (total + FPA_STARWIDE - 1) / FPA_STARWIDE, 0, GL_RGBA, GL_FLOAT, tex);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	free (tex);
}

/*
=============
FPA_LightKept

The light that is kept (probes, haze, grass, straw), a share of it looked at again (FPA_LightClock),
and some more of the next window (FPA_ApartFrame). There is little of it, but its rays are long, and
the whole card stood still until the last of them was in. So it is done beside the drawing of the
world, with nothing waiting for it: the next frame's drawing reads it.
=============
*/
void FPA_LightKept (void)
{
	FPA_UpdateProbes ();
	if (fpa_numgrasspatches && !fpa_grassdark && glprogs.fpa_grasslight && fpa_grasskept)
	{
		GL_BindNative (GL_TEXTURE7, GL_TEXTURE_2D, fpa_grasstexture);
		GL_BindNative (GL_TEXTURE8, GL_TEXTURE_2D, fpa_snowtexture);
		FPA_LightGrass ();
	}
	if (fpa_straw.squares && fpa_straw.lit && glprogs.fpa_strawlight)
		FPA_LightStraw ();
	GL_BeginGroup ("fpa next light window");
	FPA_ApartFrame (FPA_PlantSeason (), true);
	GL_EndGroup ();
	if (fpa_grasstexture)
		GL_BindNative (GL_TEXTURE7, GL_TEXTURE_2D, fpa_grasstexture);
	if (fpa_snowtexture)
		GL_BindNative (GL_TEXTURE8, GL_TEXTURE_2D, fpa_snowtexture);
	if (fpa_spotbuffer)
		FPA_BindSpots ();
}

/*
=============
FPA_DrawSkyPicture
=============
*/
void FPA_DrawSkyPicture (void)
{
	int		x, y, w, h, pw, ph;
	float	tx = tanf (DEG2RAD (r_fovx) * 0.5f), ty = tanf (DEG2RAD (r_fovy) * 0.5f), v[12];

	if (!r_framedata.fpasun[3] || !glprogs.fpa_sky)
		return;
	if (!fpa_cloudshape)
		FPA_MakeCloudNoise ();
	if (!fpa_startexture)
		FPA_MakeStars ();
	FPA_SkyViewport (&x, &y, &w, &h);
	pw = (w + FPA_SKY_PIXEL - 1) / FPA_SKY_PIXEL;
	ph = (h + FPA_SKY_PIXEL - 1) / FPA_SKY_PIXEL;
	if (!fpa_skypicture || pw != fpa_skypicw || ph != fpa_skypich)
	{
		if (!fpa_skypicture)
			glGenTextures (1, &fpa_skypicture);
		GL_BindNative (GL_TEXTURE9, GL_TEXTURE_2D, fpa_skypicture);
		GL_ObjectLabelFunc (GL_TEXTURE, fpa_skypicture, -1, "fpa sky picture");
		glTexImage2D (GL_TEXTURE_2D, 0, GL_RGBA8, pw, ph, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
		fpa_skypicw = pw;
		fpa_skypich = ph;
	}

	v[0] = vpn[0];		v[1] = vpn[1];		v[2] = vpn[2];		v[3] = 0.f;
	v[4] = vright[0] * tx;	v[5] = vright[1] * tx;	v[6] = vright[2] * tx;	v[7] = 0.f;
	v[8] = vup[0] * ty;		v[9] = vup[1] * ty;		v[10] = vup[2] * ty;	v[11] = 0.f;

	GL_BeginGroup ("fpa sky");
	GL_BindNative (GL_TEXTURE7, GL_TEXTURE_3D, fpa_cloudshape);
	GL_BindNative (GL_TEXTURE8, GL_TEXTURE_3D, fpa_clouddetail);
	// first how much of the sun gets through the clouds
	if (!fpa_sunbuffer)
		fpa_sunbuffer = GL_CreateBuffer (GL_SHADER_STORAGE_BUFFER, GL_DYNAMIC_COPY, "fpa sun through the clouds", 16, NULL);
	FPA_BakeLowClouds ();
	FPA_BakeStorms ();
	GL_BindBufferRange (GL_SHADER_STORAGE_BUFFER, 6, fpa_sunbuffer, 0, 16);
	GL_UseProgram (glprogs.fpa_skysun);
	FPA_SetStorms ();
	GL_DispatchComputeFunc (1, 1, 1);
	GL_MemoryBarrierFunc (GL_SHADER_STORAGE_BARRIER_BIT);
	GL_UseProgram (glprogs.fpa_sky);
	FPA_SetStorms ();
	GL_Uniform4fvFunc (0, 3, v);
	GL_Uniform4fFunc (3, (float) pw, (float) ph, (float) w, (float) h);
	if (framebufs.scene.samples <= 1)
	{
		GL_MemoryBarrierFunc (GL_FRAMEBUFFER_BARRIER_BIT | GL_TEXTURE_FETCH_BARRIER_BIT);
		GL_BindNative (GL_TEXTURE0, GL_TEXTURE_2D, GL_NeedsSceneEffects () ? framebufs.scene.depth_stencil_tex : framebufs.composite.depth_stencil_tex);
		GL_Uniform1fFunc (38, gl_clipcontrol_able ? 0.f : 1.f);
	}
	else
		GL_Uniform1fFunc (38, -1.f);
	GL_BindImageTextureFunc (2, fpa_skypicture, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA8);
	GL_DispatchComputeFunc ((pw + 7) / 8, (ph + 7) / 8, 1);
	GL_MemoryBarrierFunc (GL_TEXTURE_FETCH_BARRIER_BIT | GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
	GL_BindNative (GL_TEXTURE9, GL_TEXTURE_2D, fpa_skypicture);
	GL_BindNative (GL_TEXTURE23, GL_TEXTURE_2D, fpa_startexture);
	GL_EndGroup ();
}

/*
=============
FPA_DrawHaze

Light seen in the air: the dust and smoke under a roof lit by the sun through
windows, doors and cracks and by the fire, and the glow round bright openings seen
from the dark (DESIGN.md "How our light should look"). Worked out at an eighth of
the picture's size each way from its depth, by the same rays as the surfaces'
light, smoothed, and laid over the picture. Only on maps with thin walls.
=============
*/
// whether the map has thin walls, windows or doors for the light to be traced through
qboolean FPA_ThinWalls (void)
{
	return fpa_numfine > 0;
}

qboolean FPA_HazeOn (void)
{
	return fpa_numfine && fpa_seentexture && fpa_light_trace.value && framebufs.scene.samples <= 1
		&& (fpa_haze.value > 0.f || fpa_glow.value > 0.f);
}

void FPA_DrawHaze (void)
{
	static GLuint	tex[4], fbo;
	static int		tw, th;
	qboolean		scene = GL_NeedsSceneEffects ();
	GLuint			color = scene ? framebufs.scene.color_tex : framebufs.composite.color_tex;
	GLuint			depth = scene ? framebufs.scene.depth_stencil_tex : framebufs.composite.depth_stencil_tex;
	float			tx = tanf (DEG2RAD (r_fovx) * 0.5f), ty = tanf (DEG2RAD (r_fovy) * 0.5f), v[12];
	int				i, x, y, w, h, pw, ph;

	if (!FPA_HazeOn () || fpa_seenold)
		return;
	FPA_SkyViewport (&x, &y, &w, &h);
	pw = (w + 7) / 8;
	ph = (h + 7) / 8;
	GL_BeginGroup ("fpa haze");
	if (pw != tw || ph != th)
	{
		for (i = 0; i < 4; i++)
		{
			if (tex[i])
				GL_DeleteNativeTexture (tex[i]);
			glGenTextures (1, &tex[i]);
			GL_BindNative (GL_TEXTURE0, GL_TEXTURE_2D, tex[i]);
			GL_ObjectLabelFunc (GL_TEXTURE, tex[i], -1, "fpa haze");
			GL_TexStorage2DFunc (GL_TEXTURE_2D, 1, GL_RGBA16F, pw, ph);
			glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
			glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
			glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
			glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		}
		tw = pw;
		th = ph;
	}
	GL_MemoryBarrierFunc (GL_FRAMEBUFFER_BARRIER_BIT | GL_TEXTURE_FETCH_BARRIER_BIT);

	for (i = 0; i < 3; i++)
	{
		v[i] = vpn[i];
		v[4 + i] = vright[i] * tx;
		v[8 + i] = vup[i] * ty;
	}
	v[3] = r_matproj[2];		// depth = [2] + [14] / how far ahead
	v[7] = v[11] = 0.f;
	GL_UseProgram (glprogs.fpa_haze);
	GL_Uniform4fFunc (0, (float) pw, (float) ph, (float) x, (float) y);
	GL_Uniform4fvFunc (1, 3, v);
	GL_Uniform4fFunc (4, r_matproj[14], gl_clipcontrol_able ? 1.f : 0.f, fpa_haze.value * 0.0035f, fpa_glow.value * 0.7f);
	GL_Uniform1iFunc (5, fpa_light_rest.value && fpa_airtexture);
	if (fpa_airtexture)
		GL_BindNative (GL_TEXTURE2, GL_TEXTURE_3D, fpa_airtexture);
	GL_BindNative (GL_TEXTURE0, GL_TEXTURE_2D, depth);
	GL_BindNative (GL_TEXTURE1, GL_TEXTURE_2D, color);
	GL_BindImageTextureFunc (4, tex[0], 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA16F);
	GL_BindImageTextureFunc (5, tex[1], 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA16F);
	GL_DispatchComputeFunc ((pw + 7) / 8, (ph + 7) / 8, 1);
	for (i = 0; i < 2; i++)
	{
		GL_MemoryBarrierFunc (GL_TEXTURE_FETCH_BARRIER_BIT | GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
		GL_UseProgram (glprogs.fpa_hazeblur[i]);
		GL_Uniform4fFunc (0, (float) pw, (float) ph, (float) x, (float) y);
		GL_BindNative (GL_TEXTURE0, GL_TEXTURE_2D, tex[i * 2]);
		GL_BindNative (GL_TEXTURE1, GL_TEXTURE_2D, tex[i * 2 + 1]);
		GL_BindImageTextureFunc (4, tex[2 - i * 2], 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA16F);
		GL_BindImageTextureFunc (5, tex[3 - i * 2], 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA16F);
		GL_DispatchComputeFunc ((pw + 7) / 8, (ph + 7) / 8, 1);
	}
	GL_MemoryBarrierFunc (GL_TEXTURE_FETCH_BARRIER_BIT);

	// over the picture, through a framebuffer without its depth, which is read here
	if (!fbo)
		GL_GenFramebuffersFunc (1, &fbo);
	GL_BindFramebufferFunc (GL_FRAMEBUFFER, fbo);
	GL_FramebufferTexture2DFunc (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color, 0);
	GL_UseProgram (glprogs.fpa_hazedraw);
	GL_SetState (GLS_BLEND_ALPHA | GLS_NO_ZTEST | GLS_NO_ZWRITE | GLS_CULL_NONE | GLS_ATTRIBS (0));
	GL_Uniform4fFunc (0, (float) pw, (float) ph, (float) x, (float) y);
	GL_Uniform4fFunc (1, r_matproj[2], r_matproj[14], gl_clipcontrol_able ? 1.f : 0.f, 0.f);
	GL_BindNative (GL_TEXTURE0, GL_TEXTURE_2D, tex[0]);
	GL_BindNative (GL_TEXTURE1, GL_TEXTURE_2D, tex[1]);
	GL_BindNative (GL_TEXTURE2, GL_TEXTURE_2D, depth);
	glDrawArrays (GL_TRIANGLES, 0, 3);
	GL_BindFramebufferFunc (GL_FRAMEBUFFER, scene ? framebufs.scene.fbo : framebufs.composite.fbo);
	GL_EndGroup ();
}

void FPA_SkyInit (void)
{
	Cvar_RegisterVariable (&fpa_sky);
	Cvar_RegisterVariable (&fpa_standgrass);
	Cvar_RegisterVariable (&fpa_hide);
	Cvar_RegisterVariable (&fpa_garden);
	Cvar_RegisterVariable (&fpa_turn);
	Cvar_RegisterVariable (&fpa_flowernear);
	Cvar_RegisterVariable (&fpa_timespeed);
	Cmd_AddCommand ("fpa_now", FPA_Now_f);
	Cvar_RegisterVariable (&fpa_weather);
	Cvar_RegisterVariable (&fpa_strength);
	Cvar_RegisterVariable (&fpa_windfrom);
	Cvar_RegisterVariable (&fpa_windspeed);
	Cvar_RegisterVariable (&fpa_temp);
	Cvar_RegisterVariable (&fpa_crust);
	Cvar_RegisterVariable (&fpa_hail);
	Cvar_RegisterVariable (&fpa_haillying);
	Cvar_RegisterVariable (&fpa_treepics);
	Cvar_RegisterVariable (&fpa_treefull);
	Cvar_RegisterVariable (&fpa_treeseen);
	Cvar_RegisterVariable (&fpa_snowdepth);
	Cvar_RegisterVariable (&fpa_ice);
	Cvar_RegisterVariable (&fpa_driftfrom);
	Cvar_RegisterVariable (&fpa_driftstrength);
	Cvar_RegisterVariable (&fpa_upwindfrom);
	Cvar_RegisterVariable (&fpa_upwindspeed);
	Cvar_RegisterVariable (&fpa_starnames);
	Cvar_RegisterVariable (&fpa_cloudtest);
	Cvar_RegisterVariable (&fpa_strike);
	Cvar_RegisterVariable (&fpa_stormtest);
	Cvar_RegisterVariable (&fpa_clouds);
}
