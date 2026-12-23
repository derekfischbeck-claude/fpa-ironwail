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

#define FPA_PORT		47390
#define FPA_TICRATE		35			// the server's tic (UZDoom's)
#define FPA_MAX_THINGS	1024		// Angband's level-monster-max (constants.txt)
#define FPA_MONSTER_SIZE	64		// a monster's letter, units tall
#define FPA_OBJECT_SIZE		32

extern cvar_t fpa_turn, fpa_weather, fpa_strength, fpa_timespeed, fpa_carried_light;	// gl_rlight.c, cl_main.c
extern cvar_t fpa_windfrom, fpa_windspeed, fpa_temp, fpa_snowdepth, fpa_ice, fpa_driftfrom, fpa_driftstrength;	// gl_rlight.c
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
#define FPA_MAX_PROPS	256		// the server's FPA_PROPS_MAX
#define FPA_MAX_POSTS	1024
typedef struct
{
	char		name[32];
	float		origin[2], yaw;
	entity_t	ent;
} fpaprop_t;

static fpaprop_t	fpa_props[FPA_MAX_PROPS];
static int			fpa_numprops;
static float		fpa_posts[FPA_MAX_POSTS][4];	// what stands in the snow: x, y, radius, height
static int			fpa_numposts = -1;			// -1 until worked out for these props
static void			FPA_DrawProps (void);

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
static int			fpa_usetorch = -1;	// the torch E was pressed at, till it is let go or held long enough
static double		fpa_usetime;
static void			FPA_LightLine (const char *line);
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

static qboolean fpa_setclock;	// a new game or a load: take the server's time as it is

static void FPA_Sky (const char *s)
{
	int		day, time, season, moon, weather, was, blend, flash, light, strength, wasstrength, sight;
	int		windfrom, wind, temp, snow, ice, driftfrom, drift, dayturns, seasondays, moondays;
	double	turn;
	if (sscanf (s, "sky %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d", &day, &time, &season, &moon,
		&weather, &was, &blend, &flash, &light, &strength, &wasstrength, &sight, &windfrom, &wind, &temp, &snow, &ice,
		&driftfrom, &drift, &dayturns, &seasondays, &moondays) != 22 || dayturns < 1000)
		return;
	// the server's calendar: the day's length, the days of a season and of the moon
	fpa_dayturns = dayturns;
	fpa_seasondays = q_max (1, seasondays);
	fpa_moondays = q_max (1, moondays);
	// the engine's clock runs at the server's pace; it is set again only when
	// it has drifted (the time comes in thousandths of a day, 120 game turns)
	turn = day * fpa_dayturns + time * (fpa_dayturns / 1000.0);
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
	fpa_numposts = -1;
	memset (fpa_lights, 0, sizeof (fpa_lights));
	fpa_numnear = 0;
	fpa_usetorch = -1;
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

static const fpacrown_t *FPA_CrownOf (const fpaprop_t *p)
{
	int			i, j, k, n, size;
	char		path[64];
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
	q_snprintf (path, sizeof (path), "progs/%s.mdl", p->name);
	buf = COM_LoadMallocFile (path, NULL);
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
	free (buf);
	for (i = n = 0, clear = 0.f; i < FPA_CROWN_SIDE * FPA_CROWN_SIDE; i++)
		if (c->layers[i] > 0.f)
		{
			c->up[i] /= c->layers[i];
			clear += exp (-c->layers[i]);
			n++;
		}
	Con_DPrintf ("FPA: crown %s skin %d: %d squares, %.0f%% open\n", c->name, c->skin, n, 100.f * clear / q_max (n, 1));
	return c;
}

// for each column of the map three numbers: the first left alone, how many layers of leaf
// and branch are over it, and how high; false when nothing has changed (all: do it anyway)
qboolean FPA_Crowns (float *out, int nx, int ny, const vec3_t origin, float cell, qboolean all)
{
	static int	done, mark;
	int			i, x, y, k, now = 0, n = q_max (1, (int) (cell / FPA_CROWN_CELL));
	int			num = cl.worldmodel && FPA_IsLevel (cl.worldmodel->name) ? fpa_numprops : 0;	// no other map shows them

	for (i = 0; i < num; i++)
		now = now * 31 + fpa_props[i].ent.skinnum + (int) fpa_props[i].origin[0] * 7 + (int) fpa_props[i].origin[1];
	if (!all && done == num && mark == now)
		return false;
	done = num;
	mark = now;
	for (i = 0; i < nx * ny; i++)
		out[i * 3 + 1] = out[i * 3 + 2] = 0.f;
	for (i = 0; i < num; i++)
	{
		const fpaprop_t		*p = &fpa_props[i];
		const fpacrown_t	*c = FPA_CrownOf (p);
		float	co = cos (DEG2RAD (p->yaw)), si = sin (DEG2RAD (p->yaw)), reach = FPA_CROWN_SIDE * FPA_CROWN_CELL * 0.5f;
		int		x0 = q_max (0, (int) ((p->origin[0] - reach - origin[0]) / cell)), x1 = q_min (nx - 1, (int) ((p->origin[0] + reach - origin[0]) / cell));
		int		y0 = q_max (0, (int) ((p->origin[1] - reach - origin[1]) / cell)), y1 = q_min (ny - 1, (int) ((p->origin[1] + reach - origin[1]) / cell));
		for (y = y0; y <= y1; y++)
			for (x = x0; x <= x1; x++) for (k = 0; k < n * n; k++)
			{
				float	dx = origin[0] + (x + (k % n + 0.5f) / n) * cell - p->origin[0], dy = origin[1] + (y + (k / n + 0.5f) / n) * cell - p->origin[1], *o = out + (y * nx + x) * 3, l;
				int		a = (int) floor ((dx * co + dy * si) / FPA_CROWN_CELL) + FPA_CROWN_SIDE / 2, b = (int) floor ((dy * co - dx * si) / FPA_CROWN_CELL) + FPA_CROWN_SIDE / 2;
				if (a < 0 || b < 0 || a >= FPA_CROWN_SIDE || b >= FPA_CROWN_SIDE)
					continue;
				a += b * FPA_CROWN_SIDE;
				if ((l = c->layers[a] / (n * n)) <= 0.f)
					continue;
				o[2] = (o[2] * o[1] + c->up[a] * l) / (o[1] + l);
				o[1] += l;
			}
	}
	return true;
}

static void FPA_DrawProps (void)
{
	int			i;
	fpaprop_t	*p;
	char		path[64];

	for (i = 0, p = fpa_props; i < fpa_numprops; i++, p++)
	{
		if (!p->ent.model)
		{
			q_snprintf (path, sizeof (path), "progs/%s.mdl", p->name);
			p->ent.model = Mod_ForName (path, false);
			if (!p->ent.model)
				continue;
		}
		if (cl_numvisedicts >= MAX_VISEDICTS)
			return;
		p->ent.scale = ENTSCALE_DEFAULT;
		p->ent.origin[0] = p->origin[0];
		p->ent.origin[1] = p->origin[1];
		p->ent.origin[2] = 0.f;
		p->ent.angles[1] = p->yaw;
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

static void FPA_LightLine (const char *line)
{
	int			id, fx, fy, yaw, light;
	char		kind[16];
	fpalight_t	*l;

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
	{"snow", "Lying snow", 0, 300, 5}, {"ice", "Lake ice", 0, 100, 5}, {"nino", "El Nino", -25, 25, 5},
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
	fpa_panel = !fpa_panel && fpa_sock != INVALID_SOCKET;
	fpa_panelasked = 0;
}

static void FPA_Set_f (void)
{
	if (Cmd_Argc () < 2 || fpa_sock == INVALID_SOCKET)
	{
		int i;
		Con_Printf ("fpa_set <name> <value|free>, fpa_set free; later <hours>, and:\n");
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

	if (!fpa_panel)
		return false;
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
	if (fpa_panelrow == FPA_ROW_PACE)
	{
		for (i = 0; i < (int) countof (paces) - 1 && paces[i] < v; i++)
			;
		v = paces[CLAMP (0, i + dir, (int) countof (paces) - 1)];
	}
	else
	{
		// on to the next whole step; a direction goes round, the rest stop at their ends
		int lo = fpa_rows[fpa_panelrow].lo, hi = fpa_rows[fpa_panelrow].hi, step = fpa_rows[fpa_panelrow].step;
		v = (int) (dir > 0 ? floor ((double) v / step) + 1 : ceil ((double) v / step) - 1) * step;
		v = hi == 345 ? (v + 360) % 360 : CLAMP (lo, v, hi);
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

	if (!fpa_panel || !fpa_heldrows[0])
		return;
	GL_SetCanvas (CANVAS_DEFAULT);
	Draw_FillEx (dim, dim, dim * 43, dim * 1.25f * (FPA_ROWS + 2), back, 0.75f);
	for (i = 0; i <= FPA_ROWS; i++)
	{
		v = fpa_almanac[i];
		if (i == FPA_ROWS)
			q_snprintf (val, sizeof (val), "%s", moons[((v + 62) / 125) % 8]);
		else if (!strcmp (fpa_rows[i].name, "season"))
			q_strlcpy (val, seasons[CLAMP (0, v, 3)], sizeof (val));
		else if (!strcmp (fpa_rows[i].name, "day"))
			q_snprintf (val, sizeof (val), "%d of %d", v, fpa_seasondays);
		else if (i == FPA_ROW_HOUR)
			q_snprintf (val, sizeof (val), "%02d:%02d", v / 60, v % 60);
		else if (i == FPA_ROW_PACE)
			q_snprintf (val, sizeof (val), "%d times", v);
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
		else if (!strcmp (fpa_rows[i].name, "nino"))
			q_snprintf (val, sizeof (val), "%+.1f, %s%s", v / 10.0, abs (v) < 5 ? "neither" : abs (v) < 10 ? "weak " :
				abs (v) < 15 ? "moderate " : "strong ", abs (v) < 5 ? "" : v > 0 ? "El Nino" : "La Nina");
		else
			q_snprintf (val, sizeof (val), i == 0 ? "%d" : "%d%%", v);
		q_snprintf (line, sizeof (line), "%c%c%-15s %s", i == fpa_panelrow ? '>' : ' ',
			i < FPA_ROWS && fpa_heldrows[i] == '1' ? '*' : ' ', i < FPA_ROWS ? fpa_rows[i].label : "Moon", val);
		Draw_StringEx (dim * 2, dim * (1.75f + 1.25f * i), dim, line);
	}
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
		else if (!strncmp (line, "light ", 6) || !strncmp (line, "gone light ", 11))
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
		return 1.f;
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
	int		i, n;

	if (!FPA_Ready () || fpa_dead || cl.intermission)
		return;
	n = (int) ceil (M_PI * r / (th * 0.25f));	// steps up one side
	for (i = 0; i <= n; i++)
	{
		float a = (float) M_PI * i / n, x = r * sin (a), y = r * cos (a);	// a = 0 at the bottom
		const float *c = a <= lit * M_PI + 1e-4f ? (fpa_energy >= 100 ? full : filling) : empty;
		Draw_FillEx (-x - th / 2, y - th / 2, th, th, c, 1.f);
		Draw_FillEx (x - th / 2, y - th / 2, th, th, c, 1.f);
	}
	Draw_FillEx (-th / 2, -th / 2, th, th, dot, 1.f);	// the dot in the middle
}

void FPA_ServerFrame (void)
{
	edict_t		*ent;
	const char	*reply;
	char		req[128];
	int			x, y, n, fx, fy, yaw;

	if (fpa_sock == INVALID_SOCKET)
		return;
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
		return;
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
	Cmd_AddCommand ("fpa_connect", FPA_Connect_f);
	Cmd_AddCommand ("fpa_use", FPA_Use_f);
	Cmd_AddCommand ("fpa_ask", FPA_Ask_f);
	Cmd_AddCommand ("fpa_rest", FPA_Rest_f);
	Cmd_AddCommand ("fpa_panel", FPA_Panel_f);
	Cmd_AddCommand ("fpa_set", FPA_Set_f);
	Cmd_AddCommand ("fpa_goto", FPA_Goto_f);
	Cmd_AddCommand ("fpa_save", FPA_Save_f);
	Cmd_AddCommand ("fpa_load", FPA_Save_f);
	Cmd_AddCommand ("fpa_gotoprop", FPA_GotoProp_f);
	Cmd_AddCommand ("fpa_testprop", FPA_TestProp_f);
	Cmd_AddCommand ("fpa_gotolight", FPA_GotoLight_f);
	Cvar_RegisterVariable (&fpa_holdsky);
	Cvar_RegisterVariable (&fpa_nearest_lights);
	Cmd_AddCommand ("fpa_checklevel", FPA_CheckLevel_f);
	Cmd_AddCommand ("fpa_testswing", FPA_TestSwing_f);
}
