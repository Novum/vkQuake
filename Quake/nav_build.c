#include "nav_build.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static const int step_x[4] = {1, 0, -1, 0}, step_y[4] = {0, 1, 0, -1};

/* The floor a link leads to inside the tile, or NAV_NONE. */
static uint32_t Neighbour (const nav_tile_t *t, int x, int y, uint32_t floor, int direction)
{
	const int nx = x + step_x[direction], ny = y + step_y[direction];
	const uint8_t link = t->floors[floor].link[direction];
	if (link == NAV_NO_LINK || nx < 0 || ny < 0 || nx >= NAV_TILE_SIDE || ny >= NAV_TILE_SIDE) return NAV_NONE;
	const nav_column_t *column = &t->columns[ny * NAV_TILE_SIDE + nx];
	return link < column->count ? column->first + link : NAV_NONE;
}

static double CellX (const nav_config_t *c, const nav_tile_t *t, int x) { return ((double)t->x * NAV_TILE_SIDE + x) * c->cell_size; }
static double CellY (const nav_config_t *c, const nav_tile_t *t, int y) { return ((double)t->y * NAV_TILE_SIDE + y) * c->cell_size; }
static float Height (const nav_config_t *c, int z) { return c->base_z + (float)z * c->cell_height; }

/* Stretches of edge shared by a pair of polygons, grown one cell at a time.
 * Cells arrive in order along the edge; a cell that continues no stretch
 * starts one, and at the end of the edge every stretch is joined in the
 * graph. */
typedef struct
{
	uint32_t from, to;
	int first, last; /* cells along the edge */
	int z;			 /* twice the mean height step */
} run_t;

typedef struct
{
	nav_graph_t *graph;
	const nav_config_t *config;
	run_t runs[512];
	uint32_t count;
	bool vertical; /* the edge runs along y at a fixed x */
	double fixed, origin;
	bool failed;
} joiner_t;

static void Flush (joiner_t *j, uint32_t index)
{
	const run_t *run = &j->runs[index];
	const double a = j->origin + run->first * (double)j->config->cell_size, b = j->origin + (run->last + 1) * (double)j->config->cell_size;
	const float z = j->config->base_z + (float)run->z * 0.5f * j->config->cell_height;
	const float start[3] = {(float)(j->vertical ? j->fixed : a), (float)(j->vertical ? a : j->fixed), z};
	const float end[3] = {(float)(j->vertical ? j->fixed : b), (float)(j->vertical ? b : j->fixed), z};
	if (!NavGraph_Connect (j->graph, run->from, run->to, start, end)) j->failed = true;
	j->runs[index] = j->runs[--j->count];
}

static void Touch (joiner_t *j, uint32_t from, uint32_t to, int at, int z)
{
	for (uint32_t i = 0; i < j->count; ++i)
		if (j->runs[i].from == from && j->runs[i].to == to && j->runs[i].z == z && j->runs[i].last >= at - 1)
		{
			j->runs[i].last = at;
			return;
		}
	/* No room: join one early. At worst a stretch comes out in two parts. */
	if (j->count == sizeof (j->runs) / sizeof (j->runs[0])) Flush (j, 0);
	j->runs[j->count++] = (run_t){from, to, at, at, z};
}

static void FlushAll (joiner_t *j)
{
	while (j->count)
		Flush (j, j->count - 1);
}

bool NavBuild_AddTile (nav_graph_t *g, const nav_config_t *c, const nav_tile_t *t, uint32_t *floor_polygon, const nav_masks_t *masks)
{
	if (!g || !c || !t || (t->floor_count && !floor_polygon) || !g->area_count || g->finished) return false;
	for (uint32_t i = 0; i < t->floor_count; ++i)
		floor_polygon[i] = NAV_NONE;
	uint32_t row[NAV_TILE_SIDE], next[NAV_TILE_SIDE];
	for (int y = 0; y < NAV_TILE_SIDE; ++y)
		for (int x = 0; x < NAV_TILE_SIDE; ++x)
		{
			const nav_column_t *column = &t->columns[y * NAV_TILE_SIDE + x];
			for (uint32_t i = 0; i < column->count; ++i)
			{
				const uint32_t floor = column->first + i;
				if (floor_polygon[floor] != NAV_NONE || NavTile_Blocked (t, floor)) continue;
				const uint32_t polygon = g->polygon_count;
				const int z = t->floors[floor].z;
				/* East as far as the floor goes on at this height. */
				int x1 = x;
				row[0] = floor;
				floor_polygon[floor] = polygon;
				for (;;)
				{
					const uint32_t east = Neighbour (t, x1, y, row[x1 - x], NAV_EAST);
					if (east == NAV_NONE || t->floors[east].z != z || floor_polygon[east] != NAV_NONE || NavTile_Blocked (t, east)) break;
					row[++x1 - x] = east;
					floor_polygon[east] = polygon;
				}
				/* North while the whole row follows. Floors of one height with
				 * room to stand always link, so the row holds together. */
				int y1 = y;
				for (;;)
				{
					bool whole = true;
					for (int k = 0; whole && k <= x1 - x; ++k)
					{
						next[k] = Neighbour (t, x + k, y1, row[k], NAV_NORTH);
						whole = next[k] != NAV_NONE && t->floors[next[k]].z == z && floor_polygon[next[k]] == NAV_NONE && !NavTile_Blocked (t, next[k]);
					}
					if (!whole) break;
					++y1;
					for (int k = 0; k <= x1 - x; ++k)
						floor_polygon[row[k] = next[k]] = polygon;
				}
				const float h = Height (c, z), x_low = (float)CellX (c, t, x), x_high = (float)CellX (c, t, x1 + 1), y_low = (float)CellY (c, t, y),
							y_high = (float)CellY (c, t, y1 + 1);
				const float corners[4][3] = {{x_low, y_low, h}, {x_high, y_low, h}, {x_high, y_high, h}, {x_low, y_high, h}};
				if (NavGraph_AddPolygon (g, corners, 4, masks) != polygon) return false;
			}
		}
	/* Join rectangles whose floors link, along each stretch of shared edge:
	 * eastward links cross edges that run along y, northward ones along x. */
	for (int direction = NAV_EAST; direction <= NAV_NORTH; ++direction)
	{
		const bool vertical = direction == NAV_EAST;
		for (int line = 0; line < NAV_TILE_SIDE - 1; ++line)
		{
			joiner_t j = {.graph = g, .config = c, .vertical = vertical};
			j.fixed = vertical ? CellX (c, t, line + 1) : CellY (c, t, line + 1);
			j.origin = vertical ? CellY (c, t, 0) : CellX (c, t, 0);
			for (int along = 0; along < NAV_TILE_SIDE; ++along)
			{
				const int x = vertical ? line : along, y = vertical ? along : line;
				const nav_column_t *column = &t->columns[y * NAV_TILE_SIDE + x];
				for (uint32_t i = 0; i < column->count; ++i)
				{
					const uint32_t floor = column->first + i, other = Neighbour (t, x, y, floor, direction);
					if (other == NAV_NONE || floor_polygon[floor] == NAV_NONE || floor_polygon[other] == NAV_NONE || floor_polygon[floor] == floor_polygon[other])
						continue;
					Touch (&j, floor_polygon[floor], floor_polygon[other], along, t->floors[floor].z + t->floors[other].z);
				}
			}
			FlushAll (&j);
			if (j.failed) return false;
		}
	}
	return true;
}

bool NavBuild_JoinTiles (nav_graph_t *g, const nav_config_t *c, const nav_tile_t *t, const uint32_t *floor_polygon, const nav_tile_t *other,
	const uint32_t *other_polygon)
{
	if (!g || !c || !t || !other || g->finished || (t->floor_count && !floor_polygon) || (other->floor_count && !other_polygon)) return false;
	const bool east = other->x == t->x + 1 && other->y == t->y, north = other->x == t->x && other->y == t->y + 1;
	if (!east && !north) return false;
	const int direction = east ? NAV_EAST : NAV_NORTH, step = (int)floorf (c->agent_step / c->cell_height);
	joiner_t j = {.graph = g, .config = c, .vertical = east};
	j.fixed = east ? CellX (c, other, 0) : CellY (c, other, 0);
	j.origin = east ? CellY (c, t, 0) : CellX (c, t, 0);
	for (int along = 0; along < NAV_TILE_SIDE; ++along)
	{
		const int x = east ? NAV_TILE_SIDE - 1 : along, y = east ? along : NAV_TILE_SIDE - 1;
		const nav_column_t *column = &t->columns[y * NAV_TILE_SIDE + x], *across = &other->columns[(east ? along : 0) * NAV_TILE_SIDE + (east ? 0 : along)];
		for (uint32_t i = 0; i < column->count; ++i)
		{
			const uint32_t floor = column->first + i;
			const uint8_t link = t->floors[floor].link[direction];
			/* The two tiles were built apart: trust a link only where the
			 * other tile has a floor at a height it could lead to. */
			if (link == NAV_NO_LINK || link >= across->count || floor_polygon[floor] == NAV_NONE) continue;
			const uint32_t target = across->first + link;
			if (other_polygon[target] == NAV_NONE || abs ((int)t->floors[floor].z - (int)other->floors[target].z) > step) continue;
			Touch (&j, floor_polygon[floor], other_polygon[target], along, t->floors[floor].z + other->floors[target].z);
		}
	}
	FlushAll (&j);
	return !j.failed;
}
