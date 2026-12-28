/*
fpa.h: First-Person Angband. The engine talks to the Angband server
(fpa-server, a separate program) over a local socket: Angband decides the
rules, the engine moves, aims, animates and draws (DESIGN.md, "Connecting the
fork to the server").

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.
*/

#ifndef FPA_H
#define FPA_H

#define FPA_SQUARE		128		// map units a square (DESIGN.md Tuning 2)
#define FPA_HEIGHT		128		// floor to ceiling, as UZDoom's builder (WALL_H)
#define FPA_MAX_W		256
#define FPA_MAX_H		128
#define FPA_LEVEL_MAP	"fpa"	// the map name Angband's levels load under

// the level the server sent last (fpa_link.c)
typedef struct
{
	int		serial;			// counts levels; 0 before the first
	int		w, h, depth;
	int		px, py;			// the player's square
	char	terrain[FPA_MAX_W * FPA_MAX_H];	// row by row from the north, Angband's y
	byte	glow[FPA_MAX_W * FPA_MAX_H];
} fpalevel_t;

extern fpalevel_t	fpa_level;

// fpa_link.c
void		FPA_Init (void);
void		FPA_ServerFrame (void);		// host.c, after the world moves
void		FPA_AddThings (void);		// cl_main.c, the monsters' and objects' letters
float		FPA_MoveScale (void);		// sv_user.c: Angband's walking speed, 0 while held
qboolean	FPA_IsLevel (const char *modelname);	// a map built from Angband's level
void		FPA_DrawStarNames (void);	// fpa_link.c FPA_DrawPanel: the constellations' names, for testing
void		FPA_DrawPanel (void);		// gl_screen.c: the testing panel, over all
qboolean	FPA_PanelKey (int key);		// keys.c: a key pressed while it is open; true if it took it
void		FPA_DrawRing (void);		// gl_screen.c, with the crosshair: the energy ring
void		FPA_UseFire (void);	// E at a fixed light (the farmhouse's hearth): puts it out or lights it
float		FPA_FireAt (const vec3_t at);	// how high the fixed light there burns, 0-1; 1 if there is none
qboolean	FPA_FireEarth (const vec3_t at, float scoops);	// earth thrown there: true if it fell on a burning fire, and damped it
float		FPA_SwingFraction (float *strike);	// the swing's progress for the weapon in view, -1 at rest
qboolean	FPA_ThingPose (entity_t *e, int numframes, int *a, int *b, float *blend);	// a monster model's pose
int			FPA_Lights (float (*out)[8], int max, qboolean steady);	// gl_rlight.c: the lights standing in the level, nearest first, as gpulight_t: place, radius, color, falloff
int			FPA_PieceLights (float (*out)[8], int max);	// and of smashed torches still burning
qboolean	FPA_OpenAir (void);		// gl_rlight.c: this map lies under the open sky (no dungeon level or cave)
int			FPA_LightTable (float (*pos)[4], float (*color)[4], int max);	// gl_rlight.c: every light standing in the level by its number: place and reach (0: none), color now
qboolean	FPA_Crowns (float *out, int nx, int ny, const vec3_t origin, float cell, qboolean all);	// gl_rlight.c: what the props' leaves and branches keep off, by the column
void		FPA_PlantsLoad (const char *mapname);	// gl_rlight.c: a map's own trees, bushes and stones
void		FPA_PlantBits (const vec3_t mins, const vec3_t maxs, const float share[4], void (*put) (const vec3_t at, const byte *color));	// gl_rlight.c: every unit they fill
void		FPA_PropsMake (const vec3_t mins, const vec3_t maxs, int season);	// gl_rlight.c: the plants of the light's next grid
const void	*FPA_PropsUsed (void);		// for threads that share its work
void		FPA_PropsUse (const void *props);
void		FPA_PropsNext (void);		// in the thread that makes it: those are the ones
void		FPA_PropsTake (int season);	// and they are shown
int			FPA_PlantSeason (void);		// gl_rlight.c: the skin plants wear now, but for snow
int			FPA_SnowPosts (const vec3_t eye, float range, float *out, int max);	// gl_rlight.c: the props' posts within range, x y radius height each

// fpa_level.c
byte		*FPA_MakeModel (const char *name, int *size);	// gl_model.c: a model made in memory, or NULL
int			FPA_PieceSquare (int submodel, int *kind);	// the square a door or block piece sits on
void		FPA_Relight (void);			// fpa_link.c: squares glow now that didn't when the level was built, or no longer
void		FPA_CheckLevel_f (void);	// testing aid fpa_checklevel: the built map against the level
qboolean	FPA_HasFace (int ix, int iy, int face);	// gl_rlight.c: the square (iy north) is open and has that face: 0 +x, 1 -x, 2 +y, 3 -y (a wall facing that way), 4 the floor, 5 the ceiling
int			FPA_ShopDoors (float (*out)[5], int max);	// gl_rlight.c: the town's shop entrances: x y, the way out of each, how wide
#define FPA_PIECE_PANEL	0		// a door's panel, shown while the door is closed
#define FPA_PIECE_BLOCK	1		// a secret door's stone or rubble, a whole square

#endif
