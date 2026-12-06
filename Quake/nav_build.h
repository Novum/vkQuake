/* From generated tile floors (nav_tile.h) to polygons of a graph
 * (nav_graph.h). No engine dependencies.
 *
 * Floors of equal height that link to each other are merged into rectangles,
 * greedily: east as far as they go, then north while the whole row follows.
 * A rectangle is a polygon; rectangles whose floors link are joined along the
 * stretch of edge they share. Blocked floors (NavTile_Stamp) belong to no
 * polygon.
 */
#ifndef QUIVER_NAV_BUILD_H
#define QUIVER_NAV_BUILD_H
#include "nav_graph.h"
#include "nav_tile.h"

/* Adds the tile's polygons to the Area added last and joins them to each
 * other. floor_polygon gets, for each of the tile's floors, the polygon it
 * became part of or NAV_NONE; it must hold tile->floor_count entries. masks
 * may be NULL. */
bool NavBuild_AddTile (nav_graph_t *graph, const nav_config_t *config, const nav_tile_t *tile, uint32_t *floor_polygon, const nav_masks_t *masks);
/* Joins the polygons of two neighbouring tiles of one Area across their
 * shared edge: `other` must lie directly east or north of `tile`. A link that
 * finds no floor of matching height on the other side is ignored. */
bool NavBuild_JoinTiles (nav_graph_t *graph, const nav_config_t *config, const nav_tile_t *tile, const uint32_t *floor_polygon, const nav_tile_t *other,
	const uint32_t *other_polygon);
#endif
