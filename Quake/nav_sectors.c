/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "nav_sectors.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

nav_sector_config_t NavSectors_DefaultConfig (void)
{
	return (nav_sector_config_t){.walkable_slope = 0.7f, .agent_height = 56.0f, .agent_step = 18.0f, .tolerance = 1.0f};
}

/* A face's unit normal, pointing out of its sector: Newell's, over its loop. */
static bool FaceNormal (const editor_sector_map_t *map, const editor_sector_face_t *face, double normal[3])
{
	normal[0] = normal[1] = normal[2] = 0;
	for (size_t i = 0; i < face->num_vertices; ++i)
	{
		const double *a = map->vertices[face->vertices[i]].position, *b = map->vertices[face->vertices[(i + 1) % face->num_vertices]].position;
		normal[0] += (a[1] - b[1]) * (a[2] + b[2]);
		normal[1] += (a[2] - b[2]) * (a[0] + b[0]);
		normal[2] += (a[0] - b[0]) * (a[1] + b[1]);
	}
	const double length = sqrt (normal[0] * normal[0] + normal[1] * normal[1] + normal[2] * normal[2]);
	if (!(length > 1e-9)) return false;
	for (int k = 0; k < 3; ++k)
		normal[k] /= length;
	return true;
}

/* A floor: its outside faces down. */
static bool IsFloor (const editor_sector_map_t *map, const editor_sector_face_t *face, const nav_sector_config_t *config)
{
	double normal[3];
	return face->num_vertices >= 3 && FaceNormal (map, face, normal) && -normal[2] >= config->walkable_slope;
}

static bool IsRoom (const editor_sector_map_t *map, size_t sector)
{
	return sector < map->num_sectors && map->sectors[sector].prop_type == EDITOR_SECTOR_WORLD;
}

/* A floor face as polygons of the Area added last: whole when it is convex
 * and small enough, else as the editor's triangles of it. */
static bool AddFloor (nav_graph_t *graph, const editor_sector_map_t *map, size_t sector, size_t index, nav_sector_stats_t *stats)
{
	const editor_sector_face_t *face = &map->sectors[sector].faces[index];
	if (face->num_vertices <= NAV_MAX_POLYGON_VERTICES)
	{
		float vertices[NAV_MAX_POLYGON_VERTICES][3];
		uint32_t count = 0;
		for (size_t i = 0; i < face->num_vertices; ++i)
		{
			const double *p = map->vertices[face->vertices[i]].position;
			const float v[3] = {(float)p[0], (float)p[1], (float)p[2]};
			/* Corners the conversion to floats made one. */
			if (count && !memcmp (vertices[count - 1], v, sizeof (v))) continue;
			memcpy (vertices[count++], v, sizeof (v));
		}
		while (count > 1 && !memcmp (vertices[count - 1], vertices[0], sizeof (vertices[0])))
			--count;
		if (count >= 3 && NavGraph_AddPolygon (graph, (const float (*)[3])vertices, count, NULL) != NAV_NONE)
		{
			++stats->polygons;
			return true;
		}
	}
	const size_t triangles = EditorSector_TriangulateFace (map, sector, index, NULL, 0);
	size_t (*corners)[3] = triangles ? malloc (triangles * sizeof (*corners)) : NULL;
	if (triangles && !corners) return false;
	const bool made = corners && EditorSector_TriangulateFace (map, sector, index, corners, triangles) == triangles;
	uint32_t added = 0;
	for (size_t t = 0; made && t < triangles; ++t)
	{
		float v[3][3];
		for (int c = 0; c < 3; ++c)
			for (int k = 0; k < 3; ++k)
				v[c][k] = (float)map->vertices[corners[t][c]].position[k];
		/* A sliver with no area is no floor. */
		if (NavGraph_AddPolygon (graph, (const float (*)[3])v, 3, NULL) != NAV_NONE) ++added;
	}
	free (corners);
	stats->polygons += added;
	if (!added) ++stats->refused_floors;
	return true;
}

/* Where along the sill a point lies, in plan. */
typedef struct
{
	float origin[3], direction[2], length;
} sill_t;

static float Along (const sill_t *sill, const float p[3])
{
	return (p[0] - sill->origin[0]) * sill->direction[0] + (p[1] - sill->origin[1]) * sill->direction[1];
}

static float Across (const sill_t *sill, const float p[3])
{
	return fabsf ((p[0] - sill->origin[0]) * sill->direction[1] - (p[1] - sill->origin[1]) * sill->direction[0]);
}

/* The part of a floor polygon's edge that runs along the sill: its ends as
 * distances along the sill, and the polygon. */
typedef struct
{
	uint32_t polygon;
	float low, high;
	float edge[2][3];
	float edge_low, edge_high; /* the edge's own ends, along the sill */
} span_t;

/* The point of a span's edge at a distance along the sill. */
static void SpanPoint (const span_t *span, float t, float out[3])
{
	const float range = span->edge_high - span->edge_low;
	const float f = range > 0 ? (t - span->edge_low) / range : 0;
	for (int k = 0; k < 3; ++k)
		out[k] = span->edge[0][k] + (span->edge[1][k] - span->edge[0][k]) * f;
}

/* The edges of an Area's floors that lie along a sill and no further below
 * it than a step, and not above it. */
static uint32_t SillSpans (const nav_graph_t *graph, uint32_t area, const sill_t *sill, float sill_z, const nav_sector_config_t *config, span_t *spans,
	uint32_t capacity)
{
	uint32_t count = 0;
	const nav_area_t *a = &graph->areas[area];
	for (uint32_t p = a->polygon_first; p < a->polygon_first + a->polygon_count; ++p)
	{
		const nav_polygon_t *polygon = &graph->polygons[p];
		for (uint32_t i = 0; i < polygon->vertex_count; ++i)
		{
			const float *e0 = graph->vertices[polygon->vertex_first + i], *e1 = graph->vertices[polygon->vertex_first + (i + 1) % polygon->vertex_count];
			if (Across (sill, e0) > config->tolerance || Across (sill, e1) > config->tolerance) continue;
			float t0 = Along (sill, e0), t1 = Along (sill, e1);
			span_t span = {.polygon = p};
			if (t0 <= t1)
			{
				memcpy (span.edge[0], e0, sizeof (float[3]));
				memcpy (span.edge[1], e1, sizeof (float[3]));
			}
			else
			{
				memcpy (span.edge[0], e1, sizeof (float[3]));
				memcpy (span.edge[1], e0, sizeof (float[3]));
				const float swap = t0;
				t0 = t1;
				t1 = swap;
			}
			span.edge_low = t0;
			span.edge_high = t1;
			span.low = fmaxf (t0, 0);
			span.high = fminf (t1, sill->length);
			if (span.high - span.low < config->tolerance) continue;
			/* The floor where it meets the sill: the sill no lower, and no more than a step higher. */
			float mid[3];
			SpanPoint (&span, (span.low + span.high) * 0.5f, mid);
			const float rise = sill_z - mid[2];
			if (rise < -config->tolerance || rise > config->agent_step) continue;
			if (count < capacity) spans[count++] = span;
		}
	}
	return count;
}

#define NAV_SECTOR_SPANS 64

/* One side's face of an opening between two rooms. An opening an author
 * made is often several faces: a doorway cut into a wall comes out as
 * triangles and quadrilaterals around its corners. */
typedef struct
{
	size_t sector, face, other;
	double normal[3], distance;
	uint32_t group;
} piece_t;

static uint32_t Root (piece_t *pieces, uint32_t i)
{
	while (pieces[i].group != i)
	{
		pieces[i].group = pieces[pieces[i].group].group;
		i = pieces[i].group;
	}
	return i;
}

static bool ShareCorner (const editor_sector_map_t *map, const editor_sector_face_t *a, const editor_sector_face_t *b)
{
	for (size_t i = 0; i < a->num_vertices; ++i)
		for (size_t j = 0; j < b->num_vertices; ++j)
		{
			const double *p = map->vertices[a->vertices[i]].position, *q = map->vertices[b->vertices[j]].position;
			if (fabs (p[0] - q[0]) < 1e-6 && fabs (p[1] - q[1]) < 1e-6 && fabs (p[2] - q[2]) < 1e-6) return true;
		}
	return false;
}

/* An opening as Portals: along each level edge at the foot of its faces,
 * between the floors of the two rooms that meet that edge. The opening is
 * the pieces of one group. The number made, or -1 when memory ran out. */
static int AddOpening (nav_graph_t *graph, const editor_sector_map_t *map, const piece_t *pieces, uint32_t count, uint32_t group, uint32_t area,
	uint32_t other_area, const nav_sector_config_t *config, nav_sector_stats_t *stats)
{
	const piece_t *first = &pieces[group];
	if (fabs (first->normal[2]) >= config->walkable_slope) return 0; /* in a floor or a ceiling: a drop or a climb */
	double low = INFINITY, high = -INFINITY;
	for (uint32_t i = 0; i < count; ++i)
	{
		if (pieces[i].group != group) continue;
		const editor_sector_face_t *face = &map->sectors[pieces[i].sector].faces[pieces[i].face];
		for (size_t v = 0; v < face->num_vertices; ++v)
		{
			const double z = map->vertices[face->vertices[v]].position[2];
			low = fmin (low, z);
			high = fmax (high, z);
		}
	}
	if (high - low < config->agent_height) return 0;
	span_t here[NAV_SECTOR_SPANS], there[NAV_SECTOR_SPANS];
	uint32_t made = 0;
	for (uint32_t i = 0; i < count; ++i)
	{
		if (pieces[i].group != group) continue;
		const editor_sector_face_t *face = &map->sectors[pieces[i].sector].faces[pieces[i].face];
		for (size_t v = 0; v < face->num_vertices; ++v)
		{
			const double *a = map->vertices[face->vertices[v]].position, *b = map->vertices[face->vertices[(v + 1) % face->num_vertices]].position;
			if (a[2] - low > config->tolerance || b[2] - low > config->tolerance) continue;
			sill_t sill = {.origin = {(float)a[0], (float)a[1], (float)a[2]}};
			const float dx = (float)(b[0] - a[0]), dy = (float)(b[1] - a[1]);
			sill.length = sqrtf (dx * dx + dy * dy);
			if (sill.length < config->tolerance) continue;
			sill.direction[0] = dx / sill.length;
			sill.direction[1] = dy / sill.length;
			const float sill_z = (float)((a[2] + b[2]) * 0.5);
			const uint32_t near = SillSpans (graph, area, &sill, sill_z, config, here, NAV_SECTOR_SPANS);
			const uint32_t far = SillSpans (graph, other_area, &sill, sill_z, config, there, NAV_SECTOR_SPANS);
			for (uint32_t h = 0; h < near; ++h)
				for (uint32_t t = 0; t < far; ++t)
				{
					const float from = fmaxf (here[h].low, there[t].low), to = fminf (here[h].high, there[t].high);
					if (to - from < config->tolerance) continue;
					float source[2][3], destination[2][3];
					SpanPoint (&here[h], from, source[0]);
					SpanPoint (&here[h], to, source[1]);
					SpanPoint (&there[t], from, destination[0]);
					SpanPoint (&there[t], to, destination[1]);
					if (NavGraph_AddPortal (graph, here[h].polygon, (const float (*)[3])source, there[t].polygon, (const float (*)[3])destination, true, 0,
							NULL) == NAV_NONE)
						return -1;
					++made;
				}
		}
	}
	stats->portals += made;
	return (int)made;
}

/* The openings between rooms: the faces of each pair of rooms that lie in
 * one plane and touch are one opening. Each face once, from the side of the
 * lower-numbered sector. */
static bool AddOpenings (nav_graph_t *graph, const editor_sector_map_t *map, const uint32_t *areas, const nav_sector_config_t *config,
	nav_sector_stats_t *stats)
{
	uint32_t count = 0, capacity = 0;
	piece_t *pieces = NULL;
	for (size_t s = 0; s < map->num_sectors; ++s)
	{
		if (!IsRoom (map, s)) continue;
		for (size_t f = 0; f < map->sectors[s].num_faces; ++f)
		{
			const editor_sector_face_t *face = &map->sectors[s].faces[f];
			const size_t t = face->portal_sector;
			if (t == EDITOR_SECTOR_NO_PORTAL || t < s || (t == s && face->portal_face < f)) continue;
			if (count == capacity)
			{
				const uint32_t grown = capacity ? capacity * 2 : 64;
				piece_t *more = grown > capacity ? realloc (pieces, (size_t)grown * sizeof (*pieces)) : NULL;
				if (!more)
				{
					free (pieces);
					return false;
				}
				pieces = more;
				capacity = grown;
			}
			piece_t *piece = &pieces[count];
			piece->sector = s;
			piece->face = f;
			piece->other = t;
			piece->group = count;
			if (!FaceNormal (map, face, piece->normal)) continue; /* no area: no way through */
			const double *p = map->vertices[face->vertices[0]].position;
			piece->distance = piece->normal[0] * p[0] + piece->normal[1] * p[1] + piece->normal[2] * p[2];
			++count;
		}
	}
	for (uint32_t i = 0; i < count; ++i)
		for (uint32_t j = i + 1; j < count; ++j)
		{
			const piece_t *a = &pieces[i], *b = &pieces[j];
			if (a->sector != b->sector || a->other != b->other ||
				a->normal[0] * b->normal[0] + a->normal[1] * b->normal[1] + a->normal[2] * b->normal[2] < 0.9999 ||
				fabs (a->distance - b->distance) > config->tolerance ||
				!ShareCorner (map, &map->sectors[a->sector].faces[a->face], &map->sectors[b->sector].faces[b->face]))
				continue;
			const uint32_t ra = Root (pieces, i), rb = Root (pieces, j);
			if (ra != rb) pieces[ra > rb ? ra : rb].group = ra < rb ? ra : rb;
		}
	for (uint32_t i = 0; i < count; ++i)
		pieces[i].group = Root (pieces, i);
	bool ok = true;
	for (uint32_t i = 0; ok && i < count; ++i)
	{
		if (pieces[i].group != i) continue;
		++stats->openings;
		const size_t s = pieces[i].sector, t = pieces[i].other;
		if (!IsRoom (map, t) || areas[s] == NAV_NONE || areas[t] == NAV_NONE || areas[s] == areas[t])
		{
			++stats->closed;
			continue;
		}
		const int made = AddOpening (graph, map, pieces, count, i, areas[s], areas[t], config, stats);
		if (made < 0) ok = false;
		else if (!made) ++stats->closed;
	}
	free (pieces);
	return ok;
}

bool NavSectors_Build (nav_graph_t *graph, const editor_sector_map_t *map, const nav_sector_config_t *config, uint32_t *area_of_sector,
	nav_sector_stats_t *stats)
{
	nav_sector_stats_t ignored;
	if (!stats) stats = &ignored;
	memset (stats, 0, sizeof (*stats));
	if (!graph || graph->finished || !map) return false;
	const nav_sector_config_t defaults = NavSectors_DefaultConfig ();
	if (!config) config = &defaults;
	uint32_t *areas = calloc (map->num_sectors ? map->num_sectors : 1, sizeof (*areas));
	if (!areas) return false;
	bool ok = true;
	for (size_t s = 0; ok && s < map->num_sectors; ++s)
	{
		areas[s] = NAV_NONE;
		if (!IsRoom (map, s)) continue;
		++stats->rooms;
		const editor_sector_t *sector = &map->sectors[s];
		bool any = false;
		for (size_t f = 0; f < sector->num_faces && !any; ++f)
			any = sector->faces[f].portal_sector == EDITOR_SECTOR_NO_PORTAL && IsFloor (map, &sector->faces[f], config);
		if (!any) continue;
		const uint32_t area = NavGraph_AddArea (graph, NULL);
		if (area == NAV_NONE)
		{
			ok = false;
			break;
		}
		areas[s] = area;
		++stats->areas;
		/* An opening in a floor is a way down, not a floor. */
		for (size_t f = 0; ok && f < sector->num_faces; ++f)
			if (sector->faces[f].portal_sector == EDITOR_SECTOR_NO_PORTAL && IsFloor (map, &sector->faces[f], config))
			{
				++stats->floors;
				ok = AddFloor (graph, map, s, f, stats);
			}
	}
	if (ok) ok = AddOpenings (graph, map, areas, config, stats);
	if (area_of_sector) memcpy (area_of_sector, areas, map->num_sectors * sizeof (*areas));
	free (areas);
	return ok;
}
