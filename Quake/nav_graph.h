/* Compiled navigation data: Areas, their convex walkable polygons, the edges
 * polygons share, and Portals between Areas. A port of Areafinder's bake to
 * plain C, with z up and one world space. No engine dependencies.
 *
 * Areas and Portals are the world's topology; polygons and their adjacency
 * solve movement inside one Area. Everything is flat arrays addressed by
 * index, and index order is the tie-break of every search, so the same build
 * gives the same paths.
 *
 * Meaning is separate from behaviour: an Area, polygon or Portal carries a
 * mask of semantic bits (what it is) and a mask of required capabilities
 * (what crossing it takes). A traversal policy (nav_search.h) decides which
 * of them an agent may use and what they cost it.
 */
#ifndef QUIVER_NAV_GRAPH_H
#define QUIVER_NAV_GRAPH_H
#include <stdbool.h>
#include <stdint.h>

/* 64-bit words in one mask: room for 256 semantic bits. */
#define NAV_MAX_WORDS 4
#define NAV_MAX_POLYGON_VERTICES 16
#define NAV_NONE 0xffffffffu

typedef struct
{
	uint64_t semantics[NAV_MAX_WORDS];
	uint64_t capabilities[NAV_MAX_WORDS]; /* an agent must have all of these */
} nav_masks_t;

typedef struct
{
	uint32_t polygon_first, polygon_count;
	nav_masks_t masks;
	float mins[3], maxs[3];
	bool joined_by_hand; /* NavGraph_Connect was used: its geometry is not searched for shared edges */
	/* Counts the changes made to the Area since the graph was finished: what
	 * the Portal-pair cache (nav_search.h) checks its entries against. */
	uint32_t revision;
} nav_area_t;

typedef struct
{
	uint32_t area;
	uint32_t vertex_first, vertex_count; /* counter-clockwise seen from above; edge k runs from vertex k to k + 1 */
	uint32_t adjacency_first, adjacency_count;
	nav_masks_t masks;
	float centroid[3];
	float normal[3]; /* unit, z > 0 */
	bool enabled;
} nav_polygon_t;

/* One direction of a shared edge, inside one Area. */
typedef struct
{
	uint32_t from, to;
	float span[2][3]; /* the part of the edge both polygons have */
	bool enabled;
} nav_adjacency_t;

/* A way from one Area into another: from a span on an edge of a polygon to a
 * span on an edge of a polygon elsewhere. The two spans usually coincide;
 * where they do not, the Portal is a teleporter. */
typedef struct
{
	uint32_t polygon[2];  /* source, destination */
	float span[2][2][3];  /* [side][end] */
	bool bidirectional, enabled;
	nav_masks_t masks;
	double base_cost; /* finite, not negative */
} nav_portal_t;

typedef struct
{
	float position;		/* how far apart two edges may lie and still be one */
	float height;		/* the same, vertically */
	float min_overlap;	/* the least length two edges must share */
	float angle_cosine; /* how parallel they must be */
} nav_tolerances_t;

typedef struct
{
	nav_area_t *areas;
	nav_polygon_t *polygons;
	float (*vertices)[3];
	nav_adjacency_t *adjacencies;
	nav_portal_t *portals;
	uint32_t area_count, polygon_count, vertex_count, adjacency_count, portal_count;
	uint32_t area_capacity, polygon_capacity, vertex_capacity, adjacency_capacity, portal_capacity;
	uint32_t word_count;	   /* words of a mask in use, 0 to NAV_MAX_WORDS */
	uint32_t largest_area;	   /* most polygons in one Area */
	nav_tolerances_t tolerances;
	bool finished;
	/* Different for every graph NavGraph_Finish makes, even one finished
	 * again at the same address after a rebuild: a cache made for one graph
	 * knows it is shown another. 0 until finished. */
	uint64_t generation;
} nav_graph_t;

/* Tolerances for worlds in Quake units. */
nav_tolerances_t NavGraph_DefaultTolerances (void);
void NavGraph_Init (nav_graph_t *graph, uint32_t word_count);
void NavGraph_Free (nav_graph_t *graph);

/* Building. Polygons belong to the Area added last. masks may be NULL. Each
 * returns the new index, or NAV_NONE when the input is refused or memory ran
 * out. */
uint32_t NavGraph_AddArea (nav_graph_t *graph, const nav_masks_t *masks);
/* A planar convex polygon of 3 to NAV_MAX_POLYGON_VERTICES corners, in either
 * winding; it is stored counter-clockwise. Refused when it is not convex, has
 * no area, or stands steeper than vertical. */
uint32_t NavGraph_AddPolygon (nav_graph_t *graph, const float (*vertices)[3], uint32_t count, const nav_masks_t *masks);
/* Joins two polygons of one Area along a span, in both directions, whatever
 * their geometry. For generated surfaces, which know their neighbours: an
 * Area joined this way gets no other adjacency. */
bool NavGraph_Connect (nav_graph_t *graph, uint32_t first, uint32_t second, const float span_start[3], const float span_end[3]);
/* The polygons must lie in different Areas. */
uint32_t NavGraph_AddPortal (nav_graph_t *graph, uint32_t source_polygon, const float source_span[2][3], uint32_t destination_polygon,
	const float destination_span[2][3], bool bidirectional, double base_cost, const nav_masks_t *masks);
/* Finds the edges the polygons of each Area share (in Areas not joined by
 * hand), orders the adjacency, and makes the graph searchable. tolerances may
 * be NULL for the defaults. */
bool NavGraph_Finish (nav_graph_t *graph, const nav_tolerances_t *tolerances);

/* Changes to a finished graph: a door shut, a floor fallen. Each counts as a
 * change to the Area it lies in (an adjacency's is its polygons'), so that
 * Portal-pair caches forget what they knew of that Area and nothing else. A
 * Portal lies between Areas and costs nothing inside either, so opening or
 * shutting one forgets nothing. Setting a flag to what it already is is no
 * change. False for an index out of range or an unfinished graph. */
bool NavGraph_SetPolygonEnabled (nav_graph_t *graph, uint32_t polygon, bool enabled);
bool NavGraph_SetAdjacencyEnabled (nav_graph_t *graph, uint32_t adjacency, bool enabled);
bool NavGraph_SetPortalEnabled (nav_graph_t *graph, uint32_t portal, bool enabled);
/* For changes made by writing the graph's arrays directly (an Area's or a
 * polygon's masks, a flag): counts one change to the Area, or to every Area
 * for NAV_NONE. Without it a cache keeps paths the change made wrong. */
void NavGraph_Changed (nav_graph_t *graph, uint32_t area);

/* The polygon of an Area that holds a point, lowest index first, or NAV_NONE.
 * Disabled polygons are not considered. */
uint32_t NavGraph_PolygonAt (const nav_graph_t *graph, uint32_t area, const float point[3]);
bool NavGraph_PointInPolygon (const nav_graph_t *graph, uint32_t polygon, const float point[3]);
#endif
