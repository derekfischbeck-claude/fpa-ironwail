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

void		FPA_WaterLoad (const byte *file, int size);	// what follows the heights in a .land file; none: dry
void		FPA_WaterFrame (float rain, float table);	// runs it on to now: how hard it rains 0-1, how high the ground water stands 0-1
void		FPA_DrawWater (void);
float		FPA_WaterZ (float x, float y);		// its surface there, FPA_NO_LAND where it is dry
qboolean	FPA_InWater (const vec3_t p);
qboolean	FPA_Float (edict_t *ent, float *rise);	// sv_user.c: how fast a swimmer is borne up or let down, units a second; false: no water of ours
float		FPA_WadeScale (edict_t *ent);	// how much of his pace a wader keeps
extern unsigned	fpa_watertexture;	// its surface, depth and speed at every corner

#endif
