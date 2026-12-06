#include "nav_tile.h"

#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

/* The grid a build works on: the tile and its apron. */
#define GRID (NAV_TILE_SIDE + 2 * NAV_TILE_APRON)
#define MAX_COLUMN_FLOORS 254
#define NO_SPAN (-1)

typedef struct
{
	uint16_t bottom, top; /* solid from bottom to top, in height steps */
	uint8_t walkable;	  /* the top surface */
	int32_t next;		  /* next span up the column */
} span_t;

typedef struct
{
	uint16_t z, clearance;
	uint8_t link[4];
	uint8_t distance; /* to the nearest edge, in half cells, saturated */
	uint8_t kept;
} grid_floor_t;

struct nav_tile_builder_s
{
	nav_config_t config;
	int32_t tile_x, tile_y;
	int32_t origin_x, origin_y; /* world cell coordinates of grid column 0 */
	int step, height;			/* agent step and height in height steps */
	int32_t heads[GRID * GRID];
	span_t *spans;
	uint32_t span_count, span_capacity;
	uint32_t first[GRID * GRID + 1];
	grid_floor_t *floors;
	uint32_t floor_capacity;
	bool failed;
};

bool NavConfig_Valid (const nav_config_t *c)
{
	if (!c) return false;
	if (!(c->cell_size > 0) || !(c->cell_height > 0) || !isfinite (c->cell_size) || !isfinite (c->cell_height) || !isfinite (c->base_z)) return false;
	if (!(c->agent_height > 0) || !(c->agent_step >= 0) || !(c->agent_radius >= 0) || !isfinite (c->agent_height) || !isfinite (c->agent_step) ||
		!isfinite (c->agent_radius))
		return false;
	if (!(c->walkable_slope > 0) || !(c->walkable_slope <= 1)) return false;
	/* Erosion must not read past the apron. */
	if (ceilf (c->agent_radius / c->cell_size) > NAV_TILE_APRON - 1) return false;
	return c->agent_height / c->cell_height < 60000 && c->agent_step / c->cell_height < 60000;
}

void NavTile_Init (nav_tile_t *tile)
{
	if (tile) memset (tile, 0, sizeof (*tile));
}

void NavTile_Free (nav_tile_t *tile)
{
	if (!tile) return;
	free (tile->floors);
	free (tile->blocked);
	memset (tile, 0, sizeof (*tile));
}

float NavTile_FloorHeight (const nav_config_t *config, const nav_floor_t *floor)
{
	return config->base_z + (float)floor->z * config->cell_height;
}

int NavTile_FloorAt (const nav_tile_t *tile, int cell_x, int cell_y, int z, int tolerance)
{
	if (!tile || cell_x < 0 || cell_y < 0 || cell_x >= NAV_TILE_SIDE || cell_y >= NAV_TILE_SIDE) return -1;
	const nav_column_t *column = &tile->columns[cell_y * NAV_TILE_SIDE + cell_x];
	int best = -1, best_distance = tolerance + 1;
	for (uint32_t i = 0; i < column->count; ++i)
	{
		const int distance = abs ((int)tile->floors[column->first + i].z - z);
		if (distance < best_distance)
		{
			best_distance = distance;
			best = (int)(column->first + i);
		}
	}
	return best;
}

void NavTile_ClearStamps (nav_tile_t *tile)
{
	if (!tile || !tile->blocked) return;
	bool any = false;
	for (uint32_t i = 0; i < tile->blocked_words; ++i)
	{
		any |= tile->blocked[i] != 0;
		tile->blocked[i] = 0;
	}
	if (any) ++tile->revision;
}

/* A world height as a height step, clamped to what a floor can hold. */
static int HeightStep (const nav_config_t *config, float z, bool up)
{
	const float steps = (z - config->base_z) / config->cell_height;
	const float whole = up ? ceilf (steps) : floorf (steps);
	return whole < 0 ? 0 : whole > 65535 ? 65535 : (int)whole;
}

uint32_t NavTile_Stamp (nav_tile_t *tile, const nav_config_t *config, const float mins[3], const float maxs[3])
{
	if (!tile || !config || !mins || !maxs || !tile->floor_count) return 0;
	const float side = config->cell_size;
	const double origin_x = (double)tile->x * NAV_TILE_SIDE * side, origin_y = (double)tile->y * NAV_TILE_SIDE * side;
	/* A column is covered when the grown box reaches into it. */
	const double x0 = floor ((mins[0] - config->agent_radius - origin_x) / side), x1 = floor ((maxs[0] + config->agent_radius - origin_x) / side);
	const double y0 = floor ((mins[1] - config->agent_radius - origin_y) / side), y1 = floor ((maxs[1] + config->agent_radius - origin_y) / side);
	if (!(x1 >= 0) || !(y1 >= 0) || !(x0 < NAV_TILE_SIDE) || !(y0 < NAV_TILE_SIDE) || !(maxs[2] >= mins[2])) return 0;
	const int cx0 = x0 < 0 ? 0 : (int)x0, cx1 = x1 >= NAV_TILE_SIDE ? NAV_TILE_SIDE - 1 : (int)x1;
	const int cy0 = y0 < 0 ? 0 : (int)y0, cy1 = y1 >= NAV_TILE_SIDE ? NAV_TILE_SIDE - 1 : (int)y1;
	const int bottom = HeightStep (config, mins[2], false), top = HeightStep (config, maxs[2], true);
	const int height = (int)ceilf (config->agent_height / config->cell_height);
	uint32_t blocked = 0;
	for (int y = cy0; y <= cy1; ++y)
		for (int x = cx0; x <= cx1; ++x)
		{
			const nav_column_t *column = &tile->columns[y * NAV_TILE_SIDE + x];
			for (uint32_t i = 0; i < column->count; ++i)
			{
				const uint32_t index = column->first + i;
				const int z = tile->floors[index].z;
				if (z >= top || z + height <= bottom) continue;
				const uint64_t bit = UINT64_C (1) << (index & 63u);
				if (tile->blocked[index >> 6] & bit) continue;
				tile->blocked[index >> 6] |= bit;
				++blocked;
			}
		}
	if (blocked) ++tile->revision;
	return blocked;
}

nav_tile_builder_t *NavTileBuilder_Create (void)
{
	return calloc (1, sizeof (nav_tile_builder_t));
}

void NavTileBuilder_Destroy (nav_tile_builder_t *builder)
{
	if (!builder) return;
	free (builder->spans);
	free (builder->floors);
	free (builder);
}

void NavTile_Bounds (const nav_config_t *config, int32_t tile_x, int32_t tile_y, float mins[2], float maxs[2])
{
	const double side = config->cell_size;
	mins[0] = (float)(((double)tile_x * NAV_TILE_SIDE - NAV_TILE_APRON) * side);
	mins[1] = (float)(((double)tile_y * NAV_TILE_SIDE - NAV_TILE_APRON) * side);
	maxs[0] = (float)(((double)(tile_x + 1) * NAV_TILE_SIDE + NAV_TILE_APRON) * side);
	maxs[1] = (float)(((double)(tile_y + 1) * NAV_TILE_SIDE + NAV_TILE_APRON) * side);
}

bool NavTileBuilder_Begin (nav_tile_builder_t *b, const nav_config_t *config, int32_t tile_x, int32_t tile_y)
{
	if (!b || !NavConfig_Valid (config) || tile_x > INT32_MAX / NAV_TILE_SIDE - 1 || tile_x < INT32_MIN / NAV_TILE_SIDE + 1 ||
		tile_y > INT32_MAX / NAV_TILE_SIDE - 1 || tile_y < INT32_MIN / NAV_TILE_SIDE + 1)
		return false;
	b->config = *config;
	b->tile_x = tile_x;
	b->tile_y = tile_y;
	b->origin_x = tile_x * NAV_TILE_SIDE - NAV_TILE_APRON;
	b->origin_y = tile_y * NAV_TILE_SIDE - NAV_TILE_APRON;
	b->step = (int)floorf (config->agent_step / config->cell_height);
	b->height = (int)ceilf (config->agent_height / config->cell_height);
	b->span_count = 0;
	b->failed = false;
	for (int i = 0; i < GRID * GRID; ++i)
		b->heads[i] = NO_SPAN;
	return true;
}

/* Adds a solid span to a column, merging it with every span it touches. The
 * merged top is walkable as its highest surface is: surfaces within a step of
 * each other count as one. */
static void AddSpan (nav_tile_builder_t *b, int column, int bottom, int top, bool walkable)
{
	int32_t *link = &b->heads[column];
	while (*link != NO_SPAN)
	{
		span_t *current = &b->spans[*link];
		if (current->bottom > top) break;
		if (current->top < bottom)
		{
			link = &current->next;
			continue;
		}
		if (current->top > top + b->step) walkable = current->walkable;
		else if (top <= current->top + b->step) walkable = walkable || current->walkable;
		if (current->bottom < bottom) bottom = current->bottom;
		if (current->top > top) top = current->top;
		/* The slot is not reused: a build's spans are released together. */
		*link = current->next;
	}
	if (b->span_count == b->span_capacity)
	{
		const uint32_t capacity = b->span_capacity ? b->span_capacity * 2 : 4096;
		span_t *spans = capacity > b->span_capacity ? realloc (b->spans, (size_t)capacity * sizeof (*spans)) : NULL;
		if (!spans)
		{
			b->failed = true;
			return;
		}
		/* link may point into the old block. */
		const ptrdiff_t offset = link == &b->heads[column] ? -1 : (char *)link - (char *)b->spans;
		b->spans = spans;
		b->span_capacity = capacity;
		if (offset >= 0) link = (int32_t *)((char *)spans + offset);
	}
	span_t *span = &b->spans[b->span_count];
	span->bottom = (uint16_t)bottom;
	span->top = (uint16_t)top;
	span->walkable = walkable;
	span->next = *link;
	*link = (int32_t)b->span_count++;
}

/* Splits a convex polygon at coordinate `at` of an axis: `low` gets the part
 * at or below it, `high` the rest. Points on the line go to both. */
static void Divide (const float *in, int count, float *low, int *low_count, float *high, int *high_count, float at, int axis)
{
	float d[12];
	for (int i = 0; i < count; ++i)
		d[i] = at - in[i * 3 + axis];
	int m = 0, n = 0;
	for (int i = 0, j = count - 1; i < count; j = i, ++i)
	{
		const bool a = d[j] >= 0, c = d[i] >= 0;
		if (a != c)
		{
			const float s = d[j] / (d[j] - d[i]);
			for (int k = 0; k < 3; ++k)
				low[m * 3 + k] = high[n * 3 + k] = in[j * 3 + k] + (in[i * 3 + k] - in[j * 3 + k]) * s;
			++m;
			++n;
			if (d[i] > 0) memcpy (&low[m++ * 3], &in[i * 3], 3 * sizeof (float));
			else if (d[i] < 0) memcpy (&high[n++ * 3], &in[i * 3], 3 * sizeof (float));
		}
		else
		{
			if (d[i] >= 0)
			{
				memcpy (&low[m++ * 3], &in[i * 3], 3 * sizeof (float));
				if (d[i] != 0) continue;
			}
			memcpy (&high[n++ * 3], &in[i * 3], 3 * sizeof (float));
		}
	}
	*low_count = m;
	*high_count = n;
}

void NavTileBuilder_Triangle (nav_tile_builder_t *b, const float p0[3], const float p1[3], const float p2[3])
{
	if (!b || b->failed || !p0 || !p1 || !p2) return;
	const nav_config_t *c = &b->config;
	for (int i = 0; i < 3; ++i)
		if (!isfinite (p0[i]) || !isfinite (p1[i]) || !isfinite (p2[i])) return;
	/* Slope from the normal; a sliver has none and is only solid. */
	const float e1[3] = {p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2]}, e2[3] = {p2[0] - p0[0], p2[1] - p0[1], p2[2] - p0[2]};
	const float nx = e1[1] * e2[2] - e1[2] * e2[1], ny = e1[2] * e2[0] - e1[0] * e2[2], nz = e1[0] * e2[1] - e1[1] * e2[0];
	const float length = sqrtf (nx * nx + ny * ny + nz * nz);
	const bool walkable = length > 0 && (c->one_sided ? nz : fabsf (nz)) >= c->walkable_slope * length;
	/* In world cell units, so that neighbouring tiles cut at the same places. */
	const float inverse = 1.0f / c->cell_size;
	float buffers[4][7 * 3];
	float *in = buffers[0], *row = buffers[1], *rest = buffers[2], *cell = buffers[3];
	const float *points[3] = {p0, p1, p2};
	float mins[2] = {INFINITY, INFINITY}, maxs[2] = {-INFINITY, -INFINITY};
	for (int i = 0; i < 3; ++i)
	{
		in[i * 3 + 0] = points[i][0] * inverse;
		in[i * 3 + 1] = points[i][1] * inverse;
		in[i * 3 + 2] = points[i][2];
		for (int a = 0; a < 2; ++a)
		{
			if (in[i * 3 + a] < mins[a]) mins[a] = in[i * 3 + a];
			if (in[i * 3 + a] > maxs[a]) maxs[a] = in[i * 3 + a];
		}
	}
	const float gx0 = (float)b->origin_x, gy0 = (float)b->origin_y;
	if (maxs[0] < gx0 || maxs[1] < gy0 || mins[0] >= gx0 + GRID || mins[1] >= gy0 + GRID) return;
	int y0 = (int)floorf (mins[1] - gy0), y1 = (int)floorf (maxs[1] - gy0);
	if (y0 < -1) y0 = -1;
	if (y1 > GRID - 1) y1 = GRID - 1;
	int count = 3;
	for (int y = y0; y <= y1; ++y)
	{
		int row_count, rest_count;
		Divide (in, count, row, &row_count, rest, &rest_count, gy0 + (float)(y + 1), 1);
		float *swap = in;
		in = rest;
		rest = swap;
		count = rest_count;
		if (y < 0 || row_count < 3) continue;
		float row_min = row[0], row_max = row[0];
		for (int i = 1; i < row_count; ++i)
		{
			if (row[i * 3] < row_min) row_min = row[i * 3];
			if (row[i * 3] > row_max) row_max = row[i * 3];
		}
		int x0 = (int)floorf (row_min - gx0), x1 = (int)floorf (row_max - gx0);
		if (x1 < 0 || x0 >= GRID) continue;
		if (x0 < -1) x0 = -1;
		if (x1 > GRID - 1) x1 = GRID - 1;
		/* The row is consumed column by column through two more buffers. */
		float columns[2][7 * 3];
		float *line = columns[0], *line_rest = columns[1];
		memcpy (line, row, (size_t)row_count * 3 * sizeof (float));
		int line_count = row_count;
		for (int x = x0; x <= x1; ++x)
		{
			int cell_count, line_rest_count;
			Divide (line, line_count, cell, &cell_count, line_rest, &line_rest_count, gx0 + (float)(x + 1), 0);
			swap = line;
			line = line_rest;
			line_rest = swap;
			line_count = line_rest_count;
			if (x < 0 || cell_count < 3) continue;
			float low = cell[2], high = cell[2];
			for (int i = 1; i < cell_count; ++i)
			{
				if (cell[i * 3 + 2] < low) low = cell[i * 3 + 2];
				if (cell[i * 3 + 2] > high) high = cell[i * 3 + 2];
			}
			int bottom = HeightStep (c, low, false), top = HeightStep (c, high, true);
			/* A level surface is the top of a span one step thick, so that a
			 * floor stands at the height of its triangles. */
			if (top <= bottom)
			{
				if (top == 0) top = 1;
				else bottom = top - 1;
			}
			AddSpan (b, y * GRID + x, bottom, top, walkable);
			if (b->failed) return;
		}
	}
}

/* The floor of a neighbouring column that `from` can step onto, or NAV_NO_LINK. */
static uint8_t FindLink (const nav_tile_builder_t *b, const grid_floor_t *from, int column, bool kept_only)
{
	uint8_t index = 0;
	for (uint32_t i = b->first[column]; i < b->first[column + 1]; ++i)
	{
		const grid_floor_t *to = &b->floors[i];
		if (kept_only && !to->kept) continue;
		const int low = from->z > to->z ? from->z : to->z;
		const int from_top = from->z + from->clearance, to_top = to->z + to->clearance;
		const int high = from_top < to_top ? from_top : to_top;
		if (abs ((int)from->z - (int)to->z) <= b->step && high - low >= b->height) return index;
		++index;
	}
	return NAV_NO_LINK;
}

static const int direction_x[4] = {1, 0, -1, 0}, direction_y[4] = {0, 1, 0, -1};

/* The floor a link of `floor` (in grid column x, y) leads to, or NULL. */
static grid_floor_t *Linked (nav_tile_builder_t *b, const grid_floor_t *floor, int x, int y, int direction)
{
	if (floor->link[direction] == NAV_NO_LINK) return NULL;
	return &b->floors[b->first[(y + direction_y[direction]) * GRID + x + direction_x[direction]] + floor->link[direction]];
}

static void Relax (grid_floor_t *floor, const grid_floor_t *other, int cost)
{
	if (other && other->distance + cost < floor->distance) floor->distance = (uint8_t)(other->distance + cost);
}

bool NavTileBuilder_Finish (nav_tile_builder_t *b, nav_tile_t *tile)
{
	if (!b || !tile || b->failed) return false;
	/* Floors: walkable span tops with room to stand. */
	uint32_t total = 0;
	for (int pass = 0; pass < 2; ++pass)
	{
		if (pass)
		{
			if (total > b->floor_capacity)
			{
				grid_floor_t *floors = realloc (b->floors, (size_t)total * sizeof (*floors));
				if (!floors) return false;
				b->floors = floors;
				b->floor_capacity = total;
			}
			total = 0;
		}
		for (int column = 0; column < GRID * GRID; ++column)
		{
			if (pass) b->first[column] = total;
			uint32_t in_column = 0;
			for (int32_t s = b->heads[column]; s != NO_SPAN; s = b->spans[s].next)
			{
				const span_t *span = &b->spans[s];
				const int ceiling = span->next == NO_SPAN ? 0x7fffffff : b->spans[span->next].bottom;
				if (!span->walkable || ceiling - span->top < b->height) continue;
				if (++in_column > MAX_COLUMN_FLOORS) return false;
				if (pass)
				{
					grid_floor_t *floor = &b->floors[total];
					floor->z = span->top;
					floor->clearance = ceiling - span->top > 0xffff ? 0xffff : (uint16_t)(ceiling - span->top);
					floor->kept = 1;
				}
				++total;
			}
		}
	}
	b->first[GRID * GRID] = total;
	for (int y = 0; y < GRID; ++y)
		for (int x = 0; x < GRID; ++x)
			for (uint32_t i = b->first[y * GRID + x]; i < b->first[y * GRID + x + 1]; ++i)
				for (int d = 0; d < 4; ++d)
				{
					const int nx = x + direction_x[d], ny = y + direction_y[d];
					b->floors[i].link[d] = nx < 0 || ny < 0 || nx >= GRID || ny >= GRID ? NAV_NO_LINK : FindLink (b, &b->floors[i], ny * GRID + nx, false);
				}
	/* Erosion: distance to the nearest floor that lacks a neighbour, as a
	 * two-pass chamfer in half cells (2 across, 3 diagonally). */
	const int radius = (int)ceilf (b->config.agent_radius / b->config.cell_size) * 2;
	if (radius > 0)
	{
		for (uint32_t i = 0; i < total; ++i)
		{
			const grid_floor_t *f = &b->floors[i];
			const bool edge = f->link[0] == NAV_NO_LINK || f->link[1] == NAV_NO_LINK || f->link[2] == NAV_NO_LINK || f->link[3] == NAV_NO_LINK;
			b->floors[i].distance = edge ? 0 : 255;
		}
		for (int y = 0; y < GRID; ++y)
			for (int x = 0; x < GRID; ++x)
				for (uint32_t i = b->first[y * GRID + x]; i < b->first[y * GRID + x + 1]; ++i)
				{
					grid_floor_t *f = &b->floors[i], *west = Linked (b, f, x, y, NAV_WEST), *south = Linked (b, f, x, y, NAV_SOUTH);
					Relax (f, west, 2);
					if (west) Relax (f, Linked (b, west, x - 1, y, NAV_SOUTH), 3);
					Relax (f, south, 2);
					if (south) Relax (f, Linked (b, south, x, y - 1, NAV_EAST), 3);
				}
		for (int y = GRID - 1; y >= 0; --y)
			for (int x = GRID - 1; x >= 0; --x)
				for (uint32_t i = b->first[y * GRID + x + 1]; i-- > b->first[y * GRID + x];)
				{
					grid_floor_t *f = &b->floors[i], *east = Linked (b, f, x, y, NAV_EAST), *north = Linked (b, f, x, y, NAV_NORTH);
					Relax (f, east, 2);
					if (east) Relax (f, Linked (b, east, x + 1, y, NAV_NORTH), 3);
					Relax (f, north, 2);
					if (north) Relax (f, Linked (b, north, x, y + 1, NAV_WEST), 3);
				}
		for (uint32_t i = 0; i < total; ++i)
			b->floors[i].kept = b->floors[i].distance >= radius;
	}
	/* The tile proper: kept floors of the inner columns, linked to kept floors. */
	uint32_t kept = 0;
	for (int y = 0; y < NAV_TILE_SIDE; ++y)
		for (int x = 0; x < NAV_TILE_SIDE; ++x)
		{
			const int column = (y + NAV_TILE_APRON) * GRID + x + NAV_TILE_APRON;
			for (uint32_t i = b->first[column]; i < b->first[column + 1]; ++i)
				kept += b->floors[i].kept;
		}
	if (kept > 0xffff) return false;
	const uint32_t words = (kept + 63) / 64;
	if (kept > tile->floor_capacity)
	{
		nav_floor_t *floors = realloc (tile->floors, (size_t)kept * sizeof (*floors));
		if (!floors) return false;
		tile->floors = floors;
		uint64_t *blocked = realloc (tile->blocked, (size_t)words * sizeof (*blocked));
		if (!blocked) return false;
		tile->blocked = blocked;
		tile->floor_capacity = kept;
	}
	if (words) memset (tile->blocked, 0, (size_t)words * sizeof (*tile->blocked));
	tile->blocked_words = words;
	tile->x = b->tile_x;
	tile->y = b->tile_y;
	tile->floor_count = kept;
	++tile->revision;
	kept = 0;
	for (int y = 0; y < NAV_TILE_SIDE; ++y)
		for (int x = 0; x < NAV_TILE_SIDE; ++x)
		{
			const int gx = x + NAV_TILE_APRON, gy = y + NAV_TILE_APRON;
			nav_column_t *column = &tile->columns[y * NAV_TILE_SIDE + x];
			column->first = (uint16_t)kept;
			for (uint32_t i = b->first[gy * GRID + gx]; i < b->first[gy * GRID + gx + 1]; ++i)
			{
				const grid_floor_t *f = &b->floors[i];
				if (!f->kept) continue;
				nav_floor_t *out = &tile->floors[kept++];
				out->z = f->z;
				out->clearance = f->clearance;
				for (int d = 0; d < 4; ++d)
					out->link[d] = FindLink (b, f, (gy + direction_y[d]) * GRID + gx + direction_x[d], true);
			}
			column->count = (uint16_t)(kept - column->first);
		}
	return true;
}
