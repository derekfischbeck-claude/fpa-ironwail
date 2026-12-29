/*
fpa_land.h: First-Person Angband: the land above ground (DESIGN.md "Digging the land above
ground"). A height at every corner of the ground's squares, 8 units (29 cm) apart, which the
player walks on, the light grid is filled from, the snow and grass lie on, and digging lowers.

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.
*/

#ifndef FPA_LAND_H
#define FPA_LAND_H

#define FPA_LAND_CELL	8
#define FPA_NO_LAND		-1e6f
#define FPA_LAND_PATCH	8			// squares a patch, as drawn

enum { FPA_EARTH, FPA_SAND, FPA_STONY, FPA_MATS, FPA_SNOW = 3 };	// how much of each shows at a corner, 0-255; the rest is turf. FPA_SNOW only of what is dug and thrown

typedef struct
{
	qboolean	on;
	qboolean	follows;			// a window of the wide land round the player, not a piece of its own
	char		name[MAX_QPATH];	// the map it belongs to
	int			w, h;				// squares along x and y
	float		org[2];				// the first corner
	float		(*v)[4];			// each corner's height, its slopes along x and y, its height as the map was made
	byte		(*mat)[4];
	float		*snow;				// how much higher the snow stands at each corner than it fell: what was thrown there
	float		highest;			// no land above this
	int			dirty[4];			// corners changed since the card had them: first x, y, last x, y
} fpaland_t;

extern fpaland_t	fpa_land;

void		FPA_LandLoad (const char *mapname, qboolean fresh);	// "maps/x.bsp"; fresh: as it was made, whatever was dug
void		FPA_LandFollow (const float *at);	// the window of fine land goes there: made at first, moved after
#define FPA_LAND_REACH	1280.f	// how far round the player such a window is drawn,
#define FPA_LAND_FADES	320.f	// going over into the wide land from so much nearer
void		FPA_LandShift (void *a, int size, int w, int h, int dx, int dy);	// a table of the window's: what was at dx, dy comes first
#define FPA_FEET	8.f
float		FPA_LandUnder (float x, float y, float r);	// the highest within r of it: what a body stands on (r FPA_FEET)
float		FPA_LandZ (float x, float y);	// how high the land is there, FPA_NO_LAND where there is none
void		FPA_LandSlope (float x, float y, float *out);	// its two slopes there
qboolean	FPA_LandTurned (float x, float y);	// it was dug or laid there
int			FPA_LandMat (float x, float y);	// what shows there most: -1 turf, else FPA_EARTH...
void		FPA_LandChanged (int x0, int y0, int x1, int y1);	// corners whose height or ground was changed
void		FPA_LandClip (vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end, trace_t *trace);	// world.c: the land in the way of a move
void		FPA_LandWalk (edict_t *ent, qboolean wasonground, const vec3_t from);	// sv_phys.c, after a walking body has moved
qboolean	FPA_LandStride (edict_t *ent, const vec3_t from, const vec3_t vel);	// sv_phys.c: on a steep place, but a foot can be set down past it
void		FPA_DrawClods (void);
int			FPA_IsClod (const struct entity_s *e);	// 2 one that has come to rest			// fpa_link.c FPA_AddThings: the earth thrown, and what lies and sticks
void		FPA_LandFrame (void);			// gl_rlight.c: what changed goes to the card and into the light
void		FPA_LandBind (void);
void		FPA_DrawPatches (const float (*patches)[4], int n, int each);	// patches of squares, by their first corners, each of them so many vec4s; the program places them
void		FPA_DrawLand (int pass);		// r_world.c, as the brush models: 0 depth, 1 spots found, 2 drawn

// fpa_far.c: the wide land round it, to the horizon
#define FPA_FAR_CELL	16		// units a square, the nearest ring's
extern qboolean	fpa_far;		// this map has it
struct qmodel_s;
void		FPA_FarStart (const struct qmodel_s *world);
float		FPA_FarZ (float x, float y);	// how high it is there
float		FPA_FarWater (float x, float y);	// the water over it, FPA_NO_LAND where it is dry
float		FPA_FarRun (float x, float y, float z, float *run);	// that where the land is so high, and how it runs, units a second
float		FPA_FarSoak (float x, float y, float top, float deep, float *near_);	// how high the ground water stands under land top high, so deep in a level meadow; how near open water is, 0-1
float		FPA_FarHigh (void);
void		FPA_FarMats (float x, float y, float z, byte *m);	// its ground, as fpa_land.mat
qboolean	FPA_FarApart (void);	// on a thread that has the heights kept (FPA_FarHold)
#define FPA_AIR_N	64		// squares each way, as the server's air has them (fpa-air.h FPA_AIR_M)
qboolean	FPA_FarAir (const float *mid, int water[FPA_AIR_N][FPA_AIR_N], int high[FPA_AIR_N][FPA_AIR_N]);
void		FPA_FarFrame (void);
void		FPA_DrawFar (void);
void		FPA_FarShadeUse (void);		// the hills' shadows for the trees' program
typedef struct { float thick, spruce, wet, size; } fpawood_t;	// how likely a tree is at a place, how much of the wood is spruce and pine, how wet it stands, how big they grow
const void	*FPA_FarHeld (void);		// that, and for a thread that shares its work
void		FPA_FarUse (const void *held);
void		FPA_FarHold (const float *mins, const float *maxs);	// for a thread of its own: the land's heights between them kept by it; NULL lets them go
float		FPA_FarGrows (float x, float y, float *straw, float *lush);	// how much grass would grow there, how dry it is, how near open water, 0-1
qboolean	FPA_FarWood (float x, float y, fpawood_t *w);	// false: no tree may stand there
qboolean	FPA_FarKinds (float x, float y, float s[8]);	// the way to the nearest road (0-1, 2); how much forest, fields, swamp, stone, hills, desert, 0-1

// fpa_trees.c: far trees, as flat pictures of themselves
struct entity_s;
void		FPA_WoodStart (const char *mapname);	// a map is opened: its woods and the things placed on it
void		FPA_TreesFrame (void);
qboolean	FPA_TreeFar (const struct entity_s *e, float dist);
void		FPA_DrawTrees (void);
void		FPA_WoodTake (float x, float y);	// the tree there is the map's own from now on
qboolean	FPA_WoodGone (float x, float y);
const char	*FPA_WoodName (int i);		// the woods' kinds, NULL after the last
void		FPA_WoodIn (const vec3_t mins, const vec3_t maxs, void (*thing) (const char *name, float x, float y, float z, float yaw, float size, qboolean tree));	// every tree of the woods between them
void		FPA_ThingsIn (const vec3_t mins, const vec3_t maxs, void (*thing) (const char *name, float x, float y, float z, float yaw, float size, qboolean tree));	// and what was placed there by hand
void		FPA_ThingLean (const char *name, float x, float y, float yaw, float size, float lean[2]);	// how what lies along the land leans, degrees
const char	*FPA_ThingName (int i);		// its models, NULL after the last
void		FPA_GrassLightUse (int unit);	// gl_rlight.c: the light on the ground round the player, for the wide land
void		FPA_LightBox (vec3_t mins, vec3_t maxs);	// gl_rlight.c: the light's grid, where they are models and no pictures

// fpa_link.c
// plants dug up and set in the ground again; a plant is its number, -1 none
int			FPA_PlantAt (const vec3_t eye, const vec3_t fwd, float reach);	// the one looked at
qboolean	FPA_PlantLoose (int i);		// its roots have been loosened somewhere
float		FPA_PlantBall (int i, float *at);	// how big the ball of its roots is; where it stands
void		FPA_PlantLoosen (int i, const vec3_t from);	// on the side of who stands there
int			FPA_PlantSide (int i, float *at, const vec3_t from);	// the side dug for a stroke at that place, which moves to the ring round it; -1 none there; 100 it is free
void		FPA_PlantCut (int i, int side);
void		FPA_PlantSway (int i, const vec3_t from, float degrees);
void		FPA_PlantTake (int i);
void		FPA_PlantSet (int i, float x, float y, float z);
qboolean	FPA_PlantUp (int i);		// it is being carried
void		FPA_PlantMoved (void);		// gl_rlight.c: the light's grid is made anew without it, or with it where it is now
int			FPA_BoatNext (int i, float *at, float *along, float *across);
void		FPA_StonesNear (float x0, float y0, float x1, float y1);
float		FPA_StoneZ (float x, float y);
void		FPA_StemClip (const vec3_t start, const vec3_t end, trace_t *trace);	// the trunks and fences in the way of something small
void		FPA_TrunkClip (const vec3_t start, const vec3_t mins, const vec3_t maxs, const vec3_t end, trace_t *trace);

// digging, one stroke of the shovel after another: +fpa_dig held, or +attack with the shovel
// equipped, which a tap of +fpa_dig does
void		FPA_DigInit (void);
void		FPA_DigFrame (edict_t *ent);	// fpa_link.c, every server frame
float		FPA_DigFraction (void);			// how far through a stroke the shovel in view is, 0-1; -1 at rest
float		FPA_ShovelFrame (void);			// its model's frame, digging or swung; -1 at rest
float		FPA_DigLean (void);				// how far a digger leans and steps in to the place, along the view
qboolean	FPA_ShovelAway (void);		// false: his hands are full
void		FPA_AxeAway (void);			// fpa_fell.c
float		FPA_AxeFrame (void);
float		FPA_AxeLean (void);
qboolean	FPA_AxeTurn (int way);		// the mouse wheel: the cut askew; false: no axe to turn
float		FPA_AxeRoll (void);			// the axe with it, degrees
void		FPA_AxeAside (float *right, float *up);
void		FPA_AxeSteps (float *velocity);	// he steps to where the cut is in reach
qboolean	FPA_AxeLeft (void);			// from his left: the model mirrored
float		FPA_AxeFade (float *was);
qboolean	FPA_AxeMode (void);			// chops, or swings as in a fight; false: it isn't in the hands
int			FPA_ShovelSkin (void);			// 1 snow on the blade

// fpa_body.c: his own body
void		FPA_BodyStart (void);
void		FPA_BodyEye (const vec3_t eye);
float		FPA_BodyArms (void);
void		FPA_BodyDraw (void);
void		FPA_BodyShade (void);
void		FPA_BodySun (void);
void		FPA_ShadowModels (entity_t **ents, int count);	// r_alias.c
const void	*FPA_BodyPose (const struct entity_s *e, size_t *size);

// gl_rlight.c
float		FPA_SnowBase (float x, float y);	// what the snow there lies on: the land, or a bridge over it
float		FPA_SkyOver (const vec3_t at);	// whether the sky is open over it, 0 or 1
void		FPA_GroundDust (const vec3_t at, float hard, float wide);	// what heavy things knock up off the ground there
float		FPA_SnowOver (float x, float y);	// how high the snow stands on the land there, trodden and dug as it is
float		FPA_SnowTake (float x, float y, float r, float deep);	// digs into it, deepest in the middle; how much that was
void		FPA_SnowLay (float x, float y, float vol);	// heaps some up
void		FPA_LandRelight (int x0, int y0, int x1, int y1);	// the light grid's columns round squares that changed

#endif
