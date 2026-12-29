/*
fpa_link.c: First-Person Angband. The engine and the Angband server
(fpa-server, a separate program, GPLv2) talk over a local socket, one request
line out, reply lines back up to a line "done", with the same lines UZDoom
used (angband-server src/fpa/fpa-server.c, its header lists them). Angband
decides the rules; the engine moves, aims, animates and draws.

  fpa_connect       connect to 127.0.0.1:47390 (or -fpa_port) and start a new character
  fpa_use           Interact (E): take the stairs, open or close a door, put out a
                    wall torch or light it; held down, take the torch
                    (testing aid: fpa_use take, as if held)
  fpa_ask <line>    testing aid: send any request (GYM, JUMP, TUNE, WAKE ...)
  fpa_goto <x> <y> [yaw]  testing aid: stand on Angband's square x,y
  fpa_gotoprop <n> [squares] [side]  testing aid: stand beside prop n, facing it
  fpa_checklevel    testing aid: the built map against the level, square by square
  fpa_save <name>   testing aid until the game has its own saves: Angband's savefile and
  fpa_load <name>   where the clouds are; the sky carries on (DESIGN.md "Skies through a playthrough")
  fpa_testswing     testing aid: swing once, as if the attack button were pressed

Melee (DESIGN.md roadmap 9b/9c, "Connecting the fork to the server" step 2):
the attack button with a full ring (Angband's energy) swings; at the strike
the nearest seen monster within reach and a few degrees of the crosshair is
attacked through Angband (ATTACK), clean if the crosshair is on its body, an
edge swing if only near it; else a wall torch under the crosshair is smashed
(TORCH); nothing there is a swing at air (SWING).

Every 1/35 s of game time (UZDoom's tic, as the server counts) the player's
square, exact position and facing go to the server as TICK; Angband runs its
world for that time and sends what changed. A new level comes as FPA-LEVEL,
built in memory (fpa_level.c) and loaded as the map "fpa".

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.
*/

#include "quakedef.h"
#include "q_stdinc.h"
#include "arch_def.h"
#include "net_sys.h"
#include "fpa.h"
#include "fpa_land.h"
#include "fpa_water.h"
#include <sys/stat.h>

#define FPA_PORT		47390
#define FPA_TICRATE		35			// the server's tic (UZDoom's)
#define FPA_MAX_THINGS	1024		// Angband's level-monster-max (constants.txt)
#define FPA_MONSTER_SIZE	64		// a monster's letter, units tall
#define FPA_OBJECT_SIZE		32

extern cvar_t fpa_turn, fpa_weather, fpa_strength, fpa_timespeed, fpa_carried_light;	// gl_rlight.c, cl_main.c
extern float fpa_steady;	// gl_rlight.c
extern cvar_t fpa_hail, fpa_windfrom, fpa_windspeed, fpa_temp, fpa_snowdepth, fpa_ice, fpa_driftfrom, fpa_driftstrength;	// gl_rlight.c
extern cvar_t fpa_clouds, fpa_upwindfrom, fpa_upwindspeed;	// gl_rlight.c
extern double fpa_dayturns;			// gl_rlight.c: the server's calendar
extern int fpa_seasondays, fpa_moondays;

fpalevel_t			fpa_level;
extern int			fpa_builtserial;	// fpa_level.c
extern qboolean		keydown[MAX_KEYS];	// keys.c

static sys_socket_t	fpa_sock = INVALID_SOCKET;
static char			*fpa_reply;
static int			fpa_replycap;
static double		fpa_tickacc;		// game time not yet sent
static int			fpa_speed = 100;	// walking speed, percent of normal (the server's "speed")
static int			fpa_held;			// 1 paralysed, 2 knocked out: no walking
static qboolean		fpa_moved;			// Angband moved the player (a teleport)
static int			fpa_movedx, fpa_movedy;
static float		fpa_gotoyaw = -1;	// testing aid fpa_goto: the facing to take, or -1
static vec3_t		fpa_push;			// a blow's push still to give, units a second
static qboolean		fpa_piecesdirty;	// a door or block's square changed
static qboolean		fpa_dead;
static double		fpa_deadtime;

#define FPA_REACH			160		// units centre to centre: 1 1/4 squares (DESIGN.md 9b)
#define FPA_SLACK			8		// degrees either side of the crosshair
#define FPA_BODY_RADIUS		32		// a monster's body, units (UZDoom's FPA_Monster radius)
static int			fpa_energy = 100;	// the player's energy, 0-100 of a turn: the ring
static int			fpa_swingms = 360, fpa_strikems = 120;	// the server's "swing" line
static char			fpa_wielded[64];	// the weapon in hand, "none" after dropping it
static qboolean		fpa_swinging, fpa_struck;
static double		fpa_swingt;			// seconds into the swing
static qboolean		fpa_testswing;		// testing aid: swing once
static const char	fpa_swordmodel[] = "progs/v_longsword.mdl";	// precached by our QuakeC

typedef struct
{
	int			id;
	qboolean	used, seen;
	int			units;
	float		pos[2], target[2];
	float		speed;				// units a second
	qboolean	placed;
	char		model[64];
	int			skin;				// a model's skin; a letter has none
	int			scale;			// its size, in sixteenths (ENTSCALE_DEFAULT)
	float		yaw;				// a model's facing, degrees
	const struct fpaanims_s *anims;	// a model's animations, or NULL
	double		movetime;			// when it last moved
	float		phase;				// how far through its walk or run, 0-1
	double		atk_start, atk_strike;	// its attack: begun, and when the blow lands
	int			anim, frame;		// what it last showed: which animation, nearest frame
	int			fromframe;			// and the frame it is blending from
	double		switchtime;			// since a change of animation
	float		blendtime;			// and how long that blend takes
	const char	*weapon;			// a model held in its hand, or NULL
	int			sign;				// what it shows: fpa-wits.h FPA_SIGN_*, 0 for nothing
	double		signtime;			// since when
	qboolean	stowed;				// its weapon is put away
	double		stowtime;			// since when, or since it was drawn again
	qboolean	shown;				// its first sign has come
	qboolean	turned;				// its facing has been set
	qboolean	face;				// it keeps facing you, whichever way it goes
	entity_t	ent, held;
} fpathing_t;

static fpathing_t	fpa_monsters[FPA_MAX_THINGS], fpa_objects[FPA_MAX_THINGS];

// props: models the server places in the world (DESIGN.md "Props"), picture only
#define FPA_MAX_PROPS	1024	// the server sends 256 at most (its FPA_PROPS_MAX), a map of ours has its own
#define FPA_MAX_POSTS	2048
typedef struct
{
	char		name[32];
	float		origin[2], yaw, z;
	int			look;				// the skin its place gives it, -1 the season's
	int			size;				// an entity's scale; 0 as it was made
	float		trunk, trunkhigh;	// what stops a body: half its width, 0 nothing
	byte		sides, left[8], loose;	// its roots: how many sides they are dug on, 0 not begun; strokes left on each; those loosened, a bit each
	qboolean	up;					// it is carried
	float		lean[2], sway[2];	// degrees along the world's x and y: as it stands, and as the shovel rocks it
	int			fell;				// it has been cut: its piece (fpa_fell.c) and one, 0 none
	struct fellmesh_s	*mesh;		// then: how it looks
	float		turn[3][3];			// how it is turned
	qboolean	bare, moves;		// no crown over the ground; it falls or rolls
	entity_t	ent;
} fpaprop_t;

static fpaprop_t	fpa_propsets[2][FPA_MAX_PROPS], *fpa_props = fpa_propsets[0];	// those there now, and those of the grid being made (gl_rlight.c FPA_ApartFrame)

qboolean FPA_IsProp (const entity_t *e)
{
	if ((const byte *) e >= (const byte *) fpa_propsets && (const byte *) e < (const byte *) (fpa_propsets + 2))
	{	// (one that is carried or rocked moves)
		const fpaprop_t	*p = (const fpaprop_t *) ((const byte *) e - offsetof (fpaprop_t, ent));
		return !p->up && !p->moves && !p->sway[0] && !p->sway[1];
	}
	return FPA_IsClod (e) == 2;
}
int FPA_PropNumber (const entity_t *e)
{
	return (int) (((const byte *) e - (const byte *) fpa_propsets) / sizeof (fpaprop_t)) % FPA_MAX_PROPS;
}
static int			fpa_numprops;
static int			fpa_numown, fpa_nextprops;	// the map's own of them, the first; how many the next set has
static int			fpa_wears;			// the season their leaves show
static THREAD_LOCAL const fpaprop_t	*fpa_useprops;	// the thread that makes the next grid: the next set
static SDL_mutex	*fpa_crownlock;
static float		fpa_posts[FPA_MAX_POSTS][4];	// what stands in the snow: x, y, radius, height
static int			fpa_numposts = -1;			// -1 until worked out for these props
static qboolean		fpa_planted;				// they are the map's own (FPA_PlantsLoad)
static void			FPA_PlantsDress (void);
static void			FPA_DrawProps (void);
static void			FPA_FellClear (void);
static void			FPA_FellFrame (edict_t *ent);
static void			FPA_FellInit (void);
static int			FPA_FellPlaces (void);
static qboolean		FPA_FellDigs (const fpaprop_t *p);
static void			FPA_FellSet (const fpaprop_t *p);
static void			FPA_FellBits (const fpaprop_t *p, const byte *skin, const mdl_t *m, void (*put) (const vec3_t at, const byte *color));
float				FPA_FellZ (float x, float y);
float				FPA_AxeMark (const vec3_t **mark, const byte **seen, const float **from, int *num);

// lights: the torches on the dungeon's walls (the server's fpa-lights.c)
#define FPA_MAX_LIGHTS	256		// the server's FPA_LIGHTS_MAX
typedef struct
{
	qboolean	used, burning;
	qboolean	bracket;					// the torch taken or smashed: only its bracket is left
	float		origin[3], yaw, radius;		// the flame's middle
	float		share;						// of its light that is added to the picture
	float		bright;						// its flicker now, 1 its usual
	float		dist;						// from the eye
	fpaflame_t	flame;
	entity_t	torch, fire;
} fpalight_t;

static cvar_t		fpa_nearest_lights = {"fpa_nearest_lights", "24", CVAR_NONE};	// so many light the picture at once
static fpalight_t	fpa_lights[FPA_MAX_LIGHTS];
static int			fpa_nearlights[FPA_MAX_LIGHTS], fpa_numnear;	// nearest first
static qboolean		fpa_glowdirty;		// a square's glow changed
// what is left of the smashed ones (FPA_Smash)
#define FPA_MAX_PIECES	48
typedef struct {
	entity_t	ent, fire;
	fpaflame_t	flicker;
	vec3_t		pos, vel;
	vec3_t		axis, spin;			// along it toward its burnt end; turning about that, radians a second
	float		heat, flame;		// a burning head's, 1 to 0
	float		burn, size, tip;	// how many seconds it burns, how big its flame, how far along it
	float		wisp;				// its smoke and sparks still to come
	qboolean	used, still, landed;
} fpapiece_t;
static fpapiece_t	fpa_pieces[FPA_MAX_PIECES];
static int			fpa_usetorch = -1;	// the torch E was pressed at, till it is let go or held long enough
static double		fpa_usetime;
static void			FPA_LightLine (const char *line);
static qboolean		FPA_Ask (const char *request);
static void			FPA_DrawRadar (void);
static qboolean		FPA_RadarKey (int key);
static void			FPA_DrawLights (void);

/*
=============
The socket
=============
*/
static void FPA_Close (void)
{
	if (fpa_sock != INVALID_SOCKET)
		closesocket (fpa_sock);
	fpa_sock = INVALID_SOCKET;
}

// -fpa_port <n>: a test run's own server
static int FPA_Port (void)
{
	int i = COM_CheckParm ("-fpa_port");
	return (i && i < com_argc - 1) ? atoi (com_argv[i + 1]) : FPA_PORT;
}

static qboolean FPA_Connect (void)
{
	struct sockaddr_in	addr;
#ifdef _WIN32
	static qboolean		started;
	DWORD				timeout = 10000;	// a reply slower than this means the server is stuck
	WSADATA				wsa;
	if (!started && WSAStartup (MAKEWORD (2, 2), &wsa) == 0)
		started = true;
#else
	struct timeval		timeout = { 10, 0 };
#endif
	FPA_Close ();
	fpa_sock = socket (AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if (fpa_sock == INVALID_SOCKET)
		return false;
	setsockopt (fpa_sock, SOL_SOCKET, SO_RCVTIMEO, (const char *) &timeout, sizeof (timeout));
	memset (&addr, 0, sizeof (addr));
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl (INADDR_LOOPBACK);
	addr.sin_port = htons (FPA_Port ());
	if (connect (fpa_sock, (struct sockaddr *) &addr, sizeof (addr)) != 0)
	{
		FPA_Close ();
		return false;
	}
	return true;
}

// one request line; the reply lines before "done", or NULL if the server is gone
static const char *FPA_Request (const char *line)
{
	char	out[1024];
	int		len, sent, n, have = 0;

	if (fpa_sock == INVALID_SOCKET)
		return NULL;
	len = q_snprintf (out, sizeof (out), "%s\n", line);
	for (sent = 0; sent < len; sent += n)
		if ((n = send (fpa_sock, out + sent, len - sent, 0)) <= 0)
			goto gone;
	for (;;)
	{
		// a line that is exactly "done" ends it
		if (have >= 5 && !memcmp (fpa_reply + have - 5, "done\n", 5) && (have == 5 || fpa_reply[have - 6] == '\n'))
		{
			fpa_reply[have - 5] = 0;
			return fpa_reply;
		}
		if (have + 8192 + 1 > fpa_replycap)
		{
			fpa_replycap = q_max (fpa_replycap * 2, 65536);
			fpa_reply = (char *) realloc (fpa_reply, fpa_replycap);
		}
		if ((n = recv (fpa_sock, fpa_reply + have, 8192, 0)) <= 0)
			goto gone;
		have += n;
	}
gone:
	FPA_Close ();
	return NULL;
}

/*
=============
Things: the monsters and objects the player knows of, drawn as their letters
=============
*/
static byte FPA_PaletteIndex (const char *hex)
{
	int		rgb, i, best = 0, bestd = 1 << 30;
	byte	*p;
	if (sscanf (hex, "#%x", &rgb) != 1)
		return 15;
	for (i = 0; i < 255; i++)
	{
		int dr, dg, db, d;
		p = (byte *) &d_8to24table[i];
		dr = p[0] - ((rgb >> 16) & 255); dg = p[1] - ((rgb >> 8) & 255); db = p[2] - (rgb & 255);
		d = dr * dr * 3 + dg * dg * 4 + db * db * 2;
		if (d < bestd)
			bestd = d, best = i;
	}
	return (byte) best;
}

static fpathing_t *FPA_Thing (fpathing_t *list, int id, qboolean make)
{
	int i, free = -1;
	for (i = 0; i < FPA_MAX_THINGS; i++)
	{
		if (list[i].used && list[i].id == id)
			return &list[i];
		if (!list[i].used && free < 0)
			free = i;
	}
	if (!make || free < 0)
		return NULL;
	memset (&list[free], 0, sizeof (list[free]));
	list[free].used = true;
	list[free].id = id;
	return &list[free];
}

static void FPA_SquareCentre (int x, int y, float *out)
{
	out[0] = x * FPA_SQUARE + FPA_SQUARE / 2;
	out[1] = (fpa_level.h - 1 - y) * FPA_SQUARE + FPA_SQUARE / 2;
}

/*
The monsters drawn as models (by Angband's race name): each one a model and a skin of its
own, picked from its id, so it looks the same every time it's seen (user, 2026-12-21:
"picking a style, outfit and head at random when a mercenary appears"). The rest are
their letters.
*/
/*
A model family's animations, frames baked into the model (game/tools/human_anim.py, its
FRAMES: keep the two in step): each a first frame and a count; the walk and the run loop
over one cycle (two steps) whose length, in map units, keeps the planted foot still on the
floor; the attack's blow lands at its strike frame
*/
typedef struct fpaanims_s
{
	int		idle[2], walk[2], run[2], attack[2];
	int		signs[17][2];		// by sign: 0 unused, guard, point, call, left, right, beg,
								// sheathe (once), away (standing; moving, the two below), beckon, and
								// the peaceful ones: wave, eat, drink, scratch head, belly, offer, haggle
	int		away_walk[2], away_run[2];
	float	idle_seconds, walk_cycle, run_cycle;
	int		strike;
	float	recover;			// seconds from the blow to the end
	float	run_above;			// map units a second: faster than this, a run
} fpaanims_t;

// one for each way of holding a weapon: one-handed, the two-handed axe, the two-handed spear;
// with the weapon put away all are the same
#define FPA_PEACE_SIGNS	{290, 8}, {298, 12}, {310, 12}, {322, 8}, {330, 8}, {338, 8}, {346, 8}
static const fpaanims_t fpa_human_anims[3] =
{
	{{0, 24}, {24, 16}, {40, 12}, {52, 12}, {{0, 0}, {64, 8}, {72, 2}, {74, 4}, {78, 4}, {82, 4}, {262, 4}, {218, 8}, {234, 4}, {266, 8}, FPA_PEACE_SIGNS}, {238, 12}, {250, 12},
		4.f, 1.00f * 28.f, 2.22f * 28.f, 6, 0.45f, 3.f * 28.f},
	{{86, 8}, {94, 12}, {106, 12}, {118, 12}, {{0, 0}, {130, 8}, {138, 2}, {140, 4}, {144, 4}, {148, 4}, {262, 4}, {226, 8}, {234, 4}, {274, 8}, FPA_PEACE_SIGNS}, {238, 12}, {250, 12},
		4.f, 1.00f * 28.f, 2.22f * 28.f, 6, 0.55f, 3.f * 28.f},
	{{152, 8}, {160, 12}, {172, 12}, {184, 12}, {{0, 0}, {196, 8}, {204, 2}, {206, 4}, {210, 4}, {214, 4}, {262, 4}, {226, 8}, {234, 4}, {282, 8}, FPA_PEACE_SIGNS}, {238, 12}, {250, 12},
		4.f, 1.00f * 28.f, 2.22f * 28.f, 6, 0.45f, 3.f * 28.f},
};
// made with the left hand, the weapon still in the right (user, 2026-12-22): wave, eat, drink,
// scratch head, belly; and the head with the weapon's butt, rarely and only a small one (a dagger),
// which nobody carries yet
static const int fpa_easy_signs[6][2] = {{354, 8}, {362, 12}, {374, 12}, {386, 8}, {394, 8}, {402, 8}};
static const float fpa_sign_seconds[17] = {1.f, 3.f, 0.7f, 0.5f, 0.6f, 0.6f, 0.45f, 1.f, 4.f, 0.8f,
	0.8f, 3.5f, 3.5f, 0.45f, 0.5f, 1.8f, 1.2f};	// a loop of each

// people differ in height (user, 2026-12-22: "some should be short, but some should be
// tall"): of 20, one 1.56 m, three 1.67, six 1.78 (the model's own), seven 1.89, three 2.00
static const byte fpa_human_heights[20] =
	{14, 15, 15, 15, 16, 16, 16, 16, 16, 16, 17, 17, 17, 17, 17, 17, 17, 18, 18, 18};

enum {FPA_ANIM_IDLE, FPA_ANIM_WALK, FPA_ANIM_RUN, FPA_ANIM_ATTACK, FPA_ANIM_AWAY_WALK, FPA_ANIM_AWAY_RUN, FPA_ANIM_SIGN,
	FPA_ANIM_EASY = FPA_ANIM_SIGN + 17};
enum {FPA_SIGN_BEG = 6, FPA_SIGN_SHEATHE, FPA_SIGN_AWAY, FPA_SIGN_BECKON, FPA_SIGN_WAVE,
	FPA_SIGN_OFFER = 15};	// fpa-wits.h

static const struct
{
	const char	*race;
	const char	*models[8];
	int			skins;
	const fpaanims_t *anims;	// one for each hold
	const byte	*heights;		// 20 sizes to pick from, in sixteenths of the model's
	struct {int hold; const char *model;} weapons[4];	// one in its hand, picked at random: a
								// model with the family's own frames, each with the weapon where
								// the hands are (human_anim.py weapon)
} fpa_looks[] =
{
	{"mean-looking mercenary", {"mercenary", "mercenary_cap", "mercenary_hat", "mercenary_hood",
		"mercenary_long", "mercenary_tied", "mercenary_curls", NULL}, 28, fpa_human_anims, fpa_human_heights,
		{{0, "progs/human_longsword.mdl"}, {0, "progs/human_longsword.mdl"}, {1, "progs/human_greataxe.mdl"},
		{2, "progs/human_longspear.mdl"}}},
};

static unsigned FPA_Mix (unsigned h)
{
	h ^= h >> 16; h *= 0x7feb352d; h ^= h >> 15; h *= 0x846ca68b; h ^= h >> 16;
	return h;
}

// true if race is drawn as a model: t's model and skin set from its id
static qboolean FPA_SetLook (fpathing_t *t, const char *race)
{
	int i, n;
	for (i = 0; i < (int) countof (fpa_looks); i++)
	{
		if (strcmp (race, fpa_looks[i].race))
			continue;
		for (n = 0; fpa_looks[i].models[n]; n++)
			;
		q_snprintf (t->model, sizeof (t->model), "progs/%s.mdl", fpa_looks[i].models[FPA_Mix (t->id) % n]);
		t->skin = FPA_Mix (t->id * 2654435761u + 1) % fpa_looks[i].skins;
		n = FPA_Mix (t->id * 2654435761u + 3) % 4;
		t->anims = fpa_looks[i].anims + fpa_looks[i].weapons[n].hold;
		t->weapon = fpa_looks[i].weapons[n].model;
		t->scale = fpa_looks[i].heights[FPA_Mix (t->id * 2654435761u + 2) % 20];
		return true;
	}
	return false;
}

static void FPA_SetLetter (fpathing_t *t, char glyph, const char *hex, int units)
{
	t->units = units;
	t->scale = ENTSCALE_DEFAULT;
	q_snprintf (t->model, sizeof (t->model), "fpa_glyph_%02x_%d_%d.spr", (byte) glyph, FPA_PaletteIndex (hex), units);
}

/*
monster <id> <x> <y> 0
monster <id> <x> <y> 1 <ms> <glyph> <#rrggbb> <name>
object <id> <x> <y> <glyph> <#rrggbb> <name>	(money a person dropped is named "purse")
body <id> <fx> <fy>
mood <id> <sign> <face>
gone monster|object <id>
*/
static void FPA_ThingLine (const char *line)
{
	int			id, x, y, seen, ms, fx, fy, n = 0;
	char		glyph, hex[16];
	fpathing_t	*t;

	if (sscanf (line, "monster %d %d %d %d %d %c %15s %n", &id, &x, &y, &seen, &ms, &glyph, hex, &n) >= 4)
	{
		t = FPA_Thing (fpa_monsters, id, true);
		if (!t)
			return;
		t->seen = seen == 1;
		FPA_SquareCentre (x, y, t->target);
		if (t->seen)
		{
			if (!n || !FPA_SetLook (t, line + n))
			{
				FPA_SetLetter (t, glyph, hex, FPA_MONSTER_SIZE);
				t->anims = NULL;
				t->weapon = NULL;
			}
			// a square in a turn, a little faster so it keeps up
			t->speed = FPA_SQUARE * 1200.f / q_max (ms, 50);
		}
	}
	else if (sscanf (line, "object %d %d %d %c %15s %n", &id, &x, &y, &glyph, hex, &n) >= 5)
	{
		t = FPA_Thing (fpa_objects, id, true);
		if (!t)
			return;
		t->seen = true;
		FPA_SquareCentre (x, y, t->target);
		FPA_SetLetter (t, glyph, hex, FPA_OBJECT_SIZE);
		if (n && !strcmp (line + n, "purse"))
			q_strlcpy (t->model, "progs/purse.mdl", sizeof (t->model));
		t->speed = FPA_SQUARE * 4.f;
	}
	else if (sscanf (line, "body %d %d %d", &id, &fx, &fy) == 3)
	{
		t = FPA_Thing (fpa_monsters, id, false);
		if (t)
		{
			t->target[0] = fx + 0.5f;
			t->target[1] = fpa_level.h * FPA_SQUARE - fy - 0.5f;
		}
	}
	else if (sscanf (line, "mood %d %d %d", &id, &x, &y) == 3)
	{
		if ((t = FPA_Thing (fpa_monsters, id, false)) != NULL)
		{
			x = CLAMP (0, x, (int) countof (fpa_sign_seconds) - 1);
			if (x != t->sign)
				t->signtime = cl.time;
			t->sign = x;
			t->face = y != 0;
			// giving up and bargaining take both hands: the weapon is put away first, and
			// drawn again after; the other peaceful signs leave it where it is
			if (x == FPA_SIGN_BEG || x == FPA_SIGN_SHEATHE || x == FPA_SIGN_AWAY || x >= FPA_SIGN_OFFER)
				y = true;
			else
				y = x >= FPA_SIGN_WAVE && t->stowed;
			if (y != t->stowed)
			{
				t->stowed = y;
				t->stowtime = t->shown ? cl.time : cl.time - 10.0;
			}
			t->shown = true;
		}
	}
	else if (sscanf (line, "windup %d %d", &id, &ms) == 2)
	{
		// its blows land ms from now: the attack's wind-up, timed to them
		if ((t = FPA_Thing (fpa_monsters, id, false)) != NULL)
		{
			t->atk_start = cl.time;
			t->atk_strike = cl.time + q_max (ms, 50) / 1000.0;
		}
	}
	else if (sscanf (line, "gone monster %d", &id) == 1)
	{
		if ((t = FPA_Thing (fpa_monsters, id, false)) != NULL)
			t->used = false;
	}
	else if (sscanf (line, "gone object %d", &id) == 1)
	{
		if ((t = FPA_Thing (fpa_objects, id, false)) != NULL)
			t->used = false;
	}
}

static void FPA_DrawList (fpathing_t *list, float dt)
{
	int			i;
	fpathing_t	*t;
	float		d[2], len, step, want;
	qmodel_t	*m;

	for (i = 0, t = list; i < FPA_MAX_THINGS; i++, t++)
	{
		if (!t->used || !t->seen || !t->model[0])
			continue;
		d[0] = t->target[0] - t->pos[0];
		d[1] = t->target[1] - t->pos[1];
		len = sqrt (d[0] * d[0] + d[1] * d[1]);
		step = t->speed * dt;
		if (!t->placed || len > 3 * FPA_SQUARE || len <= step)
		{
			t->pos[0] = t->target[0];
			t->pos[1] = t->target[1];
			t->placed = true;
		}
		else
		{
			t->pos[0] += d[0] / len * step;
			t->pos[1] += d[1] / len * step;
		}
		// a model faces the way it walks; standing, it turns to you
		if (len > 0.5f && len <= 3 * FPA_SQUARE)
			t->movetime = cl.time;
		if (t->anims && cl.time - t->movetime < 0.3)
		{
			// the gait's cycle at its pace over a turn (it moves a little faster than
			// that, then waits), so the feet keep step with the ground it covers
			// (a taller one's steps are longer)
			float pace = t->speed / 1.2f, stride = ENTSCALE_DECODE (t->scale);
			float cycle = pace > t->anims->run_above ? t->anims->run_cycle : t->anims->walk_cycle;
			// backing off, he steps backward
			qboolean back = t->face && d[0] * cos (DEG2RAD (t->yaw)) + d[1] * sin (DEG2RAD (t->yaw)) < -0.3f * len;
			t->phase = fmodf (t->phase + (back ? -1.f : 1.f) * pace * dt / stride / cycle + 1.f, 1.f);
		}
		if (len > step && len <= 3 * FPA_SQUARE && !t->face)
			want = RAD2DEG (atan2 (d[1], d[0]));
		else
			want = RAD2DEG (atan2 (r_refdef.vieworg[1] - t->pos[1], r_refdef.vieworg[0] - t->pos[0]));
		// a person turns, quickly; a letter always faces you
		if (t->anims && t->turned)
			t->yaw = anglemod (t->yaw + CLAMP (-540.f * dt, AngleDifference (want, t->yaw), 540.f * dt));
		else
			t->yaw = want;
		if (list == fpa_objects)
			t->yaw = (t->id * 137) % 360;	// a thing on the floor lies as it fell
		t->turned = true;
		m = Mod_ForName (t->model, false);
		if (!m || cl_numvisedicts >= MAX_VISEDICTS)
			continue;
		memset (&t->ent, 0, sizeof (t->ent));
		t->ent.model = m;
		t->ent.scale = t->scale;
		t->ent.origin[0] = t->pos[0];
		t->ent.origin[1] = t->pos[1];
		t->ent.origin[2] = 0.f;
		if (m->type == mod_alias)
		{
			t->ent.skinnum = t->skin;
			t->ent.angles[1] = t->yaw;
		}
		cl_visedicts[cl_numvisedicts++] = &t->ent;
		// its weapon: the same place, size and pose
		if (t->weapon && (m = Mod_ForName (t->weapon, false)) != NULL && cl_numvisedicts < MAX_VISEDICTS)
		{
			t->held = t->ent;
			t->held.model = m;
			t->held.skinnum = 0;
			cl_visedicts[cl_numvisedicts++] = &t->held;
		}
	}
}

/*
A monster model's pose for the renderer (r_alias.c): two frames and the blend between them,
from its own clock: the attack while it winds up and recovers, else the walk or run while
it moves, else the idle; a change of animation blends over a moment
*/
qboolean FPA_ThingPose (entity_t *e, int numframes, int *a, int *b, float *blend)
{
	const fpaanims_t *an;
	fpathing_t	*t;
	int			i, anim, first, count, f0;
	float		f;
	qboolean	loop = true;

	i = (int) (((byte *) e - (byte *) &fpa_monsters[0]) / (ptrdiff_t) sizeof (fpathing_t));
	if ((byte *) e < (byte *) fpa_monsters || i >= FPA_MAX_THINGS
		|| (&fpa_monsters[i].ent != e && &fpa_monsters[i].held != e) || !(an = fpa_monsters[i].anims)
		|| numframes < fpa_easy_signs[5][0] + fpa_easy_signs[5][1])
		return false;
	t = &fpa_monsters[i];

	if (t->atk_start > 0 && cl.time >= t->atk_start)
	{
		float wind = q_max ((float) (t->atk_strike - t->atk_start), 0.05f), el = (float) (cl.time - t->atk_start);
		anim = FPA_ANIM_ATTACK, first = an->attack[0], count = an->attack[1], loop = false;
		if (el < wind)
			f = el / wind * an->strike;
		else
			f = an->strike + (el - wind) / an->recover * (count - 1 - an->strike);
		if (f >= count - 1)
		{
			t->atk_start = 0;
			return FPA_ThingPose (e, numframes, a, b, blend);
		}
	}
	else if (t->weapon && cl.time - t->stowtime < (t->stowed ? 1.0 : 0.5))
	{
		// put away in a second, or drawn in half of one, the same backward
		float el = (float) (cl.time - t->stowtime);
		anim = FPA_ANIM_SIGN + FPA_SIGN_SHEATHE, first = an->signs[FPA_SIGN_SHEATHE][0], count = an->signs[FPA_SIGN_SHEATHE][1], loop = false;
		f = (t->stowed ? el : 1.f - el / 0.5f) * (count - 1);
	}
	else if (t->sign >= FPA_SIGN_WAVE && t->sign < FPA_SIGN_OFFER && t->weapon && !t->stowed)
	{
		int which = t->sign - FPA_SIGN_WAVE;
		anim = FPA_ANIM_EASY + which, first = fpa_easy_signs[which][0], count = fpa_easy_signs[which][1];
		f = fmodf ((float) (cl.time - t->signtime) / fpa_sign_seconds[t->sign], 1.f) * count;
	}
	else if (t->sign > 1 && !(t->sign == FPA_SIGN_AWAY && cl.time - t->movetime < 0.3))
	{
		// put away already, he stands with open hands till the next sign
		int sign = t->sign == FPA_SIGN_SHEATHE ? FPA_SIGN_AWAY : t->sign;
		anim = FPA_ANIM_SIGN + sign, first = an->signs[sign][0], count = an->signs[sign][1];
		f = fmodf ((float) cl.time / fpa_sign_seconds[sign], 1.f) * count;
	}
	else if (cl.time - t->movetime < 0.3)
	{
		qboolean run = t->speed / 1.2f > an->run_above;
		const int *gait = run ? an->run : an->walk;
		anim = run ? FPA_ANIM_RUN : FPA_ANIM_WALK;
		if (t->sign == FPA_SIGN_AWAY)
		{
			gait = run ? an->away_run : an->away_walk;
			anim = run ? FPA_ANIM_AWAY_RUN : FPA_ANIM_AWAY_WALK;
		}
		first = gait[0], count = gait[1];
		f = t->phase * count;
	}
	else if (t->sign == 1)
	{
		anim = FPA_ANIM_SIGN + 1, first = an->signs[1][0], count = an->signs[1][1];
		f = fmodf ((float) cl.time / fpa_sign_seconds[1] + (t->id % 7) / 7.f, 1.f) * count;
	}
	else
	{
		anim = FPA_ANIM_IDLE, first = an->idle[0], count = an->idle[1];
		f = fmodf ((float) cl.time / an->idle_seconds, 1.f) * count;
	}

	f0 = (int) f;
	*a = first + f0 % count;
	*b = first + (loop ? (f0 + 1) % count : q_min (f0 + 1, count - 1));
	*blend = f - f0;
	if (anim != t->anim)
	{
		// an unhurried gesture is taken up and dropped slower
		t->blendtime = anim >= FPA_ANIM_SIGN + FPA_SIGN_WAVE || t->anim >= FPA_ANIM_SIGN + FPA_SIGN_WAVE ? 0.35f : 0.15f;
		t->fromframe = t->frame;
		t->switchtime = cl.time;
		t->anim = anim;
	}
	t->frame = *blend < 0.5f ? *a : *b;
	if (cl.time - t->switchtime < t->blendtime)
	{
		*a = t->fromframe;
		*b = t->frame;
		*blend = (float) (cl.time - t->switchtime) / t->blendtime;
	}
	return true;
}

qboolean FPA_IsLevel (const char *modelname)
{
	return modelname && !strcmp (modelname, "maps/" FPA_LEVEL_MAP ".bsp");
}

void FPA_AddThings (void)
{
	static double last;
	float dt = (float) CLAMP (0.0, cl.time - last, 0.1);
	last = cl.time;
	if (fpa_planted && cls.signon == SIGNONS && cl.worldmodel && !FPA_IsLevel (cl.worldmodel->name))
	{
		FPA_PlantsDress ();
		FPA_DrawProps ();
	}
	FPA_DrawClods ();
	if (fpa_sock == INVALID_SOCKET || cls.signon != SIGNONS || !cl.worldmodel || !FPA_IsLevel (cl.worldmodel->name)
		|| fpa_builtserial != fpa_level.serial)
		return;
	FPA_DrawList (fpa_monsters, dt);
	FPA_DrawList (fpa_objects, dt);
	FPA_DrawProps ();
	FPA_DrawLights ();
}

/*
=============
Replies
=============
*/
// testing aid: fpa_holdsky 1 keeps the sky set by hand (fpa_turn, fpa_weather,
// fpa_snowdepth and the rest), not the server's
static cvar_t fpa_holdsky = {"fpa_holdsky", "0", CVAR_NONE};
static cvar_t fpa_body, fpa_shadow;		// fpa_body.c

static int fpa_roofsent = -1;	// what the server was last told: the player is under a roof
static qboolean fpa_setclock;	// a new game or a load: take the server's time as it is

static void FPA_Sky (const char *s)
{
	int		day, time, season, moon, weather, was, blend, flash, light, strength, wasstrength, sight;
	int		windfrom, wind, temp, snow, ice, driftfrom, drift, dayturns, seasondays, moondays, steady;
	double	turn;
	if (sscanf (s, "sky %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d", &day, &time, &season, &moon,
		&weather, &was, &blend, &flash, &light, &strength, &wasstrength, &sight, &windfrom, &wind, &temp, &snow, &ice,
		&driftfrom, &drift, &dayturns, &seasondays, &moondays, &steady) != 23 || dayturns < 1000)
		return;
	// the server's calendar: the day's length, the days of a season and of the moon
	fpa_dayturns = dayturns;
	fpa_seasondays = q_max (1, seasondays);
	fpa_moondays = q_max (1, moondays);
	// the engine's clock runs at the server's pace; it is set again only when
	// it has drifted (the time comes in thousandths of a day, 120 game turns)
	turn = day * fpa_dayturns + time * (fpa_dayturns / 1000.0);
	fpa_steady = fpa_holdsky.value ? -1.f : (float) steady;
	if (fpa_holdsky.value)
		return;
	if (fabs (turn - fpa_turn.value) > 300.0 || fpa_setclock)
	{
		fpa_setclock = false;
		Con_DPrintf ("FPA: clock set to turn %.0f (was %.0f)\n", turn, fpa_turn.value);
		Cvar_SetValueQuick (&fpa_turn, (float) turn);
	}
	if (fpa_weather.value != weather)
		Cvar_SetValueQuick (&fpa_weather, weather);
	if (fpa_strength.value != strength)
		Cvar_SetValueQuick (&fpa_strength, strength);
	// the wind, the temperature (sent in tenths of a degree), lying snow and ice
	if (fpa_windfrom.value != windfrom)
		Cvar_SetValueQuick (&fpa_windfrom, windfrom);
	if (fpa_windspeed.value != wind)
		Cvar_SetValueQuick (&fpa_windspeed, wind);
	if (fpa_temp.value != temp / 10.f)
		Cvar_SetValueQuick (&fpa_temp, temp / 10.f);
	if (fpa_snowdepth.value != snow)
		Cvar_SetValueQuick (&fpa_snowdepth, snow);
	if (fpa_ice.value != ice)
		Cvar_SetValueQuick (&fpa_ice, ice);
	if (fpa_driftfrom.value != driftfrom)
		Cvar_SetValueQuick (&fpa_driftfrom, driftfrom);
	if (fpa_driftstrength.value != drift)
		Cvar_SetValueQuick (&fpa_driftstrength, drift);
}

// the clouds the server's weather makes (each kind's cover, 0-100) and the
// wind high up (DESIGN.md "Every kind of cloud comes from the weather of the
// moment"; picture only)
static void FPA_Clouds (const char *s)
{
	int c[10], from, up;
	if (sscanf (s, "clouds %d %d %d %d %d %d %d %d %d %d %d %d", &c[0], &c[1], &c[2], &c[3], &c[4], &c[5], &c[6],
		&c[7], &c[8], &c[9], &from, &up) != 12)
		return;
	Cvar_Set ("fpa_clouds", va ("%d %d %d %d %d %d %d %d %d %d", c[0], c[1], c[2], c[3], c[4], c[5], c[6], c[7], c[8], c[9]));
	if (fpa_upwindfrom.value != from)
		Cvar_SetValueQuick (&fpa_upwindfrom, from);
	if (fpa_upwindspeed.value != up)
		Cvar_SetValueQuick (&fpa_upwindspeed, up);
}

// the text of a message line, past its style or code
static void FPA_Message (const char *line)
{
	const char *text = NULL;
	if (!strncmp (line, "msg ", 4))
		text = line + 4;
	else if (!strncmp (line, "msgx S ", 7))
		text = strchr (line + 7, ' ');	// past "<code>|<#rrggbb>|<ending>"
	else if (!strncmp (line, "msgx ", 5) && strlen (line) > 7)
		text = line + 7;
	else if (!strncmp (line, "cmsg ", 5) && strlen (line) > 7)
		text = line + 7;
	if (text)
	{
		while (*text == ' ')
			text++;
		Con_Printf ("%s\n", text);
	}
}

static void FPA_ClearThings (void)
{
	memset (fpa_monsters, 0, sizeof (fpa_monsters));
	memset (fpa_objects, 0, sizeof (fpa_objects));
	fpa_numprops = 0;
	fpa_planted = false;
	fpa_numposts = -1;
	memset (fpa_lights, 0, sizeof (fpa_lights));
	fpa_numnear = 0;
	fpa_usetorch = -1;
	memset (fpa_pieces, 0, sizeof (fpa_pieces));
}

/*
prop <model> <fx> <fy> <yaw>: the model progs/<model>.mdl (its .md3 in its
place), its origin in map units as body's (x / 128 the square, y running
south), its facing in degrees, 0 east, 90 north
*/
static void FPA_PropLine (const char *line)
{
	char		name[32];
	int			fx, fy, yaw;
	fpaprop_t	*p;

	if (sscanf (line, "prop %31s %d %d %d", name, &fx, &fy, &yaw) != 4 || fpa_numprops >= FPA_MAX_PROPS)
		return;
	p = &fpa_props[fpa_numprops++];
	memset (p, 0, sizeof (*p));
	q_strlcpy (p->name, name, sizeof (p->name));
	p->origin[0] = fx;
	p->origin[1] = fpa_level.h * FPA_SQUARE - fy;
	p->yaw = yaw;
	fpa_numposts = -1;
}

static float FPA_Rand (float lo, float hi)
{
	return lo + (hi - lo) * (rand () / (float) RAND_MAX);
}

// each prop's posts (progs/<model>.posts, made by make_viewmodel.py: a line a
// post, "x y radius height" in the model's units), turned and placed with it
static void FPA_FindPosts (void)
{
	int		i, n;
	float	x, y, r, h, c, s;
	char	path[64], *buf;
	const char *t;

	fpa_numposts = 0;
	for (i = 0; i < fpa_numprops; i++)
	{
		if (fpa_props[i].up || fpa_props[i].fell || !fpa_props[i].name[0])
			continue;
		q_snprintf (path, sizeof (path), "progs/%s.posts", fpa_props[i].name);
		buf = (char *) COM_LoadMallocFile (path, NULL);
		if (!buf)
			continue;
		c = cos (DEG2RAD (fpa_props[i].yaw));
		s = sin (DEG2RAD (fpa_props[i].yaw));
		for (t = buf; *t && fpa_numposts < FPA_MAX_POSTS; )
		{
			if (sscanf (t, "%f %f %f %f%n", &x, &y, &r, &h, &n) != 4)
				break;
			t += n;
			fpa_posts[fpa_numposts][0] = fpa_props[i].origin[0] + x * c - y * s;
			fpa_posts[fpa_numposts][1] = fpa_props[i].origin[1] + x * s + y * c;
			fpa_posts[fpa_numposts][2] = r;
			fpa_posts[fpa_numposts][3] = h;
			fpa_numposts++;
		}
		free (buf);
	}
}

int FPA_SnowPosts (const vec3_t eye, float range, float *out, int max)
{
	int		i, n = 0;
	float	dx, dy;

	if (fpa_numposts < 0)
		FPA_FindPosts ();
	for (i = 0; i < fpa_numposts && n < max; i++)
	{
		dx = fpa_posts[i][0] - eye[0];
		dy = fpa_posts[i][1] - eye[1];
		if (dx * dx + dy * dy > range * range)
			continue;
		memcpy (out + n * 4, fpa_posts[i], 4 * sizeof (float));
		n++;
	}
	return n;
}

/*
How much leaf and branch each tree or bush has over each spot, from its own model and
the skin it wears (a skin's clear holes let the rain by): for each 8 units square of the
model, how many layers of it a falling drop meets on the average, and their mean height
*/
#define FPA_CROWN_SIDE	96
#define FPA_CROWN_CELL	8.f
typedef struct
{
	char	name[32];
	int		skin;
	float	layers[FPA_CROWN_SIDE * FPA_CROWN_SIDE], up[FPA_CROWN_SIDE * FPA_CROWN_SIDE];
} fpacrown_t;
static fpacrown_t	**fpa_crowns;
static int			fpa_numcrowns;

/*
=============
FPA_ModelFile

A plant's model as it lies on the disk, kept: the thread that makes the light's grid reads its
leaves and may not open files (they share the pak's handle), so all of them are read as a map is
loaded
=============
*/
static byte *FPA_ModelFile (const char *name)
{
	static struct { char name[32]; byte *file; } files[512];
	static int	num;
	int			i;
	char		path[64];

	for (i = 0; i < num; i++)
		if (!strcmp (files[i].name, name))
			return files[i].file;
	if (fpa_useprops || num == (int) countof (files))
		return NULL;
	q_snprintf (path, sizeof (path), "progs/%s.mdl", name);
	files[num].file = COM_LoadMallocFile (path, NULL);
	q_strlcpy (files[num].name, name, sizeof (files[num].name));
	return files[num++].file;
}

static const fpacrown_t *FPA_CrownFind (const fpaprop_t *p)
{
	int			i, j, k, n, size;
	byte		*buf, *at, *skin;
	mdl_t		*m;
	stvert_t	*st;
	dtriangle_t	*tri;
	trivertx_t	*v;
	fpacrown_t	*c;
	float		clear;

	for (i = 0; i < fpa_numcrowns; i++)
		if (fpa_crowns[i]->skin == p->ent.skinnum && !strcmp (fpa_crowns[i]->name, p->name))
			return fpa_crowns[i];
	c = (fpacrown_t *) calloc (1, sizeof (*c));
	fpa_crowns = (fpacrown_t **) realloc (fpa_crowns, (fpa_numcrowns + 1) * sizeof (*fpa_crowns));
	fpa_crowns[fpa_numcrowns++] = c;
	q_strlcpy (c->name, p->name, sizeof (c->name));
	c->skin = p->ent.skinnum;
	buf = FPA_ModelFile (p->name);
	if (!buf)
		return c;
	m = (mdl_t *) buf;
	size = m->skinwidth * m->skinheight;
	at = buf + sizeof (*m);
	skin = at + 4 + CLAMP (0, c->skin, m->numskins - 1) * (size + 4);	// our own models: single skins, single frames
	at += m->numskins * (size + 4);
	st = (stvert_t *) at;
	tri = (dtriangle_t *) (st + m->numverts);
	at = (byte *) (tri + m->numtris) + 4 + sizeof (daliasframe_t);
	v = (trivertx_t *) at;
	for (i = 0; i < m->numtris; i++)
	{
		float	q[3][5], area;
		for (j = 0; j < 3; j++)
		{
			k = tri[i].vertindex[j];
			for (n = 0; n < 3; n++)
				q[j][n] = v[k].v[n] * m->scale[n] + m->scale_origin[n];
			q[j][3] = st[k].s + (st[k].onseam && !tri[i].facesfront ? m->skinwidth / 2 : 0);
			q[j][4] = st[k].t;
		}
		area = 0.5f * fabs ((q[1][0] - q[0][0]) * (q[2][1] - q[0][1]) - (q[2][0] - q[0][0]) * (q[1][1] - q[0][1]));
		n = CLAMP (1, (int) sqrt (area * 0.5f), 32);
		for (j = 0; j < n; j++)
			for (k = 0; k < n; k++)
			{	// even places over the triangle, as drops would meet it
				float	a = (j + 0.5f) / n, b = (k + 0.5f) / n, o[5];
				int		x, y, l;
				if (a + b > 1.f)
				{
					a = 1.f - a;
					b = 1.f - b;
				}
				for (l = 0; l < 5; l++)
					o[l] = q[0][l] + (q[1][l] - q[0][l]) * a + (q[2][l] - q[0][l]) * b;
				x = CLAMP (0, (int) o[3], m->skinwidth - 1);
				y = CLAMP (0, (int) o[4], m->skinheight - 1);
				if ((m->flags & MF_HOLEY) && skin[y * m->skinwidth + x] == 255)
					continue;
				x = (int) floor (o[0] / FPA_CROWN_CELL) + FPA_CROWN_SIDE / 2;
				y = (int) floor (o[1] / FPA_CROWN_CELL) + FPA_CROWN_SIDE / 2;
				if (x < 0 || y < 0 || x >= FPA_CROWN_SIDE || y >= FPA_CROWN_SIDE)
					continue;
				c->layers[y * FPA_CROWN_SIDE + x] += area / (n * n) / (FPA_CROWN_CELL * FPA_CROWN_CELL);
				c->up[y * FPA_CROWN_SIDE + x] += o[2] * area / (n * n) / (FPA_CROWN_CELL * FPA_CROWN_CELL);
			}
	}
	for (i = n = 0, clear = 0.f; i < FPA_CROWN_SIDE * FPA_CROWN_SIDE; i++)
		if (c->layers[i] > 0.f)
		{
			c->up[i] /= c->layers[i];
			clear += exp (-c->layers[i]);
			n++;
		}
	if (!fpa_useprops)
		Con_DPrintf ("FPA: crown %s skin %d: %d squares, %.0f%% open\n", c->name, c->skin, n, 100.f * clear / q_max (n, 1));
	return c;
}

static const fpacrown_t *FPA_CrownOf (const fpaprop_t *p)
{
	const fpacrown_t	*c;

	if (fpa_crownlock)
		SDL_LockMutex (fpa_crownlock);
	c = FPA_CrownFind (p);
	if (fpa_crownlock)
		SDL_UnlockMutex (fpa_crownlock);
	return c;
}

// for each column of the map three numbers: the first left alone, how many layers of leaf
// and branch are over it, and how high; false when nothing has changed (all: do it anyway)
qboolean FPA_Crowns (float *out, int nx, int ny, const vec3_t origin, float cell, qboolean all)
{
	static THREAD_LOCAL int	done, mark;
	const fpaprop_t	*props = fpa_useprops ? fpa_useprops : fpa_props;
	int			i, x, y, k, now = 0, n = q_max (1, (int) (cell / FPA_CROWN_CELL));
	int			num = cl.worldmodel && fpa_planted != FPA_IsLevel (cl.worldmodel->name) ? (fpa_useprops ? fpa_nextprops : fpa_numprops) : 0;	// no other map shows them

	for (i = 0; i < num; i++)
		now = now * 31 + props[i].ent.skinnum + (props[i].up || props[i].bare || !props[i].name[0] ? 1 : (int) props[i].origin[0] * 7 + (int) props[i].origin[1]);
	if (!all && done == num && mark == now)
		return false;
	done = num;
	mark = now;
	if (!out)
		return true;	// they are in it already
	for (i = 0; i < nx * ny; i++)
		out[i * 3 + 1] = out[i * 3 + 2] = 0.f;
	for (i = 0; i < num; i++)
	{
		const fpaprop_t		*p = &props[i];
		const fpacrown_t	*c = p->up || p->bare || !p->name[0] ? NULL : FPA_CrownOf (p);
		float	co = cos (DEG2RAD (p->yaw)), si = sin (DEG2RAD (p->yaw)), size = p->size ? p->size / (float) ENTSCALE_DEFAULT : 1.f, reach = FPA_CROWN_SIDE * FPA_CROWN_CELL * 0.5f * size;
		int		x0 = q_max (0, (int) ((p->origin[0] - reach - origin[0]) / cell)), x1 = q_min (nx - 1, (int) ((p->origin[0] + reach - origin[0]) / cell));
		int		y0 = q_max (0, (int) ((p->origin[1] - reach - origin[1]) / cell)), y1 = q_min (ny - 1, (int) ((p->origin[1] + reach - origin[1]) / cell));
		for (y = y0; y <= y1 && c; y++)
			for (x = x0; x <= x1; x++) for (k = 0; k < n * n; k++)
			{
				float	dx = origin[0] + (x + (k % n + 0.5f) / n) * cell - p->origin[0], dy = origin[1] + (y + (k / n + 0.5f) / n) * cell - p->origin[1], cs = FPA_CROWN_CELL * size, *o = out + (y * nx + x) * 3, l;
				int		a = (int) floor ((dx * co + dy * si) / cs) + FPA_CROWN_SIDE / 2, b = (int) floor ((dy * co - dx * si) / cs) + FPA_CROWN_SIDE / 2;
				if (a < 0 || b < 0 || a >= FPA_CROWN_SIDE || b >= FPA_CROWN_SIDE)
					continue;
				a += b * FPA_CROWN_SIDE;
				if ((l = c->layers[a] / (n * n)) <= 0.f)
					continue;
				o[2] = (o[2] * o[1] + c->up[a] * size * l) / (o[1] + l);
				o[1] += l;
			}
	}
	return true;
}

/*
=============
Plants and stones of a map of our own

maps/<name>.plants, written with the map (game/tools/make_farmhouse.py): a line each, "model x y
z yaw look", and of a trunk how wide and high it stops a body. Look: the skin its place gives it, or -1: the season's. They stand in the light's
grid too, leaf by leaf (FPA_PlantBits), so the sun falls through a crown in patches, a torch
throws a tree's shadow, and what the grid shows, a pond's mirror, has them. A trunk stops a body
(FPA_TrunkClip).
=============
*/
static void FPA_StonesLoad (void);
static void FPA_PropsWood (const char *name, float x, float y, float z, float yaw, float size, qboolean tree);
static fpaprop_t	*fpa_propsinto;		// the set that function adds to

void FPA_PlantsLoad (const char *mapname)
{
	char		path[MAX_QPATH], *buf;
	const char	*t;
	fpaprop_t	*p;
	int			n;

	FPA_FellClear ();
	if (FPA_IsLevel (mapname))
	{
		if (fpa_planted)
			fpa_numprops = 0;
		fpa_planted = false;
		return;
	}
	fpa_numprops = 0;
	fpa_numposts = -1;
	fpa_planted = true;
	COM_StripExtension (mapname, path, sizeof (path));
	q_strlcat (path, ".plants", sizeof (path));
	buf = (char *) COM_LoadMallocFile (path, NULL);
	for (t = buf; t && *t && fpa_numprops < FPA_MAX_PROPS; t += n)
	{
		p = &fpa_props[fpa_numprops];
		memset (p, 0, sizeof (*p));
		char	line[160];
		n = (int) strcspn (t, "\n");
		q_strlcpy (line, t, q_min (n + 1, (int) sizeof (line)));
		n += t[n] == '\n';
		if (sscanf (line, "%31s %f %f %f %f %d %f %f", p->name, &p->origin[0], &p->origin[1], &p->z, &p->yaw, &p->look, &p->trunk, &p->trunkhigh) < 6)
			break;
		fpa_numprops++;
	}
	free (buf);
	n = fpa_numprops;
	fpa_numprops = q_min (fpa_numprops, FPA_MAX_PROPS - FPA_FellPlaces ()) + FPA_FellPlaces ();		// nameless ones, for what is cut off the others
	if (n < fpa_numprops)
		memset (&fpa_props[n], 0, (fpa_numprops - n) * sizeof (*fpa_props));
	fpa_numown = fpa_numprops;
	fpa_wears = FPA_PlantSeason ();
	for (n = 0; n < fpa_numprops && fpa_props[n].name[0]; n++)
		FPA_ModelFile (fpa_props[n].name);
	if (fpa_far)
	{
		vec3_t	lo = {fpa_land.org[0] - 16.f, fpa_land.org[1] - 16.f, 0.f}, hi = {lo[0] + fpa_land.w * FPA_LAND_CELL + 32.f, lo[1] + fpa_land.h * FPA_LAND_CELL + 32.f, 0.f};	// (gl_rlight.c FPA_BuildLightGrid)
		FPA_WoodStart (mapname);
		for (n = 0; FPA_WoodName (n); n++)
			FPA_ModelFile (FPA_WoodName (n));
		for (n = 0; FPA_ThingName (n); n++)
			FPA_ModelFile (FPA_ThingName (n));
		// the light's first grid has them as each later one does (FPA_PropsMake)
		fpa_nextprops = fpa_numown;
		fpa_propsinto = fpa_props;
		FPA_ThingsIn (lo, hi, FPA_PropsWood);
		FPA_WoodIn (lo, hi, FPA_PropsWood);
		fpa_numprops = fpa_nextprops;
		FPA_PlantsDress ();
	}
	FPA_StonesLoad ();
}

// the skin each wears now. Plants: 0 summer, 1 autumn, 2 under snow, 5 spring, 6 bare winter;
// stones: 0 dry, 1 wet, 2 under snow, and what their place gives them
static int FPA_PropSkin (const fpaprop_t *p, int season)
{
	float		rain = r_framedata.fpaskyhorizon[3];
	qboolean	stone = !strncmp (p->name, "stone_", 6);

	if (fpa_snowdepth.value >= 3.f)
	{	// no snow lies on a stone the water stands over
		if (stone && p->ent.model && FPA_WaterZ (p->origin[0], p->origin[1])
			> p->z + p->ent.model->maxs[2] * 0.7f * (p->size ? p->size / (float) ENTSCALE_DEFAULT : 1.f))
			return p->look > 0 ? p->look : 1;
		return 2;
	}
	if (p->look >= 0)
		return p->look ? p->look : rain > 0.f;
	return stone ? rain > 0.f : season;
}

static void FPA_PlantsDress (void)
{
	int			i;

	for (i = 0; i < fpa_numprops; i++)
		fpa_props[i].ent.skinnum = FPA_PropSkin (&fpa_props[i], fpa_wears);
}

/*
=============
FPA_PropsMake, FPA_PropsNext, FPA_PropsTake

The plants of the light's next grid (gl_rlight.c FPA_ApartFrame): the map's own, and in a wide
land the trees of its woods and what was placed there (fpa_trees.c) that stand inside it, which are
models there and flat pictures elsewhere. Made, given to the thread that puts their leaves in the grid, and shown with it
=============
*/
static void FPA_PropsWood (const char *name, float x, float y, float z, float yaw, float size, qboolean tree)
{
	fpaprop_t	*p = &fpa_propsinto[fpa_nextprops];

	if (fpa_nextprops == FPA_MAX_PROPS)
		return;
	memset (p, 0, sizeof (*p));
	q_strlcpy (p->name, name, sizeof (p->name));
	p->origin[0] = x;
	p->origin[1] = y;
	p->z = z;
	p->yaw = yaw;
	p->look = -1;
	p->size = (int) (size * ENTSCALE_DEFAULT + 0.5f);
	p->trunk = tree ? 1.f : 0.f;		// (how wide: FPA_TrunkClip)
	FPA_ThingLean (name, x, y, yaw, size, p->lean);
	fpa_nextprops++;
}

void FPA_PropsMake (const vec3_t mins, const vec3_t maxs, int season)
{
	fpaprop_t	*next = fpa_propsets[fpa_props == fpa_propsets[0]];
	int			i;

	if (!fpa_crownlock)
		fpa_crownlock = SDL_CreateMutex ();
	memcpy (next, fpa_props, fpa_numown * sizeof (*next));
	fpa_nextprops = fpa_numown;
	fpa_propsinto = next;
	if (fpa_far)
	{	// (the placed first: if there is no room for all, it is the woods that go short)
		FPA_ThingsIn (mins, maxs, FPA_PropsWood);
		FPA_WoodIn (mins, maxs, FPA_PropsWood);
	}
	for (i = 0; i < fpa_nextprops; i++)
		next[i].ent.skinnum = FPA_PropSkin (&next[i], season);
}

void FPA_PropsNext (void)
{
	fpa_useprops = fpa_propsets[fpa_props == fpa_propsets[0]];
}

static void FPA_DrawProps (void);

void FPA_PropsTake (int season)
{
	int		i, n;

	for (i = n = 0; i < cl_numvisedicts; i++)	// this frame's list has the old ones, which may be written over from now on
		if ((const byte *) cl_visedicts[i] < (const byte *) fpa_propsets || (const byte *) cl_visedicts[i] >= (const byte *) (fpa_propsets + 2))
			cl_visedicts[n++] = cl_visedicts[i];
	cl_numvisedicts = n;
	memcpy (fpa_propsets[fpa_props == fpa_propsets[0]], fpa_props, fpa_numown * sizeof (*fpa_props));	// (dug up or set down meanwhile)
	fpa_props = fpa_propsets[fpa_props == fpa_propsets[0]];
	fpa_numprops = fpa_nextprops;
	for (i = fpa_numown; i < fpa_numprops; i++)		// (cut while this set was in the making)
		if (fpa_props[i].name[0] && FPA_WoodGone (fpa_props[i].origin[0], fpa_props[i].origin[1]))
			fpa_props[i].name[0] = 0;
	fpa_wears = season;
	FPA_PlantsDress ();
	if (fpa_far && FPA_ThingName (0))
		FPA_StonesLoad ();		// those placed near by now
	if (n < i)
		FPA_DrawProps ();
	FPA_Crowns (NULL, 0, 0, vec3_origin, 8.f, true);
}

// a length of fence placed on the map, from its post along its own x: a wall as high as its top rail
static void FPA_FenceClip (const fpaprop_t *p, const vec3_t start, const vec3_t mins, const vec3_t maxs, const vec3_t end, trace_t *trace)
{
	float	big = p->size / (float) ENTSCALE_DEFAULT, c = cos (DEG2RAD (p->yaw)), s = sin (DEG2RAD (p->yaw)), up = -(p->lean[0] * c + p->lean[1] * s), in = -1.f, out = 1.f;
	float	r = 0.5f * (maxs[0] - mins[0]) * (fabsf (c) + fabsf (s)), from[3], to[3], lo[3], hi[3], at;		// (a body is square)
	int		k, side = -1;

	for (k = 0; k < 2; k++)
	{
		const float	*v = k ? end : start;
		float		dx = v[0] + 0.5f * (mins[0] + maxs[0]) - p->origin[0], dy = v[1] + 0.5f * (mins[1] + maxs[1]) - p->origin[1], *o = k ? to : from;
		o[0] = dx * c + dy * s;
		o[1] = dy * c - dx * s;
		o[2] = v[2];
	}
	lo[0] = -3.f - r;
	hi[0] = 133.f * big + r;
	lo[1] = -3.f - r;
	hi[1] = 3.f + r;
	at = p->z + tan (DEG2RAD (up)) * CLAMP (0.f, from[0], 130.f * big);
	lo[2] = at - 30.f - maxs[2];
	hi[2] = at + 34.f * big - mins[2];
	for (k = 0; k < 3; k++)
	{
		float	d = to[k] - from[k], a, b;
		if (fabsf (d) < 1e-6f)
		{
			if (from[k] <= lo[k] || from[k] >= hi[k])
				return;
			continue;
		}
		a = ((d > 0.f ? lo[k] : hi[k]) - from[k]) / d;
		b = ((d > 0.f ? hi[k] : lo[k]) - from[k]) / d;
		if (a > in)
		{
			in = a;
			side = k;
		}
		out = q_min (out, b);
	}
	if (side < 0 || in < 0.f || in >= out || in >= trace->fraction)
		return;			// (whoever is in it already may leave)
	in = q_max (in - 0.03125f / q_max (fabsf (to[side] - from[side]), 0.03125f), 0.f);
	trace->fraction = in;
	for (k = 0; k < 3; k++)
		trace->endpos[k] = start[k] + (end[k] - start[k]) * in;
	r = to[side] > from[side] ? -1.f : 1.f;
	trace->plane.normal[0] = side == 0 ? r * c : side == 1 ? -r * s : 0.f;
	trace->plane.normal[1] = side == 0 ? r * s : side == 1 ? r * c : 0.f;
	trace->plane.normal[2] = side == 2 ? r : 0.f;
	trace->plane.dist = DotProduct (trace->endpos, trace->plane.normal);
}

/*
=============
FPA_TrunkClip

The trunks of the trees near by, the map's own and the woods': a move stops at
them (fpa_land.c FPA_LandClip)
=============
*/
void FPA_TrunkClip (const vec3_t start, const vec3_t mins, const vec3_t maxs, const vec3_t end, trace_t *trace)
{
	int		i, k;

	for (i = 0; i < fpa_numprops && fpa_planted; i++)
	{
		const fpaprop_t	*p = &fpa_props[i];
		qboolean	own = i < fpa_numown;
		float	high = own ? p->trunkhigh / 0.7f : p->ent.model ? p->ent.model->maxs[2] * p->size / ENTSCALE_DEFAULT : 0.f, r = own ? p->trunk : CLAMP (3.f, high * 0.022f, 11.f), in = -1.f, out = 1.f;
		float	lo[3] = {p->origin[0] - r - maxs[0], p->origin[1] - r - maxs[1], p->z - 30.f - maxs[2]}, hi[3] = {p->origin[0] + r - mins[0], p->origin[1] + r - mins[1], p->z + high * 0.7f - mins[2]};
		int		side = -1;
		if (!own && !strncmp (p->name, "fence", 5))
			FPA_FenceClip (p, start, mins, maxs, end, trace);
		if (!p->name[0] || p->up || !p->trunk)
			continue;
		for (k = 0; k < 3; k++)
		{
			float	d = end[k] - start[k], a, b;
			if (fabsf (d) < 1e-6f)
			{
				if (start[k] <= lo[k] || start[k] >= hi[k])
					break;
				continue;
			}
			a = ((d > 0.f ? lo[k] : hi[k]) - start[k]) / d;
			b = ((d > 0.f ? hi[k] : lo[k]) - start[k]) / d;
			if (a > in)
			{
				in = a;
				side = k;
			}
			out = q_min (out, b);
		}
		if (k < 3 || side < 0 || in < 0.f || in >= out || in >= trace->fraction)
			continue;		// (whoever is in it already may leave)
		in = q_max (in - 0.03125f / q_max (fabsf (end[side] - start[side]), 0.03125f), 0.f);
		trace->fraction = in;
		for (k = 0; k < 3; k++)
			trace->endpos[k] = start[k] + (end[k] - start[k]) * in;
		trace->plane.normal[0] = trace->plane.normal[1] = trace->plane.normal[2] = 0.f;
		trace->plane.normal[side] = end[side] > start[side] ? -1.f : 1.f;
		trace->plane.dist = DotProduct (trace->endpos, trace->plane.normal);
	}
}

/*
=============
Stones in their true shape

Every stone of the map's own is ground to walk, climb and stand on as it looks: the top of its
model, found once for each kind at points FPA_StoneShape sets out, is higher land where it lies
(fpa_land.c FPA_FootUnder). So what holds for the land holds for it: up to 45 degrees one walks, a ledge
as high as a step is stepped on, a steeper side is a wall. Under an overhang it is solid too.
=============
*/
#define FPA_MAX_STONES	512
typedef struct
{
	char		name[32];
	int			w, h;
	float		org[2], cell, reach;	// of the model's own space; how far it goes from its middle
	float		*top;					// w * h, FPA_NOSTONE where there is none
} fpastone_t;
typedef struct { const fpastone_t *shape; float at[3], c, s, reach; } fpalies_t;	// one that lies there: c and s turn and shrink a place into the model's space

#define FPA_NOSTONE		-1e6f
static fpalies_t		fpa_stones[FPA_MAX_STONES];
static const fpalies_t	*fpa_stonesnear[FPA_MAX_STONES];
static int				fpa_numstones, fpa_numstonesnear;

static const fpastone_t *FPA_StoneShape (const char *name)
{
	static fpastone_t	shapes[128];
	static int			num;
	fpastone_t			*f;
	int					i, j, k, x, y;
	byte				*buf;
	mdl_t				*m;
	dtriangle_t			*tri;
	trivertx_t			*v;
	float				lo[2], hi[2];

	for (i = 0; i < num; i++)
		if (!strcmp (shapes[i].name, name))
			return &shapes[i];
	buf = FPA_ModelFile (name);
	if (!buf || num == (int) countof (shapes))
		return NULL;
	f = &shapes[num++];
	q_strlcpy (f->name, name, sizeof (f->name));
	m = (mdl_t *) buf;
	tri = (dtriangle_t *) ((stvert_t *) (buf + sizeof (*m) + m->numskins * (m->skinwidth * m->skinheight + 4)) + m->numverts);	// our own models: single skins, single frames
	v = (trivertx_t *) ((byte *) (tri + m->numtris) + 4 + sizeof (daliasframe_t));
	for (k = 0; k < 2; k++)
	{
		lo[k] = 1e6f;
		hi[k] = -1e6f;
		for (i = 0; i < m->numverts; i++)
		{
			lo[k] = q_min (lo[k], v[i].v[k] * m->scale[k] + m->scale_origin[k]);
			hi[k] = q_max (hi[k], v[i].v[k] * m->scale[k] + m->scale_origin[k]);
		}
		f->org[k] = lo[k];
	}
	f->cell = CLAMP (0.5f, q_max (hi[0] - lo[0], hi[1] - lo[1]) / 80.f, 2.f);
	f->w = (int) ((hi[0] - lo[0]) / f->cell) + 2;
	f->h = (int) ((hi[1] - lo[1]) / f->cell) + 2;
	f->reach = sqrtf (q_max (lo[0] * lo[0], hi[0] * hi[0]) + q_max (lo[1] * lo[1], hi[1] * hi[1]));
	f->top = (float *) malloc (f->w * f->h * sizeof (float));
	for (i = 0; i < f->w * f->h; i++)
		f->top[i] = FPA_NOSTONE;
	for (i = 0; i < m->numtris; i++)
	{	// the grid's points that lie in it, seen from above
		float	q[3][3], area, a, b;
		int		box[4];
		for (j = 0; j < 3; j++)
			for (k = 0; k < 3; k++)
				q[j][k] = v[tri[i].vertindex[j]].v[k] * m->scale[k] + m->scale_origin[k] - (k < 2 ? f->org[k] : 0.f);
		area = (q[1][0] - q[0][0]) * (q[2][1] - q[0][1]) - (q[2][0] - q[0][0]) * (q[1][1] - q[0][1]);
		if (fabsf (area) < 1e-6f || (!strncmp (name, "boat_", 5) && q_min (q_min (q[0][2], q[1][2]), q[2][2]) > 70.f))		// (one walks under a yard and its sail)
			continue;
		for (k = 0; k < 2; k++)
		{
			box[k] = (int) (q_min (q_min (q[0][k], q[1][k]), q[2][k]) / f->cell);
			box[k + 2] = (int) (q_max (q_max (q[0][k], q[1][k]), q[2][k]) / f->cell) + 1;
		}
		for (y = box[1]; y <= q_min (box[3], f->h - 1); y++)
			for (x = box[0]; x <= q_min (box[2], f->w - 1); x++)
			{
				float	px = x * f->cell - q[0][0], py = y * f->cell - q[0][1], z;
				a = (px * (q[2][1] - q[0][1]) - py * (q[2][0] - q[0][0])) / area;
				b = (py * (q[1][0] - q[0][0]) - px * (q[1][1] - q[0][1])) / area;
				if (a < -0.001f || b < -0.001f || a + b > 1.001f)
					continue;
				z = q[0][2] + a * (q[1][2] - q[0][2]) + b * (q[2][2] - q[0][2]);
				f->top[y * f->w + x] = q_max (f->top[y * f->w + x], z);
			}
	}
	return f;
}

static void FPA_StonesLoad (void)
{
	int			i, boats;

	fpa_numstones = fpa_numstonesnear = 0;
	for (boats = 0; boats < 2; boats++)
	{
	for (i = 0; i < fpa_numprops && fpa_numstones < FPA_MAX_STONES; i++)
	{
		const fpaprop_t	*p = &fpa_props[i];
		fpalies_t		*l = &fpa_stones[fpa_numstones];
		float			big = p->size ? p->size / (float) ENTSCALE_DEFAULT : 1.f;
		if (strncmp (p->name, boats ? "boat_" : "stone_", boats ? 5 : 6) || !(l->shape = FPA_StoneShape (p->name)))
			continue;
		l->at[0] = p->origin[0];
		l->at[1] = p->origin[1];
		l->at[2] = p->z;
		l->c = cos (DEG2RAD (p->yaw)) / big;
		l->s = sin (DEG2RAD (p->yaw)) / big;
		l->reach = l->shape->reach * big;
		fpa_numstones++;
	}
	if (!boats)
		FPA_WaterStones ();		// (the water runs round stones, not round a boat)
	}
}

// those that reach into the box are the ones FPA_StoneZ asks, till the next call
void FPA_StonesNear (float x0, float y0, float x1, float y1)
{
	int			i;

	fpa_numstonesnear = 0;
	for (i = 0; i < fpa_numstones && fpa_planted; i++)
	{
		const fpalies_t	*l = &fpa_stones[i];
		if (l->at[0] + l->reach > x0 && l->at[0] - l->reach < x1 && l->at[1] + l->reach > y0 && l->at[1] - l->reach < y1)
			fpa_stonesnear[fpa_numstonesnear++] = l;
	}
}

// the highest stone over a place, FPA_NOSTONE if none lies there
float FPA_StoneZ (float x, float y)
{
	float		best = FPA_NOSTONE;
	int			i, j;

	for (i = 0; i < fpa_numstonesnear; i++)
	{
		const fpalies_t		*l = fpa_stonesnear[i];
		const fpastone_t	*f = l->shape;
		float	dx = x - l->at[0], dy = y - l->at[1], u = (dx * l->c + dy * l->s - f->org[0]) / f->cell, w = (dy * l->c - dx * l->s - f->org[1]) / f->cell, z = 0.f;
		int		a = (int) floorf (u), b = (int) floorf (w);
		if (a < 0 || b < 0 || a >= f->w - 1 || b >= f->h - 1)
			continue;
		u -= a;
		w -= b;
		for (j = 0; j < 4; j++)
		{
			float	t = f->top[(b + (j >> 1)) * f->w + a + (j & 1)];
			if (t == FPA_NOSTONE)
				break;
			z += t * (j & 1 ? u : 1.f - u) * (j >> 1 ? w : 1.f - w);
		}
		if (j < 4)		// its rim: the nearest point's
			z = f->top[(b + (w > 0.5f)) * f->w + a + (u > 0.5f)];
		if (z != FPA_NOSTONE)
			best = q_max (best, l->at[2] + z / sqrtf (l->c * l->c + l->s * l->s));
	}
	if (fpa_planted)
	{	// and the trunks that lie there
		float	z = FPA_FellZ (x, y);
		best = q_max (best, z);
	}
	return best;
}

/*
=============
FPA_StemClip

Trunks and fences in their true shape, for something small that flies (fpa_land.c "Thrown earth"):
the triangles of the model itself, a tree's only those round its stem (its .posts file), so
that what is thrown goes through the leaves.
=============
*/
typedef struct { char name[32]; int num; float (*tri)[3][3]; float reach, high; } fpastem_t;

static const fpastem_t *FPA_StemShape (const char *name)
{
	static fpastem_t	stems[256];
	static int			num;
	fpastem_t			*f;
	int					i, j, k;
	char				path[64], *posts;
	byte				*buf;
	mdl_t				*m;
	dtriangle_t			*tri;
	trivertx_t			*v;
	float				x = 0.f, y = 0.f, r = 1e6f, h = 1e6f;

	for (i = 0; i < num; i++)
		if (!strcmp (stems[i].name, name))
			return &stems[i];
	if (num == (int) countof (stems))
		return NULL;
	f = &stems[num++];
	q_strlcpy (f->name, name, sizeof (f->name));
	buf = FPA_ModelFile (name);
	if (!buf)
		return f;
	if (strncmp (name, "fence", 5))
	{
		q_snprintf (path, sizeof (path), "progs/%s.posts", name);
		posts = (char *) COM_LoadMallocFile (path, NULL);
		if (!posts || sscanf (posts, "%f %f %f %f", &x, &y, &r, &h) != 4 || r < 1.5f)
			r = 0.f;
		free (posts);
		if (!r)
			return f;
	}
	m = (mdl_t *) buf;
	tri = (dtriangle_t *) ((stvert_t *) (buf + sizeof (*m) + m->numskins * (m->skinwidth * m->skinheight + 4)) + m->numverts);
	v = (trivertx_t *) ((byte *) (tri + m->numtris) + 4 + sizeof (daliasframe_t));
	f->tri = (float (*)[3][3]) malloc (m->numtris * sizeof (*f->tri));
	for (i = 0; i < m->numtris; i++)
	{
		float	(*q)[3] = f->tri[f->num];
		for (j = 0; j < 3; j++)
		{
			float	wide;
			for (k = 0; k < 3; k++)
				q[j][k] = v[tri[i].vertindex[j]].v[k] * m->scale[k] + m->scale_origin[k];
			wide = r * 1.3f + 1.f + 0.1f * q_max (q[j][2], 0.f);		// (it may lean)
			if (q[j][2] > h || (q[j][0] - x) * (q[j][0] - x) + (q[j][1] - y) * (q[j][1] - y) > wide * wide)
				break;
		}
		if (j < 3)
			continue;
		for (j = 0; j < 3; j++)
		{
			f->reach = q_max (f->reach, sqrtf (q[j][0] * q[j][0] + q[j][1] * q[j][1]));
			f->high = q_max (f->high, q[j][2]);
		}
		f->num++;
	}
	return f;
}

void FPA_StemClip (const vec3_t start, const vec3_t end, trace_t *trace)
{
	int			i, j, k;

	for (i = 0; i < fpa_numprops && fpa_planted; i++)
	{
		const fpaprop_t	*p = &fpa_props[i];
		const fpastem_t	*f;
		float	big = p->size ? p->size / (float) ENTSCALE_DEFAULT : 1.f, c = cos (DEG2RAD (p->yaw)), s = sin (DEG2RAD (p->yaw));
		float	dx = start[0] - p->origin[0], dy = start[1] - p->origin[1], best = 1.f;
		vec3_t	a, b, d, n = {0.f, 0.f, 0.f};
		if (p->up || !p->name[0] || p->moves || (p->fell && (p->turn[2][2] < 0.99f || !p->trunk || start[2] > p->z + p->trunkhigh)) || dx * dx + dy * dy > 250.f * 250.f || !strncmp (p->name, "stone_", 6) || !(f = FPA_StemShape (p->name)) || !f->num)
			continue;
		if (dx * dx + dy * dy > (f->reach * big + 20.f) * (f->reach * big + 20.f) || start[2] > p->z + f->high * big + 20.f)
			continue;		// (a step is never longer than that)
		a[0] = (dx * c + dy * s) / big;
		a[1] = (dy * c - dx * s) / big;
		a[2] = (start[2] - p->z) / big;
		dx = end[0] - p->origin[0];
		dy = end[1] - p->origin[1];
		b[0] = (dx * c + dy * s) / big;
		b[1] = (dy * c - dx * s) / big;
		b[2] = (end[2] - p->z) / big;
		VectorSubtract (b, a, d);
		for (j = 0; j < f->num; j++)
		{	// Moller and Trumbore's
			vec3_t	e1, e2, h, q, t;
			float	det, u, w, at;
			VectorSubtract (f->tri[j][1], f->tri[j][0], e1);
			VectorSubtract (f->tri[j][2], f->tri[j][0], e2);
			CrossProduct (d, e2, h);
			det = DotProduct (e1, h);
			if (fabsf (det) < 1e-9f)
				continue;
			VectorSubtract (a, f->tri[j][0], t);
			u = DotProduct (t, h) / det;
			CrossProduct (t, e1, q);
			w = DotProduct (d, q) / det;
			at = DotProduct (e2, q) / det;
			if (u < 0.f || w < 0.f || u + w > 1.f || at < 0.f || at >= best)
				continue;
			best = at;
			CrossProduct (e1, e2, n);
			if (DotProduct (n, d) > 0.f)
				VectorInverse (n);
		}
		if (best >= 1.f || best >= trace->fraction)
			continue;
		VectorNormalize (n);
		trace->fraction = best;
		trace->ent = qcvm->edicts;
		for (k = 0; k < 3; k++)
			trace->endpos[k] = start[k] + (end[k] - start[k]) * best;
		trace->plane.normal[0] = n[0] * c - n[1] * s;
		trace->plane.normal[1] = n[1] * c + n[0] * s;
		trace->plane.normal[2] = n[2];
	}
}

/*
=============
FPA_PlantBits

Every unit a plant's or stone's surface passes through, for the light's grid; share: only strips of
the map, from what y, how wide, one of how many, which. Found by even
points over each triangle, those left out that the skin leaves clear.
=============
*/
// for the threads that share that work: what the one that started them uses; a map's models read before
const void *FPA_PropsUsed (void)
{
	int		i;

	for (i = 0; i < fpa_numprops && fpa_planted && !fpa_useprops; i++)
		if (fpa_props[i].name[0])
			FPA_ModelFile (fpa_props[i].name);
	return fpa_useprops;
}

void FPA_PropsUse (const void *props)
{
	fpa_useprops = (const fpaprop_t *) props;
}

void FPA_PlantBits (const vec3_t mins, const vec3_t maxs, const float share[4], void (*put) (const vec3_t at, const byte *color))
{
	int			i, j, k, l, n, size, season = FPA_PlantSeason ();
	char		was[32] = "";
	byte		*buf = NULL, *at, *skin = NULL;
	mdl_t		*m = NULL;
	stvert_t	*st = NULL;
	dtriangle_t	*tri = NULL;
	trivertx_t	*v = NULL;
	const fpaprop_t	*props = fpa_useprops ? fpa_useprops : fpa_props;
	int			num = fpa_useprops ? fpa_nextprops : fpa_numprops;

	for (l = 0; l < num && fpa_planted; l++)
	{
		const fpaprop_t	*p = &props[l];
		float		big = p->size ? p->size / (float) ENTSCALE_DEFAULT : 1.f, c = cos (DEG2RAD (p->yaw)) * big, s = sin (DEG2RAD (p->yaw)) * big;
		if (p->up || p->moves || !p->name[0])
			continue;
		if (fpa_far && (p->origin[0] < mins[0] - 400.f || p->origin[1] < mins[1] - 400.f || p->origin[0] > maxs[0] + 400.f || p->origin[1] > maxs[1] + 400.f))
			continue;
		if (strcmp (was, p->name))
		{
			q_strlcpy (was, p->name, sizeof (was));
			buf = FPA_ModelFile (p->name);
			if (!buf)
				continue;
			m = (mdl_t *) buf;
			size = m->skinwidth * m->skinheight;
			at = buf + sizeof (*m);
			skin = at + 4 + CLAMP (0, p->look >= 0 || !strncmp (was, "stone_", 6) ? 0 : season, m->numskins - 1) * (size + 4);	// our own models: single skins, single frames
			at += m->numskins * (size + 4);
			st = (stvert_t *) at;
			tri = (dtriangle_t *) (st + m->numverts);
			at = (byte *) (tri + m->numtris) + 4 + sizeof (daliasframe_t);
			v = (trivertx_t *) at;
		}
		if (!buf)
			continue;
		if (p->mesh)
		{
			FPA_FellBits (p, skin, m, put);
			continue;
		}
		for (i = 0; i < m->numtris; i++)
		{
			float	q[3][5], e[3];
			int		m2;
			for (j = 0; j < 3; j++)
			{
				float	o[3];
				n = tri[i].vertindex[j];
				for (k = 0; k < 3; k++)
					o[k] = v[n].v[k] * m->scale[k] + m->scale_origin[k];
				q[j][0] = p->origin[0] + o[0] * c - o[1] * s;
				q[j][1] = p->origin[1] + o[0] * s + o[1] * c;
				q[j][2] = p->z + o[2] * big;
				q[j][3] = st[n].s + (st[n].onseam && !tri[i].facesfront ? m->skinwidth / 2 : 0);
				q[j][4] = st[n].t;
			}
			j = (int) floorf ((q_min (q[0][1], q_min (q[1][1], q[2][1])) - 0.1f - share[0]) / share[1]);
			k = (int) floorf ((q_max (q[0][1], q_max (q[1][1], q[2][1])) + 0.1f - share[0]) / share[1]);
			n = (int) share[2];
			for (; j <= k && (j % n + n) % n != (int) share[3]; j++)
				;
			if (j > k)
				continue;		// another thread's
			VectorSubtract (q[1], q[0], e);		// about a unit apart along each of two sides
			n = CLAMP (1, (int) (VectorLength (e) * 1.3f), 600);
			VectorSubtract (q[2], q[0], e);
			m2 = CLAMP (1, (int) (VectorLength (e) * 1.3f), 600);
			for (j = 0; j < n; j++)
				for (k = 0; k < m2; k++)
				{
					float	a = (j + 0.33f) / n, b = (k + 0.33f) / m2, o[5];
					int		x, y, g;
					if (a + b > 1.f)
						break;
					for (g = 0; g < 5; g++)
						o[g] = q[0][g] + (q[1][g] - q[0][g]) * a + (q[2][g] - q[0][g]) * b;
					x = CLAMP (0, (int) o[3], m->skinwidth - 1);
					y = CLAMP (0, (int) o[4], m->skinheight - 1);
					g = skin[y * m->skinwidth + x];
					if ((m->flags & MF_HOLEY) && g == 255)
						continue;
					put (o, (const byte *) &d_8to24table[g]);
				}
		}
	}
}

/*
=============
Plants dug up

The user, 2026-12-27: "size of plant should dictate how much digging to remove it (should also be a
bit of randomness ...)", "digging around it in circle fashion", and first the shovel rocked in the
ground "to loosen the soil/roots". The roots hold on so many sides; each is loosened by whoever
stands there, then dug, some more than once. When none holds any more the next stroke lifts the
plant with the ball of its roots. Trees over PLANT_MOST are too big to carry.
=============
*/
#define PLANT_MOST	100.f		// units high, 3.6 m

static float FPA_PlantBig (const fpaprop_t *p)		// by its height, or what it spreads
{
	return p->ent.model ? q_max (p->ent.model->maxs[2], 0.8f * p->ent.model->maxs[0]) : 0.f;
}

static fpaprop_t *FPA_PlantOf (int i)
{
	return i >= 0 && i < fpa_numown && fpa_planted ? &fpa_props[i] : NULL;
}

static qboolean FPA_PlantDigs (const fpaprop_t *p)
{
	return p->ent.model && !p->up && (!p->fell || FPA_FellDigs (p)) && strncmp (p->name, "stone_", 6) && strncmp (p->name, "shed", 4) && strncmp (p->name, "house", 5) && strncmp (p->name, "fence", 5)
		&& p->ent.model->maxs[2] <= PLANT_MOST;
}

float FPA_PlantBall (int i, float *at)
{
	const fpaprop_t	*p = FPA_PlantOf (i);

	if (!p)
		return 0.f;
	at[0] = p->origin[0];
	at[1] = p->origin[1];
	at[2] = p->z;
	return CLAMP (4.f, 2.f + 0.17f * FPA_PlantBig (p), 17.f);
}

int FPA_PlantAt (const vec3_t eye, const vec3_t fwd, float reach)
{
	int		i, best = -1;
	float	t, at[3];

	for (i = 0; i < fpa_numown && fpa_planted; i++)
	{
		const fpaprop_t	*p = &fpa_props[i];
		float	ball, wide;
		if (fabsf (p->origin[0] - eye[0]) + fabsf (p->origin[1] - eye[1]) > 200.f || !FPA_PlantDigs (p))
			continue;
		ball = FPA_PlantBall (i, at);
		wide = CLAMP (5.f, p->ent.model->maxs[0] * 0.5f, 18.f);
		for (t = 4.f; t <= reach + ball; t += 2.f)
		{
			float	x = eye[0] + fwd[0] * t - at[0], y = eye[1] + fwd[1] * t - at[1], z = eye[2] + fwd[2] * t - at[2], r = z < 8.f ? q_max (wide, ball + (p->sides ? 22.f : 10.f)) : wide;
			if (z > -12.f && z < p->ent.model->maxs[2] && x * x + y * y < r * r)
			{
				reach = t - ball;
				best = i;
				break;
			}
		}
	}
	return best;
}

qboolean FPA_PlantLoose (int i)
{
	const fpaprop_t	*p = FPA_PlantOf (i);

	return p && p->loose;
}

qboolean FPA_PlantUp (int i)
{
	const fpaprop_t	*p = FPA_PlantOf (i);

	return p && p->up;
}

static float FPA_SideOff (const fpaprop_t *p, int side, float angle)	// degrees from a side's middle
{
	return fabsf (anglemod (side * 360.f / p->sides - angle + 180.f) - 180.f);
}

void FPA_PlantLoosen (int i, const vec3_t from)
{
	fpaprop_t	*p = FPA_PlantOf (i);
	int			k, digs, all = 0;
	float		angle;

	if (!p)
		return;
	if (!p->sides)
	{	// a weed one to three strokes, a bush some eight, no two alike; then the one that lifts it
		digs = CLAMP (1, (int) (2.2f * FPA_PlantBig (p) / 28.f * FPA_Rand (0.75f, 1.35f) + 0.5f), 12);
		p->sides = q_min (digs, 8);
		p->loose = 0;
		for (k = 0; k < 8; k++)
			p->left[k] = k < p->sides;
		for (k = p->sides; k < digs; k++)
			p->left[rand () % p->sides]++;
	}
	for (k = 0; k < p->sides; k++)
		all += p->left[k];
	angle = RAD2DEG (atan2 (from[1] - p->origin[1], from[0] - p->origin[0]));
	for (k = 0; k < p->sides; k++)		// three sides' worth or so at a time
		if (p->sides <= 3 || FPA_SideOff (p, k, angle) <= 65.f)
			p->loose |= 1 << k;
	Con_DPrintf ("FPA: %s loosened, sides %d loose %x, %d strokes to go\n", p->name, p->sides, p->loose, all);
}

int FPA_PlantSide (int i, float *at, const vec3_t from)
{
	const fpaprop_t	*p = FPA_PlantOf (i);
	float	ball, mid[3], x, y, angle, off = 1e6f;
	int		k, all = 0, side = -1;

	if (!p || !p->loose)
		return -1;
	ball = FPA_PlantBall (i, mid);
	for (k = 0; k < p->sides; k++)
		all += p->left[k];
	if (!all)
	{
		at[0] = mid[0];
		at[1] = mid[1];
		return 100;
	}
	x = at[0] - mid[0];
	y = at[1] - mid[1];
	if (x * x + y * y < ball * ball * 0.5f || x * (from[0] - mid[0]) + y * (from[1] - mid[1]) < 0.f)
	{	// at the plant itself, or past it (one looks at its stem, not its foot): this side of it
		x = from[0] - mid[0];
		y = from[1] - mid[1];
	}
	angle = RAD2DEG (atan2 (y, x));
	for (k = 0; k < p->sides; k++)
		if (p->left[k] && (p->loose >> k & 1) && FPA_SideOff (p, k, angle) < off)
		{
			off = FPA_SideOff (p, k, angle);
			side = k;
		}
	if (side < 0 || (p->sides > 3 && off > 65.f))
		return -1;		// round the other side
	angle = DEG2RAD (side * 360.f / p->sides);
	at[0] = mid[0] + cos (angle) * (ball + 9.f);
	at[1] = mid[1] + sin (angle) * (ball + 9.f);
	return side;
}

void FPA_PlantCut (int i, int side)
{
	fpaprop_t	*p = FPA_PlantOf (i);
	float		angle;

	if (!p || side >= p->sides || !p->left[side])
		return;
	p->left[side]--;
	Con_DPrintf ("FPA: %s side %d cut, %d left on it\n", p->name, side, p->left[side]);
	angle = DEG2RAD (side * 360.f / p->sides);		// it settles a little that way
	p->lean[0] = CLAMP (-7.f, p->lean[0] + cos (angle) * 2.5f, 7.f);
	p->lean[1] = CLAMP (-7.f, p->lean[1] + sin (angle) * 2.5f, 7.f);
}

void FPA_PlantSway (int i, const vec3_t from, float degrees)
{
	fpaprop_t	*p = FPA_PlantOf (i);
	float		x, y, d;

	if (!p)
		return;
	x = p->origin[0] - from[0];
	y = p->origin[1] - from[1];
	d = degrees * CLAMP (0.35f, 40.f / q_max (p->ent.model->maxs[2], 1.f), 1.f) / sqrtf (x * x + y * y + 1.f);
	p->sway[0] = x * d;
	p->sway[1] = y * d;
}

void FPA_PlantTake (int i)
{
	fpaprop_t	*p = FPA_PlantOf (i);

	if (!p)
		return;
	p->up = true;
	Con_DPrintf ("FPA: %s lifted\n", p->name);
	p->lean[0] = p->lean[1] = p->sway[0] = p->sway[1] = 0.f;
	fpa_numposts = -1;
	FPA_PlantMoved ();
}

void FPA_PlantSet (int i, float x, float y, float z)
{
	fpaprop_t	*p = FPA_PlantOf (i);

	if (!p)
		return;
	p->up = false;
	p->sides = p->loose = 0;
	p->origin[0] = x;
	p->origin[1] = y;
	p->z = z;
	if (p->fell)
		FPA_FellSet (p);
	Con_DPrintf ("FPA: %s set at %.0f %.0f %.0f\n", p->name, x, y, z);
	fpa_numposts = -1;
	FPA_PlantMoved ();
}

static void FPA_DrawProps (void)
{
	int			i;
	fpaprop_t	*p;
	char		path[64];

	for (i = 0, p = fpa_props; i < fpa_numprops; i++, p++)
	{
		if (!p->name[0])
			continue;
		if (!p->ent.model)
		{
			q_snprintf (path, sizeof (path), "progs/%s.mdl", p->name);
			p->ent.model = Mod_ForName (path, false);
			if (!p->ent.model)
				continue;
		}
		if (cl_numvisedicts >= MAX_VISEDICTS)
			return;
		p->ent.scale = p->size ? p->size : ENTSCALE_DEFAULT;
		p->ent.origin[0] = p->origin[0];
		p->ent.origin[1] = p->origin[1];
		p->ent.origin[2] = p->z;
		p->ent.angles[1] = p->yaw;
		{
			float	x = p->lean[0] + p->sway[0], y = p->lean[1] + p->sway[1], c = cos (DEG2RAD (p->yaw)), s = sin (DEG2RAD (p->yaw));
			if (p->up)
			{	// on the blade as it is carried (shovel_blend.py CARRY), its crown held away
				vec3_t	fwd, right, up;
				float	*o = cl_entities[cl.viewentity].origin;
				AngleVectors (cl.viewangles, fwd, right, up);
				for (int k = 0; k < 3; k++)
					p->ent.origin[k] = o[k] + (k == 2 ? cl.viewheight : 0.f) + fwd[k] * 30.f - right[k] * 9.f - up[k] * 13.f;
				x = cos (DEG2RAD (cl.viewangles[1] + 40.f)) * 40.f;
				y = sin (DEG2RAD (cl.viewangles[1] + 40.f)) * 40.f;
			}
			p->ent.angles[0] = -(x * c + y * s);
			p->ent.angles[2] = -(y * c - x * s);
			if (p->fell && !p->up)
			{	// any way at all (gl_rmain.c R_EntityMatrix)
				p->ent.angles[0] = RAD2DEG (asinf (CLAMP (-1.f, p->turn[2][0], 1.f)));
				p->ent.angles[1] = RAD2DEG (atan2f (p->turn[1][0], p->turn[0][0]));
				p->ent.angles[2] = RAD2DEG (atan2f (p->turn[2][1], p->turn[2][2]));
			}
		}
		cl_visedicts[cl_numvisedicts++] = &p->ent;
	}
}

/*
light <id> torch <fx> <fy> <yaw> <light>: a torch on the wall at that point (as
prop's), facing that way, as bright and far as a carried light of that value
(cl_main.c CL_CarriedLight), 0 when it is out; light <id> bracket ... 0: only its
bracket is left; gone light <id>. Its flame burns TORCH_OUT units
off the wall and TORCH_UP off the floor (polearms_blend.py walltorch).
*/
#define TORCH_OUT	11.f
#define TORCH_UP	82.f

/*
smash <id> <B|C|P>: that torch is struck off its bracket (fpa-lights.c fpa_smash_by).
It breaks in the picture only. A blunt blow bursts it: sparks, splinters, burning rags.
A blade cuts it in two: the head drops, the stub stays in the bracket. A point knocks it
off whole. All of it leaves the way the weapon is going as it strikes, turned with the
eye, meets the wall behind, falls, bounces, slides and lies there till the level is left;
what burns goes on burning for a few seconds, its light with it.
*/
static int			fpa_nextpiece;
static double		fpa_piecetime;

// how fast what strikes the torch is going: the weapon in view, else a missile
static void FPA_Blow (const fpalight_t *l, char how, vec3_t blow)
{
	vec3_t	forward, right, up;
	float	*v, each = 1000.f / fpa_strikems;
	int		k;

	if (!fpa_swinging)
	{
		blow[0] = -700.f * cos (DEG2RAD (l->yaw));
		blow[1] = -700.f * sin (DEG2RAD (l->yaw));
		blow[2] = 0.f;
		return;
	}
	AngleVectors (cl.viewangles, forward, right, up);
	v = cl.viewent.model && cl.viewent.model->type == mod_alias ? ((aliashdr_t *) Mod_Extradata (cl.viewent.model))->blow : vec3_origin;
	if (how == 'P' || !VectorLength (v))
	{	// a thrust, straight ahead
		VectorScale (forward, 700.f, blow);
		return;
	}
	for (k = 0; k < 3; k++)
		blow[k] = (forward[k] * v[0] - right[k] * v[1] + up[k] * v[2]) * each;
}

static void FPA_Smash (const fpalight_t *l, char how)
{
	static const struct { char how; const char *model; float along, tip, share, scatter, burn, size; } parts[] = {	// polearms_blend.py PIECES
		{'B', "progs/torchstave.mdl", 4.6f, 0.f, 0.08f, 0.05f},
		{'B', "progs/torchsplinter.mdl", 8.f, 0.f, 0.18f, 0.14f}, {'B', "progs/torchsplinter.mdl", 9.f, 0.f, 0.18f, 0.14f},
		{'B', "progs/torchsplinter.mdl", 11.f, 0.f, 0.18f, 0.14f},
		{'B', "progs/torchrag.mdl", 15.f, 0.5f, 0.16f, 0.17f, 1.7f, 0.5f}, {'B', "progs/torchrag.mdl", 17.f, 0.5f, 0.16f, 0.17f, 2.5f, 0.6f},
		{'B', "progs/torchrag.mdl", 18.5f, 0.5f, 0.16f, 0.17f, 1.7f, 0.5f}, {'B', "progs/torchrag.mdl", 20.f, 0.5f, 0.16f, 0.17f, 1.f, 0.4f},
		{'C', "progs/torchstub.mdl", 6.4f}, {'C', "progs/torchcut.mdl", 17.f, 2.f, 0.1f, 0.02f, 7.f, 1.f},
		{'P', "progs/torchwhole.mdl", 10.f, 9.f, 0.1f, 0.02f, 5.f, 1.f}};
	float	out[2] = {cos (DEG2RAD (l->yaw)), sin (DEG2RAD (l->yaw))}, lean = atan2 (7.4f, 20.f), speed;
	vec3_t	at, vel, blow, foot;
	int		i, k;

	FPA_Blow (l, how, blow);
	speed = VectorLength (blow);
	if (developer.value)
		Con_Printf ("FPA: torch struck, blow %g %g %g (%s, swinging %d)\n", blow[0], blow[1], blow[2], cl.viewent.model ? cl.viewent.model->name : "no weapon", fpa_swinging);
	foot[0] = l->origin[0] + out[0] * (3.6f - TORCH_OUT);
	foot[1] = l->origin[1] + out[1] * (3.6f - TORCH_OUT);
	foot[2] = 56.f;
	for (i = 0; i < (int) countof (parts); i++)
	{
		fpapiece_t	*p;
		if (parts[i].how != how)
			continue;
		p = &fpa_pieces[fpa_nextpiece++ % FPA_MAX_PIECES];
		memset (p, 0, sizeof (*p));
		p->used = true;
		p->ent.model = Mod_ForName (parts[i].model, false);
		p->axis[0] = out[0] * sin (lean);
		p->axis[1] = out[1] * sin (lean);
		p->axis[2] = cos (lean);
		VectorMA (foot, parts[i].along, p->axis, p->pos);
		p->still = parts[i].share <= 0.f;		// the stub, in its bracket
		for (k = 0; k < 3; k++)
			p->vel[k] = blow[k] * parts[i].share + FPA_Rand (-speed, speed) * parts[i].scatter;
		if (how == 'P')
			p->vel[2] += 60.f;					// up out of the ring
		CrossProduct (p->vel, p->axis, p->spin);	// struck below its middle
		VectorScale (p->spin, FPA_Rand (0.08f, 0.14f), p->spin);
		p->heat = parts[i].burn > 0.f && l->burning ? 1.f : 0.f;
		p->burn = parts[i].burn;
		p->size = parts[i].size;
		p->tip = parts[i].tip;
	}
	VectorCopy (l->origin, at);
	at[2] = how == 'B' ? TORCH_UP - 6.f : 68.f;
	VectorScale (blow, 0.12f, vel);
	R_FPAParticles (at, vel, speed * 0.1f, how == 'B' ? 40 : how == 'C' ? 10 : 4, pt_chip);
	at[2] = TORCH_UP - 5.f;
	R_FPAParticles (at, vel, 25.f, how == 'B' ? 16 : 5, pt_smoke);
	VectorScale (blow, 0.2f, vel);
	if (l->burning)
		R_FPAParticles (at, vel, speed * (how == 'B' ? 0.35f : 0.12f), how == 'B' ? 220 : how == 'C' ? 30 : 18, pt_spark);
}

// one step of a piece's fall, a side at a time: what stops it throws it back
static void FPA_PieceStep (fpapiece_t *p, float dt)
{
	vec3_t	to, hit, d;
	int		k;

	p->vel[2] -= 275.f * dt;	// 28 units a metre
	for (k = 0; k < 3; k++)
	{
		float	go = p->vel[k] * dt, body = go < 0.f ? -1.6f : 1.6f;
		VectorCopy (p->pos, to);
		to[k] += go + body;
		TraceLine (p->pos, to, hit);	// zeros if it meets nothing
		if (!hit[0] && !hit[1] && !hit[2])
		{
			p->pos[k] += go;
			continue;
		}
		if (fabs (p->vel[k]) > 60.f)
		{	// it is thrown into a roll over what it met
			vec3_t n = {0.f, 0.f, 0.f}, roll;
			n[k] = go < 0.f ? 1.f : -1.f;
			CrossProduct (n, p->vel, roll);
			for (int j = 0; j < 3; j++)
				p->spin[j] = 0.4f * p->spin[j] + roll[j] / 14.f;
			if (p->heat > 0.f)
			{
				VectorScale (n, 45.f, n);
				R_FPAParticles (p->pos, n, 70.f, (int) (22 * p->size), pt_spark);
			}
		}
		if (k == 2 && go < 0.f)
		{
			p->landed = true;
			if (p->vel[2] > -45.f)
				p->vel[2] = 0.f;
			p->vel[0] *= p->vel[2] ? 0.7f : 1.f - q_min (1.f, 5.f * dt);	// a bounce, then sliding
			p->vel[1] *= p->vel[2] ? 0.7f : 1.f - q_min (1.f, 5.f * dt);
		}
		p->vel[k] *= -0.35f;
	}
	CrossProduct (p->spin, p->axis, d);
	VectorMA (p->axis, dt, d, p->axis);
	if (p->landed)
	{	// it comes down flat
		p->axis[2] -= p->axis[2] * q_min (1.f, 7.f * dt);
		VectorScale (p->spin, 1.f - q_min (1.f, 4.f * dt), p->spin);
		p->still = fabs (p->axis[2]) < 0.02f && !p->vel[2] && VectorLength (p->vel) < 2.f;
	}
	VectorNormalize (p->axis);
}

static void FPA_DrawPieces (void)
{
	int			i;
	float		dt = CLAMP (0.f, (float) (cl.time - fpa_piecetime), 0.1f), t;
	fpapiece_t	*p;
	vec3_t		at, up = {0.f, 0.f, 20.f};

	fpa_piecetime = cl.time;
	for (i = 0, p = fpa_pieces; i < FPA_MAX_PIECES; i++, p++)
	{
		if (!p->used || !p->ent.model || cl_numvisedicts + 2 > MAX_VISEDICTS)
			continue;
		for (t = dt; t > 0.f && !p->still; t -= 0.01f)
			FPA_PieceStep (p, q_min (t, 0.01f));
		p->ent.scale = ENTSCALE_DEFAULT;
		VectorCopy (p->pos, p->ent.origin);
		p->ent.angles[0] = -RAD2DEG (acos (CLAMP (-1.f, p->axis[2], 1.f)));
		p->ent.angles[1] = RAD2DEG (atan2 (p->axis[1], p->axis[0]));
		cl_visedicts[cl_numvisedicts++] = &p->ent;
		if (p->heat <= 0.f)
			continue;
		p->heat -= dt / (p->landed ? p->burn : 20.f);
		VectorMA (p->pos, p->tip, p->axis, at);
		for (p->wisp += dt * (p->landed ? 9.f : 45.f) * p->size; p->wisp > 1.f; p->wisp -= 1.f)
			R_FPAParticles (at, up, 14.f, 1, p->landed && rand () % 4 ? pt_smoke : pt_spark);
		p->flame = q_max (0.f, p->heat * 1.15f - 0.15f) * CL_TorchFlicker (&p->flicker, 1000 + i);
		p->fire.model = Mod_ForName ("progs/flame.mdl", false);
		if (!p->fire.model || p->flame <= 0.05f)
			continue;
		p->fire.scale = CLAMP (4, (int) (ENTSCALE_DEFAULT * p->size * (0.2f + 0.6f * p->flame)), 14);
		VectorCopy (at, p->fire.origin);
		p->fire.origin[2] -= 1.5f;
		p->fire.angles[1] = p->ent.angles[1];
		p->fire.frame = (int) (cl.time * 14.0 + i * 5) % q_max (p->fire.model->numframes, 1);
		cl_visedicts[cl_numvisedicts++] = &p->fire;
	}
}

static void FPA_LightLine (const char *line)
{
	int			id, fx, fy, yaw, light;
	char		kind[16], how;
	fpalight_t	*l;

	if (sscanf (line, "smash %d %c", &id, &how) == 2)
	{
		if (id >= 0 && id < FPA_MAX_LIGHTS && fpa_lights[id].used && cl.worldmodel)
			FPA_Smash (&fpa_lights[id], how);
		return;
	}
	if (sscanf (line, "gone light %d", &id) == 1)
	{
		if (id >= 0 && id < FPA_MAX_LIGHTS)
			fpa_lights[id].used = false;
		return;
	}
	if (sscanf (line, "light %d %15s %d %d %d %d", &id, kind, &fx, &fy, &yaw, &light) != 6 || id < 0 || id >= FPA_MAX_LIGHTS)
		return;
	l = &fpa_lights[id];
	memset (l, 0, sizeof (*l));
	l->used = true;
	l->burning = light > 0;
	l->bracket = !strcmp (kind, "bracket");
	l->yaw = yaw;
	l->origin[0] = fx + TORCH_OUT * cos (DEG2RAD (yaw));
	l->origin[1] = fpa_level.h * FPA_SQUARE - fy + TORCH_OUT * sin (DEG2RAD (yaw));
	l->origin[2] = TORCH_UP;
	l->radius = (light - 1 + 0.5f) * FPA_SQUARE;
	l->bright = 1.f;
	fpa_glowdirty = true;	// its share
}

// how much of each torch's light is added to the picture: a lit room's even
// light is its torches' already, the rest burnt the wall out
static void FPA_LightShares (void)
{
	int			i, x, y;
	fpalight_t	*l;

	for (i = 0, l = fpa_lights; i < FPA_MAX_LIGHTS; i++, l++)
	{
		x = (int) (l->origin[0] / FPA_SQUARE);
		y = fpa_level.h - 1 - (int) (l->origin[1] / FPA_SQUARE);
		l->share = x >= 0 && y >= 0 && x < fpa_level.w && y < fpa_level.h && fpa_level.glow[y * fpa_level.w + x] ? 0.4f : 0.85f;
	}
}

static int FPA_NearerLight (const void *a, const void *b)
{
	float x = fpa_lights[*(const int *) a].dist, y = fpa_lights[*(const int *) b].dist;
	return x < y ? -1 : x > y;
}

// each torch and its flame, taller when it burns brighter, or what is left of
// it: no flame, or only the bracket; the nearest burning ones light
// the picture (FPA_Lights)
static void FPA_DrawLights (void)
{
	int			i;
	fpalight_t	*l;
	vec3_t		d;

	if (fpa_glowdirty)
	{
		fpa_glowdirty = false;
		FPA_Relight ();
		FPA_LightShares ();
	}
	fpa_numnear = 0;
	for (i = 0, l = fpa_lights; i < FPA_MAX_LIGHTS; i++, l++)
	{
		if (!l->used)
			continue;
		VectorSubtract (l->origin, r_refdef.vieworg, d);
		l->dist = VectorLength (d);
		l->bright = 0.95f * CL_TorchFlicker (&l->flame, 16 * (i + 1));
		if (l->burning)
			fpa_nearlights[fpa_numnear++] = i;
		if (cl_numvisedicts + 2 > MAX_VISEDICTS)
			continue;
		l->torch.model = Mod_ForName (l->bracket ? "progs/wallbracket.mdl" : "progs/walltorch.mdl", false);
		l->fire.model = Mod_ForName ("progs/flame.mdl", false);
		if (!l->torch.model || !l->fire.model)
			continue;
		l->torch.scale = ENTSCALE_DEFAULT;
		l->torch.origin[0] = l->origin[0] - TORCH_OUT * cos (DEG2RAD (l->yaw));
		l->torch.origin[1] = l->origin[1] - TORCH_OUT * sin (DEG2RAD (l->yaw));
		l->torch.origin[2] = 0.f;
		l->torch.angles[1] = l->yaw;
		cl_visedicts[cl_numvisedicts++] = &l->torch;
		if (!l->burning)
			continue;
		l->fire.scale = CLAMP (12, (int) (ENTSCALE_DEFAULT * (0.25f + 0.8f * l->bright) + 0.5f), 20);
		VectorCopy (l->origin, l->fire.origin);
		l->fire.origin[2] -= 7.f;		// the flame's foot, in the torch's head
		l->fire.angles[1] = l->yaw;
		l->fire.frame = (int) (cl.time * 14.0 + i * 5) % q_max (l->fire.model->numframes, 1);
		cl_visedicts[cl_numvisedicts++] = &l->fire;
	}
	FPA_DrawPieces ();
	qsort (fpa_nearlights, fpa_numnear, sizeof (fpa_nearlights[0]), FPA_NearerLight);
	fpa_numnear = CLAMP (0, (int) fpa_nearest_lights.value, fpa_numnear);
}

int FPA_Lights (float (*out)[8], int max, qboolean steady)
{
	int		i, n = q_min (fpa_numnear, max);

	if (!cl.worldmodel || !FPA_IsLevel (cl.worldmodel->name))
		return 0;
	for (i = 0; i < n; i++)
	{
		// the carried light's color, and dimmer is redder (cl_main.c CL_CarriedLight)
		const fpalight_t *l = &fpa_lights[fpa_nearlights[i]];
		float bright = steady ? 0.95f : l->bright, scale = l->share * 320.f / l->radius;
		VectorCopy (l->origin, out[i]);
		out[i][2] += 6.f * (bright - 0.95f);
		out[i][3] = l->radius * 1.25f;
		out[i][4] = 0.6f * scale * bright;
		out[i][5] = 0.47f * scale * pow (bright, 1.25f);
		out[i][6] = 0.3f * scale * pow (bright, 1.6f);
		out[i][7] = steady ? 0.f : -2.f;	// a torch's falloff (gl_shaders.h FPA_FlameFall)
	}
	return n;
}

// the smashed torches' heads, burning out on the floor: apart from FPA_Lights, whose
// light on the walls is a remembered one (gl_rlight.c fpa_torchslot)
int FPA_PieceLights (float (*out)[8], int max)
{
	int		i, k, n = 0;

	for (i = 0; i < FPA_MAX_PIECES && n < max; i++)
	{
		const fpapiece_t *p = &fpa_pieces[i];
		float scale = 320.f / (2.5f * FPA_SQUARE);
		if (!p->used || p->flame <= 0.05f || p->heat <= 0.f)
			continue;
		// every pixel it reaches asks what shades it, each frame: a small fire reaches less far
		VectorCopy (p->pos, out[n]);
		out[n][2] += 6.f;
		out[n][3] = 2.5f * FPA_SQUARE * 1.25f * p->size;
		for (k = 0; k < 4 && DotProduct (frustum[k].normal, out[n]) - frustum[k].dist + out[n][3] >= 0.f; k++)
			;
		if (k < 4)
			continue;	// out of view
		for (k = 0; k < 3; k++)
			out[n][4 + k] = (k == 0 ? 0.6f : k == 1 ? 0.47f : 0.3f) * scale * p->size * pow (p->flame, 1.f + 0.3f * k);
		out[n++][7] = -2.f;
	}
	return n;
}

// every light by its number: its steady place and reach (0: none there), and its
// color now, as FPA_Lights gives them, times reach / 256 (gl_shaders.h FPA_FlameFall)
int FPA_LightTable (float (*pos)[4], float (*color)[4], int max)
{
	int		i, n = 0;

	for (i = 0; i < max; i++)
	{
		const fpalight_t *l = &fpa_lights[i];
		float scale;
		memset (pos[i], 0, sizeof (pos[i]));
		memset (color[i], 0, sizeof (color[i]));
		if (i >= FPA_MAX_LIGHTS || !l->used || !l->burning || fpa_nearest_lights.value < 1.f)
			continue;
		VectorCopy (l->origin, pos[i]);
		pos[i][3] = l->radius * 1.25f;
		scale = l->share * 320.f / l->radius * pos[i][3] / 256.f;
		color[i][0] = 0.6f * scale * l->bright;
		color[i][1] = 0.47f * scale * pow (l->bright, 1.25f);
		color[i][2] = 0.3f * scale * pow (l->bright, 1.6f);
		n = i + 1;
	}
	return n;
}

// takes in a reply; true if it held a new level
/*
=============
The weather testing panel (fpa_panel, F8; strictly for testing, user 2026-12-23):
the date, the time and all of the weather, seen and set by hand. Up and down
choose a line, left and right change it, Delete gives it back to the game, Home
gives back all, Escape closes. A * marks what is set by hand. The same by typed
command: fpa_set <name> <value|free>, fpa_set free. The server's request is HOLD,
its values' order hold_names (fpa-server.c).
=============
*/
static const struct
{
	const char	*name, *label;
	int			lo, hi, step;
} fpa_rows[] = {
	{"year", "Year", 1, 500, 1}, {"season", "Season", 0, 3, 1}, {"day", "Day", 1, 7, 1}, {"hour", "Time", 0, 0, 0},
	{"pace", "Speed of time", 1, 100, 0}, {"kind", "Weather", 0, 5, 1}, {"strength", "Strength", 1, 100, 10},
	{"temp", "Temperature", -400, 400, 10}, {"wind", "Wind", 0, 100, 5}, {"from", "Wind from", 0, 345, 15},
	{"highwind", "High wind", 0, 100, 5}, {"highfrom", "High wind from", 0, 345, 15},
	{"snow", "Lying snow", 0, 300, 5}, {"ice", "Lake ice", 0, 100, 5}, {"nino", "El Nino", -25, 25, 5}, {"hail", "Hail", 0, 50, 5},
	{"cu", "Cumulus", 0, 100, 10}, {"sc", "Stratocumulus", 0, 100, 10}, {"st", "Stratus", 0, 100, 10},
	{"ns", "Nimbostratus", 0, 100, 10}, {"cb", "Cumulonimbus", 0, 100, 10}, {"ac", "Altocumulus", 0, 100, 10},
	{"as", "Altostratus", 0, 100, 10}, {"ci", "Cirrus", 0, 100, 10}, {"cs", "Cirrostratus", 0, 100, 10},
	{"cc", "Cirrocumulus", 0, 100, 10}
};
#define FPA_ROWS		((int) countof (fpa_rows))
#define FPA_ROW_HOUR	3
#define FPA_ROW_PACE	4
static qboolean	fpa_panel;
static int		fpa_panelrow, fpa_almanac[countof (fpa_rows) + 1];	// the last is the moon, per mille
static char		fpa_heldrows[countof (fpa_rows) + 1];
static double	fpa_panelasked;

static void FPA_Almanac (const char *s)
{
	int i, n;
	for (i = 0; i <= FPA_ROWS; i++, s += n)
		if (sscanf (s, "%d%n", &fpa_almanac[i], &n) != 1)
			return;
	while (*s == ' ')
		s++;
	q_strlcpy (fpa_heldrows, s, sizeof (fpa_heldrows));
}

static void FPA_Panel_f (void)
{
	if (fpa_sock == INVALID_SOCKET)
	{
		Con_Printf ("FPA: the testing panel needs the Angband server: start the game with run-fpa.bat or run-gym.bat\n");
		return;
	}
	fpa_panel = !fpa_panel;
	fpa_panelasked = 0;
}

static void FPA_Set_f (void)
{
	if (Cmd_Argc () < 2 || fpa_sock == INVALID_SOCKET)
	{
		int i;
		Con_Printf ("fpa_set <name> <value|free>, fpa_set free; later <hours>, days <days>, and:\n");
		for (i = 0; i < FPA_ROWS; i++)
			Con_Printf ("  %s", fpa_rows[i].name);
		Con_Printf ("\n");
		return;
	}
	Cbuf_InsertText (va ("fpa_ask HOLD %s\n", Cmd_Args ()));
	fpa_panelasked = 0;
}

qboolean FPA_PanelKey (int key)
{
	static const int paces[] = {1, 5, 10, 30, 100};
	int i, v = fpa_almanac[fpa_panelrow], dir = key == K_RIGHTARROW ? 1 : -1;

	if (!fpa_panel || keydown[K_SHIFT])
		return FPA_RadarKey (key);
	switch (key)
	{
	case K_UPARROW:
		fpa_panelrow = (fpa_panelrow + FPA_ROWS - 1) % FPA_ROWS;
		return true;
	case K_DOWNARROW:
		fpa_panelrow = (fpa_panelrow + 1) % FPA_ROWS;
		return true;
	case K_ESCAPE:
		fpa_panel = false;
		return true;
	case K_HOME:
		Cbuf_AddText ("fpa_set free\n");
		return true;
	case K_DEL:
		if (fpa_panelrow >= FPA_ROW_PACE)
			Cbuf_AddText (va ("fpa_set %s free\n", fpa_rows[fpa_panelrow].name));
		return true;
	case K_LEFTARROW:
	case K_RIGHTARROW:
		break;
	default:
		return false;
	}
	if (fpa_panelrow == FPA_ROW_HOUR)
	{
		Cbuf_AddText (va ("fpa_set later %d\n", dir));
		return true;
	}
	if (fpa_panelrow < FPA_ROW_HOUR)
	{
		// the date goes on into the next season or year, and back (user, 2026-12-25)
		int days = fpa_panelrow == 2 ? 1 : fpa_panelrow == 1 ? fpa_seasondays : 4 * fpa_seasondays;
		Cbuf_AddText (va ("fpa_set days %d\n", dir * days));
		return true;
	}
	if (fpa_panelrow == FPA_ROW_PACE)
	{
		for (i = 0; i < (int) countof (paces) - 1 && paces[i] < v; i++)
			;
		v = paces[(i + dir + countof (paces)) % countof (paces)];
	}
	else
	{
		// on to the next whole step; a direction and the kinds of weather go round, how much of a thing stops at its ends
		int lo = fpa_rows[fpa_panelrow].lo, hi = fpa_rows[fpa_panelrow].hi, step = fpa_rows[fpa_panelrow].step;
		v = (int) (dir > 0 ? floor ((double) v / step) + 1 : ceil ((double) v / step) - 1) * step;
		v = hi == 345 ? (v + 360) % 360 : !strcmp (fpa_rows[fpa_panelrow].name, "kind") ? (v + hi + 1) % (hi + 1) : CLAMP (lo, v, hi);
	}
	fpa_almanac[fpa_panelrow] = v;	// so that quick presses add up before the answer comes
	Cbuf_AddText (va ("fpa_set %s %d\n", fpa_rows[fpa_panelrow].name, v));
	return true;
}

void FPA_DrawPanel (void)
{
	static const char *seasons[] = {"Spring", "Summer", "Autumn", "Winter"};
	static const char *kinds[] = {"Clear", "Overcast", "Rain", "Storm", "Snow", "Fog"};
	static const char *winds[] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
	static const char *moons[] = {"new", "waxing crescent", "first quarter", "waxing", "full", "waning", "last quarter", "waning crescent"};
	static const float back[3] = {0.03f, 0.025f, 0.02f};
	float	dim = 8.f * q_max (1.f, floor (glheight / 540.f + 0.35f));
	char	line[96], val[64];
	int		i, v;
	double	days = 365. / (4 * fpa_seasondays);	// of the real year's, in a game day (user, 2026-12-25)

	FPA_DrawStarNames ();
	FPA_DrawRadar ();
	if (!fpa_panel || !fpa_heldrows[0])
		return;
	GL_SetCanvas (CANVAS_DEFAULT);
	Draw_FillEx (dim, dim, dim * 46, dim * 1.25f * (FPA_ROWS + 2), back, 0.75f);
	for (i = 0; i <= FPA_ROWS; i++)
	{
		v = fpa_almanac[i];
		if (i == FPA_ROWS)
			q_snprintf (val, sizeof (val), "%s (%.0f days)", moons[((v + 62) / 125) % 8], days * fpa_moondays);
		else if (i == 0)
			q_snprintf (val, sizeof (val), "%d (365 days)", v);
		else if (!strcmp (fpa_rows[i].name, "season"))
			q_snprintf (val, sizeof (val), "%s (%.0f days)", seasons[CLAMP (0, v, 3)], days * fpa_seasondays);
		else if (!strcmp (fpa_rows[i].name, "day"))
			q_snprintf (val, sizeof (val), "%d of %d (%.0f days)", v, fpa_seasondays, days);
		else if (i == FPA_ROW_HOUR)
			q_snprintf (val, sizeof (val), "%02d:%02d (%.1f days/hour)", v / 60, v % 60, days / 24);
		else if (i == FPA_ROW_PACE)
			q_snprintf (val, sizeof (val), "%d times (%.1f days/min)", v, v * days * 1000 / fpa_dayturns);	// 1000 turns a real minute
		else if (!strcmp (fpa_rows[i].name, "kind"))
			q_strlcpy (val, kinds[CLAMP (0, v, 5)], sizeof (val));
		else if (!strcmp (fpa_rows[i].name, "temp"))
			q_snprintf (val, sizeof (val), "%.0f F, %.1f C", v * 0.18 + 32, v / 10.0);
		else if (!strcmp (fpa_rows[i].name, "wind"))
			q_snprintf (val, sizeof (val), "%d%%, %.0f mph", v, v * 0.122 * 2.237);
		else if (!strcmp (fpa_rows[i].name, "highwind"))
			q_snprintf (val, sizeof (val), "%d%%, %.0f mph", v, (5 + v * 0.45) * 2.237);
		else if (fpa_rows[i].hi == 345)
			q_snprintf (val, sizeof (val), "%s, %d degrees", winds[((v + 22) / 45) % 8], v);
		else if (!strcmp (fpa_rows[i].name, "snow") || !strcmp (fpa_rows[i].name, "ice"))
			q_snprintf (val, sizeof (val), "%.0f in, %d cm", v / 2.54, v);
		else if (!strcmp (fpa_rows[i].name, "hail"))
			q_snprintf (val, sizeof (val), v ? "stones to %.1f in, %d mm" : "none", v / 25.4, v);
		else if (!strcmp (fpa_rows[i].name, "nino"))
			q_snprintf (val, sizeof (val), "%+.1f, %s%s", v / 10.0, abs (v) < 5 ? "neither" : abs (v) < 10 ? "weak " :
				abs (v) < 15 ? "moderate " : "strong ", abs (v) < 5 ? "" : v > 0 ? "El Nino" : "La Nina");
		else
			q_snprintf (val, sizeof (val), "%d%%", v);
		q_snprintf (line, sizeof (line), "%c%c%-15s %s", i == fpa_panelrow ? '>' : ' ',
			i < FPA_ROWS && fpa_heldrows[i] == '1' ? '*' : ' ', i < FPA_ROWS ? fpa_rows[i].label : "Moon", val);
		Draw_StringEx (dim * 2, dim * (1.75f + 1.25f * i), dim, line);
	}
}

/*
=============
The radar and the meteorologist (fpa_radar, F7; strictly for testing), as
build/scripts/weather-model/radar.py draws them: what the server's air is doing now,
from the file it writes of it (RADAR, fpa-air.c fpa_air_write). Every number in the
words comes from that state. They tell of where the player stands; the arrows (with
Shift while the panel is open too) look at any other place on the map, Escape comes
back (user, 2026-12-25).
=============
*/
#define RADAR_X		128		// the wide air: squares of 100 km
#define RADAR_Y		56
#define RADAR_N		64		// the near: 4 km, the town in the middle
#define RADAR_FX	(RADAR_X * 4)
#define RADAR_FY	(RADAR_Y * 4)
#define RADAR_CUT	24		// lines of the wide map left out, top and bottom
enum { RW_PRESS, RW_T, RW_Q, RW_RAIN, RW_US, RW_VS, RW_UU, RW_VU, RW_W, RW_UP, RW_MAPS };
enum { RN_T, RN_Q, RN_U, RN_V, RN_W, RN_LI, RN_CAP, RN_BASE, RN_HIGH, RN_LOW, RN_CU, RN_SHEET, RN_CELLS, RN_COVER,
	RN_LAKE, RN_HILL, RN_A, RN_AC, RN_AS, RN_MAPS };
static struct
{
	double	day, hour, storms, su, sv, t500, year, normal;
	double	wide[RW_MAPS][RADAR_Y][RADAR_X], near_[RN_MAPS][RADAR_N][RADAR_N];
} fpa_air;
static double		fpa_storms[512][10];	// x, y (m from the town), age 0-1, power, top, rain, cold, alive, why, -
static int			fpa_numstorms;
static qboolean		fpa_radar;
static double		fpa_radarasked, fpa_radarlooked;
static time_t		fpa_radartime;
static char			fpa_radarfile[MAX_OSPATH];
static byte			fpa_front[RADAR_FY][RADAR_FX];	// 1 a warm front, 2 a cold one
static byte			fpa_nearpic[512][512][4], fpa_widepic[RADAR_FY - 2 * RADAR_CUT][RADAR_FX][4];
static gltexture_t	*fpa_neartex, *fpa_widetex;
static struct { char c; float x, y; } fpa_highs[64];
static int			fpa_numhighs;
static char			fpa_said[40][52], fpa_radartitle[52];
static qboolean		fpa_looking;	// at another place than the player's
static double		fpa_spot[2];	// the place told of, km east and north of the town
static int			fpa_numsaid;
static float		fpa_airmid[2];	// the place in the middle of the air's land: the map's start

// a map drawn finer, smoothly
static void FPA_Finer (const double *map, int w, int h, int k, float *out)
{
	static float	row[RADAR_Y * 4 + 256][RADAR_X * 4];
	int				x, y, i;
	for (y = 0; y < h * k; y++)
	{
		float	s = (y + 0.5f) / k - 0.5f, f = s - floor (s), a[4];
		int		at = (int) floor (s) - 1;
		a[0] = ((-0.5f * f + 1.f) * f - 0.5f) * f; a[1] = (1.5f * f - 2.5f) * f * f + 1.f;
		a[2] = ((-1.5f * f + 2.f) * f + 0.5f) * f; a[3] = (0.5f * f - 0.5f) * f * f;
		for (x = 0; x < w; x++)
			for (row[y][x] = 0.f, i = 0; i < 4; i++)
				row[y][x] += a[i] * (float) map[CLAMP (0, at + i, h - 1) * w + x];
	}
	for (x = 0; x < w * k; x++)
	{
		float	s = (x + 0.5f) / k - 0.5f, f = s - floor (s), a[4];
		int		at = (int) floor (s) - 1;
		a[0] = ((-0.5f * f + 1.f) * f - 0.5f) * f; a[1] = (1.5f * f - 2.5f) * f * f + 1.f;
		a[2] = ((-1.5f * f + 2.f) * f + 0.5f) * f; a[3] = (0.5f * f - 0.5f) * f * f;
		for (y = 0; y < h * k; y++)
		{
			float v = 0.f;
			for (i = 0; i < 4; i++)
				v += a[i] * row[y][CLAMP (0, at + i, w - 1)];
			out[y * w * k + x] = v;
		}
	}
}

static void FPA_Slope (const float *f, float *gx, float *gy)
{
	int x, y;
	for (y = 0; y < RADAR_FY; y++)
		for (x = 0; x < RADAR_FX; x++)
		{
			int	l = q_max (x - 1, 0), r = q_min (x + 1, RADAR_FX - 1), d = q_max (y - 1, 0), u = q_min (y + 1, RADAR_FY - 1);
			gx[y * RADAR_FX + x] = (f[y * RADAR_FX + r] - f[y * RADAR_FX + l]) / (25.f * (r - l));
			gy[y * RADAR_FX + x] = (f[u * RADAR_FX + x] - f[d * RADAR_FX + x]) / (25.f * (u - d));
		}
}

// where warm and cold air meet: the ridge of the warmth's slope; a cold front when the wind brings the cold
static void FPA_Fronts (void)
{
	static float	t[RADAR_FY * RADAR_FX], u[RADAR_FY * RADAR_FX], v[RADAR_FY * RADAR_FX], gx[RADAR_FY * RADAR_FX], gy[RADAR_FY * RADAR_FX];
	static float	g[RADAR_FY * RADAR_FX], hx[RADAR_FY * RADAR_FX], hy[RADAR_FY * RADAR_FX];
	int				i, x, y;
	FPA_Finer (&fpa_air.wide[RW_T][0][0], RADAR_X, RADAR_Y, 4, t);
	FPA_Finer (&fpa_air.wide[RW_US][0][0], RADAR_X, RADAR_Y, 4, u);
	FPA_Finer (&fpa_air.wide[RW_VS][0][0], RADAR_X, RADAR_Y, 4, v);
	FPA_Slope (t, gx, gy);
	for (i = 0; i < RADAR_FY * RADAR_FX; i++)
		g[i] = sqrt (gx[i] * gx[i] + gy[i] * gy[i]);
	FPA_Slope (g, hx, hy);
	for (i = 0; i < RADAR_FY * RADAR_FX; i++)
		t[i] = hx[i] * gx[i] + hy[i] * gy[i];
	memset (fpa_front, 0, sizeof (fpa_front));
	for (y = 15; y < RADAR_FY - 14; y++)
		for (x = 0; x < RADAR_FX; x++)
		{
			i = y * RADAR_FX + x;
			if (g[i] > 0.02f && ((t[i] > 0.f) != (t[i - RADAR_FX] > 0.f) || (t[i] > 0.f) != (t[y * RADAR_FX + (x + RADAR_FX - 1) % RADAR_FX] > 0.f)))
				fpa_front[y][x] = u[i] * gx[i] + v[i] * gy[i] > 0.f ? 2 : 1;
		}
}

static const byte	radar_ink[3] = {226, 218, 196}, radar_faint[3] = {92, 88, 78}, radar_wind[3] = {150, 146, 130};
static const byte	radar_fronts[2][3] = {{224, 104, 78}, {108, 164, 214}};
static const struct { float least; byte c[3]; } radar_rain[] = {	// mm an hour
	{0.2f, {58, 78, 62}}, {1.f, {70, 112, 72}}, {3.f, {104, 146, 78}}, {8.f, {190, 172, 82}}, {18.f, {204, 122, 54}}, {35.f, {190, 62, 46}}, {60.f, {222, 170, 190}}};

static void FPA_Dot (float x, float y, float r, const byte *c)
{
	int a, b;
	for (b = (int) ceil (y - r); b <= y + r; b++)
		for (a = (int) ceil (x - r); a <= x + r; a++)
			if (a >= 0 && b >= 0 && a < 512 && b < 512 && (a - x) * (a - x) + (b - y) * (b - y) <= r * r + 0.25f)
				memcpy (fpa_nearpic[b][a], c, 3);
}

static void FPA_Line (float x0, float y0, float x1, float y1, float r, const byte *c)
{
	int i, n = (int) q_max (fabs (x1 - x0), fabs (y1 - y0)) + 1;
	for (i = 0; i <= n; i++)
		FPA_Dot (x0 + (x1 - x0) * i / n, y0 + (y1 - y0) * i / n, r, c);
}

static void FPA_Ring (float x, float y, float r, float thick, const byte *c)
{
	int i, n = (int) (r * 8.f);
	for (i = 0; i < n; i++)
		FPA_Dot (x + r * cos (i * 2.0 * M_PI / n), y + r * sin (i * 2.0 * M_PI / n), thick, c);
}

// how hard a storm rains d meters from its middle, mm an hour (the server's fpa-air.c fpa_storm_rain)
static double FPA_StormRain (const double *c, double d)
{
	double	wide = 0.85 * (3500 + 3500 * q_min (1.0, c[3])), t = CLAMP (0.0, (wide - d) / 400 + 0.5, 1.0);
	return c[5] * 1.73 * (1 - 0.3 * d / wide) * t * t * (3 - 2 * t);
}

// the near map, 256 km across at 2 dots a km, and the wide one
static void FPA_RadarPictures (void)
{
	static float	hill[256 * 256], lake[256 * 256], rain[256 * 256], t[RADAR_FY * RADAR_FX], p[RADAR_FY * RADAR_FX], r[RADAR_FY * RADAR_FX];
	int				i, j, k, x, y;
	#define AT_X(km)	(256.f + (float) (km) * 2.f)
	#define AT_Y(km)	(256.f - (float) (km) * 2.f)

	FPA_Finer (&fpa_air.near_[RN_HILL][0][0], RADAR_N, RADAR_N, 4, hill);
	FPA_Finer (&fpa_air.near_[RN_LAKE][0][0], RADAR_N, RADAR_N, 4, lake);
	FPA_Finer (&fpa_air.near_[RN_SHEET][0][0], RADAR_N, RADAR_N, 4, rain);
	for (i = 0; i < fpa_numstorms; i++)
	{
		double	*c = fpa_storms[i], wide = 3.5 + 3.5 * q_min (1.0, c[3]), cx = c[0] / 1000 + 127.5, cy = c[1] / 1000 + 127.5;
		if (c[5] < 0.3)
			continue;
		for (y = q_max (0, (int) (cy - wide * 3)); y < q_min (256, (int) (cy + wide * 3)); y++)
			for (x = q_max (0, (int) (cx - wide * 3)); x < q_min (256, (int) (cx + wide * 3)); x++)
				rain[y * 256 + x] += (float) FPA_StormRain (c, 1000 * sqrt ((x - cx) * (x - cx) + (y - cy) * (y - cy)));
	}
	for (y = 0; y < 512; y++)
		for (x = 0; x < 512; x++)
		{
			static const float	land[3] = {44, 46, 38}, high[3] = {40, 36, 30}, water[3] = {38, 56, 70};
			byte				*o = fpa_nearpic[y][x];
			i = (255 - y / 2) * 256 + x / 2;
			for (k = 0; k < 3; k++)
				o[k] = (byte) CLAMP (0.f, (land[k] + hill[i] / 1500.f * high[k]) * (1.f - 0.8f * lake[i]) + water[k] * 0.8f * lake[i], 255.f);
			// snow from less than rain, as the server has it
			for (k = 0; k < (int) countof (radar_rain) && rain[i] >= (k || fpa_air.near_[RN_T][(255 - y / 2) / 4][x / 8] >= 0.8 ? radar_rain[k].least : 0.06f); k++)
				memcpy (o, radar_rain[k].c, 3);
			o[3] = 255;
		}
	FPA_Ring (256, 256, 30 * 1.609f * 2, 0.5f, radar_faint);
	FPA_Ring (256, 256, 60 * 1.609f * 2, 0.5f, radar_faint);
	for (j = 5; j < RADAR_N; j += 9)
		for (i = 5; i < RADAR_N; i += 9)
		{
			float	a = AT_X ((i + 0.5f - RADAR_N / 2) * 4), b = AT_Y ((j + 0.5f - RADAR_N / 2) * 4);
			FPA_Line (a, b, a + (float) fpa_air.near_[RN_U][j][i] * 2.2f, b - (float) fpa_air.near_[RN_V][j][i] * 2.2f, 0.5f, radar_wind);
			FPA_Dot (a, b, 1.5f, radar_wind);
		}
	for (y = 0; y < RADAR_FY; y++)
		for (x = 0; x < RADAR_FX; x++)
			if (fpa_front[y][x])
			{
				float a = ((x + 0.5f) / 4 - 64.5f) * 25, b = ((y + 0.5f) / 4 - 29.f) * 25;
				if (fabs (a) < 127 && fabs (b) < 127)
					FPA_Dot (AT_X (a), AT_Y (b), 4.f, radar_fronts[fpa_front[y][x] - 1]);
			}
	for (i = 0; i < fpa_numstorms; i++)
	{
		double	*c = fpa_storms[i];
		float	a = AT_X (c[0] / 1000), b = AT_Y (c[1] / 1000), e = AT_X ((c[0] + fpa_air.su * 900) / 1000), f = AT_Y ((c[1] + fpa_air.sv * 900) / 1000);
		if (!c[7])
			continue;
		if (c[5] > 1)
		{	// to where it will be in five real minutes
			float way = atan2 (f - b, e - a);
			FPA_Line (a, b, e, f, 0.7f, radar_ink);
			FPA_Line (e, f, e + 7 * cos (way + 2.6f), f + 7 * sin (way + 2.6f), 0.7f, radar_ink);
			FPA_Line (e, f, e + 7 * cos (way - 2.6f), f + 7 * sin (way - 2.6f), 0.7f, radar_ink);
		}
		else if (c[2] < 0.3)
			FPA_Ring (a, b, 5.f, 0.7f, radar_ink);
	}
	for (y = -6; y <= 6; y++)	// the town
		for (x = -6; x <= 6; x++)
			if (q_max (abs (x), abs (y)) > 4)
				memcpy (fpa_nearpic[256 + y][256 + x], radar_ink, 3);

	FPA_Finer (&fpa_air.wide[RW_T][0][0], RADAR_X, RADAR_Y, 4, t);
	FPA_Finer (&fpa_air.wide[RW_PRESS][0][0], RADAR_X, RADAR_Y, 4, p);
	FPA_Finer (&fpa_air.wide[RW_RAIN][0][0], RADAR_X, RADAR_Y, 4, r);
	for (y = RADAR_CUT; y < RADAR_FY - RADAR_CUT; y++)
		for (x = 0; x < RADAR_FX; x++)
		{
			static const float	cold[3] = {62, 84, 104}, mild[3] = {66, 66, 60}, warm[3] = {122, 78, 52};
			byte				*o = fpa_widepic[RADAR_FY - RADAR_CUT - 1 - y][x];
			int					lv;
			float				f;
			i = y * RADAR_FX + x;
			f = CLAMP (-1.f, (floor (t[i] / 4.f + 0.5f) * 4.f - (float) fpa_air.normal) / 18.f, 1.f);
			for (k = 0; k < 3; k++)
				o[k] = (byte) (mild[k] + ((f < 0 ? cold[k] : warm[k]) - mild[k]) * fabs (f));
			if (r[i] > 0.15f)
				memcpy (o, radar_rain[r[i] > 0.8f ? 2 : 1].c, 3);
			lv = (int) floor (p[i] / 5.f);
			if (x > 0 && (lv != (int) floor (p[i - 1] / 5.f) || lv != (int) floor (p[i - RADAR_FX] / 5.f)))
				for (k = 0; k < 3; k++)
					o[k] = (byte) (o[k] / 2 + radar_ink[k] * 7 / 16);
			for (j = 0; j < 9; j++)
				if (fpa_front[y + j / 3 - 1][CLAMP (0, x + j % 3 - 1, RADAR_FX - 1)])
					memcpy (o, radar_fronts[fpa_front[y + j / 3 - 1][CLAMP (0, x + j % 3 - 1, RADAR_FX - 1)] - 1], 3);
			// the square is the near map
			j = (int) q_max (fabs (x - 64.5f * 4), fabs (y - 29.f * 4));
			if (j == 20)
				memcpy (o, radar_ink, 3);
			o[3] = 255;
		}
	for (fpa_numhighs = 0, j = 5; j < RADAR_Y - 5; j++)
		for (i = 3; i < RADAR_X - 3; i++)
		{
			double	e = fpa_air.wide[RW_PRESS][j][i];
			char	c = e < 1006 ? 'L' : e > 1019 ? 'H' : 0;
			for (y = -5; c && y <= 5; y++)
				for (x = -5; c && x <= 5; x++)
				{
					double o = fpa_air.wide[RW_PRESS][j + y][(i + x + RADAR_X) % RADAR_X];
					if (c == 'L' ? o < e : o > e)
						c = 0;
				}
			if (c && fpa_numhighs < (int) countof (fpa_highs))
			{
				fpa_highs[fpa_numhighs].c = c;
				fpa_highs[fpa_numhighs].x = (i + 0.5f) / RADAR_X;
				fpa_highs[fpa_numhighs++].y = (RADAR_FY - RADAR_CUT - (j + 0.5f) * 4) / (RADAR_FY - 2 * RADAR_CUT);
			}
		}
}

// a heading and its sentence, broken into lines
static void FPA_Say (const char *head, const char *text)
{
	char	line[52];
	int		n = 0, len;

	q_snprintf (line, sizeof (line), "%-8s", head);
	n = 8;
	while (*text)
	{
		len = (int) strcspn (text, " ");
		if (n + len > 50 && n > 8)
		{
			if (fpa_numsaid < (int) countof (fpa_said))
				q_strlcpy (fpa_said[fpa_numsaid++], line, sizeof (line));
			q_strlcpy (line, "        ", sizeof (line));
			n = 8;
		}
		q_snprintf (line + n, sizeof (line) - n, "%.*s ", len, text);
		n += len + 1;
		text += len;
		while (*text == ' ')
			text++;
	}
	if (fpa_numsaid < (int) countof (fpa_said))
		q_strlcpy (fpa_said[fpa_numsaid++], line, sizeof (line));
}

static const char *FPA_Way (double x, double y)
{
	static const char *ways[] = {"north", "northeast", "east", "southeast", "south", "southwest", "west", "northwest"};
	return ways[((int) floor (atan2 (x, y) / (M_PI / 4) + 0.5) + 8) % 8];
}

static void FPA_Meteorologist (void)
{
	static const char	*whys[] = {"a front lifting it", "the wind pushed up the mountains", "the warm lake",
		"another storm's gust front", "breezes running together", "the sun alone"};
	static const struct { int map; const char *name; } skies[] = {{RN_LOW, "a low gray sheet"}, {RN_AS, "a gray veil high up (altostratus)"},
		{RN_AC, "altocumulus, a mackerel sky"}, {RN_CU, "cumulus"}, {RN_HIGH, "cirrus"}};
	const int	ci = CLAMP (0, (int) floor (fpa_spot[0] / 4) + RADAR_N / 2, RADAR_N - 1), cj = CLAMP (0, (int) floor (fpa_spot[1] / 4) + RADAR_N / 2, RADAR_N - 1);
	#define HERE(m)		fpa_air.near_[m][cj][ci]
	#define MILES(m)	((m) / 1609.0)
	char	s[400];
	const char	*falls;
	double	sx = fpa_spot[0] * 1000, sy = fpa_spot[1] * 1000, ex, ey;
	double	t = fpa_looking ? HERE (RN_T) : fpa_temp.value /* the game's, by hand or not */, dew = log (q_max (HERE (RN_Q), 0.05) / 3.8), li = HERE (RN_LI), cap = HERE (RN_CAP), here, best = 1e9, sp;
	double	bestx = 0, besty = 0, *near_ = NULL;
	int		i, x, y, cold = 0, live = 0, grow = 0, showers = 0, count[6] = {0}, why = 0;
	qboolean	hits = false, cool = t < 0.8, wet;

	fpa_numsaid = 1;	// the place itself comes first, told last
	dew = 237.3 * dew / (17.27 - dew);
	q_snprintf (s, sizeof (s), "%.0f F (%.0f C), dew point %.0f F. Wind from the %s, %.0f mph. Small clouds would form at %.0f feet.",
		t * 1.8 + 32, t, q_min (t, dew) * 1.8 + 32, FPA_Way (-HERE (RN_U), -HERE (RN_V)),
		sqrt (HERE (RN_U) * HERE (RN_U) + HERE (RN_V) * HERE (RN_V)) * 2.237, floor (HERE (RN_BASE) * 3.281 / 100 + 0.5) * 100);
	FPA_Say ("Air", s);

	for (y = 0; y < RADAR_FY; y++)
		for (x = 0; x < RADAR_FX; x++)
			if (fpa_front[y][x])
			{
				double a = ((x + 0.5) / 4 - 64.5) * 25 - fpa_spot[0], b = ((y + 0.5) / 4 - 29) * 25 - fpa_spot[1], d = sqrt (a * a + b * b);
				if (d < best)
				{
					best = d; bestx = a; besty = b;
					cold = fpa_front[y][x] == 2;
				}
			}
	if (best < 500)
		q_snprintf (s, sizeof (s), "The nearest is a %s front, %.0f miles to the %s.", cold ? "cold" : "warm", MILES (best * 1000), FPA_Way (bestx, besty));
	else
		q_strlcpy (s, "None near. The map lies inside one body of air.", sizeof (s));
	FPA_Say ("Front", s);

	s[0] = 0;
	for (i = 0; i < (int) countof (skies); i++)
		if (HERE (skies[i].map) > 0.3)
		{
			if (s[0])
				q_strlcat (s, ", ", sizeof (s));
			q_strlcat (s, skies[i].name, sizeof (s));
		}
	if (!s[0])
		q_strlcpy (s, "clear", sizeof (s));
	s[0] = (char) toupper (s[0]);
	q_strlcat (s, va (". %.0f%% of the sun hidden.", 100 * HERE (RN_COVER)), sizeof (s));
	FPA_Say ("Sky", s);

	q_snprintf (s, sizeof (s), "%s At 18,000 feet it would be %.0f F %s than the air round it.%s",
		li < -2 ? "Unstable: air that starts to rise here keeps rising." : li < 1 ? "On the edge: rising air needs a push." : "Stable: rising air sinks back.",
		fabs (li) * 1.8, li < 0 ? "warmer" : "colder",
		li >= 1 ? "" : cap > 1 ? " A lid of warm air above holds it down." : cap > 0 ? " The lid of warm air above is weak." : " No lid of warm air holds it down.");
	FPA_Say ("Rising", s);

	for (i = 0; i < fpa_numstorms; i++)
	{
		double *c = fpa_storms[i];
		live += c[7] && c[5] > 1;
		grow += c[7] && c[2] < 0.3;
		showers += !c[7] && c[5] > 1;
		count[CLAMP (0, (int) c[8], 5)]++;
	}
	for (i = 1; i < 6; i++)
		if (count[i] > count[why])
			why = i;
	if (fpa_numstorms)
		q_snprintf (s, sizeof (s), "%d storm cells raining, %d growing, %d showers. Most were set off by %s.", live, grow, showers, whys[why]);
	else
		q_strlcpy (s, "None, and none forming.", sizeof (s));
	FPA_Say ("Storms", s);

	// the storm that will be here first, or pass closest
	here = HERE (RN_SHEET);
	for (i = 0; i < fpa_numstorms; i++)
		here += FPA_StormRain (fpa_storms[i], hypot (fpa_storms[i][0] - sx, fpa_storms[i][1] - sy));
	sp = q_max (sqrt (fpa_air.su * fpa_air.su + fpa_air.sv * fpa_air.sv), 0.01);
	for (best = 1e9, i = 0; i < fpa_numstorms; i++)
	{
		double *c = fpa_storms[i], a = c[0] - sx, b = c[1] - sy, when = -(a * fpa_air.su + b * fpa_air.sv) / (sp * sp), miss = fabs (a * fpa_air.sv - b * fpa_air.su) / sp / 1000;
		double order = miss <= 6 ? when / 180 : 1e6 + miss;
		if (!c[7] || when <= 0 || order >= best)
			continue;
		best = order;
		hits = miss <= 6;
		near_ = c;
	}
	// what falls there, from as little as the server counts (fpa-weather.c); on the
	// player, what the game itself has falling, whatever the air says
	wet = here > (cool ? 0.06 : 0.2);
	falls = !wet ? NULL : cool ? here < 0.5 ? "light snow" : here < 2 ? "snow" : "heavy snow" : here < 1 ? "light rain" : here < 8 ? "rain" : "heavy rain";
	if (!fpa_looking)
	{
		int kind = (int) fpa_weather.value;		// 2 rain, 3 storm, 4 snow
		if (kind < 2 || kind > 4)
			falls = NULL;
		else if (kind == 3)
			falls = "thunderstorm";
		else if (!wet || cool != (kind == 4))
			falls = kind == 4 ? "snow" : "rain";
	}
	ex = near_ ? near_[0] - sx : 0;
	ey = near_ ? near_[1] - sy : 0;
	if (falls)
	{
		q_strlcpy (s, falls, sizeof (s));
		s[0] = (char) toupper (s[0]);
		q_strlcat (s, wet ? here < 0.25 ? "." : va (", %.2f inches of water an hour.", here / 25.4) : ", though the air itself is dry here.", sizeof (s));
	}
	else if (wet)
		q_snprintf (s, sizeof (s), "Dry, though the air itself has %s here.", cool ? "snow" : "rain");
	else if (near_ && hits)
		q_snprintf (s, sizeof (s), "Dry. The storm %.0f miles to the %s is headed this way, %.0f minutes off, %s", MILES (sqrt (ex * ex + ey * ey)),
			FPA_Way (ex, ey), best, (1 - near_[2]) * 15 < best ? "but will die before it gets here." : "and should get here.");
	else if (near_)
	{
		double when = -(ex * fpa_air.su + ey * fpa_air.sv) / (sp * sp);
		q_snprintf (s, sizeof (s), "Dry. No storm is headed here; the closest will pass %.0f miles to the %s.", MILES ((best - 1e6) * 1000),
			FPA_Way (ex + fpa_air.su * when, ey + fpa_air.sv * when));
	}
	else
		q_strlcpy (s, "Dry, and nothing on the way.", sizeof (s));
	{	// put before the rest
		char	rest[countof (fpa_said)][52];
		int		n = fpa_numsaid;
		memcpy (rest, fpa_said, sizeof (rest));
		fpa_numsaid = 0;
		FPA_Say (fpa_looking ? "There" : "Here", s);
		for (i = 1; i < n && fpa_numsaid < (int) countof (fpa_said); i++)
			memcpy (fpa_said[fpa_numsaid++], rest[i], sizeof (rest[i]));
	}
	if (fpa_looking)
	{
		double a = fpa_spot[0] - (r_refdef.vieworg[0] - fpa_airmid[0]) / 28000, b = fpa_spot[1] - (r_refdef.vieworg[1] - fpa_airmid[1]) / 28000;
		q_snprintf (fpa_radartitle, sizeof (fpa_radartitle), "%.0f mi %s: %s, %.0f F", MILES (sqrt (a * a + b * b) * 1000), FPA_Way (a, b), falls ? falls : "dry", t * 1.8 + 32);
	}
	else
		q_snprintf (fpa_radartitle, sizeof (fpa_radartitle), "Where you stand: %s, %.0f F", falls ? falls : "dry", t * 1.8 + 32);
}

// takes up what the server wrote last; false while there is nothing whole
static qboolean FPA_ReadAir (void)
{
	struct stat	st;
	FILE		*f;
	qboolean	ok;

	if (stat (fpa_radarfile, &st) || (st.st_mtime == fpa_radartime && fpa_neartex))
		return fpa_neartex != NULL;
	f = Sys_fopen (fpa_radarfile, "rb");
	if (!f)
		return fpa_neartex != NULL;
	ok = fread (&fpa_air, sizeof (fpa_air), 1, f) == 1;
	fpa_numstorms = ok ? (int) fread (fpa_storms, sizeof (fpa_storms[0]), countof (fpa_storms), f) : 0;
	fclose (f);
	if (!ok)
		return false;
	fpa_radartime = st.st_mtime;
	FPA_Fronts ();
	FPA_RadarPictures ();
	Draw_Flush ();
	if (fpa_neartex)
	{
		TexMgr_FreeTexture (fpa_neartex);
		TexMgr_FreeTexture (fpa_widetex);
	}
	fpa_neartex = TexMgr_LoadImage (NULL, "fpa:radar", 512, 512, SRC_RGBA, &fpa_nearpic[0][0][0], "", (src_offset_t) &fpa_nearpic[0][0][0],
		TEXPREF_NEAREST | TEXPREF_PERSIST | TEXPREF_NOPICMIP | TEXPREF_UNCOMPRESSED);
	fpa_widetex = TexMgr_LoadImage (NULL, "fpa:radarwide", RADAR_FX, RADAR_FY - 2 * RADAR_CUT, SRC_RGBA, &fpa_widepic[0][0][0], "", (src_offset_t) &fpa_widepic[0][0][0],
		TEXPREF_NEAREST | TEXPREF_PERSIST | TEXPREF_NOPICMIP | TEXPREF_UNCOMPRESSED);
	return true;
}

static void FPA_Radar_f (void)
{
	if (fpa_sock == INVALID_SOCKET)
	{
		Con_Printf ("FPA: the radar needs the Angband server: start the game with run-fpa.bat or run-gym.bat\n");
		return;
	}
	fpa_radar = !fpa_radar;
	fpa_radarasked = fpa_radarlooked = 0;
}

// the arrows look at another place, a square (4 km) at a time; Escape comes back
static qboolean FPA_RadarKey (int key)
{
	int dx = (key == K_RIGHTARROW) - (key == K_LEFTARROW), dy = (key == K_UPARROW) - (key == K_DOWNARROW);

	if (!fpa_radar || !fpa_neartex || (!dx && !dy && (key != K_ESCAPE || !fpa_looking)))
		return false;
	if (dx || dy)
	{
		fpa_spot[0] = CLAMP (-126.0, fpa_spot[0] + dx * 4, 126.0);
		fpa_spot[1] = CLAMP (-126.0, fpa_spot[1] + dy * 4, 126.0);
	}
	fpa_looking = dx || dy;
	fpa_radarlooked = 0;
	return true;
}

// the same by typed command: fpa_radarlook <miles east> <miles north> of the town; alone, back
static void FPA_RadarLook_f (void)
{
	int i;
	fpa_looking = Cmd_Argc () > 2;
	for (i = 0; fpa_looking && i < 2; i++)
		fpa_spot[i] = CLAMP (-126.0, atof (Cmd_Argv (i + 1)) * 1.609, 126.0);
	fpa_radarlooked = 0;
}

// a line on the screen, w wide
static void FPA_Stroke (float x0, float y0, float x1, float y1, float w, const float *c)
{
	int i, n = (int) (q_max (fabs (x1 - x0), fabs (y1 - y0)) / (w * 0.5f)) + 1;
	for (i = 0; i <= n; i++)
		Draw_FillEx (floor (x0 + (x1 - x0) * i / n - w / 2), floor (y0 + (y1 - y0) * i / n - w / 2), w, w, c, 1.f);
}

// asks for the air once; the server then writes it whenever it has moved on
static void FPA_RadarFrame (void)
{
	if (!fpa_radar || fpa_radarasked)
		return;
	fpa_radarasked = realtime;
	if (!fpa_radarfile[0])
	{
		char name[MAX_OSPATH];
		q_snprintf (name, sizeof (name), "%s/radar-%d.bin", com_gamedir, FPA_Port ());
#ifdef _WIN32
		if (!_fullpath (fpa_radarfile, name, sizeof (fpa_radarfile)))
#endif
			q_strlcpy (fpa_radarfile, name, sizeof (fpa_radarfile));
	}
	FPA_Ask (va ("RADAR %s", fpa_radarfile));
}

static void FPA_DrawRadar (void)
{
	static const float back[3] = {0.03f, 0.025f, 0.02f}, white[3] = {1.f, 1.f, 1.f}, dark[3] = {0.f, 0.f, 0.f};
	float	dim = 8.f * q_max (1.f, floor (glheight / 540.f + 0.35f)), x = glwidth - dim * 53, y = dim * 1.75f, m = dim * 27, w = dim * 22, h = w * (RADAR_FY - 2 * RADAR_CUT) / RADAR_FX;
	int		i;

	if (!fpa_radar || !fpa_radarasked)
		return;
	GL_SetCanvas (CANVAS_DEFAULT);
	if (fabs (realtime - fpa_radarlooked) > 0.5)
	{
		fpa_radarlooked = realtime;
		if (!FPA_ReadAir ())
			return;
		if (!fpa_looking)	// 28 units a meter
		{
			fpa_spot[0] = (r_refdef.vieworg[0] - fpa_airmid[0]) / 28000;
			fpa_spot[1] = (r_refdef.vieworg[1] - fpa_airmid[1]) / 28000;
		}
		FPA_Meteorologist ();
	}
	if (!fpa_neartex)
		return;
	Draw_FillEx (x, dim, dim * 52, m + dim * (4.f + 1.25f * fpa_numsaid), back, 0.75f);
	x += dim;
	Draw_StringEx (x, y, dim, va ("%02d:%02d. %s", (int) fpa_air.hour % 24, (int) (fpa_air.hour * 60) % 60, fpa_radartitle));
	y += dim * 1.5f;
	Draw_Image (x, y, m, m, fpa_neartex);
	Draw_StringEx (x + m / 2 + dim * (cos (DEG2RAD (cl.viewangles[YAW])) > 0.f ? -5.5f : 0.5f), y + m / 2 - dim * 1.2f, dim, "Start");	// clear of the way looked
	Draw_StringEx (x + m / 2 + dim * 0.3f, y + m / 2 + m * (30 * 1.609f / 256) - dim * 1.2f, dim, "30 mi");
	Draw_StringEx (x + m / 2 + dim * 0.3f, y + m / 2 + m * (60 * 1.609f / 256) - dim * 1.2f, dim, "60 mi");
	{	// the player, and the way they look; the place looked at
		float	yaw = DEG2RAD (cl.viewangles[YAW]), c = cos (yaw), n = sin (yaw), u = dim / 8;
		float	px = x + m * (0.5f + (r_refdef.vieworg[0] - fpa_airmid[0]) / 28000 / 256), py = y + m * (0.5f - (r_refdef.vieworg[1] - fpa_airmid[1]) / 28000 / 256);
		FPA_Stroke (px, py, px + c * dim * 2, py - n * dim * 2, u * 3, dark);
		FPA_Stroke (px, py, px, py, u * 6, dark);
		FPA_Stroke (px, py, px + c * dim * 2, py - n * dim * 2, u, white);
		FPA_Stroke (px, py, px, py, u * 4, white);
		if (fpa_looking)
		{
			px = x + m * (0.5f + fpa_spot[0] / 256);
			py = y + m * (0.5f - fpa_spot[1] / 256);
			for (i = 0; i < 4; i++)
			{
				float a = (i == 0) - (i == 1), b = (i == 2) - (i == 3);
				FPA_Stroke (px + a * dim * 0.5f, py + b * dim * 0.5f, px + a * dim * 1.25f, py + b * dim * 1.25f, u * 3, dark);
				FPA_Stroke (px + a * dim * 0.5f, py + b * dim * 0.5f, px + a * dim * 1.25f, py + b * dim * 1.25f, u, white);
			}
		}
		// the compass
		px = x + m + dim * 3.7f;
		py = y + m - dim * 2.7f;
		for (i = 0; i < 48; i++)
			FPA_Stroke (px + dim * 1.6f * cos (i * M_PI / 24), py + dim * 1.6f * sin (i * M_PI / 24), px + dim * 1.6f * cos (i * M_PI / 24), py + dim * 1.6f * sin (i * M_PI / 24), u, white);
		FPA_Stroke (px - c * dim * 0.7f, py + n * dim * 0.7f, px + c * dim * 1.4f, py - n * dim * 1.4f, u, white);
		FPA_Stroke (px, py, px + c * dim * 0.7f, py - n * dim * 0.7f, u * 3, white);
		Draw_StringEx (px - dim / 2, py - dim * 2.7f, dim, "N");
		Draw_StringEx (px - dim / 2, py + dim * 1.8f, dim, "S");
		Draw_StringEx (px + dim * 1.8f, py - dim / 2, dim, "E");
		Draw_StringEx (px - dim * 2.7f, py - dim / 2, dim, "W");
		Draw_StringEx (px + dim * 3.5f, py - dim * 1.9f, dim, "Looking");
		Draw_StringEx (px + dim * 3.5f, py - dim * 0.6f, dim, FPA_Way (c, n));
		Draw_StringEx (px + dim * 3.5f, py + dim * 0.7f, dim, va ("%d degrees", ((int) floor (90.5f - cl.viewangles[YAW]) % 360 + 360) % 360));
	}

	Draw_Image (x + m + dim, y, w, h, fpa_widetex);
	for (i = 0; i < fpa_numhighs; i++)
		if (fpa_highs[i].y > 0.05f && fpa_highs[i].y < 0.95f)
			Draw_StringEx (x + m + dim + w * fpa_highs[i].x - dim / 2, y + h * fpa_highs[i].y - dim / 2, dim, va ("%c", fpa_highs[i].c));
	{	// what the marks mean
		float	kx = x + m + dim, ky = y + h + dim, c[3];
		int		k;
		static const char *names[] = {"warm front", "cold front"};
		for (i = 0; i < 2; i++, ky += dim * 1.25f)
		{
			for (k = 0; k < 3; k++)
				c[k] = radar_fronts[i][k] / 255.f;
			Draw_FillEx (kx, ky, dim, dim, c, 1.f);
			Draw_StringEx (kx + dim * 2, ky, dim, names[i]);
		}
		for (i = 0; i < (int) countof (radar_rain); i++)
		{
			for (k = 0; k < 3; k++)
				c[k] = radar_rain[i].c[k] / 255.f;
			Draw_FillEx (kx + dim * i, ky, dim, dim, c, 1.f);
		}
		Draw_StringEx (kx + dim * 8, ky, dim, "light to heavy");
		ky += dim * 1.25f;
		Draw_StringEx (kx, ky, dim, "arrow: a storm, and");
		Draw_StringEx (kx, ky + dim * 1.25f, dim, "where in 5 minutes");
		Draw_StringEx (kx, ky + dim * 2.5f, dim, "ring: one growing");
		Draw_StringEx (kx, ky + dim * 3.75f, dim, "dot and line: wind");
		Draw_StringEx (kx, ky + dim * 5.f, dim, "H, L: high, low air");
		Draw_StringEx (kx, ky + dim * 6.25f, dim, "pressure");
		Draw_StringEx (kx, ky + dim * 7.5f, dim, "white dot: you");
	}
	for (i = 0; i < fpa_numsaid; i++)
		Draw_StringEx (x, y + m + dim * (1.f + 1.25f * i), dim, fpa_said[i]);
}

static qboolean FPA_Apply (const char *reply)
{
	char		line[4096];
	const char	*p = reply, *end, *start;
	int			section = 0, row = 0, a, b, c;
	char		ch;
	qboolean	newlevel = false;

	while (*p)
	{
		end = strchr (p, '\n');
		if (!end)
			end = p + strlen (p);
		a = (int) q_min ((size_t) (end - p), sizeof (line) - 1);
		memcpy (line, p, a);
		line[a] = 0;
		if (a && line[a - 1] == '\r')
			line[a - 1] = 0;
		start = p;
		p = *end ? end + 1 : end;

		// the rows of a new level's terrain and glow
		if (section)
		{
			for (a = 0; a < fpa_level.w && line[a]; a++)
				if (section == 1)
					fpa_level.terrain[row * fpa_level.w + a] = line[a];
				else
					fpa_level.glow[row * fpa_level.w + a] = line[a] == '1';
			if (++row >= fpa_level.h)
				section = 0;
			continue;
		}

		if (!strcmp (line, "FPA-LEVEL 2"))
		{
			newlevel = true;
			fpa_level.serial++;
			memset (fpa_level.terrain, 'P', sizeof (fpa_level.terrain));
			memset (fpa_level.glow, 0, sizeof (fpa_level.glow));
			FPA_ClearThings ();
		}
		else if (sscanf (line, "size %d %d", &a, &b) == 2)
		{
			fpa_level.w = CLAMP (1, a, FPA_MAX_W);
			fpa_level.h = CLAMP (1, b, FPA_MAX_H);
			if (a != fpa_level.w || b != fpa_level.h)
				Con_Warning ("FPA: level sent %d x %d, clamped to %d x %d\n", a, b, fpa_level.w, fpa_level.h);
			else
				Con_DPrintf ("FPA: level sent %d x %d, accepted %d x %d\n", a, b, fpa_level.w, fpa_level.h);
		}
		else if (sscanf (line, "depth %d", &a) == 1)
			fpa_level.depth = a;
		else if (sscanf (line, "player %d %d", &a, &b) == 2)
		{
			fpa_level.px = a;
			fpa_level.py = b;
		}
		else if (!strcmp (line, "terrain"))
			section = 1, row = 0;
		else if (!strcmp (line, "glow"))
			section = 2, row = 0;
		else if (sscanf (line, "glow %d %d %d", &a, &b, &c) == 3)
		{
			if (a >= 0 && b >= 0 && a < fpa_level.w && b < fpa_level.h)
			{
				fpa_level.glow[b * fpa_level.w + a] = c != 0;
				fpa_glowdirty = true;
			}
		}
		else if (sscanf (line, "square %d %d %c", &a, &b, &ch) == 3)
		{
			if (a >= 0 && b >= 0 && a < fpa_level.w && b < fpa_level.h)
			{
				fpa_level.terrain[b * fpa_level.w + a] = ch;
				fpa_piecesdirty = true;
			}
		}
		else if (!strncmp (line, "smash ", 6) || !strncmp (line, "light ", 6) || !strncmp (line, "gone light ", 11))
			FPA_LightLine (line);
		else if (!strncmp (line, "monster ", 8) || !strncmp (line, "object ", 7) || !strncmp (line, "body ", 5)
			|| !strncmp (line, "mood ", 5) || !strncmp (line, "gone ", 5) || !strncmp (line, "windup ", 7))
			FPA_ThingLine (line);
		else if (!strncmp (line, "prop ", 5))
			FPA_PropLine (line);
		else if (!strncmp (line, "almanac ", 8))
			FPA_Almanac (line + 8);
		else if (!strncmp (line, "pace ", 5))
			Cvar_SetValueQuick (&fpa_timespeed, CLAMP (1, atoi (line + 5), 100));	// resting passes time faster
		else if (!strncmp (line, "sky ", 4))
			FPA_Sky (line);
		else if (!strncmp (line, "hail ", 5))
		{
			if (!fpa_holdsky.value)
				Cvar_SetValueQuick (&fpa_hail, atoi (line + 5) / 10.f);
		}
		else if (!strncmp (line, "clouds-new ", 11))
		{
			fpa_setclock = true;
			FPA_CloudsNew ((float) atof (line + 11));
		}
		else if (!strncmp (line, "clouds-at ", 10))
		{
			fpa_setclock = true;
			FPA_CloudsAt (line + 10);
		}
		else if (!strncmp (line, "clouds ", 7))
			FPA_Clouds (line);
		else if (!strncmp (line, "storms ", 7))
			FPA_StormsLine (line + 7);
		else if (!strncmp (line, "skymap ", 7))
			FPA_SkyMapLine (start + 7);	// longer than line holds
		else if (!strncmp (line, "ground ", 7) || !strncmp (line, "quarter ", 8))
			FPA_GroundLine (line);
		else if (sscanf (line, "lightrad %d", &a) == 1)
			Cvar_SetValueQuick (&fpa_carried_light, a);
		else if (sscanf (line, "speed %d", &a) == 1)
			fpa_speed = a;
		else if (sscanf (line, "held %d", &a) == 1)
			fpa_held = a;
		else if (sscanf (line, "energy %d", &a) == 1)
			fpa_energy = CLAMP (0, a, 100);
		else if (sscanf (line, "swing %d %d", &a, &b) == 2)
		{
			fpa_swingms = q_max (a, 30);
			fpa_strikems = CLAMP (1, b, fpa_swingms - 1);
		}
		else if (!strncmp (line, "wield ", 6))
			q_strlcpy (fpa_wielded, line + 6, sizeof (fpa_wielded));
		else if (sscanf (line, "moved %d %d", &a, &b) == 2)
		{
			fpa_moved = true;
			fpa_movedx = a;
			fpa_movedy = b;
		}
		else if (sscanf (line, "push %d %d %d", &a, &b, &c) == 3 && (a || b))
		{
			// squares east and south; the map's y runs north
			float len = sqrt ((float) (a * a + b * b));
			fpa_push[0] += a / len * c;
			fpa_push[1] -= b / len * c;
		}
		else if (!strncmp (line, "tomb ", 5))
		{
			fpa_dead = true;
			fpa_deadtime = realtime;
		}
		else if (!strncmp (line, "error ", 6))
			Con_Printf ("FPA: server error: %s\n", line + 6);
		else
			FPA_Message (line);
	}
	return newlevel;
}

static void FPA_LoadLevel (void)
{
	fpa_tickacc = 0;
	fpa_moved = false;
	VectorCopy (vec3_origin, fpa_push);
	fpa_piecesdirty = true;
	// "map", not "changelevel": the level is no file, and changelevel to the same
	// name loads the autosave (host_cmd.c Host_Changelevel_f)
	Cbuf_InsertText ("map " FPA_LEVEL_MAP "\n");
}

// a request and its reply taken in; a new level is loaded. False if the server is gone.
static qboolean FPA_Ask (const char *request)
{
	const char *reply = FPA_Request (request);
	if (!reply)
	{
		Host_Error ("FPA: the Angband server has gone (it did not answer \"%s\")", request);
		return false;
	}
	if (FPA_Apply (reply))
		FPA_LoadLevel ();
	return true;
}

/*
=============
The game running
=============
*/
static qboolean FPA_Ready (void)
{
	return fpa_sock != INVALID_SOCKET && fpa_level.serial && fpa_builtserial == fpa_level.serial
		&& sv.active && sv.state == ss_active && !strcmp (sv.name, FPA_LEVEL_MAP)
		&& svs.clients[0].active && svs.clients[0].spawned && svs.clients[0].edict;
}

float FPA_MoveScale (void)
{
	if (!FPA_Ready ())
		return FPA_DigFraction () >= 0.f ? 0.3f : svs.clients[0].edict ? FPA_WadeScale (svs.clients[0].edict) : 1.f;	// a digger only shifts his feet
	return fpa_held ? 0.f : fpa_speed / 100.f;
}

static void FPA_PlayerSquare (edict_t *ent, int *x, int *y)
{
	*x = CLAMP (0, (int) floor (ent->v.origin[0] / FPA_SQUARE), fpa_level.w - 1);
	*y = CLAMP (0, fpa_level.h - 1 - (int) floor (ent->v.origin[1] / FPA_SQUARE), fpa_level.h - 1);
}

// show the doors closed and the blocks standing, hide the rest (server VM)
static void FPA_SyncPieces (void)
{
	int		i, kind, square;
	edict_t	*ent;
	for (i = 1; i < qcvm->num_edicts; i++)
	{
		qboolean show, shown;
		ent = EDICT_NUM (i);
		if (ent->free || strcmp (PR_GetString (ent->v.classname), "fpa_piece"))
			continue;
		square = FPA_PieceSquare (atoi (PR_GetString (ent->v.netname) + 1), &kind);
		if (square < 0)
			continue;
		show = kind == FPA_PIECE_PANEL ? fpa_level.terrain[square] == '+'
			: fpa_level.terrain[square] == 's' || fpa_level.terrain[square] == ':';
		shown = ent->v.modelindex != 0;
		if (show == shown)
			continue;
		if (show)
		{
			ent->v.model = ent->v.netname;
			ent->v.modelindex = SV_ModelIndex (PR_GetString (ent->v.netname));
			ent->v.solid = SOLID_BSP;
		}
		else
		{
			ent->v.model = 0;
			ent->v.modelindex = 0;
			ent->v.solid = SOLID_NOT;
		}
		SV_LinkEdict (ent, false);
	}
}

/*
=============
Melee
=============
*/
// the nearest torch on a wall, out or burning, that the crosshair, give or take
// FPA_SLACK degrees, is on, within reach (the wall is what is hit: nearer than a
// monster's middle) with no wall or door between, or -1. For a blow the
// crosshair must be on it up and down too.
#define FPA_TORCHREACH	128
#define TORCH_FOOT		56.f	// polearms_blend.py TORCH
static qboolean FPA_IsWall (int x, int y);

static int FPA_AimedLight (edict_t *ent, qboolean blow)
{
	int			i, best = -1;
	float		bestdist = FPA_TORCHREACH, eye = ent->v.origin[2] + ent->v.view_ofs[2], d;
	fpalight_t	*l;

	for (i = 0, l = fpa_lights; i < FPA_MAX_LIGHTS; i++, l++)
	{
		float dx = l->origin[0] - ent->v.origin[0], dy = l->origin[1] - ent->v.origin[1], dist = sqrt (dx * dx + dy * dy), up;
		if (!l->used || l->bracket || dist > bestdist || dx * cos (DEG2RAD (l->yaw)) + dy * sin (DEG2RAD (l->yaw)) > 0.f)
			continue;
		if (dist > 16.f && fabs (AngleDifference ((float) RAD2DEG (atan2 (dy, dx)), ent->v.angles[1])) > FPA_SLACK + RAD2DEG (atan (8.f / dist)))
			continue;
		up = -ent->v.v_angle[0];
		if (blow && (up < RAD2DEG (atan2 (TORCH_FOOT - eye, dist)) - FPA_SLACK || up > RAD2DEG (atan2 (TORCH_UP + 6.f - eye, dist)) + FPA_SLACK))
			continue;
		for (d = 0.f; d < dist; d += 8.f)
		{
			int x = (int) floor ((ent->v.origin[0] + dx * d / dist) / FPA_SQUARE), y = fpa_level.h - 1 - (int) floor ((ent->v.origin[1] + dy * d / dist) / FPA_SQUARE);
			if (FPA_IsWall (x, y) || strchr ("+s:", fpa_level.terrain[y * fpa_level.w + x]))
				break;
		}
		if (d < dist)
			continue;
		best = i;
		bestdist = dist;
	}
	return best;
}

// put it out or light it (O), take it (T), smash it (S)
static void FPA_Torch (edict_t *ent, int id, char verb)
{
	char	req[64];
	int		x, y;
	FPA_PlayerSquare (ent, &x, &y);
	q_snprintf (req, sizeof (req), "TORCH %d %d %d %c", x, y, id, verb);
	FPA_Ask (req);
}

// E at a torch: let go soon, it is put out or lit; held, it is taken
static void FPA_TorchFrame (edict_t *ent)
{
	int			i, id = fpa_usetorch;
	qboolean	down = false;

	if (id < 0)
		return;
	for (i = 0; i < MAX_KEYS; i++)
		down |= keydown[i] && keybindings[i] && !strcmp (keybindings[i], "fpa_use");
	if (down && realtime - fpa_usetime < 0.4 && FPA_AimedLight (ent, false) == id)
		return;
	fpa_usetorch = -1;
	if (FPA_AimedLight (ent, false) == id)
		FPA_Torch (ent, id, down ? 'T' : 'O');
}

// the nearest seen monster within reach whose body the crosshair, give or take
// FPA_SLACK degrees, falls on; then Angband's attack, or a swing at air
static void FPA_Strike (edict_t *ent)
{
	int			i, x, y, best = -1;
	float		bestdist = FPA_REACH, yaw = ent->v.angles[1];
	qboolean	clean = false;
	char		req[128];
	fpathing_t	*t;

	for (i = 0, t = fpa_monsters; i < FPA_MAX_THINGS; i++, t++)
	{
		float dx, dy, dist, width, off;
		if (!t->used || !t->seen || !t->placed)
			continue;
		dx = t->pos[0] - ent->v.origin[0];
		dy = t->pos[1] - ent->v.origin[1];
		dist = sqrt (dx * dx + dy * dy);
		if (dist > bestdist)
			continue;
		width = dist > FPA_BODY_RADIUS ? RAD2DEG (atan (FPA_BODY_RADIUS / dist)) : 90.f;
		off = fabs (AngleDifference ((float) RAD2DEG (atan2 (dy, dx)), yaw));
		if (off > FPA_SLACK + width)
			continue;
		best = i;
		bestdist = dist;
		clean = off <= width;	// on its body: clean; only near it: an edge swing (9c)
	}
	if (best < 0 && (i = FPA_AimedLight (ent, true)) >= 0)
	{
		FPA_Torch (ent, i, 'S');
		return;
	}
	FPA_PlayerSquare (ent, &x, &y);
	if (best >= 0)
		q_snprintf (req, sizeof (req), "ATTACK %d %d %d %d", x, y, fpa_monsters[best].id, clean ? 1 : 0);
	else
		q_snprintf (req, sizeof (req), "SWING %d %d", x, y);
	FPA_Ask (req);
	if (developer.value)
		Con_Printf ("FPA: struck %s; energy now %d\n", best < 0 ? "at air" : clean ? "clean" : "edge", fpa_energy);
}

// every server frame: start a swing on the attack button with a full ring,
// strike at the server's strike time; held, a swing stops where it is
static void FPA_SwingFrame (edict_t *ent)
{
	if (fpa_held)
		return;
	if (fpa_swinging)
	{
		fpa_swingt += host_frametime;
		if (!fpa_struck && fpa_swingt * 1000.0 >= fpa_strikems)
		{
			fpa_struck = true;
			FPA_Strike (ent);
		}
		if (fpa_swingt * 1000.0 >= fpa_swingms)
			fpa_swinging = false;
		return;
	}
	if ((!ent->v.button0 && !fpa_testswing) || fpa_energy < 100)
		return;
	fpa_testswing = false;
	fpa_swinging = true;
	fpa_struck = false;
	fpa_swingt = 0;
}

// the swing's progress for the weapon in view: -1 at rest, else 0-1, and
// where in it the strike falls
float FPA_SwingFraction (float *strike)
{
	if (strike)
		*strike = (float) fpa_strikems / fpa_swingms;
	return fpa_swinging ? (float) CLAMP (0.0, fpa_swingt * 1000.0 / fpa_swingms, 1.0) : -1.f;
}

// the ring round the crosshair: two arcs rise together up both sides from the
// bottom and meet at the top when the energy is full (user, 2026-12-14);
// radius 1.5% of the screen's height, lines 1/360 of it
void FPA_DrawRing (void)
{
	static const float empty[3] = {60 / 255.f, 60 / 255.f, 60 / 255.f};
	static const float filling[3] = {200 / 255.f, 200 / 255.f, 200 / 255.f};
	static const float full[3] = {240 / 255.f, 220 / 255.f, 150 / 255.f};
	static const float dot[3] = {240 / 255.f, 240 / 255.f, 240 / 255.f};
	float	s = CLAMP (1.0f, scr_crosshairscale.value, 10.0f);
	float	r = 0.015f * vid.guiheight / s, th = q_max (2.f, vid.guiheight / 360.f) / s;
	float	lit = fpa_energy / 100.f;
	int		i, n, num;
	float	bright;
	const vec3_t	*mark;
	const byte	*seen;
	const float		*from;

	if ((!FPA_Ready () && !fpa_land.on) || fpa_dead || cl.intermission)		// (a map of our own has no fight yet, but one aims there too)
		return;
	if (!FPA_Ready ())
		lit = 1.f;
	if ((bright = FPA_AxeMark (&mark, &seen, &from, &num)) > 0.f)
	{	// where the axe is to land: a pale cut lying on the bark, as long and as slanting as it would be, a fainter streak the way it comes, and the dot
		static const float	cut[3] = {205 / 255.f, 180 / 255.f, 130 / 255.f}, under[3] = {20 / 255.f, 14 / 255.f, 10 / 255.f};
		float	k = 0.5f * vid.guiheight / s / tanf (DEG2RAD (r_refdef.fov_y * 0.5f)), px = q_max (1.f, vid.guiheight / 540.f) / s, was[2] = {0.f, 0.f};
		for (i = 0; i < num + 5; i++)
		{	// the edge's points, then five out along the way it comes
			vec3_t		d;
			float		at[2], f, l;
			qboolean	tail = i >= num;
			if (tail)
				VectorMA (mark[num / 2], -(i - num) * 2.2f - 1.2f, from, d);
			else
				VectorCopy (mark[i], d);
			VectorSubtract (d, r_refdef.vieworg, d);
			if ((f = DotProduct (d, vpn)) < 4.f)
				continue;
			at[0] = DotProduct (d, vright) * k / f;
			at[1] = -DotProduct (d, vup) * k / f;
			if (tail ? i > num : i > 0 && seen[i] == 2 && seen[i - 1] == 2)		// (what lies inside, out of sight, isn't drawn: only the streak points there)
			{
				float	dx = at[0] - was[0], dy = at[1] - was[1];
				n = (int) ceilf (q_max (fabsf (dx), fabsf (dy)) / px);
				for (int j = 0; j < n; j++)
				{
					float	u = (float) j / n, along = tail ? 0.f : 1.f - fabsf ((i - 1 + u) * 2.f / (num - 1) - 1.f), a = tail ? 0.45f * (1.f - (i - num - 1 + u) / 4.f) : 0.9f;
					float	x = floorf ((was[0] + dx * u) / px) * px, y = floorf ((was[1] + dy * u) / px) * px;
					qboolean	steep = fabsf (dy) > fabsf (dx);
					l = tail ? px : px * (1.f + 1.8f * along);
					Draw_FillEx (steep ? x - l / 2 : x, steep ? y : y - l / 2, steep ? l : px, steep ? px : l, cut, a * bright);
					if (!tail)
						Draw_FillEx (steep ? x + l / 2 : x, steep ? y : y + l / 2, px, px, under, 0.65f * bright);
				}
			}
			was[0] = at[0];
			was[1] = at[1];
		}
		Draw_FillEx (-th / 2, -th / 2, th, th, dot, 0.5f);
		return;
	}
	if (bright < 0.f)
		return;
	n = (int) ceil (M_PI * r / (th * 0.25f));	// steps up one side
	for (i = 0; i <= n; i++)
	{
		float a = (float) M_PI * i / n, x = r * sin (a), y = r * cos (a);	// a = 0 at the bottom
		const float *c = a <= lit * M_PI + 1e-4f ? (lit >= 1.f ? full : filling) : empty;
		Draw_FillEx (-x - th / 2, y - th / 2, th, th, c, 1.f);
		Draw_FillEx (x - th / 2, y - th / 2, th, th, c, 1.f);
	}
	Draw_FillEx (-th / 2, -th / 2, th, th, dot, 1.f);	// the dot in the middle
}

// the weather lies on whichever map is open (user, 2026-12-28): the server is told its land, the
// player's start in the middle. The levels under a map have none and leave it as it was
static char	fpa_landsent[MAX_QPATH];	// the map it was last told of
static qboolean FPA_SendLand (void)
{
	static int	water[FPA_AIR_N][FPA_AIR_N], high[FPA_AIR_N][FPA_AIR_N];
	char		req[16 + FPA_AIR_N * 5];
	int			i, j, n;

	if (!strcmp (fpa_landsent, sv.name))
		return true;
	q_strlcpy (fpa_landsent, sv.name, sizeof (fpa_landsent));
	fpa_airmid[0] = fpa_airmid[1] = 0.f;
	for (i = 1; i < qcvm->num_edicts; i++)
	{
		edict_t	*ent = EDICT_NUM (i);
		if (!ent->free && !strcmp (PR_GetString (ent->v.classname), "info_player_start"))
		{
			fpa_airmid[0] = ent->v.origin[0]; fpa_airmid[1] = ent->v.origin[1];
			break;
		}
	}
	if (!FPA_FarAir (fpa_airmid, water, high))
		return FPA_Ask ("LAND flat");
	for (j = 0; j < FPA_AIR_N; j++)
	{
		n = q_snprintf (req, sizeof (req), "LAND %d ", j);
		for (i = 0; i < FPA_AIR_N; i++)
			n += q_snprintf (req + n, sizeof (req) - n, "%02x%03x", water[j][i], high[j][i]);
		if (!FPA_Ask (req))
			return false;
	}
	return true;
}

// a map of our own (map farmhouse), which Angband knows nothing of: only its clock and
// weather run, for the sky, the panel and the radar; fpa_turn set by hand moves the clock
static void FPA_TestMapFrame (void)
{
	static float	turn;
	int				n;

	if (!FPA_SendLand ())
		return;
	if (fabs (fpa_turn.value - turn) > 300.f && !fpa_holdsky.value)
		FPA_Ask (va ("CLOCK %d", (int) fpa_turn.value));
	fpa_tickacc += host_frametime;
	n = (int) (fpa_tickacc * FPA_TICRATE);
	if (n >= 4)
	{
		fpa_tickacc = 0;
		FPA_Ask (va ("TIME %d", q_min (n, FPA_TICRATE)));
	}
	if (fpa_panel && fabs (realtime - fpa_panelasked) > 0.25)
	{
		fpa_panelasked = realtime;
		FPA_Ask ("ALMANAC");
	}
	FPA_RadarFrame ();
	turn = fpa_turn.value;
}

// the flames of a fire put out are not shown (world.qc fpa_flame)
static void FPA_SyncFlames (void)
{
	int		i;
	edict_t	*ent;
	for (i = 1; i < qcvm->num_edicts; i++)
	{
		ent = EDICT_NUM (i);
		if (!ent->free && !strcmp (PR_GetString (ent->v.classname), "fpa_flame"))
		{
			float	burn = FPA_FireAt (ent->v.origin);
			eval_t	*size = GetEdictFieldValueByName (ent, "scale");
			ent->v.modelindex = burn > 0.3f ? SV_ModelIndex ("progs/flame.mdl") : 0;
			if (size)
				size->_float = 0.2f + 0.8f * burn;		// (a fire earth was thrown on burns low)
		}
	}
}

void FPA_ServerFrame (void)
{
	if (sv.active && sv.state == ss_active && strcmp (sv.name, FPA_LEVEL_MAP))
	{
		FPA_SyncFlames ();
		if (svs.maxclients > 0 && svs.clients[0].active && svs.clients[0].spawned)
		{
			FPA_DigFrame (svs.clients[0].edict);
			FPA_FellFrame (svs.clients[0].edict);
		}
	}
	edict_t		*ent;
	const char	*reply;
	char		req[128];
	int			x, y, n, fx, fy, yaw;

	if (fpa_sock == INVALID_SOCKET)
		return;
	if (sv.active && sv.state == ss_active && strcmp (sv.name, FPA_LEVEL_MAP))
	{
		FPA_TestMapFrame ();
		return;
	}
	if (fpa_dead)
	{
		// the tombstone's moment, then a new character in the town
		if (realtime - fpa_deadtime > 8.0)
		{
			fpa_dead = false;
			FPA_Ask ("NEWGAME");
		}
		return;
	}
	if (!FPA_Ready ())
	{
		fpa_tickacc = 0;
		return;
	}
	ent = svs.clients[0].edict;

	if (fpa_piecesdirty)
	{
		fpa_piecesdirty = false;
		FPA_SyncPieces ();
	}
	if (fpa_moved)
	{
		float c[2];
		fpa_moved = false;
		FPA_SquareCentre (fpa_movedx, fpa_movedy, c);
		ent->v.origin[0] = c[0];
		ent->v.origin[1] = c[1];
		if (fpa_gotoyaw >= 0)
		{
			ent->v.origin[2] = 24;
			VectorCopy (vec3_origin, ent->v.velocity);
			ent->v.angles[0] = ent->v.angles[2] = 0;
			ent->v.angles[1] = fpa_gotoyaw;
			ent->v.fixangle = 1;
			fpa_gotoyaw = -1;
		}
		SV_LinkEdict (ent, false);
	}
	if (fpa_push[0] || fpa_push[1])
	{
		ent->v.velocity[0] += fpa_push[0];
		ent->v.velocity[1] += fpa_push[1];
		VectorCopy (vec3_origin, fpa_push);
	}
	// the weapon in view: the Long Sword's model while anything is wielded
	// (one model for now), none with empty hands
	ent->v.weaponmodel = fpa_wielded[0] && strcmp (fpa_wielded, "none") ? PR_SetEngineString (fpa_swordmodel) : 0;
	FPA_SwingFrame (ent);
	FPA_TorchFrame (ent);
	if (!FPA_Ready ())
		return;		// the strike brought a new level

	fpa_tickacc += host_frametime;
	n = (int) (fpa_tickacc * FPA_TICRATE);
	if (n < 1)
		return;
	if (n > FPA_TICRATE / 2)
	{
		n = FPA_TICRATE / 2;	// a long stall is not made up
		fpa_tickacc = 0;
	}
	else
		fpa_tickacc -= (double) n / FPA_TICRATE;

	if (fpa_panel && fabs (realtime - fpa_panelasked) > 0.25)
	{
		fpa_panelasked = realtime;
		if (!FPA_Ask ("ALMANAC") || !FPA_Ready ())
			return;
	}

	FPA_RadarFrame ();

	// big hailstones sting only in the open; the server doesn't know the houses
	if (fpa_hail.value > 0.f && FPA_UnderRoof (ent->v.origin) != fpa_roofsent)
	{
		fpa_roofsent = FPA_UnderRoof (ent->v.origin);
		if (!FPA_Ask (va ("ROOF %d", fpa_roofsent)) || !FPA_Ready ())
			return;
	}

	FPA_PlayerSquare (ent, &x, &y);
	fx = (int) floor (ent->v.origin[0]);
	fy = fpa_level.h * FPA_SQUARE - 1 - (int) floor (ent->v.origin[1]);
	yaw = ((int) floor (ent->v.angles[1] + 360.5)) % 360;
	if (yaw < 0)
		yaw += 360;
	q_snprintf (req, sizeof (req), "TICK %d %d %d %d %d %d 0", x, y, n, fx, fy, yaw);
	reply = FPA_Request (req);
	if (!reply)
	{
		Host_Error ("FPA: the Angband server has gone");
		return;
	}
	if (FPA_Apply (reply))
		FPA_LoadLevel ();
}

/*
=============
Commands
=============
*/
static void FPA_Connect_f (void)
{
	int tries;
	for (tries = 0; tries < 50 && !FPA_Connect (); tries++)
		Sys_Sleep (200);	// the server may still be starting
	if (fpa_sock == INVALID_SOCKET)
	{
		Con_Printf ("FPA: no Angband server on 127.0.0.1:%d\n", FPA_Port ());
		return;
	}
	Cvar_SetValueQuick (&fpa_timespeed, 1);
	fpa_dead = false;
	fpa_roofsent = -1;
	fpa_landsent[0] = 0;
	FPA_Ask ("NEWGAME");
}

static void FPA_Ask_f (void)
{
	if (fpa_sock == INVALID_SOCKET)
	{
		Con_Printf ("FPA: not connected (fpa_connect)\n");
		return;
	}
	FPA_Ask (Cmd_Args ());
}

// lie down to rest, or get up (the server's REST)
static void FPA_Rest_f (void)
{
	if (FPA_Ready ())
		FPA_Ask ("REST");
}

static void FPA_Save_f (void)
{
	char clouds[512];
	if (Cmd_Argc () != 2 || fpa_sock == INVALID_SOCKET)
	{
		Con_Printf ("%s <name>\n", Cmd_Argv (0));
		return;
	}
	if (!q_strcasecmp (Cmd_Argv (0), "fpa_load"))
	{
		fpa_dead = false;
		FPA_Ask (va ("LOAD %s", Cmd_Argv (1)));
		return;
	}
	FPA_CloudsText (clouds, sizeof (clouds));
	FPA_Ask (va ("SAVE %s %s", Cmd_Argv (1), clouds));
}

// testing aid: fpa_goto <x> <y> [yaw]: stand on Angband's square x,y (its
// own coordinates, as the server's gyms give them) facing yaw (0 east, 90 north)
static void FPA_Goto_f (void)
{
	if (Cmd_Argc () < 3)
	{
		Con_Printf ("fpa_goto <x> <y> [yaw]\n");
		return;
	}
	fpa_moved = true;
	fpa_movedx = atoi (Cmd_Argv (1));
	fpa_movedy = atoi (Cmd_Argv (2));
	fpa_gotoyaw = Cmd_Argc () > 3 ? (float) atof (Cmd_Argv (3)) : 0.f;
}

// testing aid: fpa_gotoprop <n> [squares] [side]: stand some squares (2) to one
// side (0 left of the prop's run, 1 right) of the middle of prop n, facing it;
// with no n, how many props there are
static void FPA_GotoProp_f (void)
{
	int			n = atoi (Cmd_Argv (1)), d = Cmd_Argc () > 2 ? atoi (Cmd_Argv (2)) : 2;
	float		sgn = Cmd_Argc () > 3 && atoi (Cmd_Argv (3)) ? -1.f : 1.f, c, s, mx, my, sx, sy, off;
	fpaprop_t	*p;

	if (Cmd_Argc () < 2 || n < 0 || n >= fpa_numprops)
	{
		Con_Printf ("fpa_gotoprop <n> [squares] [side 0|1]: %d props\n", fpa_numprops);
		return;
	}
	p = &fpa_props[n];
	c = cos (DEG2RAD (p->yaw));
	s = sin (DEG2RAD (p->yaw));
	mx = p->origin[0] + c * FPA_SQUARE / 2;
	my = p->origin[1] + s * FPA_SQUARE / 2;
	off = sgn * (FPA_SQUARE / 2 + (q_max (d, 1) - 1) * FPA_SQUARE);
	sx = mx - s * off;
	sy = my + c * off;
	fpa_moved = true;
	fpa_movedx = (int) floor (sx / FPA_SQUARE);
	fpa_movedy = fpa_level.h - 1 - (int) floor (sy / FPA_SQUARE);
	fpa_gotoyaw = RAD2DEG (atan2 (my - sy, mx - sx));
	if (fpa_gotoyaw < 0)
		fpa_gotoyaw += 360;
	Con_Printf ("prop %d %s: square %d %d\n", n, p->name, fpa_movedx, fpa_movedy);
}

// testing aid: fpa_gotolight <n> [squares] [turn]: stand some squares (2) in
// front of the level's nth torch, facing it, turned by turn degrees
static void FPA_GotoLight_f (void)
{
	int		i, n = atoi (Cmd_Argv (1)), d = Cmd_Argc () > 2 ? atoi (Cmd_Argv (2)) : 2;
	float	yaw;

	if (Cmd_Argc () < 2 || n < 0 || n >= FPA_MAX_LIGHTS || !fpa_lights[n].used)
	{
		for (i = n = 0; i < FPA_MAX_LIGHTS; i++)
			n += fpa_lights[i].used;
		Con_Printf ("fpa_gotolight <n> [squares] [turn]: %d lights\n", n);
		return;
	}
	yaw = DEG2RAD (fpa_lights[n].yaw);
	fpa_moved = true;
	fpa_movedx = (int) floor ((fpa_lights[n].origin[0] + d * FPA_SQUARE * cos (yaw)) / FPA_SQUARE);
	fpa_movedy = fpa_level.h - 1 - (int) floor ((fpa_lights[n].origin[1] + d * FPA_SQUARE * sin (yaw)) / FPA_SQUARE);
	fpa_gotoyaw = anglemod (fpa_lights[n].yaw + 180.f + (Cmd_Argc () > 3 ? (float) atof (Cmd_Argv (3)) : 0.f));
}

// testing aid: fpa_testprop <model> [ahead] [left] [turn] [skin]: the model
// progs/<model>.mdl stood on the floor ahead units (96) in front of you and
// left units (0) to your left, facing you, turned by turn degrees (0), in its
// skin number skin (0); gone with the level's props
static void FPA_TestProp_f (void)
{
	float		yaw = DEG2RAD (cl.viewangles[YAW]), ahead, left;
	fpaprop_t	*p;

	if (Cmd_Argc () < 2 || fpa_numprops >= FPA_MAX_PROPS)
	{
		Con_Printf ("fpa_testprop <model> [ahead] [left] [turn] [skin]\n");
		return;
	}
	ahead = Cmd_Argc () > 2 ? (float) atof (Cmd_Argv (2)) : 96.f;
	left = Cmd_Argc () > 3 ? (float) atof (Cmd_Argv (3)) : 0.f;
	p = &fpa_props[fpa_numprops++];
	memset (p, 0, sizeof (*p));
	q_strlcpy (p->name, Cmd_Argv (1), sizeof (p->name));
	p->origin[0] = r_refdef.vieworg[0] + cos (yaw) * ahead - sin (yaw) * left;
	p->origin[1] = r_refdef.vieworg[1] + sin (yaw) * ahead + cos (yaw) * left;
	p->yaw = cl.viewangles[YAW] + 180.f + (Cmd_Argc () > 4 ? (float) atof (Cmd_Argv (4)) : 0.f);
	p->ent.skinnum = Cmd_Argc () > 5 ? atoi (Cmd_Argv (5)) : 0;
	fpa_numposts = -1;
}

static qboolean FPA_IsDoor (char c)
{
	return c == '+' || c == '\'' || c == 'b';
}

static qboolean FPA_IsWall (int x, int y)
{
	char c;
	if (x < 0 || y < 0 || x >= fpa_level.w || y >= fpa_level.h)
		return true;
	c = fpa_level.terrain[y * fpa_level.w + x];
	return c == '#' || c == 'P' || c == 'm' || c == 'q' || c == 'M' || c == 'Q' || (c >= '1' && c <= '8');
}

/*
Open or close the door on square x,y, the player counted as standing on
px,py. Angband refuses to close a door on someone in it (cmd-cave.c
do_cmd_close_aux); here the panel stands across the middle of its square, so
closing is refused while the player's body is where the panel would be.
*/
static void FPA_DoorRequest (edict_t *ent, int px, int py, int x, int y)
{
	char		req[64];
	qboolean	closing = fpa_level.terrain[y * fpa_level.w + x] != '+';
	if (closing && x == (int) floor (ent->v.origin[0] / FPA_SQUARE)
		&& y == fpa_level.h - 1 - (int) floor (ent->v.origin[1] / FPA_SQUARE))
	{
		float c[2];
		int axis = FPA_IsWall (x - 1, y) && FPA_IsWall (x + 1, y) ? 1 : 0;	// the panel's thin axis
		FPA_SquareCentre (x, y, c);
		if (fabs (ent->v.origin[axis] - c[axis]) < 8 + 16)
		{
			Con_Printf ("You're standing in that doorway.\n");
			return;
		}
	}
	q_snprintf (req, sizeof (req), "%s %d %d %d %d", closing ? "CLOSE" : "OPEN", px, py, x, y);
	FPA_Ask (req);
}

static void FPA_Use_f (void)
{
	edict_t	*ent;
	int		px, py, dist;
	char	c, req[64];

	if (!FPA_Ready ())
	{
		if (cl.worldmodel && !FPA_IsLevel (cl.worldmodel->name))
			FPA_UseFire ();		// the hearth of a map of our own
		return;
	}
	ent = svs.clients[0].edict;
	FPA_PlayerSquare (ent, &px, &py);
	c = fpa_level.terrain[py * fpa_level.w + px];

	// your dropped weapon on your square: pick it up and wield it (9c)
	if (!strcmp (fpa_wielded, "none") && !fpa_swinging)
	{
		q_snprintf (req, sizeof (req), "WIELD %d %d", px, py);
		FPA_Ask (req);
		if (strcmp (fpa_wielded, "none"))
			return;
	}

	// stairs: Angband's own command from this square makes the next level
	if (c == '<' || c == '>')
	{
		q_snprintf (req, sizeof (req), "%s %d %d", c == '>' ? "GO_DOWN" : "GO_UP", px, py);
		FPA_Ask (req);
		return;
	}

	// in a doorway: the player counts as on the side they are nearer
	if (FPA_IsDoor (c))
	{
		float centre[2];
		qboolean ns = FPA_IsWall (px - 1, py) && FPA_IsWall (px + 1, py);	// the passage runs north-south
		FPA_SquareCentre (px, py, centre);
		if (ns)
			FPA_DoorRequest (ent, px, ent->v.origin[1] >= centre[1] ? py - 1 : py + 1, px, py);
		else
			FPA_DoorRequest (ent, ent->v.origin[0] >= centre[0] ? px + 1 : px - 1, py, px, py);
		return;
	}

	// a torch on the wall: what is done waits for the key (FPA_TorchFrame)
	if ((dist = FPA_AimedLight (ent, false)) >= 0)
	{
		if (Cmd_Argc () > 1)
			FPA_Torch (ent, dist, 'T');
		else
		{
			fpa_usetorch = dist;
			fpa_usetime = realtime;
		}
		return;
	}

	// else along the view, to a door on one of the eight squares round the player
	for (dist = 8; dist <= 2 * FPA_SQUARE; dist += 8)
	{
		float a = DEG2RAD (ent->v.angles[1]);
		int x = (int) floor ((ent->v.origin[0] + cos (a) * dist) / FPA_SQUARE);
		int y = fpa_level.h - 1 - (int) floor ((ent->v.origin[1] + sin (a) * dist) / FPA_SQUARE);
		if (x == px && y == py)
			continue;
		if (abs (x - px) > 1 || abs (y - py) > 1 || FPA_IsWall (x, y))
			return;
		if (FPA_IsDoor (fpa_level.terrain[y * fpa_level.w + x]))
		{
			FPA_DoorRequest (ent, px, py, x, y);
			return;
		}
	}
}

static void FPA_TestSwing_f (void)
{
	fpa_testswing = true;
}

void FPA_Init (void)
{
	FPA_DigInit ();
	FPA_FellInit ();
	Cmd_AddCommand ("fpa_connect", FPA_Connect_f);
	Cmd_AddCommand ("fpa_use", FPA_Use_f);
	Cmd_AddCommand ("fpa_ask", FPA_Ask_f);
	Cmd_AddCommand ("fpa_rest", FPA_Rest_f);
	Cmd_AddCommand ("fpa_panel", FPA_Panel_f);
	Cmd_AddCommand ("fpa_radar", FPA_Radar_f);
	Cmd_AddCommand ("fpa_radarlook", FPA_RadarLook_f);
	Cmd_AddCommand ("fpa_set", FPA_Set_f);
	Cmd_AddCommand ("fpa_goto", FPA_Goto_f);
	Cmd_AddCommand ("fpa_save", FPA_Save_f);
	Cmd_AddCommand ("fpa_load", FPA_Save_f);
	Cmd_AddCommand ("fpa_gotoprop", FPA_GotoProp_f);
	Cmd_AddCommand ("fpa_testprop", FPA_TestProp_f);
	Cmd_AddCommand ("fpa_gotolight", FPA_GotoLight_f);
	Cvar_RegisterVariable (&fpa_holdsky);
	Cvar_RegisterVariable (&fpa_body);
	Cvar_RegisterVariable (&fpa_shadow);
	Cvar_RegisterVariable (&fpa_nearest_lights);
	Cmd_AddCommand ("fpa_checklevel", FPA_CheckLevel_f);
	Cmd_AddCommand ("fpa_testswing", FPA_TestSwing_f);
}

#include "fpa_fell.c"
#include "fpa_body.c"
