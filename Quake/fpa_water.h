/*
fpa_water.h: First-Person Angband: water on the land (DESIGN.md "Water that flows"). How deep it
stands at every corner of the land's squares (fpa_land.h), and how it runs from one to the next.

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.
*/

#ifndef FPA_WATER_H
#define FPA_WATER_H

void		FPA_WaterStones (void);		// the stones of the land lie in it from now on
void		FPA_WaterLoad (const byte *file, int size);	// what follows the heights in a .land file; none: dry
void		FPA_WaterFrame (float rain, float table);	// runs it on to now: how hard it rains 0-1, how high the ground water stands 0-1
void		FPA_DrawWater (void);
// where the land follows the player (fpa_land.c FPA_LandFollow), by the corners of its window
void		FPA_WaterShift (int dx, int dy);	// what was at dx, dy comes first
void		FPA_WaterFill (int x0, int y0, int x1, int y1);	// as the map has it there, on the land as the map has it
void		FPA_WaterStirs (int x0, int y0, int x1, int y1);	// something moves it there
float		FPA_WaterIn (int i);				// how deep it stands
void		FPA_WaterPut (int i, float deep);
float		FPA_WaterZ (float x, float y);		// its surface there, FPA_NO_LAND where it is dry
float		FPA_WaterDeep (float x, float y, float *run);	// how deep, and how it runs east and north, units a second (run may be NULL)
qboolean	FPA_InWater (const vec3_t p);
qboolean	FPA_Float (edict_t *ent, int way, float *rise);	// sv_user.c: how fast a swimmer is borne up or let down, units a second; false: no water of ours
float		FPA_WadeScale (edict_t *ent);	// how much of his pace a wader keeps
void		FPA_WaterRuns (edict_t *ent, float *run);	// sv_user.c: how the water round a body runs, east and north, units a second
void		FPA_WaterPush (edict_t *ent, float *vel);	// sv_user.c: and how it pushes one who stands in it
qboolean	FPA_WaterStruck (float *p, const float *vel, float size, float hard);	// the same of a crumb or a lump so many units wide (snow hard 0.4): it splashes by its size, speed and slant
qboolean	FPA_WaterHit (float *p, float hard);	// r_part.c: whether something falling is under water now: a ring goes out from there
void		FPA_WaterLit (const float *p, float sky, float *light);	// r_part.c: how much light falls there, roughly
extern unsigned	fpa_watertexture;	// its surface, depth and speed at every corner

#endif
