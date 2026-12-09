/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The map editor's rooms as navigation: each world sector (editor_sector.h)
 * an Area, its floor faces the Area's polygons, and each opening between two
 * rooms that an agent can walk through a Portal. The editor's topology is
 * the one an author drew, which is what Areafinder's Areas and Portals are;
 * see docs/navigation.md. No engine dependencies.
 *
 * Props are not Areas, and nothing is cut out of a floor for them: the
 * floors generated from the compiled level (nav_world.h) are where an agent
 * actually stands. These are the rooms and the ways between them.
 */
#ifndef QUIVER_NAV_SECTORS_H
#define QUIVER_NAV_SECTORS_H
#include "editor_sector.h"
#include "nav_graph.h"

typedef struct
{
	float walkable_slope; /* the least upward part of a floor's unit normal */
	float agent_height;	  /* how tall an opening must be to walk through */
	float agent_step;	  /* how far an opening's sill may stand above the floor */
	float tolerance;	  /* how far apart in plan an opening's sill and a floor's edge may lie */
} nav_sector_config_t;

typedef struct
{
	uint32_t rooms, areas, floors, polygons, portals;
	uint32_t openings;		 /* openings between rooms, each counted once */
	uint32_t closed;		 /* openings no Portal was made for: too low, in a floor or ceiling, above the floor, or to a prop */
	uint32_t refused_floors; /* floor faces no polygon could be made of */
} nav_sector_stats_t;

/* For agents the size of Quake's player. */
nav_sector_config_t NavSectors_DefaultConfig (void);
/* Adds the map's rooms to an unfinished graph: one Area for each world
 * sector that has a floor, in sector order, then the Portals between them,
 * two-way and free. The caller finishes the graph, which joins the floor
 * polygons of each room along the edges they share. area_of_sector, when
 * not NULL, has one entry per sector: its Area, or NAV_NONE. config and
 * stats may be NULL. False when the graph is finished or memory ran out. */
bool NavSectors_Build (nav_graph_t *graph, const editor_sector_map_t *map, const nav_sector_config_t *config, uint32_t *area_of_sector,
	nav_sector_stats_t *stats);
#endif
