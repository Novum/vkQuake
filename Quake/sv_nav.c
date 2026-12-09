/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "quakedef.h"
#include "sv_ecs.h"
#include "sv_nav.h"
#include "nav_world.h"
#include "nav_crowd.h"
#include "nav_search.h"
#include "nav_sectors.h"
#include "static_models.h"

/* An agent the size of the player, in the units the floors are built in. */
static cvar_t sv_nav_radius = {"sv_nav_radius", "16", CVAR_NONE};
static cvar_t sv_nav_height = {"sv_nav_height", "56", CVAR_NONE};
static cvar_t sv_nav_step = {"sv_nav_step", "18", CVAR_NONE};

/* How far above or below an origin its floor is looked for. */
#define SV_NAV_REACH 40.0f
/* How far above its floor, or below it, a target may be and still be gone
 * after: the top of a jump is 45 up. */
#define SV_NAV_TARGET_REACH 96.0f
/* Agents further apart in height than this are on different floors, and a
 * push moves an agent no further up or down than this. */
#define SV_NAV_LEVEL 24.0f

/* The component's words, as game code laid them out. */
typedef struct
{
	int	  target;
	float goal[3], speed, reach, lift, radius, state;
} sv_nav_fields_t;

typedef struct
{
	uint32_t slot;
	qboolean moving;
	float	 lift;
	float	 stepped[3]; /* where its step takes it with nobody in the way */
	uint8_t *fields;	 /* its component */
} sv_nav_agent_t;

static struct
{
	nav_world_t	   *world;
	const qmodel_t *model; /* the map the floors are of */
	qboolean		failed; /* building them failed: not tried again for this map */
	uint32_t		agents, moving, waiting, arrived, no_route, off_mesh, aside; /* of the last tick */
	float			overlap;
	uint64_t		ticks;
	double			tick_ms, total_ms, crowd_ms;
	/* The agents of a tick, between their steps and where the crowd lets
	 * them be. */
	nav_crowd_t	   *crowd;
	nav_body_t	   *bodies;
	nav_move_t	   *moves;
	sv_nav_agent_t *listed;
	uint32_t		capacity;
	/* The rooms of a map made in the editor's sectors, and the openings
	 * between them: Areas and Portals over the floors (nav_sectors.h). */
	nav_graph_t		   rooms;
	nav_sector_stats_t rooms_stats;
	qboolean		   have_rooms;
	nav_search_t	  *search;
	nav_cache_t		  *cache;
	nav_path_t		   path;
} sv_nav;

static double SV_Nav_Now (void)
{
	return Sys_DoubleTime () * 1000.0;
}

void SV_Nav_Reset (void)
{
	NavWorld_Destroy (sv_nav.world);
	NavCrowd_Destroy (sv_nav.crowd);
	free (sv_nav.bodies);
	free (sv_nav.moves);
	free (sv_nav.listed);
	NavGraph_Free (&sv_nav.rooms);
	NavSearch_Destroy (sv_nav.search);
	NavCache_Destroy (sv_nav.cache);
	NavPath_Free (&sv_nav.path);
	memset (&sv_nav, 0, sizeof (sv_nav));
}

/* Room for one more agent in the tick's lists. */
static qboolean SV_Nav_Reserve (uint32_t count)
{
	if (count < sv_nav.capacity) return true;
	const uint32_t capacity = sv_nav.capacity ? sv_nav.capacity * 2 : 1024;
	if (capacity <= sv_nav.capacity) return false;
	void *bodies = realloc (sv_nav.bodies, (size_t)capacity * sizeof (*sv_nav.bodies));
	if (bodies) sv_nav.bodies = bodies;
	void *moves = realloc (sv_nav.moves, (size_t)capacity * sizeof (*sv_nav.moves));
	if (moves) sv_nav.moves = moves;
	void *listed = realloc (sv_nav.listed, (size_t)capacity * sizeof (*sv_nav.listed));
	if (listed) sv_nav.listed = listed;
	if (!bodies || !moves || !listed) return false;
	sv_nav.capacity = capacity;
	return true;
}

typedef struct
{
	float (*triangles)[3][3];
	uint32_t count, capacity;
	qboolean failed;
} sv_nav_triangles_t;

static void SV_Nav_AddTriangle (sv_nav_triangles_t *t, const float *a, const float *b, const float *c)
{
	if (t->failed) return;
	if (t->count == t->capacity)
	{
		const uint32_t capacity = t->capacity ? t->capacity * 2 : 4096;
		void *grown = capacity > t->capacity ? realloc (t->triangles, (size_t)capacity * sizeof (*t->triangles)) : NULL;
		if (!grown)
		{
			t->failed = true;
			return;
		}
		t->triangles = grown;
		t->capacity = capacity;
	}
	VectorCopy (a, t->triangles[t->count][0]);
	VectorCopy (b, t->triangles[t->count][1]);
	VectorCopy (c, t->triangles[t->count][2]);
	++t->count;
}

/* A corner of a face, from the edges as the map file has them: the faces'
 * drawn polygons do not exist on a server without a window. */
static const float *SV_Nav_FaceVertex (const qmodel_t *model, const msurface_t *face, int corner)
{
	const int edge = model->surfedges[face->firstedge + corner];
	return model->vertexes[edge >= 0 ? model->edges[edge].v[0] : model->edges[-edge].v[1]].position;
}

/* The rooms of the map, when its source in maps/ is a sector document:
 * the editor saves one beside the map it builds. A map made otherwise has
 * none, and loses nothing by it. */
static void SV_Nav_BuildRooms (void)
{
	char path[MAX_OSPATH];
	if (q_snprintf (path, sizeof (path), "maps/%s.map", sv.name) >= (int)sizeof (path)) return;
	byte *text = COM_LoadFile (path, NULL);
	if (!text) return;
	const size_t length = (size_t)com_filesize;
	if (EditorSector_IsFormat ((const char *)text, length))
	{
		editor_sector_map_t map = {0};
		char				error[256] = "";
		const double		start = SV_Nav_Now ();
		NavGraph_Init (&sv_nav.rooms, 1);
		nav_sector_config_t config = NavSectors_DefaultConfig ();
		config.agent_height = sv_nav_height.value;
		config.agent_step = sv_nav_step.value;
		if (!EditorSector_Parse (&map, (const char *)text, length, error, sizeof (error)))
			Con_Printf ("Navigation: could not read the rooms of %s: %s\n", path, error);
		else if (!NavSectors_Build (&sv_nav.rooms, &map, &config, NULL, &sv_nav.rooms_stats) || !NavGraph_Finish (&sv_nav.rooms, NULL))
			Con_Printf ("Navigation: could not make the rooms of %s\n", path);
		else
		{
			sv_nav.have_rooms = true;
			const nav_sector_stats_t *stats = &sv_nav.rooms_stats;
			Con_Printf ("Navigation: %u rooms made %u Areas of %u polygons, and %u openings %u Portals (%u closed), in %.1f ms\n", stats->rooms, stats->areas,
				stats->polygons, stats->openings, stats->portals, stats->closed, SV_Nav_Now () - start);
		}
		EditorSector_Free (&map);
		if (!sv_nav.have_rooms) NavGraph_Free (&sv_nav.rooms);
	}
	Mem_Free (text);
}

/* The floors of the map the server is running: the world's faces and the
 * collision triangles of its static models. Sky and liquid surfaces are not
 * walked on and do not block. */
static qboolean SV_Nav_Build (void)
{
	const qmodel_t *model = sv.qcvm.worldmodel;
	nav_config_t   config = {.cell_size = 8, .cell_height = 2, .walkable_slope = 0.7f, .one_sided = true};
	config.agent_radius = sv_nav_radius.value;
	config.agent_height = sv_nav_height.value;
	config.agent_step = sv_nav_step.value;
	/* Heights are steps above the map's lowest point, with room below it. */
	config.base_z = floorf (model->mins[2] / 64.0f) * 64.0f - 64.0f;
	SV_Nav_Reset ();
	sv_nav.model = model;
	sv_nav.world = NavWorld_Create (&config);
	if (!sv_nav.world)
	{
		Con_Printf ("Navigation: sv_nav_radius, sv_nav_height or sv_nav_step is out of range (the radius may be 24 at most)\n");
		sv_nav.failed = true;
		return false;
	}
	sv_nav_triangles_t t = {0};
	for (int i = 0; i < model->nummodelsurfaces; ++i)
	{
		const msurface_t *face = &model->surfaces[model->firstmodelsurface + i];
		if ((face->flags & (SURF_DRAWSKY | SURF_DRAWTURB)) || face->numedges < 3) continue;
		/* Wound so that the triangles' fronts are the face's: only a face
		 * that looks up is a floor, and a ceiling is not one from below. */
		const float *first = SV_Nav_FaceVertex (model, face, 0);
		for (int k = 1; k + 1 < face->numedges; ++k)
		{
			const float *second = SV_Nav_FaceVertex (model, face, k), *third = SV_Nav_FaceVertex (model, face, k + 1);
			float		 e1[3], e2[3], normal[3];
			VectorSubtract (second, first, e1);
			VectorSubtract (third, first, e2);
			CrossProduct (e1, e2, normal);
			const float along = DotProduct (normal, face->plane->normal) * ((face->flags & SURF_PLANEBACK) ? -1.0f : 1.0f);
			SV_Nav_AddTriangle (&t, first, along < 0 ? third : second, along < 0 ? second : third);
		}
	}
	const uint32_t faces = t.count;
	const qsm_data_t *statics = model->static_models;
	for (uint32_t i = 0; statics && i < statics->instance_count; ++i)
	{
		const qsm_instance_t *instance = &statics->instances[i];
		if (!(instance->flags & QSM_COLLISION) || instance->first_triangle > statics->triangle_count ||
			instance->triangle_count > statics->triangle_count - instance->first_triangle)
			continue;
		for (uint32_t k = 0; k < instance->triangle_count; ++k)
		{
			/* A model's winding is whatever its maker left: either side of
			 * its triangles is walked on, as the side that is up. */
			const qsm_triangle_t *triangle = &statics->triangles[instance->first_triangle + k];
			const float			 *a = triangle->position[0], *b = triangle->position[1], *c = triangle->position[2];
			const qboolean		  up = (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]) >= 0;
			SV_Nav_AddTriangle (&t, a, up ? b : c, up ? c : b);
		}
	}
	const qboolean built = !t.failed && NavWorld_Build (sv_nav.world, (const float (*)[3][3])t.triangles, t.count, SV_Nav_Now);
	free (t.triangles);
	if (!built)
	{
		Con_Printf ("Navigation: could not build the floors of %s\n", sv.name);
		NavWorld_Destroy (sv_nav.world);
		sv_nav.world = NULL;
		sv_nav.failed = true;
		return false;
	}
	nav_world_stats_t stats;
	NavWorld_Stats (sv_nav.world, &stats);
	Con_Printf ("Navigation: %u triangles (%u of faces, %u of static models) made %u polygons on %u tiles in %.1f ms\n", stats.triangles, faces,
		stats.triangles - faces, stats.polygons, stats.tiles_with_floors, stats.build_ms + stats.graph_ms);
	SV_Nav_BuildRooms ();
	return true;
}

static qboolean SV_Nav_Ready (void)
{
	if (!sv.active || !sv.qcvm.worldmodel) return false;
	if (sv_nav.model != sv.qcvm.worldmodel) SV_Nav_Reset ();
	if (sv_nav.world) return true;
	return !sv_nav.failed && SV_Nav_Build ();
}

/* Puts an entity down with its origin `lift` above a place on a floor. */
static void SV_Nav_Place (edict_t *ent, const float position[3], float lift)
{
	const float z = position[2] + lift;
	if (ent->v.origin[0] == position[0] && ent->v.origin[1] == position[1] && ent->v.origin[2] == z) return;
	ent->v.origin[0] = position[0];
	ent->v.origin[1] = position[1];
	ent->v.origin[2] = z;
	SV_LinkEdict (ent, false);
}

void SV_Nav_Tick (double frametime)
{
	ecs_component_t component;
	if (!qcvm || qcvm != &sv.qcvm || !qcvm->ecs_world || !(frametime > 0) || !SV_ECS_ScriptComponent (SV_NAV_COMPONENT, SV_NAV_LAYOUT, &component)) return;
	/* No agents, no floors: a map that uses none pays for none. */
	uint32_t slot, count, cursor = 0;
	size_t	 stride;
	uint8_t *run = ECS_NextComponentRun (qcvm->ecs_world, 0, (uint32_t)qcvm->num_edicts, component, &slot, &count, &stride);
	if (!run || !SV_Nav_Ready ()) return;
	const double start = Sys_DoubleTime ();
	sv_nav.agents = sv_nav.moving = sv_nav.waiting = sv_nav.arrived = sv_nav.no_route = sv_nav.off_mesh = sv_nav.aside = 0;
	sv_nav.overlap = 0;
	uint32_t listed = 0;
	qboolean crowded = false;
	/* The target of the agent before, and the floor under it: a crowd is
	 * mostly after one thing. */
	int		 sought = 0;
	qboolean found = false;
	float	 under[3] = {0, 0, 0};
	for (; run; run = ECS_NextComponentRun (qcvm->ecs_world, cursor, (uint32_t)qcvm->num_edicts, component, &slot, &count, &stride))
	{
		for (uint32_t i = 0; i < count; ++i, run += stride)
		{
			edict_t *ent = EDICT_NUM (slot + i);
			if (ent->free) continue;
			sv_nav_fields_t agent;
			memcpy (&agent, run, sizeof (agent));
			const qboolean waited = agent.state == SV_NAV_WAITING;
			/* An agent held up behind others is asked where it would go on
			 * one tick in four, each on its own: a crowd that stands costs
			 * little, and whoever is behind a gap takes a moment to see it. */
			if (waited && agent.radius > 0 && isfinite (agent.radius) && ((sv_nav.ticks + slot + i) & 3u) && SV_Nav_Reserve (listed))
			{
				const float at[3] = {ent->v.origin[0], ent->v.origin[1], ent->v.origin[2] - agent.lift};
				sv_nav.bodies[listed] = (nav_body_t){{at[0], at[1], at[2]}, agent.radius, {0, 0}, NAV_BODY_SETTLED | NAV_BODY_ASLEEP};
				sv_nav.listed[listed++] = (sv_nav_agent_t){slot + i, false, agent.lift, {at[0], at[1], at[2]}, run};
				++sv_nav.agents;
				++sv_nav.waiting;
				crowded = true;
				continue;
			}
			/* An entity is held as game code holds it: its offset in the edicts. */
			if (agent.target > 0 && agent.target % qcvm->edict_size == 0 && agent.target / qcvm->edict_size < qcvm->num_edicts)
			{
				if (agent.target != sought)
				{
					sought = agent.target;
					found = false;
					const edict_t *target = PROG_TO_EDICT (agent.target);
					if (!target->free)
					{
						/* The floor under the target's feet, where its origin
						 * is above them. */
						const float feet[3] = {target->v.origin[0], target->v.origin[1], target->v.origin[2] + target->v.mins[2]};
						float		floor_z;
						if (NavWorld_Locate (sv_nav.world, feet, SV_NAV_TARGET_REACH, &floor_z) != NAV_NONE)
						{
							under[0] = feet[0];
							under[1] = feet[1];
							under[2] = floor_z;
							found = true;
						}
					}
				}
				/* A target that is over no floor (in the air, far above one,
				 * or nearer a wall than an agent can stand) is gone after to
				 * where it last was over one. */
				if (found) VectorCopy (under, agent.goal);
			}
			const float from[2] = {ent->v.origin[0], ent->v.origin[1]};
			float		position[3] = {from[0], from[1], ent->v.origin[2] - agent.lift};
			const float distance = agent.speed > 0 ? agent.speed * (float)frametime : 0, reach = agent.reach > 0 ? agent.reach : 0;
			/* Its own lane through openings, the same every tick: the golden
			 * ratio spreads consecutive entities evenly over 0 to 1. */
			const float lane = (float)(((slot + i) * 2654435769u) >> 8) * (1.0f / 16777216.0f);
			const nav_step_t step = NavWorld_Step (sv_nav.world, position, agent.goal, distance, reach, SV_NAV_REACH, lane);
			++sv_nav.agents;
			switch (step)
			{
			case NAV_STEP_MOVING:
				/* It faces the way it means to go, whether or not it gets there. */
				if (position[0] != from[0] || position[1] != from[1]) ent->v.angles[1] = atan2f (position[1] - from[1], position[0] - from[0]) * (float)(180.0 / M_PI);
				agent.state = SV_NAV_MOVING;
				break;
			case NAV_STEP_ARRIVED:
				agent.state = SV_NAV_ARRIVED;
				++sv_nav.arrived;
				break;
			case NAV_STEP_NO_ROUTE:
				agent.state = SV_NAV_NO_ROUTE;
				++sv_nav.no_route;
				break;
			default:
				agent.state = SV_NAV_OFF_MESH;
				++sv_nav.off_mesh;
				break;
			}
			memcpy (run, &agent, sizeof (agent));
			/* An agent on no floor stays where game code left it, and is in
			 * nobody's way. The rest are put down once the crowd has had
			 * its say; without memory for that, where their steps took them. */
			if (agent.state == SV_NAV_OFF_MESH) continue;
			if (!SV_Nav_Reserve (listed))
			{
				sv_nav.moving += step == NAV_STEP_MOVING;
				SV_Nav_Place (ent, position, agent.lift);
				continue;
			}
			nav_body_t *body = &sv_nav.bodies[listed];
			body->position[0] = from[0];
			body->position[1] = from[1];
			body->position[2] = position[2];
			body->radius = agent.radius > 0 && isfinite (agent.radius) ? agent.radius : 0;
			body->step[0] = position[0] - from[0];
			body->step[1] = position[1] - from[1];
			/* Whoever stands, or stood waiting a tick ago, is gone round;
			 * whoever is walking is waited for. */
			body->flags = step != NAV_STEP_MOVING || waited ? NAV_BODY_SETTLED : 0;
			crowded |= body->radius > 0;
			sv_nav.listed[listed++] = (sv_nav_agent_t){slot + i, step == NAV_STEP_MOVING, agent.lift, {position[0], position[1], position[2]}, run};
		}
		cursor = slot + count;
	}
	/* Agents with a radius keep out of each other. */
	const double   crowd_start = Sys_DoubleTime ();
	const qboolean resolved = crowded && (sv_nav.crowd || (sv_nav.crowd = NavCrowd_Create ()) != NULL) &&
							  NavCrowd_Resolve (sv_nav.crowd, sv_nav.bodies, listed, SV_NAV_LEVEL, sv_nav.moves);
	if (resolved) sv_nav.overlap = NavCrowd_Deepest (sv_nav.crowd);
	for (uint32_t i = 0; i < listed; ++i)
	{
		const sv_nav_agent_t *agent = &sv_nav.listed[i];
		float				  position[3] = {agent->stepped[0], agent->stepped[1], agent->stepped[2]};
		qboolean			  held = false;
		if (resolved && (sv_nav.moves[i].flags & NAV_MOVE_CHANGED))
		{
			/* Not where its step took it: from where it stood, as far as
			 * the crowd lets it and the floors have it. */
			const nav_move_t *move = &sv_nav.moves[i];
			const nav_body_t *body = &sv_nav.bodies[i];
			VectorCopy (body->position, position);
			if (move->move[0] != 0 || move->move[1] != 0) NavWorld_Nudge (sv_nav.world, position, move->move, SV_NAV_LEVEL);
			/* Held, by the crowd or by the floors: it got less than a
			 * quarter of the step it meant to make. */
			const float x = position[0] - body->position[0], y = position[1] - body->position[1];
			held = (move->flags & NAV_MOVE_HELD) || x * x + y * y < 0.0625f * (body->step[0] * body->step[0] + body->step[1] * body->step[1]);
			++sv_nav.aside;
		}
		if (agent->moving)
		{
			if (held)
			{
				const float state = SV_NAV_WAITING;
				memcpy (agent->fields + offsetof (sv_nav_fields_t, state), &state, sizeof (state));
				++sv_nav.waiting;
			}
			else
				++sv_nav.moving;
		}
		SV_Nav_Place (EDICT_NUM (agent->slot), position, agent->lift);
	}
	sv_nav.crowd_ms = (Sys_DoubleTime () - crowd_start) * 1000.0;
	sv_nav.tick_ms = (Sys_DoubleTime () - start) * 1000.0;
	sv_nav.total_ms += sv_nav.tick_ms;
	++sv_nav.ticks;
}

static void SV_Nav_Stats_f (void)
{
	if (!sv.active)
	{
		Con_Printf ("Navigation: no server is running\n");
		return;
	}
	if (!sv_nav.world || sv_nav.model != sv.qcvm.worldmodel)
	{
		Con_Printf ("Navigation: no floors built for this map%s; nav_build builds them\n", sv_nav.failed ? " (the last build failed)" : "");
		return;
	}
	nav_world_stats_t stats;
	NavWorld_Stats (sv_nav.world, &stats);
	Con_Printf ("Navigation: %u triangles, %u tiles with floors of %u, %u floors, %u polygons, %u shared edges\n", stats.triangles, stats.tiles_with_floors,
		stats.tiles, stats.floors, stats.polygons, stats.adjacencies / 2);
	Con_Printf ("Navigation: built in %.1f ms, graph in %.2f ms (%u times), %u searches from a goal\n", stats.build_ms, stats.graph_ms, stats.graph_builds,
		stats.field_builds);
	Con_Printf (
		"Navigation: %u agents last tick (%u moving, %u waiting, %u arrived, %u without a route, %u off the floors) in %.3f ms; mean %.3f ms over %llu ticks\n",
		sv_nav.agents, sv_nav.moving, sv_nav.waiting, sv_nav.arrived, sv_nav.no_route, sv_nav.off_mesh, sv_nav.tick_ms,
		sv_nav.ticks ? sv_nav.total_ms / (double)sv_nav.ticks : 0, (unsigned long long)sv_nav.ticks);
	Con_Printf ("Navigation: the crowd changed the step of %u agents last tick, in %.3f ms of that; the deepest any stood in another was %.2f\n", sv_nav.aside,
		sv_nav.crowd_ms, sv_nav.overlap);
	if (sv_nav.have_rooms)
	{
		const nav_sector_stats_t *rooms = &sv_nav.rooms_stats;
		nav_cache_stats_t		  cache;
		NavCache_Stats (sv_nav.cache, &cache);
		Con_Printf ("Navigation: %u rooms, %u Areas, %u polygons, %u Portals through %u of %u openings; Portal-pair cache %llu hits, %llu misses\n",
			rooms->rooms, rooms->areas, rooms->polygons, rooms->portals, rooms->openings - rooms->closed, rooms->openings, (unsigned long long)cache.hits,
			(unsigned long long)cache.misses);
	}
}

/* The room a point stands in, and the polygon of its floor under it. */
static uint32_t SV_Nav_Room (const float point[3])
{
	for (uint32_t area = 0; area < sv_nav.rooms.area_count; ++area)
		if (NavGraph_PolygonAt (&sv_nav.rooms, area, point) != NAV_NONE) return area;
	return NAV_NONE;
}

/* nav_route x y z [x y z]: the way through the rooms from the player's feet,
 * or from the first point, to the last; points stand on floors. */
static void SV_Nav_Route_f (void)
{
	if (!sv.active || !sv.qcvm.worldmodel)
	{
		Con_Printf ("Navigation: no server is running\n");
		return;
	}
	if (Cmd_Argc () != 4 && Cmd_Argc () != 7)
	{
		Con_Printf ("nav_route x y z [x y z]: the way through the rooms from you, or from the first point, to the last\n");
		return;
	}
	if (sv_nav.model != sv.qcvm.worldmodel) SV_Nav_Reset ();
	if (!sv_nav.world && !sv_nav.failed) SV_Nav_Build ();
	if (!sv_nav.have_rooms)
	{
		Con_Printf ("Navigation: %s has no rooms: its source is not a sector document\n", sv.name);
		return;
	}
	nav_location_t from, to;
	const int goal = Cmd_Argc () == 7 ? 4 : 1;
	for (int k = 0; k < 3; ++k)
		to.position[k] = (float)atof (Cmd_Argv (goal + k));
	if (goal == 4)
		for (int k = 0; k < 3; ++k)
			from.position[k] = (float)atof (Cmd_Argv (1 + k));
	else
	{
		const edict_t *player = svs.clients && svs.clients[0].active ? svs.clients[0].edict : NULL;
		if (!player)
		{
			Con_Printf ("Navigation: no player to go from\n");
			return;
		}
		from.position[0] = player->v.origin[0];
		from.position[1] = player->v.origin[1];
		from.position[2] = player->v.origin[2] + player->v.mins[2];
	}
	from.area = SV_Nav_Room (from.position);
	to.area = SV_Nav_Room (to.position);
	if (from.area == NAV_NONE || to.area == NAV_NONE)
	{
		Con_Printf ("Navigation: the %s stands on no room's floor\n", from.area == NAV_NONE ? "start" : "goal");
		return;
	}
	if (!sv_nav.search) sv_nav.search = NavSearch_Create ();
	if (!sv_nav.cache) sv_nav.cache = NavCache_Create (NAV_CACHE_CAPACITY);
	nav_policy_t policy;
	NavPolicy_Init (&policy);
	const double		start = SV_Nav_Now ();
	const nav_status_t	status = sv_nav.search ? NavSearch_FindPathCached (sv_nav.search, &sv_nav.rooms, &policy, sv_nav.cache, &from, &to, &sv_nav.path)
											   : NAV_PATH_FAILED;
	const double		took = SV_Nav_Now () - start;
	static const char *const statuses[] = {"found", "the start or goal is on no floor", "no way inside the room", "no way between the rooms", "failed"};
	if (status != NAV_PATH_FOUND)
	{
		Con_Printf ("Navigation: no route: %s\n", statuses[status]);
		return;
	}
	Con_Printf ("Navigation: through %u rooms at a cost of %.1f, %u places to steer for, in %.3f ms\n", sv_nav.path.segment_count, sv_nav.path.cost,
		sv_nav.path.target_count, took);
	for (uint32_t i = 0; i < sv_nav.path.segment_count; ++i)
	{
		const nav_segment_t *segment = &sv_nav.path.segments[i];
		Con_Printf ("  Area %u: %u polygons, cost %.1f", segment->area, segment->polygon_count, segment->cost);
		if (i < sv_nav.path.transition_count)
		{
			const nav_transition_t *t = &sv_nav.path.transitions[i];
			Con_Printf (", then Portal %u at (%.0f %.0f %.0f)", t->portal, t->entry[0], t->entry[1], t->entry[2]);
		}
		Con_Printf ("\n");
	}
	nav_cache_stats_t cache;
	NavCache_Stats (sv_nav.cache, &cache);
	Con_Printf ("Navigation: the Portal-pair cache has had %llu hits and %llu misses\n", (unsigned long long)cache.hits, (unsigned long long)cache.misses);
}

static void SV_Nav_Build_f (void)
{
	if (!sv.active || !sv.qcvm.worldmodel)
	{
		Con_Printf ("Navigation: no server is running\n");
		return;
	}
	SV_Nav_Build ();
}

void SV_Nav_Init (void)
{
	Cvar_RegisterVariable (&sv_nav_radius);
	Cvar_RegisterVariable (&sv_nav_height);
	Cvar_RegisterVariable (&sv_nav_step);
	Cmd_AddCommand ("nav_stats", SV_Nav_Stats_f);
	Cmd_AddCommand ("nav_build", SV_Nav_Build_f);
	Cmd_AddCommand ("nav_route", SV_Nav_Route_f);
}
