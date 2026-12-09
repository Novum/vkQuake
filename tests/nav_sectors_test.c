/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Navigation: the map editor's rooms and the openings between them as Areas
 * and Portals (nav_sectors.h), found through by the search with and without
 * its Portal-pair cache. */
#include "editor_sector_portal.h"
#include "nav_sectors.h"
#include "nav_search.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char error[512];

static void Box (editor_sector_map_t *map, double x0, double y0, double z0, double x1, double y1, double z1, editor_sector_prop_type_t type)
{
	const double lo[3] = {x0, y0, z0}, hi[3] = {x1, y1, z1};
	if (!EditorSector_AddBoxOfType (map, lo, hi, "stone1", type, NULL, error, sizeof (error)))
	{
		fprintf (stderr, "box: %s\n", error);
		abort ();
	}
}

static void Link (editor_sector_map_t *map, size_t sector, size_t face, size_t other, size_t other_face)
{
	if (!EditorSector_LinkPartialPortal (map, sector, face, other, other_face, error, sizeof (error)))
	{
		fprintf (stderr, "link: %s\n", error);
		abort ();
	}
}

/* A hall, a passage through a doorway in its east wall, and a second hall
 * beyond: the editor's own fixture of rooms in a row. The passage's floor
 * stands `sill` above the halls', and it is `height` tall. */
static void Halls (editor_sector_map_t *map, double sill, double height)
{
	memset (map, 0, sizeof (*map));
	assert (EditorSector_Init (map));
	Box (map, -256, -128, 0, 0, 128, 128, EDITOR_SECTOR_WORLD);
	Box (map, 0, -32, sill, 64, 32, sill + height, EDITOR_SECTOR_WORLD);
	Box (map, 64, -128, 0, 320, 128, 128, EDITOR_SECTOR_WORLD);
	Link (map, 0, 1, 1, 0);
	Link (map, 1, 1, 2, 0);
	assert (EditorSector_Validate (map, error, sizeof (error)));
}

/* What the server does with a map: its text read back, then built. */
static void Build (const editor_sector_map_t *source, nav_graph_t *g, uint32_t *areas, nav_sector_stats_t *stats)
{
	char *text = NULL;
	size_t length = 0;
	editor_sector_map_t map = {0};
	assert (EditorSector_Serialize (source, &text, &length) && EditorSector_IsFormat (text, length));
	assert (EditorSector_Parse (&map, text, length, error, sizeof (error)));
	NavGraph_Init (g, 1);
	assert (NavSectors_Build (g, &map, NULL, areas, stats));
	assert (NavGraph_Finish (g, NULL));
	free (text);
	EditorSector_Free (&map);
}

static nav_status_t Walk (const nav_graph_t *g, nav_cache_t *cache, uint32_t from_area, float x0, float z0, uint32_t to_area, float x1, float z1,
	nav_path_t *path)
{
	nav_search_t *s = NavSearch_Create ();
	nav_policy_t policy;
	NavPolicy_Init (&policy);
	const nav_location_t start = {.area = from_area, .position = {x0, 0, z0}}, goal = {.area = to_area, .position = {x1, 0, z1}};
	nav_path_t plain;
	NavPath_Init (&plain);
	const nav_status_t status = NavSearch_FindPathCached (s, g, &policy, cache, &start, &goal, path);
	assert (NavSearch_FindPath (s, g, &policy, &start, &goal, &plain) == status);
	if (status == NAV_PATH_FOUND)
		assert (plain.cost == path->cost && plain.segment_count == path->segment_count && plain.target_count == path->target_count &&
				!memcmp (plain.targets, path->targets, plain.target_count * sizeof (*plain.targets)));
	NavPath_Free (&plain);
	NavSearch_Destroy (s);
	return status;
}

static bool Near (float a, float b) { return fabsf (a - b) < 1e-3f; }

static void TestHalls (void)
{
	editor_sector_map_t map;
	Halls (&map, 0, 96);
	/* A prop in the first hall is no room. */
	Box (&map, -200, -40, 0, -168, 40, 32, EDITOR_SECTOR_PROP_STATIC);
	nav_graph_t g;
	uint32_t areas[4];
	nav_sector_stats_t stats;
	Build (&map, &g, areas, &stats);
	assert (stats.rooms == 3 && stats.areas == 3 && g.area_count == 3 && areas[0] == 0 && areas[1] == 1 && areas[2] == 2 && areas[3] == NAV_NONE);
	assert (stats.openings >= 2 && stats.closed == 0 && stats.portals == g.portal_count && g.portal_count >= 2 && !stats.refused_floors);
	/* Every Portal lies on the floor across a doorway: at x 0 or 64, within
	 * the passage's width, one way and the other. */
	float width[2] = {0, 0};
	for (uint32_t p = 0; p < g.portal_count; ++p)
	{
		const nav_portal_t *portal = &g.portals[p];
		const uint32_t a = g.polygons[portal->polygon[0]].area, b = g.polygons[portal->polygon[1]].area;
		assert (portal->bidirectional && portal->base_cost == 0 && ((a == 0 && b == 1) || (a == 1 && b == 2)));
		const float x = a == 0 ? 0 : 64;
		for (int side = 0; side < 2; ++side)
			for (int end = 0; end < 2; ++end)
				assert (Near (portal->span[side][end][0], x) && portal->span[side][end][1] >= -32.001f && portal->span[side][end][1] <= 32.001f &&
						Near (portal->span[side][end][2], 0));
		width[a] += fabsf (portal->span[0][1][1] - portal->span[0][0][1]);
	}
	assert (Near (width[0], 64) && Near (width[1], 64));
	/* Across both doorways, with a cache and without. */
	nav_cache_t *cache = NavCache_Create (NAV_CACHE_CAPACITY);
	nav_path_t path;
	NavPath_Init (&path);
	assert (Walk (&g, cache, 0, -128, 0, 2, 200, 0, &path) == NAV_PATH_FOUND);
	assert (path.segment_count == 3 && path.transition_count == 2 && path.cost >= 328 - 1e-3 && path.cost < 340);
	assert (path.segments[0].area == 0 && path.segments[1].area == 1 && path.segments[2].area == 2);
	assert (Walk (&g, cache, 2, 200, 0, 0, -128, 0, &path) == NAV_PATH_FOUND && path.segment_count == 3);
	nav_cache_stats_t cached;
	NavCache_Stats (cache, &cached);
	assert (cached.stores > 0);
	/* The passage's floor falls: no way through. */
	for (uint32_t p = g.areas[1].polygon_first; p < g.areas[1].polygon_first + g.areas[1].polygon_count; ++p) assert (NavGraph_SetPolygonEnabled (&g, p, false));
	assert (Walk (&g, cache, 0, -128, 0, 2, 200, 0, &path) == NAV_PATH_NO_GLOBAL_ROUTE);
	NavPath_Free (&path);
	NavCache_Destroy (cache);
	NavGraph_Free (&g);

	/* The halls and the passage made one room: two Areas, one doorway. */
	const size_t both[2] = {0, 1};
	size_t merged;
	assert (EditorSector_MergeRooms (&map, both, 2, &merged, error, sizeof (error)) && merged == 0);
	Build (&map, &g, areas, &stats);
	assert (stats.rooms == 2 && g.area_count == 2 && stats.closed == 0 && g.portal_count >= 1);
	for (uint32_t p = 0; p < g.portal_count; ++p) assert (Near (g.portals[p].span[0][0][0], 64));
	NavPath_Init (&path);
	assert (Walk (&g, NULL, 0, -128, 0, 1, 200, 0, &path) == NAV_PATH_FOUND && path.segment_count == 2);
	/* Through the merged room's two floors, the hall's and the passage's. */
	assert (path.segments[0].polygon_count >= 2);
	NavPath_Free (&path);
	NavGraph_Free (&g);
	EditorSector_Free (&map);
}

static void TestOpenings (void)
{
	editor_sector_map_t map;
	nav_graph_t g;
	nav_sector_stats_t stats;
	nav_path_t path;
	NavPath_Init (&path);

	/* A step up into the passage: Portals from floor to floor, a step apart. */
	Halls (&map, 12, 96);
	Build (&map, &g, NULL, &stats);
	assert (stats.closed == 0 && g.portal_count >= 2);
	for (uint32_t p = 0; p < g.portal_count; ++p)
	{
		const nav_portal_t *portal = &g.portals[p];
		const bool into = g.polygons[portal->polygon[1]].area == 1;
		assert (Near (portal->span[0][0][2], into ? 0 : 12) && Near (portal->span[1][0][2], into ? 12 : 0));
	}
	assert (Walk (&g, NULL, 0, -128, 0, 2, 200, 0, &path) == NAV_PATH_FOUND && path.segment_count == 3);
	NavGraph_Free (&g);
	EditorSector_Free (&map);

	/* Too high a sill, and too low a doorway: openings, but no ways. */
	const double sills[2] = {32, 0}, heights[2] = {96, 40};
	for (int i = 0; i < 2; ++i)
	{
		Halls (&map, sills[i], heights[i]);
		Build (&map, &g, NULL, &stats);
		assert (stats.areas == 3 && stats.openings >= 2 && stats.closed == stats.openings && g.portal_count == 0);
		assert (Walk (&g, NULL, 0, -128, 0, 2, 200, 0, &path) == NAV_PATH_NO_GLOBAL_ROUTE);
		NavGraph_Free (&g);
		EditorSector_Free (&map);
	}

	/* A room over a room, open between them: a way down is no Portal, and
	 * the upper room, all opening underfoot, has no floor and no Area. */
	memset (&map, 0, sizeof (map));
	assert (EditorSector_Init (&map));
	Box (&map, -128, -128, -128, 128, 128, 0, EDITOR_SECTOR_WORLD);
	Box (&map, -32, -32, 0, 32, 32, 128, EDITOR_SECTOR_WORLD);
	Link (&map, 0, 5, 1, 4);
	uint32_t areas[2];
	Build (&map, &g, areas, &stats);
	assert (stats.rooms == 2 && stats.areas == 1 && areas[0] == 0 && areas[1] == NAV_NONE && stats.openings == 1 && stats.closed == 1 && !g.portal_count);
	NavGraph_Free (&g);
	EditorSector_Free (&map);

	/* No rooms, nothing. */
	memset (&map, 0, sizeof (map));
	assert (EditorSector_Init (&map));
	Build (&map, &g, NULL, &stats);
	assert (!g.area_count && !stats.rooms);
	/* A finished graph takes nothing more. */
	assert (!NavSectors_Build (&g, &map, NULL, NULL, NULL));
	NavGraph_Free (&g);
	EditorSector_Free (&map);
	NavPath_Free (&path);
}

int main (void)
{
	TestHalls ();
	TestOpenings ();
	puts ("PASS: navigation from the editor's rooms and openings");
	return 0;
}
