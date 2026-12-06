/* Tile floors from triangles: standing room, steps, slopes, storeys, erosion,
 * links across tile edges, and stamped obstacles. */
#include "nav_tile.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static const nav_config_t base = {.cell_size = 8, .cell_height = 2, .base_z = -1024, .agent_height = 56, .agent_step = 18, .agent_radius = 0, .walkable_slope = 0.7f};

/* A horizontal rectangle at height z, as two triangles. */
static void Floor (nav_tile_builder_t *b, float x0, float y0, float x1, float y1, float z)
{
	const float a[3] = {x0, y0, z}, c[3] = {x1, y0, z}, d[3] = {x1, y1, z}, e[3] = {x0, y1, z};
	NavTileBuilder_Triangle (b, a, c, d);
	NavTileBuilder_Triangle (b, a, d, e);
}

/* The same wound the other way: its front is down. */
static void Ceiling (nav_tile_builder_t *b, float x0, float y0, float x1, float y1, float z)
{
	const float a[3] = {x0, y0, z}, c[3] = {x1, y0, z}, d[3] = {x1, y1, z}, e[3] = {x0, y1, z};
	NavTileBuilder_Triangle (b, a, d, c);
	NavTileBuilder_Triangle (b, a, e, d);
}

/* A rectangle from (x0, y0, z0) to (x1, y1, z1) whose long edge is horizontal: a wall or a ramp. */
static void Quad (nav_tile_builder_t *b, float x0, float y0, float z0, float x1, float y1, float z1, float dx, float dy)
{
	const float a[3] = {x0, y0, z0}, c[3] = {x0 + dx, y0 + dy, z0}, d[3] = {x1 + dx, y1 + dy, z1}, e[3] = {x1, y1, z1};
	NavTileBuilder_Triangle (b, a, c, d);
	NavTileBuilder_Triangle (b, a, d, e);
}

static int Step (float z) { return (int)((z - base.base_z) / base.cell_height); }

static const nav_floor_t *Only (const nav_tile_t *t, int x, int y)
{
	const nav_column_t *column = &t->columns[y * NAV_TILE_SIDE + x];
	assert (column->count == 1);
	return &t->floors[column->first];
}

static int Count (const nav_tile_t *t, int x, int y) { return t->columns[y * NAV_TILE_SIDE + x].count; }

int main (void)
{
	nav_config_t bad = base;
	assert (NavConfig_Valid (&base) && !NavConfig_Valid (NULL));
	bad.cell_size = 0; assert (!NavConfig_Valid (&bad)); bad = base;
	bad.cell_height = -1; assert (!NavConfig_Valid (&bad)); bad = base;
	bad.agent_height = 0; assert (!NavConfig_Valid (&bad)); bad = base;
	bad.walkable_slope = 1.5f; assert (!NavConfig_Valid (&bad)); bad = base;
	bad.base_z = NAN; assert (!NavConfig_Valid (&bad)); bad = base;
	/* The apron bounds the radius: three cells are the most erosion can see. */
	bad.agent_radius = 24; assert (NavConfig_Valid (&bad));
	bad.agent_radius = 24.5f; assert (!NavConfig_Valid (&bad));

	nav_tile_builder_t *b = NavTileBuilder_Create ();
	nav_tile_t tile, east;
	NavTile_Init (&tile); NavTile_Init (&east);
	assert (b && !NavTileBuilder_Begin (b, &bad, 0, 0) && !NavTileBuilder_Begin (NULL, &base, 0, 0));
	float mins[2], maxs[2];
	NavTile_Bounds (&base, 1, -1, mins, maxs);
	assert (mins[0] == 256 - 32 && maxs[0] == 512 + 32 && mins[1] == -256 - 32 && maxs[1] == 32);

	/* A floor that runs past the tile on every side: one floor a column, all linked. */
	assert (NavTileBuilder_Begin (b, &base, 0, 0));
	Floor (b, -1000, -1000, 1000, 1000, 0);
	assert (NavTileBuilder_Finish (b, &tile));
	assert (tile.x == 0 && tile.y == 0 && tile.floor_count == NAV_TILE_SIDE * NAV_TILE_SIDE && tile.revision == 1);
	for (int y = 0; y < NAV_TILE_SIDE; ++y)
		for (int x = 0; x < NAV_TILE_SIDE; ++x)
		{
			const nav_floor_t *f = Only (&tile, x, y);
			assert (f->z == Step (0) && f->clearance == 0xffff && NavTile_FloorHeight (&base, f) == 0);
			for (int d = 0; d < 4; ++d) assert (f->link[d] == 0);
			assert (!NavTile_Blocked (&tile, (uint32_t)(y * NAV_TILE_SIDE + x)));
		}
	assert (NavTile_FloorAt (&tile, 3, 4, Step (0) + 5, 5) == 4 * NAV_TILE_SIDE + 3 && NavTile_FloorAt (&tile, 3, 4, Step (0) + 6, 5) == -1);
	assert (NavTile_FloorAt (&tile, -1, 0, Step (0), 5) == -1 && NavTile_FloorAt (&tile, 0, NAV_TILE_SIDE, Step (0), 5) == -1);
	/* The neighbouring tile sees the same floor: links across the edge agree. */
	assert (NavTileBuilder_Begin (b, &base, 1, 0));
	Floor (b, -1000, -1000, 1000, 1000, 0);
	assert (NavTileBuilder_Finish (b, &east) && east.x == 1 && east.floor_count == tile.floor_count);
	assert (Only (&east, 0, 7)->link[NAV_WEST] == 0 && Only (&tile, NAV_TILE_SIDE - 1, 7)->link[NAV_EAST] == 0);

	/* The floor ends inside the tile, at x = 128: the last column has no eastern neighbour. */
	assert (NavTileBuilder_Begin (b, &base, 0, 0));
	Floor (b, -1000, -1000, 128, 1000, 0);
	assert (NavTileBuilder_Finish (b, &tile) && tile.revision == 2);
	assert (tile.floor_count == 16 * NAV_TILE_SIDE && Count (&tile, 15, 3) == 1 && Count (&tile, 16, 3) == 0);
	assert (Only (&tile, 15, 3)->link[NAV_EAST] == NAV_NO_LINK && Only (&tile, 15, 3)->link[NAV_WEST] == 0 && Only (&tile, 14, 3)->link[NAV_EAST] == 0);
	/* An agent 16 units wide in radius keeps two cells from that edge, and no
	 * further: the far tile edges are not edges of the floor. */
	nav_config_t wide = base;
	wide.agent_radius = 16;
	assert (NavTileBuilder_Begin (b, &wide, 0, 0));
	Floor (b, -1000, -1000, 128, 1000, 0);
	assert (NavTileBuilder_Finish (b, &tile));
	assert (tile.floor_count == 14 * NAV_TILE_SIDE && Count (&tile, 13, 0) == 1 && Count (&tile, 14, 0) == 0 && Count (&tile, 0, 31) == 1);
	assert (Only (&tile, 13, 5)->link[NAV_EAST] == NAV_NO_LINK && Only (&tile, 0, 5)->link[NAV_WEST] == 0);
	/* The largest radius still reads nothing beyond the apron. */
	wide.agent_radius = 24;
	assert (NavTileBuilder_Begin (b, &wide, 0, 0));
	Floor (b, -1000, -1000, 1000, 1000, 0);
	assert (NavTileBuilder_Finish (b, &tile) && tile.floor_count == NAV_TILE_SIDE * NAV_TILE_SIDE);
	/* Three cells from an edge on any side, straight and round a corner. */
	for (int corner = 0; corner < 4; ++corner)
	{
		const bool west = corner & 1, south = corner & 2;
		assert (NavTileBuilder_Begin (b, &wide, 0, 0));
		Floor (b, west ? 128 : -1000, south ? 128 : -1000, west ? 1000 : 128, south ? 1000 : 128, 0);
		assert (NavTileBuilder_Finish (b, &tile) && tile.floor_count == 13 * 13);
		const int kept = west ? 19 : 12, lost = west ? 18 : 13, kept_y = south ? 19 : 12, lost_y = south ? 18 : 13, far_x = west ? 31 : 0, far_y = south ? 31 : 0;
		assert (Count (&tile, kept, kept_y) == 1 && Count (&tile, lost, far_y) == 0 && Count (&tile, far_x, lost_y) == 0);
		assert (Count (&tile, kept, far_y) == 1 && Count (&tile, far_x, kept_y) == 1 && Count (&tile, lost, lost_y) == 0);
	}

	/* Steps: a platform 16 high is stepped onto, one 32 high is not. */
	assert (NavTileBuilder_Begin (b, &base, 0, 0));
	Floor (b, -1000, -1000, 64, 1000, 0);
	Floor (b, 64, -1000, 128, 1000, 16);
	Floor (b, 128, -1000, 1000, 1000, 48);
	assert (NavTileBuilder_Finish (b, &tile) && tile.floor_count == NAV_TILE_SIDE * NAV_TILE_SIDE);
	assert (Only (&tile, 7, 2)->z == Step (0) && Only (&tile, 8, 2)->z == Step (16) && Only (&tile, 16, 2)->z == Step (48));
	assert (Only (&tile, 7, 2)->link[NAV_EAST] == 0 && Only (&tile, 8, 2)->link[NAV_WEST] == 0);
	assert (Only (&tile, 15, 2)->link[NAV_EAST] == NAV_NO_LINK && Only (&tile, 16, 2)->link[NAV_WEST] == NAV_NO_LINK);

	/* Standing room: a ceiling 40 above the floor leaves none, one 58 above does
	 * (a surface is a step thick, so 56 is a step short);
	 * the two do not link where the head would not fit through. */
	assert (NavTileBuilder_Begin (b, &base, 0, 0));
	Floor (b, -1000, -1000, 1000, 1000, 0);
	Floor (b, 0, 0, 64, 64, 40);
	Floor (b, 128, 0, 192, 64, 58);
	assert (NavTileBuilder_Finish (b, &tile));
	/* Under the low ceiling only its upper side is a floor. */
	assert (Count (&tile, 3, 3) == 1 && Only (&tile, 3, 3)->z == Step (40));
	assert (Count (&tile, 19, 3) == 2 && tile.floors[tile.columns[3 * NAV_TILE_SIDE + 19].first].clearance == 28);
	assert (tile.floors[tile.columns[3 * NAV_TILE_SIDE + 19].first + 1].z == Step (58));
	/* From the open floor into the space under the higher ceiling, not up onto it. */
	assert (Only (&tile, 15, 3)->link[NAV_EAST] == 0 && tile.floors[tile.columns[3 * NAV_TILE_SIDE + 16].first].link[NAV_WEST] == 0);
	assert (tile.floors[tile.columns[3 * NAV_TILE_SIDE + 16].first + 1].link[NAV_WEST] == NAV_NO_LINK);
	assert (Only (&tile, 8, 3)->link[NAV_WEST] == NAV_NO_LINK);

	/* Where fronts count, a rectangle whose front is down is a ceiling and
	 * no floor: nothing stands on it, low or high, and a low one still takes
	 * the standing room from the floor under it. One whose front is up is a
	 * floor as ever. */
	{
		nav_config_t fronts = base;
		fronts.one_sided = true;
		assert (NavTileBuilder_Begin (b, &fronts, 0, 0));
		Floor (b, -1000, -1000, 1000, 1000, 0);
		Ceiling (b, 0, 0, 64, 64, 40);
		Ceiling (b, 128, 0, 192, 64, 58);
		Floor (b, 200, 100, 248, 148, 58);
		assert (NavTileBuilder_Finish (b, &tile));
		assert (Count (&tile, 3, 3) == 0);
		assert (Only (&tile, 19, 3)->z == Step (0) && Only (&tile, 19, 3)->clearance == 28);
		assert (Count (&tile, 27, 15) == 2 && tile.floors[tile.columns[15 * NAV_TILE_SIDE + 27].first + 1].z == Step (58));
		assert (Only (&tile, 12, 12)->z == Step (0));
		/* Where they do not, the same rectangles are floors on their upper sides. */
		assert (NavTileBuilder_Begin (b, &base, 0, 0));
		Floor (b, -1000, -1000, 1000, 1000, 0);
		Ceiling (b, 0, 0, 64, 64, 40);
		Ceiling (b, 128, 0, 192, 64, 58);
		assert (NavTileBuilder_Finish (b, &tile));
		assert (Only (&tile, 3, 3)->z == Step (40) && Count (&tile, 19, 3) == 2);
	}

	/* A wall standing on the floor takes its columns away; a kerb does not. */
	assert (NavTileBuilder_Begin (b, &base, 0, 0));
	Floor (b, -1000, -1000, 1000, 1000, 0);
	Quad (b, 100, -1000, 0, 100, -1000, 128, 0, 2000);  /* a wall in the plane x = 100 */
	Quad (b, 180, -1000, 0, 180, -1000, 12, 0, 2000);   /* a kerb in the plane x = 180 */
	assert (NavTileBuilder_Finish (b, &tile));
	assert (Count (&tile, 12, 9) == 0 && Count (&tile, 11, 9) == 1 && Count (&tile, 13, 9) == 1);
	assert (Only (&tile, 11, 9)->link[NAV_EAST] == NAV_NO_LINK && Only (&tile, 13, 9)->link[NAV_WEST] == NAV_NO_LINK);
	assert (Count (&tile, 22, 9) == 1 && Only (&tile, 22, 9)->z == Step (12) && Only (&tile, 21, 9)->link[NAV_EAST] == 0);

	/* The same whichever comes first, the wall or the floor. */
	assert (NavTileBuilder_Begin (b, &base, 0, 0));
	Quad (b, 100, -1000, 0, 100, -1000, 128, 0, 2000);
	Floor (b, -1000, -1000, 1000, 1000, 0);
	assert (NavTileBuilder_Finish (b, &tile) && Count (&tile, 12, 9) == 0 && Count (&tile, 11, 9) == 1 && tile.floor_count == 31 * NAV_TILE_SIDE);

	/* A step within reach is still not taken where the head would hit a
	 * ceiling's edge: under a ceiling 60 up, onto a platform 16 up. */
	assert (NavTileBuilder_Begin (b, &base, 0, 0));
	Floor (b, -1000, -1000, 64, 1000, 0);
	Floor (b, 64, -1000, 1000, 1000, 16);
	Floor (b, -1000, -1000, 64, 1000, 60);
	assert (NavTileBuilder_Finish (b, &tile) && Count (&tile, 7, 2) == 2 && Count (&tile, 8, 2) == 1);
	assert (tile.floors[tile.columns[2 * NAV_TILE_SIDE + 7].first].z == Step (0) && tile.floors[tile.columns[2 * NAV_TILE_SIDE + 7].first].link[NAV_EAST] == NAV_NO_LINK);
	assert (Only (&tile, 8, 2)->link[NAV_WEST] == NAV_NO_LINK && tile.floors[tile.columns[2 * NAV_TILE_SIDE + 6].first].link[NAV_EAST] == 0);

	/* Slopes: a ramp of 30 degrees is walked on, one of 60 is not. */
	assert (NavTileBuilder_Begin (b, &base, 0, 0));
	Quad (b, 0, -1000, 0, 100, -1000, 57.735f, 0, 2000);
	assert (NavTileBuilder_Finish (b, &tile) && Count (&tile, 5, 5) == 1 && Count (&tile, 20, 5) == 0);
	assert (Only (&tile, 5, 5)->link[NAV_EAST] == 0 && Only (&tile, 5, 5)->z < Only (&tile, 6, 5)->z);
	assert (NavTileBuilder_Begin (b, &base, 0, 0));
	Quad (b, 0, -1000, 0, 100, -1000, 173.2f, 0, 2000);
	assert (NavTileBuilder_Finish (b, &tile) && tile.floor_count == 0);
	/* Either winding and degenerate triangles are taken. */
	assert (NavTileBuilder_Begin (b, &base, 0, 0));
	{
		const float a[3] = {-1000, -1000, 0}, c[3] = {1256, -1000, 0}, d[3] = {-1000, 1256, 0}, n[3] = {NAN, 0, 0}; /* up to x + y = 256 */
		NavTileBuilder_Triangle (b, a, d, c); /* faces down */
		NavTileBuilder_Triangle (b, a, a, c); /* no area */
		NavTileBuilder_Triangle (b, a, c, n); /* not a triangle */
	}
	assert (NavTileBuilder_Finish (b, &tile) && Count (&tile, 0, 0) == 1 && Count (&tile, 31, 31) == 0);

	/* Two storeys: each floor links to its own level. */
	assert (NavTileBuilder_Begin (b, &base, 0, 0));
	Floor (b, -1000, -1000, 1000, 1000, 0);
	Floor (b, -1000, -1000, 1000, 1000, 128);
	assert (NavTileBuilder_Finish (b, &tile) && tile.floor_count == 2 * NAV_TILE_SIDE * NAV_TILE_SIDE);
	const uint32_t first = tile.columns[10 * NAV_TILE_SIDE + 10].first;
	assert (Count (&tile, 10, 10) == 2 && tile.floors[first].z == Step (0) && tile.floors[first + 1].z == Step (128));
	assert (tile.floors[first].clearance == 63 && tile.floors[first + 1].clearance == 0xffff);
	for (int d = 0; d < 4; ++d) assert (tile.floors[first].link[d] == 0 && tile.floors[first + 1].link[d] == 1);
	assert (NavTile_FloorAt (&tile, 10, 10, Step (100), 1000) == (int)first + 1 && NavTile_FloorAt (&tile, 10, 10, Step (20), 1000) == (int)first);

	/* A crate on the lower storey blocks the floors it stands in, there only. */
	const uint32_t revision = tile.revision;
	const float crate_mins[3] = {80, 80, 0}, crate_maxs[3] = {112, 112, 32};
	assert (NavTile_Stamp (&tile, &base, crate_mins, crate_maxs) == 5 * 5 && tile.revision == revision + 1);
	assert (NavTile_Blocked (&tile, tile.columns[10 * NAV_TILE_SIDE + 10].first) && !NavTile_Blocked (&tile, tile.columns[10 * NAV_TILE_SIDE + 10].first + 1));
	assert (NavTile_Blocked (&tile, tile.columns[14 * NAV_TILE_SIDE + 14].first) && !NavTile_Blocked (&tile, tile.columns[15 * NAV_TILE_SIDE + 14].first));
	assert (!NavTile_Blocked (&tile, tile.columns[9 * NAV_TILE_SIDE + 10].first));
	/* Stamping it again changes nothing. */
	assert (NavTile_Stamp (&tile, &base, crate_mins, crate_maxs) == 0 && tile.revision == revision + 1);
	/* The agent's radius grows the footprint. */
	nav_config_t round = base;
	round.agent_radius = 8;
	assert (NavTile_Stamp (&tile, &round, crate_mins, crate_maxs) == 7 * 7 - 5 * 5);
	/* A lamp hanging above head height blocks nobody; one at head height does. */
	const float lamp_mins[3] = {200, 200, 56}, lamp_maxs[3] = {204, 204, 100}, low_mins[3] = {200, 200, 55}, outside[3] = {900, 900, 0}, far[3] = {950, 950, 10};
	assert (NavTile_Stamp (&tile, &base, lamp_mins, lamp_maxs) == 0 && NavTile_Stamp (&tile, &base, low_mins, lamp_maxs) == 1);
	assert (NavTile_Stamp (&tile, &base, outside, far) == 0 && NavTile_Stamp (&tile, &base, crate_maxs, crate_mins) == 0);
	NavTile_ClearStamps (&tile);
	assert (tile.revision == revision + 4 && !NavTile_Blocked (&tile, tile.columns[10 * NAV_TILE_SIDE + 10].first));
	NavTile_ClearStamps (&tile);
	assert (tile.revision == revision + 4);

	/* A rebuild replaces the floors and drops the stamps. */
	assert (NavTile_Stamp (&tile, &base, crate_mins, crate_maxs) == 25);
	assert (NavTileBuilder_Begin (b, &base, 0, 0));
	Floor (b, -1000, -1000, 1000, 1000, 0);
	assert (NavTileBuilder_Finish (b, &tile) && tile.floor_count == NAV_TILE_SIDE * NAV_TILE_SIDE && !NavTile_Blocked (&tile, 10 * NAV_TILE_SIDE + 10));
	/* Tiles far from the origin and on the negative side cut at the same cells. */
	assert (NavTileBuilder_Begin (b, &base, -3, 40));
	Floor (b, -3 * 256 + 64, 40 * 256, -3 * 256 + 128, 40 * 256 + 256, 0);
	assert (NavTileBuilder_Finish (b, &tile) && tile.x == -3 && tile.y == 40 && tile.floor_count == 8 * NAV_TILE_SIDE);
	assert (Count (&tile, 7, 0) == 0 && Count (&tile, 8, 0) == 1 && Count (&tile, 15, 31) == 1 && Count (&tile, 16, 31) == 0);

	NavTile_Free (&tile); NavTile_Free (&east);
	NavTileBuilder_Destroy (b);
	puts ("PASS: tile floors, links, erosion and stamps");
	return 0;
}
