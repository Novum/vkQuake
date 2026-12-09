/* Interactive perspective and orthographic editor views. Include after quakedef.h. */
#ifndef QUAKE_EDITOR_UI_H
#define QUAKE_EDITOR_UI_H

/* The numbers of a face's alignment: shift X and Y, scale X and Y, rotation, emission. */
#define EDITOR_UI_ALIGNMENT_VALUES 6
#include <stdint.h>
#include "editor_map.h"
#include "editor_actions.h"
#include "editor_selection.h"
#include "editor_materials.h"
#include "editor_schema.h"

typedef enum
{
	EDITOR_UI_SAVE,
	EDITOR_UI_PLAY,
	EDITOR_UI_UNDO,
	EDITOR_UI_REDO,
	EDITOR_UI_SCREENSHOT
} editor_ui_action_t;

typedef enum
{
	EDITOR_VIEW_PERSPECTIVE,
	EDITOR_VIEW_TOP,
	EDITOR_VIEW_FRONT,
	EDITOR_VIEW_RIGHT
} editor_ui_view_t;

typedef struct
{
	void *context;
	int (*brush_count) (void *context);
	qboolean (*brush_bounds) (void *context, int index, vec3_t mins, vec3_t maxs);
	int (*brush_face_count) (void *context, int index);
	int (*brush_face_vertices) (void *context, int brush, int face, vec3_t *vertices, int capacity);
	int (*selected) (void *context);
	void (*select) (void *context, int index); /* -1 clears the selection */
	qboolean (*create_box) (void *context, const vec3_t mins, const vec3_t maxs);
	qboolean (*set_bounds) (void *context, int index, const vec3_t mins, const vec3_t maxs);
	void (*remove_selected) (void *context);
	void (*place_spawn) (void *context, const vec3_t origin);
	qboolean (*spawn_origin) (void *context, vec3_t origin);
	void (*action) (void *context, editor_ui_action_t action);
	const char *(*status) (void *context);
	/* Point indices are document entity indices; point_origin returns false for
	 * entities that are not editable point lights. */
	int (*point_count) (void *context);
	qboolean (*point_origin) (void *context, int index, vec3_t origin);
	int (*point_selected) (void *context);
	void (*point_select) (void *context, int index);
	qboolean (*point_create_light) (void *context, const vec3_t origin);
	qboolean (*point_light_color) (void *context, int index, double rgb[3]);
	qboolean (*point_set_light_color) (void *context, int index, const double rgb[3]);
	qboolean (*point_set_origin) (void *context, int index, const vec3_t origin);
	qboolean (*point_remove) (void *context, int index);
	qboolean (*point_model) (void *context, int index, editor_map_model_t *model);
	qboolean (*point_model_bounds) (void *context, int index, vec3_t corners[8]);
	qboolean (*point_set_model) (void *context, int index, const editor_map_model_t *model);
	qboolean (*point_create_model) (void *context, const char *path, const vec3_t origin);
	qboolean (*duplicate_selected) (void *context);
	/* Optional 3D sector editing interface. Existing brush callbacks remain
	 * the display and volume-edit interface in either document mode. */
	qboolean (*sector_mode) (void *context);
	uint64_t (*sector_revision) (void *context);
	/* Sector kind: 0 world, 1 static prop, 2 dynamic prop, 3 movable prop. */
	int (*sector_prop_type) (void *context, int sector);
	qboolean (*sector_set_prop_type) (void *context, int sector, int type);
	qboolean (*sector_collision_enabled) (void *context, int sector);
	qboolean (*sector_set_collision_enabled) (void *context, int sector, qboolean enabled);
	/* Stop Player on a movable prop. Optional. Off is the default. */
	qboolean (*sector_stop_player) (void *context, int sector);
	qboolean (*sector_set_stop_player) (void *context, int sector, qboolean enabled);
	/* The document's entities as a map file has them, by entity index: 0 is
	 * the map itself, a point's index is its own, and spawn_entity is the
	 * player start's (or -1). entity gives one to be read, until the
	 * document next changes. entity_set_property sets one key's value as
	 * one undoable step, or with an empty value removes the key; it may
	 * refuse, with its reason as the status. All optional. */
	const editor_map_entity_t *(*entity) (void *context, int index);
	qboolean (*entity_set_property) (void *context, int index, const char *key, const char *value);
	int (*spawn_entity) (void *context);
	const char *(*world_script) (void *context);
	qboolean (*set_world_script) (void *context, const char *path);
	qboolean (*sector_create_prop) (void *context, const vec3_t mins, const vec3_t maxs, int type);
	int (*sector_face_id) (void *context, int sector, int display_polygon);
	qboolean (*sector_face_is_portal) (void *context, int sector, int face);
	int (*sector_face_portal_peer) (void *context, int sector, int face);
	qboolean (*sector_move_face) (void *context, int sector, int face, const vec3_t delta);
	qboolean (*sector_move_edge) (void *context, int sector, int face, int edge, const vec3_t delta);
	qboolean (*sector_move_faces) (void *context, const int *sectors, const int *faces, int count, const vec3_t delta);
	qboolean (*sector_move_edges) (void *context, const int *sectors, const int *faces, const int *edges, int count, const vec3_t delta);
	int (*sector_vertex_count) (void *context, int sector);
	qboolean (*sector_vertex) (void *context, int sector, int vertex, vec3_t position);
	qboolean (*sector_set_vertex) (void *context, int sector, int vertex, const vec3_t position);
	qboolean (*sector_same_vertex) (void *context, int sector, int vertex, int other_sector, int other_vertex);
	/* Exact document-space coincidence, before conversion to float display coordinates. */
	qboolean (*sector_vertex_coincident) (void *context, int sector, int vertex, int other_sector, int other_vertex);
	qboolean (*sector_vertex_same_axis) (void *context, int sector, int vertex, int other_sector, int other_vertex, int axis);
	qboolean (*sector_face_vertex_coincident) (void *context, int sector, int face, int corner,
		int source_sector, int source_vertex, qboolean display_polygon);
	qboolean (*sector_merge_vertex) (void *context, int sector, int vertex, int target_sector, int target_vertex);
	/* Weld several chosen vertices into one, at their centre where possible. */
	qboolean (*sector_merge_vertices) (void *context, const int *sectors, const int *vertices, int count);
	int (*sector_source_face_vertices) (void *context, int sector, int face, vec3_t *vertices, int capacity);
	qboolean (*sector_knife) (void *context, int sector, int face, const vec3_t start, const vec3_t end);
	qboolean (*sector_link_portal) (void *context, int sector, int face, int other_sector, int other_face);
	qboolean (*sector_unlink_portal) (void *context, int sector, int face);
	qboolean (*sector_apply_material) (void *context, int sector, int face);
	/* Multiple selection. Without these the editor selects one item at a time
	 * through select and point_select, which always replace the selection.
	 * The last item is the primary one, the one selected and point_selected
	 * report. Moving, removing and duplicating act on every item and are one
	 * undo step each. */
	int (*selection_count) (void *context);
	qboolean (*selection_item) (void *context, int position, editor_item_t *item);
	void (*selection_set) (void *context, const editor_item_t *items, int count);
	qboolean (*selection_translate) (void *context, const vec3_t delta);
	qboolean (*selection_remove) (void *context);
	/* Join the selected rooms into one, which becomes the selection. */
	qboolean (*selection_merge) (void *context);
	/* Materials, for the browser. The library is sorted by name and stays
	 * as it is until rescan. A thumbnail is an opaque texture for
	 * Draw_UITexture, or NULL while it has not been made; asking makes a few
	 * each frame. The current material is the one new volumes and Apply
	 * Material use. All optional. */
	const editor_materials_t *(*materials) (void *context);
	void (*materials_rescan) (void *context);
	void *(*material_thumbnail) (void *context, size_t index);
	const char *(*material_current) (void *context);
	qboolean (*material_set_current) (void *context, const char *name);
	/* Write image materials into a WAD. index is the selected library item
	 * or all image materials when all is true. merge keeps the WAD's other
	 * lumps and replaces those with the same name. The message says what
	 * happened or why it did not. Optional. */
	qboolean (*material_export_wad) (void *context, const char *path, int index, qboolean all, qboolean merge,
		char *message, size_t message_size);
	/* The editor's own editor_defaults.wad path, the natural merge target. */
	qboolean (*material_wad_default) (void *context, char *path, size_t path_size);
	/* Put the current material on every face of the selected volumes, as
	 * one step; and the material a face has now, or NULL. */
	qboolean (*selection_apply_material) (void *context);
	const char *(*sector_face_material) (void *context, int sector, int face);
	/* A material's picture for the 3D view (a texture for
	 * Draw_EditorWorldPolygon) and the size in world units of one repeat of
	 * it; NULL while there is none to show. name is one that
	 * sector_face_material gave this frame. Optional: without it faces are
	 * drawn in flat colours. */
	void *(*material_picture) (void *context, const char *name, int *tile_width, int *tile_height);
	/* How a face's material is laid on it: a shift across and down in
	 * texels, the length of a texel across and down in units, and a turn in
	 * degrees, as EditorMaterials_WorldUV takes them; then the multiple of
	 * its material's light the face gives (EDITOR_UI_ALIGNMENT_VALUES in
	 * all). Reading one says whether the face has numbers other than the
	 * defaults, its light included; setting one and fitting the picture to the face are each one
	 * undoable step, and fitting keeps the face's light. All optional. */
	qboolean (*sector_face_alignment) (void *context, int sector, int face, double alignment[EDITOR_UI_ALIGNMENT_VALUES]);
	qboolean (*sector_set_face_alignment) (void *context, int sector, int face, const double alignment[EDITOR_UI_ALIGNMENT_VALUES]);
	qboolean (*sector_fit_face) (void *context, int sector, int face);
	/* A sector edge between two vertices: whether it is kept hard when world
	 * normals are smoothed, and marking chosen edges. */
	qboolean (*sector_edge_sharp) (void *context, int sector, int face, int edge);
	qboolean (*sector_set_edges_sharp) (void *context, const int *sectors, const int *faces, const int *edges, int count, qboolean sharp);
	/* The same for every chosen face, as one undo step. */
	qboolean (*sector_set_faces_alignment) (void *context, const int *sectors, const int *faces, int count, const double alignment[EDITOR_UI_ALIGNMENT_VALUES]);
	qboolean (*sector_fit_faces) (void *context, const int *sectors, const int *faces, int count);
	/* Documents, for the File commands. A map name is letters, digits, '_'
	 * and '-'. All optional; a command that needs a missing one does nothing. */
	qboolean (*document_dirty) (void *context);
	const char *(*document_name) (void *context); /* "" while it has never been saved */
	/* Existing source maps in name order, and those opened or saved most
	 * recently, newest first. The pointers stay valid until the next call. */
	size_t (*map_names) (void *context, const char **names, size_t capacity);
	size_t (*recent_maps) (void *context, const char **names, size_t capacity);
	/* These replace the document without asking; the caller has asked. */
	qboolean (*document_new) (void *context);
	qboolean (*document_open) (void *context, const char *name);
	/* Fails for an existing map unless overwrite is set. */
	qboolean (*document_save_as) (void *context, const char *name, qboolean overwrite);
	/* For the node panels: model files a Model component can name (paths of
	 * at most 63 characters), the node templates there are, placing one and
	 * saving a node as one. Each optional. */
	size_t (*node_models) (void *context, char paths[][64], size_t capacity);
	size_t (*node_templates) (void *context, char names[][64], size_t capacity);
	uint32_t (*node_place_template) (void *context, const char *name, const float origin[3]);
	qboolean (*node_save_template) (void *context, uint32_t id, const char *name);
	/* Names a Geometry's brush ref can take, the same list EditorMap_BrushRefs
	 * writes. Optional. */
	size_t (*node_brush_refs) (void *context, char names[][64], size_t capacity);
	/* Give the selected brushes one name a Geometry can point at. One undo
	 * step. Optional. In a sector map the selection must be props; a world
	 * room is empty space and is refused. */
	qboolean (*selection_reference) (void *context);
} editor_ui_adapter_t;

typedef enum
{
	EDITOR_INSPECT_NONE, EDITOR_INSPECT_BRUSH, EDITOR_INSPECT_WORLD,
	EDITOR_INSPECT_STATIC, EDITOR_INSPECT_DYNAMIC, EDITOR_INSPECT_MOVABLE, EDITOR_INSPECT_LIGHT, EDITOR_INSPECT_MODEL,
	EDITOR_INSPECT_MULTIPLE /* several items; index is -1 and count says how many */
} editor_inspector_kind_t;
typedef struct
{
	editor_inspector_kind_t kind;
	int index;
	int count; /* items selected */
	qboolean supported, collision_enabled, stop_player;
	qboolean automap_enabled; /* a static model drawn on the Tab map */
	qboolean script_supported;
	qboolean model_supported;
	qboolean light_color_supported;
	double light_color[3];
	editor_map_model_t model;
	char world_script[256];
	uint64_t revision;
} editor_inspector_state_t;

/* Main-thread input and document operations; draw reads a frame-stable state. */
void EditorUI_SetAdapter (const editor_ui_adapter_t *adapter);
/* The adapter in use; every callback may be NULL. */
const editor_ui_adapter_t *EditorUI_Adapter (void);
void EditorUI_SetActive (qboolean active);
editor_ui_view_t EditorUI_GetView (void);
void EditorUI_SetView (editor_ui_view_t view);
void EditorUI_Focus (const vec3_t origin);
qboolean EditorUI_IsActive (void);
qboolean EditorUI_KeyEvent (int key, qboolean down);
void EditorUI_Update (void);
void EditorUI_CancelDrag (void);
qboolean EditorUI_CancelKnife (void);
/* Escape in the scene: cancels a drag in progress, or else a pending knife
 * cut. False if there was nothing to cancel. */
qboolean EditorUI_CancelGesture (void);
void EditorUI_Draw (cb_context_t *cbx);
void EditorUI_SetStatus (const char *message);
/* What the status bar shows: the current message, and a line describing the
 * view, pointer and selection. Both are empty while the editor is inactive. */
const char *EditorUI_GetStatus (void);
void EditorUI_GetInfo (char *out, size_t size);
/* Keyboard commands are actions in the registry (editor_actions.h), which
 * EditorUI_SetAdapter fills. EditorUI_KeyEvent runs the action bound to a key;
 * this formats one of an action's shortcuts with the editor's key names. */
size_t EditorUI_FormatShortcut (const editor_action_t *action, int index, char *out, size_t size);
/* Run an action as chosen from a menu opened at a place in the scene: what
 * it creates goes there. Coordinates are window pixels. */
qboolean EditorUI_RunActionAt (const editor_action_t *action, int x, int y);
/* Put the current material on what is selected: the face chosen with the
 * face tool, or every face of the selected volumes. False if there is
 * nothing it could go on, or the document refused. */
qboolean EditorUI_CanApplyMaterial (void);
qboolean EditorUI_ApplyMaterial (void);
/* How the material is laid on the face chosen with the face tool: a shift
 * across and down, a scale across and down, a turn in degrees, and the
 * multiple of its material's light the face gives. Reading gives no shift,
 * a scale of one, no turn and a multiple of one for a face that has none,
 * and is false with no face chosen. Setting and fitting are false, with the
 * reason in the status line, when the document refuses. */
qboolean EditorUI_CanAlignFace (void);
qboolean EditorUI_FaceAlignment (double alignment[EDITOR_UI_ALIGNMENT_VALUES]);
qboolean EditorUI_SetFaceAlignment (const double alignment[EDITOR_UI_ALIGNMENT_VALUES]);
qboolean EditorUI_CanFitFace (void);
qboolean EditorUI_FitFace (void);
/* The scene viewport in window pixels, {x, y, width, height}, clamped to the
 * window. Projection, picking, clipping and scene drawing all use it. NULL
 * restores the default, the whole window. The editor shell sets it. */
void EditorUI_SetViewport (const float *rect);
void EditorUI_GetViewport (float rect[4]);
/* Pixels per interface unit. Zero selects it from the window height. */
void EditorUI_SetScale (float scale);
float EditorUI_Scale (void);
void EditorUI_GetInspectorState (editor_inspector_state_t *state);
qboolean EditorUI_SetInspectorCollision (const editor_inspector_state_t *selection, qboolean enabled);
/* Whether walking into the selected movable prop stops the player. */
qboolean EditorUI_SetInspectorStopPlayer (const editor_inspector_state_t *selection, qboolean enabled);
/* Whether the selected static model is drawn on the Tab map. */
qboolean EditorUI_SetInspectorAutomap (const editor_inspector_state_t *selection, qboolean enabled);
/* Whether the selected model is a character: an entity of the game ("quiver_character") rather than compiled into the map. */
qboolean EditorUI_SetInspectorCharacter (const editor_inspector_state_t *selection, qboolean enabled);
qboolean EditorUI_SetInspectorScript (const editor_inspector_state_t *selection, const char *path);
qboolean EditorUI_SetInspectorLightColor (const editor_inspector_state_t *selection, const double rgb[3]);
qboolean EditorUI_SetInspectorModel (const editor_inspector_state_t *selection, const editor_map_model_t *model);
/* The entities whose properties the inspector lists, in the order it lists
 * them: the selected light or model; or, with nothing or a room selected,
 * the map and its player start. Returns how many, at most two. */
int EditorUI_PropertyEntities (int entities[2]);
/* One of the document's entities, to be read; NULL if there is none. */
const editor_map_entity_t *EditorUI_Entity (int index);
/* Give an entity's property what was typed for it. The text is checked and
 * tidied by the property's kind (editor_schema.h), an empty one removes the
 * property, and one that changes nothing does nothing. False, with the
 * reason as the status, for text the property cannot be or a change the
 * document refuses. */
qboolean EditorUI_SetEntityProperty (int index, const char *key, const char *text);
qboolean EditorUI_CreateModel (const char *path);
/* World arguments/results are the active orthographic view's horizontal and
 * vertical axes: X/Y in top, X/Z in front, and Y/Z in right. Screen
 * coordinates are window pixels; the viewport's centre maps to the view focus. */
void EditorUI_ScreenToWorld (float x, float y, float *world_x, float *world_y);
/* Where a new node goes: under the pointer when a shortcut or the scene's
 * context menu placed it, else the middle of the view; on a surface in 3D,
 * at the view's depth in 2D; on the grid. False if the editor is not on. */
qboolean EditorUI_NodePlacement (vec3_t point);
/* Selects a node of the node document, and lets the map's selection go. */
void EditorUI_SelectNode (uint32_t id);
void EditorUI_WorldToScreen (float x, float y, float *screen_x, float *screen_y);

#endif
