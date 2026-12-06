#include "nav_search.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/*
================================================================================

	TRAVERSAL POLICY

================================================================================
*/

void NavPolicy_Init (nav_policy_t *policy)
{
	if (policy) memset (policy, 0, sizeof (*policy));
}

bool NavPolicy_AddRule (nav_policy_t *policy, uint32_t slot, double multiplier, double penalty)
{
	if (!policy || policy->rule_count >= NAV_MAX_RULES || slot >= NAV_MAX_WORDS * 64 || !(multiplier >= 0) || !(penalty >= 0) || !isfinite (multiplier) ||
		!isfinite (penalty))
		return false;
	policy->rules[policy->rule_count].slot = slot;
	policy->rules[policy->rule_count].multiplier = multiplier;
	policy->rules[policy->rule_count].penalty = penalty;
	++policy->rule_count;
	return true;
}

bool NavPolicy_CanTraverse (const nav_graph_t *graph, const nav_policy_t *policy, int kind, const nav_masks_t *masks)
{
	bool wants_any = false, has_any = false;
	for (uint32_t w = 0; w < graph->word_count; ++w)
	{
		if ((policy->capabilities[w] & masks->capabilities[w]) != masks->capabilities[w]) return false;
		const uint64_t have = masks->semantics[w];
		if ((have & policy->predicate[kind].required_all[w]) != policy->predicate[kind].required_all[w]) return false;
		if (have & policy->predicate[kind].forbidden_any[w]) return false;
		wants_any |= policy->predicate[kind].required_any[w] != 0;
		has_any |= (have & policy->predicate[kind].required_any[w]) != 0;
	}
	return !wants_any || has_any;
}

static bool HasSlot (const nav_masks_t *masks, uint32_t slot)
{
	return (masks->semantics[slot >> 6] >> (slot & 63u)) & 1u;
}

double NavPolicy_Multiplier (const nav_policy_t *policy, const nav_masks_t *masks)
{
	double multiplier = 1;
	for (uint32_t i = 0; i < policy->rule_count; ++i)
		if (HasSlot (masks, policy->rules[i].slot)) multiplier *= policy->rules[i].multiplier;
	return multiplier;
}

double NavPolicy_Penalty (const nav_policy_t *policy, const nav_masks_t *masks)
{
	double penalty = 0;
	for (uint32_t i = 0; i < policy->rule_count; ++i)
		if (HasSlot (masks, policy->rules[i].slot)) penalty += policy->rules[i].penalty;
	return penalty;
}

/*
================================================================================

	SCRATCH AND RESULTS

================================================================================
*/

/* A Portal taken in one direction. */
typedef struct
{
	uint32_t portal;
	bool reverse;
	uint32_t entry_area, entry_polygon, exit_area, exit_polygon;
	float entry[3], exit[3]; /* the middles of its spans */
	double cost;
} directed_t;

struct nav_search_s
{
	/* Local search, indexed by polygon within its Area. */
	double *distance, *primary;
	uint32_t *previous, *previous_adjacency;
	int32_t *heap_position;
	uint32_t *heap;
	uint8_t *visited;
	uint32_t local_capacity, heap_count, expanded;
	uint32_t *corridor;
	uint32_t corridor_count, corridor_capacity;
	/* Global search, indexed by node: the start, then each directed Portal. */
	directed_t *directed;
	double *node_distance;
	uint32_t *node_previous;
	uint8_t *node_visited;
	uint32_t directed_capacity, node_capacity;
	/* The funnel's two sides. */
	float (*funnel)[2][3];
	uint32_t funnel_capacity;
};

nav_search_t *NavSearch_Create (void)
{
	return calloc (1, sizeof (nav_search_t));
}

void NavSearch_Destroy (nav_search_t *s)
{
	if (!s) return;
	free (s->distance); free (s->primary); free (s->previous); free (s->previous_adjacency);
	free (s->heap_position); free (s->heap); free (s->visited); free (s->corridor);
	free (s->directed); free (s->node_distance); free (s->node_previous); free (s->node_visited); free (s->funnel);
	free (s);
}

void NavPath_Init (nav_path_t *path)
{
	if (path) memset (path, 0, sizeof (*path));
}

void NavPath_Free (nav_path_t *path)
{
	if (!path) return;
	free (path->segments); free (path->transitions); free (path->polygons); free (path->crossings); free (path->targets);
	memset (path, 0, sizeof (*path));
}

static bool Grow (void **items, uint32_t *capacity, uint32_t wanted, size_t size)
{
	if (wanted <= *capacity) return true;
	uint32_t grown = *capacity ? *capacity : 16;
	while (grown < wanted)
	{
		if (grown > UINT32_MAX / 2) return false;
		grown *= 2;
	}
	void *memory = realloc (*items, (size_t)grown * size);
	if (!memory) return false;
	*items = memory;
	*capacity = grown;
	return true;
}

static bool ReserveLocal (nav_search_t *s, uint32_t count)
{
	if (count <= s->local_capacity) return true;
#define FIELD(name) \
	{ \
		void *memory = realloc (s->name, (size_t)count * sizeof (*s->name)); \
		if (!memory) return false; \
		s->name = memory; \
	}
	FIELD (distance) FIELD (primary) FIELD (previous) FIELD (previous_adjacency) FIELD (heap_position) FIELD (heap) FIELD (visited)
#undef FIELD
	s->local_capacity = count;
	return true;
}

static float Distance (const float a[3], const float b[3])
{
	const float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
	return sqrtf (x * x + y * y + z * z);
}

/*
================================================================================

	LOCAL SEARCH: polygons of one Area

	A node is a polygon and steps run from centroid to centroid. Distances
	inside a polygon are multiplied by its Area's and its own multipliers;
	entering one adds its penalty.

================================================================================
*/

typedef struct
{
	const nav_graph_t *graph;
	const nav_policy_t *policy;
	uint32_t first; /* the Area's first polygon */
	double area_multiplier, base_cost, least_multiplier;
	const float *goal;
} local_t;

static bool Usable (const local_t *l, uint32_t polygon)
{
	return l->graph->polygons[polygon].enabled && NavPolicy_CanTraverse (l->graph, l->policy, NAV_POLYGON, &l->graph->polygons[polygon].masks);
}

static double PolygonMultiplier (const local_t *l, uint32_t polygon)
{
	return l->area_multiplier * NavPolicy_Multiplier (l->policy, &l->graph->polygons[polygon].masks);
}

static double EdgeCost (const local_t *l, const nav_adjacency_t *a)
{
	const nav_polygon_t *from = &l->graph->polygons[a->from], *to = &l->graph->polygons[a->to];
	return (double)Distance (from->centroid, to->centroid) * PolygonMultiplier (l, a->to) + NavPolicy_Penalty (l->policy, &to->masks);
}

static double GoalLeg (const local_t *l, uint32_t polygon)
{
	return (double)Distance (l->graph->polygons[polygon].centroid, l->goal) * PolygonMultiplier (l, polygon);
}

/* Never more than what is left to pay: the straight line at the cheapest
 * rate the policy gives any polygon of the Area. */
static double Heuristic (const local_t *l, uint32_t polygon)
{
	return (double)Distance (l->graph->polygons[polygon].centroid, l->goal) * l->least_multiplier;
}

/* Heap order: least estimated total, then least cost so far, then index. */
static bool Before (const nav_search_t *s, uint32_t a, uint32_t b)
{
	if (s->primary[a] != s->primary[b]) return s->primary[a] < s->primary[b];
	if (s->distance[a] != s->distance[b]) return s->distance[a] < s->distance[b];
	return a < b;
}

static void HeapUp (nav_search_t *s, uint32_t at)
{
	const uint32_t node = s->heap[at];
	while (at)
	{
		const uint32_t parent = (at - 1) / 2;
		if (!Before (s, node, s->heap[parent])) break;
		s->heap[at] = s->heap[parent];
		s->heap_position[s->heap[at]] = (int32_t)at;
		at = parent;
	}
	s->heap[at] = node;
	s->heap_position[node] = (int32_t)at;
}

static void HeapDown (nav_search_t *s, uint32_t at)
{
	const uint32_t node = s->heap[at];
	for (;;)
	{
		uint32_t child = at * 2 + 1;
		if (child >= s->heap_count) break;
		if (child + 1 < s->heap_count && Before (s, s->heap[child + 1], s->heap[child])) ++child;
		if (!Before (s, s->heap[child], node)) break;
		s->heap[at] = s->heap[child];
		s->heap_position[s->heap[at]] = (int32_t)at;
		at = child;
	}
	s->heap[at] = node;
	s->heap_position[node] = (int32_t)at;
}

/* The node's keys were set by the caller and only ever improve. */
static void HeapPush (nav_search_t *s, uint32_t node)
{
	if (s->heap_position[node] < 0)
	{
		s->heap[s->heap_count] = node;
		HeapUp (s, s->heap_count++);
	}
	else HeapUp (s, (uint32_t)s->heap_position[node]);
}

static uint32_t HeapPop (nav_search_t *s)
{
	const uint32_t node = s->heap[0];
	s->heap_position[node] = -1;
	if (--s->heap_count)
	{
		s->heap[0] = s->heap[s->heap_count];
		HeapDown (s, 0);
	}
	return node;
}

/* Among predecessors of equal cost, one is the canonical one, so that equal
 * paths always come out the same. */
static bool CanonicalPredecessor (const nav_search_t *s, const local_t *l, uint32_t predecessor, uint32_t node)
{
	const uint32_t previous = s->previous[node - l->first];
	if (previous == NAV_NONE) return true;
	const double dp = s->distance[predecessor - l->first], dn = s->distance[node - l->first];
	return predecessor < previous && (dp < dn || (dp == dn && predecessor < node));
}

/* A* with re-opening. Leaves distance[], previous[] and previous_adjacency[]
 * for the route's reconstruction. */
static bool SearchForward (nav_search_t *s, const local_t *l, uint32_t count, uint32_t start, uint32_t goal, double start_cost, double *cost)
{
	for (uint32_t i = 0; i < count; ++i)
	{
		s->distance[i] = INFINITY;
		s->previous[i] = s->previous_adjacency[i] = NAV_NONE;
		s->visited[i] = 0;
		s->heap_position[i] = -1;
	}
	s->heap_count = 0;
	s->distance[start - l->first] = start_cost;
	s->primary[start - l->first] = start_cost + Heuristic (l, start);
	HeapPush (s, start - l->first);
	while (s->heap_count)
	{
		const uint32_t local = HeapPop (s), current = local + l->first;
		if (s->visited[local]) continue;
		s->visited[local] = 1;
		++s->expanded;
		/* The estimate never falls by more than a step costs, so the goal
		 * comes off the queue with its final cost. */
		if (current == goal)
		{
			*cost = s->distance[local] + GoalLeg (l, goal);
			return true;
		}
		const nav_polygon_t *polygon = &l->graph->polygons[current];
		for (uint32_t a = polygon->adjacency_first; a < polygon->adjacency_first + polygon->adjacency_count; ++a)
		{
			const nav_adjacency_t *adjacency = &l->graph->adjacencies[a];
			if (!adjacency->enabled || !Usable (l, adjacency->to)) continue;
			const uint32_t next = adjacency->to - l->first;
			const double candidate = s->distance[local] + EdgeCost (l, adjacency);
			const bool better = candidate < s->distance[next];
			const bool tie = !s->visited[next] && candidate == s->distance[next] && CanonicalPredecessor (s, l, current, adjacency->to);
			if (!better && !tie) continue;
			if (better)
			{
				s->distance[next] = candidate;
				s->visited[next] = 0;
			}
			s->previous[next] = current;
			s->previous_adjacency[next] = a;
			if (better || s->heap_position[next] >= 0)
			{
				s->primary[next] = s->distance[next] + Heuristic (l, adjacency->to);
				HeapPush (s, next);
			}
		}
	}
	return false;
}

/* The plain search: no queue, no estimate. Always takes the cheapest
 * unvisited polygon, lowest index first. */
static bool SearchReference (nav_search_t *s, const local_t *l, uint32_t count, uint32_t start, uint32_t goal, double start_cost, double *cost)
{
	for (uint32_t i = 0; i < count; ++i)
	{
		s->distance[i] = INFINITY;
		s->previous[i] = s->previous_adjacency[i] = NAV_NONE;
		s->visited[i] = 0;
	}
	s->distance[start - l->first] = start_cost;
	for (;;)
	{
		uint32_t local = NAV_NONE;
		for (uint32_t i = 0; i < count; ++i)
			if (!s->visited[i] && s->distance[i] < INFINITY && (local == NAV_NONE || s->distance[i] < s->distance[local])) local = i;
		if (local == NAV_NONE) return false;
		s->visited[local] = 1;
		++s->expanded;
		const uint32_t current = local + l->first;
		if (current == goal)
		{
			*cost = s->distance[local] + GoalLeg (l, goal);
			return true;
		}
		const nav_polygon_t *polygon = &l->graph->polygons[current];
		for (uint32_t a = polygon->adjacency_first; a < polygon->adjacency_first + polygon->adjacency_count; ++a)
		{
			const nav_adjacency_t *adjacency = &l->graph->adjacencies[a];
			const uint32_t next = adjacency->to - l->first;
			if (!adjacency->enabled || s->visited[next] || !Usable (l, adjacency->to)) continue;
			const double candidate = s->distance[local] + EdgeCost (l, adjacency);
			if (candidate < s->distance[next] || (candidate == s->distance[next] && current < s->previous[next]))
			{
				s->distance[next] = candidate;
				s->previous[next] = current;
				s->previous_adjacency[next] = a;
			}
		}
	}
}

/* One search inside an Area. The corridor is left in s->corridor. */
static bool Local (nav_search_t *s, const nav_graph_t *g, const nav_policy_t *policy, uint32_t start_polygon, const float start[3], uint32_t goal_polygon,
	const float goal[3], bool reference, double *cost)
{
	const nav_polygon_t *from = &g->polygons[start_polygon];
	const nav_area_t *area = &g->areas[from->area];
	if (g->polygons[goal_polygon].area != from->area || !NavPolicy_CanTraverse (g, policy, NAV_AREA, &area->masks)) return false;
	local_t l = {.graph = g, .policy = policy, .first = area->polygon_first, .goal = goal};
	l.area_multiplier = NavPolicy_Multiplier (policy, &area->masks);
	l.base_cost = NavPolicy_Penalty (policy, &area->masks);
	if (!Usable (&l, start_polygon) || !Usable (&l, goal_polygon)) return false;
	s->expanded = 0;
	s->corridor_count = 0;
	if (start_polygon == goal_polygon)
	{
		if (!Grow ((void **)&s->corridor, &s->corridor_capacity, 1, sizeof (*s->corridor))) return false;
		s->corridor[s->corridor_count++] = start_polygon;
		*cost = l.base_cost + NavPolicy_Penalty (policy, &from->masks) + (double)Distance (start, goal) * PolygonMultiplier (&l, start_polygon);
		return true;
	}
	if (!ReserveLocal (s, area->polygon_count)) return false;
	/* The cheapest rate any polygon the policy accepts can offer, whether it
	 * is enabled just now or not: an estimate that stays true as doors open. */
	l.least_multiplier = INFINITY;
	for (uint32_t p = area->polygon_first; p < area->polygon_first + area->polygon_count; ++p)
		if (NavPolicy_CanTraverse (g, policy, NAV_POLYGON, &g->polygons[p].masks))
		{
			const double multiplier = PolygonMultiplier (&l, p);
			if (multiplier < l.least_multiplier) l.least_multiplier = multiplier;
		}
	if (l.least_multiplier == INFINITY) l.least_multiplier = 0;
	const double start_cost =
		l.base_cost + NavPolicy_Penalty (policy, &from->masks) + (double)Distance (start, from->centroid) * PolygonMultiplier (&l, start_polygon);
	if (!(reference ? SearchReference : SearchForward) (s, &l, area->polygon_count, start_polygon, goal_polygon, start_cost, cost)) return false;
	/* Walk back from the goal, then turn the corridor round. */
	uint32_t length = 1;
	for (uint32_t p = goal_polygon; p != start_polygon; p = s->previous[p - l.first])
	{
		if (s->previous[p - l.first] == NAV_NONE || length > area->polygon_count) return false;
		++length;
	}
	if (!Grow ((void **)&s->corridor, &s->corridor_capacity, length, sizeof (*s->corridor))) return false;
	uint32_t at = length;
	for (uint32_t p = goal_polygon;; p = s->previous[p - l.first])
	{
		s->corridor[--at] = p;
		if (p == start_polygon) break;
	}
	s->corridor_count = length;
	return true;
}

void NavField_Init (nav_field_t *field)
{
	if (field) memset (field, 0, sizeof (*field));
}

void NavField_Free (nav_field_t *field)
{
	if (!field) return;
	free (field->next);
	free (field->cost);
	memset (field, 0, sizeof (*field));
}

/* The search run backwards from the goal with no estimate: every polygon is
 * settled once, cheapest first, and remembers the edge that leads on. A step
 * from p into q costs what the forward search charges for it. */
bool NavSearch_Field (nav_search_t *s, const nav_graph_t *g, const nav_policy_t *policy, uint32_t goal, nav_field_t *field)
{
	if (!s || !g || !g->finished || !policy || !field || goal >= g->polygon_count) return false;
	const nav_area_t *area = &g->areas[g->polygons[goal].area];
	local_t l = {.graph = g, .policy = policy, .first = area->polygon_first};
	if (!NavPolicy_CanTraverse (g, policy, NAV_AREA, &area->masks) || !Usable (&l, goal) || !ReserveLocal (s, area->polygon_count)) return false;
	const uint32_t count = area->polygon_count;
	if (count > field->capacity)
	{
		void *next = realloc (field->next, (size_t)count * sizeof (*field->next));
		if (next) field->next = next;
		void *cost = realloc (field->cost, (size_t)count * sizeof (*field->cost));
		if (cost) field->cost = cost;
		if (!next || !cost) return false;
		field->capacity = count;
	}
	l.area_multiplier = NavPolicy_Multiplier (policy, &area->masks);
	field->area = g->polygons[goal].area;
	field->goal = goal;
	field->count = count;
	for (uint32_t i = 0; i < count; ++i)
	{
		s->distance[i] = s->primary[i] = INFINITY;
		s->visited[i] = 0;
		s->heap_position[i] = -1;
		field->next[i] = NAV_NONE;
	}
	s->heap_count = 0;
	s->expanded = 0;
	s->distance[goal - l.first] = s->primary[goal - l.first] = 0;
	HeapPush (s, goal - l.first);
	while (s->heap_count)
	{
		const uint32_t local = HeapPop (s), current = local + l.first;
		s->visited[local] = 1;
		++s->expanded;
		const nav_polygon_t *polygon = &g->polygons[current];
		/* What it costs to step into this polygon, from any neighbour's side. */
		const double multiplier = PolygonMultiplier (&l, current), penalty = NavPolicy_Penalty (policy, &polygon->masks);
		for (uint32_t a = polygon->adjacency_first; a < polygon->adjacency_first + polygon->adjacency_count; ++a)
		{
			/* Edges come in pairs: this one's twin leads from the neighbour here. */
			const uint32_t neighbour = g->adjacencies[a].to, from = neighbour - l.first;
			if (s->visited[from] || !Usable (&l, neighbour)) continue;
			const nav_polygon_t *other = &g->polygons[neighbour];
			const double candidate = s->distance[local] + (double)Distance (other->centroid, polygon->centroid) * multiplier + penalty;
			if (!(candidate < s->distance[from])) continue;
			uint32_t twin = NAV_NONE;
			for (uint32_t b = other->adjacency_first; b < other->adjacency_first + other->adjacency_count; ++b)
				if (g->adjacencies[b].to == current && g->adjacencies[b].enabled &&
					!memcmp (g->adjacencies[b].span[0], g->adjacencies[a].span[1], sizeof (float[3])) &&
					!memcmp (g->adjacencies[b].span[1], g->adjacencies[a].span[0], sizeof (float[3])))
				{
					twin = b;
					break;
				}
			if (twin == NAV_NONE) continue;
			s->distance[from] = s->primary[from] = candidate;
			field->next[from] = twin;
			HeapPush (s, from);
		}
	}
	for (uint32_t i = 0; i < count; ++i)
		field->cost[i] = s->distance[i];
	return true;
}

bool NavSearch_Local (nav_search_t *s, const nav_graph_t *g, const nav_policy_t *policy, uint32_t start_polygon, const float start[3], uint32_t goal_polygon,
	const float goal[3], bool reference, double *cost)
{
	if (!s || !g || !g->finished || !policy || !start || !goal || !cost || start_polygon >= g->polygon_count || goal_polygon >= g->polygon_count) return false;
	return Local (s, g, policy, start_polygon, start, goal_polygon, goal, reference, cost);
}

const uint32_t *NavSearch_Corridor (const nav_search_t *s, uint32_t *count)
{
	if (count) *count = s ? s->corridor_count : 0;
	return s ? s->corridor : NULL;
}

uint32_t NavSearch_Expanded (const nav_search_t *s)
{
	return s ? s->expanded : 0;
}

/*
================================================================================

	STEERING: the shortest line through a corridor's shared edges

================================================================================
*/

/* Positive when c lies to the left of the line from a to b, seen from above. */
static float Side (const float a[3], const float b[3], const float c[3])
{
	return (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
}

static bool SamePoint (const float a[3], const float b[3])
{
	const float x = a[0] - b[0], y = a[1] - b[1];
	return x * x + y * y < 1e-6f;
}

static bool AddTarget (nav_path_t *path, const float point[3])
{
	if (!Grow ((void **)&path->targets, &path->target_capacity, path->target_count + 1, sizeof (*path->targets))) return false;
	memcpy (path->targets[path->target_count++], point, sizeof (float[3]));
	return true;
}

/* The funnel: an apex and two legs through the crossings ahead. Each crossing
 * narrows a leg; when a leg would cross the other, the corner it turns on
 * becomes a target and the new apex. `sides` holds count gates of
 * (left, right), the first and last being the start and the goal. */
static bool Funnel (nav_path_t *path, const float (*sides)[2][3], uint32_t count)
{
	const float *apex = sides[0][0], *left = apex, *right = apex, *goal = sides[count - 1][0];
	uint32_t left_index = 0, right_index = 0;
	for (uint32_t i = 1; i < count; ++i)
	{
		const float *next_left = sides[i][0], *next_right = sides[i][1];
		/* The right leg swings left, or stays. */
		if (Side (apex, right, next_right) >= 0)
		{
			/* A point on the other leg is no crossing: the funnel closes to a line. */
			if (SamePoint (apex, right) || Side (apex, left, next_right) <= 0)
			{
				right = next_right;
				right_index = i;
			}
			else
			{
				/* It would cross the left leg: turn on the left corner. */
				if (!AddTarget (path, left)) return false;
				apex = right = left;
				i = right_index = left_index;
				continue;
			}
		}
		/* The left leg swings right, or stays. */
		if (Side (apex, left, next_left) <= 0)
		{
			if (SamePoint (apex, left) || Side (apex, right, next_left) >= 0)
			{
				left = next_left;
				left_index = i;
			}
			else
			{
				if (!AddTarget (path, right)) return false;
				apex = left = right;
				i = left_index = right_index;
				continue;
			}
		}
	}
	return AddTarget (path, goal);
}

/* Appends the segment the last local search found to the path. */
static bool AppendSegment (nav_search_t *s, const nav_graph_t *g, nav_path_t *path, const float start[3], const float goal[3], double cost)
{
	const uint32_t count = s->corridor_count;
	if (!count || !Grow ((void **)&path->segments, &path->segment_capacity, path->segment_count + 1, sizeof (*path->segments)) ||
		!Grow ((void **)&path->polygons, &path->polygon_capacity, path->polygon_count + count, sizeof (*path->polygons)) ||
		!Grow ((void **)&path->crossings, &path->crossing_capacity, path->crossing_count + count, sizeof (*path->crossings)) ||
		!Grow ((void **)&s->funnel, &s->funnel_capacity, count + 1, sizeof (*s->funnel)))
		return false;
	nav_segment_t *segment = &path->segments[path->segment_count++];
	segment->area = g->polygons[s->corridor[0]].area;
	segment->cost = cost;
	segment->polygon_first = path->polygon_count;
	segment->polygon_count = count;
	segment->crossing_first = path->crossing_count;
	segment->target_first = path->target_count;
	memcpy (&path->polygons[path->polygon_count], s->corridor, (size_t)count * sizeof (*s->corridor));
	path->polygon_count += count;
	const uint32_t first = g->areas[segment->area].polygon_first;
	for (int side = 0; side < 2; ++side)
	{
		memcpy (s->funnel[0][side], start, sizeof (float[3]));
		memcpy (s->funnel[count][side], goal, sizeof (float[3]));
	}
	for (uint32_t i = 1; i < count; ++i)
	{
		const nav_polygon_t *from = &g->polygons[s->corridor[i - 1]], *to = &g->polygons[s->corridor[i]];
		const nav_adjacency_t *adjacency = &g->adjacencies[s->previous_adjacency[s->corridor[i] - first]];
		/* Which end of the shared edge is on the left, walking across it. */
		const bool swap = Side (from->centroid, to->centroid, adjacency->span[0]) < Side (from->centroid, to->centroid, adjacency->span[1]);
		nav_crossing_t *crossing = &path->crossings[path->crossing_count++];
		memcpy (crossing->left, adjacency->span[swap ? 1 : 0], sizeof (float[3]));
		memcpy (crossing->right, adjacency->span[swap ? 0 : 1], sizeof (float[3]));
		memcpy (s->funnel[i][0], crossing->left, sizeof (float[3]));
		memcpy (s->funnel[i][1], crossing->right, sizeof (float[3]));
	}
	if (!Funnel (path, (const float (*)[2][3])s->funnel, count + 1)) return false;
	segment->target_count = path->target_count - segment->target_first;
	return true;
}

/*
================================================================================

	GLOBAL SEARCH: Areas and Portals

	A node is "having come through this Portal in this direction", plus one
	for the start. The cost between two nodes is a local search between the
	one's exit and the other's entry.

================================================================================
*/

static uint32_t Locate (const nav_graph_t *g, const nav_policy_t *policy, const nav_location_t *location)
{
	if (location->area >= g->area_count || !NavPolicy_CanTraverse (g, policy, NAV_AREA, &g->areas[location->area].masks)) return NAV_NONE;
	const nav_area_t *area = &g->areas[location->area];
	for (uint32_t p = area->polygon_first; p < area->polygon_first + area->polygon_count; ++p)
		if (g->polygons[p].enabled && NavPolicy_CanTraverse (g, policy, NAV_POLYGON, &g->polygons[p].masks) && NavGraph_PointInPolygon (g, p, location->position))
			return p;
	return NAV_NONE;
}

static void Middle (const float span[2][3], float out[3])
{
	for (int k = 0; k < 3; ++k)
		out[k] = (span[0][k] + span[1][k]) * 0.5f;
}

/* Where a node stands: its Area, polygon and point. */
static void NodeLocation (const nav_search_t *s, uint32_t node, uint32_t start_polygon, const float *start, uint32_t *polygon, const float **position)
{
	if (!node)
	{
		*polygon = start_polygon;
		*position = start;
	}
	else
	{
		*polygon = s->directed[node - 1].exit_polygon;
		*position = s->directed[node - 1].exit;
	}
}

nav_status_t NavSearch_FindPath (nav_search_t *s, const nav_graph_t *g, const nav_policy_t *policy, const nav_location_t *start, const nav_location_t *goal,
	nav_path_t *path)
{
	if (path)
	{
		path->segment_count = path->transition_count = path->polygon_count = path->crossing_count = path->target_count = 0;
		path->cost = 0;
		path->status = NAV_PATH_FAILED;
	}
	if (!s || !g || !g->finished || !policy || !start || !goal || !path) return NAV_PATH_FAILED;
	const uint32_t start_polygon = Locate (g, policy, start), goal_polygon = Locate (g, policy, goal);
	if (start_polygon == NAV_NONE || goal_polygon == NAV_NONE) return path->status = NAV_PATH_LOCATION_NOT_FOUND;
	/* The Portals the policy may take, each in the directions it allows. */
	if (g->portal_count > (UINT32_MAX - 1) / 2 || !Grow ((void **)&s->directed, &s->directed_capacity, g->portal_count * 2, sizeof (*s->directed)))
		return NAV_PATH_FAILED;
	uint32_t directed_count = 0;
	for (uint32_t p = 0; p < g->portal_count; ++p)
	{
		const nav_portal_t *portal = &g->portals[p];
		if (!portal->enabled || !NavPolicy_CanTraverse (g, policy, NAV_PORTAL, &portal->masks)) continue;
		for (int reverse = 0; reverse <= (portal->bidirectional ? 1 : 0); ++reverse)
		{
			directed_t *d = &s->directed[directed_count++];
			d->portal = p;
			d->reverse = reverse;
			d->entry_polygon = portal->polygon[reverse];
			d->exit_polygon = portal->polygon[!reverse];
			d->entry_area = g->polygons[d->entry_polygon].area;
			d->exit_area = g->polygons[d->exit_polygon].area;
			Middle (portal->span[reverse], d->entry);
			Middle (portal->span[!reverse], d->exit);
			d->cost = portal->base_cost * NavPolicy_Multiplier (policy, &portal->masks) + NavPolicy_Penalty (policy, &portal->masks);
		}
	}
	const uint32_t nodes = directed_count + 1;
	if (nodes > s->node_capacity)
	{
		void *distance = realloc (s->node_distance, (size_t)nodes * sizeof (*s->node_distance));
		if (distance) s->node_distance = distance;
		void *previous = realloc (s->node_previous, (size_t)nodes * sizeof (*s->node_previous));
		if (previous) s->node_previous = previous;
		void *visited = realloc (s->node_visited, (size_t)nodes * sizeof (*s->node_visited));
		if (visited) s->node_visited = visited;
		if (!distance || !previous || !visited) return NAV_PATH_FAILED;
		s->node_capacity = nodes;
	}
	for (uint32_t i = 0; i < nodes; ++i)
	{
		s->node_distance[i] = INFINITY;
		s->node_previous[i] = NAV_NONE;
		s->node_visited[i] = 0;
	}
	s->node_distance[0] = 0;
	double best = INFINITY;
	uint32_t best_node = NAV_NONE;
	for (;;)
	{
		uint32_t current = NAV_NONE;
		for (uint32_t i = 0; i < nodes; ++i)
			if (!s->node_visited[i] && s->node_distance[i] < INFINITY && (current == NAV_NONE || s->node_distance[i] < s->node_distance[current])) current = i;
		if (current == NAV_NONE || s->node_distance[current] > best) break;
		s->node_visited[current] = 1;
		uint32_t polygon;
		const float *position;
		NodeLocation (s, current, start_polygon, start->position, &polygon, &position);
		const uint32_t area = g->polygons[polygon].area;
		double local;
		if (area == goal->area && Local (s, g, policy, polygon, position, goal_polygon, goal->position, false, &local))
		{
			const double candidate = s->node_distance[current] + local;
			if (candidate < best || (candidate == best && current < best_node))
			{
				best = candidate;
				best_node = current;
			}
		}
		for (uint32_t d = 0; d < directed_count; ++d)
		{
			const directed_t *portal = &s->directed[d];
			if (portal->entry_area != area || s->node_visited[d + 1]) continue;
			if (!Local (s, g, policy, polygon, position, portal->entry_polygon, portal->entry, false, &local)) continue;
			const double candidate = s->node_distance[current] + local + portal->cost;
			if (!isfinite (candidate)) continue;
			if (candidate < s->node_distance[d + 1] || (candidate == s->node_distance[d + 1] && current < s->node_previous[d + 1]))
			{
				s->node_distance[d + 1] = candidate;
				s->node_previous[d + 1] = current;
			}
		}
	}
	if (best_node == NAV_NONE) return path->status = start->area == goal->area ? NAV_PATH_NO_LOCAL_ROUTE : NAV_PATH_NO_GLOBAL_ROUTE;
	/* The chain of nodes from the start, by reversing the links in place. */
	uint32_t chain = NAV_NONE;
	for (uint32_t node = best_node; node != NAV_NONE;)
	{
		const uint32_t before = s->node_previous[node];
		s->node_previous[node] = chain;
		chain = node;
		node = before;
	}
	/* chain is node 0; node_previous now leads forward. Each local route is
	 * found again: the same search gives the same route. */
	for (uint32_t node = chain; node != NAV_NONE; node = s->node_previous[node])
	{
		uint32_t polygon;
		const float *position;
		NodeLocation (s, node, start_polygon, start->position, &polygon, &position);
		const uint32_t next = s->node_previous[node];
		const directed_t *portal = next == NAV_NONE ? NULL : &s->directed[next - 1];
		const float *end = portal ? portal->entry : goal->position;
		double local;
		if (!Local (s, g, policy, polygon, position, portal ? portal->entry_polygon : goal_polygon, end, false, &local) ||
			!AppendSegment (s, g, path, position, end, local))
			return path->status = NAV_PATH_FAILED;
		path->cost += local;
		if (!portal) break;
		if (!Grow ((void **)&path->transitions, &path->transition_capacity, path->transition_count + 1, sizeof (*path->transitions)))
			return path->status = NAV_PATH_FAILED;
		nav_transition_t *transition = &path->transitions[path->transition_count++];
		transition->portal = portal->portal;
		transition->reverse = portal->reverse;
		transition->cost = portal->cost;
		memcpy (transition->entry, portal->entry, sizeof (float[3]));
		memcpy (transition->exit, portal->exit, sizeof (float[3]));
		path->cost += portal->cost;
	}
	return path->status = NAV_PATH_FOUND;
}
