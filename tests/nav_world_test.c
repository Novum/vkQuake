/* A navigable world built from triangles: locating, stepping toward a goal
 * through a hall of pillars and up stairs, shared searches, and stamps.
 * Ends with the cost of stepping 8192 agents, printed and not asserted. */
#include "nav_world.h"
#include "nav_search.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static const nav_config_t config = {.cell_size = 8, .cell_height = 2, .base_z = -1024, .agent_height = 56, .agent_step = 18, .agent_radius = 16, .walkable_slope = 0.7f};

static float (*triangles)[3][3];
static uint32_t count, capacity;

static void Triangle (const float a[3], const float b[3], const float c[3])
{
	if (count == capacity)
	{
		capacity = capacity ? capacity * 2 : 1024;
		triangles = realloc (triangles, capacity * sizeof (*triangles));
		assert (triangles);
	}
	memcpy (triangles[count][0], a, sizeof (float[3]));
	memcpy (triangles[count][1], b, sizeof (float[3]));
	memcpy (triangles[count++][2], c, sizeof (float[3]));
}

static void Quad (const float a[3], const float b[3], const float c[3], const float d[3]) { Triangle (a, b, c); Triangle (a, c, d); }

static void Floor (float x0, float y0, float x1, float y1, float z)
{
	const float a[3] = {x0, y0, z}, b[3] = {x1, y0, z}, c[3] = {x1, y1, z}, d[3] = {x0, y1, z};
	Quad (a, b, c, d);
}

static void Box (float x0, float y0, float x1, float y1, float bottom, float top)
{
	Floor (x0, y0, x1, y1, top);
	const float a[3] = {x0, y0, bottom}, b[3] = {x1, y0, bottom}, c[3] = {x1, y1, bottom}, d[3] = {x0, y1, bottom};
	const float e[3] = {x0, y0, top}, f[3] = {x1, y0, top}, g[3] = {x1, y1, top}, h[3] = {x0, y1, top};
	Quad (a, b, f, e); Quad (b, c, g, f); Quad (c, d, h, g); Quad (d, a, e, h);
}

static double Now (void)
{
	struct timespec t;
	clock_gettime (CLOCK_MONOTONIC, &t);
	return (double)t.tv_sec * 1e3 + (double)t.tv_nsec * 1e-6;
}

static uint32_t random_state = 99;
static float Random (float low, float high)
{
	random_state = random_state * 1664525u + 1013904223u;
	return low + (high - low) * (float)(random_state >> 8) / 16777216.0f;
}

int main (void)
{
	nav_config_t bad = config;
	bad.cell_size = 0;
	assert (!NavWorld_Create (&bad) && !NavWorld_Create (NULL));
	nav_world_t *w = NavWorld_Create (&config);
	assert (w && !NavWorld_Graph (w));
	const float origin[3] = {0, 0, 0};
	assert (NavWorld_Locate (w, origin, 64, NULL) == NAV_NONE);
	/* Nothing to build is an empty world, not a failure. */
	assert (NavWorld_Build (w, NULL, 0, NULL) && NavWorld_Graph (w) && NavWorld_Graph (w)->polygon_count == 0);
	float nowhere[3] = {5, 5, 0};
	assert (NavWorld_Step (w, nowhere, origin, 10, 0, 64, 0) == NAV_STEP_OFF_MESH);

	/* A hall from (-512, -512) to (512, 512), so that tiles lie on both sides
	 * of the origin, with 16 pillars, a gallery at z = 128 along its north
	 * side and stairs up to it. */
	Floor (-512, -512, 512, 512, 0);
	for (int y = 0; y < 4; ++y)
		for (int x = 0; x < 4; ++x)
			Box (-400 + 224.0f * x, -400 + 180.0f * y, -336 + 224.0f * x, -336 + 180.0f * y, 0, 256);
	Box (-512, 384, 512, 512, 120, 128);
	/* Wide stairs that climb north and arrive at the gallery's edge head on. */
	for (int i = 0; i < 8; ++i) Box (0, 256 + 16.0f * i, 96, 272 + 16.0f * i, 0, 16.0f * (i + 1));
	/* A short wall just west of the line x = 0, where two tiles meet: the tile
	 * east of it must still keep its floors the agent's radius away. */
	Box (-6, -150, -2, -60, 0, 200);
	/* The hall's walls. */
	Box (-520, -520, -512, 520, 0, 300); Box (512, -520, 520, 520, 0, 300); Box (-520, -520, 520, -512, 0, 300); Box (-520, 512, 520, 520, 0, 300);
	assert (NavWorld_Build (w, (const float (*)[3][3])triangles, count, Now));
	nav_world_stats_t stats;
	NavWorld_Stats (w, &stats);
	const nav_graph_t *g = NavWorld_Graph (w);
	assert (g && stats.triangles == count && stats.tiles >= 16 && stats.tiles_with_floors >= 16 && stats.polygons == g->polygon_count && stats.polygons > 30 && stats.graph_builds == 1);
	printf ("hall: %u triangles, %u tiles (%u with floors), %u floors, %u polygons, %u edges; built in %.2f ms, graph in %.2f ms\n", stats.triangles, stats.tiles,
		stats.tiles_with_floors, stats.floors, stats.polygons, stats.adjacencies / 2, stats.build_ms, stats.graph_ms);

	/* Where things are: on the floor, on the gallery, under it. The pillars
	 * are hollow and the floor runs on beneath them, so there is floor inside
	 * one as well: an island nothing leads to. */
	float z = -1;
	const float open[3] = {-460, -460, 10}, pillar[3] = {-368, -368, 10}, gallery[3] = {-300, 450, 140}, under[3] = {-300, 450, 20}, outside[3] = {-900, 0, 0};
	const uint32_t on_floor = NavWorld_Locate (w, open, 32, &z);
	const uint32_t island = NavWorld_Locate (w, pillar, 32, NULL);
	assert (on_floor != NAV_NONE && z == 0 && island != NAV_NONE && island != on_floor && NavWorld_Locate (w, outside, 32, NULL) == NAV_NONE);
	const uint32_t on_gallery = NavWorld_Locate (w, gallery, 32, &z), below = NavWorld_Locate (w, under, 32, NULL);
	assert (on_gallery != NAV_NONE && z == 128 && below != NAV_NONE && below != on_gallery);
	/* Too far above any floor is nowhere. */
	const float high[3] = {-460, -460, 80};
	assert (NavWorld_Locate (w, high, 32, NULL) == NAV_NONE && NavWorld_Locate (w, high, 100, NULL) == on_floor);
	/* The agent's radius keeps floors off the walls and the pillars. A wall
	 * that stands exactly on a line between columns takes the column on
	 * either side of it, so the floor starts a column further out: 24 units
	 * from these walls for a radius of 16. */
	const float third_column[3] = {0, -490, 0}, fourth_column[3] = {0, -486, 0};
	assert (NavWorld_Locate (w, third_column, 32, NULL) == NAV_NONE && NavWorld_Locate (w, fourth_column, 32, NULL) != NAV_NONE);
	const float by_wall[3] = {-505, 0, 0}, by_pillar[3] = {-410, -368, 0};
	assert (NavWorld_Locate (w, by_wall, 32, NULL) == NAV_NONE && NavWorld_Locate (w, by_pillar, 32, NULL) == NAV_NONE);
	const float across_tiles[3] = {10, -100, 0}, clear_of_it[3] = {30, -100, 0};
	assert (NavWorld_Locate (w, across_tiles, 32, NULL) == NAV_NONE && NavWorld_Locate (w, clear_of_it, 32, NULL) != NAV_NONE);

	nav_search_t *search = NavSearch_Create ();
	nav_path_t path;
	nav_policy_t policy;
	NavPath_Init (&path);
	NavPolicy_Init (&policy);
	/* Walking: from a corner to the far corner, and up to the gallery. Every
	 * step stays on a floor, moves no further than asked, and gets nearer in
	 * the end. */
	const float goals[2][3] = {{460, -460, 0}, {-300, 450, 128}};
	for (int which = 0; which < 2; ++which)
	{
		float at[3] = {-460, 200, 0};
		double walked = 0;
		int steps = 0;
		nav_step_t state = NAV_STEP_MOVING;
		while (state == NAV_STEP_MOVING && steps < 2000)
		{
			const float before[3] = {at[0], at[1], at[2]};
			state = NavWorld_Step (w, at, goals[which], 4, 8, 32, 0);
			const double moved = hypot (at[0] - before[0], at[1] - before[1]);
			assert (moved <= 4.6 && NavWorld_Locate (w, at, 4, NULL) != NAV_NONE && fabsf (at[2] - before[2]) <= 16);
			/* Far from the goal a step is spent in full, across however many polygons. */
			if (state == NAV_STEP_MOVING && hypot (goals[which][0] - at[0], goals[which][1] - at[1]) > 16) assert (moved >= 2.5);
			walked += moved;
			++steps;
		}
		const double straight = hypot (goals[which][0] + 460, goals[which][1] - 200), left = hypot (goals[which][0] - at[0], goals[which][1] - at[1]);
		/* No shorter than the straight line, and not much longer than the
		 * route a path search finds through the polygons' centres. */
		nav_location_t from = {0, {-460, 200, 0}}, to = {0, {goals[which][0], goals[which][1], goals[which][2]}};
		assert (NavSearch_FindPath (search, g, &policy, &from, &to, &path) == NAV_PATH_FOUND);
		/* It stops where the goal is within reach, and no nearer. */
		assert (state == NAV_STEP_ARRIVED && left <= 8.02 && left >= 7.99 && at[2] == goals[which][2] && walked >= straight - 8.5 && walked < path.cost * 1.15);
		printf ("walk %d: %d steps, %.0f units; %.0f in a straight line, %.0f by the path search\n", which, steps, walked, straight, path.cost);
		/* Arrived is arrived: the point no longer moves. */
		const float rest[3] = {at[0], at[1], at[2]};
		assert (NavWorld_Step (w, at, goals[which], 4, 8, 32, 0) == NAV_STEP_ARRIVED && !memcmp (at, rest, sizeof (rest)));
	}
	/* Up an aisle between two rows of pillars with nothing in the way. The
	 * route is chosen over polygon centres, which are far apart where
	 * polygons are large, so it is not the straight line it could be: the
	 * bound here records how far off it is allowed to get. */
	{
		float at[3] = {-300, -480, 0};
		const float clear[3] = {-300, 300, 0};
		double walked = 0;
		nav_step_t state = NAV_STEP_MOVING;
		for (int i = 0; i < 2000 && state == NAV_STEP_MOVING; ++i)
		{
			const float before[2] = {at[0], at[1]};
			state = NavWorld_Step (w, at, clear, 4, 8, 32, 0);
			walked += hypot (at[0] - before[0], at[1] - before[1]);
		}
		assert (state == NAV_STEP_ARRIVED && walked < (780 - 8) * 1.25);
		printf ("aisle: %.0f units for %.0f in a straight line\n", walked, 780.0 - 8);
	}
	/* A goal on no floor, a goal on a floor nothing leads to, and an agent on no floor. */
	float lost[3] = {-505, 0, 0}, standing[3] = {-460, -460, 0};
	assert (NavWorld_Step (w, standing, outside, 4, 8, 32, 0) == NAV_STEP_NO_ROUTE && standing[0] == -460);
	assert (NavWorld_Step (w, standing, pillar, 4, 8, 32, 0) == NAV_STEP_NO_ROUTE && standing[0] == -460);
	assert (NavWorld_Step (w, lost, goals[0], 4, 8, 32, 0) == NAV_STEP_OFF_MESH && lost[0] == -505);
	/* No distance to go is no movement, and not an arrival. */
	assert (NavWorld_Step (w, standing, goals[0], 0, 8, 32, 0) == NAV_STEP_MOVING && standing[0] == -460);

	/* A shove from outside: taken where there is floor; along the wall or
	 * short of it where there is not; along the cut of a floor's corner; and
	 * not at all into a corner or off a storey. */
	{
		float shoved[3] = {-460, -460, 0};
		const float east[2] = {5, 0}, into_wall[2] = {-40, 0}, along[2] = {-40, 6}, nothing[2] = {0, 0}, corner[2] = {-40, -40};
		assert (NavWorld_Nudge (w, shoved, east, 18) && shoved[0] == -455 && shoved[1] == -460 && shoved[2] == 0);
		/* Into a wall 33 off: half of the way, then a quarter, then not at all. */
		assert (NavWorld_Nudge (w, shoved, into_wall, 18) && shoved[0] == -475 && shoved[1] == -460);
		assert (NavWorld_Nudge (w, shoved, into_wall, 18) && shoved[0] == -485 && shoved[1] == -460);
		assert (!NavWorld_Nudge (w, shoved, into_wall, 18) && shoved[0] == -485);
		/* Into it at a slant: along it. */
		assert (NavWorld_Nudge (w, shoved, along, 18) && shoved[0] == -485 && shoved[1] == -454);
		assert (!NavWorld_Nudge (w, shoved, nothing, 18) && !NavWorld_Nudge (w, shoved, corner, 18) && !NavWorld_Nudge (NULL, shoved, east, 18));
		/* At the cut corner of a floor, where there is no room straight on,
		 * nor a quarter of the way: along the cut, whichever way it runs. */
		{
			float		cut[3] = {-417, -408, 0}, other[3] = {-417, -322, 0};
			const float on[3] = {-412, -408, 0}, quarter[3] = {-415.75f, -408, 0};
			assert (NavWorld_Locate (w, cut, 4, NULL) != NAV_NONE && NavWorld_Locate (w, on, 4, NULL) == NAV_NONE && NavWorld_Locate (w, quarter, 4, NULL) == NAV_NONE);
			assert (NavWorld_Nudge (w, cut, east, 18) && cut[0] == -414.5f && cut[1] == -410.5f);
			assert (NavWorld_Nudge (w, other, east, 18) && other[0] == -414.5f && other[1] == -319.5f);
		}
		/* At the gallery's edge: not down onto the floor below it. */
		float up[3] = {-300, 404, 128};
		const float off[2] = {0, -24};
		assert (NavWorld_Locate (w, up, 4, NULL) != NAV_NONE && !NavWorld_Nudge (w, up, off, 18) && up[1] == 404 && up[2] == 128);
	}

	/* One search serves every agent after the same goal; another goal is another search. */
	NavWorld_Stats (w, &stats);
	const uint32_t searches = stats.field_builds;
	/* So far: the three walks' goals and the island inside the pillar. */
	assert (searches == 4);
	for (int i = 0; i < 200; ++i)
	{
		float at[3] = {Random (-480, 480), Random (-480, 300), 0};
		if (NavWorld_Locate (w, at, 32, NULL) == NAV_NONE) continue;
		assert (NavWorld_Step (w, at, goals[0], 4, 8, 32, 0) != NAV_STEP_OFF_MESH);
	}
	NavWorld_Stats (w, &stats);
	assert (stats.field_builds == searches);

	/* Crates stamped across the foot of the stairs cut the gallery off, and
	 * clearing them opens it again. */
	const float crate_mins[3] = {-20, 200, 0}, crate_maxs[3] = {116, 250, 40};
	NavWorld_Stamp (w, crate_mins, crate_maxs);
	assert (NavWorld_Update (w, Now));
	NavWorld_Stats (w, &stats);
	assert (stats.graph_builds == 2);
	float climber[3] = {-460, 200, 0}, descender[3] = {-300, 450, 128};
	assert (NavWorld_Step (w, climber, goals[1], 4, 8, 32, 0) == NAV_STEP_NO_ROUTE);
	/* The same from above, to a goal whose polygon keeps its number when the
	 * graph is made again: what was found in the old graph must not be used. */
	const float corner[3] = {-460, -460, 0};
	assert (NavWorld_Step (w, descender, corner, 4, 8, 32, 0) == NAV_STEP_NO_ROUTE);
	const float in_crate[3] = {48, 228, 0};
	assert (NavWorld_Locate (w, in_crate, 32, NULL) == NAV_NONE);
	/* An update with nothing new builds nothing. */
	assert (NavWorld_Update (w, Now));
	NavWorld_Stats (w, &stats);
	assert (stats.graph_builds == 2);
	NavWorld_ClearStamps (w);
	assert (NavWorld_Update (w, Now));
	NavWorld_Stats (w, &stats);
	assert (stats.graph_builds == 3 && NavWorld_Step (w, climber, goals[1], 4, 8, 32, 0) == NAV_STEP_MOVING && NavWorld_Locate (w, in_crate, 32, NULL) != NAV_NONE);
	assert (NavWorld_Locate (w, corner, 32, NULL) == on_floor && NavWorld_Step (w, descender, corner, 4, 8, 32, 0) == NAV_STEP_MOVING);
	/* And it leads all the way down, by this graph's edges. */
	nav_step_t descent = NAV_STEP_MOVING;
	for (int i = 0; i < 3000 && descent == NAV_STEP_MOVING; ++i) descent = NavWorld_Step (w, descender, corner, 4, 8, 32, 0);
	assert (descent == NAV_STEP_ARRIVED && descender[2] == 0 && hypot (descender[0] + 460, descender[1] + 460) <= 8.02);

	/* 8192 agents chasing one goal that moves: all of them, 200 ticks. */
	enum { AGENTS = 8192, TICKS = 200 };
	static float agents[AGENTS][3];
	int placed = 0;
	while (placed < AGENTS)
	{
		float at[3] = {Random (-490, 490), Random (-490, 370), 0};
		/* On a floor that leads somewhere: not on the island inside a pillar. */
		const nav_step_t probe = NavWorld_Step (w, at, goals[0], 0, 8, 32, 0);
		if (probe != NAV_STEP_MOVING && probe != NAV_STEP_ARRIVED) continue;
		memcpy (agents[placed++], at, sizeof (at));
	}
	NavWorld_Stats (w, &stats);
	const uint32_t before = stats.field_builds;
	uint32_t off = 0, arrived = 0, skipped = 0;
	double slowest = 0;
	const double began = Now ();
	for (int tick = 0; tick < TICKS; ++tick)
	{
		const float angle = (float)tick * 0.02f, goal[3] = {cosf (angle) * 300 + 20, sinf (angle) * 250 - 60, 0};
		/* The goal wanders through pillars: skip it where nothing leads to it. */
		float probe[3] = {-460, -460, 0};
		if (NavWorld_Step (w, probe, goal, 0, 8, 32, 0) == NAV_STEP_NO_ROUTE) { ++skipped; continue; }
		const double tick_began = Now ();
		for (int i = 0; i < AGENTS; ++i)
		{
			const nav_step_t state = NavWorld_Step (w, agents[i], goal, 2.5f, 24, 32, 0);
			off += state == NAV_STEP_OFF_MESH || state == NAV_STEP_NO_ROUTE;
			arrived += state == NAV_STEP_ARRIVED && tick == TICKS - 1;
		}
		if (Now () - tick_began > slowest) slowest = Now () - tick_began;
	}
	const double per_tick = (Now () - began) / (TICKS - skipped);
	assert (skipped < TICKS / 2);
	NavWorld_Stats (w, &stats);
	assert (off == 0);
	printf ("8192 agents: %.3f ms a tick (slowest %.3f), %.0f ns an agent; %u searches for the moving goal; %u standing at it after %d ticks\n", per_tick, slowest,
		per_tick * 1e6 / AGENTS, stats.field_builds - before, arrived, TICKS);

	/* Two open tiles side by side: one polygon each, sharing an edge 208 long.
	 * The edge is crossed where the straight line to the goal crosses it, so
	 * the walk is straight: the agent is never far from that line. */
	{
		nav_world_t *open_world = NavWorld_Create (&config);
		static const float floor_triangles[2][3][3] = {{{0, 0, 0}, {512, 0, 0}, {512, 256, 0}}, {{0, 0, 0}, {512, 256, 0}, {0, 256, 0}}};
		assert (open_world && NavWorld_Build (open_world, floor_triangles, 2, NULL) && NavWorld_Graph (open_world)->polygon_count == 2);
		float at[3] = {40, 200, 0};
		const float there[3] = {470, 210, 0};
		double walked = 0;
		nav_step_t state = NAV_STEP_MOVING;
		double strayed = 0;
		for (int i = 0; i < 500 && state == NAV_STEP_MOVING; ++i)
		{
			const float before[2] = {at[0], at[1]};
			state = NavWorld_Step (open_world, at, there, 4, 8, 32, 0);
			walked += hypot (at[0] - before[0], at[1] - before[1]);
			/* Distance from the line through the start and the goal. */
			strayed = fmax (strayed, fabs ((at[0] - 40) * 10 - (at[1] - 200) * 430) / hypot (430, 10));
		}
		const double straight = hypot (430, 10) - 8;
		assert (state == NAV_STEP_ARRIVED && walked < straight * 1.002 && strayed < 0.5);
		/* Where the line to the goal misses the shared edge, the nearer end of
		 * the edge is rounded: from low in the first tile to high in the second
		 * past a wall that leaves the top of the edge open. */
		NavWorld_Destroy (open_world);
		open_world = NavWorld_Create (&config);
		static const float walled[4][3][3] = {{{0, 0, 0}, {512, 0, 0}, {512, 256, 0}}, {{0, 0, 0}, {512, 256, 0}, {0, 256, 0}},
			{{256, -8, 0}, {256, 120, 0}, {256, 120, 100}}, {{256, -8, 0}, {256, 120, 100}, {256, -8, 100}}};
		assert (NavWorld_Build (open_world, walled, 4, NULL));
		float low[3] = {120, 40, 0};
		const float beyond[3] = {400, 40, 0};
		double highest = 0;
		state = NAV_STEP_MOVING;
		for (int i = 0; i < 500 && state == NAV_STEP_MOVING; ++i)
		{
			state = NavWorld_Step (open_world, low, beyond, 4, 8, 32, 0);
			highest = fmax (highest, low[1]);
		}
		/* Round the wall's end at y = 120, keeping the radius and a column from it. */
		assert (state == NAV_STEP_ARRIVED && highest > 136 && highest < 160);
		/* An agent in the outermost lane passes further from the corner: by up
		 * to half of the edge it crosses there, which is one polygon's share
		 * of the opening and not all of it. */
		float wide[3] = {120, 40, 0};
		double widest = 0;
		state = NAV_STEP_MOVING;
		for (int i = 0; i < 500 && state == NAV_STEP_MOVING; ++i)
		{
			state = NavWorld_Step (open_world, wide, beyond, 4, 8, 32, 1);
			widest = fmax (widest, wide[1]);
		}
		assert (state == NAV_STEP_ARRIVED && widest > highest + 8 && widest < 240);
		/* The same with the opening at the other end of the edge: lanes go out
		 * from whichever corner is turned on. */
		NavWorld_Destroy (open_world);
		open_world = NavWorld_Create (&config);
		static const float mirrored[4][3][3] = {{{0, 0, 0}, {512, 0, 0}, {512, 256, 0}}, {{0, 0, 0}, {512, 256, 0}, {0, 256, 0}},
			{{256, 136, 0}, {256, 264, 0}, {256, 264, 100}}, {{256, 136, 0}, {256, 264, 100}, {256, 136, 100}}};
		assert (NavWorld_Build (open_world, mirrored, 4, NULL));
		const float far_side[3] = {400, 216, 0};
		double lowest[2] = {1e9, 1e9};
		for (int outer = 0; outer < 2; ++outer)
		{
			float from[3] = {120, 216, 0};
			state = NAV_STEP_MOVING;
			for (int i = 0; i < 500 && state == NAV_STEP_MOVING; ++i)
			{
				state = NavWorld_Step (open_world, from, far_side, 4, 8, 32, (float)outer);
				lowest[outer] = fmin (lowest[outer], from[1]);
			}
			assert (state == NAV_STEP_ARRIVED);
		}
		assert (lowest[0] < 120 && lowest[0] > 96 && lowest[1] < lowest[0] - 8 && lowest[1] > 16);
		NavWorld_Destroy (open_world);
	}
	NavPath_Free (&path);
	NavSearch_Destroy (search);
	NavWorld_Destroy (w);
	free (triangles);
	puts ("PASS: navigable world");
	return 0;
}
