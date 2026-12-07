/* The map of the level: while the scores key (Tab) or +automap is held, the
 * level is drawn in 3D over a black screen, seen from above and behind the
 * player, turning with them and tilting as they look up and down.
 * Everything higher than a little above their head is cut away, so the floor
 * they are on shows with its walls standing round it, and the floors below
 * it show further off and darker; a level built over another does not hide
 * it. Floors are a dark violet and walls red; the edge of a floor one can
 * drop from (a ledge, a lift's top) is yellow, stairs are a run of red
 * lines, and the player a green square with a mark the way they face.
 * Static models whose maker ticked "On the map" in the editor are drawn
 * whole, outlined as the walls are, in a pale grey or the colour the editor
 * gave them: a sign, a logo, a landmark.
 *
 * What is drawn comes from the level's BSP (automap.c sorts its faces), so
 * every map has one. See docs/automap.md. */
#include "quakedef.h"
#include "automap.h"
#include "static_models.h"
#include <float.h>

/* 1: the scores key shows the map as well, but not in deathmatch, where it
 * shows the scores alone; 2: in deathmatch too, under the scores; 0: only
 * +automap shows it. */
static cvar_t scr_automap = {"scr_automap", "1", CVAR_ARCHIVE};
/* How much of the level the screen shows, in world units from top to bottom. */
static cvar_t scr_automap_range = {"scr_automap_range", "1536", CVAR_ARCHIVE};
/* How far above the horizon the level is seen from, in degrees, while the
 * player looks level: 90 is straight down. */
static cvar_t scr_automap_pitch = {"scr_automap_pitch", "50", CVAR_ARCHIVE};
/* 1 tilts the map as the player looks up and down: looking down turns it
 * towards straight down, looking up towards the level seen from the side. */
static cvar_t scr_automap_look = {"scr_automap_look", "1", CVAR_ARCHIVE};
/* 1 turns the map with the player, so that what is ahead of them is up the
 * screen; 0 keeps north up. */
static cvar_t scr_automap_rotate = {"scr_automap_rotate", "1", CVAR_ARCHIVE};
/* Nothing higher than this above the player's feet is drawn. */
static cvar_t scr_automap_cut = {"scr_automap_cut", "96", CVAR_ARCHIVE};
/* How far below the player's feet the level is still drawn, darker the
 * further down. */
static cvar_t scr_automap_depth = {"scr_automap_depth", "768", CVAR_ARCHIVE};

static const byte floor_colour[3] = {60, 60, 120}, solid_colour[3] = {255, 80, 80}, drop_colour[3] = {255, 255, 0},
				  player_colour[3] = {0, 255, 0}, model_colour[3] = {215, 215, 225};
#define WALL_ALPHA	 0.16f /* the walls facing the viewer are seen through */
#define DEPTH_RANGE	 131072.0f
#define LINE_BIAS	 2.0f /* lines are drawn this much nearer than the faces they edge */
#define PLAYER_HALF	 16.0f
#define PLAYER_FEET	 24.0f
#define PLAYER_POINT 28.0f
#define SET3(v, x, y, z) ((v)[0] = (x), (v)[1] = (y), (v)[2] = (z))

static qboolean automap_held;

static void CL_Automap_Down (void)
{
	automap_held = true;
}
static void CL_Automap_Up (void)
{
	automap_held = false;
}

/* A static model on the map: the edges of its mesh, and how high it is. */
typedef struct
{
	automap_mesh_t mesh;
	float		   zmin, zmax;
	byte		   colour[3];
	qboolean	   shown;
} automap_model_t;

/* What the map is made of, for one level: the world's faces, and the faces
 * of every brush model (doors, lifts) one after another, each at a range of
 * its own; and the static models marked to be on it. */
static struct
{
	qmodel_t  *model;
	char	   name[MAX_QPATH];
	int		   numsurfaces;
	automap_t  world, brushes;
	int (*ranges)[4]; /* for each submodel: its first line, lines, first area and areas */
	int		   num_ranges;
	const qsm_data_t *statics;
	automap_model_t	 *models; /* one for each of the statics' instances */
	uint32_t		  num_models;
	qboolean		  failed;
} cache;

/* The corners drawn this frame. */
static draw_corner_t *corners;
static int			  num_corners, max_corners;

void CL_Automap_Clear (void)
{
	Automap_Free (&cache.world);
	Automap_Free (&cache.brushes);
	free (cache.ranges);
	for (uint32_t i = 0; i < cache.num_models; ++i)
		Automap_FreeMesh (&cache.models[i].mesh);
	free (cache.models);
	memset (&cache, 0, sizeof (cache));
}

static int CL_Automap_Solid (void *user, const float point[3])
{
	const mleaf_t *leaf = Mod_PointInLeaf ((float *)point, (qmodel_t *)user);
	return !leaf || leaf->contents == CONTENTS_SOLID || leaf->contents == CONTENTS_SKY;
}

static qboolean CL_Automap_AddSurfaces (automap_t *map, qmodel_t *world, int first, int count, qboolean ask)
{
	static float face[256][3];
	for (int i = first; i < first + count && i < world->numsurfaces; ++i)
	{
		const msurface_t *surf = &world->surfaces[i];
		if (surf->flags & (SURF_DRAWSKY | SURF_DRAWTURB) || surf->numedges < 3 || surf->numedges > 256)
			continue;
		for (int e = 0; e < surf->numedges; ++e)
		{
			const int edge = world->surfedges[surf->firstedge + e];
			const int vertex = edge >= 0 ? (int)world->edges[edge].v[0] : (int)world->edges[-edge].v[1];
			VectorCopy (world->vertexes[vertex].position, face[e]);
		}
		vec3_t normal;
		VectorCopy (surf->plane->normal, normal);
		if (surf->flags & SURF_PLANEBACK)
			VectorScale (normal, -1, normal);
		if (!Automap_AddFace (map, (const float (*)[3])face, surf->numedges, normal, i, ask ? CL_Automap_Solid : NULL, world))
			return false;
	}
	return true;
}

static qboolean CL_Automap_Build (qmodel_t *world)
{
	CL_Automap_Clear ();
	cache.model = world;
	q_strlcpy (cache.name, world->name, sizeof (cache.name));
	cache.numsurfaces = world->numsurfaces;
	if (!CL_Automap_AddSurfaces (&cache.world, world, world->firstmodelsurface, world->nummodelsurfaces, true))
		return false;
	Automap_FindStairs (&cache.world);
	Automap_FindEdges (&cache.world); /* without the memory, the seams show */
	cache.num_ranges = world->numsubmodels;
	cache.ranges = calloc ((size_t)q_max (cache.num_ranges, 1), sizeof (*cache.ranges));
	if (!cache.ranges)
		return false;
	for (int k = 1; k < world->numsubmodels; ++k)
	{
		const dmodel_t *sub = &world->submodels[k];
		cache.ranges[k][0] = cache.brushes.num_lines;
		cache.ranges[k][2] = cache.brushes.num_areas;
		if (!CL_Automap_AddSurfaces (&cache.brushes, world, sub->firstface, sub->numfaces, false))
			return false;
		cache.ranges[k][1] = cache.brushes.num_lines - cache.ranges[k][0];
		cache.ranges[k][3] = cache.brushes.num_areas - cache.ranges[k][2];
	}
	Automap_FindEdges (&cache.brushes);
	/* The marked static models, from the triangles they were compiled with. */
	const qsm_data_t *statics = world->static_models;
	cache.statics = statics;
	if (!statics || !statics->instances || !statics->triangles || !statics->instance_count)
		return true;
	cache.models = calloc (statics->instance_count, sizeof (*cache.models));
	if (!cache.models)
		return false;
	cache.num_models = statics->instance_count;
	for (uint32_t i = 0; i < statics->instance_count; ++i)
	{
		const qsm_instance_t *instance = &statics->instances[i];
		automap_model_t		 *model = &cache.models[i];
		if (!(instance->flags & QSM_AUTOMAP) || (uint64_t)instance->first_triangle + instance->triangle_count > statics->triangle_count ||
			instance->triangle_count > INT_MAX / 3)
			continue;
		const qsm_triangle_t *triangles = &statics->triangles[instance->first_triangle];
		model->zmin = FLT_MAX;
		model->zmax = -FLT_MAX;
		for (uint32_t t = 0; t < instance->triangle_count; ++t)
			for (int v = 0; v < 3; ++v)
			{
				model->zmin = q_min (model->zmin, triangles[t].position[v][2]);
				model->zmax = q_max (model->zmax, triangles[t].position[v][2]);
			}
		for (int k = 0; k < 3; ++k)
			model->colour[k] = (instance->flags & QSM_AUTOMAP_COLOR) ? (byte)(instance->flags >> (QSM_AUTOMAP_COLOR_SHIFT + 16 - 8 * k)) : model_colour[k];
		/* Without the memory for its edges it is not drawn. */
		model->shown = Automap_MeshEdges (&model->mesh, (const float (*)[3][3])triangles, (int)instance->triangle_count);
	}
	return true;
}

static draw_corner_t *CL_Automap_Corners (int count)
{
	if (num_corners + count > max_corners)
	{
		int next = max_corners ? max_corners * 2 : 8192;
		while (next < num_corners + count)
			next *= 2;
		draw_corner_t *grown = realloc (corners, (size_t)next * sizeof (*corners));
		if (!grown)
			return NULL;
		corners = grown;
		max_corners = next;
	}
	draw_corner_t *out = &corners[num_corners];
	num_corners += count;
	return out;
}

static void CL_Automap_Flush (cb_context_t *cbx, int depth)
{
	Draw_Triangles2D (cbx, corners, num_corners, depth);
	num_corners = 0;
}

/* How the level is seen: the player's feet in the middle of the screen. */
typedef struct
{
	vec3_t target, right, up, into;
	float  cx, cy, scale, feet, top, bottom, line;
} view_t;

static void CL_Automap_Project (const view_t *view, const float point[3], float bias, draw_corner_t *out)
{
	vec3_t d;
	VectorSubtract (point, view->target, d);
	out->x = view->cx + DotProduct (d, view->right) * view->scale;
	out->y = view->cy - DotProduct (d, view->up) * view->scale;
	out->depth = 0.5f - (DotProduct (d, view->into) - bias) / (2.0f * DEPTH_RANGE);
}

/* Darker the further below the player's feet. */
static float CL_Automap_Fade (const view_t *view, float z)
{
	if (z >= view->feet)
		return 1.0f;
	return 1.0f - 0.75f * CLAMP (0.0f, (view->feet - z) / q_max (view->feet - view->bottom, 1.0f), 1.0f);
}

static void CL_Automap_Colour (draw_corner_t *c, const byte rgb[3], float fade, float alpha)
{
	for (int k = 0; k < 3; ++k)
		c->rgba[k] = (byte)(rgb[k] * fade);
	c->rgba[3] = (byte)(CLAMP (0.0f, alpha, 1.0f) * 255.0f);
}

/* A line on the screen a few pixels wide, between two points of the level. */
static void CL_Automap_Line (const view_t *view, const float a[3], const float b[3], const byte rgb[3], float fade, float bias)
{
	draw_corner_t ends[2];
	CL_Automap_Project (view, a, bias, &ends[0]);
	CL_Automap_Project (view, b, bias, &ends[1]);
	const float dx = ends[1].x - ends[0].x, dy = ends[1].y - ends[0].y, length = sqrtf (dx * dx + dy * dy);
	if (length < 0.01f)
		return;
	const float nx = -dy / length * view->line * 0.5f, ny = dx / length * view->line * 0.5f;
	draw_corner_t *c = CL_Automap_Corners (6);
	if (!c)
		return;
	const int	 which[6] = {0, 1, 1, 1, 0, 0};
	const float side[6] = {1, 1, -1, -1, -1, 1};
	for (int i = 0; i < 6; ++i)
	{
		c[i] = ends[which[i]];
		c[i].x += nx * side[i];
		c[i].y += ny * side[i];
		CL_Automap_Colour (&c[i], rgb, fade, 1.0f);
	}
}

/* The spans of an edge from a to b: the whole of it when first is -1. */
static void CL_Automap_Edge (const view_t *view, const automap_t *map, const float a[3], const float b[3], int first, int count, const byte rgb[3], float fade)
{
	if (first < 0)
	{
		CL_Automap_Line (view, a, b, rgb, fade, LINE_BIAS);
		return;
	}
	for (int i = 0; i < count; ++i)
	{
		float from[3], to[3];
		for (int k = 0; k < 3; ++k)
		{
			from[k] = a[k] + (b[k] - a[k]) * map->spans[first + i][0];
			to[k] = a[k] + (b[k] - a[k]) * map->spans[first + i][1];
		}
		CL_Automap_Line (view, from, to, rgb, fade, LINE_BIAS);
	}
}

static void CL_Automap_Place (const float point[3], const float origin[3], float yaw_cos, float yaw_sin, float out[3])
{
	out[0] = origin[0] + point[0] * yaw_cos - point[1] * yaw_sin;
	out[1] = origin[1] + point[0] * yaw_sin + point[1] * yaw_cos;
	out[2] = origin[2] + point[2];
}

/* Floors as filled polygons; walls as faint faces when they face the viewer
 * and lines along their bottom and their top, cut where the view is cut.
 * A brush model is drawn where its entity is. */
static void CL_Automap_Floors (const view_t *view, const automap_t *map, int first, int count, const float origin[3], float yaw)
{
	const float c = cosf (yaw), s = sinf (yaw);
	for (int i = first; i < first + count; ++i)
	{
		const automap_area_t *area = &map->areas[i];
		if (area->zmin + origin[2] > view->top || area->zmax + origin[2] < view->bottom)
			continue;
		draw_corner_t *out = CL_Automap_Corners ((area->count - 2) * 3);
		if (!out)
			return;
		const float fade = CL_Automap_Fade (view, area->zmax + origin[2]);
		for (int t = 0; t < area->count - 2; ++t)
		{
			const int fan[3] = {0, t + 1, t + 2};
			for (int j = 0; j < 3; ++j)
			{
				float point[3];
				CL_Automap_Place (map->points[area->first + fan[j]], origin, c, s, point);
				CL_Automap_Project (view, point, 0, &out[t * 3 + j]);
				CL_Automap_Colour (&out[t * 3 + j], floor_colour, fade, 1.0f);
			}
		}
	}
}

static void CL_Automap_Walls (const view_t *view, const automap_t *map, int first, int count, const float origin[3], float yaw, qboolean faces, qboolean brush)
{
	const float c = cosf (yaw), s = sinf (yaw);
	for (int i = first; i < first + count; ++i)
	{
		const automap_line_t *line = &map->lines[i];
		const float			  zmin = line->zmin + origin[2], zmax = line->zmax + origin[2];
		if (zmin >= view->top || zmax < view->bottom)
			continue;
		const qboolean cut = zmax >= view->top;
		const float	   top = q_min (zmax, view->top);
		float		corner[4][3];
		const float flat[4][3] = {{line->a[0], line->a[1], 0}, {line->b[0], line->b[1], 0}, {line->b[0], line->b[1], 0}, {line->a[0], line->a[1], 0}};
		for (int k = 0; k < 4; ++k)
		{
			CL_Automap_Place (flat[k], origin, c, s, corner[k]);
			corner[k][2] = k < 2 ? zmin : top;
		}
		/* Walls are red. Yellow is only the top edge of a drop, where a floor
		 * ends over the floor in front of it, unless the view cuts the wall
		 * lower down. A brush model's top counts, as a lift's does. */
		const qboolean edge = !cut && (brush || line->kind == AUTOMAP_DROP);
		const float	   fade = CL_Automap_Fade (view, top);
		/* The way the wall faces, from a to b turned a quarter clockwise: only
		 * a wall facing the camera has its face drawn. */
		const float	   along[2] = {corner[1][0] - corner[0][0], corner[1][1] - corner[0][1]};
		const qboolean facing = along[1] * view->into[0] - along[0] * view->into[1] < 0;
		if (faces)
		{
			if (!facing || top - zmin < 1.0f)
				continue;
			draw_corner_t *out = CL_Automap_Corners (6);
			if (!out)
				return;
			const int quad[6] = {0, 1, 2, 2, 3, 0};
			for (int j = 0; j < 6; ++j)
			{
				CL_Automap_Project (view, corner[quad[j]], 0, &out[j]);
				CL_Automap_Colour (&out[j], solid_colour, fade, WALL_ALPHA);
			}
			continue;
		}
		/* Where the view cuts the wall its top is drawn whole; otherwise only
		 * the parts of each edge that are edges, not where it meets another
		 * piece of the same wall. */
		CL_Automap_Edge (view, map, corner[0], corner[1], line->bottom_first, line->bottom_count, solid_colour, CL_Automap_Fade (view, zmin));
		if (top - zmin < 1.0f)
			continue;
		/* A wall whose top meets a ceiling has no line there: where a floor is
		 * as thin as nothing, as a sector map's can be, the walls of the room
		 * under it would draw their tops on the floor over them. Nor is the
		 * cut drawn on a wall facing away, whose face is not drawn: it would
		 * hang in the air over the floor in front of it. */
		if (cut && facing)
			CL_Automap_Line (view, corner[3], corner[2], solid_colour, fade, LINE_BIAS);
		else if (edge || line->kind == AUTOMAP_STAIR)
			CL_Automap_Edge (view, map, corner[3], corner[2], line->top_first, line->top_count, edge ? drop_colour : solid_colour, fade);
	}
}

/* Every brush model there is an entity of on this client: doors, lifts. */
static void CL_Automap_Brushes (const view_t *view, int pass)
{
	for (int i = 1; i < cl.num_entities; ++i)
	{
		const entity_t *ent = &cl.entities[i];
		if (!ent->model || ent->model->type != mod_brush || ent->model->name[0] != '*')
			continue;
		const int k = atoi (ent->model->name + 1);
		if (k <= 0 || k >= cache.num_ranges)
			continue;
		const float yaw = DEG2RAD (ent->angles[YAW]);
		if (pass == 0)
			CL_Automap_Floors (view, &cache.brushes, cache.ranges[k][2], cache.ranges[k][3], ent->origin, yaw);
		else
			CL_Automap_Walls (view, &cache.brushes, cache.ranges[k][0], cache.ranges[k][1], ent->origin, yaw, pass == 1, true);
	}
}

static void CL_Automap_Player (const view_t *view, const float origin[3], float yaw)
{
	const float f[2] = {cosf (yaw), sinf (yaw)};
	float		square[4][3];
	const float corner[4][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
	for (int k = 0; k < 4; ++k)
	{
		square[k][0] = origin[0] + corner[k][0] * PLAYER_HALF;
		square[k][1] = origin[1] + corner[k][1] * PLAYER_HALF;
		square[k][2] = view->feet;
	}
	for (int k = 0; k < 4; ++k)
		CL_Automap_Line (view, square[k], square[(k + 1) % 4], player_colour, 1.0f, 0);
	const float middle[3] = {origin[0], origin[1], view->feet}, ahead[3] = {origin[0] + f[0] * PLAYER_POINT, origin[1] + f[1] * PLAYER_POINT, view->feet};
	CL_Automap_Line (view, middle, ahead, player_colour, 1.0f, 0);
	/* The dot in the middle. */
	draw_corner_t centre;
	CL_Automap_Project (view, middle, 0, &centre);
	const float	   half = view->line * 1.5f;
	draw_corner_t *out = CL_Automap_Corners (6);
	if (!out)
		return;
	const float dot[6][2] = {{-1, -1}, {1, -1}, {1, 1}, {1, 1}, {-1, 1}, {-1, -1}};
	for (int j = 0; j < 6; ++j)
	{
		out[j] = centre;
		out[j].x += dot[j][0] * half;
		out[j].y += dot[j][1] * half;
		CL_Automap_Colour (&out[j], player_colour, 1.0f, 1.0f);
	}
}

/* The static models marked to be on the map, in the level's own place, as
 * the walls are drawn: the sides facing the viewer faintly (pass 1), and
 * lines (pass 2) along the mesh's border, its sharp creases and, from
 * here, its silhouette. One is drawn whole while its foot is under the cut,
 * so a model the cut passes through keeps its shape. */
static void CL_Automap_Models (const view_t *view, int pass)
{
	const qsm_data_t *statics = cache.statics;
	for (uint32_t i = 0; i < cache.num_models; ++i)
	{
		const automap_model_t *model = &cache.models[i];
		if (!model->shown || model->zmin >= view->top || model->zmax < view->bottom)
			continue;
		const automap_mesh_t *mesh = &model->mesh;
		const float			  fade = CL_Automap_Fade (view, model->zmax);
		if (pass == 1)
		{
			const qsm_triangle_t *triangles = &statics->triangles[statics->instances[i].first_triangle];
			for (int t = 0; t < mesh->num_faces; ++t)
			{
				if (DotProduct (mesh->normals[t], view->into) >= 0)
					continue;
				draw_corner_t *out = CL_Automap_Corners (3);
				if (!out)
					return;
				for (int v = 0; v < 3; ++v)
				{
					CL_Automap_Project (view, triangles[t].position[v], 0, &out[v]);
					CL_Automap_Colour (&out[v], model->colour, fade, WALL_ALPHA);
				}
			}
			continue;
		}
		for (int e = 0; e < mesh->num_edges; ++e)
		{
			const automap_edge_t *edge = &mesh->edges[e];
			if (!edge->sharp && (DotProduct (mesh->normals[edge->faces[0]], view->into) < 0) ==
									(DotProduct (mesh->normals[edge->faces[1]], view->into) < 0))
				continue;
			CL_Automap_Line (view, edge->a, edge->b, model->colour, fade, LINE_BIAS);
		}
	}
}

qboolean CL_Automap_Showing (void)
{
	extern qboolean sb_showscores;
	if (cls.state != ca_connected || cls.signon != SIGNONS || !cl.worldmodel || cl.intermission)
		return false;
	if (automap_held)
		return true;
	return sb_showscores && scr_automap.value > 0 && (cl.gametype != GAME_DEATHMATCH || scr_automap.value >= 2);
}

void CL_Automap_Draw (cb_context_t *cbx)
{
	qmodel_t *world = cl.worldmodel;
	if (!world || world->type != mod_brush)
		return;
	if (cache.model != world || cache.numsurfaces != world->numsurfaces || strcmp (cache.name, world->name) || cache.statics != world->static_models)
		cache.failed = !CL_Automap_Build (world);
	if (cache.failed)
		return;

	const entity_t *player = (cl.viewentity > 0 && cl.viewentity < cl.num_entities) ? &cl.entities[cl.viewentity] : NULL;
	vec3_t			origin;
	VectorCopy (player ? player->origin : r_refdef.vieworg, origin);
	const float yaw = DEG2RAD (cl.viewangles[YAW]);
	const float view_yaw = scr_automap_rotate.value ? yaw : DEG2RAD (90.0f);
	/* Quake's pitch is positive looking down. */
	const float look = scr_automap_look.value ? cl.viewangles[PITCH] : 0.0f;
	const float pitch = DEG2RAD (CLAMP (5.0f, scr_automap_pitch.value + look, 90.0f));
	const vec3_t forward = {cosf (view_yaw), sinf (view_yaw), 0};

	view_t view;
	view.feet = origin[2] - PLAYER_FEET;
	view.top = view.feet + scr_automap_cut.value;
	view.bottom = view.feet - q_max (scr_automap_depth.value, 1.0f);
	SET3 (view.target, origin[0], origin[1], view.feet);
	SET3 (view.right, forward[1], -forward[0], 0);
	SET3 (view.into, forward[0] * cosf (pitch), forward[1] * cosf (pitch), -sinf (pitch));
	SET3 (view.up, forward[0] * sinf (pitch), forward[1] * sinf (pitch), cosf (pitch));
	view.cx = glwidth * 0.5f;
	view.cy = glheight * 0.5f;
	view.scale = glheight / q_max (scr_automap_range.value, 64.0f);
	view.line = q_max (1.0f, floorf (glheight / 720.0f + 0.5f));

	const vec3_t still = {0, 0, 0};
	GL_SetCanvas (cbx, CANVAS_DEFAULT);
	Draw_FillRGBA (cbx, 0, 0, glwidth, glheight, 0, 0, 0, 1);
	Draw_EditorClearDepth (cbx);
	num_corners = 0;
	CL_Automap_Floors (&view, &cache.world, 0, cache.world.num_areas, still, 0);
	CL_Automap_Brushes (&view, 0);
	CL_Automap_Flush (cbx, DRAW_DEPTH_WRITE);
	CL_Automap_Walls (&view, &cache.world, 0, cache.world.num_lines, still, 0, true, false);
	CL_Automap_Brushes (&view, 1);
	CL_Automap_Models (&view, 1);
	CL_Automap_Flush (cbx, DRAW_DEPTH_TEST);
	CL_Automap_Walls (&view, &cache.world, 0, cache.world.num_lines, still, 0, false, false);
	CL_Automap_Brushes (&view, 2);
	CL_Automap_Models (&view, 2);
	CL_Automap_Flush (cbx, DRAW_DEPTH_TEST);
	CL_Automap_Player (&view, origin, yaw);
	CL_Automap_Flush (cbx, DRAW_DEPTH_NONE);
}

void CL_Automap_Init (void)
{
	Cvar_RegisterVariable (&scr_automap);
	Cvar_RegisterVariable (&scr_automap_range);
	Cvar_RegisterVariable (&scr_automap_pitch);
	Cvar_RegisterVariable (&scr_automap_look);
	Cvar_RegisterVariable (&scr_automap_rotate);
	Cvar_RegisterVariable (&scr_automap_cut);
	Cvar_RegisterVariable (&scr_automap_depth);
	Cmd_AddCommand ("+automap", CL_Automap_Down);
	Cmd_AddCommand ("-automap", CL_Automap_Up);
}
