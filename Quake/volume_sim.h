/* Smoke, and whatever else hangs in the air: a fluid on a grid. No engine
 * dependencies.
 *
 * Space is cut into cells, and the cells are kept in blocks of eight a side.
 * A block is there only where there is something in it, so a volume may be
 * a trail of smoke through a whole map, or it may be given a size, come
 * round on itself at its sides and be there entirely: a sky of clouds.
 *
 * A cell has how much is in it, how warm that is, and which way it is
 * going. Each step what is warm goes up and what is heavy down; what turns
 * is kept turning; the going is made such that nothing piles up and nothing
 * goes into a wall; and all of it is carried along by its own going. What
 * is in a cell thins out with time, and cools.
 *
 * This is the solver of Stam's "Stable Fluids" with the swirl put back as
 * Fedkiw has it, on cells that are not all there.
 */
#ifndef QUIVER_VOLUME_SIM_H
#define QUIVER_VOLUME_SIM_H
#include <stdbool.h>
#include <stdint.h>

#define VOLUME_BLOCK 8	 /* cells along a block */
#define VOLUME_CELLS 512 /* and in one */

typedef struct volume_s volume_t;

/* Whether a place is in something that stops what is in the air. */
typedef bool (*volume_solid_t) (void *user, const float point[3]);

typedef struct
{
	float	 cell; /* how many units a cell is across */
	uint32_t most; /* the most blocks there may be at once */
	/* A volume of a size: how many blocks it is along each axis, or 0 for
	 * an axis it has no end on. Along one that comes round, what leaves at
	 * one side comes in at the other. Along one that does not there is a
	 * wall at each end. */
	int32_t span[3];
	bool	round[3];
	bool	whole; /* every block of a volume of a size is there from the start, and stays */
	float	rise;  /* how fast what is as warm as 1 is sent upward, in units a second squared */
	float	weigh; /* and what is as thick as 1 downward */
	float	hottest; /* what is warmer than this is sent upward no faster than what is as warm as this: 0 for no such limit */
	float	fade;  /* seconds in which what is in a cell thins to about a third; 0 for never */
	float	cool;  /* and in which it cools so */
	float	drag;  /* seconds in which its going slows so; 0 for never */
	float	swirl; /* how much of the turning the grid loses is put back: 0 for none, about 2 for a lot */
	int		rounds; /* how many times over the going is made to pile nothing up */
	float	thin;	/* a block with nothing in it thicker than this is given up */
	float	keep;	/* once it has been so for this many seconds */
	float	fastest; /* nothing goes faster than this, in units a second */
	/* What the world is: asked once for each cell of a block when the block
	 * is made. NULL for a world with nothing in it. It is asked from within
	 * Volume_Step, on whatever thread that is called on. */
	volume_solid_t solid;
	void		  *user;
} volume_settings_t;

volume_t *Volume_Create (const volume_settings_t *settings);
void	  Volume_Free (volume_t *volume);
/* Nothing is in it any more. A whole volume keeps its blocks, empty. */
void Volume_Clear (volume_t *volume);
/* The settings may be changed between steps: all but the size of a cell,
 * the number of blocks, the size and what the world is. */
volume_settings_t *Volume_Settings (volume_t *volume);

/* A puff: within `radius` of `at`, `thick` more of the stuff at the middle
 * and none at the edge, as warm as `warm`, going `going` and away from the
 * middle at `burst` units a second. It is in the volume from the next step.
 * False if no more puffs can be kept until then. */
bool Volume_Emit (volume_t *volume, const float at[3], float radius, float thick, float warm, const float going[3], float burst);

/* Every cell of every block there is has what `fill` says: how thick and
 * how warm, for the cell at a place counted in cells. For a whole volume to
 * begin with something in it. */
typedef void (*volume_fill_t) (void *user, const int32_t cell[3], float *thick, float *warm);
void Volume_Fill (volume_t *volume, volume_fill_t fill, void *user);

/* Takes it `seconds` on. */
void Volume_Step (volume_t *volume, float seconds);

/* How many blocks there are, and one of them: where it is, counted in
 * blocks, and how thick and how warm each of its cells is, x fastest. What
 * is given is good until the next step. False for a block that is all wall:
 * there is nothing in it and never will be. */
uint32_t Volume_BlockCount (const volume_t *volume);
bool	 Volume_Block (const volume_t *volume, uint32_t index, int32_t at[3], const float **thick, const float **warm);
/* The same, for the block at a place counted in blocks, or false. */
bool Volume_BlockAt (const volume_t *volume, const int32_t at[3], const float **thick, const float **warm);

/* How thick it is at a place, how warm, and which way it goes there. */
float Volume_Thick (const volume_t *volume, const float point[3]);
float Volume_Warm (const volume_t *volume, const float point[3]);
void  Volume_Going (const volume_t *volume, const float point[3], float going[3]);
/* Where it is warmest: for what gives light to be given a light. A block
 * with cells warmer than `least` is one: where the middle of that warmth is,
 * how much there is of it (how much warmer than `least` each cell is, added
 * up, times a cell's size), and how warm its warmest cell is. As many of
 * them as there is room for, those with the most first; how many. */
typedef struct
{
	float at[3], heat, warmest;
} volume_glow_t;
uint32_t Volume_Glows (const volume_t *volume, float least, volume_glow_t *out, uint32_t room);

/* All there is of it: how thick each cell is, added up, times a cell's size. */
double Volume_Amount (const volume_t *volume);
/* Curls for what is drawn of a volume to be thin along: a cube of `size`
 * bytes a side, a power of two and at least 32, of noise that comes round
 * on itself on every side, coarse and fine together. */
void Volume_Curls (uint8_t *texels, int size);
/* The most the going still piles up in any cell, in cells a second a cell:
 * 0 for a going that piles nothing up anywhere. */
float Volume_Piling (volume_t *volume);
#endif
