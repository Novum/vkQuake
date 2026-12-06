/* Walkable floors of one square tile of the world, generated from triangles.
 * No engine dependencies.
 *
 * A tile is NAV_TILE_SIDE x NAV_TILE_SIDE columns of cell_size world units. A
 * build rasterizes triangles into solid spans per column, keeps the tops an
 * agent can stand on, links each floor to the floors it can step onto in the
 * four neighbouring columns, and removes what lies within the agent's radius
 * of an edge. Heights are whole steps of cell_height above base_z, so a tile
 * is small integers throughout.
 *
 * Geometry that moves but is not walked on never needs a rebuild: its
 * footprint is stamped into the tile's blocked mask (NavTile_Stamp).
 */
#ifndef QUIVER_NAV_TILE_H
#define QUIVER_NAV_TILE_H
#include <stdbool.h>
#include <stdint.h>

#define NAV_TILE_SIDE 32
/* Columns built around a tile so that its edge floors know their neighbours
 * and erosion sees what lies just outside. Bounds the agent radius. */
#define NAV_TILE_APRON 4
#define NAV_NO_LINK 0xffu

typedef struct
{
	float cell_size;	  /* world units per column, x and y */
	float cell_height;	  /* world units per height step */
	float base_z;		  /* world height of step 0 */
	float agent_height;	  /* free height a floor needs above it */
	float agent_step;	  /* tallest step between linked floors */
	float agent_radius;	  /* floors nearer than this to an edge are removed */
	float walkable_slope; /* least z of the unit normal of a walkable triangle */
	/* A triangle is walked on only from its front, the side it is wound
	 * counter-clockwise seen from: the underside of a ceiling is no floor.
	 * Otherwise from either side, for triangles whose winding says nothing. */
	bool one_sided;
} nav_config_t;

/* True for a configuration a tile can be built with. */
bool NavConfig_Valid (const nav_config_t *config);

enum
{
	NAV_EAST = 0, /* +x */
	NAV_NORTH = 1, /* +y */
	NAV_WEST = 2,
	NAV_SOUTH = 3
};

typedef struct
{
	uint16_t z;		   /* height step of the surface */
	uint16_t clearance; /* free height steps above it, 0xffff when open */
	/* Per direction, which floor of the neighbouring column this one steps
	 * onto: its index within that column, or NAV_NO_LINK. A link out of the
	 * tile indexes the floors of the neighbouring tile's edge column, and is
	 * only as good as that tile's build of the same geometry. */
	uint8_t link[4];
} nav_floor_t;

typedef struct
{
	uint16_t first; /* into floors */
	uint16_t count;
} nav_column_t;

typedef struct
{
	int32_t x, y; /* tile coordinates: the tile spans [x, x + 1) * NAV_TILE_SIDE * cell_size */
	nav_column_t columns[NAV_TILE_SIDE * NAV_TILE_SIDE]; /* row-major: y * NAV_TILE_SIDE + x */
	nav_floor_t *floors; /* bottom-up within a column */
	uint32_t floor_count, floor_capacity;
	/* One bit per floor: something stamped stands on it. */
	uint64_t *blocked;
	uint32_t blocked_words;
	uint32_t revision; /* changes with every build and every stamp that changed a bit */
} nav_tile_t;

void NavTile_Init (nav_tile_t *tile);
void NavTile_Free (nav_tile_t *tile);
static inline bool NavTile_Blocked (const nav_tile_t *tile, uint32_t floor)
{
	return (tile->blocked[floor >> 6] >> (floor & 63u)) & 1u;
}
/* The floor of a column nearest to a height step, or -1. */
int NavTile_FloorAt (const nav_tile_t *tile, int cell_x, int cell_y, int z, int tolerance);
/* World height of a floor. */
float NavTile_FloorHeight (const nav_config_t *config, const nav_floor_t *floor);

/* Clears every stamp. */
void NavTile_ClearStamps (nav_tile_t *tile);
/* Blocks the floors a world-space box stands in: those under its footprint,
 * grown by the agent radius, whose standing space (floor to agent height)
 * meets the box's height range. Returns the number of floors newly blocked. */
uint32_t NavTile_Stamp (nav_tile_t *tile, const nav_config_t *config, const float mins[3], const float maxs[3]);

/* Scratch memory of builds, reused from one to the next: a warmed builder
 * allocates nothing. One builder serves one thread. */
typedef struct nav_tile_builder_s nav_tile_builder_t;
nav_tile_builder_t *NavTileBuilder_Create (void);
void NavTileBuilder_Destroy (nav_tile_builder_t *builder);
/* World-space box holding everything a build of this tile reads, apron
 * included; z is unbounded. For gathering triangles. */
void NavTile_Bounds (const nav_config_t *config, int32_t tile_x, int32_t tile_y, float mins[2], float maxs[2]);
bool NavTileBuilder_Begin (nav_tile_builder_t *builder, const nav_config_t *config, int32_t tile_x, int32_t tile_y);
/* A triangle is walkable by its slope, and with one_sided only if its front
 * is up, and solid always. */
void NavTileBuilder_Triangle (nav_tile_builder_t *builder, const float a[3], const float b[3], const float c[3]);
/* Replaces the tile's floors and clears its stamps. False when memory ran out
 * or a column holds more floors than a link can name; the tile is unchanged. */
bool NavTileBuilder_Finish (nav_tile_builder_t *builder, nav_tile_t *tile);
#endif
