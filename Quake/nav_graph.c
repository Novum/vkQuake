#include "nav_graph.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

nav_tolerances_t NavGraph_DefaultTolerances (void)
{
	/* Half a unit apart, a step apart in height, a unit shared, 15 degrees. */
	return (nav_tolerances_t){.position = 0.5f, .height = 18.0f, .min_overlap = 1.0f, .angle_cosine = 0.9659258f};
}

void NavGraph_Init (nav_graph_t *g, uint32_t word_count)
{
	if (!g) return;
	memset (g, 0, sizeof (*g));
	g->word_count = word_count > NAV_MAX_WORDS ? NAV_MAX_WORDS : word_count;
	g->tolerances = NavGraph_DefaultTolerances ();
}

void NavGraph_Free (nav_graph_t *g)
{
	if (!g) return;
	free (g->areas);
	free (g->polygons);
	free (g->vertices);
	free (g->adjacencies);
	free (g->portals);
	memset (g, 0, sizeof (*g));
}

/* Room for `extra` more elements of `size` bytes. */
static bool Reserve (void **items, uint32_t count, uint32_t *capacity, uint32_t extra, size_t size)
{
	if (count > UINT32_MAX - extra) return false;
	if (count + extra <= *capacity) return true;
	uint32_t wanted = *capacity ? *capacity : 16;
	while (wanted < count + extra)
	{
		if (wanted > UINT32_MAX / 2) return false;
		wanted *= 2;
	}
	void *grown = realloc (*items, (size_t)wanted * size);
	if (!grown) return false;
	*items = grown;
	*capacity = wanted;
	return true;
}

/* Counts the graphs finished, for their generations. A graph is finished on
 * the thread that builds it; two finished at once on two threads may share a
 * number, which a cache tells apart by their addresses. */
static uint64_t generations;

static void SetMasks (const nav_graph_t *g, nav_masks_t *out, const nav_masks_t *in)
{
	memset (out, 0, sizeof (*out));
	if (!in) return;
	for (uint32_t w = 0; w < g->word_count; ++w)
	{
		out->semantics[w] = in->semantics[w];
		out->capabilities[w] = in->capabilities[w];
	}
}

static bool Finite3 (const float v[3])
{
	return isfinite (v[0]) && isfinite (v[1]) && isfinite (v[2]);
}

uint32_t NavGraph_AddArea (nav_graph_t *g, const nav_masks_t *masks)
{
	if (!g || g->finished || !Reserve ((void **)&g->areas, g->area_count, &g->area_capacity, 1, sizeof (*g->areas))) return NAV_NONE;
	nav_area_t *area = &g->areas[g->area_count];
	memset (area, 0, sizeof (*area));
	area->polygon_first = g->polygon_count;
	SetMasks (g, &area->masks, masks);
	return g->area_count++;
}

uint32_t NavGraph_AddPolygon (nav_graph_t *g, const float (*vertices)[3], uint32_t count, const nav_masks_t *masks)
{
	if (!g || g->finished || !g->area_count || !vertices || count < 3 || count > NAV_MAX_POLYGON_VERTICES) return NAV_NONE;
	/* Newell's normal: twice the area, pointing up for a counter-clockwise polygon. */
	double normal[3] = {0, 0, 0}, centroid[3] = {0, 0, 0};
	for (uint32_t i = 0; i < count; ++i)
	{
		const float *a = vertices[i], *b = vertices[(i + 1) % count];
		if (!Finite3 (a)) return NAV_NONE;
		normal[0] += ((double)a[1] - b[1]) * ((double)a[2] + b[2]);
		normal[1] += ((double)a[2] - b[2]) * ((double)a[0] + b[0]);
		normal[2] += ((double)a[0] - b[0]) * ((double)a[1] + b[1]);
		for (int k = 0; k < 3; ++k)
			centroid[k] += a[k];
	}
	const double length = sqrt (normal[0] * normal[0] + normal[1] * normal[1] + normal[2] * normal[2]);
	if (!(length > 1e-9) || normal[2] == 0) return NAV_NONE;
	const bool reverse = normal[2] < 0;
	const double sign = reverse ? -1 : 1;
	/* Convex in plan: every corner turns the same way. */
	for (uint32_t i = 0; i < count; ++i)
	{
		const float *a = vertices[i], *b = vertices[(i + 1) % count], *c = vertices[(i + 2) % count];
		const double turn = ((double)b[0] - a[0]) * ((double)c[1] - b[1]) - ((double)b[1] - a[1]) * ((double)c[0] - b[0]);
		if (turn * sign < 0) return NAV_NONE;
	}
	if (!Reserve ((void **)&g->polygons, g->polygon_count, &g->polygon_capacity, 1, sizeof (*g->polygons)) ||
		!Reserve ((void **)&g->vertices, g->vertex_count, &g->vertex_capacity, count, sizeof (*g->vertices)))
		return NAV_NONE;
	nav_polygon_t *polygon = &g->polygons[g->polygon_count];
	memset (polygon, 0, sizeof (*polygon));
	polygon->area = g->area_count - 1;
	polygon->vertex_first = g->vertex_count;
	polygon->vertex_count = count;
	polygon->enabled = true;
	SetMasks (g, &polygon->masks, masks);
	nav_area_t *area = &g->areas[polygon->area];
	for (uint32_t i = 0; i < count; ++i)
	{
		const float *v = vertices[reverse ? count - 1 - i : i];
		memcpy (g->vertices[g->vertex_count + i], v, sizeof (float[3]));
		for (int k = 0; k < 3; ++k)
		{
			if (!area->polygon_count && !i) area->mins[k] = area->maxs[k] = v[k];
			if (v[k] < area->mins[k]) area->mins[k] = v[k];
			if (v[k] > area->maxs[k]) area->maxs[k] = v[k];
		}
	}
	for (int k = 0; k < 3; ++k)
	{
		polygon->centroid[k] = (float)(centroid[k] / count);
		polygon->normal[k] = (float)(normal[k] * sign / length);
	}
	g->vertex_count += count;
	++area->polygon_count;
	return g->polygon_count++;
}

static bool AddAdjacency (nav_graph_t *g, uint32_t from, uint32_t to, const float start[3], const float end[3])
{
	if (!Reserve ((void **)&g->adjacencies, g->adjacency_count, &g->adjacency_capacity, 1, sizeof (*g->adjacencies))) return false;
	nav_adjacency_t *a = &g->adjacencies[g->adjacency_count++];
	a->from = from;
	a->to = to;
	a->enabled = true;
	memcpy (a->span[0], start, sizeof (float[3]));
	memcpy (a->span[1], end, sizeof (float[3]));
	return true;
}

bool NavGraph_Connect (nav_graph_t *g, uint32_t first, uint32_t second, const float start[3], const float end[3])
{
	if (!g || g->finished || first >= g->polygon_count || second >= g->polygon_count || first == second || !start || !end || !Finite3 (start) ||
		!Finite3 (end) || g->polygons[first].area != g->polygons[second].area)
		return false;
	g->areas[g->polygons[first].area].joined_by_hand = true;
	return AddAdjacency (g, first, second, start, end) && AddAdjacency (g, second, first, end, start);
}

uint32_t NavGraph_AddPortal (nav_graph_t *g, uint32_t source, const float source_span[2][3], uint32_t destination, const float destination_span[2][3],
	bool bidirectional, double base_cost, const nav_masks_t *masks)
{
	if (!g || g->finished || source >= g->polygon_count || destination >= g->polygon_count || !source_span || !destination_span ||
		g->polygons[source].area == g->polygons[destination].area || !(base_cost >= 0) || !isfinite (base_cost))
		return NAV_NONE;
	for (int end = 0; end < 2; ++end)
		if (!Finite3 (source_span[end]) || !Finite3 (destination_span[end])) return NAV_NONE;
	if (!Reserve ((void **)&g->portals, g->portal_count, &g->portal_capacity, 1, sizeof (*g->portals))) return NAV_NONE;
	nav_portal_t *portal = &g->portals[g->portal_count];
	memset (portal, 0, sizeof (*portal));
	portal->polygon[0] = source;
	portal->polygon[1] = destination;
	memcpy (portal->span[0], source_span, sizeof (portal->span[0]));
	memcpy (portal->span[1], destination_span, sizeof (portal->span[1]));
	portal->bidirectional = bidirectional;
	portal->enabled = true;
	portal->base_cost = base_cost;
	SetMasks (g, &portal->masks, masks);
	return g->portal_count++;
}

static int CompareAdjacency (const void *left, const void *right)
{
	const nav_adjacency_t *a = left, *b = right;
	if (a->from != b->from) return a->from < b->from ? -1 : 1;
	if (a->to != b->to) return a->to < b->to ? -1 : 1;
	/* Two spans between the same pair: by where they start. */
	return memcmp (a->span, b->span, sizeof (a->span));
}

/* The part two edges share, if they run against each other close enough. */
static bool SharedSpan (const nav_tolerances_t *t, const float a0[3], const float a1[3], const float b0[3], const float b1[3], float start[3], float end[3])
{
	const float ax = a1[0] - a0[0], ay = a1[1] - a0[1], bx = b1[0] - b0[0], by = b1[1] - b0[1];
	const float alen = sqrtf (ax * ax + ay * ay), blen = sqrtf (bx * bx + by * by);
	if (!(alen > 0) || !(blen > 0)) return false;
	const float ux = ax / alen, uy = ay / alen;
	if ((ux * bx + uy * by) / blen > -t->angle_cosine) return false;
	/* The second edge along and across the first. */
	const float s0 = (b0[0] - a0[0]) * ux + (b0[1] - a0[1]) * uy, s1 = (b1[0] - a0[0]) * ux + (b1[1] - a0[1]) * uy;
	const float low = fmaxf (0, fminf (s0, s1)), high = fminf (alen, fmaxf (s0, s1));
	if (high - low < t->min_overlap) return false;
	for (int side = 0; side < 2; ++side)
	{
		/* A place on the first edge, and the same place on the second. */
		const float s = side ? high : low, u = (s - s0) / (s1 - s0);
		float on_a[3], on_b[3];
		for (int k = 0; k < 3; ++k)
		{
			on_a[k] = a0[k] + (a1[k] - a0[k]) * (s / alen);
			on_b[k] = b0[k] + (b1[k] - b0[k]) * u;
		}
		const float dx = on_b[0] - on_a[0], dy = on_b[1] - on_a[1];
		if (dx * dx + dy * dy > t->position * t->position || fabsf (on_b[2] - on_a[2]) > t->height) return false;
		for (int k = 0; k < 3; ++k)
			(side ? end : start)[k] = (on_a[k] + on_b[k]) * 0.5f;
	}
	return true;
}

bool NavGraph_Finish (nav_graph_t *g, const nav_tolerances_t *tolerances)
{
	if (!g || g->finished) return false;
	if (tolerances) g->tolerances = *tolerances;
	const nav_tolerances_t *t = &g->tolerances;
	if (!(t->position >= 0) || !(t->height >= 0) || !(t->min_overlap > 0) || !(t->angle_cosine > 0)) return false;
	for (uint32_t a = 0; a < g->area_count; ++a)
	{
		const nav_area_t *area = &g->areas[a];
		for (uint32_t p = area->polygon_first; !area->joined_by_hand && p < area->polygon_first + area->polygon_count; ++p)
			for (uint32_t q = p + 1; q < area->polygon_first + area->polygon_count; ++q)
			{
				const nav_polygon_t *first = &g->polygons[p], *second = &g->polygons[q];
				for (uint32_t i = 0; i < first->vertex_count; ++i)
					for (uint32_t j = 0; j < second->vertex_count; ++j)
					{
						float start[3], end[3];
						if (!SharedSpan (t, g->vertices[first->vertex_first + i], g->vertices[first->vertex_first + (i + 1) % first->vertex_count],
								g->vertices[second->vertex_first + j], g->vertices[second->vertex_first + (j + 1) % second->vertex_count], start, end))
							continue;
						if (!AddAdjacency (g, p, q, start, end) || !AddAdjacency (g, q, p, end, start)) return false;
					}
			}
		if (area->polygon_count > g->largest_area) g->largest_area = area->polygon_count;
	}
	if (g->adjacency_count) qsort (g->adjacencies, g->adjacency_count, sizeof (*g->adjacencies), CompareAdjacency);
	uint32_t at = 0;
	for (uint32_t p = 0; p < g->polygon_count; ++p)
	{
		g->polygons[p].adjacency_first = at;
		while (at < g->adjacency_count && g->adjacencies[at].from == p)
			++at;
		g->polygons[p].adjacency_count = at - g->polygons[p].adjacency_first;
	}
	g->finished = true;
	g->generation = ++generations;
	return true;
}

static void Touch (nav_graph_t *g, uint32_t area)
{
	++g->areas[area].revision;
}

bool NavGraph_SetPolygonEnabled (nav_graph_t *g, uint32_t polygon, bool enabled)
{
	if (!g || !g->finished || polygon >= g->polygon_count) return false;
	if (g->polygons[polygon].enabled != enabled)
	{
		g->polygons[polygon].enabled = enabled;
		Touch (g, g->polygons[polygon].area);
	}
	return true;
}

bool NavGraph_SetAdjacencyEnabled (nav_graph_t *g, uint32_t adjacency, bool enabled)
{
	if (!g || !g->finished || adjacency >= g->adjacency_count) return false;
	if (g->adjacencies[adjacency].enabled != enabled)
	{
		g->adjacencies[adjacency].enabled = enabled;
		Touch (g, g->polygons[g->adjacencies[adjacency].from].area);
	}
	return true;
}

bool NavGraph_SetPortalEnabled (nav_graph_t *g, uint32_t portal, bool enabled)
{
	if (!g || !g->finished || portal >= g->portal_count) return false;
	g->portals[portal].enabled = enabled;
	return true;
}

void NavGraph_Changed (nav_graph_t *g, uint32_t area)
{
	if (!g) return;
	if (area != NAV_NONE)
	{
		if (area < g->area_count) Touch (g, area);
		return;
	}
	for (uint32_t a = 0; a < g->area_count; ++a)
		Touch (g, a);
}

bool NavGraph_PointInPolygon (const nav_graph_t *g, uint32_t index, const float point[3])
{
	if (!g || index >= g->polygon_count || !point) return false;
	const nav_polygon_t *polygon = &g->polygons[index];
	const float (*v)[3] = &g->vertices[polygon->vertex_first];
	/* Height above the polygon's plane, measured straight up. */
	const float *n = polygon->normal;
	const float plane = n[0] * (point[0] - v[0][0]) + n[1] * (point[1] - v[0][1]) + n[2] * (point[2] - v[0][2]);
	if (fabsf (plane) > g->tolerances.height * n[2]) return false;
	for (uint32_t i = 0; i < polygon->vertex_count; ++i)
	{
		const float *a = v[i], *b = v[(i + 1) % polygon->vertex_count];
		const float ex = b[0] - a[0], ey = b[1] - a[1];
		const float side = ex * (point[1] - a[1]) - ey * (point[0] - a[0]);
		/* On the edge counts as inside, to within the position tolerance. */
		if (side < -g->tolerances.position * sqrtf (ex * ex + ey * ey)) return false;
	}
	return true;
}

uint32_t NavGraph_PolygonAt (const nav_graph_t *g, uint32_t area, const float point[3])
{
	if (!g || area >= g->area_count || !point) return NAV_NONE;
	const nav_area_t *a = &g->areas[area];
	for (uint32_t p = a->polygon_first; p < a->polygon_first + a->polygon_count; ++p)
		if (g->polygons[p].enabled && NavGraph_PointInPolygon (g, p, point)) return p;
	return NAV_NONE;
}
