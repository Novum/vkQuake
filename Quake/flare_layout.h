/* A lens flare, laid out: the parts a lens makes of one bright light, as
 * squares on the screen. No engine dependencies.
 *
 * A light gives a glow and rays where it is, a row of blocks of light right
 * across the picture opposite it, of all widths and heights, a line
 * through it with fainter lines beside it, a ring about it, the shape of the
 * iris thrown several times along the line from the light through the
 * middle of the picture, and a wide faint ring opposite it. The brighter the
 * light the larger and brighter all of them are, and a faint light has
 * little but its glow, its rays and its line.
 */
#ifndef QUIVER_FLARE_LAYOUT_H
#define QUIVER_FLARE_LAYOUT_H
#include <stdint.h>

/* Which part a square is: as Shaders/flare.inc has them. */
enum
{
	FLARE_GLOW,
	FLARE_STREAK,
	FLARE_GHOST,
	FLARE_RING,
	FLARE_STAR,
	FLARE_BARS
};

/* A corner of a square: laid out as the engine's plain vertex is. */
typedef struct
{
	float	position[3]; /* where on the screen, -1 to 1 each way; and which part, with its seed after the point */
	float	texcoord[2]; /* -1 to 1 across the square */
	uint8_t color[4];	 /* its colour; and a quarter of how bright it is */
} flare_vertex_t;

typedef struct
{
	float at[2];	/* where the light is on the screen, -1 to 1 each way; it may be a little off it */
	float strength; /* how bright it is to the eye: 1 for a strong light, 2 for the sun */
	float color[3];
	float seed; /* 0 to 1: lights are not all turned the same way */
} flare_source_t;

#define FLARE_PARTS	   16				 /* the most squares one light makes */
#define FLARE_VERTICES (FLARE_PARTS * 6) /* and corners */

/* The squares of one light, two triangles each: how many corners were
 * written to `out`, which has room for FLARE_VERTICES. `aspect` is how many
 * times as wide the picture is as it is high, and `amount` makes all of it
 * brighter or fainter. `squeeze` is that of the lens: 1 for a lens that
 * draws a round thing round, 2 for one that squeezes the picture to half
 * its width, whose flares come out twice as wide as they are high. A light
 * too faint to flare, or too far off the screen, gives none. */
uint32_t Flare_Layout (const flare_source_t *source, float aspect, float amount, float squeeze, flare_vertex_t *out);
#endif
