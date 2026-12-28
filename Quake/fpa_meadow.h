// fpa_meadow.h: First-Person Angband: standing grass past the light's window (fpa_meadow.c), and what it shares with gl_rlight.c's
#ifndef FPA_MEADOW_H
#define FPA_MEADOW_H

#define FPA_MAX_QUARTERS	2048
typedef struct
{
	fpaquarter_t	quarters[FPA_MAX_QUARTERS];
	int				num, yearlong;
	unsigned		seed;
	float			home[2];		// where the ground's patches are counted from
} fpatold_t;

typedef struct { int blades; float full, reach, coarse, px, dead, fallen, blown[2], blows; } fpablades_t;

qboolean	FPA_MeadowReady (void);
void		FPA_DrawMeadow (const fpablades_t *g);
void		FPA_MeadowStop (void);

// gl_rlight.c
int			FPA_GroundTold (fpatold_t *t, double *now);	// the weather that was; a number for it, 0 none yet; the time in quarter-days
byte		FPA_LandGrows (float x, float y, byte *how);
qboolean	FPA_GrassNear (const float *lo, const float *hi);	// all the grass between them is the window's
GLuint		FPA_GrassIndexes (int far_);
// fpa_far.c
void		FPA_FarGroundUse (int unit);	// its heights

#endif
