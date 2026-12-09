/* Paths over a nav_graph_t: which Areas and Portals to go through, which
 * polygons to cross inside each Area, and where to steer. A port of
 * Areafinder's traversal policy and searches; see nav_graph.h. No engine
 * dependencies.
 *
 * A path is guidance. It moves nothing: what follows it decides how.
 */
#ifndef QUIVER_NAV_SEARCH_H
#define QUIVER_NAV_SEARCH_H
#include "nav_graph.h"

#define NAV_MAX_RULES 32

enum
{
	NAV_AREA = 0,
	NAV_POLYGON = 1,
	NAV_PORTAL = 2
};

/* What one agent may cross and what it costs it. A cleared policy crosses
 * everything that asks no capability, at its plain length. */
typedef struct
{
	uint64_t capabilities[NAV_MAX_WORDS];
	/* Per element kind: the semantic bits an element must all have, of which
	 * it must have at least one, and of which it may have none. */
	struct
	{
		uint64_t required_all[NAV_MAX_WORDS], required_any[NAV_MAX_WORDS], forbidden_any[NAV_MAX_WORDS];
	} predicate[3];
	/* For elements with the semantic bit `slot`: distances inside them are
	 * multiplied, and entering them adds the penalty. */
	struct
	{
		uint32_t slot;
		double multiplier, penalty;
	} rules[NAV_MAX_RULES];
	uint32_t rule_count;
} nav_policy_t;

void NavPolicy_Init (nav_policy_t *policy);
/* False for a negative or non-finite value, a slot out of range, or a full table. */
bool NavPolicy_AddRule (nav_policy_t *policy, uint32_t slot, double multiplier, double penalty);
bool NavPolicy_CanTraverse (const nav_graph_t *graph, const nav_policy_t *policy, int kind, const nav_masks_t *masks);
double NavPolicy_Multiplier (const nav_policy_t *policy, const nav_masks_t *masks);
double NavPolicy_Penalty (const nav_policy_t *policy, const nav_masks_t *masks);

typedef enum
{
	NAV_PATH_FOUND,
	NAV_PATH_LOCATION_NOT_FOUND, /* the start or the goal stands on nothing the policy may use */
	NAV_PATH_NO_LOCAL_ROUTE,	 /* same Area, no way through its polygons */
	NAV_PATH_NO_GLOBAL_ROUTE,	 /* no chain of Portals leads there */
	NAV_PATH_FAILED				 /* bad arguments or no memory */
} nav_status_t;

typedef struct
{
	uint32_t area;
	float position[3];
} nav_location_t;

typedef struct
{
	float left[3], right[3]; /* as seen walking the path */
} nav_crossing_t;

/* The part of a path inside one Area. */
typedef struct
{
	uint32_t area;
	double cost;
	uint32_t polygon_first, polygon_count; /* the corridor, in order */
	uint32_t crossing_first;			   /* polygon_count - 1 shared edges between them */
	uint32_t target_first, target_count;   /* where to steer, in order; the last is the segment's end */
} nav_segment_t;

/* The step from one segment to the next. */
typedef struct
{
	uint32_t portal;
	bool reverse; /* through a two-way Portal from its destination side */
	double cost;
	float entry[3], exit[3];
} nav_transition_t;

typedef struct
{
	nav_status_t status;
	double cost; /* the segments' and the transitions' together */
	nav_segment_t *segments;
	nav_transition_t *transitions; /* segment_count - 1 */
	uint32_t *polygons;
	nav_crossing_t *crossings;
	float (*targets)[3];
	uint32_t segment_count, transition_count, polygon_count, crossing_count, target_count;
	uint32_t segment_capacity, transition_capacity, polygon_capacity, crossing_capacity, target_capacity;
} nav_path_t;

void NavPath_Init (nav_path_t *path);
void NavPath_Free (nav_path_t *path);

/* Scratch memory of searches, reused from one to the next: a warmed search
 * allocates nothing. One serves one thread. */
typedef struct nav_search_s nav_search_t;
nav_search_t *NavSearch_Create (void);
void NavSearch_Destroy (nav_search_t *search);

/* Fills `path`, replacing what it held. The graph must be finished. */
nav_status_t NavSearch_FindPath (nav_search_t *search, const nav_graph_t *graph, const nav_policy_t *policy, const nav_location_t *start,
	const nav_location_t *goal, nav_path_t *path);

/* Areafinder's Portal-pair cache. The search between Areas needs, for each
 * Portal it comes through, the way across the Area to each Portal it may
 * leave by; without a cache every search finds them all again. A cache
 * keeps them: per Area, keyed by the Portal side come in by, the Portal side
 * gone out by and the policy, the exact cost and the corridor, or that there
 * is no way. Ways from a start or to a goal are not kept: those points are
 * the request's own.
 *
 * An entry holds while its Area is unchanged. A change counted by
 * NavGraph_SetPolygonEnabled, NavGraph_SetAdjacencyEnabled or
 * NavGraph_Changed forgets that Area's entries and no other's; a graph
 * finished anew (a rebuild) forgets everything. Policies are told apart by
 * what they hold, not where they are, so a policy changed in place is a new
 * one, and one changed back finds its entries again.
 *
 * Each Area keeps at most `capacity` entries, and when full forgets the one
 * used longest ago. A cache of capacity 0 keeps nothing. With or without a
 * cache, a search returns the same path, to the bit. One cache serves one
 * graph at a time and one thread. */
#define NAV_CACHE_CAPACITY 256
typedef struct nav_cache_s nav_cache_t;

typedef struct
{
	uint64_t hits, misses, stores, evictions;
	uint64_t forgotten; /* Areas whose entries a change made it forget, and whole graphs */
} nav_cache_stats_t;

nav_cache_t *NavCache_Create (uint32_t capacity);
void NavCache_Destroy (nav_cache_t *cache);
void NavCache_Clear (nav_cache_t *cache);
void NavCache_Stats (const nav_cache_t *cache, nav_cache_stats_t *stats);
/* Entries kept for an Area of the graph just now: 0 for a graph the cache
 * does not serve. */
uint32_t NavCache_Count (const nav_cache_t *cache, const nav_graph_t *graph, uint32_t area);

/* NavSearch_FindPath with a cache, which may be NULL for none. */
nav_status_t NavSearch_FindPathCached (nav_search_t *search, const nav_graph_t *graph, const nav_policy_t *policy, nav_cache_t *cache,
	const nav_location_t *start, const nav_location_t *goal, nav_path_t *path);

/* The search inside one Area alone, between two of its polygons. With
 * `reference` it is the plain exhaustive search the fast one must agree with.
 * False when there is no route. */
bool NavSearch_Local (nav_search_t *search, const nav_graph_t *graph, const nav_policy_t *policy, uint32_t start_polygon, const float start[3],
	uint32_t goal_polygon, const float goal[3], bool reference, double *cost);
/* Many agents, one goal: the way from every polygon of an Area to one of its
 * polygons, found once. next[p] is the adjacency to leave polygon p by (an
 * index into the graph's adjacencies), NAV_NONE for the goal polygon and for
 * polygons with no way there; cost[p] is what the rest of the way costs from
 * p's centroid, infinite where there is none. Both are indexed by polygon
 * within the Area. */
typedef struct
{
	uint32_t area, goal; /* goal: the polygon, as the graph numbers it */
	uint32_t *next;
	double *cost;
	uint32_t count, capacity;
} nav_field_t;

void NavField_Init (nav_field_t *field);
void NavField_Free (nav_field_t *field);
/* False when the goal polygon is not one the policy may use, or no memory. */
bool NavSearch_Field (nav_search_t *search, const nav_graph_t *graph, const nav_policy_t *policy, uint32_t goal_polygon, nav_field_t *field);

/* The corridor the last successful NavSearch_Local found. */
const uint32_t *NavSearch_Corridor (const nav_search_t *search, uint32_t *count);
/* Polygons the last local search took off its queue: how much work it was. */
uint32_t NavSearch_Expanded (const nav_search_t *search);
#endif
