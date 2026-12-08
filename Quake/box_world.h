/* A box of any size moved through a world of planes. No engine dependencies.
 *
 * A Quake map is cut into a tree by planes, and comes with the tree cut again
 * for two sizes of box, a player standing and a shambler, so that a box of
 * one of those sizes can be moved through it as a point. Nothing of another
 * size fits: a player crouched is given the standing player's room.
 *
 * Here the solid parts of the first tree, the one what is seen is drawn from,
 * are made into the convex pieces they are, each a set of planes, once for a
 * map. A box is then moved against the pieces themselves, as large as it is.
 * A piece is given the planes a box needs besides its own faces: one square
 * to each axis, and one along each of its edges and square to an axis. With
 * those, where a box first touches a piece is exact, at corners too.
 *
 * What is not drawn is not there: a map's clip brushes are in the other two
 * trees only. Whoever uses this has to see to them.
 */
#ifndef QUIVER_BOX_WORLD_H
#define QUIVER_BOX_WORLD_H
#include <stdbool.h>
#include <stdint.h>

typedef struct
{
	float normal[3];
	float dist;
} boxw_plane_t;

/* A cut. A child that is not negative is another cut; a negative one is
 * what is there: -1 for nothing, -2 for solid, and so on as Quake has them. */
typedef struct
{
	int32_t plane;
	int32_t children[2]; /* in front of the plane, and behind it */
} boxw_node_t;

typedef struct boxw_s boxw_t;

/* Makes the pieces of the tree that begins at `head`. `solid` says which
 * contents stop a box: bit n for contents -n. `extent` is how far from the
 * origin the world goes at most. NULL if there is no memory, or the tree is
 * not one: a child or a plane that is not there, or a cut reached twice. */
boxw_t *BoxWorld_Build (const boxw_node_t *nodes, int32_t node_count, const boxw_plane_t *planes, int32_t plane_count, int32_t head, uint32_t solid, float extent);
void	BoxWorld_Free (boxw_t *world);
/* How many pieces there are, and how many planes they have between them. */
uint32_t BoxWorld_Pieces (const boxw_t *world);
uint32_t BoxWorld_Planes (const boxw_t *world);
/* The corners of piece `piece` as much of it as is in the box from `mins` to
 * `maxs`: at most `room` of them, each once. 0 if none of it is in the box.
 * A piece in the void around a map can be as large as the world; asking for
 * it a box at a time gives it in parts no larger than the box. */
int BoxWorld_PieceCorners (const boxw_t *world, uint32_t piece, const float mins[3], const float maxs[3], float (*corners)[3], int room);

typedef struct
{
	float fraction;	 /* how much of the way was gone before something was met: 1 for all of it */
	float normal[3]; /* the plane that was met, facing the box */
	float dist;
	bool  startsolid; /* the box began in a piece */
	bool  allsolid;	  /* and never left it */
} boxw_trace_t;

/* Moves a box from `start` to `end`: `mins` and `maxs` are its corners from
 * the place that moves. */
void BoxWorld_Sweep (const boxw_t *world, const float start[3], const float end[3], const float mins[3], const float maxs[3], boxw_trace_t *trace);

/* The piece that is on side `side` of cut `node` (0 in front, 1 behind),
 * where that side is solid: -1 if it is not, or it has no room in it. */
int32_t BoxWorld_PieceOf (const boxw_t *world, int32_t node, int side);

/* A say over some pieces, which need not stop a box wherever it meets
 * them: a fence's, which a box may go through where the fence has a hole
 * as large as the box. */
typedef struct
{
	/* For each of the `count` pieces, nonzero if `held` is asked about it.
	 * A piece past `count` is never asked about. */
	const uint8_t *asked;
	uint32_t	   count;
	/* Where on the stretch of the way from `from` to `until` (fractions of
	 * it) the box is first held by the piece: `from` if it is held there
	 * already, and more than `until` if nowhere. A box that begins in the
	 * piece is asked about from 0; one that meets it, from where it comes
	 * to it. For a stop past `from`, `normal` is to be set to the way the
	 * box is held from, facing it. */
	float (*held) (void *user, uint32_t piece, const float start[3], const float end[3], const float mins[3], const float maxs[3], float from, float until, float normal[3]);
	void *user;
} boxw_filter_t;

/* As BoxWorld_Sweep, with the filter's say over the pieces it asks about:
 * a piece that does not hold the box is gone through as if not there. */
void BoxWorld_SweepFiltered (
	const boxw_t *world, const float start[3], const float end[3], const float mins[3], const float maxs[3], const boxw_filter_t *filter, boxw_trace_t *trace);
#endif
