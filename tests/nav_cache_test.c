/* Navigation: Areafinder's Portal-pair cache. Searches with a cache, with a
 * small one and with none return the same paths to the bit, and their costs
 * are those of a search between Areas built on the plain exhaustive local
 * search; doors, floors, policies and rebuilds make the cache forget what
 * they change, and only that. */
#include "nav_search.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static uint32_t random_state = 4242;
static uint32_t Random (uint32_t below)
{
	random_state = random_state * 1664525u + 1013904223u;
	return (random_state >> 8) % below;
}

static uint32_t Rect (nav_graph_t *g, float x0, float y0, float x1, float y1, const nav_masks_t *masks)
{
	const float v[4][3] = {{x0, y0, 0}, {x1, y0, 0}, {x1, y1, 0}, {x0, y1, 0}};
	return NavGraph_AddPolygon (g, v, 4, masks);
}

/* Two paths are the same to the bit. */
static bool SamePath (const nav_path_t *a, const nav_path_t *b)
{
	if (a->status != b->status) return false;
	if (a->status != NAV_PATH_FOUND) return true;
	if (memcmp (&a->cost, &b->cost, sizeof (double)) || a->segment_count != b->segment_count || a->transition_count != b->transition_count ||
		a->polygon_count != b->polygon_count || a->crossing_count != b->crossing_count || a->target_count != b->target_count)
		return false;
	for (uint32_t i = 0; i < a->segment_count; ++i)
	{
		const nav_segment_t *x = &a->segments[i], *y = &b->segments[i];
		if (x->area != y->area || memcmp (&x->cost, &y->cost, sizeof (double)) || x->polygon_first != y->polygon_first ||
			x->polygon_count != y->polygon_count || x->crossing_first != y->crossing_first || x->target_first != y->target_first ||
			x->target_count != y->target_count)
			return false;
	}
	for (uint32_t i = 0; i < a->transition_count; ++i)
	{
		const nav_transition_t *x = &a->transitions[i], *y = &b->transitions[i];
		if (x->portal != y->portal || x->reverse != y->reverse || memcmp (&x->cost, &y->cost, sizeof (double)) ||
			memcmp (x->entry, y->entry, sizeof (x->entry)) || memcmp (x->exit, y->exit, sizeof (x->exit)))
			return false;
	}
	return !memcmp (a->polygons, b->polygons, a->polygon_count * sizeof (*a->polygons)) &&
		!memcmp (a->crossings, b->crossings, a->crossing_count * sizeof (*a->crossings)) &&
		!memcmp (a->targets, b->targets, a->target_count * sizeof (*a->targets));
}

/*
================================================================================

	THE REFERENCE: Areas and Portals over the plain local search

================================================================================
*/

#define MAX_NODES 512

typedef struct
{
	uint32_t entry_polygon, exit_polygon;
	float entry[3], exit[3];
	double cost;
} ref_portal_t;

static uint32_t RefLocate (const nav_graph_t *g, const nav_policy_t *policy, const nav_location_t *at)
{
	if (!NavPolicy_CanTraverse (g, policy, NAV_AREA, &g->areas[at->area].masks)) return NAV_NONE;
	const nav_area_t *area = &g->areas[at->area];
	for (uint32_t p = area->polygon_first; p < area->polygon_first + area->polygon_count; ++p)
		if (g->polygons[p].enabled && NavPolicy_CanTraverse (g, policy, NAV_POLYGON, &g->polygons[p].masks) && NavGraph_PointInPolygon (g, p, at->position))
			return p;
	return NAV_NONE;
}

/* The least cost from start to goal, INFINITY for none: Dijkstra over the
 * start and the directed Portals, every step a plain local search. */
static double ReferenceCost (nav_search_t *s, const nav_graph_t *g, const nav_policy_t *policy, const nav_location_t *start, const nav_location_t *goal)
{
	static ref_portal_t portals[MAX_NODES];
	static double distance[MAX_NODES + 1];
	static bool done[MAX_NODES + 1];
	const uint32_t from = RefLocate (g, policy, start), to = RefLocate (g, policy, goal);
	assert (from != NAV_NONE && to != NAV_NONE);
	uint32_t count = 0;
	for (uint32_t p = 0; p < g->portal_count; ++p)
	{
		const nav_portal_t *portal = &g->portals[p];
		if (!portal->enabled || !NavPolicy_CanTraverse (g, policy, NAV_PORTAL, &portal->masks)) continue;
		for (int reverse = 0; reverse <= (portal->bidirectional ? 1 : 0); ++reverse)
		{
			ref_portal_t *r = &portals[count++];
			assert (count <= MAX_NODES);
			r->entry_polygon = portal->polygon[reverse];
			r->exit_polygon = portal->polygon[!reverse];
			for (int k = 0; k < 3; ++k)
			{
				r->entry[k] = (portal->span[reverse][0][k] + portal->span[reverse][1][k]) * 0.5f;
				r->exit[k] = (portal->span[!reverse][0][k] + portal->span[!reverse][1][k]) * 0.5f;
			}
			r->cost = portal->base_cost * NavPolicy_Multiplier (policy, &portal->masks) + NavPolicy_Penalty (policy, &portal->masks);
		}
	}
	for (uint32_t i = 0; i <= count; ++i)
	{
		distance[i] = INFINITY;
		done[i] = false;
	}
	distance[0] = 0;
	double best = INFINITY;
	for (;;)
	{
		uint32_t current = NAV_NONE;
		for (uint32_t i = 0; i <= count; ++i)
			if (!done[i] && distance[i] < INFINITY && (current == NAV_NONE || distance[i] < distance[current])) current = i;
		if (current == NAV_NONE) break;
		done[current] = true;
		const uint32_t polygon = current ? portals[current - 1].exit_polygon : from;
		const float *position = current ? portals[current - 1].exit : start->position;
		double local;
		if (g->polygons[polygon].area == goal->area && NavSearch_Local (s, g, policy, polygon, position, to, goal->position, true, &local) &&
			distance[current] + local < best)
			best = distance[current] + local;
		for (uint32_t d = 0; d < count; ++d)
			if (g->polygons[portals[d].entry_polygon].area == g->polygons[polygon].area &&
				NavSearch_Local (s, g, policy, polygon, position, portals[d].entry_polygon, portals[d].entry, true, &local) &&
				distance[current] + local + portals[d].cost < distance[d + 1])
				distance[d + 1] = distance[current] + local + portals[d].cost;
	}
	return best;
}

/*
================================================================================

	RANDOM WORLDS

================================================================================
*/

/* side by side Areas of cells by cells squares, touching, with Portals
 * across their shared borders and now and then a teleporter. */
static void RandomWorld (nav_graph_t *g, uint32_t side, uint32_t cells)
{
	const float size = 64.0f * cells;
	NavGraph_Init (g, 1);
	for (uint32_t ay = 0; ay < side; ++ay)
		for (uint32_t ax = 0; ax < side; ++ax)
		{
			const nav_masks_t area_masks = {.semantics = {Random (5) ? 0 : (uint64_t)1 << 3}};
			assert (NavGraph_AddArea (g, &area_masks) == ay * side + ax);
			for (uint32_t y = 0; y < cells; ++y)
				for (uint32_t x = 0; x < cells; ++x)
				{
					const nav_masks_t masks = {.semantics = {Random (4) ? 0 : (uint64_t)1 << Random (3)}};
					const float x0 = size * ax + 64.0f * x, y0 = size * ay + 64.0f * y;
					assert (Rect (g, x0, y0, x0 + 64, y0 + 64, &masks) != NAV_NONE);
				}
		}
	const uint32_t per_area = cells * cells;
	for (uint32_t ay = 0; ay < side; ++ay)
		for (uint32_t ax = 0; ax < side; ++ax)
		{
			const uint32_t area = ay * side + ax;
			for (int across = 0; across < 2; ++across)
			{
				if (across ? ay + 1 >= side : ax + 1 >= side) continue;
				const uint32_t other = across ? area + side : area + 1;
				for (uint32_t n = 1 + Random (2); n; --n)
				{
					const uint32_t row = Random (cells);
					/* The cell at the border on this side, and its neighbour across it. */
					const uint32_t here = area * per_area + (across ? (cells - 1) * cells + row : row * cells + cells - 1);
					const uint32_t there = other * per_area + (across ? row : row * cells);
					float span[2][3];
					if (across)
					{
						const float y = size * (ay + 1), x = size * ax + 64.0f * row;
						const float s[2][3] = {{x, y, 0}, {x + 64, y, 0}};
						memcpy (span, s, sizeof (span));
					}
					else
					{
						const float x = size * (ax + 1), y = size * ay + 64.0f * row;
						const float s[2][3] = {{x, y, 0}, {x, y + 64, 0}};
						memcpy (span, s, sizeof (span));
					}
					const nav_masks_t masks = {.semantics = {Random (6) ? 0 : (uint64_t)1 << 4}};
					assert (NavGraph_AddPortal (g, here, span, there, span, Random (4) != 0, (double)Random (30), &masks) != NAV_NONE);
				}
			}
		}
	/* Teleporters: a one-way Portal between the middles of two far cells. */
	for (uint32_t n = Random (3); n; --n)
	{
		const uint32_t a = Random (g->area_count), b = Random (g->area_count);
		if (a == b) continue;
		const uint32_t from = a * per_area + Random (per_area), to = b * per_area + Random (per_area);
		const float *c0 = g->polygons[from].centroid, *c1 = g->polygons[to].centroid;
		const float s0[2][3] = {{c0[0] - 8, c0[1], 0}, {c0[0] + 8, c0[1], 0}}, s1[2][3] = {{c1[0] - 8, c1[1], 0}, {c1[0] + 8, c1[1], 0}};
		assert (NavGraph_AddPortal (g, from, s0, to, s1, false, 50, NULL) != NAV_NONE);
	}
	assert (NavGraph_Finish (g, NULL));
}

static void RandomPolicy (nav_policy_t *policy, int which)
{
	NavPolicy_Init (policy);
	switch (which)
	{
	case 0: break;
	case 1:
		assert (NavPolicy_AddRule (policy, 0, 3, 0) && NavPolicy_AddRule (policy, 1, 1, 20) && NavPolicy_AddRule (policy, 3, 2, 40));
		break;
	case 2:
		assert (NavPolicy_AddRule (policy, 2, 0.5, 0) && NavPolicy_AddRule (policy, 4, 1, 100));
		policy->predicate[NAV_POLYGON].forbidden_any[0] = (uint64_t)1 << 1;
		break;
	default:
		policy->predicate[NAV_PORTAL].forbidden_any[0] = (uint64_t)1 << 4;
		policy->predicate[NAV_AREA].forbidden_any[0] = (uint64_t)1 << 3;
		assert (NavPolicy_AddRule (policy, 0, 0, 5));
		break;
	}
}

/* A point in a random cell of a random Area. */
static void RandomLocation (const nav_graph_t *g, nav_location_t *at)
{
	const uint32_t polygon = Random (g->polygon_count);
	at->area = g->polygons[polygon].area;
	at->position[0] = g->polygons[polygon].centroid[0] + (float)Random (48) - 24;
	at->position[1] = g->polygons[polygon].centroid[1] + (float)Random (48) - 24;
	at->position[2] = 0;
}

/* A door shut or opened, a floor fallen or mended, a Portal closed. */
static void RandomChange (nav_graph_t *g)
{
	switch (Random (4))
	{
	case 0: assert (NavGraph_SetPolygonEnabled (g, Random (g->polygon_count), Random (3) != 0)); break;
	case 1: assert (NavGraph_SetAdjacencyEnabled (g, Random (g->adjacency_count), Random (3) != 0)); break;
	case 2: assert (NavGraph_SetPortalEnabled (g, Random (g->portal_count), Random (3) != 0)); break;
	default:
	{
		/* Written directly, then counted. */
		const uint32_t polygon = Random (g->polygon_count);
		g->polygons[polygon].masks.semantics[0] ^= (uint64_t)1 << Random (3);
		NavGraph_Changed (g, g->polygons[polygon].area);
		break;
	}
	}
}

static void TestParity (void)
{
	nav_search_t *plain = NavSearch_Create (), *fast = NavSearch_Create (), *reference = NavSearch_Create ();
	nav_cache_t *cache = NavCache_Create (NAV_CACHE_CAPACITY), *small = NavCache_Create (3), *none = NavCache_Create (0);
	nav_path_t uncached, cached, again, tight, empty;
	NavPath_Init (&uncached); NavPath_Init (&cached); NavPath_Init (&again); NavPath_Init (&tight); NavPath_Init (&empty);
	uint32_t found = 0, missed = 0, checked = 0, changes = 0, transitions = 0;
	for (int world = 0; world < 30; ++world)
	{
		nav_graph_t g;
		RandomWorld (&g, 2 + Random (3), 3 + Random (3));
		nav_policy_t policies[4];
		for (int p = 0; p < 4; ++p) RandomPolicy (&policies[p], p);
		for (int query = 0; query < 120; ++query)
		{
			if (query % 10 == 9)
			{
				RandomChange (&g);
				++changes;
			}
			const nav_policy_t *policy = &policies[Random (4)];
			nav_location_t start, goal;
			RandomLocation (&g, &start);
			RandomLocation (&g, &goal);
			const nav_status_t status = NavSearch_FindPath (plain, &g, policy, &start, &goal, &uncached);
			assert (NavSearch_FindPathCached (fast, &g, policy, cache, &start, &goal, &cached) == status);
			assert (NavSearch_FindPathCached (fast, &g, policy, cache, &start, &goal, &again) == status);
			assert (NavSearch_FindPathCached (fast, &g, policy, small, &start, &goal, &tight) == status);
			assert (NavSearch_FindPathCached (fast, &g, policy, none, &start, &goal, &empty) == status);
			assert (SamePath (&uncached, &cached) && SamePath (&uncached, &again) && SamePath (&uncached, &tight) && SamePath (&uncached, &empty));
			if (status == NAV_PATH_LOCATION_NOT_FOUND) continue;
			assert (status == NAV_PATH_FOUND || status == NAV_PATH_NO_LOCAL_ROUTE || status == NAV_PATH_NO_GLOBAL_ROUTE);
			/* Against the plain search, now and then: it is slow. */
			if (query % 3 == 0)
			{
				const double expected = ReferenceCost (reference, &g, policy, &start, &goal);
				assert ((status == NAV_PATH_FOUND) == (expected < INFINITY));
				if (status == NAV_PATH_FOUND) assert (fabs (cached.cost - expected) <= 1e-9 * (1 + expected));
				++checked;
			}
			if (status == NAV_PATH_FOUND)
			{
				++found;
				transitions += cached.transition_count;
				/* Every segment is what the plain search finds across its Area. */
				for (uint32_t i = 0; i < cached.segment_count; ++i)
				{
					const nav_segment_t *segment = &cached.segments[i];
					const float *from = i ? cached.transitions[i - 1].exit : start.position;
					const float *to = i + 1 < cached.segment_count ? cached.transitions[i].entry : goal.position;
					double cost;
					assert (NavSearch_Local (reference, &g, policy, cached.polygons[segment->polygon_first], from,
						cached.polygons[segment->polygon_first + segment->polygon_count - 1], to, true, &cost));
					assert (fabs (cost - segment->cost) <= 1e-9 * (1 + cost));
				}
			}
			else ++missed;
			for (uint32_t a = 0; a < g.area_count; ++a)
				assert (NavCache_Count (cache, &g, a) <= NAV_CACHE_CAPACITY && NavCache_Count (small, &g, a) <= 3 && NavCache_Count (none, &g, a) == 0);
		}
		NavGraph_Free (&g);
	}
	nav_cache_stats_t big, little, nothing;
	NavCache_Stats (cache, &big);
	NavCache_Stats (small, &little);
	NavCache_Stats (none, &nothing);
	printf ("parity: %u paths (%u Portals crossed), %u without, %u against the plain search, %u changes\n", found, transitions, missed, checked, changes);
	printf ("cache: %llu hits, %llu misses, %llu kept, %llu forgotten; small: %llu evicted\n", (unsigned long long)big.hits, (unsigned long long)big.misses,
		(unsigned long long)big.stores, (unsigned long long)big.forgotten, (unsigned long long)little.evictions);
	assert (found > 1000 && missed > 50 && checked > 500 && transitions > 1000);
	assert (big.hits > big.misses && big.forgotten > 0 && big.evictions == 0);
	assert (little.evictions > 0 && nothing.stores == 0 && nothing.hits == 0);
	NavPath_Free (&uncached); NavPath_Free (&cached); NavPath_Free (&again); NavPath_Free (&tight); NavPath_Free (&empty);
	NavCache_Destroy (cache); NavCache_Destroy (small); NavCache_Destroy (none);
	NavSearch_Destroy (plain); NavSearch_Destroy (fast); NavSearch_Destroy (reference);
}

/*
================================================================================

	FORGETTING

================================================================================
*/

/* Four Areas in a row, each two squares wide, a one-way door between each
 * pair: a walk from the first to the last leaves entries in the middle two,
 * the only ones it both comes into and leaves by a Portal. */
static void Row (nav_graph_t *g, float door_y)
{
	NavGraph_Init (g, 1);
	for (uint32_t a = 0; a < 4; ++a)
	{
		assert (NavGraph_AddArea (g, NULL) == a);
		for (uint32_t y = 0; y < 2; ++y)
			for (uint32_t x = 0; x < 2; ++x)
				assert (Rect (g, 128.0f * a + 64.0f * x, 64.0f * y, 128.0f * a + 64.0f * x + 64, 64.0f * y + 64, NULL) == a * 4 + y * 2 + x);
	}
	const uint32_t row = door_y < 64 ? 0 : 2;
	for (uint32_t a = 0; a < 3; ++a)
	{
		const float x = 128.0f * (a + 1), y = door_y < 64 ? 0 : 64;
		const float span[2][3] = {{x, y, 0}, {x, y + 64, 0}};
		assert (NavGraph_AddPortal (g, a * 4 + row + 1, span, (a + 1) * 4 + row, span, false, 0, NULL) == a);
	}
	assert (NavGraph_Finish (g, NULL));
}

static void TestForgetting (void)
{
	nav_search_t *s = NavSearch_Create (), *plain = NavSearch_Create ();
	nav_cache_t *cache = NavCache_Create (NAV_CACHE_CAPACITY);
	nav_path_t path, expected;
	NavPath_Init (&path);
	NavPath_Init (&expected);
	nav_graph_t g;
	Row (&g, 0);
	nav_policy_t policy;
	NavPolicy_Init (&policy);
	const nav_location_t start = {.area = 0, .position = {32, 96, 0}}, goal = {.area = 3, .position = {480, 96, 0}};
	nav_cache_stats_t before, after;

	/* The first search fills the middle Areas; the second only reads them. */
	assert (NavSearch_FindPathCached (s, &g, &policy, cache, &start, &goal, &path) == NAV_PATH_FOUND && path.segment_count == 4);
	assert (!NavCache_Count (cache, &g, 0) && NavCache_Count (cache, &g, 1) && NavCache_Count (cache, &g, 2) && !NavCache_Count (cache, &g, 3));
	NavCache_Stats (cache, &before);
	assert (NavSearch_FindPathCached (s, &g, &policy, cache, &start, &goal, &path) == NAV_PATH_FOUND);
	NavCache_Stats (cache, &after);
	assert (after.misses == before.misses && after.hits > before.hits);

	/* A floor beside the walk in Area 2 falls: Area 2 is forgotten, Area 1 is not. */
	const uint32_t count_1 = NavCache_Count (cache, &g, 1);
	assert (NavGraph_SetPolygonEnabled (&g, 2 * 4 + 3, false));
	assert (NavCache_Count (cache, &g, 1) == count_1 && !NavCache_Count (cache, &g, 2));
	NavCache_Stats (cache, &before);
	assert (NavSearch_FindPathCached (s, &g, &policy, cache, &start, &goal, &path) == NAV_PATH_FOUND);
	assert (NavSearch_FindPath (plain, &g, &policy, &start, &goal, &expected) == NAV_PATH_FOUND && SamePath (&path, &expected));
	NavCache_Stats (cache, &after);
	assert (after.forgotten == before.forgotten + 1 && after.misses > before.misses && NavCache_Count (cache, &g, 2));
	/* Setting it to what it is already is no change. */
	assert (NavGraph_SetPolygonEnabled (&g, 2 * 4 + 3, false) && NavCache_Count (cache, &g, 2));

	/* Shutting the door between the walk's squares in Area 2 cuts it off. */
	for (uint32_t a = 0; a < g.adjacency_count; ++a)
		if (g.adjacencies[a].from == 2 * 4 + 0 && g.adjacencies[a].to == 2 * 4 + 1) assert (NavGraph_SetAdjacencyEnabled (&g, a, false));
	assert (NavGraph_SetPolygonEnabled (&g, 2 * 4 + 3, true));
	assert (NavSearch_FindPathCached (s, &g, &policy, cache, &start, &goal, &path) == NavSearch_FindPath (plain, &g, &policy, &start, &goal, &expected));
	assert (SamePath (&path, &expected));

	/* A Portal shut costs nothing inside an Area: nothing is forgotten. */
	NavCache_Stats (cache, &before);
	assert (NavGraph_SetPortalEnabled (&g, 1, false));
	assert (NavSearch_FindPathCached (s, &g, &policy, cache, &start, &goal, &path) == NAV_PATH_NO_GLOBAL_ROUTE);
	NavCache_Stats (cache, &after);
	assert (after.forgotten == before.forgotten);
	assert (NavGraph_SetPortalEnabled (&g, 1, true));

	/* A policy changed in place is another policy; changed back, it finds its entries. */
	assert (NavPolicy_AddRule (&policy, 0, 2, 7));
	NavCache_Stats (cache, &before);
	assert (NavSearch_FindPathCached (s, &g, &policy, cache, &start, &goal, &path) == NavSearch_FindPath (plain, &g, &policy, &start, &goal, &expected));
	assert (SamePath (&path, &expected));
	NavCache_Stats (cache, &after);
	assert (after.misses > before.misses);
	policy.rule_count = 0;
	NavCache_Stats (cache, &before);
	assert (NavSearch_FindPathCached (s, &g, &policy, cache, &start, &goal, &path) == NavSearch_FindPath (plain, &g, &policy, &start, &goal, &expected));
	assert (SamePath (&path, &expected));
	NavCache_Stats (cache, &after);
	assert (after.misses == before.misses && after.hits > before.hits);
	/* A rule's left-over values beyond rule_count are not part of the policy. */
	policy.rules[0].multiplier = 99;
	NavCache_Stats (cache, &before);
	assert (NavSearch_FindPathCached (s, &g, &policy, cache, &start, &goal, &path) != NAV_PATH_FAILED);
	NavCache_Stats (cache, &after);
	assert (after.misses == before.misses);

	/* Rebuilt at the same address with the doors moved: all is forgotten. */
	NavGraph_Free (&g);
	Row (&g, 64);
	assert (!NavCache_Count (cache, &g, 1));
	NavCache_Stats (cache, &before);
	assert (NavSearch_FindPathCached (s, &g, &policy, cache, &start, &goal, &path) == NAV_PATH_FOUND);
	assert (NavSearch_FindPath (plain, &g, &policy, &start, &goal, &expected) == NAV_PATH_FOUND && SamePath (&path, &expected));
	NavCache_Stats (cache, &after);
	assert (after.forgotten == before.forgotten + 1 && after.misses > before.misses);
	assert (path.transitions[0].entry[1] == 96);

	/* Cleared, it starts again. */
	NavCache_Clear (cache);
	assert (!NavCache_Count (cache, &g, 1));
	assert (NavSearch_FindPathCached (s, &g, &policy, cache, &start, &goal, &path) == NAV_PATH_FOUND && SamePath (&path, &expected));
	NavGraph_Free (&g);
	NavPath_Free (&path);
	NavPath_Free (&expected);
	NavCache_Destroy (cache);
	NavSearch_Destroy (s);
	NavSearch_Destroy (plain);
	/* Nothing to do with nothing. */
	NavCache_Destroy (NULL);
	NavCache_Clear (NULL);
	assert (!NavCache_Count (NULL, NULL, 0));
}

int main (void)
{
	TestForgetting ();
	TestParity ();
	puts ("PASS: navigation Portal-pair cache");
	return 0;
}
