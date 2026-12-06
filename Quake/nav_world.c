#include "nav_world.h"

#include "nav_build.h"
#include "nav_search.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* Searches from a goal kept at once: agents after different goals each keep
 * theirs alive, and the one unused longest makes room. */
#define FIELDS 8
/* Tiles along one side of the world at most. */
#define MAX_SPAN 1024

typedef struct
{
	nav_field_t field;
	uint32_t revision; /* of the graph it was found in; 0 for an unused slot */
	uint64_t used;
} cached_field_t;

struct nav_world_s
{
	nav_config_t config;
	int32_t min_x, min_y, width, height; /* tiles */
	nav_tile_t *tiles;
	uint32_t **polygons; /* per tile, per floor */
	uint32_t *tile_revision;
	nav_graph_t graph;
	uint32_t revision; /* of the graph */
	bool has_graph, dirty;
	nav_tile_builder_t *builder;
	nav_search_t *search;
	nav_policy_t policy;
	cached_field_t fields[FIELDS];
	uint64_t clock;
	nav_world_stats_t stats;
};

nav_world_t *NavWorld_Create (const nav_config_t *config)
{
	if (!NavConfig_Valid (config)) return NULL;
	nav_world_t *w = calloc (1, sizeof (*w));
	if (!w) return NULL;
	w->config = *config;
	w->builder = NavTileBuilder_Create ();
	w->search = NavSearch_Create ();
	NavPolicy_Init (&w->policy);
	NavGraph_Init (&w->graph, 0);
	if (!w->builder || !w->search)
	{
		NavWorld_Destroy (w);
		return NULL;
	}
	return w;
}

static void FreeTiles (nav_world_t *w)
{
	for (int32_t i = 0; i < w->width * w->height; ++i)
	{
		NavTile_Free (&w->tiles[i]);
		free (w->polygons[i]);
	}
	free (w->tiles);
	free (w->polygons);
	free (w->tile_revision);
	w->tiles = NULL;
	w->polygons = NULL;
	w->tile_revision = NULL;
	w->width = w->height = 0;
}

void NavWorld_Destroy (nav_world_t *w)
{
	if (!w) return;
	FreeTiles (w);
	NavGraph_Free (&w->graph);
	for (int i = 0; i < FIELDS; ++i)
		NavField_Free (&w->fields[i].field);
	NavTileBuilder_Destroy (w->builder);
	NavSearch_Destroy (w->search);
	free (w);
}

static double TileSize (const nav_world_t *w)
{
	return (double)w->config.cell_size * NAV_TILE_SIDE;
}

/* The graph anew from the tiles as they stand: one Area, every tile's
 * polygons, joined across tile edges. */
static bool BuildGraph (nav_world_t *w, double (*now) (void))
{
	const double start = now ? now () : 0;
	NavGraph_Free (&w->graph);
	NavGraph_Init (&w->graph, 0);
	w->has_graph = false;
	if (NavGraph_AddArea (&w->graph, NULL) == NAV_NONE) return false;
	const int32_t count = w->width * w->height;
	for (int32_t i = 0; i < count; ++i)
	{
		const nav_tile_t *tile = &w->tiles[i];
		if (!tile->floor_count) continue;
		if (!NavBuild_AddTile (&w->graph, &w->config, tile, w->polygons[i], NULL)) return false;
	}
	for (int32_t y = 0; y < w->height; ++y)
		for (int32_t x = 0; x < w->width; ++x)
		{
			const int32_t i = y * w->width + x;
			if (!w->tiles[i].floor_count) continue;
			if (x + 1 < w->width && w->tiles[i + 1].floor_count &&
				!NavBuild_JoinTiles (&w->graph, &w->config, &w->tiles[i], w->polygons[i], &w->tiles[i + 1], w->polygons[i + 1]))
				return false;
			if (y + 1 < w->height && w->tiles[i + w->width].floor_count &&
				!NavBuild_JoinTiles (&w->graph, &w->config, &w->tiles[i], w->polygons[i], &w->tiles[i + w->width], w->polygons[i + w->width]))
				return false;
		}
	if (!NavGraph_Finish (&w->graph, NULL)) return false;
	for (int32_t i = 0; i < count; ++i)
		w->tile_revision[i] = w->tiles[i].revision;
	if (!++w->revision) ++w->revision;
	w->has_graph = true;
	w->dirty = false;
	++w->stats.graph_builds;
	w->stats.polygons = w->graph.polygon_count;
	w->stats.adjacencies = w->graph.adjacency_count;
	if (now) w->stats.graph_ms = now () - start;
	return true;
}

bool NavWorld_Build (nav_world_t *w, const float (*triangles)[3][3], uint32_t count, double (*now) (void))
{
	if (!w || (count && !triangles)) return false;
	const double began = now ? now () : 0, size = TileSize (w), apron = (double)w->config.cell_size * NAV_TILE_APRON;
	FreeTiles (w);
	w->has_graph = false;
	memset (&w->stats, 0, sizeof (w->stats));
	w->stats.triangles = count;
	/* The tiles each triangle reaches, apron included: first their bounds. */
	double low[2] = {INFINITY, INFINITY}, high[2] = {-INFINITY, -INFINITY};
	for (uint32_t i = 0; i < count; ++i)
		for (int corner = 0; corner < 3; ++corner)
			for (int axis = 0; axis < 2; ++axis)
			{
				const double v = triangles[i][corner][axis];
				if (!isfinite (v)) continue;
				if (v < low[axis]) low[axis] = v;
				if (v > high[axis]) high[axis] = v;
			}
	if (!(low[0] <= high[0])) return BuildGraph (w, now);
	const double first_x = floor (low[0] / size), first_y = floor (low[1] / size), last_x = floor (high[0] / size), last_y = floor (high[1] / size);
	if (last_x - first_x >= MAX_SPAN || last_y - first_y >= MAX_SPAN || fabs (first_x) > 1e6 || fabs (first_y) > 1e6) return false;
	w->min_x = (int32_t)first_x;
	w->min_y = (int32_t)first_y;
	w->width = (int32_t)(last_x - first_x) + 1;
	w->height = (int32_t)(last_y - first_y) + 1;
	const size_t tiles = (size_t)w->width * (size_t)w->height;
	w->tiles = calloc (tiles, sizeof (*w->tiles));
	w->polygons = calloc (tiles, sizeof (*w->polygons));
	w->tile_revision = calloc (tiles, sizeof (*w->tile_revision));
	/* A list of triangles for each tile: count them, then fill. Tile i's
	 * triangles are list[start[i]] up to list[start[i + 1]]. */
	uint32_t *start = calloc (tiles + 1, sizeof (*start)), *cursor = calloc (tiles ? tiles : 1, sizeof (*cursor)), *list = NULL;
	bool ok = w->tiles && w->polygons && w->tile_revision && start && cursor;
	for (int pass = 0; ok && pass < 2; ++pass)
	{
		for (uint32_t i = 0; ok && i < count; ++i)
		{
			const float (*t)[3] = triangles[i];
			if (!isfinite (t[0][0] + t[0][1] + t[1][0] + t[1][1] + t[2][0] + t[2][1])) continue;
			const double x0 = fmin (t[0][0], fmin (t[1][0], t[2][0])) - apron, x1 = fmax (t[0][0], fmax (t[1][0], t[2][0])) + apron;
			const double y0 = fmin (t[0][1], fmin (t[1][1], t[2][1])) - apron, y1 = fmax (t[0][1], fmax (t[1][1], t[2][1])) + apron;
			int32_t tx0 = (int32_t)floor (x0 / size) - w->min_x, tx1 = (int32_t)floor (x1 / size) - w->min_x;
			int32_t ty0 = (int32_t)floor (y0 / size) - w->min_y, ty1 = (int32_t)floor (y1 / size) - w->min_y;
			if (tx0 < 0) tx0 = 0;
			if (ty0 < 0) ty0 = 0;
			if (tx1 >= w->width) tx1 = w->width - 1;
			if (ty1 >= w->height) ty1 = w->height - 1;
			for (int32_t y = ty0; y <= ty1; ++y)
				for (int32_t x = tx0; x <= tx1; ++x)
				{
					const size_t tile = (size_t)y * (size_t)w->width + (size_t)x;
					if (pass) list[cursor[tile]++] = i;
					else if (++start[tile + 1] == UINT32_MAX) ok = false;
				}
		}
		if (pass || !ok) break;
		/* start[i + 1] holds tile i's count; turn the counts into where each
		 * list begins, reading each count before the slot before it is written. */
		uint64_t total = 0;
		for (size_t i = 0; i < tiles; ++i)
		{
			const uint32_t in_tile = start[i + 1];
			start[i + 1] = 0;
			cursor[i] = (uint32_t)total;
			total += in_tile;
			if (total > UINT32_MAX) ok = false;
		}
		for (size_t i = 0; i < tiles; ++i)
			start[i] = cursor[i];
		start[tiles] = (uint32_t)total;
		if (ok && total && !(list = malloc ((size_t)total * sizeof (*list)))) ok = false;
	}
	for (size_t i = 0; ok && i < tiles; ++i)
	{
		const int32_t x = (int32_t)(i % (size_t)w->width) + w->min_x, y = (int32_t)(i / (size_t)w->width) + w->min_y;
		NavTile_Init (&w->tiles[i]);
		if (!NavTileBuilder_Begin (w->builder, &w->config, x, y))
		{
			ok = false;
			break;
		}
		for (uint32_t k = start[i]; k < start[i + 1]; ++k)
			NavTileBuilder_Triangle (w->builder, triangles[list[k]][0], triangles[list[k]][1], triangles[list[k]][2]);
		ok = NavTileBuilder_Finish (w->builder, &w->tiles[i]);
		if (ok && w->tiles[i].floor_count)
		{
			w->polygons[i] = malloc ((size_t)w->tiles[i].floor_count * sizeof (uint32_t));
			ok = w->polygons[i] != NULL;
			++w->stats.tiles_with_floors;
			w->stats.floors += w->tiles[i].floor_count;
		}
	}
	free (cursor);
	free (start);
	free (list);
	if (!ok)
	{
		FreeTiles (w);
		return false;
	}
	w->stats.tiles = (uint32_t)tiles;
	if (now) w->stats.build_ms = now () - began;
	return BuildGraph (w, now);
}

void NavWorld_ClearStamps (nav_world_t *w)
{
	if (!w) return;
	for (int32_t i = 0; i < w->width * w->height; ++i)
		if (w->tiles[i].floor_count) NavTile_ClearStamps (&w->tiles[i]);
}

void NavWorld_Stamp (nav_world_t *w, const float mins[3], const float maxs[3])
{
	if (!w || !mins || !maxs || !w->width) return;
	const double size = TileSize (w), grow = w->config.agent_radius;
	int32_t x0 = (int32_t)floor ((mins[0] - grow) / size) - w->min_x, x1 = (int32_t)floor ((maxs[0] + grow) / size) - w->min_x;
	int32_t y0 = (int32_t)floor ((mins[1] - grow) / size) - w->min_y, y1 = (int32_t)floor ((maxs[1] + grow) / size) - w->min_y;
	if (x0 < 0) x0 = 0;
	if (y0 < 0) y0 = 0;
	if (x1 >= w->width) x1 = w->width - 1;
	if (y1 >= w->height) y1 = w->height - 1;
	for (int32_t y = y0; y <= y1; ++y)
		for (int32_t x = x0; x <= x1; ++x)
			NavTile_Stamp (&w->tiles[y * w->width + x], &w->config, mins, maxs);
}

bool NavWorld_Update (nav_world_t *w, double (*now) (void))
{
	if (!w) return false;
	bool changed = w->dirty || !w->has_graph;
	for (int32_t i = 0; !changed && i < w->width * w->height; ++i)
		changed = w->tiles[i].revision != w->tile_revision[i];
	return changed ? BuildGraph (w, now) : true;
}

const nav_graph_t *NavWorld_Graph (const nav_world_t *w)
{
	return w && w->has_graph ? &w->graph : NULL;
}

void NavWorld_Stats (const nav_world_t *w, nav_world_stats_t *stats)
{
	if (stats) *stats = w ? w->stats : (nav_world_stats_t){0};
}

uint32_t NavWorld_Locate (const nav_world_t *w, const float point[3], float reach, float *floor_z)
{
	if (!w || !w->has_graph || !point || !isfinite (point[0] + point[1] + point[2])) return NAV_NONE;
	const double cell = w->config.cell_size, cx = floor (point[0] / cell), cy = floor (point[1] / cell);
	const double tx = floor (cx / NAV_TILE_SIDE) - w->min_x, ty = floor (cy / NAV_TILE_SIDE) - w->min_y;
	if (!(tx >= 0) || !(ty >= 0) || !(tx < w->width) || !(ty < w->height)) return NAV_NONE;
	const int32_t index = (int32_t)ty * w->width + (int32_t)tx;
	const nav_tile_t *tile = &w->tiles[index];
	if (!tile->floor_count) return NAV_NONE;
	const int local_x = (int)(cx - (tx + w->min_x) * NAV_TILE_SIDE), local_y = (int)(cy - (ty + w->min_y) * NAV_TILE_SIDE);
	const float steps = (point[2] - w->config.base_z) / w->config.cell_height;
	if (!(steps > -1e6f) || !(steps < 1e6f)) return NAV_NONE;
	const int floor_index = NavTile_FloorAt (tile, local_x, local_y, (int)lroundf (steps), (int)ceilf (reach / w->config.cell_height));
	if (floor_index < 0) return NAV_NONE;
	if (floor_z) *floor_z = NavTile_FloorHeight (&w->config, &tile->floors[floor_index]);
	return w->polygons[index][floor_index];
}

/* The way to a polygon from everywhere, found once and kept while used. */
static const nav_field_t *Field (nav_world_t *w, uint32_t goal)
{
	cached_field_t *oldest = &w->fields[0];
	for (int i = 0; i < FIELDS; ++i)
	{
		cached_field_t *f = &w->fields[i];
		if (f->revision == w->revision && f->field.goal == goal)
		{
			f->used = ++w->clock;
			return &f->field;
		}
		if (f->revision != w->revision) f->used = 0; /* of an older graph: first to go */
		if (f->used < oldest->used) oldest = f;
	}
	oldest->revision = 0;
	if (!NavSearch_Field (w->search, &w->graph, &w->policy, goal, &oldest->field)) return NULL;
	oldest->revision = w->revision;
	oldest->used = ++w->clock;
	++w->stats.field_builds;
	return &oldest->field;
}

nav_step_t NavWorld_Step (nav_world_t *w, float position[3], const float goal[3], float distance, float arrive, float reach, float lane)
{
	lane = lane > 0 ? (lane < 1 ? lane : 1) : 0;
	if (!w || !position || !goal) return NAV_STEP_OFF_MESH;
	float at[3] = {position[0], position[1], position[2]};
	uint32_t polygon = NavWorld_Locate (w, at, reach, NULL);
	if (polygon == NAV_NONE) return NAV_STEP_OFF_MESH;
	const uint32_t target = NavWorld_Locate (w, goal, reach, NULL);
	if (target == NAV_NONE) return NAV_STEP_NO_ROUTE;
	const nav_field_t *field = polygon == target ? NULL : Field (w, target);
	if (polygon != target && !field) return NAV_STEP_NO_ROUTE;
	const uint32_t first = w->graph.areas[0].polygon_first;
	/* Whether there is a way at all does not depend on how far to go now. */
	if (field && field->next[polygon - first] == NAV_NONE) return NAV_STEP_NO_ROUTE;
	bool moved = false, arrived = false;
	/* A step may cross several narrow polygons: stair treads, a ramp's strips. */
	for (int crossing = 0; crossing < 16 && distance > 0; ++crossing)
	{
		if (polygon == target)
		{
			const float dx = goal[0] - at[0], dy = goal[1] - at[1], length = sqrtf (dx * dx + dy * dy);
			/* A step that ends at the edge of the goal's reach ends a hair
			 * outside it as often as inside: that is arrived as well. */
			if (length <= arrive + 0.01f)
			{
				arrived = true;
				break;
			}
			const float step = fminf (distance, length - arrive);
			at[0] += dx / length * step;
			at[1] += dy / length * step;
			moved = true;
			break;
		}
		const uint32_t next = field->next[polygon - first];
		if (next == NAV_NONE) break;
		const nav_adjacency_t *edge = &w->graph.adjacencies[next];
		/* Through the shared edge where the straight line to the goal crosses
		 * it, so that agents coming from different places keep to different
		 * lines; where that line misses the edge, round the nearer end of it,
		 * a little in. An edge the goal is not beyond is crossed at the point
		 * nearest the goal. */
		const float ex = edge->span[1][0] - edge->span[0][0], ey = edge->span[1][1] - edge->span[0][1], span = sqrtf (ex * ex + ey * ey);
		const float gx = goal[0] - at[0], gy = goal[1] - at[1], wx = edge->span[0][0] - at[0], wy = edge->span[0][1] - at[1];
		const float across = gx * ey - gy * ex;
		float t = span > 0 ? ((goal[0] - edge->span[0][0]) * ex + (goal[1] - edge->span[0][1]) * ey) / (span * span) : 0.5f;
		if (fabsf (across) > 1e-6f * span && (wx * ey - wy * ex) / across > 0) t = (wx * gy - wy * gx) / across;
		/* Turning through it: each lane its own distance from the corner, up
		 * to 96 units or the middle of the edge. */
		const float margin = span > 4 ? 1 / span : 0.5f, out = span > 4 ? lane * fminf (0.5f - margin, 96 / span) : 0;
		t = t < margin ? margin + out : t > 1 - margin ? 1 - margin - out : t;
		const float door[2] = {edge->span[0][0] + ex * t, edge->span[0][1] + ey * t};
		const float dx = door[0] - at[0], dy = door[1] - at[1], length = sqrtf (dx * dx + dy * dy);
		if (length > distance)
		{
			at[0] += dx / length * distance;
			at[1] += dy / length * distance;
			moved = true;
			break;
		}
		/* Onto the far side of the edge, just, and on from there. */
		const nav_polygon_t *beyond = &w->graph.polygons[edge->to];
		float nx = -ey, ny = ex;
		if (nx * (beyond->centroid[0] - door[0]) + ny * (beyond->centroid[1] - door[1]) < 0)
		{
			nx = -nx;
			ny = -ny;
		}
		const float normal = sqrtf (nx * nx + ny * ny);
		at[0] = door[0] + (normal > 0 ? nx / normal * 0.25f : 0);
		at[1] = door[1] + (normal > 0 ? ny / normal * 0.25f : 0);
		distance -= length;
		polygon = edge->to;
		moved = true;
	}
	if (!moved) return arrived ? NAV_STEP_ARRIVED : NAV_STEP_MOVING;
	position[0] = at[0];
	position[1] = at[1];
	/* The floor under where the point came to stand: its polygon is level. */
	position[2] = w->graph.polygons[polygon].centroid[2];
	return NAV_STEP_MOVING;
}

bool NavWorld_Nudge (const nav_world_t *w, float position[3], const float delta[2], float reach)
{
	if (!w || !position || !delta || (delta[0] == 0 && delta[1] == 0)) return false;
	/* All of the move; what there is of it along x, then along y, which is
	 * the way along a wall; half of it and a quarter, which stop short of
	 * one; and what there is of it along either diagonal, the longer first,
	 * which is the way along the corner of a floor that the others missed. */
	const float sum = (delta[0] + delta[1]) * 0.5f, difference = (delta[0] - delta[1]) * 0.5f;
	const bool	rising = fabsf (sum) >= fabsf (difference);
	const float tries[7][2] = {{delta[0], delta[1]}, {delta[0], 0}, {0, delta[1]}, {delta[0] * 0.5f, delta[1] * 0.5f}, {delta[0] * 0.25f, delta[1] * 0.25f},
		{rising ? sum : difference, rising ? sum : -difference}, {rising ? difference : sum, rising ? -difference : sum}};
	for (int i = 0; i < 7; ++i)
	{
		if (tries[i][0] == 0 && tries[i][1] == 0) continue;
		if (i && tries[i][0] == delta[0] && tries[i][1] == delta[1]) continue; /* tried */
		const float moved[3] = {position[0] + tries[i][0], position[1] + tries[i][1], position[2]};
		float		floor_z;
		if (NavWorld_Locate (w, moved, reach, &floor_z) == NAV_NONE) continue;
		position[0] = moved[0];
		position[1] = moved[1];
		position[2] = floor_z;
		return true;
	}
	return false;
}
