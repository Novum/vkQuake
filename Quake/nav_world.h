/* A navigable world: tiles of generated floors (nav_tile.h), the graph made
 * of them (nav_build.h), and the two questions agents ask of it: where am I,
 * and which way to my goal. No engine dependencies.
 *
 * Agents that share a goal share its search: the way from every polygon to
 * the goal's is found once (NavSearch_Field) and kept while agents ask for
 * it, so a step costs a lookup however many agents take it.
 *
 * A world serves one thread.
 */
#ifndef QUIVER_NAV_WORLD_H
#define QUIVER_NAV_WORLD_H
#include "nav_graph.h"
#include "nav_tile.h"

typedef struct nav_world_s nav_world_t;

typedef struct
{
	uint32_t tiles, tiles_with_floors, floors, polygons, adjacencies, triangles;
	uint32_t graph_builds, field_builds; /* since the world was made */
	double build_ms, graph_ms;			 /* the last of each */
} nav_world_stats_t;

typedef enum
{
	NAV_STEP_MOVING,
	NAV_STEP_ARRIVED,  /* within reach of the goal */
	NAV_STEP_NO_ROUTE, /* the goal stands on no floor, or no floor leads there */
	NAV_STEP_OFF_MESH  /* the agent stands on no floor */
} nav_step_t;

nav_world_t *NavWorld_Create (const nav_config_t *config);
void NavWorld_Destroy (nav_world_t *world);
/* Builds every tile the triangles reach, replacing what the world held, and
 * its graph. Each triangle is three corners. `now` returns milliseconds, for
 * the statistics; it may be NULL. */
bool NavWorld_Build (nav_world_t *world, const float (*triangles)[3][3], uint32_t count, double (*now) (void));
/* Obstacles that stand on floors without being walked on: see NavTile_Stamp.
 * The graph follows at the next NavWorld_Update. */
void NavWorld_ClearStamps (nav_world_t *world);
void NavWorld_Stamp (nav_world_t *world, const float mins[3], const float maxs[3]);
/* Makes the graph agree with the stamps. Cheap when nothing changed. */
bool NavWorld_Update (nav_world_t *world, double (*now) (void));

const nav_graph_t *NavWorld_Graph (const nav_world_t *world);
void NavWorld_Stats (const nav_world_t *world, nav_world_stats_t *stats);
/* The polygon whose floor lies nearest to the point's height, no further
 * than `reach` above or below it, or NAV_NONE. floor_z may be NULL. */
uint32_t NavWorld_Locate (const nav_world_t *world, const float point[3], float reach, float *floor_z);
/* Moves a point standing on a floor up to `distance` along the floors toward
 * a goal, stopping `arrive` short of it. position[2] is the height of the
 * floor under the point, on the way in (to within `reach`) and on the way
 * out. The point is not moved unless the result is NAV_STEP_MOVING.
 * lane, 0 to 1, is where the agent passes an opening it has to turn through:
 * 0 hugs the corner, larger values pass further out, so that agents with
 * different lanes do not all walk one line. */
nav_step_t NavWorld_Step (nav_world_t *world, float position[3], const float goal[3], float distance, float arrive, float reach, float lane);
/* Moves a point standing on a floor sideways by up to `delta` (x and y), as
 * far as it stays on a floor no more than `reach` above or below where it
 * stood. The first of these that does is made: all of it; what there is of
 * it along x; along y; half of it; a quarter; what there is of it along the
 * nearer diagonal; along the other. So a move into a wall goes along the
 * wall, or stops short of it, and one into the cut corner of a floor goes
 * along the cut. For moves from outside the path finding: bodies in the
 * way, a shove.
 * position[2] is the floor's height in and out. True if the point moved. */
bool NavWorld_Nudge (const nav_world_t *world, float position[3], const float delta[2], float reach);
#endif
