/* From triangles to a path: tiles are built, turned into polygons, joined
 * and searched. Ends with timings of each step, printed and not asserted. */
#include "nav_build.h"
#include "nav_search.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static const nav_config_t config = {.cell_size = 8, .cell_height = 2, .base_z = -1024, .agent_height = 56, .agent_step = 18, .agent_radius = 8, .walkable_slope = 0.7f};

typedef struct { float v[3][3]; } triangle_t;
static triangle_t *triangles;
static uint32_t triangle_count, triangle_capacity;

static void Triangle (const float a[3], const float b[3], const float c[3])
{
	if (triangle_count == triangle_capacity)
	{
		triangle_capacity = triangle_capacity ? triangle_capacity * 2 : 1024;
		triangles = realloc (triangles, triangle_capacity * sizeof (*triangles));
		assert (triangles);
	}
	memcpy (triangles[triangle_count].v[0], a, sizeof (float[3]));
	memcpy (triangles[triangle_count].v[1], b, sizeof (float[3]));
	memcpy (triangles[triangle_count++].v[2], c, sizeof (float[3]));
}

static void Quad (const float a[3], const float b[3], const float c[3], const float d[3])
{
	Triangle (a, b, c);
	Triangle (a, c, d);
}

static void Floor (float x0, float y0, float x1, float y1, float z)
{
	const float a[3] = {x0, y0, z}, b[3] = {x1, y0, z}, c[3] = {x1, y1, z}, d[3] = {x0, y1, z};
	Quad (a, b, c, d);
}

/* A wall in the plane x = `x` from y0 to y1, floor to `top`. */
static void Wall (float x, float y0, float y1, float top)
{
	const float a[3] = {x, y0, 0}, b[3] = {x, y1, 0}, c[3] = {x, y1, top}, d[3] = {x, y0, top};
	Quad (a, b, c, d);
}

static void Box (float x0, float y0, float x1, float y1, float top)
{
	Floor (x0, y0, x1, y1, top);
	Wall (x0, y0, y1, top); Wall (x1, y0, y1, top);
	const float a[3] = {x0, y0, 0}, b[3] = {x1, y0, 0}, c[3] = {x1, y0, top}, d[3] = {x0, y0, top};
	const float e[3] = {x0, y1, 0}, f[3] = {x1, y1, 0}, g[3] = {x1, y1, top}, h[3] = {x0, y1, top};
	Quad (a, b, c, d); Quad (e, f, g, h);
}

/* Builds a tile from the triangles that reach into its bounds. */
static uint32_t BuildTile (nav_tile_builder_t *b, nav_tile_t *tile, int x, int y)
{
	float mins[2], maxs[2];
	NavTile_Bounds (&config, x, y, mins, maxs);
	assert (NavTileBuilder_Begin (b, &config, x, y));
	uint32_t used = 0;
	for (uint32_t i = 0; i < triangle_count; ++i)
	{
		const float (*v)[3] = triangles[i].v;
		if (fmaxf (v[0][0], fmaxf (v[1][0], v[2][0])) < mins[0] || fminf (v[0][0], fminf (v[1][0], v[2][0])) > maxs[0] ||
			fmaxf (v[0][1], fmaxf (v[1][1], v[2][1])) < mins[1] || fminf (v[0][1], fminf (v[1][1], v[2][1])) > maxs[1])
			continue;
		NavTileBuilder_Triangle (b, v[0], v[1], v[2]);
		++used;
	}
	assert (NavTileBuilder_Finish (b, tile));
	return used;
}

typedef struct
{
	int width, height;
	nav_tile_t *tiles;
	uint32_t **polygons;
	nav_graph_t graph;
} world_t;

static void WorldGraph (world_t *w)
{
	NavGraph_Free (&w->graph);
	NavGraph_Init (&w->graph, 1);
	assert (NavGraph_AddArea (&w->graph, NULL) == 0);
	for (int i = 0; i < w->width * w->height; ++i)
	{
		w->polygons[i] = realloc (w->polygons[i], (w->tiles[i].floor_count + 1) * sizeof (uint32_t));
		assert (w->polygons[i] && NavBuild_AddTile (&w->graph, &config, &w->tiles[i], w->polygons[i], NULL));
	}
	for (int y = 0; y < w->height; ++y)
		for (int x = 0; x < w->width; ++x)
		{
			const int i = y * w->width + x;
			if (x + 1 < w->width) assert (NavBuild_JoinTiles (&w->graph, &config, &w->tiles[i], w->polygons[i], &w->tiles[i + 1], w->polygons[i + 1]));
			if (y + 1 < w->height) assert (NavBuild_JoinTiles (&w->graph, &config, &w->tiles[i], w->polygons[i], &w->tiles[i + w->width], w->polygons[i + w->width]));
		}
	assert (NavGraph_Finish (&w->graph, NULL));
}

static void WorldBuild (world_t *w, nav_tile_builder_t *b, int width, int height)
{
	memset (w, 0, sizeof (*w));
	w->width = width; w->height = height;
	w->tiles = calloc ((size_t)(width * height), sizeof (*w->tiles));
	w->polygons = calloc ((size_t)(width * height), sizeof (*w->polygons));
	assert (w->tiles && w->polygons);
	for (int y = 0; y < height; ++y)
		for (int x = 0; x < width; ++x)
			BuildTile (b, &w->tiles[y * width + x], x, y);
	WorldGraph (w);
}

static void WorldFree (world_t *w)
{
	for (int i = 0; i < w->width * w->height; ++i) { NavTile_Free (&w->tiles[i]); free (w->polygons[i]); }
	free (w->tiles); free (w->polygons);
	NavGraph_Free (&w->graph);
}

static double Now (void)
{
	struct timespec t;
	clock_gettime (CLOCK_MONOTONIC, &t);
	return (double)t.tv_sec * 1e6 + (double)t.tv_nsec * 1e-3;
}

int main (void)
{
	nav_tile_builder_t *b = NavTileBuilder_Create ();
	nav_search_t *s = NavSearch_Create ();
	nav_path_t path;
	NavPath_Init (&path);
	nav_policy_t policy;
	NavPolicy_Init (&policy);
	world_t w;

	/* An open floor is one polygon a tile, joined along the whole shared edge. */
	Floor (-100, -100, 612, 356, 0);
	WorldBuild (&w, b, 2, 1);
	assert (w.graph.polygon_count == 2 && w.graph.adjacency_count == 2);
	assert (w.graph.adjacencies[0].span[0][0] == 256 && w.graph.adjacencies[0].span[0][1] == 0 && w.graph.adjacencies[0].span[1][1] == 256);
	assert (w.polygons[0][0] == 0 && w.polygons[1][17] == 1);
	nav_location_t start = {0, {40, 40, 0}}, goal = {0, {460, 40, 0}};
	assert (NavSearch_FindPath (s, &w.graph, &policy, &start, &goal, &path) == NAV_PATH_FOUND && path.target_count == 1);
	{
		/* Only the tile to the east or north is joined, and only where its
		 * floor is one the link could mean: here the eastern tile was built
		 * from a floor 64 higher, as if it were out of date. */
		nav_graph_t g;
		nav_tile_t raised;
		uint32_t raised_polygons[NAV_TILE_SIDE * NAV_TILE_SIDE];
		NavGraph_Init (&g, 0); NavTile_Init (&raised);
		assert (NavGraph_AddArea (&g, NULL) == 0 && NavBuild_AddTile (&g, &config, &w.tiles[0], w.polygons[0], NULL) &&
				NavBuild_AddTile (&g, &config, &w.tiles[1], w.polygons[1], NULL));
		assert (!NavBuild_JoinTiles (&g, &config, &w.tiles[1], w.polygons[1], &w.tiles[0], w.polygons[0]));
		assert (!NavBuild_JoinTiles (&g, &config, &w.tiles[0], w.polygons[0], &w.tiles[0], w.polygons[0]) && g.adjacency_count == 0);
		assert (NavTileBuilder_Begin (b, &config, 1, 0));
		const float a[3] = {-100, -100, 64}, c[3] = {900, -100, 64}, d[3] = {900, 900, 64}, e[3] = {-100, 900, 64};
		NavTileBuilder_Triangle (b, a, c, d); NavTileBuilder_Triangle (b, a, d, e);
		assert (NavTileBuilder_Finish (b, &raised) && raised.floor_count == NAV_TILE_SIDE * NAV_TILE_SIDE);
		assert (NavBuild_AddTile (&g, &config, &raised, raised_polygons, NULL));
		assert (NavBuild_JoinTiles (&g, &config, &w.tiles[0], w.polygons[0], &raised, raised_polygons) && g.adjacency_count == 0);
		assert (NavBuild_JoinTiles (&g, &config, &w.tiles[0], w.polygons[0], &w.tiles[1], w.polygons[1]) && g.adjacency_count == 2);
		NavTile_Free (&raised); NavGraph_Free (&g);
	}
	WorldFree (&w);

	/* A wall across most of the first tile: the way round is through the gap at its north end. */
	Wall (200, -100, 192, 128);
	WorldBuild (&w, b, 2, 1);
	assert (w.graph.polygon_count > 2 && w.graph.polygon_count < 16);
	assert (NavSearch_FindPath (s, &w.graph, &policy, &start, &goal, &path) == NAV_PATH_FOUND);
	bool north = false;
	for (uint32_t i = 0; i < path.target_count; ++i)
	{
		north |= path.targets[i][1] > 192;
		/* Every target keeps the agent's radius from the wall's plane. */
		assert (fabsf (path.targets[i][0] - 200) >= 8 || path.targets[i][1] >= 192 + 8);
	}
	assert (north && path.cost > 460 - 40 + 100 && path.target_count >= 3);
	printf ("round the wall: %u polygons, %u in the corridor, %u targets, cost %.1f\n", w.graph.polygon_count, path.polygon_count, path.target_count, path.cost);
	/* A crate stamped into the gap closes it. */
	const float crate_mins[3] = {150, 190, 0}, crate_maxs[3] = {256, 262, 40};
	assert (NavTile_Stamp (&w.tiles[0], &config, crate_mins, crate_maxs) > 0);
	WorldGraph (&w);
	assert (NavSearch_FindPath (s, &w.graph, &policy, &start, &goal, &path) == NAV_PATH_NO_LOCAL_ROUTE);
	for (uint32_t i = 0; i < w.tiles[0].floor_count; ++i) assert (NavTile_Blocked (&w.tiles[0], i) == (w.polygons[0][i] == NAV_NONE));
	NavTile_ClearStamps (&w.tiles[0]);
	WorldGraph (&w);
	assert (NavSearch_FindPath (s, &w.graph, &policy, &start, &goal, &path) == NAV_PATH_FOUND);
	WorldFree (&w);

	/* Stairs up to a gallery over the floor: two storeys joined by the steps alone. */
	triangle_count = 0;
	Floor (-100, -100, 356, 356, 0);
	for (int i = 0; i < 8; ++i) Box (64 + 16.0f * i, 96, 80 + 16.0f * i, 160, 16.0f * (i + 1));
	Floor (192, -100, 356, 356, 128);
	WorldBuild (&w, b, 1, 1);
	start = (nav_location_t){0, {20, 128, 0}}; goal = (nav_location_t){0, {230, 20, 128}};
	assert (NavSearch_FindPath (s, &w.graph, &policy, &start, &goal, &path) == NAV_PATH_FOUND && path.polygon_count >= 9);
	printf ("up the stairs: %u polygons, %u in the corridor, cost %.1f\n", w.graph.polygon_count, path.polygon_count, path.cost);
	/* Under the gallery is another place than on it. */
	nav_location_t under = {0, {230, 20, 0}};
	assert (NavSearch_FindPath (s, &w.graph, &policy, &start, &under, &path) == NAV_PATH_FOUND && path.polygons[path.polygon_count - 1] != NAV_NONE);
	const uint32_t below = path.polygons[path.polygon_count - 1];
	assert (NavSearch_FindPath (s, &w.graph, &policy, &start, &goal, &path) == NAV_PATH_FOUND && path.polygons[path.polygon_count - 1] != below);
	WorldFree (&w);

	/* Timings: a hall of 1024 by 1024 units with 64 pillars and a floor cut
	 * into 8-unit squares, so that tiles see thousands of triangles. */
	triangle_count = 0;
	for (int y = 0; y < 128; ++y)
		for (int x = 0; x < 128; ++x)
			Floor (8.0f * x, 8.0f * y, 8.0f * x + 8, 8.0f * y + 8, 0);
	for (int y = 0; y < 8; ++y)
		for (int x = 0; x < 8; ++x)
			Box (48 + 128.0f * x, 48 + 128.0f * y, 80 + 128.0f * x, 80 + 128.0f * y, 200);
	nav_tile_t tile;
	NavTile_Init (&tile);
	uint32_t used = BuildTile (b, &tile, 1, 1);
	double t0 = Now ();
	enum { BUILDS = 200, STAMPS = 20000, GRAPHS = 20, PATHS = 2000 };
	for (int i = 0; i < BUILDS; ++i) BuildTile (b, &tile, 1, 1);
	const double build_us = (Now () - t0) / BUILDS;
	/* Stamping a crate, then clearing it. */
	const float mins[3] = {370, 370, 0}, maxs[3] = {402, 402, 32};
	t0 = Now ();
	uint32_t blocked = 0;
	for (int i = 0; i < STAMPS; ++i)
	{
		blocked += NavTile_Stamp (&tile, &config, mins, maxs);
		NavTile_ClearStamps (&tile);
	}
	const double stamp_us = (Now () - t0) / STAMPS;
	assert (blocked == (uint32_t)STAMPS * 49);
	NavTile_Free (&tile);
	WorldBuild (&w, b, 4, 4);
	t0 = Now ();
	for (int i = 0; i < GRAPHS; ++i) WorldGraph (&w);
	const double graph_us = (Now () - t0) / GRAPHS;
	start = (nav_location_t){0, {16, 16, 0}}; goal = (nav_location_t){0, {1000, 1000, 0}};
	assert (NavSearch_FindPath (s, &w.graph, &policy, &start, &goal, &path) == NAV_PATH_FOUND);
	t0 = Now ();
	for (int i = 0; i < PATHS; ++i) assert (NavSearch_FindPath (s, &w.graph, &policy, &start, &goal, &path) == NAV_PATH_FOUND);
	const double path_us = (Now () - t0) / PATHS;
	printf ("timings: tile build %.0f us (%u triangles), stamp and clear %.2f us, graph of 16 tiles %.0f us (%u polygons), corner-to-corner path %.1f us (%u polygons, %u targets)\n",
		build_us, used, stamp_us, graph_us, w.graph.polygon_count, path_us, path.polygon_count, path.target_count);
	WorldFree (&w);

	NavPath_Free (&path);
	NavSearch_Destroy (s);
	NavTileBuilder_Destroy (b);
	free (triangles);
	puts ("PASS: tiles to polygons to paths");
	return 0;
}
