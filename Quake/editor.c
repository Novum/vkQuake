/* Source-map editing session and asynchronous playtest builds. */
#include "quakedef.h"
#include "editor.h"
#include "editor_map.h"
#include "editor_sector.h"
#include "editor_sector_portal.h"
#include "editor_process.h"
#include "editor_tools.h"
#include "editor_ui.h"
#include "editor_controls.h"
#include "editor_model_preview.h"
#include "editor_material_assets.h"
#include "texture_names.h"
#include "static_models_engine.h"
#include "editor_node_ui.h"
#include "editor_node_inspector.h"
#include "editor_node_fields.h"
#include "editor_node_template.h"
#include "editor_script.h"
#include "sv_node_source.h"
#include <ctype.h>
#include <limits.h>
#include <math.h>
#include <sys/stat.h>
#include <time.h>

#define EDITOR_HISTORY 32
#define EDITOR_MAX_SOURCE (32u * 1024u * 1024u)
static cvar_t editor_qbsp = {"editor_qbsp", "", CVAR_ARCHIVE};
/* Print how long each compiler stage took, for working out where a playtest
 * spends its time. */
static cvar_t editor_playtest_times = {"editor_playtest_times", "0", 0};
static double editor_stage_start;
static cvar_t editor_texture = {"editor_texture", "stone1", CVAR_ARCHIVE};
/* Pixels per interface unit; 0 picks a scale from the window height. */
static cvar_t editor_ui_scale = {"editor_ui_scale", "0", CVAR_ARCHIVE};
/* Maps opened or saved most recently, newest first, separated by ';'. */
#define EDITOR_RECENT_MAPS 4
static cvar_t editor_recent = {"editor_recent", "", CVAR_ARCHIVE};
typedef enum { EDITOR_BUILD_QBSP, EDITOR_BUILD_VIS, EDITOR_BUILD_LIGHT, EDITOR_BUILD_SCRIPT } editor_build_stage_t;
typedef struct { int count, source_face; vec3_t *vertices; size_t *vertex_indices; } editor_face_geometry_t;
typedef struct
{
	int count, vertex_count;
	editor_face_geometry_t *faces;
	size_t *vertex_indices;
	vec3_t mins, maxs;
	qboolean has_bounds;
} editor_brush_geometry_t;
typedef struct
{
	char path[EDITOR_MAP_MODEL_PATH_MAX];
	vec3_t mins,maxs;
	qboolean valid;
} editor_model_bounds_t;
static struct
{
	editor_map_t map, undo[EDITOR_HISTORY], redo[EDITOR_HISTORY];
	editor_sector_map_t sectors, sector_undo[EDITOR_HISTORY], sector_redo[EDITOR_HISTORY];
	/* selected and selected_point are the primary item of the selection set;
	 * Editor_ReconcileSelection keeps the set in step with them. */
	int nundo, nredo, selected, selected_point;
	editor_selection_t selection;
	/* What was selected in each state of a sector document, so that undo and
	 * redo bring the selection back with it. */
	editor_selection_t selection_undo[EDITOR_HISTORY], selection_redo[EDITOR_HISTORY];
	int nsector_undo, nsector_redo;
	qboolean initialized, has_map, dirty, playtesting, sector_mode;
	uint64_t revision, compiled_revision, building_revision;
	uint64_t compiled_model_stamp; /* the placement model files the last build was made from */
	char name[80], status[256], source_path[MAX_OSPATH], bsp_path[MAX_OSPATH], build_name[80];
	char script_path[256], script_package[MAX_OSPATH], script_snapshot[MAX_OSPATH];
	editor_process_t *process;
	editor_process_t *play_process;
	editor_build_stage_t build_stage;
	editor_brush_geometry_t *geometry;
	int geometry_count;
	editor_model_bounds_t *model_bounds;
	size_t model_bounds_count;
	unsigned build_serial;
	byte *static_model_lump;
	size_t static_model_lump_bytes;
	/* The full names of the textures a build was given stand-ins for, to
	 * attach to the compiled map once the compiler has finished. */
	uint8_t *texture_name_lump;
	size_t texture_name_lump_bytes;
	/* How much of its material's light each stand-in of a lit face gives. */
	uint8_t *texture_emission_lump;
	size_t texture_emission_lump_bytes;
	/* World-space edge pairs kept hard for smooth world normals. */
	uint8_t *sharp_edge_lump;
	size_t sharp_edge_lump_bytes;
	char texture_wad_path[MAX_OSPATH]; /* the build's own WAD of image materials, wanted only until the compiler has read it */
} editor = {.selected = -1, .selected_point = -1};

static void Editor_RebuildGeometry (void);
static void Editor_RebuildModelBounds (void)
{
	const editor_map_t *map=editor.sector_mode?&editor.sectors.entities:&editor.map;
	editor_model_bounds_t *next=NULL;size_t count=0;
	if(map->num_entities && map->num_entities<=SIZE_MAX/sizeof(*next)) next=calloc(map->num_entities,sizeof(*next));
	if(!next && map->num_entities)return;
	for(size_t i=1;i<map->num_entities;++i)
	{
		editor_map_model_t value;if(!EditorMap_GetModel(map,i,&value))continue;
		qboolean found=false;for(size_t j=0;j<count;++j)if(!strcmp(next[j].path,value.model)){found=true;break;}
		if(found)continue;
		editor_model_bounds_t *bounds=&next[count++];q_strlcpy(bounds->path,value.model,sizeof(bounds->path));
		/* This runs only on document edits/builds. Mod_ForName reuses loaded
		 * assets; refreshing the numeric bounds also honors explicit reloads. */
		qmodel_t *model=Mod_ForName(value.model,false);
		if(!model || model->type!=mod_alias)continue;
		bounds->valid=true;
		for(unsigned a=0;a<3;++a)
		{
			if(!isfinite(model->mins[a]) || !isfinite(model->maxs[a]) || model->mins[a]>model->maxs[a])bounds->valid=false;
			bounds->mins[a]=model->mins[a];bounds->maxs[a]=model->maxs[a];
		}
	}
	free(editor.model_bounds);editor.model_bounds=next;editor.model_bounds_count=count;
}
static void Editor_FreeGeometry (void)
{
	for (int i = 0; i < editor.geometry_count; ++i)
	{
		for (int f = 0; f < editor.geometry[i].count; ++f)
		{
			free (editor.geometry[i].faces[f].vertices);
			free (editor.geometry[i].faces[f].vertex_indices);
		}
		free (editor.geometry[i].faces);
		free (editor.geometry[i].vertex_indices);
	}
	free (editor.geometry);
	editor.geometry = NULL;
	editor.geometry_count = 0;
}

static void Editor_Status (const char *message)
{
	q_strlcpy (editor.status, message, sizeof (editor.status));
	Con_Printf ("Editor: %s\n", editor.status);
}
static qboolean Editor_ValidName (const char *name)
{
	if (!name || !*name || strlen (name) >= sizeof (editor.name)) return false;
	for (const unsigned char *p = (const unsigned char *)name; *p; ++p)
		if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '_' || *p == '-'))
			return false;
	return true;
}
static qboolean Editor_MapPath (const char *name, const char *extension, char path[MAX_OSPATH])
{
	int len = q_snprintf (path, MAX_OSPATH, "%s/maps/%s.%s", com_gamedir, name, extension);
	return len >= 0 && len < MAX_OSPATH;
}
static void Editor_FreeHistory (editor_map_t *history, int *count)
{
	while (*count) EditorMap_Free (&history[--*count]);
}
static void Editor_PushHistory (editor_map_t *history, int *count, editor_map_t *map)
{
	if (*count == EDITOR_HISTORY)
	{
		EditorMap_Free (&history[0]);
		memmove (&history[0], &history[1], (EDITOR_HISTORY - 1) * sizeof (*history));
		--*count;
	}
	history[(*count)++] = *map;
	memset (map, 0, sizeof (*map));
}
static void Editor_FreeSectorHistory (editor_sector_map_t *history, int *count)
{
	while (*count) EditorSector_Free (&history[--*count]);
}
static void Editor_PushSectorHistory (editor_sector_map_t *history, int *count, editor_sector_map_t *map)
{
	if (*count == EDITOR_HISTORY)
	{
		EditorSector_Free (&history[0]);
		memmove (&history[0], &history[1], (EDITOR_HISTORY - 1) * sizeof (*history));
		--*count;
	}
	history[(*count)++] = *map;
	memset (map, 0, sizeof (*map));
}
static void Editor_ReconcileSelection (void);
static void Editor_ApplyPrimary (void);
static void Editor_ScriptOpen (void);
static void Editor_ScriptRefresh (void);
/* Called before the matching Editor_PushSectorHistory, with its count. */
static void Editor_PushSelectionHistory (editor_selection_t *history, int count)
{
	Editor_ReconcileSelection ();
	if (count == EDITOR_HISTORY) { memmove (&history[0], &history[1], (EDITOR_HISTORY - 1) * sizeof (*history)); --count; }
	history[count] = editor.selection;
}
static void Editor_CommitSector (editor_sector_map_t *next)
{
	Editor_FreeSectorHistory (editor.sector_redo, &editor.nsector_redo);
	Editor_PushSelectionHistory (editor.selection_undo, editor.nsector_undo);
	Editor_PushSectorHistory (editor.sector_undo, &editor.nsector_undo, &editor.sectors);
	EditorNodeUI_HistoryMapStep ();
	editor.sectors = *next; memset (next, 0, sizeof (*next));
	editor.dirty = true;
	++editor.revision;
	Editor_RebuildGeometry ();
}
static qboolean Editor_CloneSector (editor_sector_map_t *copy)
{
	memset (copy, 0, sizeof (*copy));
	if (EditorSector_Clone (copy, &editor.sectors)) return true;
	Editor_Status ("Unable to copy sector map for editing");
	return false;
}
static void Editor_Commit (editor_map_t *next)
{
	Editor_FreeHistory (editor.redo, &editor.nredo);
	Editor_PushHistory (editor.undo, &editor.nundo, &editor.map);
	EditorNodeUI_HistoryMapStep ();
	editor.map = *next; memset (next, 0, sizeof (*next));
	editor.dirty = true;
	++editor.revision;
	Editor_RebuildGeometry ();
}
static qboolean Editor_Clone (editor_map_t *copy)
{
	memset (copy, 0, sizeof (*copy));
	if (EditorMap_Clone (copy, &editor.map)) return true;
	Editor_Status ("Unable to copy map for editing (out of memory)");
	return false;
}
static void Editor_UndoRedo (qboolean redo)
{
	/* Node moves and the map's changes are one history, in the order made. */
	editor_node_id_t node = EDITOR_NODE_NONE;
	const editor_history_kind_t kind = EditorNodeUI_HistoryPop (redo, &node);
	if (kind == EDITOR_HISTORY_NONE) { Editor_Status (redo ? "Nothing to redo" : "Nothing to undo"); return; }
	if (kind == EDITOR_HISTORY_NODE)
	{
		EditorNodeInspector_Select (node);
		Editor_Status (redo ? "Redid node change" : "Undid node change");
		return;
	}
	if (editor.sector_mode)
	{
		editor_sector_map_t *from = redo ? editor.sector_redo : editor.sector_undo, *to = redo ? editor.sector_undo : editor.sector_redo;
		int *nfrom = redo ? &editor.nsector_redo : &editor.nsector_undo, *nto = redo ? &editor.nsector_undo : &editor.nsector_redo;
		if (!*nfrom) { Editor_Status (redo ? "Nothing to redo" : "Nothing to undo"); return; }
		Editor_PushSelectionHistory (redo ? editor.selection_undo : editor.selection_redo, *nto);
		Editor_PushSectorHistory (to, nto, &editor.sectors);
		editor.sectors = from[--*nfrom]; memset (&from[*nfrom], 0, sizeof (*from));
		editor.dirty = true; ++editor.revision;
		Editor_RebuildGeometry ();
		/* Select what was selected when the document was last in this state. */
		editor.selection = (redo ? editor.selection_redo : editor.selection_undo)[*nfrom];
		Editor_ApplyPrimary (); Editor_ReconcileSelection ();
		Editor_ScriptRefresh ();
		Editor_Status (redo ? "Redid change" : "Undid change");
		return;
	}
	editor_map_t *from = redo ? editor.redo : editor.undo, *to = redo ? editor.undo : editor.redo;
	int *nfrom = redo ? &editor.nredo : &editor.nundo, *nto = redo ? &editor.nundo : &editor.nredo;
	if (!*nfrom) { Editor_Status (redo ? "Nothing to redo" : "Nothing to undo"); return; }
	Editor_PushHistory (to, nto, &editor.map);
	editor.map = from[--*nfrom]; memset (&from[*nfrom], 0, sizeof (*from));
	editor.selected = editor.selected_point = -1; editor.dirty = true; ++editor.revision;
	Editor_RebuildGeometry ();
	Editor_ScriptRefresh ();
	Editor_Status (redo ? "Redid change" : "Undid change");
}
static editor_map_brush_t *Editor_Brush (editor_map_t *map, int index, size_t *entity_out, size_t *brush_out)
{
	if (index < 0) return NULL;
	for (size_t e = 0; e < map->num_entities; ++e)
	{
		if ((size_t)index < map->entities[e].num_brushes)
		{
			if (entity_out) *entity_out = e;
			if (brush_out) *brush_out = (size_t)index;
			return &map->entities[e].brushes[index];
		}
		index -= (int)map->entities[e].num_brushes;
	}
	return NULL;
}
static int Editor_BrushCount (void *ctx)
{
	if (editor.sector_mode) return editor.sectors.num_sectors > INT_MAX ? INT_MAX : (int)editor.sectors.num_sectors;
	(void)ctx; size_t n = 0;
	for (size_t i = 0; i < editor.map.num_entities; ++i)
	{
		if (editor.map.entities[i].num_brushes > INT_MAX - n) return INT_MAX;
		n += editor.map.entities[i].num_brushes;
	}
	return (int)n;
}
/* Construct once on the main thread after each document change. The GUI task
 * reads this immutable snapshot until the frame has joined. */
static void Editor_RebuildGeometry (void)
{
	Editor_FreeGeometry ();
	Editor_RebuildModelBounds ();
	int count = Editor_BrushCount (NULL);
	if (!count) return;
	editor.geometry = calloc ((size_t)count, sizeof (*editor.geometry));
	if (!editor.geometry) return;
	editor.geometry_count = count;
	for (int i = 0; i < count; ++i)
	{
		if (editor.sector_mode)
		{
			const editor_sector_t *sector = &editor.sectors.sectors[i];
			editor_brush_geometry_t *geometry = &editor.geometry[i];
			bool *seen = calloc (editor.sectors.num_vertices, sizeof (*seen));
			if (seen)
			{
				size_t vertex_count = 0;
				for (size_t f = 0; f < sector->num_faces; ++f)
					for (size_t v = 0; v < sector->faces[f].num_vertices; ++v)
					{
						size_t index = sector->faces[f].vertices[v];
						if (index < editor.sectors.num_vertices && !seen[index]) { seen[index] = true; ++vertex_count; }
					}
				if (vertex_count <= INT_MAX && vertex_count <= SIZE_MAX / sizeof (*geometry->vertex_indices))
					geometry->vertex_indices = malloc (vertex_count * sizeof (*geometry->vertex_indices));
				if (geometry->vertex_indices)
				{
					memset (seen, 0, editor.sectors.num_vertices * sizeof (*seen));
					for (size_t f = 0; f < sector->num_faces; ++f)
						for (size_t v = 0; v < sector->faces[f].num_vertices; ++v)
						{
							size_t index = sector->faces[f].vertices[v];
							if (index >= editor.sectors.num_vertices || seen[index]) continue;
							seen[index] = true;
							geometry->vertex_indices[geometry->vertex_count++] = index;
							for (int axis = 0; axis < 3; ++axis)
							{
								float value = (float)editor.sectors.vertices[index].position[axis];
								if (!geometry->has_bounds || value < geometry->mins[axis]) geometry->mins[axis] = value;
								if (!geometry->has_bounds || value > geometry->maxs[axis]) geometry->maxs[axis] = value;
							}
							geometry->has_bounds = true;
						}
				}
				free (seen);
			}
			size_t total = 0;
			for (size_t f = 0; f < sector->num_faces; ++f)
			{
				size_t n = EditorSector_TriangulateFace (&editor.sectors, (size_t)i, f, NULL, 0);
				if (n > INT_MAX - total) { total = 0; break; }
				total += n;
			}
			if (!total) continue;
			geometry->faces = calloc (total, sizeof (*geometry->faces));
			if (!geometry->faces) continue;
			for (size_t f = 0; f < sector->num_faces; ++f)
			{
				size_t n = EditorSector_TriangulateFace (&editor.sectors, (size_t)i, f, NULL, 0);
				if (!n || n > SIZE_MAX / sizeof (size_t[3])) continue;
				size_t (*triangles)[3] = malloc (n * sizeof (*triangles));
				if (!triangles) continue;
				if (EditorSector_TriangulateFace (&editor.sectors, (size_t)i, f, triangles, n) == n)
					for (size_t t = 0; t < n; ++t)
					{
						editor_face_geometry_t *face = &geometry->faces[geometry->count];
						face->vertices = malloc (3 * sizeof (*face->vertices));
						face->vertex_indices = malloc (3 * sizeof (*face->vertex_indices));
						if (!face->vertices || !face->vertex_indices)
						{ free (face->vertices); free (face->vertex_indices); face->vertices = NULL; face->vertex_indices = NULL; break; }
						face->count = 3; face->source_face = (int)f;
						for (int v = 0; v < 3; ++v)
						{
							face->vertex_indices[v] = triangles[t][v];
							for (int axis = 0; axis < 3; ++axis)
								face->vertices[v][axis] = (float)editor.sectors.vertices[triangles[t][v]].position[axis];
						}
						++geometry->count;
					}
				free (triangles);
			}
			continue;
		}
		const editor_map_brush_t *brush = Editor_Brush (&editor.map, i, NULL, NULL);
		if (!brush || brush->num_faces > 64) continue;
		editor_brush_geometry_t *geometry = &editor.geometry[i];
		geometry->faces = calloc (brush->num_faces, sizeof (*geometry->faces));
		if (!geometry->faces) continue;
		geometry->count = (int)brush->num_faces;
		for (int f = 0; f < geometry->count; ++f)
		{
			double points[64][3];
			size_t n = EditorMap_BrushFaceVertices (brush, (size_t)f, points, 64);
			if (!n) continue;
			editor_face_geometry_t *face = &geometry->faces[f];
			face->vertices = malloc (n * sizeof (*face->vertices));
			if (!face->vertices) continue;
			face->count = (int)n;
			face->source_face = f;
			for (int v = 0; v < face->count; ++v)
				for (int axis = 0; axis < 3; ++axis) face->vertices[v][axis] = (float)points[v][axis];
		}
	}
}
static int Editor_FaceCount (void *ctx, int index)
{
	(void)ctx;
	return index >= 0 && index < editor.geometry_count ? editor.geometry[index].count : 0;
}
static int Editor_FaceVertices (void *ctx, int index, int face, vec3_t *vertices, int capacity)
{
	(void)ctx;
	if (index < 0 || index >= editor.geometry_count || face < 0 || face >= editor.geometry[index].count || !vertices) return 0;
	const editor_face_geometry_t *geometry = &editor.geometry[index].faces[face];
	if (!geometry->count || capacity < geometry->count) return 0;
	memcpy (vertices, geometry->vertices, (size_t)geometry->count * sizeof (*vertices));
	return geometry->count;
}
static qboolean Editor_Bounds (void *ctx, int index, vec3_t mins, vec3_t maxs)
{
	if (editor.sector_mode)
	{
		if (index < 0 || (size_t)index >= editor.sectors.num_sectors) return false;
		if (index < editor.geometry_count && editor.geometry[index].has_bounds)
		{
			VectorCopy (editor.geometry[index].mins, mins); VectorCopy (editor.geometry[index].maxs, maxs);
			return true;
		}
		const editor_sector_t *sector = &editor.sectors.sectors[index];
		qboolean any = false;
		for (size_t f = 0; f < sector->num_faces; ++f)
			for (size_t v = 0; v < sector->faces[f].num_vertices; ++v)
			{
				size_t index_v = sector->faces[f].vertices[v];
				if (index_v >= editor.sectors.num_vertices) return false;
				for (int axis = 0; axis < 3; ++axis)
				{
					float value = (float)editor.sectors.vertices[index_v].position[axis];
					if (!isfinite (value)) return false;
					if (!any || value < mins[axis]) mins[axis] = value;
					if (!any || value > maxs[axis]) maxs[axis] = value;
				}
				any = true;
			}
		return any;
	}
	(void)ctx; editor_map_brush_t *brush = Editor_Brush (&editor.map, index, NULL, NULL);
	double a[3], b[3];
	if (!brush || !EditorMap_BrushBounds (brush, a, b)) return false;
	for (int i = 0; i < 3; ++i) { mins[i] = (float)a[i]; maxs[i] = (float)b[i]; }
	return true;
}
static int Editor_Selected (void *ctx) { (void)ctx; return editor.selected; }
static void Editor_Select (void *ctx, int index)
{
	(void)ctx; editor.selected = index; editor.selected_point = -1;
	/* Selecting one volume replaces whatever was selected. */
	EditorSelection_Clear (&editor.selection);
	if (index >= 0) EditorSelection_Add (&editor.selection, (editor_item_t){EDITOR_ITEM_VOLUME, index});
}
static qboolean Editor_AddBox (void *ctx, const vec3_t mins, const vec3_t maxs)
{
	if (editor.sector_mode)
	{
		editor_sector_map_t next; double a[3], b[3]; size_t index; char error[256] = "";
		for (int i = 0; i < 3; ++i) { a[i] = mins[i]; b[i] = maxs[i]; }
		if (!Editor_CloneSector (&next)) return false;
		if (!EditorSector_AddBox (&next, a, b, editor_texture.string, &index, error, sizeof (error)))
		{
			EditorSector_Free (&next); Editor_Status (*error ? error : "Could not create sector"); return false;
		}
		Editor_CommitSector (&next); editor.selected = (int)index; editor.selected_point = -1; Editor_Status ("Sector created"); return true;
	}
	(void)ctx; editor_map_t next; double a[3], b[3];
	for (int i = 0; i < 3; ++i) { a[i] = mins[i]; b[i] = maxs[i]; }
	if (!Editor_Clone (&next)) return false;
	if (!next.num_entities || !EditorMap_AddBox (&next, 0, a, b, editor_texture.string, NULL))
	{
		EditorMap_Free (&next); Editor_Status ("Could not create brush; check editor_texture and dimensions"); return false;
	}
	Editor_Commit (&next); editor.selected = (int)editor.map.entities[0].num_brushes - 1; editor.selected_point = -1;
	Editor_Status ("Brush created"); return true;
}
static qboolean Editor_CreateProp (void *ctx, const vec3_t mins, const vec3_t maxs, int type)
{
	(void)ctx;
	if (!editor.sector_mode || type < EDITOR_SECTOR_PROP_STATIC || type > EDITOR_SECTOR_PROP_MOVABLE) return false;
	editor_sector_map_t next; double a[3], b[3]; size_t index; char error[256] = "";
	for (int i = 0; i < 3; ++i) { a[i] = mins[i]; b[i] = maxs[i]; }
	if (!Editor_CloneSector (&next)) return false;
	if (!EditorSector_AddBoxOfType (&next, a, b, editor_texture.string, (editor_sector_prop_type_t)type, &index, error, sizeof (error)))
	{ EditorSector_Free (&next); Editor_Status (*error ? error : "Could not create prop"); return false; }
	Editor_CommitSector (&next); editor.selected = (int)index; editor.selected_point = -1; Editor_Status ("Sector prop created"); return true;
}
static editor_map_t *Editor_PointMap (void)
{
	if (!editor.has_map) return NULL;
	return editor.sector_mode ? &editor.sectors.entities : &editor.map;
}
/* Script paths are relative to the active project. Avoid absolute paths,
 * traversal and command separators before handing a path to build tools. */
static qboolean Editor_ValidScriptPath (const char *path)
{
	if (!path || strlen (path) >= 256) return false;
	if (!*path) return true;
	if (*path == '/' || strstr (path, "..") || strstr (path, "//")) return false;
	for (const unsigned char *p = (const unsigned char *)path; *p; ++p)
		if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
			(*p >= '0' && *p <= '9') || *p == '_' || *p == '-' || *p == '.' || *p == '/')) return false;
	size_t n = strlen (path);
	return n > 3 && !strcmp (path + n - 3, ".qs");
}
static const char *Editor_WorldScript (void *ctx)
{
	(void)ctx; const editor_map_t *map = Editor_PointMap ();
	const char *value = map && map->num_entities ? EditorMap_GetProperty (&map->entities[0], "_quiver_script") : NULL;
	return value ? value : "";
}
static qboolean Editor_SetWorldScript (void *ctx, const char *path)
{
	(void)ctx;
	if (!editor.has_map || !Editor_ValidScriptPath (path))
	{ Editor_Status ("Script must be a project-relative .qs path"); return false; }
	if (!strcmp (Editor_WorldScript (NULL), path)) return true;
	if (editor.sector_mode)
	{
		editor_sector_map_t next;
		if (!Editor_CloneSector (&next)) return false;
		if (!EditorMap_SetProperty (&next.entities.entities[0], "_quiver_script", path))
		{ EditorSector_Free (&next); Editor_Status ("Could not update script path"); return false; }
		Editor_CommitSector (&next);
	}
	else
	{
		editor_map_t next;
		if (!Editor_Clone (&next)) return false;
		if (!EditorMap_SetProperty (&next.entities[0], "_quiver_script", path))
		{ EditorMap_Free (&next); Editor_Status ("Could not update script path"); return false; }
		Editor_Commit (&next);
	}
	Editor_Status ("World script updated");
	/* The nodes take the new script's fields as one step, so undo gives them back. */
	char *before = EditorNodeUI_BeginStep ();
	Editor_ScriptOpen ();
	EditorScript_Align (EditorNodeUI_Document ());
	EditorNodeUI_EndStep (before);
	return true;
}
static qboolean Editor_IsLight (const editor_map_t *map, int index)
{
	if (!map || index <= 0 || (size_t)index >= map->num_entities) return false;
	const editor_map_entity_t *entity = &map->entities[index];
	const char *classname = EditorMap_GetProperty (entity, "classname");
	return !entity->num_brushes && classname && !strcmp (classname, "light");
}
static qboolean Editor_IsEditablePoint (const editor_map_t *map, int index)
{ return Editor_IsLight (map,index) || (index>=0 && EditorMap_IsModel (map,(size_t)index)); }
static int Editor_PointCount (void *ctx)
{
	(void)ctx; const editor_map_t *map = Editor_PointMap ();
	return !map ? 0 : map->num_entities > INT_MAX ? INT_MAX : (int)map->num_entities;
}
static qboolean Editor_PointOrigin (void *ctx, int index, vec3_t origin)
{
	(void)ctx; const editor_map_t *map = Editor_PointMap (); double point[3];
	if (!Editor_IsEditablePoint (map, index) || !EditorMap_GetPointOrigin (map, (size_t)index, point)) return false;
	for (int i = 0; i < 3; ++i)
	{
		if (!isfinite (point[i]) || fabs (point[i]) > EDITOR_SECTOR_COORD_LIMIT) return false;
		origin[i] = (float)point[i];
	}
	return true;
}
static int Editor_PointSelected (void *ctx) { (void)ctx; return editor.selected_point; }
static void Editor_PointSelect (void *ctx, int index)
{
	(void)ctx;
	if (index >= 0 && !Editor_IsEditablePoint (Editor_PointMap (), index)) return;
	editor.selected_point = index;
	if (index >= 0) editor.selected = -1;
	EditorSelection_Clear (&editor.selection);
	if (index >= 0) EditorSelection_Add (&editor.selection, (editor_item_t){EDITOR_ITEM_POINT, index});
	else if (editor.selected >= 0) EditorSelection_Add (&editor.selection, (editor_item_t){EDITOR_ITEM_VOLUME, editor.selected});
}
/* Clone the correct document so point edits participate in the same undo
 * history as sector and brush edits. */
static qboolean Editor_ClonePointDocument (editor_sector_map_t *sectors, editor_map_t *map, editor_map_t **points)
{
	memset (sectors, 0, sizeof (*sectors)); memset (map, 0, sizeof (*map));
	if (editor.sector_mode) { if (!Editor_CloneSector (sectors)) return false; *points = &sectors->entities; }
	else { if (!Editor_Clone (map)) return false; *points = map; }
	return true;
}
static void Editor_FreePointDocument (editor_sector_map_t *sectors, editor_map_t *map)
{ if (editor.sector_mode) EditorSector_Free (sectors); else EditorMap_Free (map); }
static void Editor_CommitPointDocument (editor_sector_map_t *sectors, editor_map_t *map)
{ if (editor.sector_mode) Editor_CommitSector (sectors); else Editor_Commit (map); }
static qboolean Editor_CreateLight (void *ctx, const vec3_t origin)
{
	(void)ctx; if (!editor.has_map) return false;
	double point[3]; for (int i = 0; i < 3; ++i) { point[i] = origin[i]; if (!isfinite (point[i]) || fabs (point[i]) > EDITOR_SECTOR_COORD_LIMIT) return false; }
	editor_sector_map_t sectors; editor_map_t map, *points; size_t index;
	if (!Editor_ClonePointDocument (&sectors, &map, &points)) return false;
	if (!EditorMap_AddLight (points, point, &index) || index > INT_MAX)
	{ Editor_FreePointDocument (&sectors, &map); Editor_Status ("Could not create light"); return false; }
	Editor_CommitPointDocument (&sectors, &map); editor.selected = -1; editor.selected_point = (int)index; Editor_Status ("Light created"); return true;
}
static qboolean Editor_PointLightColor (void *ctx, int index, double rgb[3])
{ (void)ctx; return index >= 0 && EditorMap_GetLightColor (Editor_PointMap (), (size_t)index, rgb); }
static qboolean Editor_SetPointLightColor (void *ctx, int index, const double rgb[3])
{
	(void)ctx;
	double old[3];
	if (!rgb || !Editor_PointLightColor (NULL, index, old)) return false;
	for (unsigned i = 0; i < 3; ++i)
		if (!isfinite (rgb[i]) || rgb[i] < 0 || rgb[i] > 1)
		{ Editor_Status ("Light RGB channels must be between 0 and 255"); return false; }
	char canonical[192]; q_snprintf (canonical, sizeof (canonical), "%.17g %.17g %.17g", rgb[0], rgb[1], rgb[2]);
	const editor_map_entity_t *current = &Editor_PointMap ()->entities[index];
	const char *authored = EditorMap_GetProperty (current, "_color");
	if (authored && !strcmp (authored, canonical) && !EditorMap_GetProperty (current, "color"))
	{ Editor_Status ("Light color unchanged"); return true; }
	editor_sector_map_t sectors; editor_map_t map, *points;
	if (!Editor_ClonePointDocument (&sectors, &map, &points)) return false;
	if (!EditorMap_SetLightColor (points, (size_t)index, rgb))
	{ Editor_FreePointDocument (&sectors, &map); Editor_Status ("Could not set light color"); return false; }
	Editor_CommitPointDocument (&sectors, &map); Editor_Status ("Light color updated"); return true;
}
/* Set by editor_character for the model it places: an entity of the game from the start, in the one undo step. */
static qboolean editor_place_character;
static qboolean Editor_CreateModel (void *ctx, const char *path, const vec3_t origin)
{
	(void)ctx;
	if (!editor.has_map || !EditorMap_ValidModelPath (path))
	{ Editor_Status ("Model needs a game-relative .mdl, .md3, .md5mesh or .mdx path"); return false; }
	double point[3];for(unsigned i=0;i<3;++i)point[i]=origin[i];
	editor_sector_map_t sectors;editor_map_t map,*points;size_t index;
	if (!Editor_ClonePointDocument (&sectors,&map,&points)) return false;
	editor_map_model_t placed;
	if (!EditorMap_AddModel (points,path,point,&index) || index>INT_MAX ||
		(editor_place_character && (!EditorMap_GetModel (points,index,&placed) || (placed.character=true,!EditorMap_SetModel (points,index,&placed)))))
	{ Editor_FreePointDocument (&sectors,&map);Editor_Status ("Could not create model instance");return false; }
	Editor_CommitPointDocument (&sectors,&map);editor.selected=-1;editor.selected_point=(int)index;
	/* A model whose surfaces have no skin draws nothing but its bounds: say so
	 * here, where the placement was just made, rather than leaving an empty box. */
	qmodel_t *drawn=Mod_ForName(path,false);
	if (!drawn || drawn->type!=mod_alias || !Mod_Extradata_Exact(drawn,0))
		Editor_Status ("Static model placed, but it has no skin to draw; its pictures go beside it as <name>_0_0.png");
	else if (editor_place_character) Editor_Status ("Character placed: an entity of the game; edit its transform in Properties");
	else Editor_Status ("Static model placed; edit its transform in Properties");
	return true;
}
static qboolean Editor_PointModel (void *ctx, int index, editor_map_model_t *model)
{ (void)ctx;return index>=0 && EditorMap_GetModel (Editor_PointMap (),(size_t)index,model); }
static qboolean Editor_PointModelBounds (void *ctx,int index,vec3_t corners[8])
{
	editor_map_model_t value;if(!Editor_PointModel(ctx,index,&value))return false;
	for(size_t i=0;i<editor.model_bounds_count;++i)
	{
		const editor_model_bounds_t *bounds=&editor.model_bounds[i];
		if(!bounds->valid || strcmp(bounds->path,value.model))continue;
		double mins[3],maxs[3],result[8][3];
		for(unsigned a=0;a<3;++a){mins[a]=bounds->mins[a];maxs[a]=bounds->maxs[a];}
		if(!EditorMap_ModelCorners(&value,mins,maxs,result))return false;
		for(unsigned v=0;v<8;++v)for(unsigned a=0;a<3;++a)corners[v][a]=(float)result[v][a];
		return true;
	}
	return false;
}
static qboolean Editor_SetPointModel (void *ctx, int index, const editor_map_model_t *model)
{
	(void)ctx;editor_map_model_t old;
	if (!model || !memchr(model->model,0,sizeof(model->model)) || index<0 || !EditorMap_GetModel (Editor_PointMap (),(size_t)index,&old)) return false;
	if (!strcmp (old.model,model->model) && !memcmp(old.origin,model->origin,sizeof(old.origin)) &&
		!memcmp(old.angles,model->angles,sizeof(old.angles)) && old.modelscale==model->modelscale && old.skin==model->skin && old.collision==model->collision &&
		old.automap==model->automap && old.automap_color==model->automap_color && old.character==model->character) return true;
	editor_sector_map_t sectors;editor_map_t map,*points;
	if (!Editor_ClonePointDocument (&sectors,&map,&points)) return false;
	if (!EditorMap_SetModel (points,(size_t)index,model))
	{ Editor_FreePointDocument (&sectors,&map);Editor_Status ("Model path/transform/scale/skin is invalid");return false; }
	Editor_CommitPointDocument (&sectors,&map);Editor_Status (old.character!=model->character ? (model->character ? "Now a character: an entity of the game, spawned when the map starts" :
		"Now a static model: compiled into the map") : model->character ? "Character properties updated" : "Static model properties updated");return true;
}
static qboolean Editor_SetPointOrigin (void *ctx, int index, const vec3_t origin)
{
	(void)ctx; const editor_map_t *current = Editor_PointMap (); double point[3], old[3];
	if (!Editor_IsEditablePoint (current, index) || !EditorMap_GetPointOrigin (current, (size_t)index, old)) return false;
	for (int i = 0; i < 3; ++i) { point[i] = origin[i]; if (!isfinite (point[i]) || fabs (point[i]) > EDITOR_SECTOR_COORD_LIMIT) return false; }
	if (point[0] == old[0] && point[1] == old[1] && point[2] == old[2]) return true;
	editor_sector_map_t sectors; editor_map_t map, *points;
	if (!Editor_ClonePointDocument (&sectors, &map, &points)) return false;
	if (!EditorMap_SetPointOrigin (points, (size_t)index, point))
	{ Editor_FreePointDocument (&sectors, &map); Editor_Status ("Could not move point entity"); return false; }
	Editor_CommitPointDocument (&sectors, &map); Editor_Status ("Point entity moved"); return true;
}
static qboolean Editor_RemovePoint (void *ctx, int index)
{
	(void)ctx; if (!Editor_IsEditablePoint (Editor_PointMap (), index)) return false;
	editor_sector_map_t sectors; editor_map_t map, *points;
	if (!Editor_ClonePointDocument (&sectors, &map, &points)) return false;
	if (!EditorMap_RemoveEntity (points, (size_t)index))
	{ Editor_FreePointDocument (&sectors, &map); Editor_Status ("Could not delete light"); return false; }
	Editor_CommitPointDocument (&sectors, &map); editor.selected_point = -1; Editor_Status ("Light deleted"); return true;
}
/* ---- Multiple selection ---- */
static qboolean Editor_ItemExists (editor_item_t item)
{
	if (item.kind == EDITOR_ITEM_VOLUME) return item.index >= 0 && item.index < Editor_BrushCount (NULL);
	return Editor_IsEditablePoint (Editor_PointMap (), item.index);
}
/* Much of this file selects by assigning editor.selected and
 * editor.selected_point. When those name a different primary item from the
 * set's, that code has replaced the selection: follow it. Items that no
 * longer exist, as after an undo, are dropped. */
static void Editor_ReconcileSelection (void)
{
	editor_item_t primary;
	const qboolean has = EditorSelection_Primary (&editor.selection, &primary);
	const editor_item_t legacy = editor.selected_point >= 0 ? (editor_item_t){EDITOR_ITEM_POINT, editor.selected_point} :
		(editor_item_t){EDITOR_ITEM_VOLUME, editor.selected};
	const qboolean legacy_has = legacy.index >= 0;
	if (has != legacy_has || (has && (primary.kind != legacy.kind || primary.index != legacy.index)))
	{
		EditorSelection_Clear (&editor.selection);
		if (legacy_has) EditorSelection_Add (&editor.selection, legacy);
	}
	for (int i = editor.selection.count - 1; i >= 0; --i)
		if (!Editor_ItemExists (editor.selection.items[i])) EditorSelection_Remove (&editor.selection, editor.selection.items[i]);
	if (!EditorSelection_Primary (&editor.selection, &primary)) editor.selected = editor.selected_point = -1;
}
/* The other direction: after changing the set, point the single-item
 * fields at its primary. */
static void Editor_ApplyPrimary (void)
{
	editor_item_t primary;
	editor.selected = editor.selected_point = -1;
	if (!EditorSelection_Primary (&editor.selection, &primary)) return;
	if (primary.kind == EDITOR_ITEM_POINT) editor.selected_point = primary.index; else editor.selected = primary.index;
}
static int Editor_SelectionCount (void *ctx) { (void)ctx; Editor_ReconcileSelection (); return editor.selection.count; }
static qboolean Editor_SelectionItem (void *ctx, int position, editor_item_t *item)
{
	(void)ctx; Editor_ReconcileSelection ();
	if (!item || position < 0 || position >= editor.selection.count) return false;
	*item = editor.selection.items[position]; return true;
}
static void Editor_SelectionSet (void *ctx, const editor_item_t *items, int count)
{
	(void)ctx;
	EditorSelection_Clear (&editor.selection);
	for (int i = 0; items && i < count; ++i)
		if (Editor_ItemExists (items[i])) EditorSelection_Add (&editor.selection, items[i]);
	Editor_ApplyPrimary ();
}
/* The selected volumes and points as document indices, ascending. */
static void Editor_SelectedIndices (size_t *volumes, size_t *volume_count, size_t *points, size_t *point_count)
{
	static int scratch[EDITOR_SELECTION_MAX];
	Editor_ReconcileSelection ();
	*volume_count = (size_t)EditorSelection_Indices (&editor.selection, EDITOR_ITEM_VOLUME, scratch, EDITOR_SELECTION_MAX);
	for (size_t i = 0; i < *volume_count; ++i) volumes[i] = (size_t)scratch[i];
	*point_count = (size_t)EditorSelection_Indices (&editor.selection, EDITOR_ITEM_POINT, scratch, EDITOR_SELECTION_MAX);
	for (size_t i = 0; i < *point_count; ++i) points[i] = (size_t)scratch[i];
}
static void Editor_CountStatus (const char *verb, size_t count)
{
	char message[96]; q_snprintf (message, sizeof (message), "%s %u item%s", verb, (unsigned)count, count == 1 ? "" : "s");
	Editor_Status (message);
}
static qboolean Editor_SelectionTranslate (void *ctx, const vec3_t delta)
{
	(void)ctx;
	static size_t volumes[EDITOR_SELECTION_MAX], points[EDITOR_SELECTION_MAX]; size_t nv, np;
	if (!editor.has_map) return false;
	Editor_SelectedIndices (volumes, &nv, points, &np);
	if (!nv && !np) return false;
	const double move[3] = {delta[0], delta[1], delta[2]};
	if (!move[0] && !move[1] && !move[2]) return true;
	editor_sector_map_t sectors; editor_map_t map, *entities; char error[256] = "";
	if (!Editor_ClonePointDocument (&sectors, &map, &entities)) return false;
	qboolean ok = true;
	if (editor.sector_mode) ok = EditorSector_TranslateMany (&sectors, volumes, nv, move, error, sizeof (error));
	else for (size_t i = 0; ok && i < nv; ++i)
	{
		editor_map_brush_t *brush = Editor_Brush (&map, (int)volumes[i], NULL, NULL);
		ok = brush && EditorMap_BrushTranslate (brush, move);
	}
	if (ok && np && !EditorMap_TranslatePoints (entities, points, np, move))
	{ ok = false; q_strlcpy (error, "A selected entity would leave the editor's coordinate range", sizeof (error)); }
	if (!ok) { Editor_FreePointDocument (&sectors, &map); Editor_Status (*error ? error : "Could not move the selection"); return false; }
	/* Indices are unchanged, so the same items stay selected. */
	Editor_CommitPointDocument (&sectors, &map);
	Editor_CountStatus ("Moved", nv + np); return true;
}
static qboolean Editor_SelectionRemove (void *ctx)
{
	(void)ctx;
	static size_t volumes[EDITOR_SELECTION_MAX], points[EDITOR_SELECTION_MAX]; size_t nv, np;
	if (!editor.has_map) return false;
	Editor_SelectedIndices (volumes, &nv, points, &np);
	if (!nv && !np) return false;
	editor_sector_map_t sectors; editor_map_t map, *entities; char error[256] = "";
	if (!Editor_ClonePointDocument (&sectors, &map, &entities)) return false;
	qboolean ok = true;
	if (editor.sector_mode) ok = EditorSector_RemoveMany (&sectors, volumes, nv, error, sizeof (error));
	else for (size_t i = nv; ok && i-- > 0;) /* highest first, so lower brush numbers hold */
	{
		size_t entity, brush;
		ok = Editor_Brush (&map, (int)volumes[i], &entity, &brush) && EditorMap_RemoveBrush (&map.entities[entity], brush);
	}
	if (ok && np) ok = EditorMap_RemoveEntities (entities, points, np);
	if (!ok) { Editor_FreePointDocument (&sectors, &map); Editor_Status (*error ? error : "Could not delete the selection"); return false; }
	Editor_CommitPointDocument (&sectors, &map);
	EditorSelection_Clear (&editor.selection); editor.selected = editor.selected_point = -1;
	Editor_CountStatus ("Deleted", nv + np); return true;
}
/* Join the selected rooms into one room, which becomes the selection. Point
 * entities that are selected with them are left as they are. */
static qboolean Editor_SelectionMerge (void *ctx)
{
	(void)ctx;
	static size_t volumes[EDITOR_SELECTION_MAX], points[EDITOR_SELECTION_MAX]; size_t nv, np, merged;
	if (!editor.has_map || !editor.sector_mode) return false;
	Editor_SelectedIndices (volumes, &nv, points, &np);
	if (nv < 2) { Editor_Status ("Select at least two rooms to merge"); return false; }
	editor_sector_map_t next; char error[256] = "";
	if (!Editor_CloneSector (&next)) return false;
	if (!EditorSector_MergeRooms (&next, volumes, nv, &merged, error, sizeof (error)) || merged > INT_MAX)
	{ EditorSector_Free (&next); Editor_Status (*error ? error : "Could not merge the rooms"); return false; }
	Editor_CommitSector (&next);
	EditorSelection_Clear (&editor.selection); EditorSelection_Add (&editor.selection, (editor_item_t){EDITOR_ITEM_VOLUME, (int)merged});
	Editor_ApplyPrimary ();
	char message[64]; q_snprintf (message, sizeof (message), "Merged %u rooms into sector %u", (unsigned)nv, (unsigned)merged);
	Editor_Status (message); return true;
}
/* The selected brushes, or sector props, become one named brush model a Geometry can point at. */
static qboolean Editor_MakeReferencable (void *ctx)
{
	(void)ctx;
	static size_t volumes[EDITOR_SELECTION_MAX], points[EDITOR_SELECTION_MAX]; size_t nv, np;
	if (!editor.has_map) { Editor_Status ("No map is open"); return false; }
	Editor_SelectedIndices (volumes, &nv, points, &np);
	if (!nv || np) { Editor_Status (np ? "A point entity is not a brush" : "Select a brush"); return false; }
	char name[EDITOR_MAP_REF_NAME], error[160] = "";
	if (editor.sector_mode)
	{
		editor_sector_map_t next;
		if (!Editor_CloneSector (&next)) return false;
		if (!EditorSector_MakeReferencable (&next, volumes, nv, name, sizeof (name), error, sizeof (error)))
		{ EditorSector_Free (&next); Editor_Status (*error ? error : "Could not make the selection referencable"); return false; }
		Editor_CommitSector (&next);
	}
	else
	{
		editor_map_t map; size_t first = 0;
		if (!Editor_Clone (&map)) return false;
		if (!EditorMap_MakeReferencable (&map, volumes, nv, name, sizeof (name), &first, error, sizeof (error)))
		{ EditorMap_Free (&map); Editor_Status (*error ? error : "Could not make the selection referencable"); return false; }
		Editor_Commit (&map);
		EditorSelection_Clear (&editor.selection);
		for (size_t i = 0; i < nv && first + i <= (size_t)INT_MAX; ++i)
			EditorSelection_Add (&editor.selection, (editor_item_t){EDITOR_ITEM_VOLUME, (int)(first + i)});
		Editor_ApplyPrimary ();
	}
	char message[96];
	q_snprintf (message, sizeof (message), nv > 1 ? "Brush group referencable as %s" : "Brush referencable as %s", name);
	Editor_Status (message); return true;
}
/* Copies of every selected prop and point entity, offset together, become
 * the selection. World rooms cannot be duplicated and are left out. */
static qboolean Editor_DuplicateMany (void)
{
	static size_t volumes[EDITOR_SELECTION_MAX], points[EDITOR_SELECTION_MAX]; size_t nv, np;
	static editor_item_t copies[EDITOR_SELECTION_MAX]; int ncopies = 0; size_t rooms = 0;
	const double offset[3] = {32, 32, 0};
	Editor_SelectedIndices (volumes, &nv, points, &np);
	editor_sector_map_t sectors; editor_map_t map, *entities; char error[256] = "";
	if (!Editor_ClonePointDocument (&sectors, &map, &entities)) return false;
	qboolean ok = true;
	for (size_t i = 0; ok && i < nv; ++i)
	{
		size_t copy;
		if (sectors.sectors[volumes[i]].prop_type == EDITOR_SECTOR_WORLD) { ++rooms; continue; }
		ok = EditorSector_DuplicateProp (&sectors, volumes[i], offset, &copy, error, sizeof (error)) && copy <= INT_MAX;
		if (ok) copies[ncopies++] = (editor_item_t){EDITOR_ITEM_VOLUME, (int)copy};
	}
	for (size_t i = 0; ok && i < np; ++i)
	{
		size_t copy;
		ok = EditorMap_DuplicatePoint (entities, points[i], offset, &copy) && copy <= INT_MAX;
		if (ok) copies[ncopies++] = (editor_item_t){EDITOR_ITEM_POINT, (int)copy};
	}
	if (!ok || !ncopies)
	{
		Editor_FreePointDocument (&sectors, &map);
		Editor_Status (!ok ? (*error ? error : "Could not duplicate the selection") : "World rooms cannot be duplicated");
		return false;
	}
	Editor_CommitPointDocument (&sectors, &map);
	EditorSelection_Set (&editor.selection, copies, ncopies); Editor_ApplyPrimary ();
	char message[128];
	q_snprintf (message, sizeof (message), "Duplicated %d item%s%s", ncopies, ncopies == 1 ? "" : "s", rooms ? "; world rooms were left out" : "");
	Editor_Status (message); return true;
}
static qboolean Editor_DuplicateSelected (void *ctx)
{
	(void)ctx; const double offset[3] = {32, 32, 0}; size_t index;
	Editor_ReconcileSelection ();
	if (editor.sector_mode && editor.selection.count > 1) return Editor_DuplicateMany ();
	if (Editor_IsEditablePoint (Editor_PointMap (), editor.selected_point))
	{
		double origin[3], light_offset[3] = {32, 32, 0};
		if (!EditorMap_GetPointOrigin (Editor_PointMap (), (size_t)editor.selected_point, origin)) return false;
		if (editor.sector_mode && Editor_IsLight (Editor_PointMap (),editor.selected_point))
		{
			static const double candidates[][3] = {{32,32,0},{-32,32,0},{32,-32,0},{-32,-32,0},
				{32,0,0},{-32,0,0},{0,32,0},{0,-32,0},{0,0,32},{0,0,-32},
				{16,16,0},{-16,16,0},{16,-16,0},{-16,-16,0},
				{16,0,0},{-16,0,0},{0,16,0},{0,-16,0},{0,0,16},{0,0,-16}};
			double positions[countof (candidates) + 1][3]; size_t candidate_ids[countof (candidates)], count = 1;
			bool open[countof (candidates) + 1], has_world = false; char error[256] = "";
			memcpy (positions[0], origin, sizeof (origin));
			for (size_t c = 0; c < countof (candidates); ++c)
			{
				double point[3]; qboolean valid = true;
				for (int i = 0; i < 3; ++i) { point[i] = origin[i] + candidates[c][i]; if (!isfinite (point[i]) || fabs (point[i]) > EDITOR_SECTOR_COORD_LIMIT) valid = false; }
				if (valid) { memcpy (positions[count], point, sizeof (point)); candidate_ids[count - 1] = c; ++count; }
			}
			if (!EditorSector_QueryPointsInOpenWorld (&editor.sectors, (const double (*)[3])positions, count, open, &has_world, error, sizeof (error)))
			{ Editor_Status (*error ? error : "Could not check light position"); return false; }
			if (has_world && open[0])
			{
				qboolean found = false;
				for (size_t c = 1; c < count; ++c)
					if (open[c]) { memcpy (light_offset, candidates[candidate_ids[c - 1]], sizeof (light_offset)); found = true; break; }
				if (!found) { Editor_Status ("No open nearby position for the duplicated light"); return false; }
			}
		}
		for (int i = 0; i < 3; ++i)
			if (!isfinite (origin[i] + light_offset[i]) || fabs (origin[i] + light_offset[i]) > EDITOR_SECTOR_COORD_LIMIT)
			{ Editor_Status ("Duplicated light would exceed the editor coordinate range"); return false; }
		editor_sector_map_t sectors; editor_map_t map, *points;
		if (!Editor_ClonePointDocument (&sectors, &map, &points)) return false;
		if (!EditorMap_DuplicatePoint (points, (size_t)editor.selected_point, light_offset, &index) || index > INT_MAX)
		{ Editor_FreePointDocument (&sectors, &map); Editor_Status ("Could not duplicate light"); return false; }
		Editor_CommitPointDocument (&sectors, &map); editor.selected = -1; editor.selected_point = (int)index; Editor_Status ("Entity duplicated"); return true;
	}
	if (!editor.sector_mode || editor.selected < 0 || (size_t)editor.selected >= editor.sectors.num_sectors ||
		editor.sectors.sectors[editor.selected].prop_type == EDITOR_SECTOR_WORLD)
	{ Editor_Status ("Select a light, model or sector prop to duplicate"); return false; }
	editor_sector_map_t next; char error[256] = "";
	if (!Editor_CloneSector (&next)) return false;
	if (!EditorSector_DuplicateProp (&next, (size_t)editor.selected, offset, &index, error, sizeof (error)) || index > INT_MAX)
	{ EditorSector_Free (&next); Editor_Status (*error ? error : "Could not duplicate sector prop"); return false; }
	Editor_CommitSector (&next); editor.selected = (int)index; editor.selected_point = -1; Editor_Status ("Entity duplicated"); return true;
}
static qboolean Editor_SetBounds (void *ctx, int index, const vec3_t mins, const vec3_t maxs)
{
	if (editor.sector_mode)
	{
		vec3_t oldmin, oldmax;
		if (!Editor_Bounds (ctx, index, oldmin, oldmax)) return false;
		double delta[3]; qboolean translate = true;
		for (int i = 0; i < 3; ++i)
		{
			if (!isfinite (mins[i]) || !isfinite (maxs[i]) || maxs[i] <= mins[i] || oldmax[i] <= oldmin[i]) return false;
			delta[i] = mins[i] - oldmin[i];
			if (fabs ((maxs[i] - mins[i]) - (oldmax[i] - oldmin[i])) > 0.01) translate = false;
		}
		editor_sector_map_t next; char error[256] = "";
		if (!Editor_CloneSector (&next)) return false;
		if (translate)
		{
			if (!EditorSector_Translate (&next, (size_t)index, delta, error, sizeof (error)))
			{ EditorSector_Free (&next); Editor_Status (*error ? error : "Could not move sector"); return false; }
		}
		else
		{
			bool *seen = calloc (next.num_vertices, sizeof (*seen));
			if (!seen) { EditorSector_Free (&next); Editor_Status ("Out of memory resizing sector"); return false; }
			const editor_sector_t *sector = &next.sectors[index];
			for (size_t f = 0; f < sector->num_faces; ++f)
				for (size_t v = 0; v < sector->faces[f].num_vertices; ++v)
				{
					size_t vertex = sector->faces[f].vertices[v];
					if (vertex >= next.num_vertices || seen[vertex]) continue;
					seen[vertex] = true;
					for (int axis = 0; axis < 3; ++axis)
						next.vertices[vertex].position[axis] = mins[axis] + (next.vertices[vertex].position[axis] - oldmin[axis]) *
							(maxs[axis] - mins[axis]) / (oldmax[axis] - oldmin[axis]);
				}
			free (seen);
			if (!EditorSector_Validate (&next, error, sizeof (error)))
			{ EditorSector_Free (&next); Editor_Status (*error ? error : "Sector resize would make invalid geometry"); return false; }
		}
		Editor_CommitSector (&next); Editor_Status (translate ? "Sector moved" : "Sector resized"); return true;
	}
	(void)ctx; editor_map_t next;
	if (!Editor_Clone (&next)) return false;
	editor_map_brush_t *brush = Editor_Brush (&next, index, NULL, NULL);
	double oldmin[3], oldmax[3], a[3], b[3], delta[3]; qboolean translate = true;
	if (!brush || !EditorMap_BrushBounds (brush, oldmin, oldmax)) { EditorMap_Free (&next); return false; }
	for (int i = 0; i < 3; ++i)
	{
		a[i] = mins[i]; b[i] = maxs[i]; delta[i] = a[i] - oldmin[i];
		if (fabs ((b[i] - a[i]) - (oldmax[i] - oldmin[i])) > 0.01) translate = false;
	}
	if (!(translate ? EditorMap_BrushTranslate (brush, delta) : EditorMap_BrushResizeBox (brush, a, b)))
	{
		EditorMap_Free (&next); Editor_Status ("Only axis-aligned boxes can be resized"); return false;
	}
	Editor_Commit (&next); Editor_Status (translate ? "Brush moved" : "Brush resized"); return true;
}
static void Editor_RemoveSelected (void *ctx)
{
	if (editor.sector_mode)
	{
		if (editor.selected < 0) return;
		editor_sector_map_t next; char error[256] = "";
		if (!Editor_CloneSector (&next)) return;
		if (!EditorSector_Remove (&next, (size_t)editor.selected, error, sizeof (error)))
		{ EditorSector_Free (&next); Editor_Status (*error ? error : "Could not delete sector"); return; }
		Editor_CommitSector (&next); editor.selected = -1; Editor_Status ("Sector deleted"); return;
	}
	(void)ctx; editor_map_t next; size_t e, b;
	if (editor.selected < 0 || !Editor_Clone (&next)) return;
	if (!Editor_Brush (&next, editor.selected, &e, &b) || !EditorMap_RemoveBrush (&next.entities[e], b)) { EditorMap_Free (&next); return; }
	Editor_Commit (&next); editor.selected = -1; Editor_Status ("Brush deleted");
}
static int Editor_FindSpawn (const editor_map_t *map)
{
	for (size_t i = 1; i < map->num_entities; ++i)
	{
		const char *classname = EditorMap_GetProperty (&map->entities[i], "classname");
		if (classname && !strcmp (classname, "info_player_start")) return (int)i;
	}
	return -1;
}
static void Editor_PlaceSpawn (void *ctx, const vec3_t origin)
{
	if (editor.sector_mode)
	{
		editor_sector_map_t next; size_t entity;
		if (!Editor_CloneSector (&next)) return;
		int found = Editor_FindSpawn (&next.entities);
		if (found < 0) { if (!EditorMap_AddEntity (&next.entities, "info_player_start", &entity)) { EditorSector_Free (&next); return; } }
		else entity = (size_t)found;
		char value[96]; q_snprintf (value, sizeof (value), "%.0f %.0f %.0f", origin[0], origin[1], origin[2]);
		if (!EditorMap_SetProperty (&next.entities.entities[entity], "origin", value)) { EditorSector_Free (&next); return; }
		Editor_CommitSector (&next); Editor_Status ("Player spawn placed"); return;
	}
	(void)ctx; editor_map_t next; size_t entity;
	if (!Editor_Clone (&next)) return;
	int found = Editor_FindSpawn (&next);
	if (found < 0) { if (!EditorMap_AddEntity (&next, "info_player_start", &entity)) { EditorMap_Free (&next); return; } }
	else entity = (size_t)found;
	char value[96]; q_snprintf (value, sizeof (value), "%.0f %.0f %.0f", origin[0], origin[1], origin[2]);
	if (!EditorMap_SetProperty (&next.entities[entity], "origin", value)) { EditorMap_Free (&next); return; }
	Editor_Commit (&next); Editor_Status ("Player spawn placed");
}
static qboolean Editor_GetSpawn (void *ctx, vec3_t origin)
{
	(void)ctx; const editor_map_t *map = editor.sector_mode ? &editor.sectors.entities : &editor.map;
	int index = Editor_FindSpawn (map);
	if (index < 0) return false;
	const char *s = EditorMap_GetProperty (&map->entities[index], "origin");
	return s && sscanf (s, "%f %f %f", &origin[0], &origin[1], &origin[2]) == 3 && isfinite (origin[0]) && isfinite (origin[1]) && isfinite (origin[2]);
}

static qboolean Editor_IsSectorMode (void *ctx) { (void)ctx; return editor.sector_mode; }
static uint64_t Editor_SectorRevision (void *ctx) { (void)ctx; return editor.revision; }
static int Editor_SectorPropType (void *ctx, int sector)
{
	(void)ctx;
	if (!editor.sector_mode || sector < 0 || (size_t)sector >= editor.sectors.num_sectors) return EDITOR_SECTOR_WORLD;
	return (int)editor.sectors.sectors[sector].prop_type;
}
static qboolean Editor_SectorSetPropType (void *ctx, int sector, int type)
{
	(void)ctx;
	if (!editor.sector_mode || sector < 0 || (size_t)sector >= editor.sectors.num_sectors || type < EDITOR_SECTOR_WORLD || type > EDITOR_SECTOR_PROP_MOVABLE) return false;
	if ((int)editor.sectors.sectors[sector].prop_type == type) return true;
	editor_sector_map_t next; char error[256] = "";
	if (!Editor_CloneSector (&next)) return false;
	if (!EditorSector_SetPropType (&next, (size_t)sector, (editor_sector_prop_type_t)type, error, sizeof (error)))
	{ EditorSector_Free (&next); Editor_Status (*error ? error : "Could not change sector type"); return false; }
	Editor_CommitSector (&next); Editor_Status ("Sector type changed"); return true;
}
static qboolean Editor_SectorCollisionEnabled (void *ctx, int sector)
{
	(void)ctx;
	return editor.sector_mode && sector >= 0 && (size_t)sector < editor.sectors.num_sectors &&
		editor.sectors.sectors[sector].prop_type == EDITOR_SECTOR_PROP_STATIC && !editor.sectors.sectors[sector].prop_no_collision;
}
static qboolean Editor_SectorSetCollisionEnabled (void *ctx, int sector, qboolean enabled)
{
	(void)ctx;
	if (!editor.sector_mode || sector < 0 || (size_t)sector >= editor.sectors.num_sectors ||
		editor.sectors.sectors[sector].prop_type != EDITOR_SECTOR_PROP_STATIC) return false;
	if ((!editor.sectors.sectors[sector].prop_no_collision) == !!enabled) return true;
	editor_sector_map_t next; char error[256] = "";
	if (!Editor_CloneSector (&next)) return false;
	if (!EditorSector_SetPropCollisionEnabled (&next, (size_t)sector, enabled, error, sizeof (error)))
	{ EditorSector_Free (&next); Editor_Status (*error ? error : "Could not change prop collision"); return false; }
	Editor_CommitSector (&next); Editor_Status (enabled ? "Prop collision enabled" : "Prop collision disabled"); return true;
}
static qboolean Editor_SectorStopPlayer (void *ctx, int sector)
{
	(void)ctx;
	return editor.sector_mode && sector >= 0 && (size_t)sector < editor.sectors.num_sectors &&
		editor.sectors.sectors[sector].prop_type == EDITOR_SECTOR_PROP_MOVABLE && editor.sectors.sectors[sector].prop_stop_player;
}
static qboolean Editor_SectorSetStopPlayer (void *ctx, int sector, qboolean enabled)
{
	(void)ctx;
	if (!editor.sector_mode || sector < 0 || (size_t)sector >= editor.sectors.num_sectors ||
		editor.sectors.sectors[sector].prop_type != EDITOR_SECTOR_PROP_MOVABLE) return false;
	if (!!editor.sectors.sectors[sector].prop_stop_player == !!enabled) return true;
	editor_sector_map_t next; char error[256] = "";
	if (!Editor_CloneSector (&next)) return false;
	if (!EditorSector_SetPropStopPlayer (&next, (size_t)sector, enabled, error, sizeof (error)))
	{ EditorSector_Free (&next); Editor_Status (*error ? error : "Could not change Stop Player"); return false; }
	Editor_CommitSector (&next); Editor_Status (enabled ? "Walking into it stops the player" : "Walking into it pushes it"); return true;
}
static int Editor_SectorFaceId (void *ctx, int sector, int polygon)
{
	(void)ctx;
	if (!editor.sector_mode || sector < 0 || sector >= editor.geometry_count || polygon < 0 || polygon >= editor.geometry[sector].count) return -1;
	return editor.geometry[sector].faces[polygon].source_face;
}
static int Editor_SectorSourceFaceVertices (void *ctx, int sector, int face, vec3_t *vertices, int capacity)
{
	(void)ctx;
	if (!editor.sector_mode || sector < 0 || (size_t)sector >= editor.sectors.num_sectors || face < 0 ||
		(size_t)face >= editor.sectors.sectors[sector].num_faces) return 0;
	const editor_sector_face_t *source = &editor.sectors.sectors[sector].faces[face];
	if (vertices && capacity > 0)
		for (int i = 0; i < capacity && (size_t)i < source->num_vertices; ++i)
			for (int axis = 0; axis < 3; ++axis)
				vertices[i][axis] = (float)editor.sectors.vertices[source->vertices[i]].position[axis];
	return (int)source->num_vertices;
}
static qboolean Editor_SectorFaceIsPortal (void *ctx, int sector, int face)
{
	(void)ctx;
	if (!editor.sector_mode || sector < 0 || (size_t)sector >= editor.sectors.num_sectors || face < 0 ||
		(size_t)face >= editor.sectors.sectors[sector].num_faces) return false;
	return editor.sectors.sectors[sector].faces[face].portal_sector != EDITOR_SECTOR_NO_PORTAL;
}
static int Editor_SectorFacePortalPeer (void *ctx, int sector, int face)
{
	(void)ctx;
	if (!Editor_SectorFaceIsPortal (NULL, sector, face)) return -1;
	size_t peer = editor.sectors.sectors[sector].faces[face].portal_sector;
	return peer <= INT_MAX ? (int)peer : -1;
}
static qboolean Editor_SectorMoveFace (void *ctx, int sector, int face, const vec3_t delta)
{
	(void)ctx; if (!editor.sector_mode || sector < 0 || face < 0) return false;
	editor_sector_map_t next; char error[256] = ""; double movement[3] = {delta[0], delta[1], delta[2]};
	if (!Editor_CloneSector (&next)) return false;
	if (!EditorSector_MoveFace (&next, (size_t)sector, (size_t)face, movement, error, sizeof (error)))
	{ EditorSector_Free (&next); Editor_Status (*error ? error : "Could not move sector face"); return false; }
	Editor_CommitSector (&next); Editor_Status ("Sector face moved"); return true;
}
static qboolean Editor_SectorMoveEdge (void *ctx, int sector, int face, int edge, const vec3_t delta)
{
	(void)ctx; if (!editor.sector_mode || sector < 0 || face < 0 || edge < 0) return false;
	editor_sector_map_t next; char error[256] = ""; double movement[3] = {delta[0], delta[1], delta[2]};
	if (!Editor_CloneSector (&next)) return false;
	if (!EditorSector_MoveEdge (&next, (size_t)sector, (size_t)face, (size_t)edge, movement, error, sizeof (error)))
	{ EditorSector_Free (&next); Editor_Status (*error ? error : "Could not move sector edge"); return false; }
	Editor_CommitSector (&next); Editor_Status ("Sector edge moved"); return true;
}

/* Move the union of selected faces or edges in one step, so a vertex shared
 * by two chosen faces moves once. edges may be NULL for whole faces. */
static qboolean Editor_SectorMoveTopology (const int *sectors, const int *faces, const int *edges, int count, const vec3_t delta)
{
	if (!editor.sector_mode || count <= 0 || !sectors || !faces) return false;
	size_t total = 0;
	for (int i = 0; i < count; ++i)
	{
		const int s = sectors[i], f = faces[i];
		if (s < 0 || (size_t)s >= editor.sectors.num_sectors || f < 0 || (size_t)f >= editor.sectors.sectors[s].num_faces) return false;
		total += editor.sectors.sectors[s].faces[f].num_vertices + (edges ? 2u : 0u);
	}
	size_t *ids = total ? malloc (total * sizeof (*ids)) : NULL;
	if (total && !ids) return false;
	size_t n = 0;
	for (int i = 0; i < count; ++i)
	{
		const editor_sector_face_t *face = &editor.sectors.sectors[sectors[i]].faces[faces[i]];
		for (size_t v = 0; v < face->num_vertices; ++v) ids[n++] = face->vertices[v];
		if (edges)
		{
			const int edge = edges[i];
			if (edge < 0 || (size_t)edge >= face->num_vertices) { free (ids); return false; }
			ids[n++] = face->vertices[edge];
			ids[n++] = face->vertices[(edge + 1) % face->num_vertices];
		}
	}
	editor_sector_map_t next = {0}; char error[256] = ""; double movement[3] = {delta[0], delta[1], delta[2]};
	qboolean ok = Editor_CloneSector (&next);
	if (ok) ok = EditorSector_MoveVertices (&next, ids, n, movement, edges != NULL, error, sizeof (error));
	free (ids);
	if (!ok) { EditorSector_Free (&next); Editor_Status (*error ? error : "Could not move the selection"); return false; }
	Editor_CommitSector (&next);
	Editor_Status (edges ? "Sector edges moved" : "Sector faces moved"); return true;
}
static qboolean Editor_SectorMoveFaces (void *ctx, const int *sectors, const int *faces, int count, const vec3_t delta)
{ (void)ctx; return Editor_SectorMoveTopology (sectors, faces, NULL, count, delta); }
static qboolean Editor_SectorMoveEdges (void *ctx, const int *sectors, const int *faces, const int *edges, int count, const vec3_t delta)
{ (void)ctx; return Editor_SectorMoveTopology (sectors, faces, edges, count, delta); }
/* A stable per-sector vertex order is derived from first occurrence in its
 * faces; the document itself stores shared global vertex indices. */
static int Editor_SectorVertexIndex (int sector, int local, size_t *out)
{
	if (!editor.sector_mode || sector < 0 || sector >= editor.geometry_count || local < -1) return 0;
	const editor_brush_geometry_t *geometry = &editor.geometry[sector];
	if (local >= 0 && local < geometry->vertex_count && out) *out = geometry->vertex_indices[local];
	return geometry->vertex_count;
}
static int Editor_SectorVertexCount (void *ctx, int sector) { (void)ctx; return Editor_SectorVertexIndex (sector, -1, NULL); }
static qboolean Editor_SectorVertexSameAxis (void *ctx, int sector, int vertex, int other_sector, int other_vertex, int axis)
{
	(void)ctx; size_t first = 0, second = 0;
	int count = Editor_SectorVertexIndex (sector, vertex, &first);
	int other_count = Editor_SectorVertexIndex (other_sector, other_vertex, &second);
	if (axis < 0 || axis >= 3 || vertex < 0 || vertex >= count || other_vertex < 0 || other_vertex >= other_count ||
		first >= editor.sectors.num_vertices || second >= editor.sectors.num_vertices) return false;
	return editor.sectors.vertices[first].position[axis] == editor.sectors.vertices[second].position[axis];
}
static qboolean Editor_SectorVerticesCoincide (int sector_a, size_t a, int sector_b, size_t b)
{
	if (sector_a < 0 || sector_b < 0) return false;
	return EditorSector_VerticesEditTogether (&editor.sectors, (size_t)sector_a, a, (size_t)sector_b, b);
}
static qboolean Editor_SectorVertexCoincident (void *ctx, int sector, int vertex, int other_sector, int other_vertex)
{
	(void)ctx; size_t a = 0, b = 0;
	int count = Editor_SectorVertexIndex (sector, vertex, &a);
	int other_count = Editor_SectorVertexIndex (other_sector, other_vertex, &b);
	return vertex >= 0 && vertex < count && other_vertex >= 0 && other_vertex < other_count && Editor_SectorVerticesCoincide (sector, a, other_sector, b);
}
static qboolean Editor_SectorFaceVertexCoincident (void *ctx, int sector, int face, int corner,
	int source_sector, int source_vertex, qboolean display_polygon)
{
	(void)ctx; size_t source = 0, target;
	int count = Editor_SectorVertexIndex (source_sector, source_vertex, &source);
	if (source_vertex < 0 || source_vertex >= count || sector < 0 || (size_t)sector >= editor.sectors.num_sectors || face < 0 || corner < 0) return false;
	if (display_polygon)
	{
		if (sector >= editor.geometry_count || face >= editor.geometry[sector].count) return false;
		const editor_face_geometry_t *geometry = &editor.geometry[sector].faces[face];
		if (corner >= geometry->count || !geometry->vertex_indices) return false;
		target = geometry->vertex_indices[corner];
	}
	else
	{
		const editor_sector_t *s = &editor.sectors.sectors[sector];
		if ((size_t)face >= s->num_faces || (size_t)corner >= s->faces[face].num_vertices) return false;
		target = s->faces[face].vertices[corner];
	}
	return Editor_SectorVerticesCoincide (source_sector, source, sector, target);
}
static qboolean Editor_SectorVertex (void *ctx, int sector, int vertex, vec3_t position)
{
	(void)ctx; size_t global = 0;
	int count = Editor_SectorVertexIndex (sector, vertex, &global);
	if (vertex < 0 || vertex >= count) return false;
	for (int i = 0; i < 3; ++i) position[i] = (float)editor.sectors.vertices[global].position[i];
	return true;
}
static qboolean Editor_SectorSameVertex (void *ctx, int sector, int vertex, int other_sector, int other_vertex)
{
	(void)ctx; size_t first = 0, second = 0;
	int count = Editor_SectorVertexIndex (sector, vertex, &first);
	int other_count = Editor_SectorVertexIndex (other_sector, other_vertex, &second);
	return vertex >= 0 && vertex < count && other_vertex >= 0 && other_vertex < other_count && first == second;
}
static qboolean Editor_SectorSetVertex (void *ctx, int sector, int vertex, const vec3_t position)
{
	(void)ctx; size_t global = 0;
	int count = Editor_SectorVertexIndex (sector, vertex, &global);
	if (vertex < 0 || vertex >= count) return false;
	editor_sector_map_t next; char error[256] = ""; double point[3] = {position[0], position[1], position[2]};
	if (!Editor_CloneSector (&next)) return false;
	if (!EditorSector_SetVertex (&next, global, point, error, sizeof (error)))
	{ EditorSector_Free (&next); Editor_Status (*error ? error : "Could not move sector vertex"); return false; }
	Editor_CommitSector (&next); Editor_Status ("Sector vertex moved"); return true;
}
static qboolean Editor_SectorMergeVertex (void *ctx, int sector, int vertex, int target_sector, int target_vertex)
{
	(void)ctx; size_t source = 0, target = 0;
	int count = Editor_SectorVertexIndex (sector, vertex, &source);
	int target_count = Editor_SectorVertexIndex (target_sector, target_vertex, &target);
	if (vertex < 0 || vertex >= count || target_vertex < 0 || target_vertex >= target_count) return false;
	if (source == target) return true;
	editor_sector_map_t next; char error[256] = "";
	if (!Editor_CloneSector (&next)) return false;
	if (!EditorSector_MergeVertices (&next, source, target, error, sizeof (error)))
	{ EditorSector_Free (&next); Editor_Status (*error ? error : "Could not merge sector vertices"); return false; }
	Editor_CommitSector (&next); Editor_Status ("Sector vertices merged"); return true;
}
static qboolean Editor_SectorMergeVertices (void *ctx, const int *sectors, const int *vertices, int count)
{
	(void)ctx;
	if (!sectors || !vertices || count < 2) return false;
	size_t *global = malloc ((size_t)count * sizeof (*global));
	if (!global) return false;
	int kept = 0;
	for (int i = 0; i < count; ++i)
	{
		size_t at = 0; int local_count = Editor_SectorVertexIndex (sectors[i], vertices[i], &at);
		if (vertices[i] < 0 || vertices[i] >= local_count) { free (global); return false; }
		bool duplicate = false;
		for (int j = 0; j < kept && !duplicate; ++j) duplicate = global[j] == at;
		if (!duplicate) global[kept++] = at;
	}
	if (kept < 2) { free (global); return false; }
	editor_sector_map_t next; char error[256] = "";
	if (!Editor_CloneSector (&next)) { free (global); return false; }
	if (!EditorSector_MergeVerticesBest (&next, global, (size_t)kept, error, sizeof (error)))
	{ EditorSector_Free (&next); free (global); Editor_Status (*error ? error : "Could not merge sector vertices"); return false; }
	Editor_CommitSector (&next); free (global); Editor_Status ("Sector vertices merged"); return true;
}
static qboolean Editor_SectorKnife (void *ctx, int sector, int face, const vec3_t start, const vec3_t end)
{
	(void)ctx; if (!editor.sector_mode || sector < 0 || face < 0) return false;
	editor_sector_map_t next; char error[256] = "";
	double a[3] = {start[0], start[1], start[2]}, b[3] = {end[0], end[1], end[2]};
	if (!Editor_CloneSector (&next)) return false;
	if (!EditorSector_CutFaces (&next, (size_t)sector, (size_t)face, a, b, error, sizeof (error)))
	{ EditorSector_Free (&next); Editor_Status (*error ? error : "Could not cut sector face"); return false; }
	Editor_CommitSector (&next); Editor_Status ("Sector surface cut"); return true;
}
static qboolean Editor_SectorLink (void *ctx, int sector, int face, int other_sector, int other_face)
{
	(void)ctx; if (!editor.sector_mode || sector < 0 || face < 0 || other_sector < 0 || other_face < 0) return false;
	editor_sector_map_t next; char error[256] = "";
	if (!Editor_CloneSector (&next)) return false;
	if (!EditorSector_LinkFaceRegions (&next, (size_t)sector, (size_t)face, (size_t)other_sector, (size_t)other_face, error, sizeof (error)))
	{ EditorSector_Free (&next); Editor_Status (*error ? error : "Could not link sector portal"); return false; }
	Editor_CommitSector (&next); Editor_Status ("Sector portal linked"); return true;
}
static qboolean Editor_SectorUnlink (void *ctx, int sector, int face)
{
	(void)ctx; if (!editor.sector_mode || sector < 0 || face < 0) return false;
	editor_sector_map_t next; char error[256] = "";
	if (!Editor_CloneSector (&next)) return false;
	if (!EditorSector_UnlinkPortalGroup (&next, (size_t)sector, (size_t)face, error, sizeof (error)))
	{ EditorSector_Free (&next); Editor_Status (*error ? error : "Could not unlink sector portal"); return false; }
	Editor_CommitSector (&next); Editor_Status ("Sector portal unlinked"); return true;
}
/* The compiler makes a liquid of the whole of a solid with a liquid's texture
 * on it. A world sector is the shell of a room, so a liquid on its wall would
 * fill the room and leak. A prop is a closed solid of its own, so a liquid on
 * a prop is a pool or a barrel and is allowed. */
#define EDITOR_LIQUID_REFUSED "A liquid needs a prop sector; a world sector would leak"
static qboolean Editor_SectorApplyMaterial (void *ctx, int sector, int face)
{
	(void)ctx;
	if (!editor.sector_mode || sector < 0 || (size_t)sector >= editor.sectors.num_sectors || face < 0 ||
		(size_t)face >= editor.sectors.sectors[sector].num_faces) return false;
	if (!EditorSector_LiquidAllowed (&editor.sectors, (size_t)sector, editor_texture.string))
	{ Editor_Status (EDITOR_LIQUID_REFUSED); return false; }
	editor_sector_map_t next; char error[256] = "";
	if (!Editor_CloneSector (&next)) return false;
	if (!EditorSector_SetFaceMaterial (&next, (size_t)sector, (size_t)face, editor_texture.string, error, sizeof (error)))
	{ EditorSector_Free (&next); Editor_Status (*error ? "Invalid editor_texture material name" : "Could not change the material"); return false; }
	Editor_CommitSector (&next); Editor_Status ("Sector material changed"); return true;
}

static qboolean Editor_WriteChecked (const char *path, const char *data, size_t length, qboolean exclusive)
{
	FILE *file = Sys_fopen (path, exclusive ? "wbx" : "wb");
	if (!file) return false;
	qboolean ok = fwrite (data, 1, length, file) == length && fflush (file) == 0;
	if (fclose (file) != 0) ok = false;
	if (!ok && exclusive) Sys_remove (path);
	return ok;
}
/* Move a map to the front of the recent list, or drop it from the list. */
static void Editor_NoteRecent (const char *name, qboolean keep)
{
	char names[EDITOR_RECENT_MAPS][80], joined[EDITOR_RECENT_MAPS * 81] = ""; int count = 0;
	if (keep) q_strlcpy (names[count++], name, sizeof (names[0]));
	for (const char *p = editor_recent.string; *p && count < EDITOR_RECENT_MAPS;)
	{
		const char *end = strchr (p, ';'); size_t length = end ? (size_t)(end - p) : strlen (p);
		if (length && length < sizeof (names[0]) && (strlen (name) != length || strncmp (name, p, length)))
		{ memcpy (names[count], p, length); names[count++][length] = 0; }
		p += length + (end ? 1 : 0);
	}
	for (int i = 0; i < count; ++i) { if (i) q_strlcat (joined, ";", sizeof (joined)); q_strlcat (joined, names[i], sizeof (joined)); }
	Cvar_SetQuick (&editor_recent, joined);
}
/* The map's QuiverScript, so Add Component and the Inspector know the
 * components it declares. The nodes are read after this, and the path is
 * read again when it changes (a new script, or an undo of one). */
static void Editor_ScriptOpen (void)
{
	editor_script_registry_t reg;
	memset (&reg, 0, sizeof (reg));
	const char *rel = Editor_WorldScript (NULL);
	if (rel && *rel)
	{
		q_strlcpy (reg.path, rel, sizeof (reg.path));
		if (!Editor_ValidScriptPath (rel))
			q_snprintf (reg.error, sizeof (reg.error), "the map's script is not a project-relative .qs path");
		else
		{
			byte *data = COM_LoadFile (rel, NULL);
			if (!data)
				q_snprintf (reg.error, sizeof (reg.error), "could not read %s", rel);
			else
			{
				const size_t				 length = com_filesize > 0 ? (size_t)com_filesize : 0;
				editor_script_registry_t parsed;
				EditorScript_Parse (&parsed, (const char *)data, length);
				Mem_Free (data);
				q_strlcpy (parsed.path, rel, sizeof (parsed.path));
				reg = parsed;
			}
		}
	}
	EditorScript_Set (&reg);
	if (reg.error[0]) Con_Printf ("Nodes: %s\n", reg.error);
	else if (reg.count) Con_DPrintf ("Nodes: %d components in %s\n", reg.count, reg.path);
}
/* Reloads the script only when the map's path is no longer the one read. */
static void Editor_ScriptRefresh (void)
{
	const char *rel = Editor_WorldScript (NULL);
	if (!rel) rel = "";
	if (!strcmp (EditorScript_Registry ()->path, rel)) return;
	Editor_ScriptOpen ();
}
/* The node document (maps/<name>.nodes.json) goes with the map: it is read
 * when the map is opened and written when the map is saved. A file that
 * cannot be read is left alone, and not written over. */
static qboolean editor_nodes_unreadable;
#define EDITOR_MAX_NODES_FILE (4 * 1024 * 1024)
static void Editor_NodesOpen (const char *name)
{
	Editor_ScriptOpen (); /* before the nodes, so a field takes the script's kind */
	EditorNodeUI_Clear ();
	editor_nodes_unreadable = false;
	char path[MAX_OSPATH];
	if (!name || !*name || !Editor_MapPath (name, "nodes.json", path)) return;
	FILE *file = Sys_fopen (path, "rb");
	if (!file) return;
	char *data = NULL; long length = 0; qboolean ok = false;
	if (fseek (file, 0, SEEK_END) == 0 && (length = ftell (file)) >= 0 && length <= EDITOR_MAX_NODES_FILE && fseek (file, 0, SEEK_SET) == 0 && (data = malloc ((size_t)length + 1)))
		ok = fread (data, 1, (size_t)length, file) == (size_t)length;
	fclose (file);
	ok = ok && length > 0 && EditorNodeUI_SetText (data, (size_t)length);
	free (data);
	if (!ok) { editor_nodes_unreadable = true; Con_Printf ("Could not read %s as a node document; it will not be overwritten\n", path); }
	else Con_DPrintf ("Read %zu nodes from %s\n", EditorNodeUI_Document ()->num_nodes, path);
	EditorScript_Align (EditorNodeUI_Document ());
}
/* Writes the nodes of the map `name`, if there are any or they changed.
 * Returns whether a file was written. */
static qboolean Editor_NodesSave (const char *name)
{
	if (editor_nodes_unreadable) { Con_Printf ("maps/%s.nodes.json could not be read, so it was not overwritten\n", name); return false; }
	if (!EditorNodeUI_Document ()->num_nodes && !EditorNodeUI_Dirty ()) return false;
	char path[MAX_OSPATH], temp[MAX_OSPATH], *data = NULL; size_t size = 0;
	if (!Editor_MapPath (name, "nodes.json", path) || q_snprintf (temp, sizeof (temp), "%s.quiver-tmp", path) >= (int)sizeof (temp)) return false;
	if (!EditorNodeUI_GetText (&data, &size)) return false;
	Sys_remove (temp);
	qboolean ok = Editor_WriteChecked (temp, data, size, true) && Sys_rename (temp, path) == 0;
	if (!ok) Sys_remove (temp);
	free (data);
	if (ok) EditorNodeUI_MarkSaved ();
	return ok;
}
static qboolean Editor_Save (const char *name, qboolean overwrite)
{
	if (!Editor_ValidName (name)) { Editor_Status ("Choose a map name using letters, numbers, _ or -"); return false; }
	char path[MAX_OSPATH], temp[MAX_OSPATH], dir[MAX_OSPATH];
	if (!Editor_MapPath (name, "map", path) || q_snprintf (dir, sizeof (dir), "%s/maps", com_gamedir) >= (int)sizeof (dir))
	{ Editor_Status ("Map path is too long"); return false; }
	Sys_mkdir (dir);
	char *data = NULL; size_t size = 0;
	if (!(editor.sector_mode ? EditorSector_Serialize (&editor.sectors, &data, &size) : EditorMap_Serialize (&editor.map, &data, &size)))
	{ Editor_Status ("Could not serialize map"); return false; }
	qboolean same = *editor.name && !strcmp (editor.name, name), ok = false;
	if (!same && !(overwrite && Sys_FileType (path) != FS_ENT_NONE))
		ok = Editor_WriteChecked (path, data, size, true); /* never replaces a file by accident */
	else
	{
		for (unsigned i = 0; i < 100; ++i)
		{
			int n = q_snprintf (temp, sizeof (temp), "%s.quiver-tmp-%u", path, i);
			if (n < 0 || n >= (int)sizeof (temp)) break;
			if (Sys_FileType (temp) != FS_ENT_NONE) continue;
			if (!Editor_WriteChecked (temp, data, size, true)) break;
			ok = Sys_rename (temp, path) == 0;
			if (!ok) Sys_remove (temp);
			break;
		}
	}
	free (data);
	if (!ok) { Editor_Status ("Save failed: destination exists or cannot be written; original preserved"); return false; }
	q_strlcpy (editor.name, name, sizeof (editor.name)); editor.dirty = false; Editor_NoteRecent (name, true);
	Editor_Status (Editor_NodesSave (name) ? "Map and nodes saved" : "Map saved"); return true;
}
static void Editor_Enter (void)
{
	editor.playtesting = false;
	SvNodeSource_ClearOverride (); /* back in the editor, nothing keeps the playtest's nodes */
	Key_ClearStates ();
	key_dest = key_game;
	key_lines[edit_line][1] = 0;
	key_linepos = 1;
	Con_ClearNotify ();
	IN_Deactivate (true);
	EditorUI_SetActive (true);
}
static void Editor_ResetDocument (editor_map_t *next, const char *name, qboolean dirty)
{
	EditorMap_Free (&editor.map); Editor_FreeHistory (editor.undo, &editor.nundo); Editor_FreeHistory (editor.redo, &editor.nredo);
	EditorSector_Free (&editor.sectors); Editor_FreeSectorHistory (editor.sector_undo, &editor.nsector_undo); Editor_FreeSectorHistory (editor.sector_redo, &editor.nsector_redo);
	editor.sector_mode = false;
	editor.map = *next; memset (next, 0, sizeof (*next));
	editor.selected = editor.selected_point = -1; editor.has_map = true; editor.dirty = dirty; ++editor.revision;
	Editor_RebuildGeometry ();
	vec3_t focus;
	if (!Editor_GetSpawn (NULL, focus))
	{
		vec3_t mins, maxs;
		if (Editor_Bounds (NULL, 0, mins, maxs))
			for (int i = 0; i < 3; ++i) focus[i] = (mins[i] + maxs[i]) * 0.5f;
		else focus[0] = focus[1] = focus[2] = 0;
	}
	EditorUI_Focus (focus);
	q_strlcpy (editor.name, name ? name : "", sizeof (editor.name));
	Editor_NodesOpen (editor.name);
	Editor_Enter ();
}
static void Editor_ResetSectorDocument (editor_sector_map_t *next, const char *name, qboolean dirty)
{
	EditorMap_Free (&editor.map); Editor_FreeHistory (editor.undo, &editor.nundo); Editor_FreeHistory (editor.redo, &editor.nredo);
	EditorSector_Free (&editor.sectors); Editor_FreeSectorHistory (editor.sector_undo, &editor.nsector_undo); Editor_FreeSectorHistory (editor.sector_redo, &editor.nsector_redo);
	editor.sector_mode = true;
	editor.sectors = *next; memset (next, 0, sizeof (*next));
	editor.selected = editor.selected_point = -1; editor.has_map = true; editor.dirty = dirty; ++editor.revision;
	Editor_RebuildGeometry ();
	vec3_t focus;
	if (!Editor_GetSpawn (NULL, focus))
	{
		vec3_t mins, maxs;
		if (Editor_Bounds (NULL, 0, mins, maxs))
			for (int i = 0; i < 3; ++i) focus[i] = (mins[i] + maxs[i]) * 0.5f;
		else focus[0] = focus[1] = focus[2] = 0;
	}
	EditorUI_Focus (focus);
	q_strlcpy (editor.name, name ? name : "", sizeof (editor.name));
	Editor_NodesOpen (editor.name);
	Editor_Enter ();
}
static qboolean Editor_NewBrushDocument (void)
{
	editor_map_t next = {0};
	const double boxes[6][2][3] = {
		{{-288,-288,-32},{288,288,0}}, {{-288,-288,256},{288,288,288}},
		{{-288,-288,0},{-256,288,256}}, {{256,-288,0},{288,288,256}},
		{{-256,-288,0},{256,-256,256}}, {{-256,256,0},{256,288,256}}};
	if (!EditorMap_Init (&next)) return false;
	for (int i = 0; i < 6; ++i)
		if (!EditorMap_AddBox (&next, 0, boxes[i][0], boxes[i][1], editor_texture.string, NULL)) { EditorMap_Free (&next); return false; }
	size_t entity;
	if (!EditorMap_AddEntity (&next, "info_player_start", &entity) || !EditorMap_SetProperty (&next.entities[entity], "origin", "0 0 32"))
	{ EditorMap_Free (&next); return false; }
	if (!EditorMap_AddEntity (&next, "light", &entity) || !EditorMap_SetProperty (&next.entities[entity], "origin", "0 0 192") ||
		!EditorMap_SetProperty (&next.entities[entity], "light", "400"))
	{ EditorMap_Free (&next); return false; }
	Editor_ResetDocument (&next, "", true); Editor_Status ("New sealed room; use editor_save <name> to save"); return true;
}
static qboolean Editor_NewDocument (void)
{
	editor_sector_map_t next = {0};
	const double mins[3] = {-256, -256, 0}, maxs[3] = {256, 256, 256};
	char error[256] = ""; size_t entity;
	if (!EditorSector_Init (&next) || !EditorSector_AddBox (&next, mins, maxs, editor_texture.string, NULL, error, sizeof (error)) ||
		!EditorMap_AddEntity (&next.entities, "info_player_start", &entity) || !EditorMap_SetProperty (&next.entities.entities[entity], "origin", "0 0 32") ||
		!EditorMap_AddEntity (&next.entities, "light", &entity) || !EditorMap_SetProperty (&next.entities.entities[entity], "origin", "0 0 192") ||
		!EditorMap_SetProperty (&next.entities.entities[entity], "light", "400"))
	{
		EditorSector_Free (&next); if (*error) Editor_Status (error); return false;
	}
	Editor_ResetSectorDocument (&next, "", true); Editor_Status ("New 3D sector map; use editor_save <name> to save"); return true;
}
static qboolean Editor_Open (const char *name)
{
	if (!Editor_ValidName (name)) { Editor_Status ("Map name may contain only letters, numbers, _ and -"); return false; }
	char path[MAX_OSPATH], error[256] = "";
	if (!Editor_MapPath (name, "map", path)) { Editor_Status ("Map path is too long"); return false; }
	FILE *file = Sys_fopen (path, "rb");
	if (!file) { Editor_NoteRecent (name, false); Editor_Status ("Could not open source map"); return false; }
	if (fseek (file, 0, SEEK_END) || ftell (file) < 0) { fclose (file); Editor_Status ("Could not read source map"); return false; }
	long length = ftell (file);
	if ((unsigned long)length > EDITOR_MAX_SOURCE || fseek (file, 0, SEEK_SET)) { fclose (file); Editor_Status ("Source map is too large"); return false; }
	char *data = malloc ((size_t)length + 1);
	if (!data) { fclose (file); Editor_Status ("Out of memory reading map"); return false; }
	qboolean ok = fread (data, 1, (size_t)length, file) == (size_t)length;
	fclose (file); data[length] = 0;
	if (ok && EditorSector_IsFormat (data, (size_t)length))
	{
		editor_sector_map_t next = {0};
		ok = EditorSector_Parse (&next, data, (size_t)length, error, sizeof (error));
		free (data);
		if (!ok) { EditorSector_Free (&next); Editor_Status ("Could not parse sector map; see console"); if (*error) Con_Printf ("%s\n", error); return false; }
		Editor_ResetSectorDocument (&next, name, false); Editor_NoteRecent (name, true); Editor_Status ("Sector map opened"); return true;
	}
	editor_map_t next = {0};
	if (ok) ok = EditorMap_Parse (&next, data, (size_t)length, error, sizeof (error));
	free (data);
	if (!ok) { EditorMap_Free (&next); Editor_Status ("Could not parse source map; see console"); if (*error) Con_Printf ("%s\n", error); return false; }
	Editor_ResetDocument (&next, name, false); Editor_NoteRecent (name, true); Editor_Status ("Source map opened"); return true;
}
static qboolean Editor_PlaytestOutputExists (void)
{
	FILE *file = Sys_fopen (editor.bsp_path, "rb");
	if (!file) return false;
	qboolean ok = fseek (file, 0, SEEK_END) == 0 && ftell (file) >= 124;
	fclose (file); return ok;
}
static qboolean Editor_CopyFile (const char *source, const char *destination)
{
	FILE *in = Sys_fopen (source, "rb"), *out;
	if (!in) return false;
	out = Sys_fopen (destination, "wb");
	if (!out) { fclose (in); return false; }
	char data[16384]; size_t n; qboolean ok = true;
	while ((n = fread (data, 1, sizeof (data), in)) != 0)
		if (fwrite (data, 1, n, out) != n) { ok = false; break; }
	if (ferror (in)) ok = false;
	if (fclose (out)) ok = false;
	fclose (in);
	if (!ok) Sys_remove (destination);
	return ok;
}
static qboolean Editor_StartScriptBuild (void)
{
	char base[MAX_OSPATH], tool[MAX_OSPATH], qcc[MAX_OSPATH], qcsource[MAX_OSPATH], source[MAX_OSPATH], error[256] = "";
	if (!EditorTools_GetSelfPath (host_parms->argv[0], base, sizeof (base))) return false;
	char *slash = strrchr (base, '/');
#ifdef _WIN32
	char *backslash = strrchr (base, '\\'); if (!slash || (backslash && backslash > slash)) slash = backslash;
#endif
	if (!slash) { Editor_Status ("Cannot locate script tools beside the executable"); return false; }
	slash[1] = 0;
#ifdef _WIN32
	const char *suffix = ".exe";
#else
	const char *suffix = "";
#endif
	if (q_snprintf (tool, sizeof (tool), "%squiverscript%s", base, suffix) >= (int)sizeof (tool) ||
		q_snprintf (qcc, sizeof (qcc), "%sfteqcc%s", base, suffix) >= (int)sizeof (qcc) ||
		q_snprintf (qcsource, sizeof (qcsource), "%sid1-quakec", base) >= (int)sizeof (qcsource) ||
		q_snprintf (source, sizeof (source), "%s/%s", com_gamedir, editor.script_path) >= (int)sizeof (source) ||
		q_snprintf (editor.script_package, sizeof (editor.script_package), "%s/%s", COM_GetWriteRoot (), editor.build_name) >= (int)sizeof (editor.script_package) ||
		q_snprintf (editor.script_snapshot, sizeof (editor.script_snapshot), "%s/project.qs", editor.script_package) >= (int)sizeof (editor.script_snapshot))
	{ Editor_Status ("Script build path is too long"); return false; }
	if (Sys_FileType (tool) != FS_ENT_FILE || Sys_FileType (qcc) != FS_ENT_FILE || Sys_FileType (qcsource) != FS_ENT_DIRECTORY)
	{ Editor_Status ("QuiverScript tools are missing beside the executable"); return false; }
	if (Sys_FileType (editor.script_package) != FS_ENT_NONE)
	{ Editor_Status ("Script playtest directory already exists"); return false; }
	Sys_mkdir (editor.script_package);
	if (!Editor_CopyFile (source, editor.script_snapshot))
	{ Editor_Status ("Could not read world script in the current game directory"); return false; }
	const char *args[] = {tool, "build", "--script", editor.script_snapshot, "--game-dir", editor.script_package,
		"--qcc", qcc, "--qc-source", qcsource, NULL};
	editor.process = Editor_ProcessStart (args, error, sizeof (error));
	if (!editor.process)
	{ Editor_Status ("Could not start QuiverScript compiler"); if (*error) Con_Printf ("%s\n", error); return false; }
	editor.build_stage = EDITOR_BUILD_SCRIPT;
	Editor_Status ("Compiling world script...");
	return true;
}
/* The canonical game list uses semicolons as separators, not shell syntax.
 * Validate bounds before publishing any pointers into the caller's storage. */
static const char *Editor_AppendGameDirectories (const char *names, char *storage, size_t storage_size,
	const char **args, size_t capacity, size_t *argc)
{
	if (!names || !storage || !storage_size || !args || !argc || *argc>capacity) return "Invalid playtest game directory arguments";
	size_t length=strlen(names),games=length?1:0;
	if(length>=storage_size)return "Original game directory list is too long for scripted playtest";
	for(size_t i=0;i<length;++i)
		if(names[i]==';')
		{
			if(!i || i+1==length || names[i-1]==';')return "Original game directory list contains an empty name";
			++games;
		}
	if(games>(capacity-*argc)/2)return "Too many original game directories for scripted playtest";
	memcpy(storage,names,length+1);
	char *name=storage;
	for(size_t i=0;i<games;++i)
	{
		char *separator=strchr(name,';');if(separator)*separator=0;
		args[(*argc)++]="-game";args[(*argc)++]=name;
		if(separator)name=separator+1;
	}
	return NULL;
}
/* The editor's nodes as the playtest should see them: the document in memory,
 * saved or not. NULL if there are none. Free the result. */
static char *Editor_PlaytestNodes (size_t *size)
{
	char *data = NULL;
	if (!EditorNodeUI_Document ()->num_nodes || !EditorNodeUI_GetText (&data, size)) return NULL;
	return data;
}

static qboolean Editor_IsPlaytestRenderSetting (const cvar_t *var)
{
	static const char *const families[] = {
		"vid", "r_radiance", "r_godrays", "r_lensflare", "r_dof", "r_ssao", "r_bloom", "r_tent"
	};
	static const char *const settings[] = {
		"host_maxfps", "r_width", "r_height", "r_upscalefilter", "gamma", "contrast"
	};
	if (!(var->flags & (CVAR_ARCHIVE | CVAR_ARCHIVE_GAME)) || (var->flags & CVAR_USERDEFINED))
		return false;
	for (size_t i = 0; i < countof (families); ++i)
	{
		const size_t length = strlen (families[i]);
		if (!strncmp (var->name, families[i], length) && (var->name[length] == '\0' || var->name[length] == '_'))
			return true;
	}
	for (size_t i = 0; i < countof (settings); ++i)
		if (!strcmp (var->name, settings[i]))
			return true;
	return false;
}

static qboolean Editor_WritePlaytestRenderSettings (void)
{
	char path[MAX_OSPATH];
	if (q_snprintf (path, sizeof (path), "%s/%s", editor.script_package, EDITOR_PLAYTEST_RENDER_CONFIG) >= (int)sizeof (path))
		return false;
	FILE *file = Sys_fopen (path, "wb");
	if (!file)
		return false;

	for (const cvar_t *var = Cvar_FindVarAfter ("", 0); var; var = var->next)
	{
		if (!Editor_IsPlaytestRenderSetting (var))
			continue;
		const char *value = var->string;
		char numeric[64];
		/* These settings are numeric. Keep their spelling when it fits a config line. */
		if (strlen (value) >= 256 || strpbrk (value, "\"\r\n"))
		{
			q_snprintf (numeric, sizeof (numeric), "%.9g", var->value);
			value = numeric;
		}
		if (fprintf (file, "%s \"%s\"\n", var->name, value) < 0)
			break;
	}
	qboolean ok = !ferror (file);
	if (fclose (file) != 0)
		ok = false;
	if (!ok)
		Sys_remove (path);
	return ok;
}

static qboolean Editor_LaunchScriptPlaytest (void)
{
	char self[MAX_OSPATH], maps[MAX_OSPATH], destination[MAX_OSPATH], error[256] = "";
	if (!EditorTools_GetSelfPath (host_parms->argv[0], self, sizeof (self)) ||
		q_snprintf (maps, sizeof (maps), "%s/maps", editor.script_package) >= (int)sizeof (maps) ||
		q_snprintf (destination, sizeof (destination), "%s/%s.bsp", maps, editor.build_name) >= (int)sizeof (destination))
	{ Editor_Status ("Script playtest path is too long"); return false; }
	Sys_mkdir (maps);
	if (!Editor_CopyFile (editor.bsp_path, destination))
	{ Editor_Status ("Could not copy the map into the script package"); return false; }
	/* The playtest is another process, so the nodes go beside the map in its
	 * package, where its server looks for them. */
	size_t node_size = 0; char *nodes = Editor_PlaytestNodes (&node_size);
	if (nodes)
	{
		char node_path[MAX_OSPATH];
		if (q_snprintf (node_path, sizeof (node_path), "%s/%s.nodes.json", maps, editor.build_name) >= (int)sizeof (node_path) ||
			!Editor_WriteChecked (node_path, nodes, node_size, false))
			Con_Printf ("The playtest will not have the map's nodes: could not write them to its package\n");
		free (nodes);
	}
	const char *args[MAX_NUM_ARGVS + 1]; size_t argc = 0; char original_games[1024];
	args[argc++] = self; args[argc++] = "-basedir"; args[argc++] = com_basedir;
	args[argc++] = "-userdir"; args[argc++] = host_parms->userdir;
	/* Reserve final package, playtest controls, optional flags and terminator.
	 * Earlier mods retain their normal search order; generated progs.dat wins. */
	const char *game_error=Editor_AppendGameDirectories(COM_GetGameNames(false),original_games,sizeof(original_games),
		args,countof(args)-10,&argc);
	if(game_error){Editor_Status(game_error);return false;}
	if (!Editor_WritePlaytestRenderSettings ())
	{ Editor_Status ("Could not save playtest render settings"); return false; }
	args[argc++] = "-game"; args[argc++] = editor.build_name;
	args[argc++] = "-quiver-editor-playtest"; args[argc++] = editor.build_name;
	args[argc++] = "-quiver-playtest-edicts"; args[argc++] = max_edicts.string;
	args[argc++] = EDITOR_PLAYTEST_RENDER_OPTION;
	if (COM_CheckParm ("-nosound")) args[argc++] = "-nosound";
	if (COM_CheckParm ("-nojoy")) args[argc++] = "-nojoy";
	args[argc] = NULL;
	editor.play_process = Editor_ProcessStart (args, error, sizeof (error));
	if (!editor.play_process)
	{ Editor_Status ("Could not launch scripted playtest"); if (*error) Con_Printf ("%s\n", error); return false; }
	Editor_Status ("Scripted playtest started; press F9 in its window to return");
	return true;
}
static void Editor_LaunchPlaytest (void)
{
	if (!Editor_PlaytestOutputExists ()) { Editor_Status ("Compiled BSP is missing or incomplete"); return; }
	if (*editor.script_path) { Editor_LaunchScriptPlaytest (); return; }
	char command[128]; q_snprintf (command, sizeof (command), "map %s\n", editor.build_name);
	/* The server has no file for the temporary name: it takes the nodes from
	 * memory (sv_node_source.h) when that map starts. */
	size_t node_size = 0; char *nodes = Editor_PlaytestNodes (&node_size);
	if (!SvNodeSource_SetOverride (editor.build_name, nodes, node_size)) Con_Printf ("The playtest will not have the map's nodes: out of memory\n");
	free (nodes);
	editor.playtesting = true;
	EditorUI_SetActive (false); Cbuf_AddText (command); Editor_Status ("Starting playtest; press F9 to resume editing");
}
static qboolean Editor_CreateBuildPaths (const char *data, size_t length)
{
	char dir[MAX_OSPATH];
	if (q_snprintf (dir, sizeof (dir), "%s/maps", com_gamedir) >= (int)sizeof (dir)) return false;
	Sys_mkdir (dir);
	for (unsigned attempt = 0; attempt < 1000; ++attempt)
	{
		q_snprintf (editor.build_name, sizeof (editor.build_name), "__quiver_editor_%u_%u", (unsigned)time (NULL), ++editor.build_serial);
		if (!Editor_MapPath (editor.build_name, "map", editor.source_path) || !Editor_MapPath (editor.build_name, "bsp", editor.bsp_path)) return false;
		if (Sys_FileType (editor.bsp_path) != FS_ENT_NONE) continue;
		if (!Editor_WriteChecked (editor.source_path, data, length, true)) continue;
		/* Reserve the output as well so no existing BSP can be replaced. */
		if (!Editor_WriteChecked (editor.bsp_path, "", 0, true)) { Sys_remove (editor.source_path); continue; }
		return true;
	}
	return false;
}
/* Only the compiler snapshot receives this fallback; the user's source is unchanged. */
static qboolean Editor_ApplyDefaultWad (editor_map_t *map)
{
	if (!map->num_entities) return false;
	const char *wad = EditorMap_GetProperty (&map->entities[0], "wad");
	const char *alt = EditorMap_GetProperty (&map->entities[0], "_wad");
	if ((wad && *wad) || (alt && *alt)) return true;
#ifdef USE_SDL3
	const char *base = SDL_GetBasePath ();
#else
	char *base = SDL_GetBasePath ();
#endif
	char path[MAX_OSPATH];
	qboolean found = base && q_snprintf (path, sizeof (path), "%seditor_defaults.wad", base) < (int)sizeof (path) && Sys_FileType (path) == FS_ENT_FILE;
#ifndef USE_SDL3
	SDL_free (base);
#endif
	if (!found) return true; /* A custom compiler may have its own texture setup. */
	for (char *p = path; *p; ++p) if (*p == '\\') *p = '/';
	return EditorMap_SetProperty (&map->entities[0], "wad", path);
}
static void Editor_DropBuildExtras (void)
{
	free (editor.static_model_lump); editor.static_model_lump = NULL; editor.static_model_lump_bytes = 0;
	free (editor.texture_name_lump); editor.texture_name_lump = NULL; editor.texture_name_lump_bytes = 0;
	free (editor.texture_emission_lump); editor.texture_emission_lump = NULL; editor.texture_emission_lump_bytes = 0;
	free (editor.sharp_edge_lump); editor.sharp_edge_lump = NULL; editor.sharp_edge_lump_bytes = 0;
	if (*editor.texture_wad_path) { Sys_remove (editor.texture_wad_path); editor.texture_wad_path[0] = 0; }
}
/* The compiler holds a texture's name in 16 bytes and reads textures only
 * from WAD files. Give a copy of the sector document names it can hold, and
 * write a WAD with a texture, under those names, for every material that is
 * an image file. wads receives the WAD files the compiler should read,
 * separated by semicolons; the lump kept in the session records the full
 * names for the engine. A material the library does not know is left to the
 * compiler to report. */
/* The compiler looks for a WAD it is given a relative path to beside the
 * map, not where the game runs, so it is told where each one really is. */
static qboolean Editor_AbsolutePath (const char *path, char *out, size_t out_size)
{
#ifdef _WIN32
	if (!_fullpath (out, path, out_size)) return false;
#else
	char resolved[PATH_MAX];
	if (!realpath (path, resolved) || q_strlcpy (out, resolved, out_size) >= out_size) return false;
#endif
	for (char *p = out; *p; ++p) if (*p == '\\') *p = '/';
	return true;
}
/* A material and a multiple of its light that faces of the map give. */
typedef struct
{
	size_t material; /* index in the document's materials */
	float  scale;
} editor_lit_variant_t;
static size_t Editor_MaterialIndex (const editor_sector_map_t *map, const char *material)
{
	for (size_t i = 0; i < map->num_materials; ++i) if (map->materials[i] == material) return i;
	return map->num_materials;
}
static size_t Editor_FindVariant (const editor_lit_variant_t *variants, size_t count, size_t material, float scale)
{
	for (size_t k = 0; k < count; ++k) if (variants[k].material == material && variants[k].scale == scale) return k;
	return count;
}
/* Prepare a copy of the document's materials for the compiler, which knows
 * textures by names of 15 characters and reads them from WAD files: every
 * material gets its compiled name, those that are image files are written
 * to a WAD of the build's own (generated, empty if there are none), and
 * wads lists the WAD files the others are in. The compiler prefers the
 * last file in its list that has a texture. A face that gives a multiple of
 * its material's light is compiled under a texture of its own, a copy of
 * the material's picture, so that the compiler keeps it apart; the
 * Q_TEXTURE_EMISSION lump says how much light each such texture gives. */
static qboolean Editor_StageMaterials (editor_sector_map_t *staged, char *wads, size_t wads_size, char *generated, size_t generated_size,
	char *error, size_t error_size)
{
	const editor_materials_t *library = EditorMaterialAssets_Library ();
	const size_t count = staged->num_materials;
	size_t nfaces = 0, nvariants = 0;
	for (size_t s = 0; s < staged->num_sectors; ++s) nfaces += staged->sectors[s].num_faces;
	editor_lit_variant_t *variants = nfaces ? calloc (nfaces, sizeof (*variants)) : NULL;
	for (size_t s = 0; variants && s < staged->num_sectors; ++s)
		for (size_t f = 0; f < staged->sectors[s].num_faces; ++f)
		{
			const editor_sector_face_t *face = &staged->sectors[s].faces[f];
			const double emission = EditorSector_FaceEmission (face);
			const size_t material = Editor_MaterialIndex (staged, face->material);
			/* A nodraw face is not drawn, so it has no light to give. */
			if (emission == 1 || material == count || EditorMaterials_IsNodraw (face->material)) continue;
			if (Editor_FindVariant (variants, nvariants, material, (float)emission) == nvariants)
				variants[nvariants++] = (editor_lit_variant_t){material, (float)emission};
		}
	const size_t total = count + nvariants;
	qtn_entry_t *entries = total ? calloc (total, sizeof (*entries)) : NULL;
	const char **stand_ins = total ? calloc (total, sizeof (*stand_ins)) : NULL, **names = total ? calloc (total, sizeof (*names)) : NULL;
	char (*variant_names)[QTN_FULL_MAX] = nvariants ? calloc (nvariants, sizeof (*variant_names)) : NULL;
	qte_entry_t *lit = nvariants ? calloc (nvariants, sizeof (*lit)) : NULL;
	editor_wad_texture_t *textures = total ? calloc (total, sizeof (*textures)) : NULL;
	uint8_t **pictures = total ? calloc (total, sizeof (*pictures)) : NULL, *wad = NULL, palette[768];
	size_t ntextures = 0, wad_bytes = 0;
	qboolean ok = false;
	*wads = *generated = 0;
	if ((nfaces && !variants) || (total && (!entries || !stand_ins || !names || !textures || !pictures)) || (nvariants && (!variant_names || !lit)))
	{ q_strlcpy (error, "Out of memory preparing materials", error_size); goto done; }
	/* A document written by hand may have what the editor refuses to apply.
	 * A liquid on a prop is valid; only a world sector would leak. */
	for (size_t s = 0; s < staged->num_sectors; ++s)
		for (size_t f = 0; f < staged->sectors[s].num_faces; ++f)
			if (!EditorSector_LiquidAllowed (staged, s, staged->sectors[s].faces[f].material))
			{
				q_snprintf (error, error_size, "%s is a liquid on a world sector; make that sector a prop",
					staged->sectors[s].faces[f].material);
				goto done;
			}
	/* A lit face's texture is named for the stand-in choice as the material
	 * and its multiple, so that it is unlike every other; its full name is
	 * then the material's own, which is what the game looks for. */
	for (size_t i = 0; i < count; ++i) names[i] = staged->materials[i];
	for (size_t k = 0; k < nvariants; ++k)
	{
		const char *material = staged->materials[variants[k].material];
		if (q_snprintf (variant_names[k], sizeof (variant_names[k]), "%s@%.9g", material, variants[k].scale) >= (int)sizeof (variant_names[k]))
		{ q_snprintf (error, error_size, "%s has too long a name for a face to give a multiple of its light", material); goto done; }
		names[count + k] = variant_names[k];
	}
	if (!QTN_Assign (names, total, entries)) { q_strlcpy (error, "Could not name the map's materials for the compiler", error_size); goto done; }
	/* nodraw reaches the compiler as skip, whose faces it deletes while the
	 * brush still blocks and seals. A material named skip already is one;
	 * nodraw then shares its name. */
	for (size_t i = 0; i < count; ++i)
		if (EditorMaterials_IsNodraw (entries[i].full_name))
			q_strlcpy (entries[i].short_name, EDITOR_MATERIAL_NODRAW_COMPILED, sizeof (entries[i].short_name));
	for (size_t k = 0; k < nvariants; ++k)
	{
		q_strlcpy (entries[count + k].full_name, staged->materials[variants[k].material], sizeof (entries[count + k].full_name));
		q_strlcpy (lit[k].short_name, entries[count + k].short_name, sizeof (lit[k].short_name));
		lit[k].scale = variants[k].scale;
	}
	/* Every stand-in becomes one of the copy's names before any face is
	 * repointed: adding a name never moves the others. */
	for (size_t i = 0; i < total; ++i)
		if (!(stand_ins[i] = EditorSector_Material (staged, entries[i].short_name))) { q_strlcpy (error, "Out of memory preparing materials", error_size); goto done; }
	for (size_t s = 0; s < staged->num_sectors; ++s)
		for (size_t f = 0; f < staged->sectors[s].num_faces; ++f)
		{
			editor_sector_face_t *face = &staged->sectors[s].faces[f];
			const size_t i = Editor_MaterialIndex (staged, face->material);
			if (i >= count) continue;
			const double emission = EditorSector_FaceEmission (face);
			const size_t k = emission == 1 ? nvariants : Editor_FindVariant (variants, nvariants, i, (float)emission);
			face->material = k < nvariants ? stand_ins[count + k] : stand_ins[i];
		}
	EditorMaterialAssets_Palette (palette);
	for (size_t i = 0; i < total; ++i)
	{
		const editor_material_t *material = EditorMaterials_Find (library, entries[i].full_name);
		if (!material) continue;
		/* nodraw's picture is the WAD's skip, unless a material of that name gives it. */
		if (EditorMaterials_IsNodraw (entries[i].full_name))
		{
			qboolean taken = false;
			for (size_t j = 0; j < total && !taken; ++j)
				taken = j != i && !strcmp (entries[j].short_name, EDITOR_MATERIAL_NODRAW_COMPILED);
			if (taken) continue;
		}
		/* A lit face's copy is always written: its name is in no WAD. */
		const qboolean variant = i >= count;
		if (!variant && !(material->sources & EDITOR_MATERIAL_IMAGE) && (material->sources & EDITOR_MATERIAL_WAD))
		{
			/* Already a WAD texture: the compiler reads that WAD itself. */
			char where[MAX_OSPATH];
			if (!Editor_AbsolutePath (material->wad, where, sizeof (where)))
			{ Con_Printf ("Editor: could not find %s; the map will have no texture for %s\n", material->wad, material->name); continue; }
			if (!strstr (wads, where) && strlen (wads) + strlen (where) + 2 < wads_size)
			{ if (*wads) q_strlcat (wads, ";", wads_size); q_strlcat (wads, where, wads_size); }
			continue;
		}
		editor_wad_texture_t *texture = &textures[ntextures];
		if (!(pictures[ntextures] = EditorMaterialAssets_Picture (material, &texture->width, &texture->height)))
		{ Con_Printf ("Editor: could not read %s; the map will have no texture for it\n", material->name); continue; }
		q_strlcpy (texture->name, entries[i].short_name, sizeof (texture->name));
		texture->rgba = pictures[ntextures];
		/* A material with a picture file is laid as the editor shows it, by
		 * the size its picture is compiled at, even when a map compiled
		 * before has it inside: that map's copy is no reason to lay it at
		 * the picture's full size, which made it repeat that many units. */
		const qboolean own_size = !(material->sources & EDITOR_MATERIAL_IMAGE) &&
			((material->sources & EDITOR_MATERIAL_BSP) || (variant && (material->sources & EDITOR_MATERIAL_WAD)));
		if (own_size && texture->width >= 16 && texture->height >= 16 &&
			texture->width <= 4096 && texture->height <= 4096 && !(texture->width % 16) && !(texture->height % 16))
		{
			/* A map's texture was compiled at its own size, as is a WAD's;
			 * keep it so that the face alignment the editor showed stays true. */
			texture->tile_width = texture->width; texture->tile_height = texture->height;
		}
		else EditorMaterials_TileSize (texture->width, texture->height, &texture->tile_width, &texture->tile_height);
		++ntextures;
	}
	/* The game is told each material's name as its files are spelled. */
	for (size_t i = 0; i < total; ++i)
	{
		const editor_material_t *material = EditorMaterials_Find (library, entries[i].full_name);
		if (material) EditorMaterials_GameName (material, entries[i].full_name);
	}
	if (ntextures)
	{
		char dir[MAX_OSPATH], path[MAX_OSPATH] = "";
		if (!EditorMaterials_BuildWad (textures, ntextures, palette, &wad, &wad_bytes) ||
			q_snprintf (dir, sizeof (dir), "%s/maps", com_gamedir) >= (int)sizeof (dir))
		{ q_strlcpy (error, "Could not build the map's textures for the compiler", error_size); goto done; }
		Sys_mkdir (dir);
		qboolean written = false;
		for (unsigned attempt = 0; attempt < 1000 && !written; ++attempt)
		{
			if (q_snprintf (path, sizeof (path), "%s/__quiver_editor_%u_%u_textures.wad", dir, (unsigned)time (NULL), ++editor.build_serial) >= (int)sizeof (path)) break;
			written = Editor_WriteChecked (path, (const char *)wad, wad_bytes, true);
		}
		if (written) q_strlcpy (editor.texture_wad_path, path, sizeof (editor.texture_wad_path));
		if (!written || !Editor_AbsolutePath (path, generated, generated_size))
		{ q_strlcpy (error, "Could not write the map's textures for the compiler", error_size); goto done; }
	}
	if (!QTN_Encode (entries, total, &editor.texture_name_lump, &editor.texture_name_lump_bytes) ||
		!QTE_Encode (lit, nvariants, &editor.texture_emission_lump, &editor.texture_emission_lump_bytes))
	{ q_strlcpy (error, "Out of memory preparing materials", error_size); goto done; }
	ok = true;
done:
	for (size_t i = 0; pictures && i < total; ++i) free (pictures[i]);
	free (pictures); free (textures); free (stand_ins); free (names); free (entries); free (wad);
	free (variant_names); free (lit); free (variants);
	return ok;
}
/* One flag for each sector: a prop with a face of a cutout material, one
 * whose material file has an opacity image, is compiled as a fence. NULL
 * when there are no sectors or memory ran out, which compiles none so. */
static bool *Editor_FenceSectors (const editor_sector_map_t *map)
{
	const editor_materials_t *library = EditorMaterialAssets_Library ();
	bool *fences = map->num_sectors ? calloc (map->num_sectors, sizeof (*fences)) : NULL;
	for (size_t s = 0; fences && s < map->num_sectors; ++s)
		for (size_t f = 0; map->sectors[s].prop_type != EDITOR_SECTOR_WORLD && !fences[s] && f < map->sectors[s].num_faces; ++f)
		{
			const editor_material_t *material = EditorMaterials_Find (library, map->sectors[s].faces[f].material);
			fences[s] = material && (material->sources & EDITOR_MATERIAL_CUTOUT);
		}
	return fences;
}
/* A sector document as the compiler's brushes, with its materials staged. */
static qboolean Editor_CompileSectors (editor_map_t *build, char *error, size_t error_size)
{
	editor_sector_map_t staged = {0}; char wads[2048], generated[MAX_OSPATH];
	if (!EditorSector_Clone (&staged, &editor.sectors)) { q_strlcpy (error, "Out of memory preparing the map", error_size); return false; }
	/* Before staging, which gives the faces the compiler's short names. */
	bool *fences = Editor_FenceSectors (&staged);
	qboolean ok = Editor_StageMaterials (&staged, wads, sizeof (wads), generated, sizeof (generated), error, error_size) &&
		EditorSector_CompileFences (&staged, fences, build, error, error_size);
	free (fences);
	EditorSector_Free (&staged);
	if (!ok || (!*wads && !*generated) || !build->num_entities) return ok;
	/* The compiler prefers the last file in its list, so the list runs from
	 * the least wanted to the most: the editor's own texture (which
	 * Editor_ApplyDefaultWad adds only to a map that names no WAD, and this
	 * map now does), the WAD files materials are in, the list the map
	 * itself names, and the image files as the build's own WAD. */
	const char *named = EditorMap_GetProperty (&build->entities[0], "wad");
	char list[4096], fallback[MAX_OSPATH] = "";
#ifdef USE_SDL3
	const char *base = SDL_GetBasePath ();
#else
	char *base = SDL_GetBasePath ();
#endif
	if (base && q_snprintf (fallback, sizeof (fallback), "%seditor_defaults.wad", base) < (int)sizeof (fallback) && Sys_FileType (fallback) == FS_ENT_FILE)
	{ for (char *p = fallback; *p; ++p) if (*p == '\\') *p = '/'; }
	else fallback[0] = 0;
#ifndef USE_SDL3
	SDL_free (base);
#endif
	const char *parts[4] = {strstr (wads, fallback) ? "" : fallback, wads, named ? named : "", generated};
	size_t used = 0;
	list[0] = 0;
	for (size_t i = 0; i < 4; ++i)
	{
		if (!*parts[i]) continue;
		const int written = q_snprintf (list + used, sizeof (list) - used, "%s%s", used ? ";" : "", parts[i]);
		if (written < 0 || (size_t)written >= sizeof (list) - used) { q_strlcpy (error, "The map's list of WAD files is too long", error_size); return false; }
		used += (size_t)written;
	}
	return EditorMap_SetProperty (&build->entities[0], "wad", list);
}
/* A leaked map has no portal file: VIS cannot run, but lighting and play can.
 * Skip the stage instead of calling the whole build a failure. */
static qboolean Editor_HasPortals (void)
{
	char path[MAX_OSPATH];
	q_strlcpy (path, editor.bsp_path, sizeof (path));
	char *dot = strrchr (path, '.');
	if (dot) *dot = 0;
	if (strlen (path) + 5 >= sizeof (path)) return false;
	q_strlcat (path, ".prt", sizeof (path));
	/* bsp_path is a real filesystem path. COM_FileExists searches the game
	 * directories and cannot resolve an absolute path, so ask the OS. */
	return Sys_FileType (path) == FS_ENT_FILE;
}
static qboolean Editor_StartStage (editor_build_stage_t stage)
{
	char self[MAX_OSPATH], error[256] = "";
	if (!EditorTools_Available () || !EditorTools_GetSelfPath (host_parms->argv[0], self, sizeof (self)))
	{
		Editor_Status ("Embedded map tools are unavailable in this build");
		return false;
	}
	const char *qbsp[] = {self, EDITOR_TOOLS_WORKER_OPTION, "qbsp", "-nopercent", editor.source_path, editor.bsp_path, NULL};
	const char *qbsp_sector[] = {self, EDITOR_TOOLS_WORKER_OPTION, "qbsp", "-nopercent", "-bsp2", editor.source_path, editor.bsp_path, NULL};
	const char *custom[] = {editor_qbsp.string, editor.source_path, editor.bsp_path, NULL};
	const char *custom_sector[] = {editor_qbsp.string, "-bsp2", editor.source_path, editor.bsp_path, NULL};
	const char *vis[] = {self, EDITOR_TOOLS_WORKER_OPTION, "vis", "-threads", "4", editor.bsp_path, NULL};
	const char *light[] = {self, EDITOR_TOOLS_WORKER_OPTION, "light", "-threads", "4", editor.bsp_path, NULL};
	const char *const *args = stage == EDITOR_BUILD_QBSP ? (*editor_qbsp.string ? (editor.sector_mode ? custom_sector : custom) :
		(editor.sector_mode ? qbsp_sector : qbsp)) : stage == EDITOR_BUILD_VIS ? vis : light;
	editor.process = Editor_ProcessStart (args, error, sizeof (error));
	if (!editor.process)
	{
		Editor_Status (stage == EDITOR_BUILD_QBSP ? "Could not start QBSP" : stage == EDITOR_BUILD_VIS ? "Could not start VIS" : "Could not start LIGHT");
		if (*error) Con_Printf ("%s\n", error);
		return false;
	}
	editor.build_stage = stage;
	editor_stage_start = Sys_DoubleTime ();
	if (stage == EDITOR_BUILD_VIS) Editor_Status ("Calculating visibility...");
	else if (stage == EDITOR_BUILD_LIGHT) Editor_Status ("Calculating lighting...");
	return true;
}
/* A BSPX lump of world-space endpoint pairs for the sector edges marked
 * hard. The renderer reads it when it builds smooth world normals. */
static qboolean Editor_PrepareSharpEdges (const editor_sector_map_t *sectors, uint8_t **out, size_t *bytes, char *error, size_t error_size)
{
	*out = NULL; *bytes = 0;
	if (!sectors || !sectors->num_sharp_edges) return true;
	if (sectors->num_sharp_edges > (SIZE_MAX - 8) / 24) { q_strlcpy (error, "Too many sharp edges", error_size); return false; }
	const size_t length = 8 + sectors->num_sharp_edges * 24;
	uint8_t *data = malloc (length);
	if (!data) { q_strlcpy (error, "Out of memory preparing sharp edges", error_size); return false; }
	uint32_t version = 1, count = (uint32_t)sectors->num_sharp_edges;
	memcpy (data, &version, 4); memcpy (data + 4, &count, 4);
	float *at = (float *)(data + 8);
	for (size_t i = 0; i < sectors->num_sharp_edges; ++i)
	{
		const editor_sector_edge_t *edge = &sectors->sharp_edges[i];
		if (edge->a >= sectors->num_vertices || edge->b >= sectors->num_vertices)
		{ free (data); q_strlcpy (error, "A sharp edge has an invalid vertex", error_size); return false; }
		for (int e = 0; e < 2; ++e)
		{
			const double *p = sectors->vertices[e ? edge->b : edge->a].position;
			*at++ = (float)p[0]; *at++ = (float)p[1]; *at++ = (float)p[2];
		}
	}
	*out = data; *bytes = length; return true;
}
/* A build compiles each placement's model geometry into the map, so it may be
 * used again only while those files are the ones it was built from. Models
 * that come from a pak are not files and never change. */
static uint64_t Editor_ModelFilesStamp (void)
{
	const editor_map_t *points = Editor_PointMap ();
	uint64_t			hash = 1469598103934665603ull;
	if (!points) return hash;
	for (size_t i = 1; i < points->num_entities; ++i)
	{
		editor_map_model_t placement;
		if (!EditorMap_GetModel (points, i, &placement)) continue;
		for (const char *c = placement.model; *c; ++c) { hash ^= (unsigned char)*c; hash *= 1099511628211ull; }
		/* The file the engine would load, wherever the search path finds it;
		 * one in a pak has no file of its own and never changes. */
		char		path[MAX_OSPATH];
		struct stat info;
		if (COM_FileOSPath (placement.model, path, sizeof (path)) && stat (path, &info) == 0)
		{
			/* Nanoseconds, as the model reloader compares them: a quick
			 * re-export lands in the same second as the file it replaces. */
			hash ^= (uint64_t)info.st_size; hash *= 1099511628211ull;
#ifdef _WIN32
			hash ^= (uint64_t)info.st_mtime; hash *= 1099511628211ull;
#elif defined(__APPLE__)
			hash ^= (uint64_t)info.st_mtimespec.tv_sec * 1000000000ull + (uint64_t)info.st_mtimespec.tv_nsec; hash *= 1099511628211ull;
#else
			hash ^= (uint64_t)info.st_mtim.tv_sec * 1000000000ull + (uint64_t)info.st_mtim.tv_nsec; hash *= 1099511628211ull;
#endif
		}
	}
	return hash;
}
static void Editor_Play (void)
{
	if (editor.process) { Editor_Status ("A map compile is already running"); return; }
	if (editor.play_process) { Editor_Status ("A scripted playtest is already running"); return; }
	const char *script = Editor_WorldScript (NULL);
	if (!Editor_ValidScriptPath (script)) { Editor_Status ("World script must be a project-relative .qs path"); return; }
	q_strlcpy (editor.script_path, script, sizeof (editor.script_path));
	/* A script is an external file, so re-read and compile it for each playtest. */
	const editor_map_t *points=Editor_PointMap();qboolean has_models=false;
	if(points)for(size_t i=1;i<points->num_entities;++i)if(EditorMap_IsModel(points,i)){has_models=true;break;}
	/* Model assets also carry compiled collision data: a model reload must
	 * not launch a BSP holding geometry from a previous asset revision. Their
	 * files are stamped, so an unchanged document that places models is
	 * reused like one without them; it used to pay a whole compile on every
	 * playtest. */
	const uint64_t model_stamp = has_models ? Editor_ModelFilesStamp () : 0;
	if (!*editor.script_path && editor.compiled_revision == editor.revision && editor.compiled_model_stamp == model_stamp &&
		Editor_PlaytestOutputExists ()) { Editor_LaunchPlaytest (); return; }
	Editor_RebuildModelBounds ();
	char *data = NULL; size_t length = 0;
	editor_map_t build = {0};
	char error[256] = "";
	Editor_DropBuildExtras ();
	qboolean converted = editor.sector_mode ? Editor_CompileSectors (&build, error, sizeof (error)) : EditorMap_Clone (&build, &editor.map);
	qboolean sharp_ok = !editor.sector_mode ||
		Editor_PrepareSharpEdges (&editor.sectors, &editor.sharp_edge_lump, &editor.sharp_edge_lump_bytes, error, sizeof (error));
	if (!converted || !sharp_ok || !Editor_ApplyDefaultWad (&build) ||
		!EditorStaticModels_Prepare (&build,&editor.static_model_lump,&editor.static_model_lump_bytes,error,sizeof(error)) ||
		!EditorMap_Serialize (&build, &data, &length))
	{
		Editor_DropBuildExtras ();
		EditorMap_Free (&build); Editor_Status (*error ? error : "Could not prepare map for playtest"); return;
	}
	EditorMap_Free (&build);
	qboolean ok = Editor_CreateBuildPaths (data, length); free (data);
	if (!ok) { Editor_DropBuildExtras ();
		Editor_Status ("Could not create unique playtest files in maps directory"); return; }
	if (!Editor_StartStage (EDITOR_BUILD_QBSP))
	{
		Sys_remove (editor.source_path); Sys_remove (editor.bsp_path);
		Editor_DropBuildExtras ();
		return;
	}
	editor.building_revision = editor.revision;
	Editor_Status ("Compiling map for playtest...");
}
static void Editor_Action (void *ctx, editor_ui_action_t action)
{
	(void)ctx;
	switch (action)
	{
	case EDITOR_UI_SAVE: if (*editor.name) Editor_Save (editor.name, false); else Editor_Status ("Use editor_save <name> to save this map"); break;
	case EDITOR_UI_PLAY: Editor_Play (); break;
	case EDITOR_UI_UNDO: Editor_UndoRedo (false); break;
	case EDITOR_UI_REDO: Editor_UndoRedo (true); break;
	case EDITOR_UI_SCREENSHOT: Cbuf_AddText ("screenshot\n"); break;
	}
}
static const char *Editor_StatusText (void *ctx) { (void)ctx; return editor.status; }
/* Documents, for the File menu and its dialogs. */
static qboolean Editor_DocumentDirty (void *ctx) { (void)ctx; return editor.has_map && (editor.dirty || EditorNodeUI_Dirty ()); }
static const char *Editor_DocumentName (void *ctx) { (void)ctx; return editor.name; }
static int Editor_NameOrder (const void *a, const void *b) { return q_strcasecmp ((const char *)a, (const char *)b); }
/* Model files a node's Model can name: progs/ *.mdl and *.bsp, and maps/ *.bsp,
 * from every pack and folder of the game, once each, in order. */
static void Editor_AddModelPath (char paths[][64], size_t *count, size_t capacity, const char *path)
{
	if (*count >= capacity || strlen (path) >= 64) return;
	for (size_t i = 0; i < *count; ++i) if (!q_strcasecmp (paths[i], path)) return;
	q_strlcpy (paths[(*count)++], path, 64);
}
static size_t Editor_BrushRefs (void *ctx, char names[][64], size_t capacity)
{
	(void)ctx;
	if (!editor.has_map)
	{
		if (!capacity) return 0;
		q_strlcpy (names[0], "worldspawn", 64);
		return 1;
	}
	if (editor.sector_mode) return EditorSector_BrushRefs (&editor.sectors, names, capacity);
	return EditorMap_BrushRefs (&editor.map, names, capacity);
}
static size_t Editor_NodeModels (void *ctx, char paths[][64], size_t capacity)
{
	(void)ctx;
	static const struct { const char *folder, *ending; } kinds[] = {{"progs", "mdl"}, {"progs", "bsp"}, {"maps", "bsp"}};
	size_t count = 0;
	for (size_t k = 0; k < countof (kinds); ++k)
	{
		const size_t folder_length = strlen (kinds[k].folder), ending_length = strlen (kinds[k].ending);
		for (searchpath_t *search = com_searchpaths; search; search = search->next)
		{
			if (search->pack)
			{
				for (int i = 0; i < search->pack->numfiles; ++i)
				{
					const char *file = search->pack->files[i].name; const size_t length = strlen (file);
					if (length <= folder_length + ending_length + 2 || q_strncasecmp (file, kinds[k].folder, folder_length) || file[folder_length] != '/' ||
						strchr (file + folder_length + 1, '/') || file[length - ending_length - 1] != '.' || q_strcasecmp (file + length - ending_length, kinds[k].ending))
						continue;
					Editor_AddModelPath (paths, &count, capacity, file);
				}
				continue;
			}
			char folder[MAX_OSPATH];
			q_snprintf (folder, sizeof (folder), "%s/%s", search->filename, kinds[k].folder);
			for (findfile_t *find = Sys_FindFirst (folder, kinds[k].ending); find; find = Sys_FindNext (find))
			{
				char path[MAX_OSPATH];
				if (find->attribs & FA_DIRECTORY) continue;
				if (q_snprintf (path, sizeof (path), "%s/%s", kinds[k].folder, find->name) >= (int)sizeof (path)) continue;
				Editor_AddModelPath (paths, &count, capacity, path);
			}
		}
	}
	return count;
}
/* Node templates: templates/<name>.node.json in the game's folders and paks
 * (editor_node_template.h). The engine's own pak has the starter ones. */
#define EDITOR_TEMPLATE_ENDING ".node.json"
static void Editor_AddTemplateName (char names[][64], size_t *count, size_t capacity, const char *file)
{
	const size_t length = strlen (file), ending = strlen (EDITOR_TEMPLATE_ENDING);
	if (*count >= capacity || length <= ending || q_strcasecmp (file + length - ending, EDITOR_TEMPLATE_ENDING)) return;
	char name[64];
	if (length - ending >= sizeof (name)) return;
	memcpy (name, file, length - ending); name[length - ending] = 0;
	if (!EditorNodeTemplate_ValidName (name)) return;
	for (size_t i = 0; i < *count; ++i) if (!q_strcasecmp (names[i], name)) return;
	q_strlcpy (names[(*count)++], name, 64);
}
static size_t Editor_NodeTemplates (void *ctx, char names[][64], size_t capacity)
{
	(void)ctx;
	size_t count = 0;
	for (searchpath_t *search = com_searchpaths; search; search = search->next)
	{
		if (search->pack)
		{
			for (int i = 0; i < search->pack->numfiles; ++i)
			{
				const char *file = search->pack->files[i].name;
				if (q_strncasecmp (file, "templates/", 10) || strchr (file + 10, '/')) continue;
				Editor_AddTemplateName (names, &count, capacity, file + 10);
			}
			continue;
		}
		char folder[MAX_OSPATH];
		q_snprintf (folder, sizeof (folder), "%s/templates", search->filename);
		for (findfile_t *find = Sys_FindFirst (folder, "json"); find; find = Sys_FindNext (find))
			if (!(find->attribs & FA_DIRECTORY)) Editor_AddTemplateName (names, &count, capacity, find->name);
	}
	return count;
}
static uint32_t Editor_NodePlaceTemplate (void *ctx, const char *name, const float origin[3])
{
	(void)ctx;
	char path[MAX_QPATH], message[128];
	if (!EditorNodeTemplate_ValidName (name) || q_snprintf (path, sizeof (path), "templates/%s" EDITOR_TEMPLATE_ENDING, name) >= (int)sizeof (path))
	{ Editor_Status ("No such template"); return EDITOR_NODE_NONE; }
	byte *data = COM_LoadFile (path, NULL);
	if (!data) { q_snprintf (message, sizeof (message), "Could not read %s", path); Editor_Status (message); return EDITOR_NODE_NONE; }
	const editor_node_id_t id = EditorNodeUI_PlaceTemplate (name, (const char *)data, (size_t)com_filesize, origin, EDITOR_NODE_NONE);
	Mem_Free (data);
	if (id == EDITOR_NODE_NONE) q_snprintf (message, sizeof (message), "%s is not a node template", path);
	else q_snprintf (message, sizeof (message), "Placed %s at %.0f %.0f %.0f", name, origin[0], origin[1], origin[2]);
	Editor_Status (message);
	return id;
}
static qboolean Editor_NodeSaveTemplate (void *ctx, uint32_t id, const char *name)
{
	(void)ctx;
	char clean[EDITOR_NODE_TEMPLATE_NAME], dir[MAX_OSPATH], path[MAX_OSPATH], temp[MAX_OSPATH], message[MAX_OSPATH + 32];
	EditorNodeTemplate_CleanName (name, clean, sizeof (clean));
	if (q_snprintf (dir, sizeof (dir), "%s/templates", com_gamedir) >= (int)sizeof (dir) ||
		q_snprintf (path, sizeof (path), "%s/%s" EDITOR_TEMPLATE_ENDING, dir, clean) >= (int)sizeof (path) ||
		q_snprintf (temp, sizeof (temp), "%s.quiver-tmp", path) >= (int)sizeof (temp))
	{ Editor_Status ("Template path is too long"); return false; }
	char *data = NULL; size_t size = 0;
	if (!EditorNodeTemplate_Write (EditorNodeUI_Document (), id, clean, &data, &size)) { Editor_Status ("Select a node to save as a template"); return false; }
	Sys_mkdir (dir); Sys_remove (temp);
	/* a template of the same name is replaced: saving again updates it */
	const qboolean ok = Editor_WriteChecked (temp, data, size, true) && Sys_rename (temp, path) == 0;
	if (!ok) Sys_remove (temp);
	free (data);
	if (ok) q_snprintf (message, sizeof (message), "Saved template %s (templates/%s" EDITOR_TEMPLATE_ENDING ")", clean, clean);
	else q_snprintf (message, sizeof (message), "Could not write %s", path);
	Editor_Status (message);
	return ok;
}
static size_t Editor_MapNames (void *ctx, const char **names, size_t capacity)
{
	(void)ctx;
	static char found[512][80]; size_t count = 0; char dir[MAX_OSPATH];
	if (q_snprintf (dir, sizeof (dir), "%s/maps", com_gamedir) >= (int)sizeof (dir)) return 0;
	for (findfile_t *find = Sys_FindFirst (dir, "map"); find; find = Sys_FindNext (find))
	{
		char name[MAX_OSPATH];
		if (find->attribs & FA_DIRECTORY) continue;
		COM_StripExtension (find->name, name, sizeof (name));
		/* Playtest snapshots share the folder; they are not documents. */
		if (!Editor_ValidName (name) || !strncmp (name, "__quiver_editor_", 16) || count == countof (found)) continue;
		q_strlcpy (found[count++], name, sizeof (found[0]));
	}
	qsort (found, count, sizeof (found[0]), Editor_NameOrder);
	if (count > capacity) count = capacity;
	for (size_t i = 0; i < count; ++i) names[i] = found[i];
	return count;
}
static size_t Editor_RecentMaps (void *ctx, const char **names, size_t capacity)
{
	(void)ctx;
	static char recent[EDITOR_RECENT_MAPS][80]; size_t count = 0;
	for (const char *p = editor_recent.string; *p && count < EDITOR_RECENT_MAPS && count < capacity;)
	{
		const char *end = strchr (p, ';'); size_t length = end ? (size_t)(end - p) : strlen (p);
		if (length && length < sizeof (recent[0]))
		{
			memcpy (recent[count], p, length); recent[count][length] = 0;
			if (Editor_ValidName (recent[count])) { names[count] = recent[count]; ++count; }
		}
		p += length + (end ? 1 : 0);
	}
	return count;
}
static qboolean Editor_DocumentNew (void *ctx) { (void)ctx; return Editor_NewDocument (); }
static qboolean Editor_DocumentOpen (void *ctx, const char *name) { (void)ctx; return Editor_Open (name); }
static qboolean Editor_DocumentSaveAs (void *ctx, const char *name, qboolean overwrite)
{ (void)ctx; return editor.has_map && Editor_Save (name, overwrite); }
static void Editor_New_f (void)
{
	if ((editor.dirty || EditorNodeUI_Dirty ()) && (Cmd_Argc () < 2 || strcmp (Cmd_Argv (1), "force")))
	{ Editor_Status ("Unsaved changes; save first or use editor_new force"); return; }
	if (!Editor_NewDocument ()) Editor_Status ("Could not create new map");
}
static void Editor_NewBrush_f (void)
{
	if ((editor.dirty || EditorNodeUI_Dirty ()) && (Cmd_Argc () < 2 || strcmp (Cmd_Argv (1), "force")))
	{ Editor_Status ("Unsaved changes; save first or use editor_new_brush force"); return; }
	if (!Editor_NewBrushDocument ()) Editor_Status ("Could not create brush map");
}
static void Editor_Open_f (void)
{
	if (Cmd_Argc () < 2) { Editor_Status ("Usage: editor_open <name> [force]"); return; }
	if ((editor.dirty || EditorNodeUI_Dirty ()) && (Cmd_Argc () < 3 || strcmp (Cmd_Argv (2), "force")))
	{ Editor_Status ("Unsaved changes; save first or use editor_open <name> force"); return; }
	Editor_Open (Cmd_Argv (1));
}
static void Editor_Save_f (void)
{
	if (!editor.has_map) { Editor_Status ("No map is open"); return; }
	Editor_Save (Cmd_Argc () >= 2 ? Cmd_Argv (1) : editor.name, false);
}
static void Editor_Nodes_f (void)
{
	char lines[EDITOR_NODE_LINES][EDITOR_NODE_LINE_SIZE];
	const size_t count = EditorNodeInspector_Lines (lines, EDITOR_NODE_LINES);
	if (!count) { Con_Printf ("No nodes: editor_node_new <name> [x y z] places one\n"); return; }
	for (size_t i = 0; i < count; ++i) Con_Printf ("%s\n", lines[i]);
}
static void Editor_NodeNew_f (void)
{
	if (!editor.has_map) { Editor_Status ("No map is open"); return; }
	if (Cmd_Argc () < 2) { Editor_Status ("Usage: editor_node_new <name> [x y z] [parent id or name]"); return; }
	float origin[3] = {0, 0, 0};
	if (Cmd_Argc () >= 5) for (int i = 0; i < 3; ++i) origin[i] = (float)atof (Cmd_Argv (2 + i));
	editor_node_id_t parent = EDITOR_NODE_NONE, keep = EditorNodeInspector_Selected ();
	if (Cmd_Argc () >= 6)
	{
		if (!EditorNodeInspector_SelectByText (Cmd_Argv (5))) { Editor_Status ("No such parent node"); return; }
		parent = EditorNodeInspector_Selected (); EditorNodeInspector_Select (keep);
	}
	const editor_node_id_t id = EditorNodeUI_PlacePoint (Cmd_Argv (1), origin, parent);
	Editor_Status (id ? "Node placed; editor_node_interactable and editor_node_joint add components" : "Could not place the node");
}
static void Editor_NodeSelect_f (void)
{
	if (Cmd_Argc () < 2) { Editor_Status ("Usage: editor_node_select <id or name>"); return; }
	Editor_Status (EditorNodeInspector_SelectByText (Cmd_Argv (1)) ? "Node selected" : "No such node");
}
static void Editor_NodeInteractable_f (void)
{
	Editor_Status (EditorNodeInspector_AddInteractable () ? "Interactable added to the selected node" : "Select a node without an Interactable (editor_node_select)");
}
static void Editor_NodeJoint_f (void)
{
	Editor_Status (EditorNodeInspector_AddJoint () ? "PhysicsJoint added to the selected node" : "Select a node without a PhysicsJoint (editor_node_select)");
}
/* editor_node_set: the selected node's fields (editor_node_fields.h), as the
 * inspector shows them. No field lists them; a field alone shows it; a field
 * and a value sets it, as one undo step. */
static void Editor_NodeSet_f (void)
{
	const editor_node_id_t id = EditorNodeInspector_Selected ();
	if (id == EDITOR_NODE_NONE) { Editor_Status ("Select a node first (click its marker, or editor_node_select)"); return; }
	const editor_document_t *doc = EditorNodeUI_Document ();
	char value[256];
	if (Cmd_Argc () < 2)
	{
		Con_Printf ("Node %u's fields (editor_node_set <field> <value>):\n", (unsigned)id);
		for (size_t i = 0; i < EditorNodeFields_Count (); ++i)
		{
			const editor_node_field_t *field = EditorNodeFields_At (i);
			if (EditorNodeFields_Get (doc, id, field->key, value, sizeof (value))) Con_Printf ("  %-22s %s\n", field->key, value);
			else Con_Printf ("  %-22s (no %s yet; setting it adds one)\n", field->key, field->key);
		}
		return;
	}
	const char *key = Cmd_Argv (1);
	const editor_node_field_t *field = EditorNodeFields_Find (key);
	if (!field) { Editor_Status ("No such node field; editor_node_set alone lists them"); return; }
	char message[512];
	if (Cmd_Argc () == 2)
	{
		if (EditorNodeFields_Get (doc, id, key, value, sizeof (value))) q_snprintf (message, sizeof (message), "%s: %s", field->key, *value ? value : "(nothing)");
		else q_snprintf (message, sizeof (message), "%s: the node has no such component yet", field->key);
		Editor_Status (message);
		return;
	}
	char text[256] = "";
	for (int i = 2; i < Cmd_Argc (); ++i)
	{
		if (i > 2) q_strlcat (text, " ", sizeof (text));
		if (q_strlcat (text, Cmd_Argv (i), sizeof (text)) >= sizeof (text)) { Editor_Status ("That value is too long"); return; }
	}
	char error[160], note[96];
	if (!EditorNodeUI_SetField (id, field->key, text, error, sizeof (error), note, sizeof (note))) { Editor_Status (error); return; }
	EditorNodeFields_Get (doc, id, field->key, value, sizeof (value));
	if (*note) q_snprintf (message, sizeof (message), "%s: %s (%s)", field->key, value, note);
	else q_snprintf (message, sizeof (message), "%s: %s", field->key, value);
	Editor_Status (message);
}
/* A node named by an id or a name; if nothing, the selected one. */
static editor_node_id_t Editor_NodeByText (const char *text)
{
	const editor_document_t *doc = EditorNodeUI_Document ();
	if (!text || !*text) return EditorNodeInspector_Selected ();
	char		 *end;
	unsigned long id = strtoul (text, &end, 10);
	if (*end == 0 && end != text && EditorNode_Get ((editor_document_t *)doc, (editor_node_id_t)id)) return (editor_node_id_t)id;
	for (size_t i = 0; i < doc->num_nodes; ++i)
		if (doc->nodes[i].name && !strcmp (doc->nodes[i].name, text)) return doc->nodes[i].id;
	return EDITOR_NODE_NONE;
}
static const char *Editor_NodeLabel (editor_node_id_t id, char *out, size_t size)
{
	const editor_node_t *node = EditorNode_Get (EditorNodeUI_Document (), id);
	if (node && node->name && *node->name) q_snprintf (out, size, "%u %s", (unsigned)id, node->name);
	else q_snprintf (out, size, "%u", (unsigned)id);
	return out;
}
static size_t Editor_NodeChildCount (editor_node_id_t id)
{
	const editor_document_t *doc = EditorNodeUI_Document ();
	size_t					 n = 0;
	for (size_t i = 0; i < doc->num_nodes; ++i) n += doc->nodes[i].parent == id;
	return n;
}
/* editor_node_delete [id|name]: the node, else the selected one. One undo
 * step. Children go up to its parent. */
static void Editor_NodeDelete_f (void)
{
	if (Cmd_Argc () > 2) { Editor_Status ("Usage: editor_node_delete [id or name]"); return; }
	const editor_node_id_t id = Editor_NodeByText (Cmd_Argc () == 2 ? Cmd_Argv (1) : NULL);
	if (id == EDITOR_NODE_NONE) { Editor_Status (Cmd_Argc () == 2 ? "No such node" : "Select a node, or name one: editor_node_delete <id or name>"); return; }
	char label[96], message[200];
	Editor_NodeLabel (id, label, sizeof (label));
	const size_t children = Editor_NodeChildCount (id);
	if (!EditorNodeUI_DeleteNode (id)) { Editor_Status ("Could not delete the node"); return; }
	if (children) q_snprintf (message, sizeof (message), "Node %s deleted; its %zu %s moved up to its parent", label, children, children == 1 ? "child" : "children");
	else q_snprintf (message, sizeof (message), "Node %s deleted", label);
	Editor_Status (message);
}
static editor_component_type_t Editor_ComponentByName (const char *name)
{
	static const struct { const char *name; editor_component_type_t type; } names[] = {
		{"transform", EDITOR_COMP_TRANSFORM}, {"interactable", EDITOR_COMP_INTERACTABLE}, {"joint", EDITOR_COMP_PHYSICS_JOINT},
		{"physicsjoint", EDITOR_COMP_PHYSICS_JOINT}, {"model", EDITOR_COMP_MODEL}, {"geometry", EDITOR_COMP_GEOMETRY}};
	for (size_t i = 0; name && i < sizeof (names) / sizeof (names[0]); ++i)
		if (!q_strcasecmp (name, names[i].name)) return names[i].type;
	return EDITOR_COMP_NONE;
}
/* editor_node_remove <component>: take a component off the selected node.
 * Like editor_property <name> "", which removes a property. */
static void Editor_NodeRemove_f (void)
{
	if (Cmd_Argc () != 2) { Editor_Status ("Usage: editor_node_remove <transform|interactable|joint|model|geometry>"); return; }
	const editor_node_id_t id = EditorNodeInspector_Selected ();
	if (id == EDITOR_NODE_NONE) { Editor_Status ("Select a node first (click its marker, or editor_node_select)"); return; }
	const editor_component_type_t type = Editor_ComponentByName (Cmd_Argv (1));
	if (type == EDITOR_COMP_NONE) { Editor_Status ("No such component: transform, interactable, joint, model or geometry"); return; }
	static const char *const names[] = {"", "Transform", "Interactable", "PhysicsJoint", "Model", "Geometry"};
	char message[160];
	if (!EditorNodeUI_RemoveComponent (id, type)) { q_snprintf (message, sizeof (message), "The selected node has no %s", names[type]); Editor_Status (message); return; }
	q_snprintf (message, sizeof (message), "%s removed from the selected node", names[type]);
	Editor_Status (message);
}
/* The nodes are also saved with the map; this saves them alone. */
static void Editor_NodesSave_f (void)
{
	if (!editor.has_map || !*editor.name) { Editor_Status ("Save the map first: editor_save <name>"); return; }
	Editor_Status (Editor_NodesSave (editor.name) ? "Nodes saved" : "No nodes to save, or they could not be written");
}
static void Editor_CleanupLinks_f (void)
{
	if (!editor.has_map || !editor.sector_mode) { Editor_Status ("Open a sector map to clean up links"); return; }
	editor_sector_map_t next; char error[256] = ""; size_t changes = 0;
	if (!Editor_CloneSector (&next)) return;
	if (!EditorSector_CleanupLinks (&next, &changes, error, sizeof (error)))
	{ EditorSector_Free (&next); Editor_Status (*error ? error : "Could not clean up sector links"); return; }
	if (!changes) { EditorSector_Free (&next); Editor_Status ("No sector link cleanup changes made"); return; }
	Editor_CommitSector (&next); Editor_Status ("Sector links cleaned up");
}
static void Editor_PropVelocity_f (void)
{
	if (!editor.has_map || !editor.sector_mode || editor.selected < 0 || (size_t)editor.selected >= editor.sectors.num_sectors)
	{ Editor_Status ("Select a dynamic or movable sector prop first"); return; }
	const editor_sector_t *sector = &editor.sectors.sectors[editor.selected];
	if (sector->prop_type != EDITOR_SECTOR_PROP_DYNAMIC && sector->prop_type != EDITOR_SECTOR_PROP_MOVABLE)
	{ Editor_Status ("Select a dynamic or movable sector prop first"); return; }
	if (Cmd_Argc () == 1)
	{
		char message[256]; q_snprintf (message, sizeof (message), "Prop velocity: %.3f %.3f %.3f", sector->prop_velocity[0], sector->prop_velocity[1], sector->prop_velocity[2]);
		Editor_Status (message); return;
	}
	if (Cmd_Argc () != 4) { Editor_Status ("Usage: editor_prop_velocity <x> <y> <z>"); return; }
	double velocity[3];
	for (int i = 0; i < 3; ++i)
	{
		char *end = NULL; const char *arg = Cmd_Argv (i + 1);
		velocity[i] = strtod (arg, &end);
		if (!end || end == arg || *end || !isfinite (velocity[i])) { Editor_Status ("Prop velocity must be three finite numbers"); return; }
	}
	if (velocity[0] == sector->prop_velocity[0] && velocity[1] == sector->prop_velocity[1] && velocity[2] == sector->prop_velocity[2])
	{ Editor_Status ("Prop velocity unchanged"); return; }
	editor_sector_map_t next; char error[256] = "";
	if (!Editor_CloneSector (&next)) return;
	if (!EditorSector_SetPropVelocity (&next, (size_t)editor.selected, velocity, error, sizeof (error)))
	{ EditorSector_Free (&next); Editor_Status (*error ? error : "Could not set prop velocity"); return; }
	Editor_CommitSector (&next); Editor_Status ("Prop velocity updated");
}
static void Editor_LightIntensity_f (void)
{
	const editor_map_t *current = Editor_PointMap ();
	if (!Editor_IsLight (current, editor.selected_point)) { Editor_Status ("Select a light first"); return; }
	const char *old = EditorMap_GetProperty (&current->entities[editor.selected_point], "light");
	if (Cmd_Argc () == 1)
	{
		char message[256]; q_snprintf (message, sizeof (message), "Light intensity: %s", old && *old ? old : "300 (default)");
		Editor_Status (message); return;
	}
	if (Cmd_Argc () != 2) { Editor_Status ("Usage: editor_light_intensity <value>"); return; }
	const char *arg = Cmd_Argv (1); char *end = NULL; double value = strtod (arg, &end);
	if (!end || end == arg || *end || !isfinite (value) || fabs (value) > 1000000)
	{ Editor_Status ("Light intensity must be finite and within +/-1000000"); return; }
	char text[64]; q_snprintf (text, sizeof (text), "%.17g", value);
	if (old && !strcmp (old, text)) { Editor_Status ("Light intensity unchanged"); return; }
	editor_sector_map_t sectors; editor_map_t map, *points;
	if (!Editor_ClonePointDocument (&sectors, &map, &points)) return;
	if (!EditorMap_SetProperty (&points->entities[editor.selected_point], "light", text))
	{ Editor_FreePointDocument (&sectors, &map); Editor_Status ("Could not set light intensity"); return; }
	Editor_CommitPointDocument (&sectors, &map); Editor_Status ("Light intensity updated");
}
/* editor_property <name> [value]: a property of the selected light or
 * model, or of the map itself when neither is selected, by the name the map
 * file has it under. Without a value it is shown; "" removes it. */
static void Editor_Property_f (void)
{
	int entities[2];
	if (Cmd_Argc () < 2) { Editor_Status ("Usage: editor_property <name> [value]"); return; }
	if (!EditorUI_PropertyEntities (entities)) { Editor_Status ("Select a light or a model, or nothing for the map's own properties"); return; }
	const editor_map_entity_t *entity = EditorUI_Entity (entities[0]);
	const char *key = Cmd_Argv (1);
	if (Cmd_Argc () == 2)
	{
		const editor_prop_t *prop = EditorSchema_Find (EditorSchema_ForClass (EditorMap_GetProperty (entity, "classname")), key);
		bool authored = false;
		const char *value = prop ? EditorSchema_Value (prop, entity, &authored) : EditorMap_GetProperty (entity, key);
		char message[EDITOR_PROP_VALUE_MAX + 128];
		authored |= !prop && value;
		if (!value) q_snprintf (message, sizeof (message), "%s is not set", key);
		else q_snprintf (message, sizeof (message), "%s: %s%s", key, *value ? value : "(nothing)", authored ? "" : " (default)");
		Editor_Status (message);
		return;
	}
	char value[EDITOR_PROP_VALUE_MAX] = "";
	for (int i = 2; i < Cmd_Argc (); ++i)
	{
		if (i > 2) q_strlcat (value, " ", sizeof (value));
		if (q_strlcat (value, Cmd_Argv (i), sizeof (value)) >= sizeof (value)) { Editor_Status ("That value is too long"); return; }
	}
	const uint64_t before = editor.revision;
	if (EditorUI_SetEntityProperty (entities[0], key, value) && editor.revision == before) Editor_Status ("Property unchanged");
	else if (editor.revision == before) Editor_Status (EditorUI_GetStatus ());
}
static void Editor_Model_f (void)
{
	if (Cmd_Argc()!=2) { Editor_Status ("Usage: editor_model <game-relative model path>");return; }
	EditorUI_CreateModel (Cmd_Argv(1));
}
static void Editor_Character_f (void)
{
	if (Cmd_Argc()!=2) { Editor_Status ("Usage: editor_character <game-relative model path>");return; }
	editor_place_character=true;EditorUI_CreateModel (Cmd_Argv(1));editor_place_character=false;
}
static void Editor_Play_f (void)
{
	if (!editor.has_map) { Editor_Status ("No map is open"); return; }
	Editor_Play ();
}
static void Editor_Script_f (void)
{
	if (!editor.has_map) { Editor_Status ("No map is open"); return; }
	if (Cmd_Argc () == 1) { Con_Printf ("World script: %s\n", Editor_WorldScript (NULL)); return; }
	if (Cmd_Argc () != 2) { Con_Printf ("Usage: editor_script <project-relative .qs path>\n"); return; }
	Editor_SetWorldScript (NULL, Cmd_Argv (1));
}
/* Run any editor action by identifier, as its shortcut would. */
static void Editor_Action_f (void)
{
	if (Cmd_Argc () != 2) { Con_Printf ("Usage: editor_action <id>; editor_actions lists them\n"); return; }
	if (!editor.has_map || !EditorUI_IsActive ()) { Editor_Status ("Open a map in the editor first"); return; }
	const editor_action_t *action = EditorActions_Find (Cmd_Argv (1));
	if (!action) { Con_Printf ("Unknown editor action \"%s\"; editor_actions lists them\n", Cmd_Argv (1)); return; }
	if (!EditorActions_Run (action)) Con_Printf ("%s is not available right now\n", action->label);
}
/* ---- Materials ---- */
static const char *Editor_SectorFaceMaterial (void *ctx, int sector, int face)
{
	(void)ctx;
	if (!editor.sector_mode || sector < 0 || (size_t)sector >= editor.sectors.num_sectors || face < 0 ||
		(size_t)face >= editor.sectors.sectors[sector].num_faces) return NULL;
	return editor.sectors.sectors[sector].faces[face].material;
}
/* The current material on every face of each selected volume, openings
 * included, so that a wall shows it if its portal is later closed. */
static qboolean Editor_SelectionApplyMaterial (void *ctx)
{
	(void)ctx;
	static size_t volumes[EDITOR_SELECTION_MAX], points[EDITOR_SELECTION_MAX]; size_t nv, np, changed = 0;
	if (!editor.has_map || !editor.sector_mode) return false;
	Editor_SelectedIndices (volumes, &nv, points, &np);
	if (!nv) { Editor_Status ("Select a sector to apply the material to"); return false; }
	for (size_t i = 0; i < nv; ++i)
		if (!EditorSector_LiquidAllowed (&editor.sectors, volumes[i], editor_texture.string))
		{ Editor_Status (EDITOR_LIQUID_REFUSED); return false; }
	editor_sector_map_t next; char error[256] = "";
	if (!Editor_CloneSector (&next)) return false;
	for (size_t i = 0; i < nv; ++i)
		for (size_t face = 0; face < next.sectors[volumes[i]].num_faces; ++face)
		{
			if (!strcmp (next.sectors[volumes[i]].faces[face].material, editor_texture.string)) continue;
			if (!EditorSector_SetFaceMaterial (&next, volumes[i], face, editor_texture.string, error, sizeof (error)))
			{ EditorSector_Free (&next); Editor_Status ("Invalid editor_texture material name"); return false; }
			++changed;
		}
	char message[EDITOR_SECTOR_MATERIAL_MAX + 64];
	if (!changed)
	{
		EditorSector_Free (&next);
		q_snprintf (message, sizeof (message), "Already %s", editor_texture.string); Editor_Status (message); return true;
	}
	Editor_CommitSector (&next);
	q_snprintf (message, sizeof (message), "%s applied to %u sector%s", editor_texture.string, (unsigned)nv, nv == 1 ? "" : "s");
	Editor_Status (message); return true;
}
static const editor_materials_t *Editor_Materials (void *ctx) { (void)ctx; return EditorMaterialAssets_Library (); }
static void Editor_MaterialsRescan (void *ctx) { (void)ctx; EditorMaterialAssets_Rescan (); }
static void *Editor_MaterialThumbnail (void *ctx, size_t index) { (void)ctx; return EditorMaterialAssets_Thumbnail (index); }
/* The 3D view asks for the picture of every face each frame, by the name
 * the face holds. A document keeps each name once, so the names it has are
 * looked up in the library once for each state of the document, and a face's
 * is then found by which of them it is. */
static struct
{
	const editor_sector_map_t *map;
	uint64_t revision;
	unsigned generation;
	size_t count;
	long *indices; /* into the library, or -1 */
} editor_material_lookup;
static void *Editor_MaterialPicture (void *ctx, const char *name, int *tile_width, int *tile_height)
{
	(void)ctx;
	const editor_materials_t *library = EditorMaterialAssets_Library ();
	const editor_sector_map_t *map = &editor.sectors;
	if (!editor.sector_mode || !name) return NULL;
	if (editor_material_lookup.map != map || editor_material_lookup.revision != editor.revision ||
		editor_material_lookup.generation != EditorMaterialAssets_Generation () || editor_material_lookup.count != map->num_materials)
	{
		long *indices = realloc (editor_material_lookup.indices, (map->num_materials ? map->num_materials : 1) * sizeof (*indices));
		if (!indices) return NULL;
		for (size_t i = 0; i < map->num_materials; ++i)
		{
			const editor_material_t *material = EditorMaterials_Find (library, map->materials[i]);
			indices[i] = material ? (long)(material - library->items) : -1;
		}
		editor_material_lookup.indices = indices; editor_material_lookup.map = map; editor_material_lookup.revision = editor.revision;
		editor_material_lookup.generation = EditorMaterialAssets_Generation (); editor_material_lookup.count = map->num_materials;
	}
	for (size_t i = 0; i < map->num_materials; ++i)
	{
		if (map->materials[i] != name) continue;
		const long index = editor_material_lookup.indices[i];
		void *picture = index < 0 ? NULL : EditorMaterialAssets_Thumbnail ((size_t)index);
		return picture && EditorMaterialAssets_Tile ((size_t)index, tile_width, tile_height) ? picture : NULL;
	}
	return NULL;
}
static qboolean Editor_ValidFace (int sector, int face)
{
	return editor.sector_mode && sector >= 0 && (size_t)sector < editor.sectors.num_sectors && face >= 0 &&
		(size_t)face < editor.sectors.sectors[sector].num_faces;
}
static qboolean Editor_SectorFaceAlignment (void *ctx, int sector, int face, double alignment[EDITOR_UI_ALIGNMENT_VALUES])
{
	(void)ctx;
	editor_sector_alignment_t laid = {{0, 0}, {1, 1}, 0, 1};
	if (!Editor_ValidFace (sector, face)) return false;
	/* A face whose picture is laid as by default still has numbers of its
	 * own when it gives more or less light than its material. */
	const qboolean any = EditorSector_FaceAlignment (&editor.sectors.sectors[sector].faces[face], &laid) || laid.emission != 1;
	alignment[0] = laid.shift[0]; alignment[1] = laid.shift[1]; alignment[2] = laid.scale[0]; alignment[3] = laid.scale[1]; alignment[4] = laid.rotation;
	alignment[5] = laid.emission;
	return any;
}
/* The dialog's numbers as the document has them. */
static editor_sector_alignment_t Editor_Laid (const double alignment[EDITOR_UI_ALIGNMENT_VALUES])
{
	const editor_sector_alignment_t laid = {{alignment[0], alignment[1]}, {alignment[2], alignment[3]}, alignment[4], alignment[5]};
	return laid;
}
static qboolean Editor_AlignFace (int sector, int face, const double alignment[EDITOR_UI_ALIGNMENT_VALUES], const char *done)
{
	if (!Editor_ValidFace (sector, face)) return false;
	const editor_sector_alignment_t laid = Editor_Laid (alignment);
	editor_sector_map_t next; char error[256] = "";
	if (!Editor_CloneSector (&next)) return false;
	if (!EditorSector_SetFaceAlignment (&next, (size_t)sector, (size_t)face, &laid, error, sizeof (error)))
	{ EditorSector_Free (&next); Editor_Status (*error ? error : "Could not align the material"); return false; }
	Editor_CommitSector (&next); Editor_Status (done); return true;
}
static qboolean Editor_SectorSetFaceAlignment (void *ctx, int sector, int face, const double alignment[EDITOR_UI_ALIGNMENT_VALUES])
{ (void)ctx; return Editor_AlignFace (sector, face, alignment, "Material alignment changed"); }
/* How one whole picture lies over a face, with the face's light as it is.
 * The picture's size has to be known, so it is read now if it has not been. */
static qboolean Editor_FaceFitAlignment (int sector, int face, double alignment[EDITOR_UI_ALIGNMENT_VALUES])
{
	if (!Editor_ValidFace (sector, face)) return false;
	const editor_sector_t *owner = &editor.sectors.sectors[sector];
	const editor_sector_face_t *source = &owner->faces[face];
	const editor_materials_t *library = EditorMaterialAssets_Library ();
	const editor_material_t *material = EditorMaterials_Find (library, source->material);
	int tile[2];
	if (!material || !EditorMaterialAssets_TileNow ((size_t)(material - library->items), &tile[0], &tile[1]))
	{ Editor_Status ("Fit needs the material's picture, which is not installed"); return false; }
	if (source->num_vertices < 3 || source->num_vertices > 256) return false;
	/* A prop that can move is compiled around the middle of its bounds. */
	double origin[3] = {0, 0, 0};
	if (owner->prop_type == EDITOR_SECTOR_PROP_DYNAMIC || owner->prop_type == EDITOR_SECTOR_PROP_MOVABLE)
	{
		double low[3] = {INFINITY, INFINITY, INFINITY}, high[3] = {-INFINITY, -INFINITY, -INFINITY};
		for (size_t f = 0; f < owner->num_faces; ++f)
			for (size_t v = 0; v < owner->faces[f].num_vertices; ++v)
				for (int k = 0; k < 3; ++k)
				{
					const double at = editor.sectors.vertices[owner->faces[f].vertices[v]].position[k];
					low[k] = q_min (low[k], at); high[k] = q_max (high[k], at);
				}
		for (int k = 0; k < 3; ++k) origin[k] = (low[k] + high[k]) * 0.5;
	}
	float points[256][3], normal[3], edges[2][3];
	for (size_t v = 0; v < source->num_vertices; ++v)
		for (int k = 0; k < 3; ++k) points[v][k] = (float)(editor.sectors.vertices[source->vertices[v]].position[k] - origin[k]);
	/* Any three corners in turn give which way a flat face faces. */
	normal[0] = normal[1] = normal[2] = 0;
	for (size_t v = 1; v + 1 < source->num_vertices; ++v)
	{
		for (int k = 0; k < 3; ++k) { edges[0][k] = points[v][k] - points[0][k]; edges[1][k] = points[v + 1][k] - points[0][k]; }
		normal[0] += edges[0][1] * edges[1][2] - edges[0][2] * edges[1][1];
		normal[1] += edges[0][2] * edges[1][0] - edges[0][0] * edges[1][2];
		normal[2] += edges[0][0] * edges[1][1] - edges[0][1] * edges[1][0];
	}
	EditorMaterials_FitAlignment (normal, (const float (*)[3])points, source->num_vertices, tile[0], tile[1], alignment);
	alignment[5] = EditorSector_FaceEmission (source);
	return true;
}
static qboolean Editor_SectorFitFace (void *ctx, int sector, int face)
{
	(void)ctx;
	double alignment[EDITOR_UI_ALIGNMENT_VALUES];
	if (!Editor_FaceFitAlignment (sector, face, alignment)) return false;
	return Editor_AlignFace (sector, face, alignment, "Material fitted to the face");
}
static qboolean Editor_SectorEdgeSharp (void *ctx, int sector, int face, int edge)
{
	(void)ctx;
	if (!Editor_ValidFace (sector, face) || edge < 0) return false;
	const editor_sector_face_t *source = &editor.sectors.sectors[sector].faces[face];
	if ((size_t)edge >= source->num_vertices) return false;
	return EditorSector_EdgeSharp (&editor.sectors, source->vertices[edge], source->vertices[(edge + 1) % source->num_vertices]);
}
static qboolean Editor_SectorSetEdgesSharp (void *ctx, const int *sectors, const int *faces, const int *edges, int count, qboolean sharp)
{
	(void)ctx;
	if (!sectors || !faces || !edges || count < 1) return false;
	editor_sector_map_t next; char error[256] = "";
	if (!Editor_CloneSector (&next)) return false;
	for (int i = 0; i < count; ++i)
	{
		if (!Editor_ValidFace (sectors[i], faces[i]) || edges[i] < 0 ||
			(size_t)edges[i] >= next.sectors[sectors[i]].faces[faces[i]].num_vertices)
		{ EditorSector_Free (&next); return false; }
		const editor_sector_face_t *source = &next.sectors[sectors[i]].faces[faces[i]];
		const size_t a = source->vertices[edges[i]], b = source->vertices[(edges[i] + 1) % source->num_vertices];
		if (!EditorSector_SetEdgeSharp (&next, a, b, sharp, error, sizeof (error)))
		{ EditorSector_Free (&next); Editor_Status (*error ? error : "Could not mark the edge"); return false; }
	}
	Editor_CommitSector (&next); Editor_Status (sharp ? "Edge kept sharp" : "Edge smoothed"); return true;
}
static qboolean Editor_SectorSetFacesAlignment (void *ctx, const int *sectors, const int *faces, int count, const double alignment[EDITOR_UI_ALIGNMENT_VALUES])
{
	(void)ctx;
	if (!sectors || !faces || count < 1) return false;
	editor_sector_map_t next; char error[256] = "";
	if (!Editor_CloneSector (&next)) return false;
	const editor_sector_alignment_t laid = Editor_Laid (alignment);
	for (int i = 0; i < count; ++i)
		if (!Editor_ValidFace (sectors[i], faces[i]) ||
			!EditorSector_SetFaceAlignment (&next, (size_t)sectors[i], (size_t)faces[i], &laid, error, sizeof (error)))
		{ EditorSector_Free (&next); Editor_Status (*error ? error : "Could not align the material"); return false; }
	Editor_CommitSector (&next); Editor_Status (count == 1 ? "Material alignment changed" : "Material alignment changed on the selected faces"); return true;
}
static qboolean Editor_SectorFitFaces (void *ctx, const int *sectors, const int *faces, int count)
{
	(void)ctx;
	if (!sectors || !faces || count < 1) return false;
	editor_sector_map_t next; char error[256] = "";
	if (!Editor_CloneSector (&next)) return false;
	for (int i = 0; i < count; ++i)
	{
		double alignment[EDITOR_UI_ALIGNMENT_VALUES];
		if (!Editor_FaceFitAlignment (sectors[i], faces[i], alignment))
		{ EditorSector_Free (&next); return false; }
		const editor_sector_alignment_t laid = Editor_Laid (alignment);
		if (!EditorSector_SetFaceAlignment (&next, (size_t)sectors[i], (size_t)faces[i], &laid, error, sizeof (error)))
		{ EditorSector_Free (&next); Editor_Status (*error ? error : "Could not fit the material to the face"); return false; }
	}
	Editor_CommitSector (&next); Editor_Status (count == 1 ? "Material fitted to the face" : "Material fitted to the selected faces"); return true;
}
/* The document's entities, for the inspector's list of properties. */
static const editor_map_entity_t *Editor_Entity (void *ctx, int index)
{
	(void)ctx;
	const editor_map_t *map = editor.has_map ? Editor_PointMap () : NULL;
	return map && index >= 0 && (size_t)index < map->num_entities ? &map->entities[index] : NULL;
}
static int Editor_SpawnEntity (void *ctx)
{
	(void)ctx;
	return editor.has_map ? Editor_FindSpawn (Editor_PointMap ()) : -1;
}
static qboolean Editor_EntitySetProperty (void *ctx, int index, const char *key, const char *value)
{
	const editor_map_entity_t *current = Editor_Entity (ctx, index);
	if (!current || !key || !*key || !value) return false;
	/* What an entity is, and the map's own machinery, are not properties to type over. */
	if (!strcmp (key, "classname") || strchr (key, '"') || strchr (value, '"')) { Editor_Status ("That property cannot be changed here"); return false; }
	const char *old = EditorMap_GetProperty (current, key);
	if (old ? !strcmp (old, value) : !*value) return true;
	editor_sector_map_t sectors; editor_map_t map, *points;
	if (!Editor_ClonePointDocument (&sectors, &map, &points)) return false;
	editor_map_entity_t *entity = &points->entities[index];
	qboolean ok;
	double origin[3]; char *end = NULL;
	if (!*value) ok = EditorMap_RemoveProperty (entity, key);
	else if (!strcmp (key, "origin") && index > 0 && !entity->num_brushes)
	{
		/* A point's position goes the way a drag of it would, with the same limits. */
		ok = true;
		const char *text = value;
		for (int i = 0; i < 3 && ok; ++i) { origin[i] = strtod (text, &end); ok = end != text && isfinite (origin[i]) && fabs (origin[i]) <= EDITOR_SECTOR_COORD_LIMIT; text = end; }
		ok = ok && EditorMap_SetPointOrigin (points, (size_t)index, origin);
		if (!ok) { Editor_FreePointDocument (&sectors, &map); Editor_Status ("A position is three numbers inside the map's limits"); return false; }
	}
	else ok = EditorMap_SetProperty (entity, key, value);
	if (!ok) { Editor_FreePointDocument (&sectors, &map); Editor_Status ("Could not change the property"); return false; }
	Editor_CommitPointDocument (&sectors, &map);
	char message[EDITOR_PROP_VALUE_MAX + 128];
	if (*value) q_snprintf (message, sizeof (message), "%s set to %s", key, value);
	else q_snprintf (message, sizeof (message), "%s removed", key);
	Editor_Status (message);
	return true;
}
static const char *Editor_MaterialCurrent (void *ctx) { (void)ctx; return editor_texture.string; }
static qboolean Editor_MaterialSetCurrent (void *ctx, const char *name)
{
	(void)ctx;
	/* Any name a document can hold, whether or not the library has it: a
	 * map may use materials that are not installed here. */
	editor_sector_map_t scratch = {0};
	const qboolean valid = EditorSector_Material (&scratch, name) != NULL;
	EditorSector_Free (&scratch);
	if (!valid) { Editor_Status ("Invalid material name"); return false; }
	Cvar_Set ("editor_texture", name);
	return true;
}
/* The WAD name of an image material: its own file name, which is what a
 * legacy map and the compiler can ask for. A WAD holds at most 15 bytes. */
static qboolean Editor_MaterialWadName (const char *material, char name[16])
{
	const char *leaf = strrchr (material, '/');
	leaf = leaf ? leaf + 1 : material;
	const size_t length = strlen (leaf);
	if (!length || length > 15) return false;
	for (const unsigned char *p = (const unsigned char *)leaf; *p; ++p)
		if (*p < 33 || *p > 126 || *p == '"' || *p == '{' || *p == '}' || *p == '(' || *p == ')' || *p == '\\') return false;
	memcpy (name, leaf, length + 1);
	return true;
}
static qboolean Editor_MaterialWadTarget (const char *path, char out[MAX_OSPATH])
{
	if (!path || !*path) return false;
	if (path[0] == '/' || path[0] == '\\' || (isalpha ((unsigned char)path[0]) && path[1] == ':'))
		return q_strlcpy (out, path, MAX_OSPATH) < MAX_OSPATH;
	const int written = q_snprintf (out, MAX_OSPATH, "%s/%s", com_gamedir, path);
	return written >= 0 && written < MAX_OSPATH;
}
static qboolean Editor_MaterialWadDefault (void *ctx, char *path, size_t path_size)
{
	(void)ctx;
#ifdef USE_SDL3
	const char *base = SDL_GetBasePath ();
#else
	char *base = SDL_GetBasePath ();
#endif
	qboolean ok = base && q_snprintf (path, path_size, "%seditor_defaults.wad", base) < (int)path_size;
#ifndef USE_SDL3
	SDL_free (base);
#endif
	if (ok) for (char *p = path; *p; ++p) if (*p == '\\') *p = '/';
	return ok;
}
static uint8_t *Editor_ReadWadFile (const char *path, size_t *length)
{
	FILE *file = Sys_fopen (path, "rb");
	if (!file) return NULL;
	if (fseek (file, 0, SEEK_END)) { fclose (file); return NULL; }
	const long size = ftell (file);
	if (size < 0 || (unsigned long)size > 256u * 1024u * 1024u || fseek (file, 0, SEEK_SET)) { fclose (file); return NULL; }
	uint8_t *data = malloc ((size_t)size);
	if (!data || fread (data, 1, (size_t)size, file) != (size_t)size) { free (data); data = NULL; }
	else *length = (size_t)size;
	fclose (file);
	return data;
}
static qboolean Editor_MaterialExportWad (void *ctx, const char *path, int index, qboolean all, qboolean merge,
	char *message, size_t message_size)
{
	(void)ctx;
	const editor_materials_t *library = EditorMaterialAssets_Library ();
	char resolved[MAX_OSPATH]; uint8_t palette[768];
	if (!library || !library->count) { q_strlcpy (message, "There are no materials to export", message_size); return false; }
	if (!all && (index < 0 || (size_t)index >= library->count)) { q_strlcpy (message, "Choose a material first", message_size); return false; }
	if (!Editor_MaterialWadTarget (path, resolved)) { q_strlcpy (message, "Choose a WAD file path", message_size); return false; }
	const size_t available = all ? library->count : 1;
	editor_wad_texture_t *textures = calloc (available, sizeof (*textures));
	uint8_t **pictures = calloc (available, sizeof (*pictures));
	size_t used = 0, skipped = 0;
	qboolean ok = false;
	uint8_t *base = NULL, *wad = NULL;
	size_t base_length = 0, wad_length = 0;
	if (!textures || !pictures) { q_strlcpy (message, "Out of memory exporting materials", message_size); goto done; }
	for (size_t n = 0; n < available; ++n)
	{
		const size_t at = all ? n : (size_t)index;
		const editor_material_t *material = &library->items[at];
		char name[16];
		/* All means all the list shows: not the pictures inside material files. */
		if (all && (material->sources & EDITOR_MATERIAL_PART)) continue;
		if (!(material->sources & EDITOR_MATERIAL_IMAGE) || !Editor_MaterialWadName (material->name, name)) { ++skipped; continue; }
		bool duplicate = false;
		for (size_t i = 0; i < used && !duplicate; ++i) duplicate = !q_strcasecmp (textures[i].name, name);
		if (duplicate) { ++skipped; continue; }
		int width = 0, height = 0;
		uint8_t *picture = EditorMaterialAssets_Picture (material, &width, &height);
		if (!picture) { ++skipped; continue; }
		editor_wad_texture_t *texture = &textures[used];
		q_strlcpy (texture->name, name, sizeof (texture->name));
		texture->rgba = picture; texture->width = width; texture->height = height;
		EditorMaterials_TileSize (width, height, &texture->tile_width, &texture->tile_height);
		pictures[used++] = picture;
	}
	if (!used)
	{
		q_strlcpy (message, !all ? "That material cannot go in a WAD; use an image file with a name of 15 characters or fewer"
			: "No image materials have a name a WAD can hold", message_size);
		goto done;
	}
	if (merge && Sys_FileType (resolved) != FS_ENT_NONE && !(base = Editor_ReadWadFile (resolved, &base_length)))
	{ q_strlcpy (message, "Could not read the WAD to merge into", message_size); goto done; }
	EditorMaterialAssets_Palette (palette);
	if (!EditorMaterials_MergeWad (base, base_length, textures, used, palette, &wad, &wad_length))
	{ q_strlcpy (message, "Could not build the WAD", message_size); goto done; }
	bool written = false;
	for (unsigned attempt = 0; attempt < 1000 && !written; ++attempt)
	{
		char temporary[MAX_OSPATH];
		const int n = q_snprintf (temporary, sizeof (temporary), "%s.quiver-tmp-%u", resolved, attempt);
		if (n < 0 || n >= (int)sizeof (temporary)) break;
		if (Sys_FileType (temporary) != FS_ENT_NONE) continue;
		if (!Editor_WriteChecked (temporary, (const char *)wad, wad_length, true)) break;
		written = Sys_rename (temporary, resolved) == 0;
		if (!written) Sys_remove (temporary);
	}
	if (!written) { q_strlcpy (message, "Could not write the WAD", message_size); goto done; }
	q_snprintf (message, message_size, "%s %u image material%s to %s%s%u skipped", merge ? "Merged" : "Exported",
		(unsigned)used, used == 1 ? "" : "s", resolved, skipped ? "; " : "", (unsigned)skipped);
	EditorMaterialAssets_Rescan ();
	ok = true;
done:
	for (size_t i = 0; i < used; ++i) free (pictures[i]);
	free (pictures); free (textures); free (base); free (wad);
	return ok;
}
/* List the materials the editor can see, or those matching some words. */
static void Editor_Materials_f (void)
{
	if (Cmd_Argc () > 1 && !strcmp (Cmd_Argv (1), "rescan")) { EditorMaterialAssets_Rescan (); }
	const editor_materials_t *library = EditorMaterialAssets_Library ();
	const char *query = Cmd_Argc () > 1 && strcmp (Cmd_Argv (1), "rescan") ? Cmd_Args () : "";
	size_t *found = library->count ? malloc (library->count * sizeof (*found)) : NULL;
	const size_t count = found ? EditorMaterials_Filter (library, query, found, library->count) : 0;
	for (size_t i = 0; i < count; ++i)
	{
		const editor_material_t *material = &library->items[found[i]];
		Con_Printf ("  %s  (%s%s)\n", material->name, material->sources & EDITOR_MATERIAL_IMAGE ? material->image : material->wad,
			material->sources == (EDITOR_MATERIAL_IMAGE | EDITOR_MATERIAL_WAD) ? ", and a WAD" : "");
	}
	Con_Printf ("%u of %u materials; current: %s\n", (unsigned)count, (unsigned)EditorMaterials_Listed (library), editor_texture.string);
	free (found);
}
/* Open a menu by title, e.g. from a key binding; no argument closes it. */
static void Editor_Menu_f (void)
{
	if (!editor.has_map || !EditorUI_IsActive ()) { Editor_Status ("Open a map in the editor first"); return; }
	if (Cmd_Argc () > 2) { Con_Printf ("Usage: editor_menu [title]\n"); return; }
	if (!EditorControls_OpenMenu (Cmd_Argc () == 2 ? Cmd_Argv (1) : NULL) && Cmd_Argc () == 2) Con_Printf ("There is no \"%s\" menu\n", Cmd_Argv (1));
}
static void Editor_Actions_f (void)
{
	for (size_t i = 0; i < EditorActions_Count (); ++i)
	{
		const editor_action_t *action = EditorActions_Get (i);
		char first[32], second[32];
		EditorUI_FormatShortcut (action, 0, first, sizeof (first)); EditorUI_FormatShortcut (action, 1, second, sizeof (second));
		Con_Printf ("%-20s %-12s %s%s%s%s\n", action->id, *first ? first : "-", action->menu ? action->menu : "", action->menu ? " > " : "", action->label,
			*second ? va (" (also %s)", second) : "");
	}
}
static void Editor_Return_f (void)
{
	if (!editor.has_map) { Editor_Status ("No map is open; use editor_new"); return; }
	Editor_Enter (); Editor_Status ("Editing source map");
}
qboolean Editor_ToggleKey (qboolean down)
{
	if (COM_CheckParm ("-quiver-editor-playtest"))
	{
		if (down) { key_dest = key_console; Cbuf_AddText ("quit\n"); }
		return true;
	}
	if (!editor.has_map || (!EditorUI_IsActive () && !editor.playtesting))
		return false;
	if (down)
	{
		if (EditorUI_IsActive ()) Editor_Play_f ();
		else Editor_Return_f ();
	}
	return true;
}
void Editor_ModelsChanged (void)
{
	Editor_RebuildModelBounds ();
}

void Editor_Init (void)
{
	if (editor.initialized) return;
	editor.initialized = true;
	EditorNodeUI_Init ();
	Cvar_RegisterVariable (&editor_qbsp); Cvar_RegisterVariable (&editor_texture);
	Cvar_RegisterVariable (&editor_playtest_times);
	Cvar_RegisterVariable (&editor_ui_scale); Cvar_RegisterVariable (&editor_recent);
	Cmd_AddCommand ("editor_new", Editor_New_f); Cmd_AddCommand ("editor_new_brush", Editor_NewBrush_f); Cmd_AddCommand ("editor_open", Editor_Open_f);
	Cmd_AddCommand ("editor_save", Editor_Save_f); Cmd_AddCommand ("editor_play", Editor_Play_f); Cmd_AddCommand ("editor_return", Editor_Return_f);
	Cmd_AddCommand ("editor_cleanup_links", Editor_CleanupLinks_f);
	Cmd_AddCommand ("editor_nodes", Editor_Nodes_f); Cmd_AddCommand ("editor_node_new", Editor_NodeNew_f); Cmd_AddCommand ("editor_node_select", Editor_NodeSelect_f);
	Cmd_AddCommand ("editor_node_interactable", Editor_NodeInteractable_f); Cmd_AddCommand ("editor_node_joint", Editor_NodeJoint_f);
	Cmd_AddCommand ("editor_nodes_save", Editor_NodesSave_f); Cmd_AddCommand ("editor_node_set", Editor_NodeSet_f);
	Cmd_AddCommand ("editor_node_delete", Editor_NodeDelete_f); Cmd_AddCommand ("editor_node_remove", Editor_NodeRemove_f);
	Cmd_AddCommand ("editor_prop_velocity", Editor_PropVelocity_f);
	Cmd_AddCommand ("editor_light_intensity", Editor_LightIntensity_f);
	Cmd_AddCommand ("editor_property", Editor_Property_f);
	Cmd_AddCommand ("editor_model", Editor_Model_f); Cmd_AddCommand ("editor_character", Editor_Character_f);
	Cmd_AddCommand ("editor_script", Editor_Script_f);
	Cmd_AddCommand ("editor_action", Editor_Action_f); Cmd_AddCommand ("editor_actions", Editor_Actions_f);
	Cmd_AddCommand ("editor_menu", Editor_Menu_f);
	Cmd_AddCommand ("editor_materials", Editor_Materials_f);
	editor_ui_adapter_t adapter = {0};
	adapter.brush_count = Editor_BrushCount; adapter.brush_bounds = Editor_Bounds;
	adapter.brush_face_count = Editor_FaceCount; adapter.brush_face_vertices = Editor_FaceVertices;
	adapter.selected = Editor_Selected; adapter.select = Editor_Select; adapter.create_box = Editor_AddBox;
	adapter.point_count = Editor_PointCount; adapter.point_origin = Editor_PointOrigin;
	adapter.point_selected = Editor_PointSelected; adapter.point_select = Editor_PointSelect;
	adapter.point_create_light = Editor_CreateLight; adapter.point_set_origin = Editor_SetPointOrigin;
	adapter.point_light_color = Editor_PointLightColor; adapter.point_set_light_color = Editor_SetPointLightColor;
	adapter.point_remove = Editor_RemovePoint; adapter.duplicate_selected = Editor_DuplicateSelected;
	adapter.point_model=Editor_PointModel;adapter.point_set_model=Editor_SetPointModel;adapter.point_create_model=Editor_CreateModel;
	adapter.point_model_bounds=Editor_PointModelBounds;
	adapter.set_bounds = Editor_SetBounds; adapter.remove_selected = Editor_RemoveSelected;
	adapter.place_spawn = Editor_PlaceSpawn; adapter.spawn_origin = Editor_GetSpawn;
	adapter.action = Editor_Action; adapter.status = Editor_StatusText;
	adapter.selection_count = Editor_SelectionCount; adapter.selection_item = Editor_SelectionItem; adapter.selection_set = Editor_SelectionSet;
	adapter.selection_translate = Editor_SelectionTranslate; adapter.selection_remove = Editor_SelectionRemove;
	adapter.selection_merge = Editor_SelectionMerge;
	adapter.selection_reference = Editor_MakeReferencable;
	adapter.materials = Editor_Materials; adapter.materials_rescan = Editor_MaterialsRescan; adapter.material_thumbnail = Editor_MaterialThumbnail;
	adapter.material_current = Editor_MaterialCurrent; adapter.material_set_current = Editor_MaterialSetCurrent;
	adapter.material_export_wad = Editor_MaterialExportWad; adapter.material_wad_default = Editor_MaterialWadDefault;
	adapter.selection_apply_material = Editor_SelectionApplyMaterial; adapter.sector_face_material = Editor_SectorFaceMaterial;
	adapter.material_picture = Editor_MaterialPicture;
	adapter.entity = Editor_Entity; adapter.entity_set_property = Editor_EntitySetProperty; adapter.spawn_entity = Editor_SpawnEntity;
	adapter.sector_face_alignment = Editor_SectorFaceAlignment; adapter.sector_set_face_alignment = Editor_SectorSetFaceAlignment;
	adapter.sector_fit_face = Editor_SectorFitFace;
	adapter.sector_set_faces_alignment = Editor_SectorSetFacesAlignment; adapter.sector_fit_faces = Editor_SectorFitFaces;
	adapter.sector_edge_sharp = Editor_SectorEdgeSharp; adapter.sector_set_edges_sharp = Editor_SectorSetEdgesSharp;
	adapter.document_dirty = Editor_DocumentDirty; adapter.document_name = Editor_DocumentName;
	adapter.map_names = Editor_MapNames; adapter.recent_maps = Editor_RecentMaps;
	adapter.document_new = Editor_DocumentNew; adapter.document_open = Editor_DocumentOpen; adapter.document_save_as = Editor_DocumentSaveAs;
	adapter.node_models = Editor_NodeModels; adapter.node_templates = Editor_NodeTemplates;
	adapter.node_brush_refs = Editor_BrushRefs;
	adapter.node_place_template = Editor_NodePlaceTemplate; adapter.node_save_template = Editor_NodeSaveTemplate;
	adapter.sector_mode = Editor_IsSectorMode; adapter.sector_face_id = Editor_SectorFaceId;
	adapter.sector_prop_type = Editor_SectorPropType; adapter.sector_set_prop_type = Editor_SectorSetPropType; adapter.sector_create_prop = Editor_CreateProp;
	adapter.sector_collision_enabled = Editor_SectorCollisionEnabled; adapter.sector_set_collision_enabled = Editor_SectorSetCollisionEnabled;
	adapter.sector_stop_player = Editor_SectorStopPlayer; adapter.sector_set_stop_player = Editor_SectorSetStopPlayer;
	adapter.sector_face_portal_peer = Editor_SectorFacePortalPeer;
	adapter.sector_source_face_vertices = Editor_SectorSourceFaceVertices; adapter.sector_knife = Editor_SectorKnife;
	adapter.sector_revision = Editor_SectorRevision;
	adapter.world_script = Editor_WorldScript; adapter.set_world_script = Editor_SetWorldScript;
	adapter.sector_face_is_portal = Editor_SectorFaceIsPortal; adapter.sector_move_face = Editor_SectorMoveFace;
	adapter.sector_move_edge = Editor_SectorMoveEdge;
	adapter.sector_move_faces = Editor_SectorMoveFaces; adapter.sector_move_edges = Editor_SectorMoveEdges;
	adapter.sector_vertex_count = Editor_SectorVertexCount; adapter.sector_vertex = Editor_SectorVertex; adapter.sector_set_vertex = Editor_SectorSetVertex;
	adapter.sector_vertex_same_axis = Editor_SectorVertexSameAxis;
	adapter.sector_vertex_coincident = Editor_SectorVertexCoincident; adapter.sector_face_vertex_coincident = Editor_SectorFaceVertexCoincident;
	adapter.sector_same_vertex = Editor_SectorSameVertex; adapter.sector_merge_vertex = Editor_SectorMergeVertex;
	adapter.sector_merge_vertices = Editor_SectorMergeVertices;
	adapter.sector_link_portal = Editor_SectorLink; adapter.sector_unlink_portal = Editor_SectorUnlink; adapter.sector_apply_material = Editor_SectorApplyMaterial;
	EditorUI_SetAdapter (&adapter);
}
qboolean Editor_ShouldRenderFrame (void)
{
	return !editor.play_process || SDL_GetKeyboardFocus () == VID_GetWindow ();
}

void Editor_Frame (void)
{
	EditorUI_SetScale (editor_ui_scale.value);
	EditorMaterialAssets_BeginFrame ();
	if (key_dest == key_game) EditorUI_Update ();
	else EditorUI_CancelDrag ();
	/* Model reload/preferences are processed before this main-thread step.
 * Reacquire exact headers here; the parallel GUI draw only reads them. */
	EditorModelPreview_BeginFrame ();
	if (EditorUI_IsActive ())
	{
		const editor_map_t *points = editor.sector_mode ? &editor.sectors.entities : &editor.map;
		for (size_t i = 1; i < points->num_entities; ++i)
		{
			editor_map_model_t placement;
			if (EditorMap_GetModel (points, i, &placement)) EditorModelPreview_Prepare (&placement);
		}
		/* and each node's Model */
		const editor_document_t *nodes = EditorNodeUI_Document ();
		for (size_t i = 0; i < nodes->num_nodes; ++i)
		{
			const editor_comp_model_t *model = EditorNode_GetComponent (&nodes->nodes[i], EDITOR_COMP_MODEL);
			if (!model || !model->path[0]) continue;
			editor_map_model_t placement; memset (&placement, 0, sizeof (placement));
			q_strlcpy (placement.model, model->path, sizeof (placement.model));
			placement.modelscale = 1; placement.automap_color = -1;
			EditorModelPreview_Prepare (&placement);
		}
	}
	if (editor.play_process)
	{
		char output[4097], error[256] = ""; size_t size = 0; uint32_t status = 0;
		editor_process_status_t result = Editor_ProcessPoll (editor.play_process, output, sizeof (output) - 1, &size, &status, error, sizeof (error));
		if (size) { output[size] = 0; Con_Printf ("%s", output); }
		if (result != EDITOR_PROCESS_RUNNING)
		{
			Editor_ProcessDestroy (editor.play_process); editor.play_process = NULL;
			Editor_Status (result == EDITOR_PROCESS_EXITED && !status ? "Scripted playtest ended" : "Scripted playtest failed; see console");
		}
	}
	if (!editor.process) return;
	char output[4097], error[256] = ""; size_t size = 0; uint32_t exit_code = 0;
	editor_process_status_t result = Editor_ProcessPoll (editor.process, output, sizeof (output) - 1, &size, &exit_code, error, sizeof (error));
	if (size) { output[size] = 0; Con_Printf ("%s", output); }
	if (result == EDITOR_PROCESS_RUNNING) return;
	Editor_ProcessDestroy (editor.process); editor.process = NULL;
	if (result == EDITOR_PROCESS_ERROR || exit_code != 0 || !Editor_PlaytestOutputExists ())
	{
		Sys_remove (editor.source_path); Sys_remove (editor.bsp_path);
		Editor_DropBuildExtras ();
		Editor_Status (editor.build_stage == EDITOR_BUILD_QBSP ? "QBSP failed; see console for compiler diagnostics" :
			editor.build_stage == EDITOR_BUILD_VIS ? "VIS failed; see console for compiler diagnostics" :
			editor.build_stage == EDITOR_BUILD_SCRIPT ? "Script compilation failed; see console for compiler diagnostics" : "LIGHT failed; see console for compiler diagnostics");
		if (*error) Con_Printf ("%s\n", error);
		return;
	}
	if (editor_playtest_times.value > 0)
		Con_Printf ("playtest: %s %.2f s\n", editor.build_stage == EDITOR_BUILD_QBSP ? "qbsp" : editor.build_stage == EDITOR_BUILD_VIS ? "vis" : editor.build_stage == EDITOR_BUILD_LIGHT ? "light" : "script", Sys_DoubleTime () - editor_stage_start);
	if (editor.building_revision != editor.revision)
	{
		Sys_remove (editor.source_path); Sys_remove (editor.bsp_path);
		Editor_DropBuildExtras ();
		Editor_Status ("Map changed while compiling; play again to build the latest version"); return;
	}
	if (editor.build_stage == EDITOR_BUILD_LIGHT)
	{
		if (!EditorStaticModels_Attach (editor.bsp_path,editor.static_model_lump,editor.static_model_lump_bytes,error,sizeof(error)))
		{
			Sys_remove(editor.source_path);Sys_remove(editor.bsp_path);
			Editor_DropBuildExtras ();
			Editor_Status(*error?error:"Could not attach static model geometry");return;
		}
		free(editor.static_model_lump);editor.static_model_lump=NULL;editor.static_model_lump_bytes=0;
		/* The full names of the textures that were compiled under stand-ins. */
		if (!EditorStaticModels_AttachNamed (editor.bsp_path, QTN_LUMP_NAME, editor.texture_name_lump, editor.texture_name_lump_bytes, error, sizeof (error)))
		{
			Sys_remove (editor.source_path); Sys_remove (editor.bsp_path); Editor_DropBuildExtras ();
			Editor_Status (*error ? error : "Could not attach texture names"); return;
		}
		/* How much light the stand-ins of lit faces give. */
		if (editor.texture_emission_lump_bytes &&
			!EditorStaticModels_AttachNamed (editor.bsp_path, QTE_LUMP_NAME, editor.texture_emission_lump, editor.texture_emission_lump_bytes, error, sizeof (error)))
		{
			Sys_remove (editor.source_path); Sys_remove (editor.bsp_path); Editor_DropBuildExtras ();
			Editor_Status (*error ? error : "Could not attach texture light"); return;
		}
		if (editor.sharp_edge_lump_bytes &&
			!EditorStaticModels_AttachNamed (editor.bsp_path, "Q_SHARP_EDGES", editor.sharp_edge_lump, editor.sharp_edge_lump_bytes, error, sizeof (error)))
		{
			Sys_remove (editor.source_path); Sys_remove (editor.bsp_path); Editor_DropBuildExtras ();
			Editor_Status (*error ? error : "Could not attach sharp edges"); return;
		}
		Editor_DropBuildExtras ();
	}
	if (editor.build_stage == EDITOR_BUILD_LIGHT && *editor.script_path)
	{
		if (!Editor_StartScriptBuild ()) { Sys_remove (editor.source_path); Sys_remove (editor.bsp_path); }
		return;
	}
	if (editor.build_stage < EDITOR_BUILD_LIGHT)
	{
		editor_build_stage_t next = (editor_build_stage_t)(editor.build_stage + 1);
		if (next == EDITOR_BUILD_VIS && !Editor_HasPortals ())
		{
			Con_Printf ("No portal file for %s; skipping VIS.\n", editor.bsp_path);
			Editor_Status ("No portal file; skipping visibility");
			next = EDITOR_BUILD_LIGHT;
		}
		if (!Editor_StartStage (next))
		{
			Sys_remove (editor.source_path); Sys_remove (editor.bsp_path);
			Editor_DropBuildExtras ();
		}
		return;
	}
	editor.compiled_revision = editor.building_revision;
	editor.compiled_model_stamp = Editor_ModelFilesStamp ();
	Editor_LaunchPlaytest ();
}
void Editor_Shutdown (void)
{
	EditorModelPreview_Clear ();
	EditorMaterialAssets_Shutdown ();
	if (editor.process) { Editor_ProcessCancel (editor.process); Editor_ProcessDestroy (editor.process); editor.process = NULL; }
	if (editor.play_process) { Editor_ProcessCancel (editor.play_process); Editor_ProcessDestroy (editor.play_process); editor.play_process = NULL; }
	EditorUI_SetActive (false); EditorUI_SetAdapter (NULL);
	EditorNodeUI_Shutdown ();
	Editor_DropBuildExtras ();
	free (editor_material_lookup.indices); memset (&editor_material_lookup, 0, sizeof (editor_material_lookup));
	Editor_FreeGeometry ();
	free(editor.model_bounds);editor.model_bounds=NULL;editor.model_bounds_count=0;
	EditorSector_Free (&editor.sectors); Editor_FreeSectorHistory (editor.sector_undo, &editor.nsector_undo); Editor_FreeSectorHistory (editor.sector_redo, &editor.nsector_redo);
	EditorMap_Free (&editor.map); Editor_FreeHistory (editor.undo, &editor.nundo); Editor_FreeHistory (editor.redo, &editor.nredo);
	memset (&editor, 0, sizeof (editor)); editor.selected = editor.selected_point = -1;
}
