// fpa_ground.h: First-Person Angband: the ground's water and what grows on it
// (DESIGN.md "Dry spells", "Living plants"). Our game's rules, nothing drawn here and
// nothing of the engine used, so they can be run over many years by themselves
// (build/scripts/dry-spells/ground_test.c).

#ifndef FPA_GROUND_H
#define FPA_GROUND_H

// what a quarter-day gave the ground (angband-server game-world.c fpa_ground_weather)
typedef struct
{
	int		q;
	float	rain, dry;			// mm: fallen; what sun and warmth take from wet ground
	float	sun;				// 0-1, the light plants grow by
	float	temp;				// the day's mean, degrees C
	float	from, wind;			// degrees, 0 north, clockwise; 0-100
	float	snow;				// cm lying
} fpaquarter_t;

// a place's squares, as the map has them
enum { FPA_G_NONE, FPA_G_OPEN, FPA_G_ROOF, FPA_G_SOLID };	// what is over the ground
typedef struct
{
	int			w, h;
	float		cell;			// units a square
	const unsigned char *grass;	// where grass can grow: how much of it at most, 255 all, 0 none
	const unsigned char *over;	// FPA_G_*
	const float	*top, *under;	// units above the ground: of what stands or hangs there, and its underside (a roof's)
	const unsigned char *wood;	// how much leaf is overhead: 0-127 of trees that shed it, 128-255 of needles; or NULL
	int			dry;			// the dry country's flowers, not Upper Michigan's
	float		x, y;			// units: its first square, so that the ground's patches lie where they lay when another part of the land is worked out
	const unsigned char *how;	// two a square: how dry a land it is (straw even in a wet year), how near open water; or NULL
	int			plain;			// only the grass is asked for: no flowers
} fpaplace_t;

enum { FPA_FESCUE, FPA_MEADOW, FPA_COCKSFOOT, FPA_FOG_GRASS, FPA_GRASSES };

// the wildflowers (DESIGN.md "Wildflowers"), as in fpa_ground.c flowers[] and in
// game/tools/make_flowers.py; 0 none
enum
{
	FPA_TRILLIUM = 1, FPA_TROUT_LILY, FPA_SPRING_BEAUTY, FPA_BLOODROOT, FPA_BLUE_VIOLET, FPA_YELLOW_VIOLET,
	FPA_MAYFLOWER, FPA_BUNCHBERRY, FPA_BLUEBEAD, FPA_LADYS_SLIPPER, FPA_TWINFLOWER,
	FPA_MARSH_MARIGOLD, FPA_BLUE_FLAG, FPA_ANEMONE, FPA_JOE_PYE, FPA_TURTLEHEAD, FPA_JEWELWEED,
	FPA_STRAWBERRY, FPA_BUTTERCUP, FPA_DAISY, FPA_YARROW, FPA_CLOVER, FPA_SUSAN, FPA_GOLDENROD, FPA_ASTER,
	FPA_LUPINE, FPA_COLUMBINE, FPA_HAREBELL, FPA_WOOD_LILY, FPA_BERGAMOT, FPA_FIREWEED,
	FPA_BALSAMROOT, FPA_FLAX, FPA_PRAIRIE_SMOKE, FPA_PENSTEMON, FPA_PAINTBRUSH, FPA_FLOWERS
};

typedef struct
{
	float	water;				// mm
	float	damp;				// 0-1, how wet it has been, over about six game days
	float	thick, tall;		// 0-1; meters
	float	brown;				// 0-1
	float	rich;				// 0-1
	float	thirst;				// quarters brown on end
	float	bloom;				// 0-1
	unsigned char	kind;
	unsigned char	flower;		// the wildflower rooted here, 0 none
	float	root;				// 0-1, how strong it is: it flowers from about a third
	float	up, open;			// 0-1: grown this year; how many of its flowers are open
	float	parched;			// quarters brown since last spring
} fpasquare_t;

// what stays the same of a square
typedef struct
{
	float	holds;				// mm of water
	float	deep;				// how deep the ground water lies, 0-1
	float	luck, luck2;		// 0-1, in patches; its own
	float	crop;				// 0-1, how much beasts leave standing
	float	pretty;				// 0-1, how flowery, in patches
	float	sour;				// 0 sweet (lime) to 1 sour
	float	shed;				// how many roof squares' rain drips here
	float	sun[3];				// 0-1, the share of the sun it sees: midwinter, the equinox, midsummer
	float	near_;				// units: the highest thing that stands or hangs near enough to matter, 0 none
	int		clear;				// squares to the nearest wall or roof, 0 under one
} fpasoil_t;

typedef struct
{
	fpaplace_t	at;
	unsigned int	seed;
	int			yearlong;		// quarters
	int			q;				// worked out to the end of this quarter
	float		table;			// 0-1, how high the ground water stands
	float		dryroll, greenroll;	// this dry spell's dice, this greening's
	int			wet;			// the last quarter was a soaking one
	float		dead, fallen;	// 0-1: killed by the snow; pressed down by it
	float		mild;			// degrees C: how much warmer than usual the last two months were
	float		melt;			// real days from the first of March to the last snow of spring
	fpasquare_t	*sq;
	fpasoil_t	*soil;
	unsigned char	*bank;		// the wildflowers' seed in the soil: FPA_FLOWERS a square, 0-255
	float		*was;			// scratch: a square's water, -1 no grass; one wider each way than the place
} fpaground_t;

void FPA_GroundFree (fpaground_t *g);
// the place as if it had just been sown; run some years over it
void FPA_GroundStart (fpaground_t *g, const fpaplace_t *at, unsigned int seed, int yearlong, int q);
void FPA_GroundStep (fpaground_t *g, const fpaquarter_t *w);
// four bytes a square: 0 no grass land, else 1 bare to 255 thick; meters tall; kind * 64; brown
// 0-1: how hard a crust the snow has at the end of the last of these n quarters
float FPA_SnowCrust (const fpaquarter_t *w, int n);
void FPA_GroundLook (const fpaground_t *g, unsigned char *out);
// four bytes a square: the wildflower there (0 none); 0-255: how many of its flowers are open, how far it has grown, how strong it is
void FPA_FlowerLook (const fpaground_t *g, unsigned char *out);

#endif
